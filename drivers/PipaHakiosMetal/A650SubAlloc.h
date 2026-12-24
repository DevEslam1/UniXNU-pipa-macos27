// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Adreno 650 Userland Slab/Ring Sub-Allocator (`A650SubAlloc`).
// Eliminates per-buffer / per-descriptor userptr IOMMU map/unmap syscalls on 4 KiB pages
// (critical on Kryo 585 under SW-PAC where kernel/ObjC transitions carry higher overhead).
#ifndef PIPA_A650_SUBALLOC_H
#define PIPA_A650_SUBALLOC_H

#include <stddef.h>
#include <stdint.h>

#include "PipaHakiosMetal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define A650_SUBALLOC_MAX_SLABS         8u
#define A650_SUBALLOC_DEFAULT_SLAB_SZ   (4u * 1024u * 1024u)  // 4 MiB per slab (4 KiB aligned)
#define A650_SUBALLOC_MAX_ITEM_SZ       (256u * 1024u)        // Items <= 256 KiB sub-allocated

typedef struct a650_suballoc_slab {
    pipa_hm_bo_t bo;
    uint8_t     *cpu_base;
    size_t       capacity;
    size_t       offset;
    uint32_t     last_fence;
    uint8_t      active;
    uint8_t      dirty;
} a650_suballoc_slab_t;

typedef struct a650_suballoc_slice {
    uint32_t     slab_index;
    pipa_hm_bo_t bo;          // Backing slab BO (for pipa_hm_cmd_use_bo)
    void        *cpu_ptr;
    uint64_t     gpu_iova;
    size_t       offset;
    size_t       size;
} a650_suballoc_slice_t;

typedef struct a650_suballoc {
    pipa_hm_device_t    *dev;
    size_t               slab_size;
    uint32_t             max_slabs;
    uint32_t             slab_count;
    uint32_t             cur_slab;
    uint64_t             total_allocs;
    uint64_t             slab_recycles;
    a650_suballoc_slab_t slabs[A650_SUBALLOC_MAX_SLABS];
} a650_suballoc_t;

// Initialize a userland sub-allocator arena (slab_size rounded up to 4 KiB, 0 = 4 MiB default).
int  a650_suballoc_init(a650_suballoc_t *sa, pipa_hm_device_t *dev,
                        size_t slab_size, uint32_t max_slabs);

// Sub-allocate `size` bytes with power-of-2 `align` (e.g., 16, 64, 256) with zero syscalls
// when current slab has space. Allocates/recycles a slab automatically when full.
int  a650_suballoc_alloc(a650_suballoc_t *sa, size_t size, size_t align,
                         a650_suballoc_slice_t *out);

// Tag the currently active slab with the latest submitted GPU fence so it can be recycled
// once `a650_suballoc_retire_fence(completed_fence)` advances past it.
void a650_suballoc_mark_fence(a650_suballoc_t *sa, uint32_t fence);

// Reset offset to 0 on any full/non-current slab whose `last_fence <= completed_fence`.
uint32_t a650_suballoc_retire_fence(a650_suballoc_t *sa, uint32_t completed_fence);

// Close all backing userptr BOs first, then free their aligned CPU backing memory.
void a650_suballoc_destroy(a650_suballoc_t *sa);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_A650_SUBALLOC_H
