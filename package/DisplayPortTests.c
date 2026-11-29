// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for Xiaomi Pad 6 (pipa, SM8250) USB-C DisplayPort Alt Mode
// (`DisplayPortBoard.h`). Verifies MDSS DP & QMP v4 Combo PHY register maps, SError clock guard,
// CC1/CC2 orientation & FSA4480 alt-mode hook, DP AUX native/I2C-over-AUX transactions with DEFER retry,
// DPCD 1.4 capability parsing, EDID 1.4 validation & DTD parsing, DP Link Training (CR+EQ + fallback),
// MSA/M-N calculation, and end-to-end stages 1..4 bring-up.
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "DisplayPortBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct mock_dp {
    uint32_t gcc_disp_ahb;
    uint32_t gcc_disp_hf_axi;
    uint32_t mdss_gdsc;
    uint32_t dispcc_xo;
    uint32_t dispcc_ahb;
    uint32_t dispcc_dp_aux;
    uint32_t dispcc_dp_link;
    uint32_t dispcc_dp_link_intf;
    uint32_t dispcc_dp_pixel;
    uint32_t dp_hw_ver;
    uint32_t hpd_status;
    uint32_t dp_state_ctrl;
    uint32_t dp_cfg_ctrl;
    uint32_t dp_lane_map;
    uint32_t dp_mvid;
    uint32_t dp_nvid;
    uint32_t dp_p0_en;
    uint32_t qmp_phy_mode;
    uint32_t qmp_vco_div;
    uint32_t qmp_txa_drv;
    uint32_t qmp_txa_emp;
    uint32_t qmp_com_typec;
    uint8_t  ctrl_touched;
    uint8_t  block_gdsc_on;
    int      orientation;
    int      altmode_calls;
    int      altmode_val;

    // Simulated DP AUX FIFO & sink DPCD/EDID
    uint8_t  aux_wr_buf[32];
    size_t   aux_wr_len;
    uint8_t  aux_rd_buf[32];
    size_t   aux_rd_idx;
    uint32_t aux_isr;
    uint8_t  dpcd_mem[0x300];
    uint8_t  edid_mem[128];
    uint8_t  edid_offset;
    uint8_t  defer_once;
    uint8_t  fail_hbr2_eq;
    uint8_t  swing_bump_once;
} mock_dp_t;

static void build_valid_1080p60_edid(uint8_t edid[128]) {
    memset(edid, 0, 128);
    static const uint8_t hdr[8] = { 0x00u, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u };
    memcpy(edid, hdr, 8);
    // PNP ID "DEL" -> D=4, E=5, L=12 => (4<<10)|(5<<5)|12 = 0x10ac
    edid[8] = 0x10u;
    edid[9] = 0xacu;
    edid[10] = 0x34u;
    edid[11] = 0x12u;
    edid[18] = 0x01u;  // EDID 1.4
    edid[19] = 0x04u;

    // DTD #1: 1920x1080@60Hz (CEA-861: pclk=148.50 MHz = 14850 * 10kHz, hact=1920, hblank=280,
    // hsync_off=88, hsync_pw=44, vact=1080, vblank=45, vsync_off=4, vsync_pw=5)
    uint8_t *d = &edid[54];
    d[0] = (uint8_t)(14850u & 0xffu);
    d[1] = (uint8_t)(14850u >> 8);
    d[2] = (uint8_t)(1920u & 0xffu);
    d[3] = (uint8_t)(280u & 0xffu);
    d[4] = (uint8_t)(((1920u >> 4) & 0xf0u) | ((280u >> 8) & 0x0fu));
    d[5] = (uint8_t)(1080u & 0xffu);
    d[6] = (uint8_t)(45u & 0xffu);
    d[7] = (uint8_t)(((1080u >> 4) & 0xf0u) | ((45u >> 8) & 0x0fu));
    d[8] = 88u;
    d[9] = 44u;
    d[10] = (uint8_t)((4u << 4) | 5u);
    d[11] = 0x00u;

    uint32_t sum = 0u;
    for (int i = 0; i < 127; ++i) sum += edid[i];
    edid[127] = (uint8_t)((256u - (sum & 0xffu)) & 0xffu);
}

static void mock_dp_exec_aux(mock_dp_t *m, uint32_t trans) {
    if (m->defer_once) {
        m->defer_once = 0u;
        m->aux_isr = DP_INTR_NACK_DEFER;
        return;
    }
    uint8_t b0 = m->aux_wr_buf[0];
    int is_read = (b0 & 0x10u) ? 1 : 0;
    int is_i2c  = (trans & DP_AUX_TRANS_I2C) ? 1 : 0;
    uint32_t addr = ((uint32_t)(b0 & 0x0fu) << 16) | ((uint32_t)m->aux_wr_buf[1] << 8) | m->aux_wr_buf[2];
    size_t len = (size_t)m->aux_wr_buf[3] + 1u;

    if (!is_i2c) {
        if (is_read) {
            for (size_t i = 0; i < len && (addr + i) < sizeof(m->dpcd_mem); ++i)
                m->aux_rd_buf[i] = m->dpcd_mem[addr + i];
        } else {
            for (size_t i = 0; i < len && (addr + i) < sizeof(m->dpcd_mem); ++i)
                m->dpcd_mem[addr + i] = m->aux_wr_buf[4u + i];

            // Simulate sink link training response when TRAINING_LANE0_SET or TRAINING_PATTERN_SET is written!
            if (addr == DPCD_TRAINING_LANE0_SET || addr == DPCD_TRAINING_PATTERN_SET) {
                uint8_t tps = m->dpcd_mem[DPCD_TRAINING_PATTERN_SET] & 0x0fu;
                uint8_t bw  = m->dpcd_mem[DPCD_LINK_BW_SET];
                uint8_t sw  = m->dpcd_mem[DPCD_TRAINING_LANE0_SET] & 3u;
                if (tps == 1u) {
                    if (m->swing_bump_once && sw < 1u) {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x00u;
                        m->dpcd_mem[DPCD_ADJUST_REQUEST_LANE0_1] = 0x11u;  // ask swing=1 on both lanes
                    } else {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;  // CR_DONE on lane 0 & 1
                        m->dpcd_mem[DPCD_ADJUST_REQUEST_LANE0_1] = 0x00u;
                    }
                } else if (tps == 2u || tps == 3u || tps == 7u) {
                    if (m->fail_hbr2_eq && bw >= DP_LINK_BW_5_4) {
                        // Force CR_DONE only (EQ fails at HBR2/HBR3 -> fallback to HBR 2.7 Gbps!)
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;
                        m->dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = 0x00u;
                    } else {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x77u;  // CR|EQ|SYM_LOCK on both lanes
                        m->dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = DP_INTERLANE_ALIGN_DONE;
                    }
                }
            }
        }
    } else if (addr == 0x50u) {
        if (!is_read) {
            m->edid_offset = m->aux_wr_buf[4];
        } else {
            for (size_t i = 0; i < len && (size_t)(m->edid_offset + i) < 128u; ++i)
                m->aux_rd_buf[i] = m->edid_mem[m->edid_offset + i];
            m->edid_offset = (uint8_t)(m->edid_offset + len);
        }
    }
    m->aux_isr = DP_INTR_AUX_XFER_DONE;
}

static uint32_t mock_rd32(void *vctx, int blk, uint32_t off) {
    mock_dp_t *m = (mock_dp_t *)vctx;
    if (blk == DP_BLK_GCC) {
        if (off == DP_GCC_DISP_AHB_CLK)    return m->gcc_disp_ahb;
        if (off == DP_GCC_DISP_HF_AXI_CLK) return m->gcc_disp_hf_axi;
        return 0u;
    }
    if (blk == DP_BLK_DISPCC) {
        if (off == DP_DISPCC_MDSS_GDSC)         return m->mdss_gdsc;
        if (off == DP_DISPCC_XO_CBCR)           return m->dispcc_xo;
        if (off == DP_DISPCC_MDSS_AHB_CBCR)     return m->dispcc_ahb;
        if (off == DP_DISPCC_DP_AUX_CBCR)       return m->dispcc_dp_aux;
        if (off == DP_DISPCC_DP_LINK_CBCR)      return m->dispcc_dp_link;
        if (off == DP_DISPCC_DP_LINK_INTF_CBCR) return m->dispcc_dp_link_intf;
        if (off == DP_DISPCC_DP_PIXEL_CBCR)     return m->dispcc_dp_pixel;
        return 0u;
    }
    if (blk == DP_BLK_TLMM) {
        if (off == DP_TLMM_PS5169_IN_OUT) return 0x3u;
        return 0u;
    }
    if (blk == DP_BLK_QMP) {
        if (off == DP_QMP_SERDES_OFF + DP_SERDES_C_READY_STATUS) return 0x1u;
        if (off == DP_QMP_SERDES_OFF + DP_SERDES_CMN_STATUS)     return 0x3u;
        if (off == DP_QMP_PHY_OFF + DP_PHY_STATUS)               return 0x3u;
        return 0u;
    }
    m->ctrl_touched = 1u;
    if (blk == DP_BLK_CTRL) {
        if (off == DP_AHB_OFF + DP_REG_HW_VERSION)    return m->dp_hw_ver;
        if (off == DP_AHB_OFF + DP_REG_INTR_STATUS)   return m->aux_isr;
        if (off == DP_AUX_OFF + DP_REG_HPD_INT_STATUS) return m->hpd_status;
        if (off == DP_AUX_OFF + DP_REG_AUX_DATA) {
            if (m->aux_rd_idx == 0u) {
                m->aux_rd_idx++;
                return 0u;  // discarded reply command byte
            }
            uint8_t b = m->aux_rd_buf[m->aux_rd_idx - 1u];
            uint32_t idx = (uint32_t)(m->aux_rd_idx - 1u);
            m->aux_rd_idx++;
            return ((uint32_t)b << DP_AUX_DATA_OFFSET) | (idx << DP_AUX_DATA_INDEX_OFFSET);
        }
    }
    return 0u;
}

static void mock_wr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    mock_dp_t *m = (mock_dp_t *)vctx;
    if (blk == DP_BLK_GCC) {
        if (off == DP_GCC_DISP_AHB_CLK && (val & DP_CBCR_CLK_ENABLE))    m->gcc_disp_ahb = 1u;
        if (off == DP_GCC_DISP_HF_AXI_CLK && (val & DP_CBCR_CLK_ENABLE)) m->gcc_disp_hf_axi = 1u;
        return;
    }
    if (blk == DP_BLK_DISPCC) {
        if (off == DP_DISPCC_MDSS_GDSC && !(val & DP_GDSC_SW_COLLAPSE) && !m->block_gdsc_on)
            m->mdss_gdsc = DP_GDSC_PWR_ON;
        if (off == DP_DISPCC_XO_CBCR && (val & DP_CBCR_CLK_ENABLE))           m->dispcc_xo = 1u;
        if (off == DP_DISPCC_MDSS_AHB_CBCR && (val & DP_CBCR_CLK_ENABLE))     m->dispcc_ahb = 1u;
        if (off == DP_DISPCC_DP_AUX_CBCR && (val & DP_CBCR_CLK_ENABLE))       m->dispcc_dp_aux = 1u;
        if (off == DP_DISPCC_DP_LINK_CBCR && (val & DP_CBCR_CLK_ENABLE))      m->dispcc_dp_link = 1u;
        if (off == DP_DISPCC_DP_LINK_INTF_CBCR && (val & DP_CBCR_CLK_ENABLE)) m->dispcc_dp_link_intf = 1u;
        if (off == DP_DISPCC_DP_PIXEL_CBCR && (val & DP_CBCR_CLK_ENABLE))     m->dispcc_dp_pixel = 1u;
        return;
    }
    if (blk == DP_BLK_QMP) {
        if (off == DP_QMP_COM_OFF + DP_COM_TYPEC_CTRL)  m->qmp_com_typec = val;
        if (off == DP_QMP_PHY_OFF + DP_PHY_MODE)        m->qmp_phy_mode = val;
        if (off == DP_QMP_PHY_OFF + DP_PHY_VCO_DIV)     m->qmp_vco_div = val;
        if (off == DP_QMP_TXA_OFF + DP_TX_DRV_LVL)      m->qmp_txa_drv = val;
        if (off == DP_QMP_TXA_OFF + DP_TX_EMP_POST1_LVL)m->qmp_txa_emp = val;
        return;
    }
    m->ctrl_touched = 1u;
    if (blk == DP_BLK_CTRL) {
        if (off == DP_AUX_OFF + DP_REG_AUX_DATA) {
            if (val & DP_AUX_DATA_READ) {
                m->aux_rd_idx = 0u;
            } else {
                if (val & DP_AUX_DATA_INDEX_WRITE) m->aux_wr_len = 0u;
                if (m->aux_wr_len < sizeof(m->aux_wr_buf))
                    m->aux_wr_buf[m->aux_wr_len++] = (uint8_t)((val >> DP_AUX_DATA_OFFSET) & 0xffu);
            }
        } else if (off == DP_AUX_OFF + DP_REG_AUX_TRANS_CTRL && (val & DP_AUX_TRANS_GO)) {
            mock_dp_exec_aux(m, val);
        } else if (off == DP_AHB_OFF + DP_REG_INTR_STATUS) {
            m->aux_isr &= ~(val >> DP_INTR_ACK_SHIFT);
        } else if (off == DP_LINK_OFF + DP_REG_STATE_CTRL) {
            m->dp_state_ctrl = val;
        } else if (off == DP_LINK_OFF + DP_REG_CONFIG_CTRL) {
            m->dp_cfg_ctrl = val;
        } else if (off == DP_LINK_OFF + DP_REG_LOGICAL2PHYSICAL_LANE) {
            m->dp_lane_map = val;
        } else if (off == DP_LINK_OFF + DP_REG_SOFTWARE_MVID) {
            m->dp_mvid = val;
        } else if (off == DP_LINK_OFF + DP_REG_SOFTWARE_NVID) {
            m->dp_nvid = val;
        } else if (off == DP_P0_OFF + DP_REG_P0_TIMING_ENGINE_EN) {
            m->dp_p0_en = val;
        }
    }
}

static int mock_get_orient(void *vctx) { return ((mock_dp_t *)vctx)->orientation; }
static int mock_set_alt(void *vctx, int en) {
    mock_dp_t *m = (mock_dp_t *)vctx;
    m->altmode_calls++;
    m->altmode_val = en;
    return 0;
}

static void test_constants_and_parsers(void) {
    CHECK(DP_CTRL_BASE == 0x0ae90000ULL);
    CHECK(DP_CTRL_BASE + DP_AUX_OFF == 0x0ae90200ULL);
    CHECK(DP_CTRL_BASE + DP_LINK_OFF == 0x0ae90400ULL);
    CHECK(DP_CTRL_BASE + DP_P0_OFF == 0x0ae91000ULL);
    CHECK(DP_QMP_BASE == 0x088e8000ULL);
    CHECK(DP_QMP_BASE + DP_QMP_SERDES_OFF == 0x088ea000ULL);
    CHECK(DP_QMP_BASE + DP_QMP_TXA_OFF == 0x088ea200ULL);
    CHECK(DP_QMP_BASE + DP_QMP_TXB_OFF == 0x088ea600ULL);
    CHECK(DP_QMP_BASE + DP_QMP_PHY_OFF == 0x088eaa00ULL);
    CHECK(DP_TLMM_BASE + DP_TLMM_PS5169_IN_OUT == 0x0f545004ULL);
    CHECK(pipa_dp_vco_div_for_rate(1620u) == 1u);
    CHECK(pipa_dp_vco_div_for_rate(5400u) == 2u);
    CHECK(pipa_dp_vco_div_for_rate(8100u) == 0u);

    // DPCD parser clamps 4-lane sink to Pipa's 2-lane USB-C DP Alt Mode
    uint8_t dpcd[16] = { 0x14u, DP_LINK_BW_8_1, 0xc4u, 0x80u };
    pipa_dp_caps_t caps;
    CHECK(pipa_dp_parse_dpcd(dpcd, &caps) == 0);
    CHECK(caps.dpcd_rev == 0x14u && caps.max_link_mbps == 8100u);
    CHECK(caps.max_lanes == 2u && caps.enhanced_framing == 1u && caps.tps3_supported == 1u && caps.tps4_supported == 1u);

    // EDID 1.4 validation & DTD parsing (1920x1080@60.000 Hz)
    uint8_t edid[128];
    build_valid_1080p60_edid(edid);
    pipa_edid_mode_t mode;
    CHECK(pipa_dp_parse_edid(edid, &mode) == 0);
    CHECK(mode.valid == 1u);
    CHECK(strcmp(mode.mfg, "DEL") == 0 && mode.product_code == 0x1234u);
    CHECK(mode.hactive == 1920u && mode.hblank == 280u && mode.vactive == 1080u && mode.vblank == 45u);
    CHECK(mode.pclk_khz == 148500u && mode.refresh_mhz == 60000u);

    // Corrupt checksum must be rejected
    edid[127] ^= 0x01u;
    CHECK(pipa_dp_parse_edid(edid, &mode) == -74);
}

static void test_stages_cc1_cc2_and_fallback(void) {
    mock_dp_t m;
    memset(&m, 0, sizeof(m));
    m.gcc_disp_ahb        = DP_CBCR_CLK_OFF;
    m.gcc_disp_hf_axi     = DP_CBCR_CLK_OFF;
    m.mdss_gdsc           = DP_GDSC_SW_COLLAPSE;
    m.dispcc_xo           = DP_CBCR_CLK_OFF;
    m.dispcc_ahb          = DP_CBCR_CLK_OFF;
    m.dispcc_dp_aux       = DP_CBCR_CLK_OFF;
    m.dispcc_dp_link      = DP_CBCR_CLK_OFF;
    m.dispcc_dp_link_intf = DP_CBCR_CLK_OFF;
    m.dispcc_dp_pixel     = DP_CBCR_CLK_OFF;
    m.dp_hw_ver           = 0x10020000u;
    m.hpd_status          = DP_HPD_STATE_CONNECTED;
    m.orientation         = 2;  // CC2 reverse
    m.defer_once          = 1u;
    m.swing_bump_once     = 1u;
    m.dpcd_mem[0]         = 0x14u;
    m.dpcd_mem[1]         = DP_LINK_BW_5_4;  // HBR2 sink
    m.dpcd_mem[2]         = 0xc4u;           // enhanced framing + TPS3 + 4 lanes (clamped to 2)
    m.dpcd_mem[3]         = 0x00u;
    build_valid_1080p60_edid(m.edid_mem);

    pipa_dp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_get_orient, mock_set_alt, &m };
    pipa_dp_state_t st;
    memset(&st, 0, sizeof(st));

    // 1. Stage 1 must NOT touch MDSS DP controller (SError safety!)
    CHECK(pipa_dp_run_stage(1u, &ops, &st) == 0);
    CHECK(st.stage_done == 1u && st.clocks_safe == 0u && m.ctrl_touched == 0u);
    CHECK(st.orientation == 2u && st.ps5169_en_gpio == 1u);

    // 2. Stage 2 must refuse DP MMIO if MDSS_GDSC fails to turn on
    m.block_gdsc_on = 1u;
    CHECK(pipa_dp_run_stage(2u, &ops, &st) == -110);
    CHECK(m.ctrl_touched == 0u);

    // 3. Full Stages 1..4 bring-up on CC2 reverse orientation with DEFER retry + CR swing bump!
    m.block_gdsc_on = 0u;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_dp_run_stage(4u, &ops, &st) == 0);
    CHECK(st.stage_done == 4u && st.link_trained == 1u);
    CHECK(m.altmode_calls == 1 && m.altmode_val == 1 && st.altmode_active == 1u);
    CHECK(m.qmp_phy_mode == DP_PHY_MODE_REVERSE_CC2);
    CHECK(m.qmp_vco_div == 2u);  // HBR2 5.4 Gbps
    CHECK(st.trained_mbps == 5400u && st.trained_lanes == 2u && st.swing_level == 1u);
    CHECK(m.qmp_txa_drv == (pipa_dp_swing_hbr3_hbr2[1][0] | DP_TX_LVL_MUX_EN));
    CHECK(m.dp_lane_map == 0x1bu);  // reversed CC2 lane mapping
    CHECK(m.dp_p0_en == 1u && m.dp_state_ctrl == DP_STATE_CTRL_SEND_VIDEO);
    CHECK(st.edid.hactive == 1920u && st.edid.vactive == 1080u && st.edid.refresh_mhz == 60000u);
    // Mvid = 148500 * 32768 / 540000 = 9011
    CHECK(m.dp_nvid == 0x8000u && m.dp_mvid == 9011u);

    // 4. CC1 normal orientation + HBR2 EQ failure -> automatic fallback to HBR 2.7 Gbps!
    m.orientation = 1;
    m.fail_hbr2_eq = 1u;
    m.swing_bump_once = 0u;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_dp_run_stage(4u, &ops, &st) == 0);
    CHECK(st.link_trained == 1u && st.trained_mbps == 2700u && st.trained_lanes == 2u);
    CHECK(m.qmp_phy_mode == DP_PHY_MODE_NORMAL_CC1 && m.qmp_vco_div == 1u && m.dp_lane_map == 0xe4u);
}

int main(void) {
    test_constants_and_parsers();
    test_stages_cc1_cc2_and_fallback();
    printf("DisplayPortTests: all tests passed (QMP v4 DP PHY, AUX/DPCD/EDID 1.4, CR+EQ training, CC1/CC2, SError guard)\n");
    return 0;
}
