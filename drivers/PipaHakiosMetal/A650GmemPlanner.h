// SPDX-License-Identifier: MIT
// Adreno 650 (a6xx_gen3, 1152 KiB GMEM, 3 CCUs, 96x16 tiles) GMEM binning, VSC,
// dirty-rect RB_RESOLVE, and LRZ planner.
#ifndef PIPA_A650_GMEM_PLANNER_H
#define PIPA_A650_GMEM_PLANNER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_GMEM_TOTAL_BYTES       0x120000u  /* 1152 KiB */
#define A650_CCU_COUNT              3u
#define A650_TILE_ALIGN_W           96u        /* 3 * 32 */
#define A650_TILE_ALIGN_H           16u
#define A650_TILE_MAX_W             1024u      /* A650 (a6xx_gen3) hardware max bin width */
#define A650_TILE_MAX_H             1024u      /* A650 (a6xx_gen3) hardware max bin height */
#define A650_VSC_PIPES_MAX          32u
#define A650_GMEM_COLOR_OFFSET_ALIGN 0x4000u   /* 16 KiB CCU alignment */

typedef struct {
    uint32_t x, y, w, h;
} a650_rect_t;

typedef struct {
    uint32_t fb_width;
    uint32_t fb_height;
    uint32_t color_cpp;        /* 4 (BGRA8) or 8 (RGBA16F) */
    uint32_t depth_cpp;        /* 0 or 4 (D32F/D24S8) */
    uint32_t msaa_samples;     /* 1 or 4 */
    uint32_t draw_count;
    uint8_t  has_dirty_rect;
    uint8_t  allow_lrz;
    uint8_t  _pad[2];
    a650_rect_t dirty_rect;
} a650_gmem_pass_desc_t;

typedef struct {
    uint8_t  use_gmem;         /* 1 = GMEM binning; 0 = Sysmem bypass */
    uint8_t  use_vsc;          /* 1 = Visibility Stream Compression enabled */
    uint8_t  use_lrz;          /* 1 = Low-Resolution Z pre-pass enabled */
    uint8_t  partial_resolve;  /* 1 = clipped to dirty_rect tiles only */
    uint32_t bin_w;            /* multiple of 96 */
    uint32_t bin_h;            /* multiple of 16 */
    uint32_t nbins_x;
    uint32_t nbins_y;
    uint32_t first_bin_x;
    uint32_t last_bin_x;       /* inclusive */
    uint32_t first_bin_y;
    uint32_t last_bin_y;       /* inclusive */
    uint32_t active_tile_count;
    uint32_t color_gmem_base;
    uint32_t depth_gmem_base;
    uint32_t gmem_used_bytes;
    uint32_t vsc_buffer_bytes; /* per-pipe visibility stream allocation */
} a650_gmem_plan_t;

int a650_gmem_plan_pass(const a650_gmem_pass_desc_t *desc, a650_gmem_plan_t *plan_out);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_GMEM_PLANNER_H */
