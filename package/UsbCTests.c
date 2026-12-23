// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for UsbCBoard.h (Xiaomi Pad 6 pipa USB-C PM8150B Type-C/PD + FSA4480 mux on i2c15).
// Compile & run: cc -std=c11 -O2 -Wall -Wextra -Werror UsbCTests.c && ./a.out
#include "UsbCBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

struct mock_usbc_hw {
    uint8_t fsa[32];
    uint8_t spmi_pd[256];
    uint8_t fsa_write_log_reg[64];
    uint8_t fsa_write_log_val[64];
    unsigned fsa_writes;
    unsigned delay_calls;
    unsigned total_delay_us;
};

static int mock_i2c_rd(void *c, uint8_t addr, uint8_t reg, uint8_t *out) {
    struct mock_usbc_hw *hw = (struct mock_usbc_hw *)c;
    if (addr != FSA4480_I2C_ADDR || reg >= sizeof(hw->fsa)) return -1;
    *out = hw->fsa[reg];
    return 0;
}

static int mock_i2c_wr(void *c, uint8_t addr, uint8_t reg, uint8_t val) {
    struct mock_usbc_hw *hw = (struct mock_usbc_hw *)c;
    if (addr != FSA4480_I2C_ADDR || reg >= sizeof(hw->fsa)) return -1;
    hw->fsa[reg] = val;
    if (hw->fsa_writes < 64u) {
        hw->fsa_write_log_reg[hw->fsa_writes] = reg;
        hw->fsa_write_log_val[hw->fsa_writes] = val;
    }
    hw->fsa_writes++;
    return 0;
}

static int mock_spmi_rd(void *c, uint16_t ppid, uint8_t reg, uint8_t *out) {
    struct mock_usbc_hw *hw = (struct mock_usbc_hw *)c;
    if (ppid != USBC_SPMI_PPID_PDPHY) return -1;
    *out = hw->spmi_pd[reg];
    return 0;
}

static int mock_spmi_wr(void *c, uint16_t ppid, uint8_t reg, uint8_t val) {
    struct mock_usbc_hw *hw = (struct mock_usbc_hw *)c;
    if (ppid != USBC_SPMI_PPID_PDPHY && ppid != USBC_SPMI_PPID_TYPEC && ppid != USBC_SPMI_PPID_DCDC) return -1;
    hw->spmi_pd[reg] = val;
    return 0;
}

static void mock_delay(void *c, unsigned us) {
    struct mock_usbc_hw *hw = (struct mock_usbc_hw *)c;
    hw->delay_calls++;
    hw->total_delay_us += us;
}

int main(void) {
    // 1. Verify SM8250 QUP2 / i2c15 / GCC / TLMM / SPMI hardware constants against DTS & gcc-sm8250.c:
    CHECK(USBC_QUP2_WRAPPER_BASE == 0x008c0000ULL);
    CHECK(USBC_QUP2_SMMU_SID == 0x0063u);
    CHECK(USBC_I2C15_BASE == 0x00884000ULL);
    CHECK(USBC_I2C15_GIC_SPI == 583u);
    CHECK(USBC_I2C15_INTID == 615u);
    CHECK(USBC_GCC_WRAP2_VOTE == 0x52010u);
    CHECK(USBC_HALT_WRAP2_S1 == 0x1e13cu);
    CHECK(USBC_RCG_WRAP2_S1 == 0x1e140u);
    CHECK(USBC_GPIO_I2C15_SDA == 44u);
    CHECK(USBC_GPIO_I2C15_SCL == 45u);
    CHECK(usbc_tlmm_ctl(44u) == 0x0052c000u);
    CHECK(usbc_tlmm_ctl(45u) == 0x0052d000u);
    CHECK(FSA4480_I2C_ADDR == 0x42u);
    CHECK(USBC_SPMI_PPID_TYPEC == 0x215u);
    CHECK(USBC_SPMI_PPID_PDPHY == 0x217u);

    // 2. Verify GENI I2C 400 kHz timing, FIFO packing, & command word builders:
    CHECK(USBC_GENI_BYTE_GRAN == 0x254u);
    CHECK(USBC_GENI_PACKING_CFG0 == 0x0007f8feu);
    CHECK(USBC_GENI_PACKING_CFG1 == 0x000ffefeu);
    CHECK(usbc_geni_ser_clk_cfg(USBC_GENI_I2C_400K_DIV) == ((2u << 4) | 1u));
    CHECK(usbc_geni_scl_counters(5u, 11u, 22u) == ((5u << 20) | (11u << 10) | 22u));
    CHECK(usbc_geni_i2c_m_cmd(USBC_GENI_I2C_CMD_WRITE, 0x42u, USBC_GENI_I2C_STOP_STRETCH) ==
          ((1u << 27) | (0x42u << 9) | (1u << 2)));

    // 3. Verify FSA4480 ID decoding & register encodings for all 4 mux modes:
    struct fsa4480_id id = fsa4480_decode_id(0x09u);  // Vendor 0, Version 1, Rev 1
    CHECK(id.vendor_id == 0u && id.version_id == 1u && id.rev_id == 1u);

    uint8_t en = 0, sel = 0;
    CHECK(fsa4480_compute_regs(USBC_MUX_USB, USBC_ORIENT_NORMAL, &en, &sel) == 0);
    CHECK(en == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB) && sel == FSA4480_SEL_USB);

    CHECK(fsa4480_compute_regs(USBC_MUX_DP_ALT, USBC_ORIENT_NORMAL, &en, &sel) == 0);
    CHECK(en == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB | FSA4480_ENABLE_SBU) && sel == FSA4480_SEL_USB);

    CHECK(fsa4480_compute_regs(USBC_MUX_DP_ALT, USBC_ORIENT_REVERSE, &en, &sel) == 0);
    CHECK(en == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB | FSA4480_ENABLE_SBU));
    CHECK(sel == (FSA4480_SEL_USB | FSA4480_SEL_SBU_REVERSE));

    CHECK(fsa4480_compute_regs(USBC_MUX_AUDIO_ACC, USBC_ORIENT_NORMAL, &en, &sel) == 0);
    CHECK(en == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB | FSA4480_ENABLE_AGND) && sel == 0u);

    // 4. Verify PM8150B Type-C port state decoding (Host CC2, Sink 3A CC1, Audio Accessory, Detach):
    struct usbc_port_state st = usbc_decode_port_state(
        USBC_TC_MISC_CC_ATTACHED | USBC_TC_MISC_CC_ORIENTATION | USBC_TC_MISC_SNK_SRC_MODE,
        USBC_TC_SRC_RD_OPEN, 0u, 0u, USBC_DCDC_OTG_EN);
    CHECK(st.attached == 1 && st.orientation == USBC_ORIENT_REVERSE && st.data_role == USBC_DATA_HOST);

    st = usbc_decode_port_state(
        USBC_TC_MISC_CC_ATTACHED | USBC_TC_MISC_VBUS_DETECT,
        0u, USBC_TC_SNK_RP_3P0, USBC_USBIN_PLUGIN, 0u);
    CHECK(st.attached == 1 && st.orientation == USBC_ORIENT_NORMAL && st.data_role == USBC_DATA_DEVICE);
    CHECK(st.advertised_sink_ma == 3000u && st.vbus_present == 1);

    st = usbc_decode_port_state(USBC_TC_MISC_CC_ATTACHED, USBC_TC_SRC_AUDIO_RA_RA, 0u, 0u, 0u);
    CHECK(st.attached == 1 && st.data_role == USBC_DATA_AUDIO_ACC);

    st = usbc_decode_port_state(0u, 0u, 0u, 0u, 0u);
    CHECK(st.attached == 0 && st.orientation == USBC_ORIENT_NONE && st.data_role == USBC_DATA_NONE);

    // 5. Verify USB-PD Fixed PDO (5V/3A DRP|USB_COMM|DATA_SWAP) matches pipamainline.dts:
    uint32_t pdo = usbc_pd_fixed_pdo(5000u, 3000u, 1, 1, 1);
    CHECK(((pdo >> 10) & 0x3ffu) == 100u);  // 100 * 50 mV = 5000 mV
    CHECK((pdo & 0x3ffu) == 300u);          // 300 * 10 mA = 3000 mA
    CHECK((pdo & ((1u << 29) | (1u << 26) | (1u << 25))) == ((1u << 29) | (1u << 26) | (1u << 25)));

    // 6. Verify FSA4480 init defaults + break-before-make SBU switch + Audio Jack Detect + PD PHY enable:
    struct mock_usbc_hw hw;
    memset(&hw, 0, sizeof(hw));
    struct usbc_io io = { &hw, mock_i2c_rd, mock_i2c_wr, mock_spmi_rd, mock_spmi_wr, mock_delay };
    uint8_t cur_en = 0;

    CHECK(fsa4480_init_defaults(&io, &cur_en) == 0);
    CHECK(hw.fsa[FSA4480_REG_DELAY_L_AGND] == FSA4480_DEFAULT_DELAY_L_AGND);
    CHECK(hw.fsa[FSA4480_REG_SWITCH_SELECT] == FSA4480_SEL_USB);
    CHECK(cur_en == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB));

    // Switch to DP Alt-Mode (reverse CC2): enables SBU + settles >= 15 us:
    CHECK(fsa4480_apply_mode(&io, &cur_en, USBC_MUX_DP_ALT, USBC_ORIENT_REVERSE) == 0);
    CHECK(hw.fsa[FSA4480_REG_SWITCH_SELECT] == (FSA4480_SEL_USB | FSA4480_SEL_SBU_REVERSE));
    CHECK(hw.fsa[FSA4480_REG_SWITCH_ENABLE] == (FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB | FSA4480_ENABLE_SBU));
    CHECK(hw.total_delay_us >= 15u);

    // Switch from DP Alt-Mode to Audio Accessory: MUST first clear SBU (break-before-make, >= 35 us), then enable AGND + AUTO_JACK_DET:
    unsigned prev_writes = hw.fsa_writes;
    unsigned prev_delay = hw.total_delay_us;
    CHECK(fsa4480_apply_mode(&io, &cur_en, USBC_MUX_AUDIO_ACC, USBC_ORIENT_NORMAL) == 0);
    CHECK(hw.fsa_write_log_reg[prev_writes] == FSA4480_REG_SWITCH_ENABLE);
    CHECK((hw.fsa_write_log_val[prev_writes] & FSA4480_ENABLE_SBU) == 0u);
    CHECK(hw.total_delay_us - prev_delay >= 35u);
    CHECK(hw.fsa[FSA4480_REG_FUNCTION_ENABLE] == FSA4480_ENABLE_AUTO_JACK_DET);

    // Verify PM8150B PD PHY enable sequence:
    CHECK(usbc_pdphy_enable(&io, USBC_DATA_HOST) == 0);
    CHECK(hw.spmi_pd[USBC_PD_MSG_CONFIG] == (USBC_PD_MSG_SPEC_REV_3_0 | USBC_PD_MSG_DATA_ROLE_DFP | USBC_PD_MSG_POWER_ROLE_SRC));
    CHECK(hw.spmi_pd[USBC_PD_FRAME_FILTER] == (USBC_PD_FILTER_EN_SOP | USBC_PD_FILTER_EN_HARD_RESET));
    CHECK(hw.spmi_pd[USBC_PD_EN_CONTROL] == USBC_PD_EN_CONTROL_ENABLE);

    // 7. Verify transient cc=04 detach glitch debounce:
    struct usbc_port_state glitch = usbc_decode_port_state(0x04u, 0x00u, 0x00u, 0x00u, 0x01u);
    unsigned streak = 0u;
    CHECK(usbc_absorb_detach_glitch(1, &glitch, &streak, 3u) == 1 && streak == 1u);
    CHECK(usbc_absorb_detach_glitch(1, &glitch, &streak, 3u) == 1 && streak == 2u);
    CHECK(usbc_absorb_detach_glitch(1, &glitch, &streak, 3u) == 1 && streak == 3u);
    CHECK(usbc_absorb_detach_glitch(1, &glitch, &streak, 3u) == 0);
    struct usbc_port_state reatt = usbc_decode_port_state(
        USBC_TC_MISC_CC_ATTACHED | USBC_TC_MISC_DEBOUNCE_DONE | USBC_TC_MISC_SNK_SRC_MODE,
        USBC_TC_SRC_RD_OPEN, 0u, 0u, 0x01u);
    CHECK(usbc_absorb_detach_glitch(1, &reatt, &streak, 3u) == 0 && streak == 0u);
    struct usbc_port_state vbus_chg = usbc_decode_port_state(0x04u, 0u, 0u, USBC_USBIN_PLUGIN, 0u);
    CHECK(usbc_absorb_detach_glitch(1, &vbus_chg, &streak, 3u) == 0);

    // 8. Verify default-ON (stage 4, 0 bytes in kernel_args), explicit pipa-usbc=0 kill-switch, and 0..4 clamping:
    CHECK(usbc_default_stage(0, 0u) == 4u);
    CHECK(usbc_default_stage(1, 0u) == 0u);
    CHECK(usbc_default_stage(1, 1u) == 1u);
    CHECK(usbc_default_stage(1, 2u) == 2u);
    CHECK(usbc_default_stage(1, 3u) == 3u);
    CHECK(usbc_default_stage(1, 4u) == 4u);
    CHECK(usbc_default_stage(1, 99u) == 4u);

    // 9. Verify 0182 (CC mode), 0183 (defer VSAFE0V), and 0204 (VBUS source enable):
    CHECK(usbc_cc_mode_for_role(USBC_DATA_HOST) == USBC_TC_MODE_SRC_ONLY);
    CHECK(usbc_cc_mode_for_role(USBC_DATA_DEVICE) == USBC_TC_MODE_SNK_ONLY);
    CHECK(usbc_cc_mode_for_role(USBC_DATA_NONE) == USBC_TC_MODE_DISABLE);
    CHECK(usbc_should_defer_vsafe0v(1, 0) == 1);
    CHECK(usbc_should_defer_vsafe0v(1, 1) == 0);
    CHECK(usbc_should_defer_vsafe0v(0, 0) == 0);
    CHECK(usbc_set_cc_mode(&io, USBC_DATA_HOST) == 0);
    CHECK(usbc_vbus_source_enable(&io, 1) == 0);
    CHECK(usbc_vbus_source_enable(&io, 0) == 0);

    puts("PASS: pipa USB-C (SM8250 i2c15, FSA4480 break-before-make mux/audio, PM8150B Type-C/PD PHY)");
    return 0;
}
