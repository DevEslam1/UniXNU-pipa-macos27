// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
#define _POSIX_C_SOURCE 200809L
#include "A650SubAlloc.h"

#include <stdlib.h>
#include <string.h>

static int is_pow2(size_t v) {
    return v != 0u && (v & (v - 1u)) == 0u;
}

static size_t align_up_sz(size_t v, size_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static int sa_grow_slab(a650_suballoc_t *sa) {
    if (sa->slab_count >= sa->max_slabs) return -12;  // -ENOMEM
    void *mem = NULL;
    if (posix_memalign(&mem, 4096u, sa->slab_size) != 0 || !mem) return -12;
    memset(mem, 0, sa->slab_size);

    pipa_hm_bo_t bo;
    memset(&bo, 0, sizeof(bo));
    int rc = pipa_hm_bo_import_userptr(sa->dev, (uint64_t)(uintptr_t)mem,
                                       (uint64_t)sa->slab_size, 0u, &bo);
    if (rc != 0) {
        free(mem);
        return rc;
    }

    uint32_t idx = sa->slab_count++;
    a650_suballoc_slab_t *s = &sa->slabs[idx];
    s->bo         = bo;
    s->cpu_base   = (uint8_t *)mem;
    s->capacity   = sa->slab_size;
    s->offset     = 0u;
    s->last_fence = 0u;
    s->active     = 1u;
    sa->cur_slab  = idx;
    return 0;
}

int a650_suballoc_init(a650_suballoc_t *sa, pipa_hm_device_t *dev,
                       size_t slab_size, uint32_t max_slabs) {
    if (!sa || !dev) return -22;
    memset(sa, 0, sizeof(*sa));
    sa->dev = dev;
    if (slab_size == 0u) slab_size = A650_SUBALLOC_DEFAULT_SLAB_SZ;
    sa->slab_size = align_up_sz(slab_size, 4096u);
    if (max_slabs == 0u || max_slabs > A650_SUBALLOC_MAX_SLABS) {
        max_slabs = A650_SUBALLOC_MAX_SLABS;
    }
    sa->max_slabs = max_slabs;
    return 0;
}

int a650_suballoc_alloc(a650_suballoc_t *sa, size_t size, size_t align,
                        a650_suballoc_slice_t *out) {
    if (!sa || !out || size == 0u || size > sa->slab_size) return -22;
    if (align < 16u) align = 16u;
    if (align > 4096u || !is_pow2(align)) return -22;

    // 1. Try current slab first (O(1) fast path, zero syscalls).
    if (sa->slab_count > 0u) {
        a650_suballoc_slab_t *cur = &sa->slabs[sa->cur_slab];
        size_t off = align_up_sz(cur->offset, align);
        if (off + size <= cur->capacity) {
            cur->offset = off + size;
            cur->dirty  = 1u;
            out->slab_index = sa->cur_slab;
            out->bo         = cur->bo;
            out->cpu_ptr    = cur->cpu_base + off;
            out->gpu_iova   = cur->bo.iova + (uint64_t)off;
            out->offset     = off;
            out->size       = size;
            sa->total_allocs++;
            return 0;
        }
    }

    // 2. Look for any already-retired empty slab to reuse (zero syscalls).
    for (uint32_t i = 0u; i < sa->slab_count; ++i) {
        if (sa->slabs[i].active && sa->slabs[i].offset == 0u) {
            sa->cur_slab = i;
            sa->slab_recycles++;
            a650_suballoc_slab_t *s = &sa->slabs[i];
            s->offset = size;
            s->dirty  = 1u;
            out->slab_index = i;
            out->bo         = s->bo;
            out->cpu_ptr    = s->cpu_base;
            out->gpu_iova   = s->bo.iova;
            out->offset     = 0u;
            out->size       = size;
            sa->total_allocs++;
            return 0;
        }
    }

    // 3. Allocate a new slab from the kernel bridge if under max_slabs.
    int rc = sa_grow_slab(sa);
    if (rc != 0) return rc;

    a650_suballoc_slab_t *s = &sa->slabs[sa->cur_slab];
    s->offset = size;
    s->dirty  = 1u;
    out->slab_index = sa->cur_slab;
    out->bo         = s->bo;
    out->cpu_ptr    = s->cpu_base;
    out->gpu_iova   = s->bo.iova;
    out->offset     = 0u;
    out->size       = size;
    sa->total_allocs++;
    return 0;
}

void a650_suballoc_mark_fence(a650_suballoc_t *sa, uint32_t fence) {
    if (!sa || sa->slab_count == 0u || fence == 0u) return;
    for (uint32_t i = 0u; i < sa->slab_count; ++i) {
        a650_suballoc_slab_t *s = &sa->slabs[i];
        if (!s->active || (!s->dirty && i != sa->cur_slab)) continue;
        if (s->offset == 0u && !s->dirty) continue;
        if (s->last_fence == 0u || (int32_t)(fence - s->last_fence) > 0) {
            s->last_fence = fence;
        }
        s->dirty = 0u;
    }
}

uint32_t a650_suballoc_retire_fence(a650_suballoc_t *sa, uint32_t completed_fence) {
    if (!sa || completed_fence == 0u) return 0u;
    uint32_t retired = 0u;
    for (uint32_t i = 0u; i < sa->slab_count; ++i) {
        a650_suballoc_slab_t *s = &sa->slabs[i];
        if (!s->active || s->offset == 0u) continue;
        if (s->last_fence != 0u && (int32_t)(completed_fence - s->last_fence) >= 0) {
            s->offset = 0u;
            s->last_fence = 0u;
            s->dirty = 0u;
            retired++;
        }
    }
    return retired;
}

void a650_suballoc_destroy(a650_suballoc_t *sa) {
    if (!sa) return;
    for (uint32_t i = 0u; i < sa->slab_count; ++i) {
        a650_suballoc_slab_t *s = &sa->slabs[i];
        if (s->active) {
            // Strictly close GPU BO before freeing userptr CPU backing memory.
            if (sa->dev && s->bo.handle != 0u) {
                pipa_hm_bo_close(sa->dev, &s->bo);
            }
            free(s->cpu_base);
            s->cpu_base = NULL;
            s->active   = 0u;
        }
    }
    sa->slab_count = 0u;
    sa->cur_slab   = 0u;
}
