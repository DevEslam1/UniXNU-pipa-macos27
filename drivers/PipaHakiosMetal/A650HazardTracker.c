// SPDX-License-Identifier: MIT
// O(1) resource hazard tracker, fence retirement ring, and GPU timeout/recovery
// guard for Direct Adreno 650 Metal (`PipaHakiosMetal`).
#include "A650HazardTracker.h"
#include <string.h>

static inline uint32_t hash_bo(uint32_t handle) {
    handle ^= handle >> 16;
    handle *= 0x7feb352du;
    handle ^= handle >> 15;
    handle *= 0x846ca68bu;
    handle ^= handle >> 16;
    return handle & A650_HAZARD_MASK;
}

static inline int fence_is_retired(uint32_t fence, uint32_t retired) {
    if (fence == 0u) return 1;
    /* Wrap-safe signed difference for monotonic 32-bit fences. */
    return (int32_t)(retired - fence) >= 0;
}

void a650_hazard_init(a650_hazard_tracker_t *t) {
    if (!t) return;
    memset(t, 0, sizeof(*t));
}

#define A650_SLOT_EMPTY     0u
#define A650_SLOT_USED      1u
#define A650_SLOT_TOMBSTONE 2u

static a650_hazard_slot_t *find_or_alloc_slot(a650_hazard_tracker_t *t, uint32_t bo_handle) {
    uint32_t idx = hash_bo(bo_handle);
    a650_hazard_slot_t *first_tomb = NULL;
    a650_hazard_slot_t *evict = NULL;
    for (uint32_t step = 0; step < A650_HAZARD_SLOTS; ++step) {
        a650_hazard_slot_t *s = &t->slots[(idx + step) & A650_HAZARD_MASK];
        if (s->occupied == A650_SLOT_USED && s->bo_handle == bo_handle) {
            return s;
        }
        if (s->occupied == A650_SLOT_TOMBSTONE) {
            if (!first_tomb) first_tomb = s;
            continue;
        }
        if (s->occupied == A650_SLOT_EMPTY) {
            a650_hazard_slot_t *dst = first_tomb ? first_tomb : s;
            memset(dst, 0, sizeof(*dst));
            dst->bo_handle = bo_handle;
            dst->occupied = A650_SLOT_USED;
            return dst;
        }
        if (!evict &&
            fence_is_retired(s->last_write_fence, t->last_retired_fence) &&
            fence_is_retired(s->last_read_fence, t->last_retired_fence)) {
            evict = s;
        }
    }
    /* Table full: reclaim first tombstone, an already-retired slot, or hashed home slot. */
    a650_hazard_slot_t *victim = first_tomb ? first_tomb : (evict ? evict : &t->slots[idx]);
    memset(victim, 0, sizeof(*victim));
    victim->bo_handle = bo_handle;
    victim->occupied = A650_SLOT_USED;
    return victim;
}

uint32_t a650_hazard_track_bo(a650_hazard_tracker_t *t,
                              uint32_t bo_handle,
                              uint32_t access_flags,
                              uint32_t current_fence,
                              uint32_t *wait_fence_out) {
    if (wait_fence_out) *wait_fence_out = 0u;
    if (!t || bo_handle == 0u || access_flags == 0u) return A650_BARRIER_NONE;

    a650_hazard_slot_t *s = find_or_alloc_slot(t, bo_handle);
    uint32_t barriers = A650_BARRIER_NONE;
    uint32_t wait_fence = 0u;

    const int write_pending = !fence_is_retired(s->last_write_fence, t->last_retired_fence);
    const int read_pending  = !fence_is_retired(s->last_read_fence, t->last_retired_fence);

    if (access_flags & A650_HAZARD_SCANOUT) {
        /* Scanout reads from display engine (DPU): must flush GPU caches + wait writer. */
        if (write_pending) {
            barriers |= A650_BARRIER_WFI | A650_BARRIER_CACHE_FLUSH | A650_BARRIER_WAIT_FENCE;
            wait_fence = s->last_write_fence;
        } else {
            barriers |= A650_BARRIER_CACHE_FLUSH;
        }
    } else if (access_flags & A650_HAZARD_WRITE) {
        /* WAW or WAR hazard against active GPU work on this BO. */
        if (write_pending) {
            barriers |= A650_BARRIER_WFI | A650_BARRIER_CACHE_FLUSH | A650_BARRIER_CCU_INVALIDATE;
            wait_fence = s->last_write_fence;
        }
        if (read_pending) {
            barriers |= A650_BARRIER_WFI;
            if (wait_fence == 0u || (int32_t)(s->last_read_fence - wait_fence) > 0) {
                wait_fence = s->last_read_fence;
            }
        }
    } else if (access_flags & A650_HAZARD_READ) {
        /* RAW hazard: previous writer hasn't retired yet. */
        if (write_pending) {
            barriers |= A650_BARRIER_WFI | A650_BARRIER_CACHE_FLUSH | A650_BARRIER_CCU_INVALIDATE;
            wait_fence = s->last_write_fence;
        }
    }

    if (barriers != A650_BARRIER_NONE) {
        t->total_barriers_emitted++;
    } else {
        t->total_hazards_avoided++;
    }

    uint32_t stamp = current_fence ? current_fence : (t->last_submitted_fence + 1u);
    if (stamp == 0u) stamp = 1u;
    if (access_flags & A650_HAZARD_WRITE) {
        s->last_write_fence = stamp;
    }
    if (access_flags & (A650_HAZARD_READ | A650_HAZARD_SCANOUT)) {
        s->last_read_fence = stamp;
    }
    s->last_access = access_flags;

    if (wait_fence_out) *wait_fence_out = wait_fence;
    return barriers;
}

int a650_hazard_submit_fence(a650_hazard_tracker_t *t,
                             uint32_t fence,
                             uint32_t bo_count,
                             uint64_t submit_ns,
                             uint8_t is_scanout) {
    if (!t || fence == 0u) return -22;
    if (t->inflight_count >= A650_HAZARD_MAX_INFLIGHT) {
        /* Drop oldest entry if ring saturated without retire. */
        t->inflight_head = (t->inflight_head + 1u) % A650_HAZARD_MAX_INFLIGHT;
        t->inflight_count--;
    }
    uint32_t pos = (t->inflight_head + t->inflight_count) % A650_HAZARD_MAX_INFLIGHT;
    t->inflight[pos].fence = fence;
    t->inflight[pos].bo_count = bo_count;
    t->inflight[pos].submit_ns = submit_ns;
    t->inflight[pos].is_scanout = is_scanout;
    t->inflight[pos].retired = 0u;
    t->inflight_count++;
    t->last_submitted_fence = fence;
    return 0;
}

uint32_t a650_hazard_retire_fence(a650_hazard_tracker_t *t, uint32_t completed_fence) {
    if (!t || completed_fence == 0u) return 0u;
    if ((int32_t)(completed_fence - t->last_retired_fence) > 0) {
        t->last_retired_fence = completed_fence;
    }
    t->consecutive_timeouts = 0u;

    uint32_t retired_now = 0u;
    while (t->inflight_count > 0u) {
        a650_inflight_entry_t *e = &t->inflight[t->inflight_head];
        if (!fence_is_retired(e->fence, t->last_retired_fence)) {
            break;
        }
        e->retired = 1u;
        t->inflight_head = (t->inflight_head + 1u) % A650_HAZARD_MAX_INFLIGHT;
        t->inflight_count--;
        retired_now++;
    }
    return retired_now;
}

int a650_hazard_note_timeout(a650_hazard_tracker_t *t, uint32_t timed_out_fence) {
    (void)timed_out_fence;
    if (!t) return 0;
    t->consecutive_timeouts++;
    if (t->consecutive_timeouts >= A650_HAZARD_TIMEOUT_LIMIT) {
        t->recovery_count++;
        t->consecutive_timeouts = 0u;
        /* Mark all inflight work drained after a recovery reset. */
        if (t->last_submitted_fence != 0u) {
            t->last_retired_fence = t->last_submitted_fence;
        }
        t->inflight_count = 0u;
        t->inflight_head = 0u;
        return 1;
    }
    return 0;
}

void a650_hazard_forget_bo(a650_hazard_tracker_t *t, uint32_t bo_handle) {
    if (!t || bo_handle == 0u) return;
    uint32_t idx = hash_bo(bo_handle);
    for (uint32_t step = 0; step < A650_HAZARD_SLOTS; ++step) {
        a650_hazard_slot_t *s = &t->slots[(idx + step) & A650_HAZARD_MASK];
        if (s->occupied == A650_SLOT_EMPTY) return;
        if (s->occupied == A650_SLOT_USED && s->bo_handle == bo_handle) {
            memset(s, 0, sizeof(*s));
            s->occupied = A650_SLOT_TOMBSTONE;
            return;
        }
    }
}
