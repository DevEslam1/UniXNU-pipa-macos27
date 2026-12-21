// SPDX-License-Identifier: MIT
// Adreno 650 (SM8250) UBWC 4.0 layout calculator & DPU v6.0 direct scanout validator.
#include "A650UbwcScanout.h"
#include <string.h>

static inline uint32_t align_u32(uint32_t v, uint32_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

int a650_ubwc4_compute_layout(uint32_t width, uint32_t height, uint32_t bpp_bytes,
                              a650_ubwc4_layout_t *out) {
    if (!out || width == 0u || height == 0u || width > 16384u || height > 16384u) return -22;
    if (bpp_bytes != 4u && bpp_bytes != 8u) return -22;

    memset(out, 0, sizeof(*out));
    out->width = width;
    out->height = height;
    out->bpp_bytes = bpp_bytes;
    out->ubwc_version = A650_UBWC_VERSION;
    out->highest_bank_bit = A650_UBWC_HIGHEST_BANK_BIT;
    out->ubwc_swizzle = A650_UBWC_SWIZZLE;
    out->macrotile_mode = A650_UBWC_MACROTILE_MODE;

    /* UBWC 4.0 block geometry: 16x4 for 32bpp, 8x4 for 64bpp (Mesa freedreno fdl6_layout.c). */
    const uint32_t blk_w = (bpp_bytes == 4u) ? 16u : 8u;
    const uint32_t blk_h = 4u;
    const uint32_t tiles_w = (width + blk_w - 1u) / blk_w;
    const uint32_t tiles_h = (height + blk_h - 1u) / blk_h;

    out->flag_pitch = align_u32(tiles_w, A650_UBWC_FLAG_PITCH_ALIGN);
    out->flag_height = align_u32(tiles_h, 16u);
    uint64_t flag_bytes = (uint64_t)out->flag_pitch * (uint64_t)out->flag_height;
    uint64_t pixel_off = (flag_bytes + A650_UBWC_PIXEL_OFF_ALIGN - 1ULL) &
                         ~((uint64_t)A650_UBWC_PIXEL_OFF_ALIGN - 1ULL);
    if (pixel_off < A650_UBWC_PIXEL_OFF_ALIGN) pixel_off = A650_UBWC_PIXEL_OFF_ALIGN;

    const uint32_t aligned_h = align_u32(height, 16u);
    out->pixel_pitch = align_u32(width * bpp_bytes, A650_UBWC_PIXEL_PITCH_ALIGN);
    uint64_t pixel_bytes = (uint64_t)out->pixel_pitch * (uint64_t)aligned_h;
    uint64_t total = (pixel_off + pixel_bytes + 4095ULL) & ~4095ULL;
    if (total > A650_UBWC_MAX_TOTAL_BYTES) return -27; /* -EFBIG */

    out->pixel_offset = (uint32_t)pixel_off;
    out->total_bytes = (uint32_t)total;
    out->dpu6_scanout_ok = (a650_ubwc4_validate_for_dpu6(out) == 0) ? 1u : 0u;
    return 0;
}

int a650_ubwc4_validate_for_dpu6(const a650_ubwc4_layout_t *l) {
    if (!l) return -22;
    if (l->ubwc_version != A650_UBWC_VERSION) return -22;
    if (l->highest_bank_bit != A650_UBWC_HIGHEST_BANK_BIT) return -22;
    if (l->ubwc_swizzle != A650_UBWC_SWIZZLE) return -22;
    if (l->macrotile_mode != A650_UBWC_MACROTILE_MODE) return -22;
    if (l->total_bytes == 0u || l->total_bytes > A650_UBWC_MAX_TOTAL_BYTES) return -22;
    if (l->pixel_offset < A650_UBWC_PIXEL_OFF_ALIGN || l->pixel_offset >= l->total_bytes) return -22;
    if ((l->pixel_offset & (A650_UBWC_PIXEL_OFF_ALIGN - 1u)) != 0u) return -22;
    if ((l->pixel_pitch % A650_UBWC_PIXEL_PITCH_ALIGN) != 0u) return -22;
    if ((l->flag_pitch % A650_UBWC_FLAG_PITCH_ALIGN) != 0u) return -22;
    return 0;
}
