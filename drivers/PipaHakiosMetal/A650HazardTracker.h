// SPDX-License-Identifier: MIT
// O(1) resource hazard tracker, fence retirement ring, and GPU timeout/recovery
// guard for Direct Adreno 650 Metal (`PipaHakiosMetal`) on Xiaomi Pad 6 (`pipa`).
// Modeled after UniXNU/NativeMetal `rust/metal-plan` hazard/fence state machine
// and HakiOS `hakios-metal` bounded-dispatch recovery discipline, in pure C11.
#ifndef PIPA_A650_HAZARD_TRACKER_H
#define PIPA_A650_HAZARD_TRACKER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_HAZARD_SLOTS          256u  /* power of two, O(1) open-addressed */
#define A650_HAZARD_MASK           (A650_HAZARD_SLOTS - 1u)
#define A650_HAZARD_MAX_INFLIGHT   64u
#define A650_HAZARD_TIMEOUT_LIMIT  3u    /* consecutive timeouts before recovery flag */

typedef enum {
    A650_HAZARD_READ    = 1u << 0,
    A650_HAZARD_WRITE   = 1u << 1,
    A650_HAZARD_SCANOUT = 1u << 2,
} a650_hazard_access_t;

typedef enum {
    A650_BARRIER_NONE           = 0u,
    A650_BARRIER_WFI            = 1u << 0,  /* CP_WAIT_FOR_IDLE */
    A650_BARRIER_CACHE_FLUSH    = 1u << 1,  /* CP_EVENT_WRITE(CACHE_FLUSH_TS) */
    A650_BARRIER_CCU_INVALIDATE = 1u << 2,  /* CP_EVENT_WRITE(CCU_INVALIDATE_COLOR/DEPTH) */
    A650_BARRIER_WAIT_FENCE     = 1u << 3,  /* host/ring fence wait required */
} a650_barrier_flags_t;

typedef struct {
    uint32_t bo_handle;
    uint32_t last_write_fence;
    uint32_t last_read_fence;
    uint32_t last_access;
    uint8_t  occupied;
    uint8_t  _pad[3];
} a650_hazard_slot_t;

typedef struct {
    uint32_t fence;
    uint32_t bo_count;
    uint64_t submit_ns;
    uint8_t  is_scanout;
    uint8_t  retired;
    uint8_t  _pad[2];
} a650_inflight_entry_t;

typedef struct {
    a650_hazard_slot_t    slots[A650_HAZARD_SLOTS];
    a650_inflight_entry_t inflight[A650_HAZARD_MAX_INFLIGHT];
    uint32_t              inflight_head;
    uint32_t              inflight_count;
    uint32_t              last_submitted_fence;
    uint32_t              last_retired_fence;
    uint32_t              consecutive_timeouts;
    uint32_t              recovery_count;
    uint64_t              total_barriers_emitted;
    uint64_t              total_hazards_avoided;
} a650_hazard_tracker_t;

/* Initialize/reset tracker state. */
void a650_hazard_init(a650_hazard_tracker_t *t);

/*
 * Record an upcoming access to `bo_handle` for `pending_fence` (which may be 0
 * if not yet assigned; `a650_hazard_commit_fence` stamps the actual fence).
 * Returns the minimal barrier bitmask required before the draw/dispatch/blit.
 */
uint32_t a650_hazard_track_bo(a650_hazard_tracker_t *t,
                              uint32_t bo_handle,
                              uint32_t access_flags,
                              uint32_t current_fence,
                              uint32_t *wait_fence_out);

/* Register a submitted hardware fence in the inflight ring. */
int a650_hazard_submit_fence(a650_hazard_tracker_t *t,
                             uint32_t fence,
                             uint32_t bo_count,
                             uint64_t submit_ns,
                             uint8_t is_scanout);

/*
 * Retire all inflight fences <= `completed_fence` and prune stale BO slots
 * whose last read/write fences are already retired.
 * Returns number of newly retired inflight entries.
 */
uint32_t a650_hazard_retire_fence(a650_hazard_tracker_t *t, uint32_t completed_fence);

/*
 * Record a fence wait timeout. Returns 1 when consecutive timeouts reach
 * A650_HAZARD_TIMEOUT_LIMIT and the caller should trigger GPU recovery/reset.
 */
int a650_hazard_note_timeout(a650_hazard_tracker_t *t, uint32_t timed_out_fence);

/* Remove a closed BO handle from the tracker table. */
void a650_hazard_forget_bo(a650_hazard_tracker_t *t, uint32_t bo_handle);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_HAZARD_TRACKER_H */
