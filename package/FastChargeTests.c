// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for FastChargeBoard.h (Xiaomi Pad 6 pipa BQ25970/SC8551/NU2105 33W charge pump on i2c16).
// Compile & run: cc -std=c11 -O2 -Wall -Wextra -Werror FastChargeTests.c && ./a.out
#include "FastChargeBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

struct mock_bq_hw {
    uint8_t regs[64];
    unsigned writes;
};

static int mock_bq_rd(void *c, uint8_t addr, uint8_t reg, uint8_t *out) {
    struct mock_bq_hw *hw = (struct mock_bq_hw *)c;
    if (addr != BQ_I2C_ADDR || reg >= sizeof(hw->regs)) return -1;
    *out = hw->regs[reg];
    return 0;
}

static int mock_bq_wr(void *c, uint8_t addr, uint8_t reg, uint8_t val) {
    struct mock_bq_hw *hw = (struct mock_bq_hw *)c;
    if (addr != BQ_I2C_ADDR || reg >= sizeof(hw->regs)) return -1;
    hw->regs[reg] = val;
    hw->writes++;
    return 0;
}

static void set_adc16(struct mock_bq_hw *hw, uint8_t reg_hi, uint16_t val) {
    hw->regs[reg_hi] = (uint8_t)(val >> 8);
    hw->regs[reg_hi + 1u] = (uint8_t)(val & 0xffu);
}

int main(void) {
    // 1. Verify SM8250 QUP2 SE2 (i2c16), GCC wrap2, and TLMM GPIO 48/49/68 constants against DTS & gcc-sm8250.c:
    CHECK(FC_QUP2_WRAPPER_BASE == 0x008c0000ULL);
    CHECK(FC_I2C16_BASE == 0x00888000ULL);
    CHECK(FC_I2C16_GIC_SPI == 584u);
    CHECK(FC_I2C16_INTID == 616u);
    CHECK(FC_GCC_WRAP2_VOTE == 0x52010u);
    CHECK(FC_HALT_WRAP2_S2 == 0x1e26cu);
    CHECK(FC_RCG_WRAP2_S2 == 0x1e270u);
    CHECK(FC_GPIO_I2C16_SDA == 48u && fc_tlmm_ctl(48u) == 0x00530000u);  // SOUTH
    CHECK(FC_GPIO_I2C16_SCL == 49u && fc_tlmm_ctl(49u) == 0x00531000u);  // SOUTH
    CHECK(FC_GPIO_INT == 68u && fc_tlmm_ctl(68u) == 0x00944000u);        // NORTH (PINGROUP 68 NORTH)
    CHECK(FC_GENI_BYTE_GRAN == 0x254u);
    CHECK(FC_GENI_PACKING_CFG0 == 0x0007f8feu);
    CHECK(FC_GENI_PACKING_CFG1 == 0x000ffefeu);
    CHECK(BQ_I2C_ADDR == 0x66u);

    // 2. Verify chip vendor identification (BQ25970, SC8551/SC8551A, NU2105, BQ25968):
    CHECK(fc_identify_vendor(BQ_DEV_ID_BQ25970) == FC_VENDOR_BQ25970);
    CHECK(fc_identify_vendor(BQ_DEV_ID_SC8551) == FC_VENDOR_SC8551);
    CHECK(fc_identify_vendor(BQ_DEV_ID_SC8551A) == FC_VENDOR_SC8551);
    CHECK(fc_identify_vendor(BQ_DEV_ID_NU2105) == FC_VENDOR_NU2105);
    CHECK(fc_identify_vendor(BQ_DEV_ID_BQ25968) == FC_VENDOR_BQ25968);
    CHECK(fc_identify_vendor(0xFFu) == FC_VENDOR_UNKNOWN);

    // 3. Verify pipa.dts threshold encodings (bq25970_reg.h):
    // BAT_OVP = 4550 mV: BQ25970 (4550-3475)/25 = 43 (0x2b); SC8551 (4550-3500)/25 = 42 (0x2a).
    CHECK(fc_encode_bat_ovp(FC_VENDOR_BQ25970, 4550u, 0) == 43u);
    CHECK(fc_encode_bat_ovp(FC_VENDOR_SC8551, 4550u, 0) == 42u);
    // BAT_OVP_ALM = 4525 mV disabled: 0x80 | (4525-3500)/25 = 0x80 | 41 = 0xa9.
    CHECK(fc_encode_bat_ovp_alm(4525u, 1) == (0x80u | 41u));
    // AC_OVP = 14 V: 14 - 11 = 3.
    CHECK(fc_encode_ac_ovp(14u) == 3u);
    CHECK(fc_encode_ac_ovp(65u) == 7u);
    // BUS_OVP = 12000 mV: (12000-5950)/50 = 121 (0x79).
    CHECK(fc_encode_bus_ovp(12000u) == 121u);
    // BUS_OVP_ALM = 11000 mV enabled: (11000-6000)/50 = 100 (0x64).
    CHECK(fc_encode_bus_ovp_alm(11000u, 0) == 100u);
    // BUS_OCP = 3800 mA enabled: (3800-1000)/250 = 11 (0x0b).
    CHECK(fc_encode_bus_ocp(3800u, 0) == 11u);
    // BUS_OCP_ALM = 3500 mA enabled: 3500/50 = 70 (0x46).
    CHECK(fc_encode_bus_ocp_alm(3500u, 0) == 70u);
    // TDIE_ALM = 145 C: (145-30)*2 = 230 (0xe6).
    CHECK(fc_encode_tdie_alm(145u) == 230u);

    // 4. Verify integer-only ADC scaling for BQ25970 and SC8551:
    // BQ25970: 9200 mV = 0x23f0, 3100 mA = 0x0c1c, TDIE 38.5 C = 77 counts -> 385 deci-C.
    CHECK(fc_decode_adc(FC_VENDOR_BQ25970, FC_ADC_VBUS, 0x23u, 0xf0u) == 9200);
    CHECK(fc_decode_adc(FC_VENDOR_BQ25970, FC_ADC_IBUS, 0x0cu, 0x1cu) == 3100);
    CHECK(fc_decode_adc(FC_VENDOR_BQ25970, FC_ADC_TDIE, 0x00u, 0x4du) == 385);
    // SC8551: VBUS 3.75 mV/LSB (2400 counts = 9000 mV), IBUS 1.5625 mA/LSB (1600 counts = 2500 mA),
    // VBAT 1.2575 mV/LSB (3200 counts = 4024 mV), IBAT 3.125 mA/LSB (1600 counts = 5000 mA).
    CHECK(fc_decode_adc(FC_VENDOR_SC8551, FC_ADC_VBUS, 0x09u, 0x60u) == 9000);
    CHECK(fc_decode_adc(FC_VENDOR_SC8551, FC_ADC_IBUS, 0x06u, 0x40u) == 2500);
    CHECK(fc_decode_adc(FC_VENDOR_SC8551, FC_ADC_VBAT, 0x0cu, 0x80u) == 4024);
    CHECK(fc_decode_adc(FC_VENDOR_SC8551, FC_ADC_IBAT, 0x06u, 0x40u) == 5000);

    // 5. Verify pipa.dts programming sequence leaves CHG_EN=0 and 30s watchdog ENABLED:
    struct mock_bq_hw hw;
    memset(&hw, 0, sizeof(hw));
    struct fc_io io = { &hw, mock_bq_rd, mock_bq_wr };
    CHECK(fc_program_pipa_config(&io, FC_VENDOR_SC8551) == 0);
    CHECK(hw.regs[BQ_REG_BAT_OVP] == 42u);
    CHECK(hw.regs[BQ_REG_BUS_OVP] == 121u);
    CHECK(hw.regs[BQ_REG_BUS_OCP] == 11u);
    CHECK(hw.regs[BQ_REG_CTRL1] == (BQ_CTRL1_FSW_500KHZ | BQ_CTRL1_WD_30S));
    CHECK((hw.regs[BQ_REG_CTRL1] & BQ_CTRL1_WD_DIS) == 0u);  // watchdog MUST be enabled
    CHECK((hw.regs[BQ_REG_CTRL2] & BQ_CTRL2_CHG_EN) == 0u);  // pump starts OFF
    CHECK(hw.regs[BQ_REG_SC8551_ADC_ACC] == 0x01u);

    // 6. Verify strict safety gate:
    // Case A: Standard 5V USB charger (VBUS=5000 mV, VBAT=4000 mV) -> MUST NOT enable 2:1 pump!
    hw.regs[BQ_REG_CONVERTER_STATE] = 0x00u;
    hw.regs[BQ_REG_INT_STAT] = (1u << 2) | (1u << 1);  // adapter + vbat present
    hw.regs[BQ_REG_FLT_STAT] = 0x00u;
    set_adc16(&hw, BQ_REG_IBUS_ADC1, 1500u);
    set_adc16(&hw, BQ_REG_VBUS_ADC1, 5000u);
    set_adc16(&hw, BQ_REG_VAC_ADC1, 5000u);
    set_adc16(&hw, BQ_REG_VOUT_ADC1, 4000u);
    set_adc16(&hw, BQ_REG_VBAT_ADC1, 4000u);
    set_adc16(&hw, BQ_REG_IBAT_ADC1, 1500u);
    set_adc16(&hw, BQ_REG_TDIE_ADC1, 70u);  // 35.0 C

    struct fc_telemetry tel;
    CHECK(fc_read_telemetry(&io, FC_VENDOR_BQ25970, &tel) == 0);
    CHECK(tel.vbus_mv == 5000 && tel.vbat_mv == 4000 && tel.tdie_deci_c == 350);
    CHECK(fc_safety_allow_pump(FC_VENDOR_BQ25970, &tel) == 0);

    // Case B: Valid 33W PPS contract (VBUS=8800 mV >= 2*4000+200, VBAT=4000 mV, TDIE=35.0 C, 0 faults) -> ALLOWED!
    set_adc16(&hw, BQ_REG_VBUS_ADC1, 8800u);
    CHECK(fc_read_telemetry(&io, FC_VENDOR_BQ25970, &tel) == 0);
    CHECK(fc_safety_allow_pump(FC_VENDOR_BQ25970, &tel) == 1);
    CHECK(fc_set_pump_enable(&io, 1) == 0);
    CHECK((hw.regs[BQ_REG_CTRL2] & BQ_CTRL2_CHG_EN) != 0u);

    // Case C: BUS_OVP fault -> IMMEDIATELY REFUSED!
    hw.regs[BQ_REG_FLT_STAT] = BQ_FLT_BUS_OVP;
    CHECK(fc_read_telemetry(&io, FC_VENDOR_BQ25970, &tel) == 0);
    CHECK(tel.fault_active == 1);
    CHECK(fc_safety_allow_pump(FC_VENDOR_BQ25970, &tel) == 0);

    // Case D: Die over-temperature (96.0 C = 192 counts) -> IMMEDIATELY REFUSED!
    hw.regs[BQ_REG_FLT_STAT] = 0x00u;
    set_adc16(&hw, BQ_REG_TDIE_ADC1, 192u);
    CHECK(fc_read_telemetry(&io, FC_VENDOR_BQ25970, &tel) == 0);
    CHECK(tel.tdie_deci_c == 960);
    CHECK(fc_safety_allow_pump(FC_VENDOR_BQ25970, &tel) == 0);

    // Case E: Battery nearly full (VBAT=4460 mV > 4450 mV) -> REFUSED (hand back to SMB5 taper)!
    set_adc16(&hw, BQ_REG_TDIE_ADC1, 70u);
    set_adc16(&hw, BQ_REG_VBAT_ADC1, 4460u);
    set_adc16(&hw, BQ_REG_VBUS_ADC1, 9200u);
    CHECK(fc_read_telemetry(&io, FC_VENDOR_BQ25970, &tel) == 0);
    CHECK(fc_safety_allow_pump(FC_VENDOR_BQ25970, &tel) == 0);


    // Dirty-gated telemetry cache:
    {
        struct fc_telemetry_cache fcc;
        memset(&fcc, 0, sizeof(fcc));
        struct fc_telemetry sample = tel;
        CHECK(fc_telemetry_is_dirty(&fcc, &sample, 0) == 1);
        sample.vbus_mv += 10; sample.tdie_deci_c += 5;
        CHECK(fc_telemetry_is_dirty(&fcc, &sample, 0) == 0); // within hysteresis -> skip
        sample.vbus_mv += 20;
        CHECK(fc_telemetry_is_dirty(&fcc, &sample, 0) == 1); // >= 25 mV delta -> dirty
        CHECK(fc_telemetry_is_dirty(&fcc, &sample, 1) == 1); // pump toggle -> dirty
    }

    // Stage 3/4 watchdog petting (must pet unconditionally in stage >= 3, even when CHG_EN=0):
    CHECK(fc_watchdog_needs_pet(0u) == 0);
    CHECK(fc_watchdog_needs_pet(1u) == 0);
    CHECK(fc_watchdog_needs_pet(2u) == 0);
    CHECK(fc_watchdog_needs_pet(3u) == 1);
    CHECK(fc_watchdog_needs_pet(4u) == 1);

    // SMB5 online 0/1 normalization (0207), ICL encoding (0037/0061), FCC (0094), and input_suspend bypass (0095):
    CHECK(FC_SMB_PIPA_FCC_RAW == 0x72u);
    CHECK(FC_PIPA_5V3A_OP_SINK_UW == 15000000u);
    CHECK(fc_smb_online(0x00u) == 0);
    CHECK(fc_smb_online(FC_SMB_USBIN_PLUGIN_BIT) == 1);
    CHECK(fc_smb_online(0xFFu) == 1);
    CHECK(fc_smb_encode_icl_ma(0u) == 0u);
    CHECK(fc_smb_encode_icl_ma(500u) == 10u);
    CHECK(fc_smb_encode_icl_ma(3000u) == 60u);
    CHECK(fc_smb_encode_icl_ma(6000u) == 99u);  // clamped to 4950 mA / 50 mA

    {
        uint8_t cmd_il = 0xffu, chg_en = 0xffu;
        CHECK(fc_compute_input_suspend_regs(FC_SUSPEND_NONE, &cmd_il, &chg_en) == 0);
        CHECK(cmd_il == 0u && chg_en == FC_SMB_CHG_ENABLE_BIT);
        CHECK(fc_compute_input_suspend_regs(FC_SUSPEND_USB, &cmd_il, &chg_en) == 0);
        CHECK(cmd_il == FC_SMB_USBIN_SUSPEND_BIT && chg_en == FC_SMB_CHG_ENABLE_BIT);
        CHECK(fc_compute_input_suspend_regs(FC_SUSPEND_BYPASS, &cmd_il, &chg_en) == 0);
        CHECK(cmd_il == 0u && chg_en == 0u);
        CHECK(fc_compute_input_suspend_regs(99, &cmd_il, &chg_en) != 0);
    }

    // advertised_ma enforcement & pump gating:
    CHECK(fc_effective_icl_ma(0, 3000u, 0, FC_SUSPEND_NONE) == 0u);
    CHECK(fc_effective_icl_ma(1, 500u, 0, FC_SUSPEND_NONE) == 500u);
    CHECK(fc_effective_icl_ma(1, 1500u, 0, FC_SUSPEND_NONE) == 1500u);
    CHECK(fc_effective_icl_ma(1, 3000u, 0, FC_SUSPEND_NONE) == 3000u);
    CHECK(fc_effective_icl_ma(1, 0u, 0, FC_SUSPEND_NONE) == 3000u);
    CHECK(fc_effective_icl_ma(1, 6000u, 0, FC_SUSPEND_NONE) == FC_SMB_ICL_MAX_MA);
    CHECK(fc_effective_icl_ma(1, 3000u, 1, FC_SUSPEND_NONE) == 500u);       // thermal bypass caps ICL
    CHECK(fc_effective_icl_ma(1, 3000u, 0, FC_SUSPEND_BYPASS) == 500u);     // bypass mode
    CHECK(fc_effective_icl_ma(1, 3000u, 0, FC_SUSPEND_USB) == 0u);          // USB suspend
    CHECK(fc_advertised_allows_pump(0u, FC_SUSPEND_NONE) == 1);
    CHECK(fc_advertised_allows_pump(500u, FC_SUSPEND_NONE) == 0);           // 500 mA blocks 2:1 pump
    CHECK(fc_advertised_allows_pump(1500u, FC_SUSPEND_NONE) == 1);
    CHECK(fc_advertised_allows_pump(3000u, FC_SUSPEND_BYPASS) == 0);        // bypass blocks 2:1 pump

    // Thermal charging bypass hysteresis (SoC 47C/43C, die 90C/80C):
    {
        CHECK(fc_thermal_charge_bypass(38000, 450, 0) == 0);   // cool -> allow
        CHECK(fc_thermal_charge_bypass(47000, 450, 0) == 1);   // SoC >= 47C -> bypass ON
        CHECK(fc_thermal_charge_bypass(45000, 450, 1) == 1);   // 45C hysteresis -> hold bypass
        CHECK(fc_thermal_charge_bypass(43000, 450, 1) == 0);   // cooled <= 43C -> bypass OFF
        CHECK(fc_thermal_charge_bypass(38000, 900, 0) == 1);   // die >= 90C -> bypass ON
        CHECK(fc_thermal_charge_bypass(38000, 850, 1) == 1);   // die 85C hysteresis -> hold bypass
        CHECK(fc_thermal_charge_bypass(38000, 800, 1) == 0);   // die <= 80C -> bypass OFF
    }

    puts("PASS: pipa fast-charge (SM8250 i2c16, BQ25970/SC8551/NU2105 thresholds, integer ADC, 33W PPS + wdog + ICL + thermal bypass)");
    return 0;
}
