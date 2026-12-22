// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 O(1) IOSurface registry, Adreno 650 64B-pitch shadow-backing planner,
// and seed-tracked cache-clean state machine for Xiaomi Pad 6 (`pipa`, SM8250).
#ifndef PIPA_IOSURFACE_TABLE_H
#define PIPA_IOSURFACE_TABLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIPA_IOSURFACE_SLOTS            256u  /* power of two */
#define PIPA_IOSURFACE_MASK             (PIPA_IOSURFACE_SLOTS - 1u)
#define PIPA_A650_TEX_PITCH_ALIGN       64u   /* Adreno 650 linear TPL1/RB pitch alignment */
#define PIPA_A650_SHADOW_PITCH_MIN      32u   /* NativeMetal 32B-pitch shadow compatibility */
#define PIPA_A650_PAGE_ALIGN            4096u

/* Supported FourCC pixel formats on pipa Direct Metal */
#define PIPA_FOURCC_BGRA                0x42475241u  /* 'BGRA' (32 bpp) */
#define PIPA_FOURCC_RGBA                0x52474241u  /* 'RGBA' (32 bpp) */
#define PIPA_FOURCC_RGHA                0x52476841u  /* 'RGhA' (RGBA16F, 64 bpp) */
#define PIPA_FOURCC_XR10                0x77333072u  /* 'w30r' (BGR10_XR, 32 bpp single-plane) */
#define PIPA_FOURCC_XR10_B3A8           0x62336138u  /* 'b3a8' (BGR10XR, 32 bpp plane-0, matches DPU6_FMT_XR10) */

typedef struct {
    uint32_t surface_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t fourcc;
    uint32_t seed;
    uint32_t last_cleaned_seed;
    uint8_t  occupied;
    uint8_t  is_contiguous;
    uint8_t  _pad[2];
    uint64_t phys_addr;
    uint64_t size;
    void    *backing;
} pipa_iosurface_entry_t;

typedef struct {
    uint8_t  needs_shadow;     /* 0 = direct zero-copy; 1 = allocate aligned GPU shadow */
    uint8_t  bpp_bytes;        /* 4 for BGRA/RGBA/XR10, 8 for RGhA */
    uint8_t  _pad[2];
    uint32_t src_pitch;
    uint32_t gpu_pitch;        /* 64-byte aligned for Adreno 650 TPL1/RB */
    uint64_t gpu_size;         /* 4 KiB page-aligned total backing bytes */
} pipa_iosurface_shadow_plan_t;

typedef struct {
    pipa_iosurface_entry_t slots[PIPA_IOSURFACE_SLOTS];
    uint32_t               active_count;
    uint64_t               lookup_hits;
    uint64_t               lookup_misses;
    uint64_t               cache_cleans_skipped;
} pipa_iosurface_table_t;

void pipa_iosurface_table_init(pipa_iosurface_table_t *tbl);

/* Return bytes-per-pixel for supported FourCC (0 if unsupported). */
uint8_t pipa_iosurface_fourcc_bpp(uint32_t fourcc);

/* Register or update an IOSurface entry by surface_id (validates geometry & FourCC). */
int pipa_iosurface_table_register(pipa_iosurface_table_t *tbl,
                                  uint32_t surface_id,
                                  uint64_t phys_addr,
                                  uint64_t size,
                                  uint32_t width,
                                  uint32_t height,
                                  uint32_t pitch,
                                  uint32_t fourcc,
                                  uint32_t seed,
                                  uint8_t is_contiguous,
                                  void *backing);

/* Lookup an IOSurface entry by surface_id (returns 0 on hit, -2 / -ENOENT on miss). */
int pipa_iosurface_table_lookup(pipa_iosurface_table_t *tbl,
                                uint32_t surface_id,
                                pipa_iosurface_entry_t *out);

/* Remove an IOSurface entry when destroyed. */
int pipa_iosurface_table_unregister(pipa_iosurface_table_t *tbl, uint32_t surface_id);

/* Compute whether Adreno 650 can scan/sample zero-copy or needs a 64B-pitch shadow buffer. */
int pipa_iosurface_plan_shadow(const pipa_iosurface_entry_t *entry,
                               pipa_iosurface_shadow_plan_t *plan_out);

/*
 * Seed-tracked cache clean gate (SM8250 Safety Rule: explicit flush_dcache64 on dirty seeds,
 * never hardware IO-coherency). Returns 1 if CPU->GPU cache clean is required, 0 if skipped.
 */
int pipa_iosurface_needs_cache_clean(pipa_iosurface_table_t *tbl,
                                     uint32_t surface_id,
                                     uint32_t current_seed);
void pipa_iosurface_mark_cleaned(pipa_iosurface_table_t *tbl,
                                 uint32_t surface_id,
                                 uint32_t cleaned_seed);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_IOSURFACE_TABLE_H */
