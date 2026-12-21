// SPDX-License-Identifier: MIT
// Adreno 650 (SM8250) UBWC 4.0 layout calculator and DPU v6.0 direct zero-copy scanout validator.
// Cross-verified against UniXNU-pipa `package/Dpu6BackendBoard.h`, `A650MetalBoard.h`, and Mesa freedreno.
#ifndef PIPA_A650_UBWC_SCANOUT_H
#define PIPA_A650_UBWC_SCANOUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_UBWC_VERSION           4u
#define A650_UBWC_HIGHEST_BANK_BIT  16u
#define A650_UBWC_SWIZZLE           6u   /* L2 + L3 */
#define A650_UBWC_MACROTILE_MODE    1u   /* 8-channel */
#define A650_UBWC_PIXEL_OFF_ALIGN   4096u
#define A650_UBWC_PIXEL_PITCH_ALIGN 256u
#define A650_UBWC_FLAG_PITCH_ALIGN  64u
#define A650_UBWC_MAX_TOTAL_BYTES   (64u << 20)

/* DPU v6.0 SM8250 hardware anchors (Dpu6BackendBoard.h) */
#define A650_DPU6_CTL0_FLUSH        0x01018u
#define A650_DPU6_SMMU_CB4_SID      0x820u
#define A650_DPU6_SMMU_SID_MASK     0x402u

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t bpp_bytes;        /* 4 (BGRA8/XR10) or 8 (RGBA16F) */
    uint32_t ubwc_version;
    uint32_t highest_bank_bit;
    uint32_t ubwc_swizzle;
    uint32_t macrotile_mode;
    uint32_t flag_pitch;       /* 64B aligned */
    uint32_t flag_height;
    uint32_t pixel_offset;     /* 4096B aligned */
    uint32_t pixel_pitch;      /* 256B aligned */
    uint32_t total_bytes;      /* 4096B aligned, <= 64 MiB */
    uint8_t  dpu6_scanout_ok;  /* 1 if valid for direct zero-copy DPU v6.0 scanout */
    uint8_t  _pad[3];
} a650_ubwc4_layout_t;

int a650_ubwc4_compute_layout(uint32_t width, uint32_t height, uint32_t bpp_bytes,
                              a650_ubwc4_layout_t *out);
int a650_ubwc4_validate_for_dpu6(const a650_ubwc4_layout_t *l);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_UBWC_SCANOUT_H */
