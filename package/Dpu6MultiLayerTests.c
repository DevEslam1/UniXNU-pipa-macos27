// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for SM8250 DPU v6.0 4-layer Dual-LM
// multi-layer scanout backend (`Dpu6MultiLayerBoard.h`).
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "Dpu6MultiLayerBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct mock_dpu6_ml {
    uint32_t regs[DPU6_DPU_SIZE / 4u];
    uint32_t write_count;
    uint32_t forbidden_writes;
} mock_dpu6_ml_t;

static int is_dpu9_only_reg(uint32_t off) {
    // CTL_LAYER_EXT4 (+0x0b8/+0x0bc) and CTL_FETCH_PIPE_ACTIVE (+0x0fc) are DPU >= 7/9 ONLY
    if (off == DPU6_CTL0_OFF + 0x0b8u || off == DPU6_CTL0_OFF + 0x0bcu ||
        off == DPU6_CTL0_OFF + 0x0fcu) {
        return 1;
    }
    // SSPP_CLK_CTRL (+0x330) and SSPP_UBWC_STATIC_CTRL_REC1 (+0x1c0) are DPU >= 8/9 ONLY
    for (unsigned p = 0u; p < DPU6_ML_PIPE_COUNT; ++p) {
        uint32_t base = dpu6_pipe_base(p);
        if (off == base + 0x330u || off == base + 0x1c0u || off == base + 0x1c8u) {
            return 1;
        }
    }
    return 0;
}

static void ml_wr32(void *ctx, uint32_t off, uint32_t val) {
    mock_dpu6_ml_t *m = (mock_dpu6_ml_t *)ctx;
    if (is_dpu9_only_reg(off)) {
        m->forbidden_writes++;
    }
    if (off + 4u <= sizeof(m->regs)) {
        m->regs[off / 4u] = val;
    }
    m->write_count++;
}

static uint32_t ml_rd32(void *ctx, uint32_t off) {
    mock_dpu6_ml_t *m = (mock_dpu6_ml_t *)ctx;
    return (off + 4u <= sizeof(m->regs)) ? m->regs[off / 4u] : 0u;
}

static void init_mock_uefi_handoff(mock_dpu6_ml_t *m, int src_split) {
    memset(m, 0, sizeof(*m));
    CHECK(DPU6_SSPP_FMT_BGRA8888 == 0x000237ffu);
    CHECK(DPU6_SSPP_FMT_ARGB2101010 == 0x000277ffu);
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] = DPU6_SSPP_FMT_BGRA8888;
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_UNPACK_PATTERN) / 4u] = DPU6_SSPP_UNPACK_BGRA;
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] = 0x00000010u;
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_QOS_CTRL) / 4u] = 0x00000011u;
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_CREQ_LUT0) / 4u] = 0x11223344u;
    m->regs[(DPU6_VIG0_OFF + DPU6_SSPP_CREQ_LUT1) / 4u] = 0x55667788u;
    m->regs[(DPU6_VIG1_OFF + DPU6_SSPP_OUT_XY) / 4u] = src_split ? 900u : 0u;
    m->regs[(DPU6_LM1_OFF + DPU6_LM_OP_MODE) / 4u] = src_split ? DPU6_LM_SPLIT_LEFT_RIGHT : 0u;
}

static dpu6_ml_layer_t make_linear_layer(uint64_t iova, uint32_t dx, uint32_t dy,
                                         uint32_t w, uint32_t h, uint8_t blend) {
    dpu6_ml_layer_t l;
    memset(&l, 0, sizeof(l));
    l.active = 1u;
    l.blend_mode = blend;
    l.iova = iova;
    l.stride = (w * 4u + 15u) & ~15u;
    l.format = DPU6_FMT_BGRA8;
    l.sx = 0u;
    l.sy = 0u;
    l.sw = w;
    l.sh = h;
    l.dx = dx;
    l.dy = dy;
    l.dw = w;
    l.dh = h;
    return l;
}

static dpu6_ml_layer_t make_ubwc_layer(uint64_t iova, uint32_t dx, uint32_t dy,
                                       uint32_t w, uint32_t h, uint8_t blend) {
    dpu6_ml_layer_t l = make_linear_layer(iova, dx, dy, w, h, blend);
    l.ubwc.active = 1u;
    l.ubwc.ubwc_version = DPU6_UBWC_VERSION;
    l.ubwc.highest_bank_bit = DPU6_UBWC_HIGHEST_BANK_BIT;
    l.ubwc.ubwc_swizzle = DPU6_UBWC_SWIZZLE;
    l.ubwc.macrotile_mode = DPU6_UBWC_MACROTILE_MODE;
    l.ubwc.pixel_pitch = (w * 4u + 255u) & ~255u;
    l.ubwc.flag_pitch = (((w + 15u) / 16u) + 63u) & ~63u;
    uint32_t flag_bytes = ((h + 3u) / 4u) * l.ubwc.flag_pitch;
    l.ubwc.pixel_offset = (flag_bytes + 4095u) & ~4095u;
    if (l.ubwc.pixel_offset < 4096u) l.ubwc.pixel_offset = 4096u;
    l.ubwc.total_bytes = l.ubwc.pixel_offset + h * l.ubwc.pixel_pitch;
    l.stride = l.ubwc.pixel_pitch;
    return l;
}

static void test_catalog_and_guard(void) {
    // Verify SM8250 DPU 6.0 pipe bases and priorities
    CHECK(dpu6_pipe_base(DPU6_PIPE_VIG0) == 0x04000u);
    CHECK(dpu6_pipe_base(DPU6_PIPE_VIG3) == 0x0a000u);
    CHECK(dpu6_pipe_base(DPU6_PIPE_DMA0) == 0x24000u);
    CHECK(dpu6_pipe_base(DPU6_PIPE_DMA3) == 0x2a000u);
    CHECK(dpu6_pipe_priority(DPU6_PIPE_DMA0) < dpu6_pipe_priority(DPU6_PIPE_DMA1));
    CHECK(dpu6_pipe_priority(DPU6_PIPE_DMA3) < dpu6_pipe_priority(DPU6_PIPE_VIG0));
    CHECK(dpu6_pipe_priority(DPU6_PIPE_VIG0) < dpu6_pipe_priority(DPU6_PIPE_VIG1));
    CHECK(dpu6_pipe_priority(DPU6_PIPE_VIG2) < dpu6_pipe_priority(DPU6_PIPE_VIG3));

    static mock_dpu6_ml_t m;
    init_mock_uefi_handoff(&m, 1);
    dpu6_mmio_ops_t ops = { ml_wr32, &m, ml_rd32 };
    dpu6_guard_state_t g = { 0u, 0u, 0u, 0u };
    dpu6_ml_state_t st;
    memset(&st, 0, sizeof(st));

    // Unguarded init must refuse with zero MMIO writes
    CHECK(dpu6_ml_init(&st, &g, &ops, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == -13);
    CHECK(m.write_count == 0u);

    g.clocks_safe = 1u;
    g.mdss_mapped = 1u;
    CHECK(dpu6_ml_init(&st, &g, &ops, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);
    CHECK(st.initialized == 1u);
    CHECK(st.src_split == 1u);
    CHECK(st.slice_w == 900u);

    // Unguarded present must refuse with zero writes
    g.clocks_safe = 0u;
    dpu6_ml_layer_t l0 = make_linear_layer(0xc0000000ULL, 0u, 0u, 1800u, 2880u, DPU6_ML_BLEND_OPAQUE);
    CHECK(dpu6_ml_present(&st, &g, &ops, &l0, 1u, 0xff000000u, 1, 0, 0) == -13);
    CHECK(m.write_count == 0u);
}

static void test_4layer_dual_lm_and_src_split(void) {
    static mock_dpu6_ml_t m;
    init_mock_uefi_handoff(&m, 1);
    dpu6_mmio_ops_t ops = { ml_wr32, &m, ml_rd32 };
    dpu6_guard_state_t g = { 1u, 1u, 0u, 0u };
    dpu6_ml_state_t st;
    memset(&st, 0, sizeof(st));
    CHECK(dpu6_ml_init(&st, &g, &ops, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    // 4 overlapping spanning layers: base UBWC + 3 linear premult overlays
    dpu6_ml_layer_t layers[4];
    layers[0] = make_ubwc_layer(0xc0000000ULL, 0u, 0u, 1800u, 2880u, DPU6_ML_BLEND_OPAQUE);
    layers[1] = make_linear_layer(0xc2000000ULL, 100u, 200u, 1600u, 1200u, DPU6_ML_BLEND_PREMULT);
    layers[2] = make_linear_layer(0xc4000000ULL, 400u, 500u, 1000u, 800u, DPU6_ML_BLEND_PREMULT);
    layers[3] = make_linear_layer(0xc6000000ULL, 800u, 600u, 200u, 200u, DPU6_ML_BLEND_PREMULT);

    CHECK(dpu6_ml_present(&st, &g, &ops, layers, 4u, 0xff102030u, 1, 0, 0) == 0);
    CHECK(m.forbidden_writes == 0u);  // Strictly ZERO DPU 9.0-only register writes!

    // All 8 pipes should be active (VIG0..3 + DMA0..3)
    CHECK(st.active_pipe_mask == 0xffu);
    CHECK(st.ubwc_pipe_mask == ((1u << DPU6_PIPE_VIG0) | (1u << DPU6_PIPE_VIG1)));

    // Verify src_split pipe-priority invariant for every stage
    for (uint32_t s = 0u; s < st.last_plan.stage_count; ++s) {
        int lp = -1, rp = -1;
        for (uint32_t i = 0u; i < st.last_plan.req_count; ++i) {
            if (st.last_plan.reqs[i].stage != s) continue;
            if (st.last_plan.reqs[i].lm == 0u) lp = st.last_plan.reqs[i].pipe;
            else rp = st.last_plan.reqs[i].pipe;
        }
        CHECK(lp >= 0 && rp >= 0);
        CHECK(dpu6_pipe_priority((unsigned)lp) < dpu6_pipe_priority((unsigned)rp));
    }

    // Verify right-half OUT_XY.x is in full-panel [900..1800) coordinates in src_split mode
    CHECK((m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_OUT_XY) / 4u] & 0xffffu) == 900u);
    // Verify QoS was inherited by newly activated DMA0 from VIG0 snapshot
    CHECK(m.regs[(DPU6_DMA0_OFF + DPU6_SSPP_QOS_CTRL) / 4u] == 0x00000011u);
    CHECK(m.regs[(DPU6_DMA0_OFF + DPU6_SSPP_CREQ_LUT0) / 4u] == 0x11223344u);
    // Verify SM8250 patch 0213 linear DANGER_LUT on DMA0 and UBWC DANGER_LUT on VIG0
    CHECK(m.regs[(DPU6_DMA0_OFF + DPU6_SSPP_DANGER_LUT) / 4u] == DPU6_LINEAR_DANGER_LUT);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_DANGER_LUT) / 4u] == DPU6_UBWC_DANGER_LUT);
    // Verify LM0/LM1 blend ops: stage 0 opaque, stage 1..3 premult over
    CHECK(m.regs[(DPU6_LM0_OFF + DPU6_LM_BLEND_BASE + 0u * DPU6_LM_BLEND_STRIDE) / 4u] == DPU6_LM_BLEND_OPAQUE);
    CHECK(m.regs[(DPU6_LM0_OFF + DPU6_LM_BLEND_BASE + 1u * DPU6_LM_BLEND_STRIDE) / 4u] == DPU6_LM_BLEND_PREMULT_OVER);
    CHECK(m.regs[(DPU6_LM1_OFF + DPU6_LM_BLEND_BASE + 3u * DPU6_LM_BLEND_STRIDE) / 4u] == DPU6_LM_BLEND_PREMULT_OVER);
    // Verify CTL0_LAYER0 == CTL0_LAYER1 in src_split mode and BORDER_OUT set
    uint32_t l0_reg = m.regs[(DPU6_CTL0_OFF + DPU6_CTL_LAYER_REL(0)) / 4u];
    uint32_t l1_reg = m.regs[(DPU6_CTL0_OFF + DPU6_CTL_LAYER_REL(1)) / 4u];
    CHECK(l0_reg == l1_reg);
    CHECK((l0_reg & DPU6_CTL_MIXER_BORDER_OUT) != 0u);
    // Verify DMA2/DMA3 encoded in CTL_LAYER_EXT2 (stage 3 -> val 4)
    uint32_t ext2 = m.regs[(DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT2_REL(0)) / 4u];
    CHECK((ext2 & 0xfu) == 4u);
    CHECK(((ext2 >> 4) & 0xfu) == 4u);
    // Verify CTL0_FLUSH includes all 8 pipes + LM0 + LM1 + CTL and NEVER BIT(31)
    uint32_t fl = m.regs[DPU6_CTL0_FLUSH / 4u];
    CHECK((fl & (1u << 31)) == 0u);
    CHECK((fl & (DPU6_CTL_FLUSH_VIG0 | DPU6_CTL_FLUSH_VIG3 | DPU6_CTL_FLUSH_DMA0 |
                 DPU6_CTL_FLUSH_DMA3 | DPU6_CTL_FLUSH_LM0 | DPU6_CTL_FLUSH_LM1 |
                 DPU6_CTL_FLUSH_CTL)) ==
          (DPU6_CTL_FLUSH_VIG0 | DPU6_CTL_FLUSH_VIG3 | DPU6_CTL_FLUSH_DMA0 |
           DPU6_CTL_FLUSH_DMA3 | DPU6_CTL_FLUSH_LM0 | DPU6_CTL_FLUSH_LM1 |
           DPU6_CTL_FLUSH_CTL));

    // Fast-flip with updated IOVAs only: dramatically fewer writes than full program
    uint32_t before_fast = m.write_count;
    layers[0].iova = 0xc8000000ULL;
    layers[1].iova = 0xca000000ULL;
    CHECK(dpu6_ml_present(&st, &g, &ops, layers, 4u, 0xff102030u, 1, 0, 1) == 0);
    uint32_t fast_writes = m.write_count - before_fast;
    // 2 UBWC pipes * 4 writes + 6 linear pipes * 2 writes + 1 CTL_FLUSH = 21 writes
    CHECK(fast_writes == 21u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC2_ADDR) / 4u] == 0xc8000000u);
    CHECK(m.regs[(DPU6_VIG2_OFF + DPU6_SSPP_SRC0_ADDR) / 4u] == 0xca000000u);
    CHECK(m.forbidden_writes == 0u);

    // Transition back to 1-layer GOP via dpu6_ml_restore_gop: detaches extra pipes & clears UBWC
    CHECK(dpu6_ml_restore_gop(&st, &g, &ops) == 0);
    CHECK(st.active_pipe_mask == ((1u << DPU6_PIPE_VIG0) | (1u << DPU6_PIPE_VIG1)));
    CHECK(st.ubwc_pipe_mask == 0u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_UBWC_STATIC_CTRL) / 4u] == 0u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC0_ADDR) / 4u] == DPU6_BOOT_FB_PA);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE0) / 4u] == DPU6_BOOT_FB_STRIDE);
    // Removed pipes (VIG2..DMA3) must be included in CTL0_FLUSH
    CHECK((m.regs[DPU6_CTL0_FLUSH / 4u] & DPU6_CTL_FLUSH_DMA3) != 0u);
    CHECK(m.forbidden_writes == 0u);
}

static void test_smartdma_v2_time_mx_and_non_src_split(void) {
    static mock_dpu6_ml_t m;
    init_mock_uefi_handoff(&m, 0);  // Non-src_split Dual-LM
    dpu6_mmio_ops_t ops = { ml_wr32, &m, ml_rd32 };
    dpu6_guard_state_t g = { 1u, 1u, 0u, 0u };
    dpu6_ml_state_t st;
    memset(&st, 0, sizeof(st));
    CHECK(dpu6_ml_init(&st, &g, &ops, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);
    CHECK(st.src_split == 0u);

    // Base fullscreen + top status bar (y=0..80) + bottom dock (y=2700..2860)
    // Status bar and dock are vertically separated by > 2 lines -> SmartDMA v2 TIME_MX REC1!
    dpu6_ml_layer_t layers[3];
    layers[0] = make_linear_layer(0xc0000000ULL, 0u, 0u, 1800u, 2880u, DPU6_ML_BLEND_OPAQUE);
    layers[1] = make_linear_layer(0xc2000000ULL, 0u, 0u, 1800u, 80u, DPU6_ML_BLEND_PREMULT);
    layers[2] = make_linear_layer(0xc4000000ULL, 0u, 2700u, 1800u, 160u, DPU6_ML_BLEND_PREMULT);

    CHECK(dpu6_ml_present(&st, &g, &ops, layers, 3u, 0xff000000u, 1, 0, 0) == 0);
    CHECK(m.forbidden_writes == 0u);
    CHECK(st.last_plan.smartdma_used == 1u);

    // Only 4 pipes needed (VIG0/VIG1 for base, VIG2/VIG3 with REC0+REC1 for status bar + dock!)
    CHECK(st.active_pipe_mask == 0x0fu);
    CHECK(m.regs[(DPU6_VIG2_OFF + DPU6_SSPP_MULTIRECT_OPMODE) / 4u] == DPU6_MULTIRECT_TIME_MX);
    CHECK(m.regs[(DPU6_VIG3_OFF + DPU6_SSPP_MULTIRECT_OPMODE) / 4u] == DPU6_MULTIRECT_TIME_MX);
    CHECK(m.regs[(DPU6_VIG2_OFF + DPU6_SSPP_SRC1_ADDR) / 4u] == 0xc4000000u);
    // YSTRIDE0 preserves lower 16b (REC0) and sets upper 16b (REC1)
    uint32_t ys0 = m.regs[(DPU6_VIG2_OFF + DPU6_SSPP_SRC_YSTRIDE0) / 4u];
    CHECK((ys0 & 0xffffu) == 7200u);
    CHECK((ys0 >> 16) == 7200u);
    // Non-src_split LM1 OUT_XY.x is LM1-local (0, not 900)
    CHECK((m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_OUT_XY) / 4u] & 0xffffu) == 0u);
    // VIG2 REC1 staged in CTL_LAYER_EXT3[0] bits[11:8] = stage 2 + 1 = 3
    uint32_t ext3_0 = m.regs[(DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT3_REL(0)) / 4u];
    uint32_t ext3_1 = m.regs[(DPU6_CTL0_OFF + DPU6_CTL_LAYER_EXT3_REL(1)) / 4u];
    CHECK(((ext3_0 >> 8) & 0xfu) == 3u);
    CHECK(((ext3_1 >> 12) & 0xfu) == 3u);
}

static void test_validation_rejects_scaled_and_bad_layers(void) {
    dpu6_ml_state_t st;
    memset(&st, 0, sizeof(st));
    st.initialized = 1u;
    st.panel_w = DPU6_PANEL_WIDTH;
    st.panel_h = DPU6_PANEL_HEIGHT;
    st.slice_w = 900u;

    // Scaled layer must be rejected (QSEED3LITE gated off on bring-up)
    dpu6_ml_layer_t scaled = make_linear_layer(0xc0000000ULL, 0u, 0u, 900u, 1440u, DPU6_ML_BLEND_OPAQUE);
    scaled.dw = 1800u;
    scaled.dh = 2880u;
    dpu6_ml_plan_t plan;
    CHECK(dpu6_ml_plan(&st, &scaled, 1u, 1, 0, &plan) == -22);

    // Out-of-bounds layer rejected
    dpu6_ml_layer_t oob = make_linear_layer(0xc0000000ULL, 1000u, 0u, 900u, 100u, DPU6_ML_BLEND_OPAQUE);
    CHECK(dpu6_ml_plan(&st, &oob, 1u, 1, 0, &plan) == -22);

    // > 4 layers rejected
    dpu6_ml_layer_t l = make_linear_layer(0xc0000000ULL, 0u, 0u, 1800u, 2880u, DPU6_ML_BLEND_OPAQUE);
    CHECK(dpu6_ml_plan(&st, &l, 5u, 1, 0, &plan) == -22);
}

static void test_3stage_busy_tracker(void) {
    dpu6_ml_busy_tracker_t tr;
    dpu6_ml_busy_reset(&tr);

    dpu6_ml_surface_key_t kA = { 0x1001ULL, 0x200000000ULL, 0xc0000000u, 0u };
    dpu6_ml_surface_key_t kB = { 0x1002ULL, 0x201000000ULL, 0xc2000000u, 0u };
    dpu6_ml_surface_key_t kC = { 0x1003ULL, 0x202000000ULL, 0xc4000000u, 0u };

    // 1. Reserve kA -> preparing
    dpu6_ml_busy_reserve(&tr, &kA, 1u);
    CHECK(dpu6_ml_busy_contains(&tr, &kA) == 1);
    CHECK(dpu6_ml_busy_contains(&tr, &kB) == 0);

    // 2. Arm kA + kB -> preparing cleared, armed={kA, kB}
    dpu6_ml_surface_key_t pair1[2] = { kA, kB };
    dpu6_ml_busy_arm(&tr, pair1, 2u);
    CHECK(tr.preparing_count == 0u);
    CHECK(tr.armed_count == 2u);
    CHECK(dpu6_ml_busy_contains(&tr, &kA) == 1);
    CHECK(dpu6_ml_busy_contains(&tr, &kB) == 1);

    // 3. Latch -> shown={kA, kB}, nothing released yet
    CHECK(dpu6_ml_busy_latch(&tr) == 0);
    CHECK(tr.shown_count == 2u);
    CHECK(tr.armed_count == 0u);

    // 4. Arm {kB, kC} (kA dropped) + reserve {kC} -> active keys = {kA, kB, kC}
    dpu6_ml_surface_key_t pair2[2] = { kB, kC };
    dpu6_ml_busy_arm(&tr, pair2, 2u);
    dpu6_ml_busy_reserve(&tr, &kC, 1u);
    dpu6_ml_surface_key_t active[8];
    CHECK(dpu6_ml_busy_active_keys(&tr, active, 8u) == 3u);

    // 5. Latch -> kA released! returns 1, kA no longer busy
    CHECK(dpu6_ml_busy_latch(&tr) == 1);
    CHECK(dpu6_ml_busy_contains(&tr, &kA) == 0);
    CHECK(dpu6_ml_busy_contains(&tr, &kB) == 1);
    CHECK(dpu6_ml_busy_contains(&tr, &kC) == 1);
}

int main(void) {
    test_catalog_and_guard();
    test_4layer_dual_lm_and_src_split();
    test_smartdma_v2_time_mx_and_non_src_split();
    test_validation_rejects_scaled_and_bad_layers();
    test_3stage_busy_tracker();
    printf("PASS: Dpu6MultiLayerTests (all checks passed)\n");
    return 0;
}
