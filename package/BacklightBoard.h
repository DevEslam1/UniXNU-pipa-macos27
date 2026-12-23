// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") display backlight board facts and pure helpers for PipaBacklight.cpp;
// host-tested by BacklightTests.c.
//
// Hardware: Kinetic KTZ8866 LED backlight & LCD bias controller on QUPv3 wrapper 1 SE3 (i2c11, 400 kHz, 7-bit addr 0x11).
// Note: pipa's Novatek NT36532 dual-DSI LCD panel uses the external KTZ8866 IC on i2c11 for backlight dimming (11-bit, 0..2047)
// rather than DSI DCS 0x51 commands. UEFI initializes LCD bias (reg 0x09) and VDDPOS/VDDNEG rails; PipaBacklight intentionally
// leaves LCD_BIAS_CFG1 untouched during brightness/blank transitions to avoid glitching the NT36532 in-cell touch controller.
//
// Sources:
//   - ref_linux/sm8250-xiaomi-pipa-mainline.dts (lines 60-80 bl_vddpos/neg, 433-448 i2c11 backlight@11)
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (lines 69-89, 681-695 panel->backlight, 852-867 i2c11 backlight@11)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts (lines 14724-14734 ktz8866@11: hwen=0x8b/139, enp=0x82/130, enn=0x83/131)
//   - ref_linux/sm8250.dtsi (lines 1791-1802 qupv3_id_1, 1938-1959 i2c11, 5132-5144 tlmm, 5374-5379 qup_i2c11_default)
//   - ref_linux/gcc-sm8250.c (lines 567-574 s3_clk_src, 2237-2261 wrap1 core, 2317-2333 wrap1_s3_clk, 2533-2559 wrap1 m/s_ahb)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 60/61/130/131 SOUTH, 139 WEST)
//   - Linux mainline drivers/video/backlight/ktz8866.c (register map, 11-bit brightness, ramp/dimming formulas)
//   - Linux mainline include/linux/soc/qcom/geni-se.h & drivers/i2c/busses/i2c-qcom-geni.c (GENI I2C registers & 19.2 MHz timing)
#ifndef PIPA_BACKLIGHT_BOARD_H
#define PIPA_BACKLIGHT_BOARD_H
#include <stdint.h>

// QUPv3 wrapper 1 and serial engine i2c11 (QUP1 SE3): sm8250.dtsi lines 1791-1802, 1938-1959.
#define BL_QUP_WRAPPER_BASE     0x00ac0000ULL
#define BL_QUP_WRAPPER_SIZE     0x6000ULL
#define BL_QUP_SMMU_SID         0x43u
#define BL_SE_BASE              0x00a8c000ULL
#define BL_SE_SIZE              0x4000ULL
#define BL_SE_GIC_SPI           356u
#define BL_SE_INTID             (BL_SE_GIC_SPI + 32u)
#define BL_I2C_FREQ_HZ          400000u

// GCC clocks: ref_linux/gcc-sm8250.c (GCC base 0x00100000, QUP vote reg 0x52008).
#define BL_GCC_BASE             0x00100000ULL
#define BL_GCC_VOTE_ENABLE      0x52008u
#define BL_VOTE_WRAP1_CORE_2X   (1u << 18)  // gcc_qupv3_wrap1_core_2x_clk, halt 0x23140
#define BL_VOTE_WRAP1_CORE      (1u << 19)  // gcc_qupv3_wrap1_core_clk, halt 0x23138
#define BL_VOTE_WRAP1_M_AHB     (1u << 20)  // gcc_qupv3_wrap_1_m_ahb_clk, halt 0x18004
#define BL_VOTE_WRAP1_S_AHB     (1u << 21)  // gcc_qupv3_wrap_1_s_ahb_clk, halt 0x18008
#define BL_VOTE_WRAP1_S3        (1u << 25)  // gcc_qupv3_wrap1_s3_clk, halt 0x1839c
#define BL_VOTE_ALL             (BL_VOTE_WRAP1_CORE_2X | BL_VOTE_WRAP1_CORE | \
                                 BL_VOTE_WRAP1_M_AHB | BL_VOTE_WRAP1_S_AHB | BL_VOTE_WRAP1_S3)
#define BL_HALT_M_AHB           0x18004u
#define BL_HALT_S_AHB           0x18008u
#define BL_HALT_S3              0x1839cu
#define BL_HALT_CORE            0x23138u
#define BL_HALT_CORE_2X         0x23140u
#define BL_S3_RCG               0x183a0u    // gcc_qupv3_wrap1_s3_clk_src cmd_rcgr
#define BL_CBCR_CLK_OFF         (1u << 31)

// TLMM: sm8250.dtsi pinctrl@f100000 (WEST +0x100000, SOUTH +0x500000, NORTH +0x900000 from 0x0f000000).
#define BL_TLMM_BASE            0x0f000000ULL
#define BL_TILE_WEST            0x100000u
#define BL_TILE_SOUTH           0x500000u
#define BL_TILE_NORTH           0x900000u
#define BL_GPIO_STRIDE          0x1000u

// Pins: qup_i2c11_default (gpio60/61 SOUTH, func 1 = qup11, 2 mA), bl_vddpos/neg (130/131 SOUTH), hwen (139 WEST).
#define BL_GPIO_I2C_SDA         60u
#define BL_GPIO_I2C_SCL         61u
#define BL_GPIO_VDDPOS          130u        // bl_vddpos_5p5 (5.5V, GPIO_ACTIVE_HIGH, boot-on)
#define BL_GPIO_VDDNEG          131u        // bl_vddneg_5p5 (5.5V, GPIO_ACTIVE_HIGH, boot-on)
#define BL_GPIO_HWEN            139u        // ktz8866 enable-gpios (GPIO_ACTIVE_HIGH)
#define BL_FUNC_GPIO            0u
#define BL_FUNC_QUP11           1u          // pinctrl-sm8250.c PINGROUP(60..61, SOUTH, qup11, ...)
#define BL_DRIVE_2MA            0u          // drive-strength = <2> -> (2/2 - 1) = 0

// Kinetic KTZ8866 I2C address and register map (Linux drivers/video/backlight/ktz8866.c).
#define KTZ_I2C_ADDR            0x11u
#define KTZ_REG_DEVICE_ID       0x01u
#define KTZ_REG_BL_CFG1         0x02u
#define KTZ_REG_BL_CFG2         0x03u
#define KTZ_REG_BRT_LSB         0x04u       // bits [2:0] of 11-bit brightness
#define KTZ_REG_BRT_MSB         0x05u       // bits [10:3] of 11-bit brightness
#define KTZ_REG_BL_EN           0x08u       // bit 6 = master BL_EN, bits [5:0] = LED current sinks
#define KTZ_REG_LCD_BIAS_CFG1   0x09u
#define KTZ_REG_LCD_BIAS_CFG2   0x0Au
#define KTZ_REG_LCD_BIAS_CFG3   0x0Bu
#define KTZ_REG_LCD_BOOST_CFG   0x0Cu
#define KTZ_REG_OUTP_CFG        0x0Du
#define KTZ_REG_OUTN_CFG        0x0Eu
#define KTZ_REG_FLAG            0x0Fu
#define KTZ_REG_BL_OPTION1      0x10u
#define KTZ_REG_BL_OPTION2      0x11u
#define KTZ_REG_PWM2DIG_LSB     0x12u
#define KTZ_REG_PWM2DIG_MSB     0x13u
#define KTZ_REG_BL_DIMMING      0x14u
#define KTZ_REG_PWM_RAMP_TIME   0x15u
#define KTZ_REG_MAX             0x15u

// KTZ8866 bitfields and pipa DTS configuration properties.
#define KTZ_BL_EN_BIT           0x40u       // BIT(6)
#define KTZ_BL_SINKS_MASK       0x3Fu       // bits [5:0]
#define KTZ_LCD_BIAS_EN         0x9Fu
#define KTZ_PWM_HYST            0x05u
#define KTZ_PIPA_NUM_SINKS      5u          // current-num-sinks = <5> -> mask 0x1F
#define KTZ_PIPA_RAMP_DELAY_MS  128u        // kinetic,current-ramp-delay-ms = <128>
#define KTZ_PIPA_LED_EN_RAMP_MS 1u          // kinetic,led-enable-ramp-delay-ms = <1>
#define KTZ_MAX_BRIGHTNESS      2047u       // 11-bit full scale
#define KTZ_DEFAULT_BRIGHTNESS  1500u       // Linux ktz8866.c DEFAULT_BRIGHTNESS
#define KTZ_DIM_MIN_BRIGHTNESS  64u

// GENI SE common and I2C registers (include/linux/soc/qcom/geni-se.h & drivers/i2c/busses/i2c-qcom-geni.c).
#define BL_GENI_FORCE_DEFAULT   0x020u
#define BL_GENI_OUTPUT_CTRL     0x024u
#define BL_GENI_STATUS          0x040u
#define BL_GENI_SER_M_CLK_CFG   0x048u
#define BL_GENI_FW_REVISION_RO  0x068u
#define BL_GENI_CLK_SEL         0x07cu
#define BL_GENI_BYTE_GRAN       0x254u
#define BL_GENI_DMA_MODE_EN     0x258u
#define BL_GENI_TX_PACKING_CFG0 0x260u
#define BL_GENI_TX_PACKING_CFG1 0x264u
#define BL_I2C_TX_TRANS_LEN     0x26cu
#define BL_I2C_RX_TRANS_LEN     0x270u
#define BL_I2C_SCL_COUNTERS     0x278u
#define BL_GENI_RX_PACKING_CFG0 0x284u
#define BL_GENI_RX_PACKING_CFG1 0x288u
#define BL_GENI_M_CMD0          0x600u
#define BL_GENI_M_CMD_CTRL      0x604u
#define BL_GENI_M_IRQ_STATUS    0x610u
#define BL_GENI_M_IRQ_EN        0x614u
#define BL_GENI_M_IRQ_CLEAR     0x618u
#define BL_GENI_TX_FIFO0        0x700u
#define BL_GENI_RX_FIFO0        0x780u
#define BL_GENI_TX_FIFO_STATUS  0x800u
#define BL_GENI_RX_FIFO_STATUS  0x804u

#define BL_GENI_PROTO_I2C       3u          // enum geni_se_protocol_type GENI_SE_I2C
#define BL_GENI_FW_PROTO_SHIFT  8u
#define BL_GENI_FW_PROTO_MASK   0xFFu
#define BL_GENI_M_CMD_ACTIVE    (1u << 0)
#define BL_GENI_SER_CLK_EN      (1u << 0)
#define BL_GENI_CLK_DIV_SHIFT   4u
#define BL_GENI_M_CMD_DONE      (1u << 0)
#define BL_GENI_M_CMD_CANCEL    (1u << 2)
#define BL_GENI_M_CMD_ABORT     (1u << 1)
#define BL_GENI_M_I2C_ERR_MASK  ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))

// GENI I2C M_CMD opcodes and parameter bits (i2c-qcom-geni.c lines 33-49).
#define BL_I2C_CMD_WRITE        1u
#define BL_I2C_CMD_READ         2u
#define BL_I2C_CMD_WRITE_READ   3u
#define BL_I2C_PARAM_STOP_STR   (1u << 2)   // STOP_STRETCH (hold bus for repeated START)
#define BL_I2C_SLV_ADDR_SHIFT   9u

// 19.2 MHz TCXO Fast-Mode (400 kHz) timing from Linux i2c-qcom-geni.c geni_i2c_clk_map_19p2mhz[1].
#define BL_I2C_400K_CLK_DIV     2u
#define BL_I2C_400K_T_HIGH      5u
#define BL_I2C_400K_T_LOW       11u
#define BL_I2C_400K_T_CYCLE     22u

// Standard 100 kHz timing at 19.2 MHz TCXO (geni_i2c_clk_map_19p2mhz[0]).
#define BL_I2C_100K_CLK_DIV     7u
#define BL_I2C_100K_T_HIGH      10u
#define BL_I2C_100K_T_LOW       12u
#define BL_I2C_100K_T_CYCLE     26u

static inline uint32_t bl_tlmm_tile(unsigned gpio) {
    return (gpio == BL_GPIO_HWEN) ? BL_TILE_WEST : BL_TILE_SOUTH;
}

static inline uint32_t bl_tlmm_ctl(unsigned gpio) {
    return bl_tlmm_tile(gpio) + (uint32_t)gpio * BL_GPIO_STRIDE;
}

static inline uint32_t bl_tlmm_io(unsigned gpio) {
    return bl_tlmm_ctl(gpio) + 4u;
}

static inline uint32_t bl_pin_cfg(unsigned func, unsigned drive_code, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

static inline unsigned bl_geni_proto(uint32_t fw_rev_ro) {
    return (fw_rev_ro >> BL_GENI_FW_PROTO_SHIFT) & BL_GENI_FW_PROTO_MASK;
}

static inline uint32_t bl_geni_ser_m_clk_cfg(unsigned clk_div) {
    return BL_GENI_SER_CLK_EN | (((uint32_t)clk_div & 0xFFFu) << BL_GENI_CLK_DIV_SHIFT);
}

static inline uint32_t bl_geni_i2c_scl_counters(unsigned t_high, unsigned t_low, unsigned t_cycle) {
    return (((uint32_t)t_high & 0x3FFu) << 20) |
           (((uint32_t)t_low & 0x3FFu) << 10) |
           ((uint32_t)t_cycle & 0x3FFu);
}

static inline uint32_t bl_geni_i2c_m_cmd(unsigned opcode, uint8_t slave_addr, uint32_t flags) {
    uint32_t params = (flags & 0x07FFFFFFu) | (((uint32_t)(slave_addr & 0x7Fu)) << BL_I2C_SLV_ADDR_SHIFT);
    return ((uint32_t)(opcode & 0x1Fu) << 27) | (params & 0x07FFFFFFu);
}

static inline uint32_t ktz_clamp_brightness(uint32_t value) {
    return (value > KTZ_MAX_BRIGHTNESS) ? KTZ_MAX_BRIGHTNESS : value;
}

static inline uint8_t ktz_encode_lsb(uint32_t brightness) {
    return (uint8_t)(ktz_clamp_brightness(brightness) & 0x7u);
}

static inline uint8_t ktz_encode_msb(uint32_t brightness) {
    return (uint8_t)((ktz_clamp_brightness(brightness) >> 3) & 0xFFu);
}

static inline uint32_t ktz_decode_brightness(uint8_t lsb, uint8_t msb) {
    return ((uint32_t)msb << 3) | ((uint32_t)lsb & 0x7u);
}

static inline uint32_t ktz_percent_to_raw(unsigned percent) {
    if (percent == 0u) return 0u;
    if (percent >= 100u) return KTZ_MAX_BRIGHTNESS;
    return (percent * KTZ_MAX_BRIGHTNESS + 50u) / 100u;
}

static inline unsigned ktz_raw_to_percent(uint32_t raw) {
    uint32_t clamped = ktz_clamp_brightness(raw);
    if (clamped == 0u) return 0u;
    if (clamped >= KTZ_MAX_BRIGHTNESS) return 100u;
    return (unsigned)((clamped * 100u + (KTZ_MAX_BRIGHTNESS / 2u)) / KTZ_MAX_BRIGHTNESS);
}

static inline uint8_t ktz_sinks_mask(unsigned num_sinks) {
    if (num_sinks == 0u) return 0u;
    if (num_sinks >= 6u) return KTZ_BL_SINKS_MASK;
    return (uint8_t)((1u << num_sinks) - 1u);
}

static inline uint8_t ktz_bl_en_value(uint8_t sinks_mask, int enable) {
    uint8_t sinks = (uint8_t)(sinks_mask & KTZ_BL_SINKS_MASK);
    return enable ? (uint8_t)(sinks | KTZ_BL_EN_BIT) : sinks;
}

// Integer floor(log2(v)) for v > 0 (matches Linux ilog2).
static inline unsigned ktz_ilog2(unsigned v) {
    unsigned r = 0u;
    while (v >>= 1u) ++r;
    return r;
}

// Linux drivers/video/backlight/ktz8866.c lines 106-111: BL_CFG2 current ramp delay encoding.
static inline uint8_t ktz_ramp_cfg2(unsigned delay_ms) {
    unsigned field;
    if (delay_ms == 0u) {
        field = 0u;
    } else if (delay_ms <= 128u) {
        field = ktz_ilog2(delay_ms);
    } else {
        field = 5u + (delay_ms / 64u);
        if (field > 15u) field = 15u;
    }
    return (uint8_t)(0x80u | ((field & 0xFu) << 3) | KTZ_PWM_HYST);
}

// Linux drivers/video/backlight/ktz8866.c lines 113-121: BL_DIMMING led-enable ramp encoding.
static inline uint8_t ktz_dimming_reg(unsigned ramp_ms) {
    if (ramp_ms == 0u) return 0u;
    unsigned off_time = ktz_ilog2(ramp_ms) + 1u;
    if (off_time > 15u) off_time = 15u;
    return (uint8_t)((off_time << 4) | off_time);
}


// Safe minimum visible brightness floor (16 / 2047 ~= 0.8%) so dragging the macOS brightness
// slider to the bottom never accidentally blacks out the panel (explicit display-off still passes allow_off=1).
#define KTZ_MIN_VISIBLE_BRIGHTNESS 16u

static inline uint32_t ktz_clamp_visible_brightness(uint32_t value, int allow_off) {
    uint32_t clamped = ktz_clamp_brightness(value);
    if (!allow_off && clamped < KTZ_MIN_VISIBLE_BRIGHTNESS) {
        return KTZ_MIN_VISIBLE_BRIGHTNESS;
    }
    return clamped;
}

static inline uint32_t ktz_dim_brightness(uint32_t active) {
    if (active == 0u) return 0u;
    uint32_t dim = active / 4u;
    if (dim < KTZ_DIM_MIN_BRIGHTNESS) dim = KTZ_DIM_MIN_BRIGHTNESS;
    if (dim > active) dim = active;
    return dim;
}

// TLMM GPIO_IN_OUT bit 1 (OUT = 1<<1) for KTZ8866 HWEN (GPIO 139 WEST).
// Re-assert on wake if firmware/suspend dropped the output bit.
static inline int ktz_hwen_needs_reassert(uint32_t gpio_io_val) {
    return ((gpio_io_val & (1u << 1)) == 0u) ? 1 : 0;
}

#endif
