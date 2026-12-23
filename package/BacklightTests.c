// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for BacklightBoard.h (Xiaomi Pad 6 pipa, Kinetic KTZ8866 on QUP1 SE3 i2c11).
// Build & run: cc -std=c11 -Wall -Wextra -Werror package/BacklightTests.c -o /tmp/backlight_tests && /tmp/backlight_tests
#include "BacklightBoard.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(void) {
    // 1. Verify QUP1 SE3 (i2c11) addresses, IRQ, SMMU SID, and GCC clock vote bits (sm8250.dtsi + gcc-sm8250.c).
    CHECK(BL_QUP_WRAPPER_BASE == 0x00ac0000ULL);
    CHECK(BL_SE_BASE == 0x00a8c000ULL && BL_SE_SIZE == 0x4000ULL);
    CHECK(BL_SE_GIC_SPI == 356u && BL_SE_INTID == 388u);
    CHECK(BL_QUP_SMMU_SID == 0x43u);
    CHECK(BL_GCC_VOTE_ENABLE == 0x52008u);
    CHECK(BL_VOTE_ALL == ((1u << 18) | (1u << 19) | (1u << 20) | (1u << 21) | (1u << 25)));
    CHECK(BL_HALT_M_AHB == 0x18004u && BL_HALT_S_AHB == 0x18008u && BL_HALT_S3 == 0x1839cu);
    CHECK(BL_HALT_CORE == 0x23138u && BL_HALT_CORE_2X == 0x23140u && BL_S3_RCG == 0x183a0u);

    // 2. Verify TLMM tile addresses for i2c11 (GPIO 60/61 SOUTH), LCD bias (130/131 SOUTH), and HWEN (139 WEST).
    CHECK(BL_TLMM_BASE + bl_tlmm_ctl(BL_GPIO_I2C_SDA) == 0x0f53c000ULL);
    CHECK(BL_TLMM_BASE + bl_tlmm_ctl(BL_GPIO_I2C_SCL) == 0x0f53d000ULL);
    CHECK(BL_TLMM_BASE + bl_tlmm_ctl(BL_GPIO_VDDPOS)  == 0x0f582000ULL);
    CHECK(BL_TLMM_BASE + bl_tlmm_ctl(BL_GPIO_VDDNEG)  == 0x0f583000ULL);
    CHECK(BL_TLMM_BASE + bl_tlmm_ctl(BL_GPIO_HWEN)    == 0x0f18b000ULL);
    CHECK(BL_TLMM_BASE + bl_tlmm_io(BL_GPIO_HWEN)     == 0x0f18b004ULL);
    CHECK(bl_pin_cfg(BL_FUNC_QUP11, BL_DRIVE_2MA, 0u, 0u) == (1u << 2));

    // 3. Verify GENI I2C protocol extraction, 400 kHz SCL counters, and M_CMD0 packing for KTZ8866 @ 0x11.
    CHECK(bl_geni_proto(0x00000302u) == BL_GENI_PROTO_I2C);
    CHECK(bl_geni_ser_m_clk_cfg(BL_I2C_400K_CLK_DIV) == ((2u << 4) | 1u));
    CHECK(bl_geni_i2c_scl_counters(BL_I2C_400K_T_HIGH, BL_I2C_400K_T_LOW, BL_I2C_400K_T_CYCLE) ==
          ((5u << 20) | (11u << 10) | 22u));
    CHECK(bl_geni_i2c_m_cmd(BL_I2C_CMD_WRITE, KTZ_I2C_ADDR, 0u) == ((1u << 27) | (0x11u << 9)));
    CHECK(bl_geni_i2c_m_cmd(BL_I2C_CMD_WRITE, KTZ_I2C_ADDR, BL_I2C_PARAM_STOP_STR) ==
          ((1u << 27) | (0x11u << 9) | (1u << 2)));
    CHECK(bl_geni_i2c_m_cmd(BL_I2C_CMD_READ, KTZ_I2C_ADDR, 0u) == ((2u << 27) | (0x11u << 9)));

    // 4. Verify KTZ8866 11-bit brightness encode/decode, clamping, and percent conversion.
    CHECK(ktz_encode_lsb(0u) == 0u && ktz_encode_msb(0u) == 0u);
    CHECK(ktz_encode_lsb(2047u) == 0x7u && ktz_encode_msb(2047u) == 0xFFu);
    CHECK(ktz_encode_lsb(9999u) == 0x7u && ktz_encode_msb(9999u) == 0xFFu);
    CHECK(ktz_decode_brightness(ktz_encode_lsb(1500u), ktz_encode_msb(1500u)) == 1500u);
    CHECK(ktz_decode_brightness(ktz_encode_lsb(1009u), ktz_encode_msb(1009u)) == 1009u);
    CHECK(ktz_decode_brightness(0xFFu, 0xFFu) == 2047u); // masks reserved upper bits of LSB
    CHECK(ktz_percent_to_raw(0u) == 0u && ktz_percent_to_raw(100u) == 2047u && ktz_percent_to_raw(150u) == 2047u);
    CHECK(ktz_percent_to_raw(50u) == 1024u);
    CHECK(ktz_raw_to_percent(0u) == 0u && ktz_raw_to_percent(2047u) == 100u && ktz_raw_to_percent(1024u) == 50u);

    // 5. Verify pipa DTS KTZ8866 configuration encoding (5 sinks, 128 ms ramp, 1 ms LED enable ramp).
    CHECK(ktz_sinks_mask(KTZ_PIPA_NUM_SINKS) == 0x1Fu);
    CHECK(ktz_sinks_mask(6u) == 0x3Fu && ktz_sinks_mask(0u) == 0x00u);
    CHECK(ktz_bl_en_value(0x1Fu, 1) == 0x5Fu);
    CHECK(ktz_bl_en_value(0x1Fu, 0) == 0x1Fu);
    // 128 ms -> ilog2(128)=7 -> BIT(7) | (7<<3) | 5 = 0x80 | 0x38 | 0x05 = 0xBD.
    CHECK(ktz_ramp_cfg2(KTZ_PIPA_RAMP_DELAY_MS) == 0xBDu);
    // 1 ms -> off_time = ilog2(1)+1 = 1 -> (1<<4)|1 = 0x11.
    CHECK(ktz_dimming_reg(KTZ_PIPA_LED_EN_RAMP_MS) == 0x11u);
    CHECK(ktz_dimming_reg(0u) == 0x00u);
    CHECK(ktz_dim_brightness(1000u) == 250u);
    CHECK(ktz_dim_brightness(100u) == KTZ_DIM_MIN_BRIGHTNESS);
    CHECK(ktz_dim_brightness(32u) == 32u);
    CHECK(ktz_dim_brightness(0u) == 0u);

    if (ktz_clamp_visible_brightness(0u, 0) != KTZ_MIN_VISIBLE_BRIGHTNESS) return 1;
    if (ktz_clamp_visible_brightness(5u, 0) != KTZ_MIN_VISIBLE_BRIGHTNESS) return 1;
    if (ktz_clamp_visible_brightness(0u, 1) != 0u) return 1;
    if (ktz_clamp_visible_brightness(500u, 0) != 500u) return 1;
    CHECK(ktz_hwen_needs_reassert(0u) == 1);
    CHECK(ktz_hwen_needs_reassert(1u << 0) == 1);   // input bit only, OUT=0
    CHECK(ktz_hwen_needs_reassert(1u << 1) == 0);   // OUT=1 already asserted
    puts("PASS: pipa backlight board (i2c11 QUP1 SE3, TLMM tiles, GENI 400kHz, KTZ8866 11-bit & ramp)");
    return 0;
}
