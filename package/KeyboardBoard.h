// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") Official Xiaomi Magnetic Keyboard (nanosic,803 / WN8030) board facts and pure
// host-testable protocol helpers for PipaKeyboard.cpp; host-tested by KeyboardTests.c.
//
// Hardware: Nanosic 803 keyboard + 3-finger touchpad controller over pogo pins on QUPv3 wrapper 0 SE2 (i2c2, 7-bit addr 0x4c).
//
// Sources (every register, clock, GPIO, tile, regulator, and packet byte verified against):
//   - ref_linux/sm8250.dtsi (L1364-1373 qupv3_id_0, L1466-1486 i2c2@988000 SPI 603, L5132-5136 tlmm, L5311-5316 qup_i2c2_default)
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (L141-149 hall, L510-563 vreg_l4c_1p8/vreg_l10c_3p3, L781-799 i2c2 nanosic803@4c, L1419-1433 nanosic_default)
//   - uefi-pipa/Resources/DTBs/pipa.dts (L18218-18255 nanosic_keyboard_mcu pinctrl, L33283-33295 nanosic@4c incl. status/hall_n/hall_s)
//   - ref_linux/gcc-sm8250.c (L400-430 wrap0_s2_clk_src 0x17270, L2129-2145 wrap0_s2_clk 0x1726c BIT(12), wrap0 m/s_ahb & core)
//   - Linux v6.12 drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 115/116/100/110/121 NORTH, 46/127 SOUTH, 141/155 WEST)
//   - Linux v6.12 drivers/i2c/busses/i2c-qcom-geni.c (GENI I2C registers & 19.2 MHz TCXO timing)
//   - pipa-linux-6.12-bringup drivers/input/keyboard/nanosic_803.c (68B read / 66B write frames, 0x57 header, 0x05 kbd, 0x19 touchpad, version & caps-LED cmds)
#ifndef PIPA_KEYBOARD_BOARD_H
#define PIPA_KEYBOARD_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================================================================
// 1. QUPv3 Wrapper 0 & i2c2 (QUP0 SE2) Hardware Base Addresses (sm8250.dtsi:1364-1373, 1466-1486)
// ============================================================================================================================
#define KBD_QUP_WRAPPER_BASE        0x009c0000ULL   // qupv3_id_0: geniqup@9c0000 size 0x6000
#define KBD_QUP_WRAPPER_SIZE        0x00006000ULL
#define KBD_QUP_SMMU_SID            0x05a3u         // iommus = <&apps_smmu 0x5a3 0x0>
#define KBD_SE_BASE                 0x00988000ULL   // i2c2: i2c@988000 size 0x4000
#define KBD_SE_SIZE                 0x00004000ULL
#define KBD_SE_GIC_SPI              603u            // interrupts = <GIC_SPI 603 IRQ_TYPE_LEVEL_HIGH>
#define KBD_SE_INTID                (KBD_SE_GIC_SPI + 32u)
#define KBD_I2C_ADDR                0x4cu           // nanosic803@4c
#define KBD_I2C_FREQ_HZ             400000u         // Fast-mode 400 kHz (100 kHz fallback supported)

// ============================================================================================================================
// 2. GCC Clocks for QUPv3 Wrapper 0 SE2 (ref_linux/gcc-sm8250.c)
// ============================================================================================================================
#define KBD_GCC_BASE                0x00100000ULL
#define KBD_GCC_SIZE                0x001f0000ULL
#define KBD_GCC_VOTE_ENABLE         0x52008u        // APCS QUP clock vote register
#define KBD_VOTE_WRAP0_M_AHB        (1u << 6)       // gcc_qupv3_wrap_0_m_ahb_clk, halt 0x17004
#define KBD_VOTE_WRAP0_S_AHB        (1u << 7)       // gcc_qupv3_wrap_0_s_ahb_clk, halt 0x17008 (hwcg bit 1)
#define KBD_VOTE_WRAP0_CORE         (1u << 8)       // gcc_qupv3_wrap0_core_clk, halt 0x23000
#define KBD_VOTE_WRAP0_CORE_2X      (1u << 9)       // gcc_qupv3_wrap0_core_2x_clk, halt 0x23008
#define KBD_VOTE_WRAP0_S2           (1u << 12)      // gcc_qupv3_wrap0_s2_clk, halt 0x1726c (gcc-sm8250.c:2129-2134)
#define KBD_VOTE_ALL                (KBD_VOTE_WRAP0_M_AHB | KBD_VOTE_WRAP0_S_AHB | \
                                     KBD_VOTE_WRAP0_CORE | KBD_VOTE_WRAP0_CORE_2X | KBD_VOTE_WRAP0_S2)
#define KBD_HALT_M_AHB              0x17004u
#define KBD_HALT_S_AHB              0x17008u
#define KBD_HALT_S2                 0x1726cu        // gcc-sm8250.c:2130
#define KBD_HALT_CORE               0x23000u
#define KBD_HALT_CORE_2X            0x23008u
#define KBD_S2_RCG                  0x17270u        // gcc-sm8250.c:424 gcc_qupv3_wrap0_s2_clk_src cmd_rcgr
#define KBD_CBCR_CLK_OFF            (1u << 31)

// ============================================================================================================================
// 3. TLMM GPIOs & Pinmux (pinctrl-sm8250.c, sm8250.dtsi:5311-5316, pipamainline.dts:790-793, pipa.dts:33287-33293)
// ============================================================================================================================
#define KBD_TLMM_BASE               0x0f000000ULL
#define KBD_TILE_WEST               0x00100000u     // 0x0f100000
#define KBD_TILE_SOUTH              0x00500000u     // 0x0f500000
#define KBD_TILE_NORTH              0x00900000u     // 0x0f900000
#define KBD_GPIO_STRIDE             0x1000u

#define KBD_GPIO_I2C_SDA            115u            // NORTH, func 1 (qup2), 2 mA, bias-disable
#define KBD_GPIO_I2C_SCL            116u            // NORTH, func 1 (qup2), 2 mA, bias-disable
#define KBD_GPIO_IRQ                100u            // NORTH, irq-gpios (0x64), rising edge
#define KBD_GPIO_RESET              141u            // WEST,  reset-gpios (0x8d), active low
#define KBD_GPIO_SLEEP              155u            // WEST,  sleep-gpios (0x9b), active low
#define KBD_GPIO_VDD                127u            // SOUTH, vdd-gpios (0x7f), active high (pogo power)
#define KBD_GPIO_STATUS             46u             // SOUTH, status_pin (0x2e, pipa.dts:33289)
#define KBD_GPIO_HALL_N             110u            // NORTH, hall_n_pin (0x6e, pipa.dts:33292 / lid hall)
#define KBD_GPIO_HALL_S             121u            // NORTH, hall_s_pin (0x79, pipa.dts:33293)

#define KBD_FUNC_GPIO               0u
#define KBD_FUNC_QUP2               1u              // pinctrl-sm8250.c PINGROUP(115..116, NORTH, qup2, ...)
#define KBD_PULL_NONE               0u
#define KBD_PULL_DOWN               1u
#define KBD_PULL_UP                 3u
#define KBD_DRIVE_2MA               0u
#define KBD_TLMM_OE                 (1u << 9)
#define KBD_TLMM_IO_IN              (1u << 0)
#define KBD_TLMM_IO_OUT             (1u << 1)

// RPMh VRM regulators (pipamainline.dts:510-563, 796-797, PM8150L pmic-id = "c")
#define KBD_CMD_DB_BASE             0x80860000ULL
#define KBD_CMD_DB_SIZE             0x00020000ULL
#define KBD_RPMH_RSC_DRV2_BASE      0x18220000ULL
#define KBD_RPMH_RSC_DRV2_SIZE      0x00010000ULL
#define KBD_VREG_1V8_NAME           "ldoc4"         // vreg_l4c_1p8: 1800..1980 mV HPM
#define KBD_VREG_1V8_MV             1800u
#define KBD_VREG_3V3_NAME           "ldoc10"        // vreg_l10c_3p3: 3000..3312 mV HPM
#define KBD_VREG_3V3_MV             3300u

static inline uint32_t kbd_tlmm_tile(unsigned gpio) {
    if (gpio == KBD_GPIO_RESET || gpio == KBD_GPIO_SLEEP) return KBD_TILE_WEST;
    if (gpio == KBD_GPIO_VDD || gpio == KBD_GPIO_STATUS) return KBD_TILE_SOUTH;
    return KBD_TILE_NORTH; // 100, 110, 115, 116, 121
}

static inline uint32_t kbd_tlmm_ctl_off(unsigned gpio) {
    return kbd_tlmm_tile(gpio) + (uint32_t)gpio * KBD_GPIO_STRIDE;
}

static inline uint32_t kbd_tlmm_io_off(unsigned gpio) {
    return kbd_tlmm_ctl_off(gpio) + 4u;
}

static inline uint64_t kbd_tlmm_ctl_phys(unsigned gpio) {
    return KBD_TLMM_BASE + kbd_tlmm_ctl_off(gpio);
}

static inline uint32_t kbd_pin_cfg(unsigned pull, unsigned func, unsigned drive_code, int output_enable) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | (output_enable ? KBD_TLMM_OE : 0u);
}

// TLMM summary interrupt (shared GIC SPI 208 -> INTID 240, matches TouchBoard.h & SensorsSleepBoard.h).
#define KBD_TLMM_SUMMARY_INTID      240u
#define KBD_GPIO_INTR_CFG_OFF       0x8u
#define KBD_GPIO_INTR_STATUS_OFF    0xcu
#define KBD_TLMM_CFG_RISE_IRQ       0x77u           // INTR_ENABLE | POLARITY=high | DETECT=rising | RAW_STATUS | TARGET=apps
#define KBD_TLMM_CFG_BOTH_EDGE_IRQ  0x7fu           // INTR_ENABLE | POLARITY=high | DETECT=dual-edge | RAW_STATUS | TARGET=apps
#define KBD_SLEEP_TIMEOUT_MS        20000u          // nanosic_803 patch 0240: park MCU after 20s idle

static inline uint32_t kbd_tlmm_intr_cfg_rising(void) {
    return KBD_TLMM_CFG_RISE_IRQ;
}

static inline uint32_t kbd_tlmm_intr_cfg_both_edges(void) {
    return KBD_TLMM_CFG_BOTH_EDGE_IRQ;
}

// ============================================================================================================================
// 4. GENI I2C Registers & 19.2 MHz TCXO Timing (i2c-qcom-geni.c, matches BacklightBoard.h)
// ============================================================================================================================
#define KBD_GENI_FORCE_DEFAULT      0x020u
#define KBD_GENI_OUTPUT_CTRL        0x024u
#define KBD_GENI_STATUS             0x040u
#define KBD_GENI_SER_M_CLK_CFG      0x048u
#define KBD_GENI_FW_REVISION_RO     0x068u
#define KBD_GENI_CLK_SEL            0x07cu
#define KBD_GENI_BYTE_GRAN          0x254u
#define KBD_GENI_DMA_MODE_EN        0x258u
#define KBD_GENI_TX_PACKING_CFG0    0x260u
#define KBD_GENI_TX_PACKING_CFG1    0x264u
#define KBD_I2C_TX_TRANS_LEN        0x26cu
#define KBD_I2C_RX_TRANS_LEN        0x270u
#define KBD_I2C_SCL_COUNTERS        0x278u
#define KBD_GENI_RX_PACKING_CFG0    0x284u
#define KBD_GENI_RX_PACKING_CFG1    0x288u
#define KBD_GENI_M_CMD0             0x600u
#define KBD_GENI_M_CMD_CTRL         0x604u
#define KBD_GENI_M_IRQ_STATUS       0x610u
#define KBD_GENI_M_IRQ_EN           0x614u
#define KBD_GENI_M_IRQ_CLEAR        0x618u
#define KBD_GENI_TX_FIFO0           0x700u
#define KBD_GENI_RX_FIFO0           0x780u
#define KBD_GENI_TX_FIFO_STATUS     0x800u
#define KBD_GENI_RX_FIFO_STATUS     0x804u

#define KBD_GENI_PROTO_I2C          3u
#define KBD_GENI_SER_CLK_EN         (1u << 0)
#define KBD_GENI_M_CMD_DONE         (1u << 0)
#define KBD_GENI_M_CMD_ABORT        (1u << 1)
#define KBD_GENI_M_CMD_CANCEL       (1u << 2)
#define KBD_GENI_M_I2C_ERR_MASK     ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))
#define KBD_I2C_CMD_WRITE           1u
#define KBD_I2C_CMD_READ            2u
#define KBD_I2C_PARAM_STOP_STR      (1u << 2)
#define KBD_I2C_SLV_ADDR_SHIFT      9u

// 19.2 MHz TCXO timing (i2c-qcom-geni.c geni_i2c_clk_map_19p2mhz[0..1]):
#define KBD_I2C_400K_CLK_DIV        2u
#define KBD_I2C_400K_SCL_COUNTERS   ((5u << 20) | (11u << 10) | 22u)  // t_high=5, t_low=11, t_cycle=22
#define KBD_I2C_100K_CLK_DIV        7u
#define KBD_I2C_100K_SCL_COUNTERS   ((10u << 20) | (12u << 10) | 26u) // t_high=10, t_low=12, t_cycle=26
// GENI FIFO 4x8-bit MSB-first packing (geni_se_config_packing(se, 8, 4, true), GeniSpi.c):
#define KBD_GENI_PACKING_CFG0       0x0007f8feu
#define KBD_GENI_PACKING_CFG1       0x000ffefeu

static inline uint32_t kbd_geni_i2c_m_cmd(uint32_t opcode, uint8_t addr7, int stretch) {
    return (opcode << 27) | (((uint32_t)addr7 & 0x7fu) << KBD_I2C_SLV_ADDR_SHIFT) | (stretch ? KBD_I2C_PARAM_STOP_STR : 0u);
}

// ============================================================================================================================
// 5. Nanosic 803 Packet Protocol & HID Converters (nanosic_803.c)
// ============================================================================================================================
#define KBD_NANOSIC_READ_LEN        68u             // nanosic_803.c:24 I2C_DATA_LENGTH_READ
#define KBD_NANOSIC_WRITE_LEN       66u             // nanosic_803.c:25 I2C_DATA_LENGTH_WRITE
#define KBD_NANOSIC_SYNC_BYTE       0x57u           // nanosic_803.c:397 buf[0] == 0x57
#define KBD_NANOSIC_TYPE_KEYBOARD   0x05u           // nanosic_803.c:404 buf[3] == 0x05
#define KBD_NANOSIC_TYPE_CONSUMER   0x06u           // Consumer/media key report (Xiaomi FN row)
#define KBD_NANOSIC_TYPE_TOUCHPAD   0x19u           // nanosic_803.c:408 buf[3] == 0x19
#define KBD_NANOSIC_MAX_KEYS        5u              // nanosic_803.c:286 buf[6..10]
#define KBD_NANOSIC_TP_SLOTS        3u              // nanosic_803.c:335 3 fingers x 6 bytes from buf[6]
#define KBD_NANOSIC_TP_MAX_X        2879u           // pipamainline.dts:794 touchpad-resolution-x
#define KBD_NANOSIC_TP_MAX_Y        1799u           // pipamainline.dts:795 touchpad-resolution-y
#define KBD_TP_PHYS_WIDTH_CM_X100   1000u           // 10.00 cm physical width (HID Unit 0x11, Exponent -2 = 0x0e)
#define KBD_TP_PHYS_HEIGHT_CM_X100  625u            // 6.25 cm physical height (HID Unit 0x11, Exponent -2 = 0x0e)
#define KBD_NANOSIC_TP_TIMEOUT_MS   75u             // nanosic_803.c:27 TOUCH_TIMEOUT_MS

enum kbd_event_kind {
    KBD_EVT_NONE = 0,
    KBD_EVT_MALFORMED = 1,
    KBD_EVT_KEYBOARD = 2,
    KBD_EVT_TOUCHPAD = 3,
    KBD_EVT_CONSUMER = 4,
    KBD_EVT_OTHER = 5
};

// Standard 9-byte USB HID Boot Keyboard input report (Report ID 1: matches ShengHidInput/NativeHidInput.cpp descriptor).
struct kbd_hid_keyboard_report {
    uint8_t report_id;      // 1
    uint8_t modifiers;      // HID Usage Page 0x07 0xE0..0xE7 bitmask
    uint8_t reserved;       // 0
    uint8_t keys[6];        // Up to 5 active HID keycodes from Nanosic buf[6..10] (keys[5] = 0)
};

struct kbd_tp_contact {
    uint8_t active;
    uint8_t finger_id;
    uint16_t x;             // 0..2879 (clamped)
    uint16_t y;             // 0..1799 (clamped)
};

struct kbd_touchpad_frame {
    uint8_t count;          // 0..3 active contacts
    uint8_t buttons;        // bit 0 = left click, bit 1 = right click (buf[24] when present)
    struct kbd_tp_contact slots[KBD_NANOSIC_TP_SLOTS];
};

// Relative mouse/scroll HID report synthesized from touchpad motion (Report ID 4: {4, buttons, dx, dy, wheel, hwheel}).
struct __attribute__((packed)) kbd_hid_mouse_report {
    uint8_t report_id;      // 4
    uint8_t buttons;        // bit 0 = left, bit 1 = right
    int8_t dx;
    int8_t dy;
    int8_t wheel;           // vertical scroll
    int8_t hwheel;          // horizontal scroll (AC Pan)
};

struct kbd_parsed_packet {
    enum kbd_event_kind kind;
    uint8_t raw_type;
    struct kbd_hid_keyboard_report kbd;
    struct kbd_touchpad_frame tp;
    uint16_t consumer_usage;
};

// Build the 66-byte Nanosic 803 read-version command (nanosic_803.c:169-170).
static inline void kbd_build_version_cmd(uint8_t out[KBD_NANOSIC_WRITE_LEN]) {
    __builtin_memset(out, 0, KBD_NANOSIC_WRITE_LEN);
    out[0] = 0x32u; out[1] = 0x00u; out[2] = 0x4fu; out[3] = 0x30u;
    out[4] = 0x80u; out[5] = 0x18u; out[6] = 0x01u; out[7] = 0x00u; out[8] = 0x18u;
}

// Build the 66-byte Nanosic 803 Caps Lock LED command with byte-sum checksum at out[9] (nanosic_803.c:418-423).
static inline void kbd_build_caps_led_cmd(uint8_t out[KBD_NANOSIC_WRITE_LEN], int enable) {
    __builtin_memset(out, 0, KBD_NANOSIC_WRITE_LEN);
    out[0] = 0x32u; out[1] = 0x00u; out[2] = 0x4eu; out[3] = 0x31u;
    out[4] = 0x80u; out[5] = 0x38u; out[6] = 0x26u; out[7] = 0x01u;
    out[8] = enable ? 1u : 0u;
    uint8_t sum = 0u;
    for (unsigned i = 2u; i < 9u; ++i) sum = (uint8_t)(sum + out[i]);
    out[9] = sum;
}

// Build the 66-byte Nanosic 803 screen/power state command (patch 0240):
// {0x32, 0x00, 0x4e, 0x31, 0x80, 0x38, 0x25, 0x01, on} with byte-sum checksum of bytes 2..8 at out[9].
static inline void kbd_build_screen_state_cmd(uint8_t out[KBD_NANOSIC_WRITE_LEN], int on) {
    __builtin_memset(out, 0, KBD_NANOSIC_WRITE_LEN);
    out[0] = 0x32u; out[1] = 0x00u; out[2] = 0x4eu; out[3] = 0x31u;
    out[4] = 0x80u; out[5] = 0x38u; out[6] = 0x25u; out[7] = 0x01u;
    out[8] = on ? 1u : 0u;
    uint8_t sum = 0u;
    for (unsigned i = 2u; i < 9u; ++i) sum = (uint8_t)(sum + out[i]);
    out[9] = sum;
}

// Decode a 68-byte Nanosic 803 I2C packet into a structured keyboard/touchpad/consumer event (nanosic_803.c:397-410).
static inline enum kbd_event_kind kbd_parse_packet(const uint8_t *buf, size_t len, struct kbd_parsed_packet *out) {
    if (!out) return KBD_EVT_MALFORMED;
    __builtin_memset(out, 0, sizeof *out);
    if (!buf || len < 24u || buf[0] != KBD_NANOSIC_SYNC_BYTE || buf[2] == 0u) {
        out->kind = KBD_EVT_MALFORMED;
        return out->kind;
    }
    out->raw_type = buf[3];
    if (buf[3] == KBD_NANOSIC_TYPE_KEYBOARD) {
        out->kind = KBD_EVT_KEYBOARD;
        out->kbd.report_id = 1u;
        out->kbd.modifiers = buf[4];
        out->kbd.reserved = 0u;
        for (unsigned i = 0; i < KBD_NANOSIC_MAX_KEYS; ++i) {
            out->kbd.keys[i] = buf[6u + i];
        }
        out->kbd.keys[5] = 0u;
        return out->kind;
    }
    if (buf[3] == KBD_NANOSIC_TYPE_TOUCHPAD) {
        out->kind = KBD_EVT_TOUCHPAD;
        uint8_t active = 0u;
        for (unsigned i = 0; i < KBD_NANOSIC_TP_SLOTS; ++i) {
            unsigned off = 6u + i * 6u;
            uint8_t fid = buf[off];
            uint16_t x = (uint16_t)((uint16_t)buf[off + 1u] | ((uint16_t)buf[off + 2u] << 8));
            uint16_t y = (uint16_t)((uint16_t)buf[off + 3u] | ((uint16_t)buf[off + 4u] << 8));
            if (fid == 0u && x == 0u && y == 0u) continue;
            if (x > KBD_NANOSIC_TP_MAX_X) x = KBD_NANOSIC_TP_MAX_X;
            if (y > KBD_NANOSIC_TP_MAX_Y) y = KBD_NANOSIC_TP_MAX_Y;
            out->tp.slots[i].active = 1u;
            out->tp.slots[i].finger_id = fid;
            out->tp.slots[i].x = x;
            out->tp.slots[i].y = y;
            ++active;
        }
        out->tp.count = active;
        // pipa-mainline/linux c5a31c11: physical touchpad left-click is in buf[4]; keep buf[24] fallback.
        uint8_t btns = (buf[4] != 0u) ? 0x01u : 0u;
        if (len > 24u) btns |= (uint8_t)(buf[24] & 0x03u);
        out->tp.buttons = btns;
        return out->kind;
    }
    if (buf[3] == KBD_NANOSIC_TYPE_CONSUMER) {
        out->kind = KBD_EVT_CONSUMER;
        out->consumer_usage = (uint16_t)((uint16_t)buf[4] | ((uint16_t)buf[5] << 8));
        return out->kind;
    }
    out->kind = KBD_EVT_OTHER;
    return out->kind;
}

// Maximum primary-finger drift (touchpad units) before a 2-finger touch is classified as a scroll drag instead of a right-click tap.
#define KBD_TP_2F_TAP_MAX_MOVE      24

// Stateful pointer tracker converting Nanosic absolute touchpad frames into smooth relative HID mouse/scroll reports.
struct kbd_tp_tracker {
    int tracking;
    uint8_t prev_count;
    uint16_t prev_x;
    uint16_t prev_y;
    uint8_t prev_buttons;
    uint8_t two_finger_down;
    uint8_t two_finger_moved;
    uint16_t two_start_x;
    uint16_t two_start_y;
};

static inline int8_t kbd_clamp_s8(int32_t v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return (int8_t)v;
}

// Convert a parsed touchpad frame into a relative HID mouse/scroll report.
// Supports 1-finger pointer motion, 2-finger vertical/horizontal scroll (wheel/hwheel), and 2-finger right-click tap.
// Returns 1 if a report should be emitted.
static inline int kbd_tp_to_mouse(struct kbd_tp_tracker *st, const struct kbd_touchpad_frame *tp,
                                  struct kbd_hid_mouse_report *out) {
    if (!st || !tp || !out) return 0;
    __builtin_memset(out, 0, sizeof *out);
    out->report_id = 4u;
    out->buttons = tp->buttons;

    if (tp->count == 0u) {
        int btn_changed = (tp->buttons != st->prev_buttons);
        int right_tap = (st->two_finger_down && !st->two_finger_moved);
        if (right_tap) {
            out->buttons |= 0x02u;  // synthesized 2-finger right-click tap
            btn_changed = 1;
        }
        st->tracking = 0;
        st->prev_count = 0u;
        st->prev_buttons = tp->buttons;
        st->two_finger_down = 0u;
        st->two_finger_moved = 0u;
        return btn_changed;
    }

    // Use first active slot as primary anchor.
    const struct kbd_tp_contact *primary = NULL;
    for (unsigned i = 0; i < KBD_NANOSIC_TP_SLOTS; ++i) {
        if (tp->slots[i].active) { primary = &tp->slots[i]; break; }
    }
    if (!primary) return 0;

    int emit = (tp->buttons != st->prev_buttons);
    if (st->tracking && st->prev_count == tp->count) {
        int32_t dx = ((int32_t)primary->x - (int32_t)st->prev_x) / 4;
        int32_t dy = ((int32_t)primary->y - (int32_t)st->prev_y) / 4;
        if (tp->count == 1u) {
            out->dx = kbd_clamp_s8(dx);
            out->dy = kbd_clamp_s8(dy);
            if (out->dx || out->dy) emit = 1;
        } else if (tp->count == 2u) {
            int32_t total_dx = (int32_t)primary->x - (int32_t)st->two_start_x;
            int32_t total_dy = (int32_t)primary->y - (int32_t)st->two_start_y;
            if (total_dx < 0) total_dx = -total_dx;
            if (total_dy < 0) total_dy = -total_dy;
            if (total_dx > KBD_TP_2F_TAP_MAX_MOVE || total_dy > KBD_TP_2F_TAP_MAX_MOVE) {
                st->two_finger_moved = 1u;
            }
            // Two-finger vertical & horizontal drag -> scroll wheel + AC Pan.
            out->wheel = kbd_clamp_s8(-dy / 4);
            out->hwheel = kbd_clamp_s8(dx / 4);
            if (out->wheel || out->hwheel) emit = 1;
        }
    } else if (tp->count == 2u) {
        st->two_finger_down = 1u;
        st->two_finger_moved = 0u;
        st->two_start_x = primary->x;
        st->two_start_y = primary->y;
    } else {
        st->two_finger_down = 0u;
        st->two_finger_moved = 0u;
    }
    st->tracking = 1;
    st->prev_count = tp->count;
    st->prev_x = primary->x;
    st->prev_y = primary->y;
    st->prev_buttons = tp->buttons;
    return emit;
}

// Hall-sensor cover gating (unixnu.com/porting/input §6, SensorsSleepBoard.h):
// GPIO 110 (hall_n / lid) and GPIO 121 (hall_s / folio) are active-low; 0 = closed/folded, 1 = open.
static inline int kbd_cover_enabled(uint32_t hall_n_level, uint32_t hall_s_level) {
    return (hall_n_level != 0u && hall_s_level != 0u) ? 1 : 0;
}

// Report ID 2: Keyboard Power (Usage Page 0x07, Usage 0x66) Input/Feature report for KeyboardEnabled.
struct __attribute__((packed)) kbd_hid_power_report {
    uint8_t report_id;  // 2
    uint8_t power;      // bit 0: 1 = cover open/enabled, 0 = cover folded/closed (show on-screen keyboard)
};

// Report ID 3: Consumer Control (Usage Page 0x0C, Usage 0x01) 16-bit usage report for media keys.
struct __attribute__((packed)) kbd_hid_consumer_report {
    uint8_t  report_id; // 3
    uint16_t usage;
};

// Report ID 5: HID Touch Pad (0x0D/0x05) + Finger (0x0D/0x22) report for iPadOS SmartCoverServiceFilter
// (unixnu.com/porting/input §6: physical extents in cm unit 0x11; invalid/palm contacts MUST be sent as lifted).
#define KBD_HID_TP_TIP_SWITCH       (1u << 0)       // Usage 0x42 Tip Switch
#define KBD_HID_TP_CONFIDENCE       (1u << 1)       // Usage 0x47 Confidence (Touch Valid)

struct __attribute__((packed)) kbd_hid_tp_finger {
    uint8_t  flags;      // bit 0 = Tip Switch, bit 1 = Confidence (Touch Valid), bits 2..7 = 0
    uint8_t  contact_id;
    uint16_t x;
    uint16_t y;
};

struct __attribute__((packed)) kbd_hid_touchpad_report {
    uint8_t report_id;                              // 5
    struct kbd_hid_tp_finger fingers[KBD_NANOSIC_TP_SLOTS];
    uint8_t  contact_count;
    uint16_t scan_time;                             // 100 us ticks (mod 65536)
    uint8_t  buttons;                               // bit 0 = Left Click, bit 1 = Right Click
};

// Convert a parsed Nanosic touchpad frame into an iPadOS/HID Touch Pad report.
// Enforces unixnu.com/porting/input §6 backboardd safety: any contact with invalid/zero finger_id
// is emitted as lifted (tip=0, confidence=0) and never with tip=1 & confidence=0.
static inline void kbd_tp_to_hid_touchpad(const struct kbd_touchpad_frame *tp, uint16_t scan_time,
                                          struct kbd_hid_touchpad_report *out) {
    if (!out) return;
    __builtin_memset(out, 0, sizeof *out);
    out->report_id = 5u;
    out->scan_time = scan_time;
    if (!tp) return;

    uint8_t valid_count = 0u;
    for (unsigned i = 0; i < KBD_NANOSIC_TP_SLOTS; ++i) {
        const struct kbd_tp_contact *c = &tp->slots[i];
        if (!c->active || c->finger_id == 0u) {
            // Invalid/palm or inactive contact MUST be sent as lifted (flags = 0).
            out->fingers[i].flags = 0u;
            out->fingers[i].contact_id = c->finger_id;
            continue;
        }
        uint16_t x = c->x > KBD_NANOSIC_TP_MAX_X ? KBD_NANOSIC_TP_MAX_X : c->x;
        uint16_t y = c->y > KBD_NANOSIC_TP_MAX_Y ? KBD_NANOSIC_TP_MAX_Y : c->y;
        out->fingers[i].flags = (uint8_t)(KBD_HID_TP_TIP_SWITCH | KBD_HID_TP_CONFIDENCE);
        out->fingers[i].contact_id = c->finger_id;
        out->fingers[i].x = x;
        out->fingers[i].y = y;
        ++valid_count;
    }
    out->contact_count = valid_count;
    out->buttons = (uint8_t)(tp->buttons & 0x03u);
}

// Stage definitions for `pipa-kbd=<stage>` (1..4).
enum kbd_stage {
    KBD_STAGE_OFF = 0,
    KBD_STAGE_SNAPSHOT = 1,         // Read-only GCC/TLMM/Hall snapshot
    KBD_STAGE_POWER_BUS = 2,        // RPMh ldoc4/ldoc10 + GCC wrap0/s2 + TLMM + Nanosic reset/wakeup + GENI I2C init
    KBD_STAGE_IDENTIFY = 3,         // Issue 66B read-version cmd at 0x4c and read 68B response
    KBD_STAGE_ACTIVE = 4            // Poll GPIO 100 IRQ + 75 ms TP lift timer -> publish IOHID / ShengHidInput reports
};

// Default ON at stage 4 (0 bytes in kernel_args) with explicit `pipa-kbd=0` kill-switch; clamped to 0..4.
static inline uint32_t kbd_default_stage(int has_explicit, uint32_t explicit_stage) {
    uint32_t stage = has_explicit ? explicit_stage : (uint32_t)KBD_STAGE_ACTIVE;
    if (stage > (uint32_t)KBD_STAGE_ACTIVE) stage = (uint32_t)KBD_STAGE_ACTIVE;
    return stage;
}

#ifdef __cplusplus
}
#endif
#endif // PIPA_KEYBOARD_BOARD_H
