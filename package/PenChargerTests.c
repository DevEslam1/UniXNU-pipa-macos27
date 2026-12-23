// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Xiaomi Pad 6 (pipa, SM8250) Smart Pen Wireless Charger (nuvolta,rx1665 on i2c8 @ 0x41)
// and Novatek NT36532 WGP Stylus report parser + HID stylus formatter.
// Build & run: cc -std=c11 -O2 -Wall -Wextra -Werror package/PenChargerTests.c -o /tmp/PenChargerTests && /tmp/PenChargerTests
#include "PenChargerBoard.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { \
    if (!(c)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        exit(1); \
    } \
} while (0)

int main(void) {
    // 1. Verify QUP1 SE0 (i2c8) addresses, SPI, SMMU SID, and GCC clock offsets (sm8250.dtsi + gcc-sm8250.c).
    CHECK(PEN_QUP_WRAPPER_BASE == 0x00ac0000ULL && PEN_QUP_SMMU_SID == 0x43u);
    CHECK(PEN_SE_BASE == 0x00a80000ULL && PEN_SE_GIC_SPI == 353u && PEN_SE_INTID == 385u);
    CHECK(PEN_I2C_ADDR == 0x41u && PEN_I2C_FREQ_HZ == 400000u);
    CHECK(PEN_VOTE_WRAP1_S0 == (1u << 22) && PEN_HALT_S0 == 0x1800cu && PEN_S0_RCG == 0x18010u);
    CHECK(PEN_VOTE_ALL == ((1u << 18) | (1u << 19) | (1u << 20) | (1u << 21) | (1u << 22)));

    // 2. Verify TLMM tiles & physical CTL addresses against pinctrl-sm8250.c.
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_I2C_SDA)     == 0x0f518000ULL); // GPIO 24  SOUTH
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_I2C_SCL)     == 0x0f519000ULL); // GPIO 25  SOUTH
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_REV_CHG_OVP) == 0x0f52f000ULL); // GPIO 47  SOUTH
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_REV_BOOST)   == 0x0f916000ULL); // GPIO 22  NORTH
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_RX_IRQ)      == 0x0f971000ULL); // GPIO 113 NORTH
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_HALL3)       == 0x0f188000ULL); // GPIO 136 WEST
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_HALL4)       == 0x0f18a000ULL); // GPIO 138 WEST
    CHECK(pen_tlmm_ctl_phys(PEN_GPIO_WPC_DET)     == 0x0f191000ULL); // GPIO 145 WEST
    CHECK(pen_pin_cfg(PEN_PULL_NONE, PEN_FUNC_QUP8, PEN_DRIVE_2MA, 0) == (1u << 2));
    CHECK(pen_pin_cfg(PEN_PULL_DOWN, PEN_FUNC_GPIO, PEN_DRIVE_16MA, 1) == (1u | (7u << 6) | (1u << 9)));

    // 3. Verify GENI 4x8-bit MSB-first FIFO packing and Hall3/Hall4 active-LOW magnetic dock detection (nu1665.c:3385-3432).
    CHECK(PEN_GENI_PACKING_CFG0 == 0x0007f8feu && PEN_GENI_PACKING_CFG1 == 0x000ffefeu);
    CHECK(rx1665_pen_attached(1, 1) == 0);
    CHECK(rx1665_pen_attached(0, 1) == 1);
    CHECK(rx1665_pen_attached(1, 0) == 1);
    CHECK(rx1665_pen_attached(0, 0) == 1);
    // Undocked RX1665 NACK (-5) is expected standby; docked NACK or non-NACK errors are real failures.
    CHECK(pen_nack_is_expected_standby(1, 1, -5) == 1);
    CHECK(pen_nack_is_expected_standby(1, 1, -110) == 0);
    CHECK(pen_nack_is_expected_standby(1, 1, 0) == 0);
    CHECK(pen_nack_is_expected_standby(0, 1, -5) == 0);
    CHECK(pen_nack_is_expected_standby(1, 0, -5) == 0);
    CHECK(pen_nack_is_expected_standby(0, 0, -5) == 0);

    // 3b. Verify reverse-charge supervisor FSM: misalignment latch, full-SOC latch, and unconditional detach reset.
    struct rx1665_chg_fsm fsm = { 0, 0u, 0u, 0xffu };
    struct rx1665_tx_telemetry bad_iout = { 50u, 51u, 0u, 300u, 10u, 5000u, {0}, 0 };
    struct rx1665_tx_telemetry full_soc = { 100u, 100u, 0u, 300u, 200u, 5000u, {0}, 1 };
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 1) == 1 && fsm.chg_active == 1);
    for (unsigned k = 0; k < RX1665_MISALIGN_MAX_CNT - 1u; ++k) {
        CHECK(rx1665_chg_fsm_telem_step(&fsm, &bad_iout) == 0 && fsm.chg_active == 1);
    }
    // 5th misaligned sample stops charging; staying attached MUST NOT re-enable charging.
    CHECK(rx1665_chg_fsm_telem_step(&fsm, &bad_iout) == -1 && fsm.chg_active == 0);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 1) == 0 && fsm.chg_active == 0);
    // Detaching while chg_active==0 MUST unconditionally reset latches & SOC so re-docking charges again.
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 0) == 0 && fsm.misalign_cnt == 0u && fsm.full_soc_cnt == 0u && fsm.ui_soc == 0xffu);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 1) == 1 && fsm.chg_active == 1);
    // 6th full-SOC sample stops charging and stays latched until detach.
    for (unsigned k = 0; k < RX1665_FULL_SOC_MAX_CNT - 1u; ++k) {
        CHECK(rx1665_chg_fsm_telem_step(&fsm, &full_soc) == 0 && fsm.chg_active == 1);
    }
    CHECK(rx1665_chg_fsm_telem_step(&fsm, &full_soc) == -1 && fsm.chg_active == 0);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 1) == 0 && fsm.chg_active == 0);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 0) == 0 && fsm.full_soc_cnt == 0u && fsm.ui_soc == 0xffu);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 1) == 1 && fsm.chg_active == 1);
    CHECK(rx1665_chg_fsm_dock_step(&fsm, 0) == -1 && fsm.chg_active == 0);

    // 4. Verify RX1665 7-byte FW status decoding (nu1665.c:4059-4083).
    uint8_t fw_raw[7] = { 0x66u, 0x66u, 0x66u, 0x00u, 0x11u, 0x22u, 0x33u };
    struct rx1665_fw_info fw;
    rx1665_decode_fw_status(fw_raw, &fw);
    CHECK(fw.boot_ok == 1u && fw.rx_ok == 1u && fw.tx_ok == 1u);
    CHECK(fw.boot_id == 0x11u && fw.rx_id == 0x22u && fw.tx_id == 0x33u);

    fw_raw[2] = 0x00u; // tx_check failed
    rx1665_decode_fw_status(fw_raw, &fw);
    CHECK(fw.tx_ok == 0u && fw.tx_id == 0xfeu);

    // 5. Verify RX1665 0x1200 SRAM reverse-TX telemetry decoding (nu1665.c:415, 1330-1399).
    uint8_t sram[64];
    memset(sram, 0, sizeof sram);
    sram[9]  = 84u;                 // raw SOC 84 -> UI SOC 85
    sram[10] = 0x01u;               // EPT code
    sram[14] = 0x22u; sram[15] = 0x01u; // temp = 290
    sram[16] = 0xf4u; sram[17] = 0x00u; // iout = 244 mA (in [50, 500])
    sram[18] = 0x88u; sram[19] = 0x13u; // vout = 5000 mV
    sram[36] = 0xaau; sram[37] = 0xbbu; sram[38] = 0xccu;
    sram[39] = 0xddu; sram[40] = 0xeeu; sram[41] = 0xffu;
    struct rx1665_tx_telemetry tm;
    CHECK(rx1665_decode_sram(sram, sizeof sram, &tm) == 0);
    CHECK(tm.raw_soc == 84u && tm.ui_soc == 85u && tm.ept_code == 1u);
    CHECK(tm.temp_raw == 290u && tm.iout_ma == 244u && tm.vout_mv == 5000u && tm.iout_aligned == 1);
    CHECK(tm.pen_mac[0] == 0xaau && tm.pen_mac[5] == 0xffu);

    // SOC=100 clamps UI SOC to 100; SOC=0xFF stays unknown; Iout=20 mA flags misalignment.
    sram[9] = 100u; sram[16] = 20u; sram[17] = 0u;
    CHECK(rx1665_decode_sram(sram, sizeof sram, &tm) == 0);
    CHECK(tm.ui_soc == 100u && tm.iout_aligned == 0);
    sram[9] = 0xffu;
    CHECK(rx1665_decode_sram(sram, sizeof sram, &tm) == 0 && tm.ui_soc == 0xffu);

    // 6. Verify NT36532 WGP 14-byte stylus packet at offset 65 of 108-byte touch report (nt36532/nt36xxx.c:1686-2125).
    uint8_t touch[108];
    memset(touch, 0, sizeof touch);
    uint8_t *pen = touch + NVT_PEN_REPORT_OFFSET;
    pen[0]  = NVT_PEN_FORMAT_ACTIVE; // 0x01
    pen[1]  = (uint8_t)(18000u >> 8); pen[2]  = (uint8_t)(18000u & 0xffu); // X = 18000 (mid of 36000)
    pen[3]  = (uint8_t)(28800u >> 8); pen[4]  = (uint8_t)(28800u & 0xffu); // Y = 28800 (mid of 57600)
    pen[5]  = (uint8_t)(2048u >> 8);  pen[6]  = (uint8_t)(2048u & 0xffu);  // Pressure = 2048
    pen[7]  = (uint8_t)(int8_t)(-25); // tilt_x = -25 deg
    pen[8]  = (uint8_t)(int8_t)(30);  // tilt_y = +30 deg
    pen[9]  = 0x00u; pen[10] = 0x05u; // distance = 5
    pen[11] = 0x03u;                  // btn1=1, btn2=1
    pen[12] = 77u;                    // battery = 77%
    pen[13] = nvt_pen_calc_checksum(pen);

    struct nvt_stylus_report sr;
    CHECK(nvt_parse_stylus(touch, sizeof touch, &sr) == 0);
    CHECK(sr.format_id == 0x01u && sr.tip_down == 1u && sr.in_range == 1u);
    CHECK(sr.x == 18000u && sr.y == 28800u && sr.pressure == 2048u && sr.distance == 5u);
    CHECK(sr.tilt_x == -25 && sr.tilt_y == 30 && sr.btn1 == 1u && sr.btn2 == 1u && sr.battery == 77u);

    // Convert to 11-byte HID Stylus Report (normalized 0..32767).
    struct nvt_hid_stylus_report hr;
    nvt_stylus_to_hid(&sr, NVT_PEN_MAX_X_DOUBLE, NVT_PEN_MAX_Y_DOUBLE, &hr);
    uint16_t hx = (uint16_t)(hr.x_lo | ((uint16_t)hr.x_hi << 8));
    uint16_t hy = (uint16_t)(hr.y_lo | ((uint16_t)hr.y_hi << 8));
    uint16_t hp = (uint16_t)(hr.p_lo | ((uint16_t)hr.p_hi << 8));
    CHECK(hr.report_id == 5u && hr.flags == (0x01u | 0x02u | 0x04u | 0x20u));
    CHECK(hx == 16383u || hx == 16384u);
    CHECK(hy == 16383u || hy == 16384u);
    CHECK(hp == 2048u && hr.tilt_x == -25 && hr.tilt_y == 30 && hr.battery == 77u);

    // Hover-only (pressure=0, distance>0) sets in_range=1, tip_down=0.
    pen[5] = 0u; pen[6] = 0u; pen[11] = 0x01u;
    pen[13] = nvt_pen_calc_checksum(pen);
    CHECK(nvt_parse_stylus(touch, sizeof touch, &sr) == 0 && sr.in_range == 1u && sr.tip_down == 0u && sr.btn1 == 1u && sr.btn2 == 0u);
    nvt_stylus_to_hid(&sr, NVT_PEN_MAX_X_DOUBLE, NVT_PEN_MAX_Y_DOUBLE, &hr);
    CHECK(hr.flags == (0x02u | 0x20u));

    // Pen lifted (format_id = 0xFF) decodes cleanly; corrupt checksum rejected with -1.
    memset(pen, 0, NVT_PEN_DATA_LEN);
    pen[0] = NVT_PEN_FORMAT_NONE;
    pen[13] = nvt_pen_calc_checksum(pen);
    CHECK(nvt_parse_stylus(touch, sizeof touch, &sr) == 0 && sr.format_id == 0xffu && sr.in_range == 0u);
    pen[13] ^= 0x01u;
    CHECK(nvt_parse_stylus(touch, sizeof touch, &sr) == -1);

    // 7. Verify falling-edge TLMM IRQ config for PEN_GPIO_RX_IRQ (GPIO 113 NORTH, patch 0102).
    CHECK(PEN_TLMM_SUMMARY_INTID == 240u);
    CHECK(pen_tlmm_intr_cfg_falling() == (1u | 2u | (2u << 2) | (1u << 4) | (3u << 5)));

    puts("PASS: pipa pen charger & stylus (i2c8/QUP1-SE0, TLMM tiles/IRQ, RX1665 FW/SRAM/Hall, NT36532 WGP HID)");
    return 0;
}
