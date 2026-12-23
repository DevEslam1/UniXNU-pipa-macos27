// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for Xiaomi Pad 6 (pipa, SM8250) USB-C DisplayPort Alt Mode
// (`DisplayPortBoard.h`). Verifies MDSS DP & QMP v4 Combo PHY register maps, SError clock guard,
// Parade PS5169 I2C17 redriver (CC1/CC2/safe/2L/4L/defer/busy/restore), DISPCC DP RCG dividers,
// CC1/CC2 orientation & FSA4480 alt-mode hook, DP AUX native/I2C-over-AUX transactions with DEFER retry,
// DPCD 1.4 capability parsing, multi-block CEA-861 EDID parsing, per-lane CR+EQ link training (0154),
// HPD IRQ state machine (plug/unplug/replug/IRQ_HPD), DPU INTF_0 timing math, MSA/M-N calculation,
// DP Audio startup wait gated on plugged state (0087/0098), and end-to-end stages 1..4 bring-up.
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
    uint32_t dispcc_link_div;
    uint32_t dispcc_rcg_updates;
    uint32_t dp_hw_ver;
    uint32_t hpd_status;
    uint32_t hpd_ack;
    uint32_t hpd_mask;
    uint32_t dp_state_ctrl;
    uint32_t dp_cfg_ctrl;
    uint32_t dp_lane_map;
    uint32_t dp_mvid;
    uint32_t dp_nvid;
    uint32_t dp_p0_en;
    uint32_t dp_mainlink_ready;
    uint32_t dp_audio_cfg;
    uint32_t dp_sdp_cfg;
    uint32_t dpu_intf0_en;
    uint32_t dpu_intf0_hsync;
    uint32_t dpu_intf0_vsync;
    uint32_t qmp_phy_mode;
    uint32_t qmp_vco_div;
    uint32_t qmp_txa_drv;
    uint32_t qmp_txa_emp;
    uint32_t qmp_txb_drv;
    uint32_t qmp_txb_emp;
    uint32_t qmp_com_typec;
    uint8_t  ctrl_touched;
    uint8_t  block_gdsc_on;
    int      orientation;
    int      altmode_calls;
    int      altmode_val;

    // Mock PS5169 I2C17 @ 0x28
    uint8_t  ps5169_regs[256];
    int      ps5169_writes;
    int      ps5169_fail_once;

    // Simulated DP AUX FIFO & sink DPCD/EDID (up to 4 blocks = 512 bytes)
    uint8_t  aux_wr_buf[32];
    size_t   aux_wr_len;
    uint8_t  aux_rd_buf[32];
    size_t   aux_rd_idx;
    uint32_t aux_isr;
    uint8_t  dpcd_mem[0x300];
    uint8_t  edid_mem[512];
    uint8_t  edid_seg;
    uint8_t  edid_offset;
    uint8_t  defer_once;
    uint8_t  fail_hbr2_eq;
    uint8_t  swing_bump_once;
    uint8_t  eq_asym_once;
    uint8_t  last_lane0_set;
    uint8_t  last_lane1_set;
} mock_dp_t;

static void build_valid_1080p60_edid(uint8_t edid[128], uint8_t ext_count) {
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

    // DTD #1: 1920x1080@60Hz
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

    edid[126] = ext_count;

    uint32_t sum = 0u;
    for (int i = 0; i < 127; ++i) sum += edid[i];
    edid[127] = (uint8_t)((256u - (sum & 0xffu)) & 0xffu);
}

static void build_valid_cea861_ext(uint8_t ext[128]) {
    memset(ext, 0, 128);
    ext[0] = 0x02u;  // CEA-861 extension tag
    ext[1] = 0x03u;  // Rev 3
    ext[3] = 0x40u;  // Basic audio bit
    // Audio Data Block (tag 1, len 6 = 2 SADs) at offset 4
    ext[4] = (uint8_t)((1u << 5) | 6u);
    ext[5] = 0x09u; ext[6] = 0x07u; ext[7] = 0x07u;   // LPCM 2ch
    ext[8] = 0x15u; ext[9] = 0x07u; ext[10] = 0x50u;  // AC-3 6ch
    // HDMI VSDB (tag 3, len 5, IEEE OUI 00-0C-03) at offset 11
    ext[11] = (uint8_t)((3u << 5) | 5u);
    ext[12] = 0x03u; ext[13] = 0x0cu; ext[14] = 0x00u;
    ext[15] = 0x10u; ext[16] = 0x00u;
    // HF-VSDB (tag 3, len 5, IEEE OUI C4-5D-D8) at offset 17
    ext[17] = (uint8_t)((3u << 5) | 5u);
    ext[18] = 0xd8u; ext[19] = 0x5du; ext[20] = 0xc4u;
    ext[21] = 0x01u; ext[22] = 0x78u;
    ext[2] = 23u;  // DTD start offset

    uint32_t sum = 0u;
    for (int i = 0; i < 127; ++i) sum += ext[i];
    ext[127] = (uint8_t)((256u - (sum & 0xffu)) & 0xffu);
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

            if (addr == DPCD_TRAINING_LANE0_SET) {
                m->last_lane0_set = m->dpcd_mem[DPCD_TRAINING_LANE0_SET];
                m->last_lane1_set = m->dpcd_mem[DPCD_TRAINING_LANE1_SET];
            }
            if (addr == DPCD_TRAINING_LANE0_SET || addr == DPCD_TRAINING_PATTERN_SET) {
                uint8_t tps = m->dpcd_mem[DPCD_TRAINING_PATTERN_SET] & 0x0fu;
                uint8_t bw  = m->dpcd_mem[DPCD_LINK_BW_SET];
                uint8_t sw0 = m->dpcd_mem[DPCD_TRAINING_LANE0_SET] & 3u;
                uint8_t sw1 = m->dpcd_mem[DPCD_TRAINING_LANE1_SET] & 3u;
                if (tps == 1u) {
                    if (m->swing_bump_once && sw0 < 1u) {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x00u;
                        m->dpcd_mem[DPCD_ADJUST_REQUEST_LANE0_1] = 0x11u;
                    } else {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;
                        m->dpcd_mem[DPCD_ADJUST_REQUEST_LANE0_1] = 0x00u;
                    }
                } else if (tps == 2u || tps == 3u || tps == 7u) {
                    if (m->eq_asym_once && (sw0 != 1u || sw1 != 2u)) {
                        // Request asymmetric per-lane adjustment: L0 sw=1 pe=0, L1 sw=2 pe=1 => 0x61
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;
                        m->dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = 0x00u;
                        m->dpcd_mem[DPCD_ADJUST_REQUEST_LANE0_1] = (uint8_t)((1u) | (0u << 2) | (2u << 4) | (1u << 6));
                    } else if (m->fail_hbr2_eq && bw >= DP_LINK_BW_5_4) {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;
                        m->dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = 0x00u;
                    } else {
                        m->dpcd_mem[DPCD_LANE0_1_STATUS] = 0x77u;
                        m->dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = DP_INTERLANE_ALIGN_DONE;
                    }
                }
            }
        }
    } else if (addr == 0x30u) {
        if (!is_read) m->edid_seg = m->aux_wr_buf[4];
    } else if (addr == 0x50u) {
        if (!is_read) {
            m->edid_offset = m->aux_wr_buf[4];
        } else {
            size_t base = (size_t)m->edid_seg * 256u + m->edid_offset;
            for (size_t i = 0; i < len && (base + i) < sizeof(m->edid_mem); ++i)
                m->aux_rd_buf[i] = m->edid_mem[base + i];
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
        if (off == DP_DISPCC_DP_LINK_DIV_REG)   return m->dispcc_link_div;
        return 0u;  // RCG CMD_UPDATE clears immediately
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
    if (blk == DP_BLK_DPU) return 0u;
    m->ctrl_touched = 1u;
    if (blk == DP_BLK_CTRL) {
        if (off == DP_AHB_OFF + DP_REG_HW_VERSION)    return m->dp_hw_ver;
        if (off == DP_AHB_OFF + DP_REG_INTR_STATUS)   return m->aux_isr;
        if (off == DP_AUX_OFF + DP_REG_HPD_INT_STATUS) return m->hpd_status;
        if (off == DP_LINK_OFF + DP_REG_MAINLINK_READY) return m->dp_mainlink_ready;
        if (off == DP_AUX_OFF + DP_REG_AUX_DATA) {
            if (m->aux_rd_idx == 0u) {
                m->aux_rd_idx++;
                return 0u;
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
        if (off == DP_DISPCC_DP_LINK_DIV_REG)                                 m->dispcc_link_div = val;
        if ((off == DP_DISPCC_DP_AUX_CMD_RCGR || off == DP_DISPCC_DP_LINK_CMD_RCGR ||
             off == DP_DISPCC_DP_PIXEL_CMD_RCGR) && (val & DP_RCG_CMD_UPDATE))
            m->dispcc_rcg_updates++;
        return;
    }
    if (blk == DP_BLK_QMP) {
        if (off == DP_QMP_COM_OFF + DP_COM_TYPEC_CTRL)   m->qmp_com_typec = val;
        if (off == DP_QMP_PHY_OFF + DP_PHY_MODE)         m->qmp_phy_mode = val;
        if (off == DP_QMP_PHY_OFF + DP_PHY_VCO_DIV)      m->qmp_vco_div = val;
        if (off == DP_QMP_TXA_OFF + DP_TX_DRV_LVL)       m->qmp_txa_drv = val;
        if (off == DP_QMP_TXA_OFF + DP_TX_EMP_POST1_LVL) m->qmp_txa_emp = val;
        if (off == DP_QMP_TXB_OFF + DP_TX_DRV_LVL)       m->qmp_txb_drv = val;
        if (off == DP_QMP_TXB_OFF + DP_TX_EMP_POST1_LVL) m->qmp_txb_emp = val;
        return;
    }
    if (blk == DP_BLK_DPU) {
        if (off == DP_DPU_INTF_TIMING_ENGINE_EN) m->dpu_intf0_en = val;
        if (off == DP_DPU_INTF_HSYNC_CTL)        m->dpu_intf0_hsync = val;
        if (off == DP_DPU_INTF_VSYNC_PERIOD_F0)  m->dpu_intf0_vsync = val;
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
        } else if (off == DP_AUX_OFF + DP_REG_HPD_INT_ACK) {
            m->hpd_ack = val;
        } else if (off == DP_AUX_OFF + DP_REG_HPD_INT_MASK) {
            m->hpd_mask = val;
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
        } else if (off == DP_LINK_OFF + DP_REG_AUDIO_CFG) {
            m->dp_audio_cfg = val;
        } else if (off == DP_LINK_OFF + DP_REG_SDP_CFG) {
            m->dp_sdp_cfg = val;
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
static int mock_i2c_read8(void *vctx, uint8_t addr, uint8_t reg, uint8_t *out) {
    mock_dp_t *m = (mock_dp_t *)vctx;
    if (addr != DP_PS5169_I2C_ADDR) return -19;
    *out = m->ps5169_regs[reg];
    return 0;
}
static int mock_i2c_write8(void *vctx, uint8_t addr, uint8_t reg, uint8_t val) {
    mock_dp_t *m = (mock_dp_t *)vctx;
    if (addr != DP_PS5169_I2C_ADDR) return -19;
    if (m->ps5169_fail_once) {
        m->ps5169_fail_once = 0;
        return -5;
    }
    m->ps5169_regs[reg] = val;
    m->ps5169_writes++;
    return 0;
}

static void init_mock_dp(mock_dp_t *m) {
    memset(m, 0, sizeof(*m));
    m->gcc_disp_ahb        = DP_CBCR_CLK_OFF;
    m->gcc_disp_hf_axi     = DP_CBCR_CLK_OFF;
    m->mdss_gdsc           = DP_GDSC_SW_COLLAPSE;
    m->dispcc_xo           = DP_CBCR_CLK_OFF;
    m->dispcc_ahb          = DP_CBCR_CLK_OFF;
    m->dispcc_dp_aux       = DP_CBCR_CLK_OFF;
    m->dispcc_dp_link      = DP_CBCR_CLK_OFF;
    m->dispcc_dp_link_intf = DP_CBCR_CLK_OFF;
    m->dispcc_dp_pixel     = DP_CBCR_CLK_OFF;
    m->dp_hw_ver           = 0x10020000u;
    m->hpd_status          = DP_HPD_STATE_CONNECTED;
    m->dp_mainlink_ready   = DP_MAINLINK_READY_FOR_VIDEO;
    m->ps5169_regs[DP_PS5169_REG_CHIP_ID_H] = 0x51u;
    m->ps5169_regs[DP_PS5169_REG_CHIP_ID_L] = 0x69u;
}

static void test_constants_and_parsers(void) {
    CHECK(DP_CTRL_BASE == 0x0ae90000ULL);
    CHECK(DP_CTRL_BASE + DP_AUX_OFF == 0x0ae90200ULL);
    CHECK(DP_CTRL_BASE + DP_LINK_OFF == 0x0ae90400ULL);
    CHECK(DP_CTRL_BASE + DP_P0_OFF == 0x0ae91000ULL);
    CHECK(DP_DPU_BASE + DP_CTRL_DPU_INTF_OFF == 0x0ae6a000ULL);
    CHECK(DP_MDSS_GIC_INTID == 115u);
    CHECK(DP_QMP_BASE == 0x088e8000ULL);
    CHECK(DP_QMP_BASE + DP_QMP_SERDES_OFF == 0x088ea000ULL);
    CHECK(DP_QMP_BASE + DP_QMP_TXA_OFF == 0x088ea200ULL);
    CHECK(DP_QMP_BASE + DP_QMP_TXB_OFF == 0x088ea600ULL);
    CHECK(DP_QMP_BASE + DP_QMP_PHY_OFF == 0x088eaa00ULL);
    CHECK(DP_TLMM_BASE + DP_TLMM_PS5169_IN_OUT == 0x0f545004ULL);
    CHECK(DP_PS5169_I2C17_BASE == 0x0088c000ULL && DP_PS5169_I2C_ADDR == 0x28u);
    CHECK(pipa_dp_vco_div_for_rate(1620u) == 1u);
    CHECK(pipa_dp_vco_div_for_rate(5400u) == 2u);
    CHECK(pipa_dp_vco_div_for_rate(8100u) == 0u);

    uint8_t dpcd[16] = { 0x14u, DP_LINK_BW_8_1, 0xc4u, 0x80u };
    pipa_dp_caps_t caps;
    CHECK(pipa_dp_parse_dpcd(dpcd, &caps) == 0);
    CHECK(caps.dpcd_rev == 0x14u && caps.max_link_mbps == 8100u);
    CHECK(caps.max_lanes == 2u && caps.enhanced_framing == 1u && caps.tps3_supported == 1u && caps.tps4_supported == 1u);

    uint8_t edid[128];
    build_valid_1080p60_edid(edid, 1u);
    pipa_edid_mode_t mode;
    CHECK(pipa_dp_parse_edid(edid, &mode) == 0);
    CHECK(mode.valid == 1u && strcmp(mode.mfg, "DEL") == 0 && mode.product_code == 0x1234u);
    CHECK(mode.hactive == 1920u && mode.hblank == 280u && mode.vactive == 1080u && mode.vblank == 45u);
    CHECK(mode.pclk_khz == 148500u && mode.refresh_mhz == 60000u);

    edid[127] ^= 0x01u;
    CHECK(pipa_dp_parse_edid(edid, &mode) == -74);

    // CEA-861 extension block parser
    uint8_t ext[128];
    build_valid_cea861_ext(ext);
    pipa_edid_ext_info_t ext_info;
    memset(&ext_info, 0, sizeof(ext_info));
    CHECK(pipa_dp_parse_cea861_ext(ext, &ext_info) == 0);
    CHECK(ext_info.valid_ext_blocks == 1u && ext_info.basic_audio == 1u);
    CHECK(ext_info.has_audio == 1u && ext_info.sad_count == 2u);
    CHECK(ext_info.has_hdmi_vsdb == 1u && ext_info.has_hf_vsdb == 1u);
    ext[127] ^= 0x01u;
    CHECK(pipa_dp_parse_cea861_ext(ext, &ext_info) == -74);
}

static void test_ps5169_and_rcg_and_intf0(void) {
    mock_dp_t m;
    init_mock_dp(&m);
    pipa_dp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_get_orient, mock_set_alt,
                          mock_i2c_read8, mock_i2c_write8, &m };
    pipa_dp_state_t st;
    memset(&st, 0, sizeof(st));

    // Unsettled orientation defers (patch 0198)
    CHECK(pipa_dp_ps5169_apply(&ops, DP_MUX_DP_2LANE_USB3, 0, &st) == DP_ERR_DEFER);

    // CC1 2-lane DP + USB3
    CHECK(pipa_dp_ps5169_apply(&ops, DP_MUX_DP_2LANE_USB3, 1, &st) == 0);
    CHECK(st.ps5169_configured == 1u && st.ps5169_chip_id == 0x5169u);
    CHECK(m.ps5169_regs[DP_PS5169_REG_MODE] == (DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_USB3_EN | DP_PS5169_MODE_DP_EN));
    CHECK(m.ps5169_regs[DP_PS5169_REG_AUX_CTRL] == DP_PS5169_AUX_SNOOP_EN);
    CHECK(m.ps5169_regs[DP_PS5169_REG_AUX_CFG] == DP_PS5169_AUX_CFG_DP_ENABLE);
    CHECK(m.ps5169_regs[DP_PS5169_REG_HPD_CTRL] == DP_PS5169_HPD_IN_ENABLE);

    // CC2 4-lane DP flip
    CHECK(pipa_dp_ps5169_apply(&ops, DP_MUX_DP_4LANE, 2, &st) == 0);
    CHECK(m.ps5169_regs[DP_PS5169_REG_MODE] == (DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_DP_EN | DP_PS5169_MODE_FLIP));
    CHECK(m.ps5169_regs[DP_PS5169_REG_AUX_CTRL] == (DP_PS5169_AUX_SNOOP_EN | DP_PS5169_AUX_DIR_FLIP | DP_PS5169_AUX_POL_SWAP));

    // Patch 0181: failure restores previous config
    m.ps5169_fail_once = 1;
    CHECK(pipa_dp_ps5169_apply(&ops, DP_MUX_USB3_ONLY, 1, &st) == -5);
    CHECK(st.applied_mux_mode == DP_MUX_DP_4LANE && st.applied_orientation == 2u);
    CHECK(m.ps5169_regs[DP_PS5169_REG_MODE] == (DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_DP_EN | DP_PS5169_MODE_FLIP));

    // Patch 0181: refuse SAFE downgrade while DP link trained
    st.link_trained = 1u;
    CHECK(pipa_dp_ps5169_apply(&ops, DP_MUX_SAFE, 1, &st) == DP_ERR_BUSY);

    // DISPCC DP RCG math
    pipa_dp_rcg_cfg_t aux, link, px;
    pipa_dp_compute_aux_rcg(&aux);
    CHECK(aux.src_sel == DP_RCG_SRC_XO && aux.cfg_val == 0u);
    pipa_dp_compute_link_rcg(8100u, &link);
    CHECK(link.link_div_reg == 5u);
    pipa_dp_compute_link_rcg(5400u, &link);
    CHECK(link.link_div_reg == 3u);
    pipa_dp_compute_link_rcg(2700u, &link);
    CHECK(link.link_div_reg == 1u);
    pipa_dp_compute_pixel_rcg(148500u, 2700u, &px);
    CHECK(px.src_sel == DP_RCG_SRC_DP_VCO_DIV && (px.cfg_val & DP_RCG_MODE_DUAL_EDGE));
    CHECK(px.m == 11u && px.n == 20u);  // 148500 / 270000 = 11 / 20

    // DPU INTF_0 timing math (1920x1080@60: htotal=2200, vtotal=1125)
    uint8_t edid[128];
    build_valid_1080p60_edid(edid, 0u);
    pipa_edid_mode_t mode;
    CHECK(pipa_dp_parse_edid(edid, &mode) == 0);
    pipa_dp_intf0_timing_t t;
    pipa_dp_compute_intf0_timing(&mode, &t);
    CHECK(t.hsync_ctl == ((2200u << 16) | 44u));
    CHECK(t.vsync_period_f0 == 2200u * 1125u);
    CHECK(t.disp_hctl == (((192u + 1920u - 1u) << 16) | 192u));

    // CTA-861 Audio InfoFrame checksum == 0 (mod 256)
    uint8_t aif[14];
    pipa_dp_pack_audio_infoframe(2u, 48000u, 16u, aif);
    CHECK(aif[0] == 0x84u && aif[1] == 0x01u && aif[2] == 0x0au);
    uint32_t sum = 0u;
    for (int i = 0; i < 14; ++i) sum += aif[i];
    CHECK((sum & 0xffu) == 0u);
}

static void test_stages_perlane_hpd_and_audio(void) {
    mock_dp_t m;
    init_mock_dp(&m);
    m.orientation     = 2;  // CC2 reverse
    m.defer_once      = 1u;
    m.swing_bump_once = 1u;
    m.eq_asym_once    = 1u;  // L0 sw=1 pe=0, L1 sw=2 pe=1 during EQ (patch 0154)
    m.dpcd_mem[0]     = 0x14u;
    m.dpcd_mem[1]     = DP_LINK_BW_5_4;
    m.dpcd_mem[2]     = 0xc4u;
    m.dpcd_mem[3]     = 0x00u;
    build_valid_1080p60_edid(m.edid_mem, 1u);
    build_valid_cea861_ext(&m.edid_mem[128]);

    pipa_dp_ops_t ops = { mock_rd32, mock_wr32, NULL, mock_get_orient, mock_set_alt,
                          mock_i2c_read8, mock_i2c_write8, &m };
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

    // 3. Full Stages 1..4 with PS5169, multi-block EDID, per-lane asymmetric EQ, INTF_0, and DP Audio
    m.block_gdsc_on = 0u;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_dp_run_stage(4u, &ops, &st) == 0);
    CHECK(st.stage_done == 4u && st.link_trained == 1u && st.mainlink_ready == 1u);
    CHECK(st.ps5169_configured == 1u && m.ps5169_writes >= 4);
    CHECK(m.altmode_calls == 1 && m.altmode_val == 1 && st.altmode_active == 1u);
    CHECK(m.qmp_phy_mode == DP_PHY_MODE_REVERSE_CC2 && m.qmp_vco_div == 2u);
    CHECK(m.dispcc_rcg_updates >= 5u && m.dispcc_link_div == 3u);
    // Patch 0154: verify lane 0 and lane 1 swing/pre-emphasis programmed independently!
    CHECK(st.swing_lane[0] == 1u && st.preemph_lane[0] == 0u);
    CHECK(st.swing_lane[1] == 2u && st.preemph_lane[1] == 1u);
    CHECK(m.qmp_txa_drv == (pipa_dp_swing_hbr3_hbr2[1][0] | DP_TX_LVL_MUX_EN));
    CHECK(m.qmp_txb_drv == (pipa_dp_swing_hbr3_hbr2[2][1] | DP_TX_LVL_MUX_EN));
    CHECK(m.qmp_txb_emp == (pipa_dp_preemph_hbr3_hbr2[2][1] | DP_TX_LVL_MUX_EN));
    CHECK(m.last_lane0_set == 0x01u && m.last_lane1_set == 0x0au);
    CHECK(m.dp_lane_map == 0x1bu && m.dp_p0_en == 1u && m.dpu_intf0_en == 1u);
    CHECK(m.dp_state_ctrl == DP_STATE_CTRL_SEND_VIDEO);
    CHECK(m.dp_nvid == 0x8000u && m.dp_mvid == 9011u);
    CHECK(st.edid_ext.ext_count == 1u && st.edid_ext.has_audio == 1u && st.edid_ext.sad_count == 2u);
    CHECK(st.audio_ready == 1u && m.dp_audio_cfg == DP_AUDIO_CFG_EN && m.dp_sdp_cfg == DP_SDP_CFG_AUDIO_INFOFRAME_EN);

    // 4. HPD IRQ state machine: IRQ_HPD with healthy link keeps trained, degraded link marks retrain
    m.dpcd_mem[DPCD_LANE0_1_STATUS] = 0x77u;
    m.dpcd_mem[DPCD_LANE_ALIGN_STATUS_UPDATED] = DP_INTERLANE_ALIGN_DONE;
    CHECK(pipa_dp_handle_hpd_irq(&ops, &st, DP_HPD_INT_IRQ_HPD, 0) == DP_HPD_EVT_IRQ_HPD);
    CHECK(st.hpd_irq_count == 1u && st.link_trained == 1u && st.retrain_needed == 0u);

    m.dpcd_mem[DPCD_LANE0_1_STATUS] = 0x11u;  // lost EQ lock
    CHECK(pipa_dp_handle_hpd_irq(&ops, &st, 0u, 1) == DP_HPD_EVT_IRQ_HPD);
    CHECK(st.hpd_irq_count == 2u && st.link_trained == 0u && st.retrain_needed == 1u);

    // Unplug clears plugged/trained/audio/edid; audio startup wait must timeout while unplugged (0098)
    CHECK(pipa_dp_handle_hpd_irq(&ops, &st, DP_HPD_INT_UNPLUGGED, 0) == DP_HPD_EVT_UNPLUG);
    CHECK(st.plugged == 0u && st.audio_ready == 0u && st.edid.valid == 0u && st.hpd_unplug_count == 1u);
    CHECK(pipa_dp_audio_startup_wait(&ops, &st, 40000u, 20000u) == -110);

    // Replug sets retrain_needed and restores plugged
    CHECK(pipa_dp_handle_hpd_irq(&ops, &st, DP_HPD_INT_REPLUG, 0) == DP_HPD_EVT_REPLUG);
    CHECK(st.plugged == 1u && st.retrain_needed == 1u && st.hpd_plug_count == 1u);

    // 5. CC1 normal + HBR2 EQ failure -> automatic fallback to HBR 2.7 Gbps!
    m.orientation = 1;
    m.fail_hbr2_eq = 1u;
    m.eq_asym_once = 0u;
    m.swing_bump_once = 0u;
    memset(&st, 0, sizeof(st));
    CHECK(pipa_dp_run_stage(4u, &ops, &st) == 0);
    CHECK(st.link_trained == 1u && st.trained_mbps == 2700u && st.trained_lanes == 2u);
    CHECK(m.qmp_phy_mode == DP_PHY_MODE_NORMAL_CC1 && m.qmp_vco_div == 1u && m.dp_lane_map == 0xe4u);
}

static void test_typec_hpd_mux_ordering(void) {
    pipa_dp_state_t st;
    memset(&st, 0, sizeof(st));

    // Null guard.
    CHECK(pipa_dp_typec_hpd_update(NULL, 1, 1) < 0);

    // 0198: HPD high while mux is NOT ready -> deferred (returns 1), NOT marked plugged/external_hpd.
    CHECK(pipa_dp_typec_hpd_update(&st, 1, 0) == 1);
    CHECK(st.typec_hpd_high == 1u && st.typec_hpd_deferred == 1u && st.typec_mux_ready == 0u);
    CHECK(st.external_hpd == 0u && st.plugged == 0u && st.hpd_plug_count == 0u);

    // 0197: Mux becomes ready -> deferred HPD is promoted immediately (returns 0).
    CHECK(pipa_dp_typec_hpd_update(&st, 1, 1) == 0);
    CHECK(st.typec_mux_ready == 1u && st.typec_hpd_deferred == 0u);
    CHECK(st.external_hpd == 1u && st.plugged == 1u && st.retrain_needed == 1u && st.hpd_plug_count == 1u);

    // Unplug clears state and increments unplug count.
    st.link_trained = 1u;
    CHECK(pipa_dp_typec_hpd_update(&st, 0, 1) == 0);
    CHECK(st.typec_hpd_high == 0u && st.typec_hpd_deferred == 0u);
    CHECK(st.external_hpd == 0u && st.plugged == 0u && st.link_trained == 0u && st.hpd_unplug_count == 1u);

    // Direct plug with mux already ready -> immediate plug (returns 0).
    CHECK(pipa_dp_typec_hpd_update(&st, 1, 1) == 0);
    CHECK(st.external_hpd == 1u && st.plugged == 1u && st.hpd_plug_count == 2u);
}

int main(void) {
    test_constants_and_parsers();
    test_ps5169_and_rcg_and_intf0();
    test_stages_perlane_hpd_and_audio();
    test_typec_hpd_mux_ordering();
    printf("DisplayPortTests: all tests passed (PS5169, QMP v4 PHY, RCG, INTF_0, multi-block EDID, per-lane CR+EQ, HPD IRQ, DP Audio, 0197/0198 Type-C HPD)\n");
    return 0;
}
