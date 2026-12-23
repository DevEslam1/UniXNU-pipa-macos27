// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for Xiaomi Pad 6 (pipa, SM8250) Native Display (`DisplayBoard.h`).
// Verifies hardware register maps, TLMM tile math, SError clock-gate protection, NT36532 60/90/120/144 Hz
// timing & DFPS VFP math, VESA DSC v1.1 128-byte PPS packing, MIPI DSI ECC/CRC-16 packet encoding,
// and mock-MMIO stages 1..4 bring-up.
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "DisplayBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct mock_disp {
    uint32_t gcc_disp_ahb;
    uint32_t gcc_disp_hf_axi;
    uint32_t mdss_gdsc;
    uint32_t dispcc_xo;
    uint32_t dispcc_ahb;
    uint32_t dispcc_mdp;
    uint32_t dispcc_vsync;
    uint32_t dispcc_esc0;
    uint32_t dispcc_esc1;
    uint32_t mdss_hw_ver;
    uint32_t dpu_hw_ver;
    uint32_t dsi0_ver;
    uint32_t dsi1_ver;
    uint32_t dsi0_6g_ver;
    uint32_t dsi1_6g_ver;
    uint32_t dsi_ctrl[2];
    uint32_t dsi_vid_comp[2];
    uint32_t dsi_total[2];
    uint32_t dsi_ctrl_writes;
    uint32_t phy_writes;
    uint32_t phy_timings[2][14];
    uint32_t intf_en[2];
    uint32_t intf_hsync_ctl[2];
    uint32_t intf_vsync_period[2];
    uint32_t intf_frame_count[2];
    uint32_t vig_src_size[2];
    uint32_t vig_src_xy[2];
    uint32_t vig_src0_addr[2];
    uint32_t vig_src_ystride0[2];
    uint32_t ctl0_flush;
    uint32_t ctl0_flush_count;
    uint32_t dpu_write_log[16];
    uint32_t dpu_write_log_n;
    uint32_t dcs_tx_count;
    uint8_t  last_b3;
    uint8_t  last_b2;
    uint8_t  pps_seen;
    uint8_t  mdss_touched;
    uint8_t  block_gdsc_on;
} mock_disp_t;

static uint32_t mock_rd32(void *vctx, int blk, uint32_t off) {
    mock_disp_t *m = (mock_disp_t *)vctx;
    if (blk == DISP_BLK_GCC) {
        if (off == DISP_GCC_DISP_AHB_CLK)    return m->gcc_disp_ahb;
        if (off == DISP_GCC_DISP_HF_AXI_CLK) return m->gcc_disp_hf_axi;
        return 0u;
    }
    if (blk == DISP_BLK_DISPCC) {
        if (off == DISP_CC_MDSS_GDSC)       return m->mdss_gdsc;
        if (off == DISP_CC_XO_CBCR)         return m->dispcc_xo;
        if (off == DISP_CC_MDSS_AHB_CBCR)   return m->dispcc_ahb;
        if (off == DISP_CC_MDSS_MDP_CBCR)   return m->dispcc_mdp;
        if (off == DISP_CC_MDSS_VSYNC_CBCR) return m->dispcc_vsync;
        if (off == DISP_CC_MDSS_ESC0_CBCR)  return m->dispcc_esc0;
        if (off == DISP_CC_MDSS_ESC1_CBCR)  return m->dispcc_esc1;
        return 0u;
    }
    if (blk == DISP_BLK_TLMM) {
        // Pretend DVDD_LDO (13), DVDD_BUCK (36), ENP (130), ENN (131), RESET (75), HWEN (139) are HIGH.
        if (off == pipa_disp_tlmm_off(DISP_GPIO_DVDD_LDO) + DISP_TLMM_GPIO_IN_OUT ||
            off == pipa_disp_tlmm_off(DISP_GPIO_DVDD_BUCK) + DISP_TLMM_GPIO_IN_OUT ||
            off == pipa_disp_tlmm_off(DISP_GPIO_BL_ENP_5P5) + DISP_TLMM_GPIO_IN_OUT ||
            off == pipa_disp_tlmm_off(DISP_GPIO_BL_ENN_5P5) + DISP_TLMM_GPIO_IN_OUT ||
            off == pipa_disp_tlmm_off(DISP_GPIO_PANEL_RESET) + DISP_TLMM_GPIO_IN_OUT ||
            off == pipa_disp_tlmm_off(DISP_GPIO_KTZ8866_HWEN) + DISP_TLMM_GPIO_IN_OUT) {
            return DISP_TLMM_OUT_BIT | DISP_TLMM_IN_BIT;
        }
        return 0u;
    }
    // Any access to MDSS/DPU/DSI/PHY marks mdss_touched so we can prove SError safety!
    m->mdss_touched = 1u;
    if (blk == DISP_BLK_MDSS && off == DISP_MDSS_HW_VERSION) return m->mdss_hw_ver;
    if (blk == DISP_BLK_DPU) {
        if (off == DISP_DPU_HW_VERSION) return m->dpu_hw_ver;
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN) return m->intf_en[0];
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN) return m->intf_en[1];
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_HSYNC_CTL)        return m->intf_hsync_ctl[0];
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_HSYNC_CTL)        return m->intf_hsync_ctl[1];
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_VSYNC_PERIOD_F0)  return m->intf_vsync_period[0];
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_VSYNC_PERIOD_F0)  return m->intf_vsync_period[1];
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT)      return m->intf_frame_count[0];
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_FRAME_COUNT)      return m->intf_frame_count[1];
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC0_ADDR)         return m->vig_src0_addr[0];
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_YSTRIDE0)      return m->vig_src_ystride0[0];
        return 0u;
    }
    if (blk == DISP_BLK_DSI0) {
        if (off == DISP_DSI_6G_HW_VERSION)      return m->dsi0_6g_ver;
        if (off == DISP_DSI_CTRL)               return m->dsi_ctrl[0];
        if (off == DISP_DSI_VERSION)            return m->dsi0_ver;
        if (off == DISP_DSI_VID_COMP_MODE_CTRL) return m->dsi_vid_comp[0];
        return 0u;
    }
    if (blk == DISP_BLK_DSI1) {
        if (off == DISP_DSI_6G_HW_VERSION)      return m->dsi1_6g_ver;
        if (off == DISP_DSI_CTRL)               return m->dsi_ctrl[1];
        if (off == DISP_DSI_VERSION)            return m->dsi1_ver;
        if (off == DISP_DSI_VID_COMP_MODE_CTRL) return m->dsi_vid_comp[1];
        return 0u;
    }
    if (blk == DISP_BLK_DSI0_PHY || blk == DISP_BLK_DSI1_PHY) {
        if (off == DISP_PHY_CMN_PHY_STATUS) return 1u;
        return 0u;
    }
    return 0u;
}

static void mock_wr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    mock_disp_t *m = (mock_disp_t *)vctx;
    if (blk == DISP_BLK_GCC) {
        if (off == DISP_GCC_DISP_AHB_CLK && (val & DISP_CBCR_CLK_ENABLE))
            m->gcc_disp_ahb = DISP_CBCR_CLK_ENABLE;
        if (off == DISP_GCC_DISP_HF_AXI_CLK && (val & DISP_CBCR_CLK_ENABLE))
            m->gcc_disp_hf_axi = DISP_CBCR_CLK_ENABLE;
        return;
    }
    if (blk == DISP_BLK_DISPCC) {
        if (off == DISP_CC_MDSS_GDSC && (val & DISP_GDSC_SW_COLLAPSE) == 0u && !m->block_gdsc_on)
            m->mdss_gdsc = DISP_GDSC_PWR_ON;
        if (off == DISP_CC_XO_CBCR && (val & DISP_CBCR_CLK_ENABLE))         m->dispcc_xo = 1u;
        if (off == DISP_CC_MDSS_AHB_CBCR && (val & DISP_CBCR_CLK_ENABLE))   m->dispcc_ahb = 1u;
        if (off == DISP_CC_MDSS_MDP_CBCR && (val & DISP_CBCR_CLK_ENABLE))   m->dispcc_mdp = 1u;
        if (off == DISP_CC_MDSS_VSYNC_CBCR && (val & DISP_CBCR_CLK_ENABLE)) m->dispcc_vsync = 1u;
        if (off == DISP_CC_MDSS_ESC0_CBCR && (val & DISP_CBCR_CLK_ENABLE))  m->dispcc_esc0 = 1u;
        if (off == DISP_CC_MDSS_ESC1_CBCR && (val & DISP_CBCR_CLK_ENABLE))  m->dispcc_esc1 = 1u;
        return;
    }
    m->mdss_touched = 1u;
    if (blk == DISP_BLK_DPU) {
        if (m->dpu_write_log_n < 16u) m->dpu_write_log[m->dpu_write_log_n++] = off;
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN) m->intf_en[0] = val;
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN) m->intf_en[1] = val;
        if (off == DISP_DPU_INTF1_OFF + DISP_INTF_VSYNC_PERIOD_F0)  m->intf_vsync_period[0] = val;
        if (off == DISP_DPU_INTF2_OFF + DISP_INTF_VSYNC_PERIOD_F0)  m->intf_vsync_period[1] = val;
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_SIZE)          m->vig_src_size[0] = val;
        if (off == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_SIZE)          m->vig_src_size[1] = val;
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_XY)            m->vig_src_xy[0] = val;
        if (off == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_XY)            m->vig_src_xy[1] = val;
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC0_ADDR)         m->vig_src0_addr[0] = val;
        if (off == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC0_ADDR)         m->vig_src0_addr[1] = val;
        if (off == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_YSTRIDE0)      m->vig_src_ystride0[0] = val;
        if (off == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_YSTRIDE0)      m->vig_src_ystride0[1] = val;
        if (off == DISP_DPU_CTL0_OFF + DISP_DPU_CTL_FLUSH) {
            m->ctl0_flush = val;
            m->ctl0_flush_count++;
        }
        return;
    }
    if (blk == DISP_BLK_DSI0 || blk == DISP_BLK_DSI1) {
        int idx = (blk == DISP_BLK_DSI1) ? 1 : 0;
        if (off == DISP_DSI_CTRL) {
            m->dsi_ctrl[idx] = val;
            m->dsi_ctrl_writes++;
        }
        if (off == DISP_DSI_VID_COMP_MODE_CTRL) m->dsi_vid_comp[idx] = val;
        if (off == DISP_DSI_TOTAL)              m->dsi_total[idx] = val;
        return;
    }
    if (blk == DISP_BLK_DSI0_PHY || blk == DISP_BLK_DSI1_PHY) {
        int idx = (blk == DISP_BLK_DSI1_PHY) ? 1 : 0;
        m->phy_writes++;
        if (off >= DISP_PHY_CMN_TIMING_CTRL_0 && off < DISP_PHY_CMN_TIMING_CTRL_0 + 14u * 4u) {
            m->phy_timings[idx][(off - DISP_PHY_CMN_TIMING_CTRL_0) / 4u] = val;
        }
    }
}

static int mock_send_dcs(void *vctx, uint8_t dtype, const uint8_t *buf, size_t len) {
    mock_disp_t *m = (mock_disp_t *)vctx;
    m->dcs_tx_count++;
    if (dtype == DISP_MIPI_DSI_PPS_TX && len == DISP_DSC_PPS_BYTES && buf[0] == 0x11u) {
        m->pps_seen = 1u;
    }
    if (dtype == DISP_MIPI_DSI_DCS_LONG_WRITE && len == 2u) {
        if (buf[0] == 0xb3u) m->last_b3 = buf[1];
        if (buf[0] == 0xb2u) m->last_b2 = buf[1];
    }
    return 0;
}

static int mock_read_maker(void *vctx, uint8_t *maker_out) {
    (void)vctx;
    *maker_out = DISP_PANEL_MAKER_CSOT_36;
    return 0;
}

static void test_constants_and_tlmm(void) {
    CHECK(DISP_DISPCC_BASE == 0x0af00000ULL);
    CHECK(DISP_MDSS_BASE == 0x0ae00000ULL);
    CHECK(DISP_DPU_BASE == 0x0ae01000ULL);
    CHECK(DISP_DSI0_BASE == 0x0ae94000ULL);
    CHECK(DISP_DSI1_BASE == 0x0ae96000ULL);
    CHECK(DISP_DSI0_PHY_BASE == 0x0ae94400ULL);
    CHECK(DISP_DSI1_PHY_BASE == 0x0ae96400ULL);
    CHECK(DISP_MDSS_GIC_INTID == 115u);
    CHECK(DISP_MDSS_SMMU_SID_UNSEC == 0x0820u);

    // Exact TLMM tile verification against sm8250.dtsi L5134-5136 & pinctrl-sm8250.c:
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_DVDD_LDO)    == 0x0f90d000ULL);  // GPIO 13 NORTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_DVDD_BUCK)   == 0x0f524000ULL);  // GPIO 36 SOUTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_TE_VSYNC)    == 0x0f942000ULL);  // GPIO 66 NORTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_PANEL_RESET) == 0x0f54b000ULL);  // GPIO 75 SOUTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_BL_ENP_5P5)  == 0x0f582000ULL);  // GPIO 130 SOUTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_BL_ENN_5P5)  == 0x0f583000ULL);  // GPIO 131 SOUTH
    CHECK(DISP_TLMM_BASE + pipa_disp_tlmm_off(DISP_GPIO_KTZ8866_HWEN)== 0x0f18b000ULL);  // GPIO 139 WEST
}

static void test_modes_dfps_and_dsc_pps(void) {
    const pipa_disp_mode_t *m120 = pipa_disp_select_mode(120u);
    const pipa_disp_mode_t *m144 = pipa_disp_select_mode(144u);
    const pipa_disp_mode_t *m60  = pipa_disp_select_mode(60u);
    const pipa_disp_mode_t *m90  = pipa_disp_select_mode(90u);

    CHECK(pipa_disp_mode_htotal(m120) == 2096u);
    CHECK(pipa_disp_mode_vtotal(m120) == 3122u);
    CHECK(m120->pclk_khz == 785245u);
    CHECK(m144->pclk_khz == 942295u);
    CHECK(m144->dsi_bitclk_hz == 0x3c061800u);
    CHECK(pipa_disp_mode_vtotal(m60) == 6244u);
    CHECK(pipa_disp_calc_dfps_vfp(120u, 3122u, 26u, 60u) == 3148u);
    CHECK(pipa_disp_calc_dfps_vfp(120u, 3122u, 26u, 90u) == 1067u);
    CHECK(pipa_disp_calc_dfps_vfp(120u, 3122u, 26u, 144u) == 0u);  // cannot porch-stretch above base fps
    CHECK(m90->vfp == 1067u);

    // Check DPU INTF & DSI compression timing regs for 120 Hz:
    pipa_intf_timing_regs_t regs;
    pipa_disp_compute_link_regs(m120, &regs);
    // Compressed Hactive per DSI link = 900 * 8 / 24 = 300; dsc_htot = 300 + 100 + 2 + 46 = 448
    CHECK(regs.hsync_ctl == ((448u << 16) | 2u));
    CHECK(regs.vsync_period_f0 == 3122u * 448u);
    CHECK((regs.dsi_vid_comp_ctrl >> 16) == 900u);  // 2 slices * 450 B
    CHECK(((regs.dsi_vid_comp_ctrl >> 8) & 0x3fu) == DISP_MIPI_DSI_COMPRESSED_PIXEL);
    CHECK((regs.dsi_vid_comp_ctrl & 1u) == 1u);

    // Check VESA DSC v1.1 128-byte PPS payload:
    uint8_t pps[DISP_DSC_PPS_BYTES];
    pipa_disp_pack_nt36532_pps(pps);
    CHECK(pps[0] == 0x11u);
    CHECK(pps[3] == 0x89u);
    CHECK(pps[4] == 0x30u);
    CHECK(pps[5] == 0x80u);
    CHECK(((uint16_t)pps[6] << 8 | pps[7]) == 2880u);
    CHECK(((uint16_t)pps[8] << 8 | pps[9]) == 1800u);
    CHECK(((uint16_t)pps[10] << 8 | pps[11]) == 20u);
    CHECK(((uint16_t)pps[12] << 8 | pps[13]) == 450u);
    CHECK(((uint16_t)pps[14] << 8 | pps[15]) == 450u);
    CHECK(pps[44] == 0x0eu && pps[57] == 0x7eu);
}

static void test_dsi_packets_ecc_and_crc(void) {
    // MIPI DSI short write (Sleep Out 0x11)
    uint8_t spkt[4];
    CHECK(pipa_dsi_build_short_pkt(0u, DISP_MIPI_DSI_DCS_SHORT_WRITE, 0x11u, 0x00u, spkt) == 4u);
    CHECK(spkt[0] == 0x05u && spkt[1] == 0x11u && spkt[2] == 0x00u);
    // ECC for [0x05, 0x11, 0x00]: verified against MIPI DSI Hamming matrix
    CHECK(spkt[3] == pipa_dsi_calc_ecc(0x05u, 0x11u, 0x00u));
    CHECK((spkt[3] & 0xc0u) == 0u);  // 6-bit ECC

    // MIPI DSI long write (DCS page select 0xff 0x10)
    uint8_t lpkt[16];
    const uint8_t payload[2] = { 0xffu, 0x10u };
    size_t n = pipa_dsi_build_long_pkt(0u, DISP_MIPI_DSI_DCS_LONG_WRITE, payload, 2u, lpkt, sizeof(lpkt));
    CHECK(n == 8u);
    CHECK(lpkt[0] == 0x39u && lpkt[1] == 0x02u && lpkt[2] == 0x00u);
    CHECK(lpkt[4] == 0xffu && lpkt[5] == 0x10u);
    uint16_t crc = pipa_dsi_calc_crc16(payload, 2u);
    CHECK(lpkt[6] == (uint8_t)(crc & 0xffu) && lpkt[7] == (uint8_t)(crc >> 8));
}

static void test_serror_gate_and_stages(void) {
    // 1. Prove Stage 1 NEVER touches MDSS/DPU/DSI even when clocks are OFF!
    mock_disp_t m;
    memset(&m, 0, sizeof(m));
    m.gcc_disp_ahb    = DISP_CBCR_CLK_OFF;
    m.gcc_disp_hf_axi = DISP_CBCR_CLK_OFF;
    m.mdss_gdsc       = DISP_GDSC_SW_COLLAPSE;
    m.dispcc_ahb      = DISP_CBCR_CLK_OFF;
    m.dispcc_mdp      = DISP_CBCR_CLK_OFF;
    m.dispcc_xo       = DISP_CBCR_CLK_OFF;
    m.dispcc_vsync    = DISP_CBCR_CLK_OFF;
    m.dispcc_esc0     = DISP_CBCR_CLK_OFF;
    m.dispcc_esc1     = DISP_CBCR_CLK_OFF;
    m.mdss_hw_ver     = 0x60000000u;
    m.dpu_hw_ver      = 0x60000000u;
    m.dsi0_ver        = 0x02040001u;
    m.dsi1_ver        = 0x02040001u;
    m.intf_frame_count[0] = 120u;
    m.intf_frame_count[1] = 120u;

    pipa_disp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_send_dcs, mock_read_maker, &m };
    pipa_disp_state_t st;
    memset(&st, 0, sizeof(st));

    CHECK(pipa_disp_run_stage(1u, 120u, &ops, &st) == 0);
    CHECK(st.stage_done == 1u);
    CHECK(st.clocks_safe == 0u);
    CHECK(m.mdss_touched == 0u);
    CHECK(st.gpio_power_mask == 0x3fu);

    // 2. Prove Stage 2 REFUSES to touch MDSS if GDSC fails to power on (SError prevention)!
    m.block_gdsc_on = 1u;
    CHECK(pipa_disp_run_stage(2u, 120u, &ops, &st) == -110);
    CHECK(m.mdss_touched == 0u);
    CHECK(st.clocks_safe == 0u);

    // 3. Full Stages 1..4 bring-up at 144 Hz!
    m.block_gdsc_on = 0u;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_disp_run_stage(4u, 144u, &ops, &st) == 0);
    CHECK(st.stage_done == 4u);
    CHECK(st.clocks_safe == 1u);
    CHECK(st.dpu_hw_ver == 0x60000000u);
    CHECK(st.dsi0_ver == 0x02040001u && st.dsi1_ver == 0x02040001u);
    CHECK(st.panel_maker == DISP_PANEL_MAKER_CSOT_36);
    CHECK(st.active_hz == 144u && st.active_vfp == 26u && st.dsc_enabled == 1u);
    CHECK(m.pps_seen == 1u && m.last_b3 == 0x00u && m.last_b2 == 0x00u);
    CHECK(m.intf_en[0] == 1u && m.intf_en[1] == 1u);
    CHECK(st.intf1_frame_count == 120u && st.intf2_frame_count == 120u);
    CHECK(m.phy_timings[0][1] == 0x22u && m.phy_timings[1][12] == 0x1cu && m.phy_timings[1][13] == 0x0eu);
    CHECK((m.dsi_ctrl[0] & DISP_DSI_CTRL_VID_MODE_EN) != 0u);
    CHECK((m.dsi_ctrl[1] & DISP_DSI_CTRL_VID_MODE_EN) != 0u);

    // 4. Runtime DFPS switch to 60 Hz (VFP porch extension -> 3148, DCS 0xb3=0x40, 0xb2=0x91)!
    CHECK(pipa_disp_apply_mode(&ops, &st, 60u) == 0);
    CHECK(st.active_hz == 60u && st.active_vfp == 3148u && st.perf_preset_120hz == 0u);
    CHECK(m.last_b3 == 0x40u && m.last_b2 == 0x91u);
    CHECK(m.intf_vsync_period[0] == 6244u * 448u);
    CHECK(m.intf_vsync_period[1] == 6244u * 448u);
}

static void test_zero_copy_scanout_and_120hz_preset(void) {
    // 1. Verify exact hardware SSPP/CTL offsets (FlipProbe.cpp L84-88 / dpu_6_0_sm8250.h):
    CHECK(DISP_DPU_VIG0_OFF == 0x04000u);
    CHECK(DISP_DPU_VIG1_OFF == 0x06000u);
    CHECK(DISP_SSPP_SRC_SIZE == 0x000u);
    CHECK(DISP_SSPP_SRC_XY == 0x008u);
    CHECK(DISP_SSPP_SRC0_ADDR == 0x014u);
    CHECK(DISP_SSPP_SRC_YSTRIDE0 == 0x024u);
    CHECK(DISP_DPU_CTL0_OFF == 0x01000u);
    CHECK(DISP_DPU_CTL_FLUSH == 0x018u);
    CHECK(DISP_CTL_FLUSH_DUAL_VIG == 0x3u);
    CHECK(DISP_PERF_PRESET_HZ == 120u);

    // 2. Verify boot-arg resolution for `pipa-display-hz=120` & opt-in `pipa-perf=1`:
    CHECK(pipa_disp_resolve_target_hz(120u, 1, 0) == 120u);
    CHECK(pipa_disp_resolve_target_hz(60u, 1, 1) == 60u);   // explicit hz overrides perf preset
    CHECK(pipa_disp_resolve_target_hz(144u, 1, 0) == 144u);
    CHECK(pipa_disp_resolve_target_hz(75u, 1, 0) == 120u);  // unsupported rate falls back to 120 Hz
    CHECK(pipa_disp_resolve_target_hz(0u, 0, 1) == 120u);   // pipa-perf=1 picks 120 Hz preset
    CHECK(pipa_disp_resolve_target_hz(0u, 0, 0) == 120u);

    // 3. SError guard: present MUST refuse and NOT touch DPU when clocks_safe == 0:
    mock_disp_t m;
    memset(&m, 0, sizeof(m));
    m.mdss_hw_ver = 0x60000000u;
    m.dpu_hw_ver  = 0x60000000u;
    pipa_disp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_send_dcs, mock_read_maker, &m };
    pipa_disp_state_t st;
    memset(&st, 0, sizeof(st));

    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000000ULL, 1800u, 2880u, 7200u) == -13);
    CHECK(m.mdss_touched == 0u && m.ctl0_flush_count == 0u);

    // 4. Bring up stage 4 with 120 Hz performance preset (`pipa-display-hz=120`):
    CHECK(pipa_disp_run_stage(4u, DISP_PERF_PRESET_HZ, &ops, &st) == 0);
    CHECK(st.active_hz == 120u && st.active_vfp == 26u && st.perf_preset_120hz == 1u);
    CHECK(m.intf_vsync_period[0] == 3122u * 448u);
    CHECK(m.intf_vsync_period[1] == 3122u * 448u);
    CHECK(m.last_b3 == 0x40u && m.last_b2 == 0x91u);

    // Verify switching away and re-applying 120 Hz perf preset works:
    CHECK(pipa_disp_apply_mode(&ops, &st, 144u) == 0);
    CHECK(st.active_hz == 144u && st.perf_preset_120hz == 0u);
    CHECK(pipa_disp_apply_perf_preset(&ops, &st) == 0);
    CHECK(st.active_hz == 120u && st.perf_preset_120hz == 1u);

    // 5. Validation checks on zero-copy scanout parameters:
    CHECK(pipa_disp_present_phys(&ops, &st, 0ULL, 1800u, 2880u, 7200u) == -22);          // null PA
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000004ULL, 1800u, 2880u, 7200u) == -22); // unaligned PA
    CHECK(pipa_disp_present_phys(&ops, &st, 0x100080000ULL, 1800u, 2880u, 7424u) == -75);// > 4 GiB without SMMU IOVA
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000000ULL, 1799u, 2880u, 7200u) == -22); // odd width
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000000ULL, 1800u, 2880u, 7184u) == -22); // stride < width*4
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000000ULL, 1800u, 2880u, 7204u) == -22); // stride not 16B aligned
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9c000000ULL, 1800u, 2880u, 0x10000u) == -22); // stride > 16-bit reg
    CHECK(m.ctl0_flush_count == 0u);

    // 6. Native 1800x2880 zero-copy present (64B-aligned compositor surface, stride 7424):
    //    Verify exact write order (VIG0 stride/addr, VIG1 stride/addr, CTL0 flush=0x3) & SRC_SIZE/XY untouched!
    m.dpu_write_log_n = 0u;
    CHECK(pipa_disp_present_phys(&ops, &st, 0x9e000000ULL, 1800u, 2880u, 7424u) == 0);
    CHECK(m.dpu_write_log_n == 5u);
    CHECK(m.dpu_write_log[0] == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_YSTRIDE0);
    CHECK(m.dpu_write_log[1] == DISP_DPU_VIG0_OFF + DISP_SSPP_SRC0_ADDR);
    CHECK(m.dpu_write_log[2] == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_YSTRIDE0);
    CHECK(m.dpu_write_log[3] == DISP_DPU_VIG1_OFF + DISP_SSPP_SRC0_ADDR);
    CHECK(m.dpu_write_log[4] == DISP_DPU_CTL0_OFF + DISP_DPU_CTL_FLUSH);
    CHECK(m.vig_src0_addr[0] == 0x9e000000u && m.vig_src0_addr[1] == 0x9e000000u);
    CHECK(m.vig_src_ystride0[0] == 7424u && m.vig_src_ystride0[1] == 7424u);
    CHECK(m.vig_src_size[0] == 0u && m.vig_src_size[1] == 0u);  // untouched for native full-panel scanout
    CHECK(m.ctl0_flush == DISP_CTL_FLUSH_DUAL_VIG && m.ctl0_flush_count == 1u);
    CHECK(st.scanout_fb_pa == 0x9e000000ULL && st.scanout_stride == 7424u && st.scanout_flushes == 1u);

    // 7. Sub-panel geometry present (1280x720, stride 5120): programs half-pipe SRC_SIZE & SRC_XY + CTL0 flush:
    m.dpu_write_log_n = 0u;
    CHECK(pipa_disp_present_phys(&ops, &st, 0x88000000ULL, 1280u, 720u, 5120u) == 0);
    CHECK(m.vig_src_size[0] == ((719u << 16) | 639u));
    CHECK(m.vig_src_size[1] == ((719u << 16) | 639u));
    CHECK(m.vig_src_xy[0] == 0u && m.vig_src_xy[1] == 640u);
    CHECK(m.vig_src0_addr[0] == 0x88000000u && m.vig_src0_addr[1] == 0x88000000u);
    CHECK(m.vig_src_ystride0[0] == 5120u && m.vig_src_ystride0[1] == 5120u);
    CHECK(m.ctl0_flush == DISP_CTL_FLUSH_DUAL_VIG && m.ctl0_flush_count == 2u);
    CHECK(st.scanout_width == 1280u && st.scanout_height == 720u && st.scanout_flushes == 2u);
}

static int mock_send_dcs_eoverflow(void *vctx, uint8_t dtype, const uint8_t *buf, size_t len) {
    mock_disp_t *m = (mock_disp_t *)vctx;
    (void)dtype;
    (void)buf;
    (void)len;
    m->dcs_tx_count++;
    return -75;  // Simulates XNU >4 GiB RAM where <4 GiB CMD DMA buffer is unavailable
}

static void test_dsi6g_shift_and_handoff(void) {
    // 1. Verify SM8250 DSI 6G +4 byte register shift (dsi_host.c L47-81, L1912):
    CHECK(DISP_DSI_6G_HW_VERSION == 0x000u);
    CHECK(DISP_DSI_6G_REG_SHIFT == 0x004u);
    CHECK(DISP_DSI_CTRL == 0x004u);
    CHECK(DISP_DSI_VID_CFG0 == 0x010u);
    CHECK(DISP_DSI_TOTAL == 0x02cu);
    CHECK(DISP_DSI_INTR_CTRL == 0x110u);
    CHECK(DISP_DSI_CLK_CTRL == 0x11cu);
    CHECK(DISP_DSI_VERSION == 0x1f4u);
    CHECK(DISP_DSI_VID_COMP_MODE_CTRL == 0x2a0u);

    // 2. UEFI continuous-splash handoff: DSI_6G_HW_VERSION=0x20040001 at 0x000, DSI_CTRL active at 0x004,
    //    INTF1/2 timing enabled, VIG0 scanning out 0x9c000000 stride 7200, send_dcs returns -75.
    //    Must reach Stage 4 with err=0, ho=1, ZERO PHY writes, ZERO DSI_CTRL writes, ZERO DCS TX!
    mock_disp_t m;
    memset(&m, 0, sizeof(m));
    m.gcc_disp_ahb        = DISP_CBCR_CLK_ENABLE;
    m.gcc_disp_hf_axi     = DISP_CBCR_CLK_ENABLE;
    m.mdss_gdsc           = DISP_GDSC_PWR_ON;
    m.dispcc_xo           = DISP_CBCR_CLK_ENABLE;
    m.dispcc_ahb          = DISP_CBCR_CLK_ENABLE;
    m.dispcc_mdp          = DISP_CBCR_CLK_ENABLE;
    m.dispcc_vsync        = DISP_CBCR_CLK_ENABLE;
    m.dispcc_esc0         = DISP_CBCR_CLK_ENABLE;
    m.dispcc_esc1         = DISP_CBCR_CLK_ENABLE;
    m.mdss_hw_ver         = 0x60000000u;
    m.dpu_hw_ver          = 0x60000000u;
    m.dsi0_6g_ver         = 0x20040001u;  // bit 1 == 0! Must NOT be confused with DSI_CTRL!
    m.dsi1_6g_ver         = 0x20040001u;
    m.dsi_ctrl[0]         = DISP_DSI_CTRL_ENABLE | DISP_DSI_CTRL_VID_MODE_EN | DISP_DSI_CTRL_ALL_4_LANES | DISP_DSI_CTRL_CLK_EN;
    m.dsi_ctrl[1]         = m.dsi_ctrl[0];
    m.dsi_vid_comp[0]     = 0x03840b41u;
    m.intf_en[0]          = 1u;
    m.intf_en[1]          = 1u;
    m.intf_hsync_ctl[0]   = (448u << 16) | 2u;
    m.intf_vsync_period[0]= 3122u * 448u;
    m.intf_frame_count[0] = 420u;
    m.intf_frame_count[1] = 420u;
    m.vig_src0_addr[0]    = 0x9c000000u;
    m.vig_src_ystride0[0] = 7200u;

    pipa_disp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_send_dcs_eoverflow, mock_read_maker, &m };
    pipa_disp_state_t st;
    memset(&st, 0, sizeof(st));

    CHECK(pipa_disp_run_stage(4u, 120u, &ops, &st) == 0);
    CHECK(st.stage_done == 4u && st.last_error == 0);
    CHECK(st.clocks_safe == 1u && st.handoff_active == 1u);
    CHECK(st.dsi0_ver == 0x20040001u && st.dsi1_ver == 0x20040001u);
    CHECK(st.active_hz == 120u && st.dsc_enabled == 1u);
    CHECK(st.scanout_fb_pa == 0x9c000000ULL && st.scanout_stride == 7200u);
    CHECK(st.intf1_frame_count == 420u && st.intf2_frame_count == 420u);
    CHECK(m.phy_writes == 0u && m.dsi_ctrl_writes == 0u && m.dcs_tx_count == 0u);

    // 3. Sentinel 0xffffffff reads must NOT spoof handoff_active == 1:
    m.dsi_ctrl[0] = 0xffffffffu;
    m.dsi_ctrl[1] = 0xffffffffu;
    m.intf_en[0]  = 0xffffffffu;
    m.intf_en[1]  = 0xffffffffu;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_disp_run_stage(2u, 120u, &ops, &st) == 0);
    CHECK(st.handoff_active == 0u);
}

static void test_dfps_handoff_120hz_upgrade(void) {
    mock_disp_t m;
    memset(&m, 0, sizeof(m));
    m.gcc_disp_ahb       = DISP_CBCR_CLK_ENABLE;
    m.gcc_disp_hf_axi    = DISP_CBCR_CLK_ENABLE;
    m.mdss_gdsc          = DISP_GDSC_PWR_ON;
    m.dispcc_xo          = DISP_CBCR_CLK_ENABLE;
    m.dispcc_ahb         = DISP_CBCR_CLK_ENABLE;
    m.dispcc_mdp         = DISP_CBCR_CLK_ENABLE;
    m.dispcc_vsync       = DISP_CBCR_CLK_ENABLE;
    m.dispcc_esc0        = DISP_CBCR_CLK_ENABLE;
    m.dispcc_esc1        = DISP_CBCR_CLK_ENABLE;
    m.mdss_hw_ver        = 0x60000000u;
    m.dpu_hw_ver         = 0x60000000u;
    m.dsi0_6g_ver        = 0x20040001u;
    m.dsi1_6g_ver        = 0x20040001u;
    m.dsi_ctrl[0]        = DISP_DSI_CTRL_ENABLE | DISP_DSI_CTRL_VID_MODE_EN;
    m.dsi_ctrl[1]        = DISP_DSI_CTRL_ENABLE | DISP_DSI_CTRL_VID_MODE_EN;
    m.intf_en[0]         = 1u;
    m.intf_en[1]         = 1u;
    m.intf_hsync_ctl[0]  = (448u << 16) | 2u;
    m.intf_vsync_period[0] = 6244u * 448u;  // UEFI booted at 60 Hz
    m.dsi_vid_comp[0]    = 1u;

    pipa_disp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_send_dcs, mock_read_maker, &m };
    pipa_disp_state_t st;
    memset(&st, 0, sizeof(st));

    CHECK(pipa_disp_run_stage(4u, 120u, &ops, &st) == 0);
    CHECK(st.handoff_active == 1u && st.active_hz == 60u && m.phy_writes == 0u && m.dsi_ctrl_writes == 0u);

    // Glitch-free DFPS upgrade 60 Hz -> 120 Hz must NOT touch PHYs or DSI_CTRL!
    CHECK(pipa_disp_apply_dfps_handoff(&ops, &st, 120u) == 0);
    CHECK(st.active_hz == 120u && st.active_vfp == 26u && st.perf_preset_120hz == 1u);
    CHECK(m.phy_writes == 0u && m.dsi_ctrl_writes == 0u);
    CHECK(m.intf_vsync_period[0] == 3122u * 448u && m.intf_vsync_period[1] == 3122u * 448u);
    CHECK(m.dsi_total[0] == ((3121u << 16) | 447u) && m.dsi_total[1] == ((3121u << 16) | 447u));
    CHECK(m.last_b3 == 0x40u && m.last_b2 == 0x91u);

    // 144 Hz triggers 7nm DSI PHY PLL reprogramming (1007.03232 MHz) and updates mode cleanly.
    CHECK(pipa_disp_apply_dfps_handoff(&ops, &st, 144u) == 0);
    CHECK(st.active_hz == 144u && st.active_bitclk_hz == 1007032320u && m.phy_writes > 0u);
    CHECK(st.pll_bias_refcnt == 2u);
}

static void test_dpu_vsync_irq_and_10bpc_pps(void) {
    // Verify SM8250 DPU 6.0 top-level interrupt offsets & INTF1 VSync bit (Linux v6.6 dpu_hwio.h / dpu_6_0_sm8250.h):
    CHECK(DISP_DPU_INTR_EN == 0x00010u);
    CHECK(DISP_DPU_INTR_STATUS == 0x00014u);
    CHECK(DISP_DPU_INTR_CLEAR == 0x00018u);
    CHECK(DISP_DPU_INTR_INTF1_UNDERRUN == (1u << 26));
    CHECK(DISP_DPU_INTR_INTF1_VSYNC == (1u << 27));
    CHECK(DISP_MDSS_GIC_INTID == 115u);

    // Verify 10-bpc / 8-bpp VESA DSC v1.1 PPS keeps 1800x2880 & 450x20 slice geometry while updating bpc & QP bounds:
    uint8_t pps8[DISP_DSC_PPS_BYTES], pps10[DISP_DSC_PPS_BYTES];
    pipa_disp_pack_nt36532_pps(pps8);
    pipa_disp_pack_nt36532_pps_10bpc(pps10);
    CHECK(pps8[3] == 0x89u);
    CHECK(pps10[3] == 0xabu);   // 10 bpc, 11-bit linebuf depth
    CHECK(pps10[5] == pps8[5]); // same 8.0 bpp compressed link rate
    CHECK(pps10[6] == 0x0bu && pps10[7] == 0x40u);  // 2880
    CHECK(pps10[8] == 0x07u && pps10[9] == 0x08u);  // 1800
    CHECK(pps10[12] == 0x01u && pps10[13] == 0xc2u); // slice_width = 450
    CHECK(pps10[36] == 0x07u && pps10[37] == 0x10u); // flatness_min/max_qp
    CHECK(pps10[41] == 0x0fu && pps10[42] == 0x0fu); // rc_quant_incr_limit0/1
}

typedef struct dcs_seq_log {
    uint8_t  cmds[16];
    uint32_t count;
    uint32_t delay_us_total;
    uint32_t bl_dcs_seen;
} dcs_seq_log_t;

static uint32_t seq_rd32_nolock(void *ctx, int blk, uint32_t off) {
    (void)ctx; (void)blk; (void)off;
    return 0u;  // PHY status bit 0 stays 0 to exercise lock-timeout bias release (patch 0184)
}
static void seq_wr32_noop(void *ctx, int blk, uint32_t off, uint32_t val) {
    (void)ctx; (void)blk; (void)off; (void)val;
}
static void seq_udelay(void *ctx, uint32_t us) {
    ((dcs_seq_log_t *)ctx)->delay_us_total += us;
}
static int seq_send_dcs(void *ctx, uint8_t dtype, const uint8_t *buf, size_t len) {
    dcs_seq_log_t *log = (dcs_seq_log_t *)ctx;
    (void)dtype;
    if (len >= 1u) {
        if (buf[0] == 0x51u || buf[0] == 0x53u) log->bl_dcs_seen++;
        if (log->count < 16u) log->cmds[log->count++] = buf[0];
    }
    return 0;
}

static void test_144hz_pll1_bias_dsc_and_panel_blank(void) {
    // 7nm DSI PHY PLL fractional-N divider math for 144 Hz (1007.03232 MHz) and 60/90/120 Hz (839.1936 MHz)
    pipa_disp_dsi_pll_cfg_t cfg120, cfg144;
    CHECK(pipa_disp_calc_dsi_pll_7nm(839193600u, &cfg120) == 0);
    CHECK(pipa_disp_calc_dsi_pll_7nm(1007032320u, &cfg144) == 0);
    CHECK(cfg120.pll_system_muxes == 0xc0u && cfg144.pll_system_muxes == 0xc0u);
    CHECK(cfg144.actual_bitclk_hz >= 1007031320u && cfg144.actual_bitclk_hz <= 1007033320u);
    CHECK(cfg120.actual_bitclk_hz >= 839192600u && cfg120.actual_bitclk_hz <= 839194600u);
    CHECK(cfg144.dec_start > cfg120.dec_start);

    // Patch 0199: DISP_CC_PLL1 spurious retune guard
    uint32_t recon = pipa_disp_pll1_reconstruct_hz(DISP_CC_MDP_DIV7_RATE_HZ, 7u);
    CHECK(pipa_disp_pll1_should_retune(DISP_CC_PLL1_NOMINAL_HZ, recon) == 0);
    CHECK(pipa_disp_pll1_should_retune(839193600u, 1007032320u) == 1);
    CHECK(pipa_disp_pll1_should_retune(839193600u, 839193600u) == 0);

    // Patch 0190: SM8250 DPU 6.0 DSC/PINGPONG pairing
    CHECK(pipa_disp_dsc_pp_pair_valid(0, 0) == 1);
    CHECK(pipa_disp_dsc_pp_pair_valid(1, 1) == 1);
    CHECK(pipa_disp_dsc_pp_pair_valid(0, 1) == 0);
    CHECK(pipa_disp_dsc_pp_pair_valid(1, 0) == 0);

    // Patch 0184: PLL lock timeout releases bias refs on slave then master (no leak)
    dcs_seq_log_t log;
    memset(&log, 0, sizeof(log));
    pipa_disp_ops_t ops = { seq_rd32_nolock, seq_wr32_noop, seq_udelay, seq_send_dcs, NULL, &log };
    pipa_disp_state_t st;
    memset(&st, 0, sizeof(st));
    st.clocks_safe = 1u;
    CHECK(pipa_disp_program_dsi_pll_7nm(&ops, &st, 1007032320u) == -110);
    CHECK(st.pll_bias_refcnt == 0u);

    // Patches 0004 & 0005: true NT36532 DCS sleep/blank sequence (0x28/0x10 -> 0x11/0x29), zero 0x51/0x53
    CHECK(pipa_disp_panel_blank(&ops, &st, 1) == 0);
    CHECK(st.panel_blanked == 1u && log.count == 2u && log.cmds[0] == 0x28u && log.cmds[1] == 0x10u);
    CHECK(pipa_disp_panel_blank(&ops, &st, 1) == 0 && log.count == 2u);  // idempotent
    CHECK(pipa_disp_panel_blank(&ops, &st, 0) == 0);
    CHECK(st.panel_blanked == 0u && log.count == 4u && log.cmds[2] == 0x11u && log.cmds[3] == 0x29u);
    CHECK(log.bl_dcs_seen == 0u);
    CHECK(log.delay_us_total >= 220000u);

    // Cross-subsystem pipa_disp_set_power_seq(0/1) matches DCS 0x28/0x10 and 0x11/0x29.
    CHECK(pipa_disp_set_power_seq(&ops, &st, 0) == 0 && st.panel_blanked == 1u);
    CHECK(log.count == 6u && log.cmds[4] == 0x28u && log.cmds[5] == 0x10u);
    CHECK(pipa_disp_set_power_seq(&ops, &st, 1) == 0 && st.panel_blanked == 0u);
    CHECK(log.count == 8u && log.cmds[6] == 0x11u && log.cmds[7] == 0x29u);
}

int main(void) {
    test_constants_and_tlmm();
    test_modes_dfps_and_dsc_pps();
    test_dsi_packets_ecc_and_crc();
    test_serror_gate_and_stages();
    test_zero_copy_scanout_and_120hz_preset();
    test_dfps_handoff_120hz_upgrade();
    test_dsi6g_shift_and_handoff();
    test_dpu_vsync_irq_and_10bpc_pps();
    test_144hz_pll1_bias_dsc_and_panel_blank();
    printf("DisplayTests: all tests passed (NT36532 60/90/120/144 Hz, 144 Hz PLL1, bias/DSC pairing, DCS sleep, DSC v1.1 PPS, SError guard)\n");
    return 0;
}
