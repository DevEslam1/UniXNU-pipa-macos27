// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11, host-testable, zero-SError SM8250 (DPU v6.0, `pipa`) 4-layer Dual-LM
// multi-layer scanout backend specification (ABI v2 compatible).
//
// Hardware target: Qualcomm SM8250 (SDE 6.0, HW_VERSION 0x60000000), Xiaomi Pad 6 (`pipa`)
//   - Panel topology: 1800x2880@120Hz Dual-DSI (LM0 [0,900) -> PP0 -> DSC0 -> INTF1,
//                     LM1 [900,1800) -> PP1 -> DSC1 -> INTF2)
//   - 8 SSPP pipes: VIG0..3 (0x04000..0x0a000) + DMA0..3 (0x24000..0x2a000)
//   - All 8 pipes support SmartDMA v2 (REC1) and UBWC 4.0 (hbb=16, swizzle=6, macrotile=1)
//   - 11 blend stages on LM0/LM1 (max_linewidth=4096, has_src_split=true)
//
// SM8250 DPU 6.0 safety invariants (strictly NO DPU 9.0-only registers):
//   - NEVER writes CTL_LAYER_EXT4 (+0x0b8)          [DPU >= 9 only]
//   - NEVER writes CTL_FETCH_PIPE_ACTIVE (+0x0fc)   [DPU >= 7 only]
//   - NEVER writes SSPP_CLK_CTRL (+0x330)           [DPU >= 9 only]
//   - NEVER writes SSPP_UBWC_STATIC_CTRL_REC1 (0x1c0) [DPU >= 8 only]
//   - NEVER sets CTL_FLUSH BIT(31) without active-CTL INTF flush
//   - Enforces SM8250 patch 0213 linear DANGER_LUT=0x000000ff / SAFE_LUT=0x0000fff0
//   - Enforces src_split pipe-priority invariant: pipePriority(left) < pipePriority(right)
//   - Every MMIO read/write goes through dpu6_guarded_rd32 / dpu6_guarded_wr32 (zero SError)
#ifndef PIPA_DPU6_MULTI_LAYER_BOARD_H
#define PIPA_DPU6_MULTI_LAYER_BOARD_H

#include "Dpu6BackendBoard.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. SM8250 DPU v6.0 Multi-Layer Catalog & Register Offsets
// ============================================================================
#define DPU6_ML_MAX_LAYERS          4u
#define DPU6_ML_MAX_REQUESTS        8u   // Up to 4 layers x 2 LMs
#define DPU6_ML_PIPE_COUNT          8u   // VIG0..3 + DMA0..3 (no DMA4/5 on SM8250)
#define DPU6_ML_MAX_BLEND_STAGES    11u  // SM8250 LM0/LM1 have 11 stages
#define DPU6_ML_MAX_LINEWIDTH       4096u
#define DPU6_ML_BUSY_MAX_KEYS       12u

// SSPP base offsets (SM8250 dpu_6_0_sm8250.h)
#define DPU6_VIG2_OFF               0x08000u
#define DPU6_VIG3_OFF               0x0a000u
#define DPU6_DMA0_OFF               0x24000u
#define DPU6_DMA1_OFF               0x26000u
#define DPU6_DMA2_OFF               0x28000u
#define DPU6_DMA3_OFF               0x2a000u

// Extended SSPP register offsets (all verified on SM8250 DPU 6.0)
#define DPU6_SSPP_SRC_IMG_SIZE      0x004u
#define DPU6_SSPP_OUT_SIZE          0x00cu
#define DPU6_SSPP_OUT_XY            0x010u
#define DPU6_SSPP_SRC1_ADDR         0x018u
#define DPU6_SSPP_SRC3_ADDR         0x020u
#define DPU6_SSPP_CONST_COLOR       0x03cu
#define DPU6_SSPP_QOS_CTRL          0x06cu
#define DPU6_SSPP_CREQ_LUT0         0x074u
#define DPU6_SSPP_CREQ_LUT1         0x078u
#define DPU6_SSPP_SW_PIX_EXT_C0_LR  0x100u
#define DPU6_SSPP_SW_PIX_EXT_C0_TB  0x104u
#define DPU6_SSPP_SW_PIX_EXT_C0_REQ 0x108u
#define DPU6_SSPP_SW_PIX_EXT_C1_LR  0x110u
#define DPU6_SSPP_SW_PIX_EXT_C1_TB  0x114u
#define DPU6_SSPP_SW_PIX_EXT_C1_REQ 0x118u
#define DPU6_SSPP_SW_PIX_EXT_C3_LR  0x120u
#define DPU6_SSPP_SW_PIX_EXT_C3_TB  0x124u
#define DPU6_SSPP_SW_PIX_EXT_C3_REQ 0x128u
#define DPU6_SSPP_CDP_CNTL_REC1     0x13cu
#define DPU6_SSPP_REC1_OUT_SIZE     0x160u
#define DPU6_SSPP_REC1_OUT_XY       0x164u
#define DPU6_SSPP_REC1_SRC_XY       0x168u
#define DPU6_SSPP_REC1_SRC_SIZE     0x16cu
#define DPU6_SSPP_MULTIRECT_OPMODE  0x170u
#define DPU6_SSPP_REC1_SRC_FORMAT   0x174u
#define DPU6_SSPP_REC1_UNPACK_PAT   0x178u
#define DPU6_SSPP_REC1_SRC_OP_MODE  0x17cu

// SSPP_MULTIRECT_OPMODE values (dpu_hw_sspp.c)
#define DPU6_MULTIRECT_OFF          0x0u
#define DPU6_MULTIRECT_PARALLEL     0x3u  // REC0_EN | REC1_EN
#define DPU6_MULTIRECT_TIME_MX      0x7u  // REC0_EN | REC1_EN | TIME_MX_EN

// CTL0 (0x01000) layer staging registers (SM8250 DPU 6.0 stops at EXT3)
#define DPU6_CTL_LAYER_REL(lm)      (0x000u + (uint32_t)(lm) * 4u)
#define DPU6_CTL_LAYER_EXT_REL(lm)  (0x040u + (uint32_t)(lm) * 4u)
#define DPU6_CTL_LAYER_EXT2_REL(lm) (0x070u + (uint32_t)(lm) * 4u)
#define DPU6_CTL_LAYER_EXT3_REL(lm) (0x0a0u + (uint32_t)(lm) * 4u)
#define DPU6_CTL_MIXER_BORDER_OUT   (1u << 24)

// CTL0_FLUSH (0x01018) bit assignments for SM8250 DPU 6.0
#define DPU6_CTL_FLUSH_VIG2         (1u << 2)
#define DPU6_CTL_FLUSH_VIG3         (1u << 18)
#define DPU6_CTL_FLUSH_DMA0         (1u << 11)
#define DPU6_CTL_FLUSH_DMA1         (1u << 12)
#define DPU6_CTL_FLUSH_DMA2         (1u << 24)
#define DPU6_CTL_FLUSH_DMA3         (1u << 25)
#define DPU6_CTL_FLUSH_LM0          (1u << 6)
#define DPU6_CTL_FLUSH_LM1          (1u << 7)
#define DPU6_CTL_FLUSH_CTL          (1u << 17)

// Layer Mixer LM0 (0x44000) and LM1 (0x45000)
#define DPU6_LM0_OFF                0x44000u
#define DPU6_LM1_OFF                0x45000u
#define DPU6_LM_OP_MODE             0x000u
#define DPU6_LM_SPLIT_LEFT_RIGHT    (1u << 31)
#define DPU6_LM_OUT_SIZE            0x004u
#define DPU6_LM_BORDER_COLOR_0      0x008u  // G[11:0] | (B[11:0] << 16)
#define DPU6_LM_BORDER_COLOR_1      0x010u  // R[11:0] | (A[11:0] << 16)
#define DPU6_LM_BLEND_BASE          0x020u
#define DPU6_LM_BLEND_STRIDE        0x018u
#define DPU6_LM_BLEND_OP_OFF        0x000u
#define DPU6_LM_BLEND_CONST_A_OFF   0x004u
#define DPU6_LM_BLEND_OPAQUE        0x00000100u  // FG=1, BG=0
#define DPU6_LM_BLEND_PREMULT_OVER  0x00000600u  // FG=1, BG=(1-FG_alpha)
#define DPU6_LM_BLEND_CONST_A_FULL  0x00ff0000u  // FG_ALPHA=0xff

// Blend modes for dpu6_ml_layer_t
#define DPU6_ML_BLEND_OPAQUE        0u
#define DPU6_ML_BLEND_PREMULT       1u

// SmartDMA v2 multirect modes
#define DPU6_ML_MR_NONE             0u
#define DPU6_ML_MR_PARALLEL         1u
#define DPU6_ML_MR_TIME_MX          2u

typedef enum dpu6_pipe_id {
    DPU6_PIPE_VIG0 = 0,
    DPU6_PIPE_VIG1 = 1,
    DPU6_PIPE_VIG2 = 2,
    DPU6_PIPE_VIG3 = 3,
    DPU6_PIPE_DMA0 = 4,
    DPU6_PIPE_DMA1 = 5,
    DPU6_PIPE_DMA2 = 6,
    DPU6_PIPE_DMA3 = 7,
} dpu6_pipe_id_t;

static inline uint32_t dpu6_pipe_base(unsigned pipe) {
    static const uint32_t kBases[DPU6_ML_PIPE_COUNT] = {
        DPU6_VIG0_OFF, DPU6_VIG1_OFF, DPU6_VIG2_OFF, DPU6_VIG3_OFF,
        DPU6_DMA0_OFF, DPU6_DMA1_OFF, DPU6_DMA2_OFF, DPU6_DMA3_OFF
    };
    return (pipe < DPU6_ML_PIPE_COUNT) ? kBases[pipe] : 0u;
}

static inline uint32_t dpu6_pipe_flush_bit(unsigned pipe) {
    static const uint32_t kFlush[DPU6_ML_PIPE_COUNT] = {
        DPU6_CTL_FLUSH_VIG0, DPU6_CTL_FLUSH_VIG1, DPU6_CTL_FLUSH_VIG2, DPU6_CTL_FLUSH_VIG3,
        DPU6_CTL_FLUSH_DMA0, DPU6_CTL_FLUSH_DMA1, DPU6_CTL_FLUSH_DMA2, DPU6_CTL_FLUSH_DMA3
    };
    return (pipe < DPU6_ML_PIPE_COUNT) ? kFlush[pipe] : 0u;
}

// SM8250 DPU 6.0 src_split pipe priority: DMA0..3 = 1..4, VIG0..3 = 5..8.
// Hardware requires pipePriority(left) < pipePriority(right) for any stage split across LM0+LM1.
static inline uint32_t dpu6_pipe_priority(unsigned pipe) {
    static const uint32_t kPrio[DPU6_ML_PIPE_COUNT] = {
        5u, 6u, 7u, 8u,  // VIG0..3
        1u, 2u, 3u, 4u   // DMA0..3
    };
    return (pipe < DPU6_ML_PIPE_COUNT) ? kPrio[pipe] : 0u;
}

static inline uint32_t dpu6_lm_base(unsigned lm) {
    return (lm == 0u) ? DPU6_LM0_OFF : DPU6_LM1_OFF;
}

static inline uint32_t dpu6_pack_wh(uint32_t w, uint32_t h) {
    return ((h & 0xffffu) << 16) | (w & 0xffffu);
}

static inline uint32_t dpu6_pack_xy(uint32_t x, uint32_t y) {
    return ((y & 0xffffu) << 16) | (x & 0xffffu);
}

static inline uint32_t dpu6_expand_8_to_12(uint32_t c8) {
    c8 &= 0xffu;
    return (c8 << 4) | (c8 >> 4);
}

// ============================================================================
// 2. Data Structures
// ============================================================================
typedef struct dpu6_ml_layer {
    uint8_t  active;
    uint8_t  blend_mode;   // DPU6_ML_BLEND_OPAQUE or DPU6_ML_BLEND_PREMULT
    uint16_t reserved;
    uint64_t iova;
    uint32_t stride;
    uint32_t format;       // DPU6_FMT_BGRA8 or XR10 FourCC
    uint32_t sx;
    uint32_t sy;
    uint32_t sw;
    uint32_t sh;
    uint32_t dx;
    uint32_t dy;
    uint32_t dw;
    uint32_t dh;
    dpu6_ubwc_info_t ubwc;
} dpu6_ml_layer_t;

typedef struct dpu6_ml_pipe_req {
    uint8_t  layer_idx;
    uint8_t  lm;             // 0 = left LM0, 1 = right LM1
    uint8_t  stage;          // 0..3
    uint8_t  pipe;           // dpu6_pipe_id_t (0..7)
    uint8_t  multirect_idx;  // 0 = REC0, 1 = REC1
    uint8_t  multirect_mode; // DPU6_ML_MR_NONE / PARALLEL / TIME_MX
    uint16_t reserved;
    uint32_t sx;
    uint32_t sy;
    uint32_t sw;
    uint32_t sh;
    uint32_t dx;             // LM-local x when !src_split, full-panel x when src_split
    uint32_t dy;
    uint32_t dw;
    uint32_t dh;
    uint64_t iova;
    uint32_t stride;
    uint32_t format;
    dpu6_ubwc_info_t ubwc;
} dpu6_ml_pipe_req_t;

typedef struct dpu6_ml_plan {
    uint32_t req_count;
    dpu6_ml_pipe_req_t reqs[DPU6_ML_MAX_REQUESTS];
    uint32_t stage_count;
    uint8_t  stage_blend[DPU6_ML_MAX_LAYERS];
    uint32_t active_pipe_mask;
    uint32_t ubwc_pipe_mask;
    uint32_t flush_mask;
    uint8_t  src_split;
    uint8_t  smartdma_used;
    uint16_t reserved;
} dpu6_ml_plan_t;

typedef struct dpu6_ml_surface_key {
    uint64_t handle;
    uint64_t anchor_pa;
    uint32_t iova;
    uint32_t reserved;
} dpu6_ml_surface_key_t;

typedef struct dpu6_ml_busy_tracker {
    dpu6_ml_surface_key_t preparing[DPU6_ML_MAX_LAYERS];
    uint32_t preparing_count;
    dpu6_ml_surface_key_t armed[DPU6_ML_MAX_LAYERS];
    uint32_t armed_count;
    dpu6_ml_surface_key_t shown[DPU6_ML_MAX_LAYERS];
    uint32_t shown_count;
} dpu6_ml_busy_tracker_t;

typedef struct dpu6_ml_state {
    uint8_t  initialized;
    uint8_t  src_split;
    uint8_t  has_last_plan;
    uint8_t  reserved;
    uint32_t panel_w;
    uint32_t panel_h;
    uint32_t slice_w;
    uint32_t saved_vig0_fmt;
    uint32_t saved_vig0_unpack;
    uint32_t saved_vig0_op;
    uint32_t saved_vig0_qos;
    uint32_t saved_vig0_creq0;
    uint32_t saved_vig0_creq1;
    uint32_t saved_vig0_cdp;
    uint32_t pipe_inited_mask;
    uint32_t active_pipe_mask;
    uint32_t ubwc_pipe_mask;
    uint32_t last_flush_mask;
    uint32_t last_bg_argb;
    dpu6_ml_plan_t last_plan;
    dpu6_ml_busy_tracker_t busy;
} dpu6_ml_state_t;

// ============================================================================
// 3. Initialization & Validation
// ============================================================================
static inline int dpu6_ml_init(dpu6_ml_state_t *st,
                               dpu6_guard_state_t *g,
                               const dpu6_mmio_ops_t *ops,
                               uint32_t panel_w,
                               uint32_t panel_h) {
    if (!st || panel_w == 0u || (panel_w & 1u) != 0u || panel_w > DPU6_ML_MAX_LINEWIDTH ||
        panel_h == 0u || panel_h > DPU6_PANEL_HEIGHT) {
        return -22;
    }
    if (!dpu6_guard_ready(g) || !ops || !ops->rd32) {
        if (g) g->writes_blocked++;
        return -13;
    }

    uint32_t vig0_fmt = 0u, vig0_unpack = 0u, vig0_op = 0u;
    uint32_t vig0_qos = 0u, vig0_creq0 = 0u, vig0_creq1 = 0u, vig0_cdp = 0u;
    uint32_t vig1_out_xy = 0u, lm1_op_mode = 0u;

    int rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT, &vig0_fmt);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SRC_UNPACK_PATTERN, &vig0_unpack);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE, &vig0_op);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_QOS_CTRL, &vig0_qos);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_CREQ_LUT0, &vig0_creq0);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_CREQ_LUT1, &vig0_creq1);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG0_OFF + DPU6_SSPP_CDP_CNTL, &vig0_cdp);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_VIG1_OFF + DPU6_SSPP_OUT_XY, &vig1_out_xy);
    if (rc == 0) rc = dpu6_guarded_rd32(g, ops, DPU6_LM1_OFF + DPU6_LM_OP_MODE, &lm1_op_mode);
    if (rc != 0) return rc;

    uint32_t slice_w = panel_w / 2u;
    st->initialized = 1u;
    st->panel_w = panel_w;
    st->panel_h = panel_h;
    st->slice_w = slice_w;
    st->src_split = (((vig1_out_xy & 0xffffu) == slice_w) ||
                     ((lm1_op_mode & DPU6_LM_SPLIT_LEFT_RIGHT) != 0u)) ? 1u : 0u;
    st->saved_vig0_fmt = vig0_fmt ? (vig0_fmt & ~DPU6_SRC_FMT_FETCH_MASK) : DPU6_SSPP_FMT_BGRA8888;
    st->saved_vig0_unpack = vig0_unpack ? vig0_unpack : DPU6_SSPP_UNPACK_BGRA;
    st->saved_vig0_op = vig0_op & ~(DPU6_OP_BWC_EN | DPU6_OP_PE_OVERRIDE);
    st->saved_vig0_qos = vig0_qos;
    st->saved_vig0_creq0 = vig0_creq0;
    st->saved_vig0_creq1 = vig0_creq1;
    st->saved_vig0_cdp = vig0_cdp;
    st->pipe_inited_mask = (1u << DPU6_PIPE_VIG0) | (1u << DPU6_PIPE_VIG1);
    st->active_pipe_mask = (1u << DPU6_PIPE_VIG0) | (1u << DPU6_PIPE_VIG1);
    st->ubwc_pipe_mask = 0u;
    st->last_flush_mask = DPU6_CTL_FLUSH_DUAL_VIG;
    st->last_bg_argb = 0xff000000u;
    st->has_last_plan = 0u;
    return 0;
}

static inline int dpu6_ml_validate_layer(const dpu6_ml_layer_t *l,
                                         uint32_t panel_w,
                                         uint32_t panel_h,
                                         int allow_ubwc,
                                         int allow_xr10) {
    if (!l || !l->active) return 0;
    if (l->sw == 0u || l->sh == 0u || l->dw == 0u || l->dh == 0u) return 0;
    // SM8250 QSEED3LITE scaler not programmed on initial bring-up: require 1:1 unscaled.
    if (l->sw != l->dw || l->sh != l->dh) return 0;
    if (l->dx > panel_w || l->dw > panel_w - l->dx) return 0;
    if (l->dy > panel_h || l->dh > panel_h - l->dy) return 0;

    int is_xr10 = dpu6_is_xr10_format(l->format);
    if (l->format != DPU6_FMT_BGRA8 && !(allow_xr10 && is_xr10)) return 0;

    if (l->ubwc.active) {
        if (!allow_ubwc) return 0;
        if (!dpu6_ubwc4_validate(&l->ubwc, l->sx + l->sw, l->sy + l->sh)) return 0;
        if (!dpu6_ubwc4_validate_addr(&l->ubwc, l->iova)) return 0;
        return 1;
    }

    if (l->iova == 0ULL || (l->iova & (DPU6_SSPP_ADDR_ALIGN - 1ULL)) != 0ULL) return 0;
    if (l->iova > 0xffffffffULL) return 0;
    uint32_t min_stride = (l->sx + l->sw) * 4u;
    if (l->stride < min_stride || l->stride > DPU6_SSPP_MAX_STRIDE) return 0;
    if ((l->stride & (DPU6_SSPP_ADDR_ALIGN - 1u)) != 0u) return 0;
    return 1;
}

// ============================================================================
// 4. Dual-LM Planner, SmartDMA v2 Pairing & src_split Pipe-Priority Enforcement
// ============================================================================
// Check if two linear requests on the same LM can share a single SSPP via SmartDMA v2 TIME_MX
// (vertically separated by >= 2 scanlines, matching format, non-UBWC).
static inline int dpu6_ml_can_smartdma_time_mx(const dpu6_ml_pipe_req_t *a,
                                               const dpu6_ml_pipe_req_t *b) {
    if (!a || !b) return 0;
    if (a->lm != b->lm) return 0;
    if (a->ubwc.active || b->ubwc.active) return 0;
    if (a->format != b->format) return 0;
    if (a->multirect_idx != 0u || b->multirect_idx != 0u) return 0;
    if (a->multirect_mode != DPU6_ML_MR_NONE || b->multirect_mode != DPU6_ML_MR_NONE) return 0;
    // Require >= 2 lines vertical gap (SM8250 DPU 6.0 TIME_MX minimum separation)
    if (a->dy + a->dh + 2u <= b->dy) return 1;
    if (b->dy + b->dh + 2u <= a->dy) return 1;
    return 0;
}

// Enforce SM8250 src_split invariant: for every stage that has both an LM0 (left) and LM1 (right)
// request on distinct pipes, pipePriority(left) < pipePriority(right) MUST hold.
static inline void dpu6_ml_enforce_src_split_priority(dpu6_ml_plan_t *plan) {
    if (!plan || !plan->src_split) return;
    for (uint32_t s = 0u; s < plan->stage_count; ++s) {
        int left_idx = -1, right_idx = -1;
        for (uint32_t i = 0u; i < plan->req_count; ++i) {
            if (plan->reqs[i].stage != s) continue;
            if (plan->reqs[i].lm == 0u) left_idx = (int)i;
            else if (plan->reqs[i].lm == 1u) right_idx = (int)i;
        }
        if (left_idx >= 0 && right_idx >= 0) {
            uint8_t lp = plan->reqs[left_idx].pipe;
            uint8_t rp = plan->reqs[right_idx].pipe;
            if (lp != rp && dpu6_pipe_priority(lp) > dpu6_pipe_priority(rp)) {
                plan->reqs[left_idx].pipe = rp;
                plan->reqs[right_idx].pipe = lp;
            }
        }
    }
}

static inline int dpu6_ml_plan(const dpu6_ml_state_t *st,
                               const dpu6_ml_layer_t *layers,
                               uint32_t layer_count,
                               int allow_ubwc,
                               int allow_xr10,
                               dpu6_ml_plan_t *out) {
    if (!st || !layers || !out || layer_count == 0u || layer_count > DPU6_ML_MAX_LAYERS) {
        return -22;
    }
    uint32_t panel_w = st->panel_w ? st->panel_w : DPU6_PANEL_WIDTH;
    uint32_t panel_h = st->panel_h ? st->panel_h : DPU6_PANEL_HEIGHT;
    uint32_t slice_w = st->slice_w ? st->slice_w : (panel_w / 2u);

    out->req_count = 0u;
    out->stage_count = 0u;
    out->active_pipe_mask = 0u;
    out->ubwc_pipe_mask = 0u;
    out->flush_mask = 0u;
    out->src_split = st->src_split;
    out->smartdma_used = 0u;
    out->reserved = 0u;

    // Pipe allocation order per stage:
    //   Stage 0: VIG0 (prio 5) / VIG1 (prio 6) -> preserves UEFI continuous-splash topology
    //   Stage 1: VIG2 (prio 7) / VIG3 (prio 8)
    //   Stage 2: DMA0 (prio 1) / DMA1 (prio 2)
    //   Stage 3: DMA2 (prio 3) / DMA3 (prio 4)
    static const uint8_t kStagePipePair[DPU6_ML_MAX_LAYERS][2] = {
        { DPU6_PIPE_VIG0, DPU6_PIPE_VIG1 },
        { DPU6_PIPE_VIG2, DPU6_PIPE_VIG3 },
        { DPU6_PIPE_DMA0, DPU6_PIPE_DMA1 },
        { DPU6_PIPE_DMA2, DPU6_PIPE_DMA3 },
    };

    for (uint32_t i = 0u; i < layer_count; ++i) {
        const dpu6_ml_layer_t *l = &layers[i];
        if (!dpu6_ml_validate_layer(l, panel_w, panel_h, allow_ubwc, allow_xr10)) {
            return -22;
        }
        uint32_t stage = out->stage_count;
        out->stage_blend[stage] = l->blend_mode;
        out->stage_count++;

        uint32_t x0 = l->dx;
        uint32_t x1 = l->dx + l->dw;

        // Left half (LM0: [0, slice_w))
        if (x0 < slice_w) {
            if (out->req_count >= DPU6_ML_MAX_REQUESTS) return -28;
            uint32_t lx0 = x0;
            uint32_t lx1 = (x1 < slice_w) ? x1 : slice_w;
            uint32_t lw = lx1 - lx0;
            dpu6_ml_pipe_req_t *r = &out->reqs[out->req_count++];
            r->layer_idx = (uint8_t)i;
            r->lm = 0u;
            r->stage = (uint8_t)stage;
            r->pipe = kStagePipePair[stage][0];
            r->multirect_idx = 0u;
            r->multirect_mode = DPU6_ML_MR_NONE;
            r->reserved = 0u;
            r->sx = l->sx + (lx0 - x0);
            r->sy = l->sy;
            r->sw = lw;
            r->sh = l->sh;
            r->dx = lx0;
            r->dy = l->dy;
            r->dw = lw;
            r->dh = l->dh;
            r->iova = l->iova;
            r->stride = l->stride;
            r->format = l->format;
            r->ubwc = l->ubwc;
        }

        // Right half (LM1: [slice_w, panel_w))
        if (x1 > slice_w) {
            if (out->req_count >= DPU6_ML_MAX_REQUESTS) return -28;
            uint32_t rx0 = (x0 > slice_w) ? x0 : slice_w;
            uint32_t rx1 = x1;
            uint32_t rw = rx1 - rx0;
            dpu6_ml_pipe_req_t *r = &out->reqs[out->req_count++];
            r->layer_idx = (uint8_t)i;
            r->lm = 1u;
            r->stage = (uint8_t)stage;
            r->pipe = kStagePipePair[stage][1];
            r->multirect_idx = 0u;
            r->multirect_mode = DPU6_ML_MR_NONE;
            r->reserved = 0u;
            r->sx = l->sx + (rx0 - x0);
            r->sy = l->sy;
            r->sw = rw;
            r->sh = l->sh;
            // In src_split mode, LM1 OUT_XY.x stays in full-panel [0..panel_w) coordinates.
            r->dx = st->src_split ? rx0 : (rx0 - slice_w);
            r->dy = l->dy;
            r->dw = rw;
            r->dh = l->dh;
            r->iova = l->iova;
            r->stride = l->stride;
            r->format = l->format;
            r->ubwc = l->ubwc;
        }
    }

    dpu6_ml_enforce_src_split_priority(out);

    // SmartDMA v2 TIME_MX opportunistic consolidation: if two non-base linear requests on the
    // same LM (stages >= 1) are vertically separated by >= 2 lines and neither is paired with
    // another rect on the same pipe, fold the later one into REC1 of the earlier pipe to save
    // SSPP clock/QoS resources. Only fold when the two requests are NOT in the same stage.
    for (uint32_t a = 0u; a < out->req_count; ++a) {
        if (out->reqs[a].stage == 0u) continue;
        if (out->reqs[a].multirect_mode != DPU6_ML_MR_NONE) continue;
        for (uint32_t b = a + 1u; b < out->req_count; ++b) {
            if (out->reqs[b].stage == out->reqs[a].stage) continue;
            if (!dpu6_ml_can_smartdma_time_mx(&out->reqs[a], &out->reqs[b])) continue;
            // Ensure pipe-priority invariant is not violated on stage b if src_split is active
            if (out->src_split) {
                int ok = 1;
                for (uint32_t k = 0u; k < out->req_count; ++k) {
                    if (k == b || out->reqs[k].stage != out->reqs[b].stage) continue;
                    if (out->reqs[b].lm == 0u && out->reqs[k].lm == 1u &&
                        dpu6_pipe_priority(out->reqs[a].pipe) >= dpu6_pipe_priority(out->reqs[k].pipe)) {
                        ok = 0;
                    }
                    if (out->reqs[b].lm == 1u && out->reqs[k].lm == 0u &&
                        dpu6_pipe_priority(out->reqs[k].pipe) >= dpu6_pipe_priority(out->reqs[a].pipe)) {
                        ok = 0;
                    }
                }
                if (!ok) continue;
            }
            out->reqs[a].multirect_mode = DPU6_ML_MR_TIME_MX;
            out->reqs[b].pipe = out->reqs[a].pipe;
            out->reqs[b].multirect_idx = 1u;
            out->reqs[b].multirect_mode = DPU6_ML_MR_TIME_MX;
            out->smartdma_used = 1u;
            break;
        }
    }

    out->active_pipe_mask = 0u;
    out->ubwc_pipe_mask = 0u;
    out->flush_mask = 0u;
    for (uint32_t i = 0u; i < out->req_count; ++i) {
        unsigned p = out->reqs[i].pipe;
        out->active_pipe_mask |= (1u << p);
        if (out->reqs[i].ubwc.active) out->ubwc_pipe_mask |= (1u << p);
        out->flush_mask |= dpu6_pipe_flush_bit(p);
    }
    return 0;
}

// ============================================================================
// 5. SM8250 DPU 6.0 CTL_LAYER / EXT / EXT2 / EXT3 Encoder
// ============================================================================
static inline void dpu6_ml_encode_pipe_into_lm(unsigned pipe,
                                               unsigned multirect_idx,
                                               unsigned stage,
                                               uint32_t *layer_reg,
                                               uint32_t *ext_reg,
                                               uint32_t *ext2_reg,
                                               uint32_t *ext3_reg) {
    uint32_t val = (stage + 1u) & 0xfu;  // 1..11 (0 = unstaged)
    if (multirect_idx == 0u) {
        switch (pipe) {
        case DPU6_PIPE_VIG0:
            *layer_reg |= (val & 7u) << 0;
            *ext_reg   |= ((val >> 3) & 1u) << 0;
            break;
        case DPU6_PIPE_VIG1:
            *layer_reg |= (val & 7u) << 3;
            *ext_reg   |= ((val >> 3) & 1u) << 2;
            break;
        case DPU6_PIPE_VIG2:
            *layer_reg |= (val & 7u) << 6;
            *ext_reg   |= ((val >> 3) & 1u) << 4;
            break;
        case DPU6_PIPE_VIG3:
            *layer_reg |= (val & 7u) << 26;
            *ext_reg   |= ((val >> 3) & 1u) << 6;
            break;
        case DPU6_PIPE_DMA0:
            *layer_reg |= (val & 7u) << 18;
            *ext_reg   |= ((val >> 3) & 1u) << 16;
            break;
        case DPU6_PIPE_DMA1:
            *layer_reg |= (val & 7u) << 21;
            *ext_reg   |= ((val >> 3) & 1u) << 18;
            break;
        case DPU6_PIPE_DMA2:
            *ext2_reg  |= val << 0;
            break;
        case DPU6_PIPE_DMA3:
            *ext2_reg  |= val << 4;
            break;
        default:
            break;
        }
    } else {
        // SmartDMA v2 REC1 encoding (SM8250 DPU 6.0: VIG0..3 -> EXT3, DMA0..3 -> EXT2)
        switch (pipe) {
        case DPU6_PIPE_VIG0: *ext3_reg |= val << 0;  break;
        case DPU6_PIPE_VIG1: *ext3_reg |= val << 4;  break;
        case DPU6_PIPE_VIG2: *ext3_reg |= val << 8;  break;
        case DPU6_PIPE_VIG3: *ext3_reg |= val << 12; break;
        case DPU6_PIPE_DMA0: *ext2_reg |= val << 8;  break;
        case DPU6_PIPE_DMA1: *ext2_reg |= val << 12; break;
        case DPU6_PIPE_DMA2: *ext2_reg |= val << 16; break;
        case DPU6_PIPE_DMA3: *ext2_reg |= val << 20; break;
        default: break;
        }
    }
}

static inline void dpu6_ml_encode_ctl_layers(const dpu6_ml_plan_t *plan,
                                             uint32_t out_layer[2],
                                             uint32_t out_ext[2],
                                             uint32_t out_ext2[2],
                                             uint32_t out_ext3[2]) {
    out_layer[0] = DPU6_CTL_MIXER_BORDER_OUT;
    out_layer[1] = DPU6_CTL_MIXER_BORDER_OUT;
    out_ext[0] = 0u;  out_ext[1] = 0u;
    out_ext2[0] = 0u; out_ext2[1] = 0u;
    out_ext3[0] = 0u; out_ext3[1] = 0u;
    if (!plan) return;

    for (uint32_t i = 0u; i < plan->req_count; ++i) {
        const dpu6_ml_pipe_req_t *r = &plan->reqs[i];
        if (plan->src_split) {
            // In src_split mode, both LM0 and LM1 CTL layer regs receive every staged pipe.
            for (unsigned lm = 0u; lm < 2u; ++lm) {
                dpu6_ml_encode_pipe_into_lm(r->pipe, r->multirect_idx, r->stage,
                                            &out_layer[lm], &out_ext[lm], &out_ext2[lm], &out_ext3[lm]);
            }
        } else {
            unsigned lm = r->lm & 1u;
            dpu6_ml_encode_pipe_into_lm(r->pipe, r->multirect_idx, r->stage,
                                        &out_layer[lm], &out_ext[lm], &out_ext2[lm], &out_ext3[lm]);
        }
    }
}

// ============================================================================
// 6. Fast-Flip Detection & 2-Pass Clock-Guarded Hardware Programmer
// ============================================================================
static inline int dpu6_ml_can_fast_flip(const dpu6_ml_state_t *st, const dpu6_ml_plan_t *plan) {
    if (!st || !plan || !st->has_last_plan) return 0;
    const dpu6_ml_plan_t *prev = &st->last_plan;
    if (prev->req_count != plan->req_count ||
        prev->stage_count != plan->stage_count ||
        prev->active_pipe_mask != plan->active_pipe_mask ||
        prev->ubwc_pipe_mask != plan->ubwc_pipe_mask ||
        prev->src_split != plan->src_split) {
        return 0;
    }
    for (uint32_t s = 0u; s < plan->stage_count; ++s) {
        if (prev->stage_blend[s] != plan->stage_blend[s]) return 0;
    }
    for (uint32_t i = 0u; i < plan->req_count; ++i) {
        const dpu6_ml_pipe_req_t *a = &prev->reqs[i];
        const dpu6_ml_pipe_req_t *b = &plan->reqs[i];
        if (a->pipe != b->pipe || a->lm != b->lm || a->stage != b->stage ||
            a->multirect_idx != b->multirect_idx || a->multirect_mode != b->multirect_mode ||
            a->sx != b->sx || a->sy != b->sy || a->sw != b->sw || a->sh != b->sh ||
            a->dx != b->dx || a->dy != b->dy || a->dw != b->dw || a->dh != b->dh ||
            a->format != b->format || a->ubwc.active != b->ubwc.active) {
            return 0;
        }
    }
    return 1;
}

static inline int dpu6_ml_write_border_color(dpu6_guard_state_t *g,
                                             const dpu6_mmio_ops_t *ops,
                                             uint32_t bg_argb) {
    uint32_t a12 = dpu6_expand_8_to_12((bg_argb >> 24) & 0xffu);
    uint32_t r12 = dpu6_expand_8_to_12((bg_argb >> 16) & 0xffu);
    uint32_t g12 = dpu6_expand_8_to_12((bg_argb >> 8) & 0xffu);
    uint32_t b12 = dpu6_expand_8_to_12(bg_argb & 0xffu);
    uint32_t c0 = g12 | (b12 << 16);
    uint32_t c1 = r12 | (a12 << 16);
    int rc = 0;
    for (unsigned lm = 0u; lm < 2u && rc == 0; ++lm) {
        uint32_t base = dpu6_lm_base(lm);
        rc = dpu6_guarded_wr32(g, ops, base + DPU6_LM_BORDER_COLOR_0, c0);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_LM_BORDER_COLOR_1, c1);
    }
    return rc;
}

static inline int dpu6_ml_clear_pipe_ubwc(dpu6_guard_state_t *g,
                                          const dpu6_mmio_ops_t *ops,
                                          uint32_t base) {
    int rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_UBWC_STATIC_CTRL, 0u);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_CDP_CNTL, 0u);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_FETCH_CONFIG, DPU6_FETCH_CONFIG_RESET);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE1, 0u);
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC2_ADDR, 0u);
    return rc;
}

static inline int dpu6_ml_present(dpu6_ml_state_t *st,
                                  dpu6_guard_state_t *g,
                                  const dpu6_mmio_ops_t *ops,
                                  const dpu6_ml_layer_t *layers,
                                  uint32_t layer_count,
                                  uint32_t bg_argb,
                                  int allow_ubwc,
                                  int allow_xr10,
                                  int fast_flip) {
    if (!st || !st->initialized) return -19;
    if (!dpu6_guard_ready(g) || !ops || !ops->wr32) {
        if (g) g->writes_blocked++;
        return -13;
    }

    dpu6_ml_plan_t plan;
    int rc = dpu6_ml_plan(st, layers, layer_count, allow_ubwc, allow_xr10, &plan);
    if (rc != 0) return rc;

    // Fast-flip path: only update addresses, strides, optional border color, and CTL_FLUSH.
    if (fast_flip && dpu6_ml_can_fast_flip(st, &plan)) {
        uint32_t rec0_stride[DPU6_ML_PIPE_COUNT] = { 0u };
        for (uint32_t i = 0u; i < plan.req_count && rc == 0; ++i) {
            const dpu6_ml_pipe_req_t *r = &plan.reqs[i];
            if (r->multirect_idx != 0u) continue;
            uint32_t base = dpu6_pipe_base(r->pipe);
            if (r->ubwc.active) {
                uint32_t pix_pa = (uint32_t)(r->iova + (uint64_t)r->ubwc.pixel_offset);
                rec0_stride[r->pipe] = r->ubwc.pixel_pitch;
                rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, r->ubwc.pixel_pitch);
                if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE1, r->ubwc.flag_pitch);
                if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC0_ADDR, pix_pa);
                if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC2_ADDR, (uint32_t)r->iova);
            } else {
                rec0_stride[r->pipe] = r->stride;
                rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, r->stride);
                if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC0_ADDR, (uint32_t)r->iova);
            }
        }
        for (uint32_t i = 0u; i < plan.req_count && rc == 0; ++i) {
            const dpu6_ml_pipe_req_t *r = &plan.reqs[i];
            if (r->multirect_idx != 1u) continue;
            uint32_t base = dpu6_pipe_base(r->pipe);
            uint32_t ystride0 = (rec0_stride[r->pipe] & 0xffffu) | ((r->stride & 0xffffu) << 16);
            rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, ystride0);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC1_ADDR, (uint32_t)r->iova);
        }
        uint32_t flush = plan.flush_mask;
        if (rc == 0 && bg_argb != st->last_bg_argb) {
            rc = dpu6_ml_write_border_color(g, ops, bg_argb);
            flush |= DPU6_CTL_FLUSH_LM0 | DPU6_CTL_FLUSH_LM1;
        }
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_FLUSH, flush);
        if (rc == 0) {
            st->last_plan = plan;
            st->last_flush_mask = flush;
            st->last_bg_argb = bg_argb;
        }
        return rc;
    }

    // Full 2-pass program:
    // Step 0: Clean up pipes removed since last frame.
    uint32_t extra_flush = 0u;
    uint32_t removed_mask = st->active_pipe_mask & ~plan.active_pipe_mask;
    for (unsigned p = 0u; p < DPU6_ML_PIPE_COUNT && rc == 0; ++p) {
        if ((removed_mask & (1u << p)) == 0u) continue;
        uint32_t base = dpu6_pipe_base(p);
        rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_MULTIRECT_OPMODE, DPU6_MULTIRECT_OFF);
        if (rc == 0 && (st->ubwc_pipe_mask & (1u << p)) != 0u) {
            rc = dpu6_ml_clear_pipe_ubwc(g, ops, base);
        }
        extra_flush |= dpu6_pipe_flush_bit(p);
    }

    // Pass 1: Program REC0 requests
    uint32_t rec0_stride[DPU6_ML_PIPE_COUNT] = { 0u };
    for (uint32_t i = 0u; i < plan.req_count && rc == 0; ++i) {
        const dpu6_ml_pipe_req_t *r = &plan.reqs[i];
        if (r->multirect_idx != 0u) continue;
        uint32_t base = dpu6_pipe_base(r->pipe);

        // Initialize QoS/CREQ LUTs from VIG0 snapshot the first time a pipe is activated.
        if ((st->pipe_inited_mask & (1u << r->pipe)) == 0u) {
            rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_QOS_CTRL, st->saved_vig0_qos);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_CREQ_LUT0, st->saved_vig0_creq0);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_CREQ_LUT1, st->saved_vig0_creq1);
            if (rc == 0) st->pipe_inited_mask |= (1u << r->pipe);
        }

        uint32_t wh = dpu6_pack_wh(r->sw, r->sh);
        uint32_t img_w = r->sx + r->sw;
        if (!r->ubwc.active) {
            uint32_t stride_w = r->stride / 4u;
            if (stride_w > img_w) img_w = stride_w;
        }
        uint32_t img_wh = dpu6_pack_wh(img_w, r->sy + r->sh);
        uint32_t sxy = dpu6_pack_xy(r->sx, r->sy);
        uint32_t owh = dpu6_pack_wh(r->dw, r->dh);
        uint32_t oxy = dpu6_pack_xy(r->dx, r->dy);

        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_SIZE, wh);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_IMG_SIZE, img_wh);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_XY, sxy);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_OUT_SIZE, owh);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_OUT_XY, oxy);

        // SW pixel extension (1:1 unscaled, zero overfetch)
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C0_LR, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C0_TB, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C0_REQ, wh);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C1_LR, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C1_TB, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C1_REQ, wh);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C3_LR, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C3_TB, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SW_PIX_EXT_C3_REQ, wh);

        int ten_bit = dpu6_is_xr10_format(r->format);
        uint32_t fmt = ten_bit ? DPU6_SSPP_FMT_ARGB2101010 : st->saved_vig0_fmt;
        uint32_t unpack = ten_bit ? DPU6_SSPP_UNPACK_ARGB2101010 : st->saved_vig0_unpack;
        uint32_t op = st->saved_vig0_op;

        if (r->ubwc.active) {
            fmt = (fmt & ~DPU6_SRC_FMT_FETCH_MASK) | DPU6_SRC_FMT_FETCH_UBWC;
            unpack = dpu6_swap_rb_unpack(unpack);
            op |= (DPU6_OP_BWC_EN | DPU6_OP_PE_OVERRIDE);
            uint32_t fetch_cfg = DPU6_FETCH_CONFIG_HBB(r->ubwc.highest_bank_bit);
            uint32_t pix_pa = (uint32_t)(r->iova + (uint64_t)r->ubwc.pixel_offset);
            rec0_stride[r->pipe] = r->ubwc.pixel_pitch;

            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_FORMAT, fmt);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_UNPACK_PATTERN, unpack);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_OP_MODE, op);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_DANGER_LUT, DPU6_UBWC_DANGER_LUT);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SAFE_LUT, DPU6_UBWC_SAFE_LUT);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_FETCH_CONFIG, fetch_cfg);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_UBWC_STATIC_CTRL, DPU6_UBWC4_RGB_STATIC_CTRL);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_CDP_CNTL, DPU6_CDP_UBWC4_EN);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, r->ubwc.pixel_pitch);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE1, r->ubwc.flag_pitch);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC0_ADDR, pix_pa);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC2_ADDR, (uint32_t)r->iova);
        } else {
            fmt &= ~DPU6_SRC_FMT_FETCH_MASK;
            op = (op & ~DPU6_OP_BWC_EN) | DPU6_OP_PE_OVERRIDE;
            rec0_stride[r->pipe] = r->stride;

            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_FORMAT, fmt);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_UNPACK_PATTERN, unpack);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_OP_MODE, op);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_DANGER_LUT, DPU6_LINEAR_DANGER_LUT);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SAFE_LUT, DPU6_LINEAR_SAFE_LUT);
            if (rc == 0 && (st->ubwc_pipe_mask & (1u << r->pipe)) != 0u) {
                rc = dpu6_ml_clear_pipe_ubwc(g, ops, base);
            }
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, r->stride);
            if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC0_ADDR, (uint32_t)r->iova);
        }
        // Default multirect off; Pass 2 enables PARALLEL/TIME_MX if REC1 is attached to this pipe.
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_MULTIRECT_OPMODE, DPU6_MULTIRECT_OFF);
    }

    // Pass 2: Program SmartDMA v2 REC1 requests
    for (uint32_t i = 0u; i < plan.req_count && rc == 0; ++i) {
        const dpu6_ml_pipe_req_t *r = &plan.reqs[i];
        if (r->multirect_idx != 1u) continue;
        uint32_t base = dpu6_pipe_base(r->pipe);
        int ten_bit = dpu6_is_xr10_format(r->format);
        uint32_t fmt = (ten_bit ? DPU6_SSPP_FMT_ARGB2101010 : st->saved_vig0_fmt) & ~DPU6_SRC_FMT_FETCH_MASK;
        uint32_t unpack = ten_bit ? DPU6_SSPP_UNPACK_ARGB2101010 : st->saved_vig0_unpack;
        uint32_t op = (st->saved_vig0_op & ~DPU6_OP_BWC_EN) | DPU6_OP_PE_OVERRIDE;
        uint32_t ystride0 = (rec0_stride[r->pipe] & 0xffffu) | ((r->stride & 0xffffu) << 16);
        uint32_t mr_mode = (r->multirect_mode == DPU6_ML_MR_PARALLEL) ? DPU6_MULTIRECT_PARALLEL
                                                                      : DPU6_MULTIRECT_TIME_MX;

        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_SRC_SIZE, dpu6_pack_wh(r->sw, r->sh));
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_SRC_XY, dpu6_pack_xy(r->sx, r->sy));
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_OUT_SIZE, dpu6_pack_wh(r->dw, r->dh));
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_OUT_XY, dpu6_pack_xy(r->dx, r->dy));
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_SRC_FORMAT, fmt);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_UNPACK_PAT, unpack);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_REC1_SRC_OP_MODE, op);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_CDP_CNTL_REC1, 0u);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC_YSTRIDE0, ystride0);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_SRC1_ADDR, (uint32_t)r->iova);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, base + DPU6_SSPP_MULTIRECT_OPMODE, mr_mode);
    }

    // Step 3: Program LM0 & LM1 border color and blend stages
    if (rc == 0) rc = dpu6_ml_write_border_color(g, ops, bg_argb);
    for (unsigned lm = 0u; lm < 2u && rc == 0; ++lm) {
        uint32_t lm_base = dpu6_lm_base(lm);
        for (uint32_t s = 0u; s < plan.stage_count && rc == 0; ++s) {
            uint32_t stage_off = DPU6_LM_BLEND_BASE + s * DPU6_LM_BLEND_STRIDE;
            uint32_t blend_op = (plan.stage_blend[s] == DPU6_ML_BLEND_PREMULT)
                ? DPU6_LM_BLEND_PREMULT_OVER : DPU6_LM_BLEND_OPAQUE;
            rc = dpu6_guarded_wr32(g, ops, lm_base + stage_off + DPU6_LM_BLEND_OP_OFF, blend_op);
            if (rc == 0) {
                rc = dpu6_guarded_wr32(g, ops, lm_base + stage_off + DPU6_LM_BLEND_CONST_A_OFF,
                                       DPU6_LM_BLEND_CONST_A_FULL);
            }
        }
    }

    // Step 4: Program CTL0 layer staging registers (EXT0..EXT3 ONLY; never EXT4 or FETCH_PIPE_ACTIVE)
    uint32_t ctl_layer[2], ctl_ext[2], ctl_ext2[2], ctl_ext3[2];
    dpu6_ml_encode_ctl_layers(&plan, ctl_layer, ctl_ext, ctl_ext2, ctl_ext3);
    for (unsigned lm = 0u; lm < 2u && rc == 0; ++lm) {
        rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_OFF + DPU6_CTL_LAYER_REL(lm), ctl_layer[lm]);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT_REL(lm), ctl_ext[lm]);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT2_REL(lm), ctl_ext2[lm]);
        if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT3_REL(lm), ctl_ext3[lm]);
    }

    // Step 5: Flush all active + removed pipes, LM0, LM1, and CTL0
    uint32_t flush = plan.flush_mask | extra_flush |
                     DPU6_CTL_FLUSH_LM0 | DPU6_CTL_FLUSH_LM1 | DPU6_CTL_FLUSH_CTL;
    if (rc == 0) rc = dpu6_guarded_wr32(g, ops, DPU6_CTL0_FLUSH, flush);

    if (rc == 0) {
        st->active_pipe_mask = plan.active_pipe_mask;
        st->ubwc_pipe_mask = plan.ubwc_pipe_mask;
        st->last_flush_mask = flush;
        st->last_bg_argb = bg_argb;
        st->last_plan = plan;
        st->has_last_plan = 1u;
    }
    return rc;
}

// Detach all extra pipes beyond VIG0+VIG1 and restore UEFI continuous-splash linear GOP FB.
static inline int dpu6_ml_restore_gop(dpu6_ml_state_t *st,
                                      dpu6_guard_state_t *g,
                                      const dpu6_mmio_ops_t *ops) {
    if (!st || !st->initialized) return -19;
    dpu6_ml_layer_t gop;
    uint8_t *raw = (uint8_t *)&gop;
    for (size_t i = 0u; i < sizeof(gop); ++i) raw[i] = 0u;
    gop.active = 1u;
    gop.blend_mode = DPU6_ML_BLEND_OPAQUE;
    gop.iova = DPU6_BOOT_FB_PA;
    gop.stride = DPU6_BOOT_FB_STRIDE;
    gop.format = DPU6_FMT_BGRA8;
    gop.sw = st->panel_w;
    gop.sh = st->panel_h;
    gop.dw = st->panel_w;
    gop.dh = st->panel_h;
    return dpu6_ml_present(st, g, ops, &gop, 1u, 0xff000000u, 0, 0, 0);
}

// ============================================================================
// 7. 3-Stage Scanout-Busy Tracker (preparing -> armed -> shown)
// ============================================================================
static inline int dpu6_ml_key_valid(const dpu6_ml_surface_key_t *k) {
    return (k && (k->handle != 0ULL || k->anchor_pa != 0ULL || k->iova != 0u)) ? 1 : 0;
}

static inline int dpu6_ml_key_eq(const dpu6_ml_surface_key_t *a, const dpu6_ml_surface_key_t *b) {
    if (!a || !b) return 0;
    if (a->handle != 0ULL && b->handle != 0ULL) return (a->handle == b->handle) ? 1 : 0;
    if (a->anchor_pa != 0ULL && b->anchor_pa != 0ULL && a->anchor_pa == b->anchor_pa) return 1;
    if (a->iova != 0u && b->iova != 0u && a->iova == b->iova) return 1;
    return 0;
}

static inline void dpu6_ml_busy_reset(dpu6_ml_busy_tracker_t *tr) {
    if (!tr) return;
    tr->preparing_count = 0u;
    tr->armed_count = 0u;
    tr->shown_count = 0u;
}

static inline void dpu6_ml_busy_reserve(dpu6_ml_busy_tracker_t *tr,
                                        const dpu6_ml_surface_key_t *keys,
                                        uint32_t count) {
    if (!tr) return;
    tr->preparing_count = 0u;
    if (!keys) return;
    for (uint32_t i = 0u; i < count && tr->preparing_count < DPU6_ML_MAX_LAYERS; ++i) {
        if (dpu6_ml_key_valid(&keys[i])) {
            tr->preparing[tr->preparing_count++] = keys[i];
        }
    }
}

static inline void dpu6_ml_busy_arm(dpu6_ml_busy_tracker_t *tr,
                                    const dpu6_ml_surface_key_t *keys,
                                    uint32_t count) {
    if (!tr) return;
    tr->preparing_count = 0u;
    tr->armed_count = 0u;
    if (!keys) return;
    for (uint32_t i = 0u; i < count && tr->armed_count < DPU6_ML_MAX_LAYERS; ++i) {
        if (dpu6_ml_key_valid(&keys[i])) {
            tr->armed[tr->armed_count++] = keys[i];
        }
    }
}

// Promote armed -> shown on VSync latch. Returns 1 if any prior shown surface was released.
static inline int dpu6_ml_busy_latch(dpu6_ml_busy_tracker_t *tr) {
    if (!tr || tr->armed_count == 0u) return 0;
    int released = 0;
    for (uint32_t s = 0u; s < tr->shown_count; ++s) {
        int still_used = 0;
        for (uint32_t a = 0u; a < tr->armed_count; ++a) {
            if (dpu6_ml_key_eq(&tr->shown[s], &tr->armed[a])) {
                still_used = 1;
                break;
            }
        }
        if (!still_used) {
            released = 1;
            break;
        }
    }
    tr->shown_count = tr->armed_count;
    for (uint32_t i = 0u; i < tr->armed_count; ++i) {
        tr->shown[i] = tr->armed[i];
    }
    tr->armed_count = 0u;
    return released;
}

static inline int dpu6_ml_busy_contains(const dpu6_ml_busy_tracker_t *tr,
                                        const dpu6_ml_surface_key_t *key) {
    if (!tr || !dpu6_ml_key_valid(key)) return 0;
    for (uint32_t i = 0u; i < tr->preparing_count; ++i) {
        if (dpu6_ml_key_eq(&tr->preparing[i], key)) return 1;
    }
    for (uint32_t i = 0u; i < tr->armed_count; ++i) {
        if (dpu6_ml_key_eq(&tr->armed[i], key)) return 1;
    }
    for (uint32_t i = 0u; i < tr->shown_count; ++i) {
        if (dpu6_ml_key_eq(&tr->shown[i], key)) return 1;
    }
    return 0;
}

static inline uint32_t dpu6_ml_busy_active_keys(const dpu6_ml_busy_tracker_t *tr,
                                                dpu6_ml_surface_key_t *out,
                                                uint32_t max_out) {
    if (!tr || !out || max_out == 0u) return 0u;
    uint32_t n = 0u;
    const dpu6_ml_surface_key_t *lists[3] = { tr->shown, tr->armed, tr->preparing };
    const uint32_t counts[3] = { tr->shown_count, tr->armed_count, tr->preparing_count };
    for (unsigned l = 0u; l < 3u; ++l) {
        for (uint32_t i = 0u; i < counts[l] && n < max_out; ++i) {
            int dup = 0;
            for (uint32_t j = 0u; j < n; ++j) {
                if (dpu6_ml_key_eq(&out[j], &lists[l][i])) {
                    dup = 1;
                    break;
                }
            }
            if (!dup) out[n++] = lists[l][i];
        }
    }
    return n;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DPU6_MULTI_LAYER_BOARD_H
