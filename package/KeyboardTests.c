// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Xiaomi Pad 6 (pipa, SM8250) Official Magnetic Keyboard (nanosic,803 on i2c2 @ 0x4c).
// Build & run: cc -std=c11 -O2 -Wall -Wextra -Werror package/KeyboardTests.c -o /tmp/KeyboardTests && /tmp/KeyboardTests
#include "KeyboardBoard.h"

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
    // 1. Verify QUP0 SE2 (i2c2) addresses, SPI, SMMU SID, and GCC clock offsets (sm8250.dtsi + gcc-sm8250.c).
    CHECK(KBD_QUP_WRAPPER_BASE == 0x009c0000ULL && KBD_QUP_SMMU_SID == 0x5a3u);
    CHECK(KBD_SE_BASE == 0x00988000ULL && KBD_SE_GIC_SPI == 603u && KBD_SE_INTID == 635u);
    CHECK(KBD_I2C_ADDR == 0x4cu);
    CHECK(KBD_VOTE_WRAP0_S2 == (1u << 12) && KBD_HALT_S2 == 0x1726cu && KBD_S2_RCG == 0x17270u);
    CHECK(KBD_VOTE_ALL == ((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 12)));

    // 2. Verify TLMM tiles & physical CTL addresses against pinctrl-sm8250.c.
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_I2C_SDA) == 0x0f973000ULL); // GPIO 115 NORTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_I2C_SCL) == 0x0f974000ULL); // GPIO 116 NORTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_IRQ)     == 0x0f964000ULL); // GPIO 100 NORTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_HALL_N)  == 0x0f96e000ULL); // GPIO 110 NORTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_HALL_S)  == 0x0f979000ULL); // GPIO 121 NORTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_STATUS)  == 0x0f52e000ULL); // GPIO 46  SOUTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_VDD)     == 0x0f57f000ULL); // GPIO 127 SOUTH
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_RESET)   == 0x0f18d000ULL); // GPIO 141 WEST
    CHECK(kbd_tlmm_ctl_phys(KBD_GPIO_SLEEP)   == 0x0f19b000ULL); // GPIO 155 WEST
    CHECK(kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_QUP2, KBD_DRIVE_2MA, 0) == (1u << 2));
    CHECK(kbd_pin_cfg(KBD_PULL_DOWN, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 1) == (1u | (1u << 9)));

    // 3. Verify GENI I2C command word construction for addr 0x4c and 4x8-bit MSB-first FIFO packing.
    CHECK(kbd_geni_i2c_m_cmd(KBD_I2C_CMD_WRITE, KBD_I2C_ADDR, 1) == ((1u << 27) | (0x4cu << 9) | (1u << 2)));
    CHECK(kbd_geni_i2c_m_cmd(KBD_I2C_CMD_READ, KBD_I2C_ADDR, 0) == ((2u << 27) | (0x4cu << 9)));
    CHECK(KBD_GENI_PACKING_CFG0 == 0x0007f8feu && KBD_GENI_PACKING_CFG1 == 0x000ffefeu);

    // 4. Verify Nanosic 803 read-version & Caps Lock LED command packets + checksums (nanosic_803.c:169, 418-423).
    uint8_t cmd[KBD_NANOSIC_WRITE_LEN];
    kbd_build_version_cmd(cmd);
    CHECK(cmd[0] == 0x32u && cmd[2] == 0x4fu && cmd[3] == 0x30u && cmd[4] == 0x80u &&
          cmd[5] == 0x18u && cmd[6] == 0x01u && cmd[7] == 0x00u && cmd[8] == 0x18u && cmd[65] == 0x00u);

    kbd_build_caps_led_cmd(cmd, 1);
    // Checksum of bytes 2..8: 0x4e + 0x31 + 0x80 + 0x38 + 0x26 + 0x01 + 0x01 = 0x15f -> 0x5f
    CHECK(cmd[0] == 0x32u && cmd[8] == 0x01u && cmd[9] == 0x5fu);
    kbd_build_caps_led_cmd(cmd, 0);
    CHECK(cmd[8] == 0x00u && cmd[9] == 0x5eu);

    // 5. Verify malformed packet rejection (wrong sync byte or zero length byte).
    uint8_t pkt[KBD_NANOSIC_READ_LEN];
    memset(pkt, 0, sizeof pkt);
    struct kbd_parsed_packet ev;
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_MALFORMED);
    pkt[0] = 0x57u;
    pkt[2] = 0x00u;
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_MALFORMED);

    // 6. Verify Keyboard event decoding (0x05): Left Shift (0x02) + 'A' (0x04) + 'B' (0x05).
    memset(pkt, 0, sizeof pkt);
    pkt[0] = 0x57u; pkt[2] = 0x0au; pkt[3] = 0x05u;
    pkt[4] = 0x02u; // Left Shift
    pkt[6] = 0x04u; // HID 'a'
    pkt[7] = 0x05u; // HID 'b'
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_KEYBOARD);
    CHECK(ev.kbd.report_id == 1u && ev.kbd.modifiers == 0x02u && ev.kbd.reserved == 0u);
    CHECK(ev.kbd.keys[0] == 0x04u && ev.kbd.keys[1] == 0x05u && ev.kbd.keys[2] == 0u && ev.kbd.keys[5] == 0u);

    // 7. Verify 3-finger Touchpad decoding (0x19) + coordinate clamping + relative mouse/scroll conversion.
    memset(pkt, 0, sizeof pkt);
    pkt[0] = 0x57u; pkt[2] = 0x18u; pkt[3] = 0x19u;
    // Slot 0: finger_id=1, x=1000 (0x03e8), y=500 (0x01f4)
    pkt[6] = 1u; pkt[7] = 0xe8u; pkt[8] = 0x03u; pkt[9] = 0xf4u; pkt[10] = 0x01u;
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_TOUCHPAD);
    CHECK(ev.tp.count == 1u && ev.tp.slots[0].active && ev.tp.slots[0].x == 1000u && ev.tp.slots[0].y == 500u);

    struct kbd_tp_tracker tr;
    memset(&tr, 0, sizeof tr);
    struct kbd_hid_mouse_report mr;
    // First contact anchors position without jump.
    CHECK(kbd_tp_to_mouse(&tr, &ev.tp, &mr) == 0 && tr.tracking == 1);

    // Move by (+40, -20) -> dx = +10, dy = -5.
    pkt[7] = (uint8_t)(1040u & 0xffu); pkt[8] = (uint8_t)(1040u >> 8);
    pkt[9] = (uint8_t)(480u & 0xffu);  pkt[10] = (uint8_t)(480u >> 8);
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_TOUCHPAD);
    CHECK(kbd_tp_to_mouse(&tr, &ev.tp, &mr) == 1 && mr.report_id == 4u && mr.dx == 10 && mr.dy == -5 && mr.wheel == 0);

    // Two-finger vertical drag -> scroll wheel, plus out-of-range coordinate clamping to 2879x1799.
    pkt[12] = 2u; pkt[13] = 0xffu; pkt[14] = 0x1fu; pkt[15] = 0xffu; pkt[16] = 0x0fu; // clamps to 2879, 1799
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_TOUCHPAD);
    CHECK(ev.tp.count == 2u && ev.tp.slots[1].x == KBD_NANOSIC_TP_MAX_X && ev.tp.slots[1].y == KBD_NANOSIC_TP_MAX_Y);
    CHECK(kbd_tp_to_mouse(&tr, &ev.tp, &mr) == 0); // transition 1->2 fingers anchors without jump

    pkt[9] = (uint8_t)(416u & 0xffu); pkt[10] = (uint8_t)(416u >> 8); // dy = -64 -> /4 = -16 -> wheel = +4
    CHECK(kbd_parse_packet(pkt, sizeof pkt, &ev) == KBD_EVT_TOUCHPAD);
    CHECK(kbd_tp_to_mouse(&tr, &ev.tp, &mr) == 1 && mr.dx == 0 && mr.dy == 0 && mr.wheel == 4);

    puts("PASS: pipa magnetic keyboard (i2c2/QUP0-SE2, TLMM tiles, Nanosic 803 cmds, kbd/TP HID reports)");
        {
        // Verify pipa-mainline/linux c5a31c11 touchpad left-click in buf[4]
        uint8_t pkt[KBD_NANOSIC_READ_LEN];
        memset(pkt, 0, sizeof pkt);
        pkt[0] = KBD_NANOSIC_SYNC_BYTE;
        pkt[2] = 0x10u;
        pkt[3] = KBD_NANOSIC_TYPE_TOUCHPAD;
        pkt[4] = 0x01u;
        struct kbd_parsed_packet parsed;
        CHECK(kbd_parse_packet(pkt, sizeof pkt, &parsed) == KBD_EVT_TOUCHPAD);
        CHECK((parsed.tp.buttons & 0x01u) == 0x01u);
    }
    {
        // Verify unixnu.com/porting/input §6 compliance:
        // 1) Hall cover gating (both HIGH = open/enabled, either LOW = closed/folded).
        CHECK(kbd_cover_enabled(1u, 1u) == 1);
        CHECK(kbd_cover_enabled(0u, 1u) == 0);
        CHECK(kbd_cover_enabled(1u, 0u) == 0);
        CHECK(kbd_cover_enabled(0u, 0u) == 0);

        // 2) Packed report struct sizes match HID descriptor report lengths.
        CHECK(sizeof(struct kbd_hid_power_report) == 2u);
        CHECK(sizeof(struct kbd_hid_consumer_report) == 3u);
        CHECK(sizeof(struct kbd_hid_tp_finger) == 6u);
        CHECK(sizeof(struct kbd_hid_touchpad_report) == 23u);

        // 3) SmartCoverServiceFilter Touch Pad report + backboardd palm-lifted safety invariant:
        //    an active contact with finger_id == 0 (invalid/palm) MUST be emitted as lifted (flags == 0).
        struct kbd_touchpad_frame frame;
        memset(&frame, 0, sizeof frame);
        frame.slots[0].active = 1u; frame.slots[0].finger_id = 1u; frame.slots[0].x = 1200u; frame.slots[0].y = 800u;
        frame.slots[1].active = 1u; frame.slots[1].finger_id = 0u; frame.slots[1].x = 500u;  frame.slots[1].y = 500u; // invalid palm
        frame.slots[2].active = 1u; frame.slots[2].finger_id = 3u; frame.slots[2].x = 9999u; frame.slots[2].y = 9999u; // clamps
        frame.count = 3u;
        frame.buttons = 0x01u;

        struct kbd_hid_touchpad_report tr;
        kbd_tp_to_hid_touchpad(&frame, 0x1234u, &tr);
        CHECK(tr.report_id == 5u && tr.scan_time == 0x1234u && tr.buttons == 0x01u);
        CHECK(tr.contact_count == 2u); // invalid palm excluded
        CHECK(tr.fingers[0].flags == (KBD_HID_TP_TIP_SWITCH | KBD_HID_TP_CONFIDENCE));
        CHECK(tr.fingers[0].contact_id == 1u && tr.fingers[0].x == 1200u && tr.fingers[0].y == 800u);
        CHECK(tr.fingers[1].flags == 0u); // NEVER tip=1 with confidence=0
        CHECK(tr.fingers[2].flags == (KBD_HID_TP_TIP_SWITCH | KBD_HID_TP_CONFIDENCE));
        CHECK(tr.fingers[2].x == KBD_NANOSIC_TP_MAX_X && tr.fingers[2].y == KBD_NANOSIC_TP_MAX_Y);
    }
    {
        // Verify TLMM IRQ constants and patch 0240/0241 screen-state command checksum.
        CHECK(KBD_TLMM_SUMMARY_INTID == 240u && KBD_SLEEP_TIMEOUT_MS == 20000u);
        CHECK(kbd_tlmm_intr_cfg_rising() == 0x77u && kbd_tlmm_intr_cfg_both_edges() == 0x7fu);
        uint8_t sc[KBD_NANOSIC_WRITE_LEN];
        kbd_build_screen_state_cmd(sc, 1);
        // Checksum of bytes 2..8: 0x4e + 0x31 + 0x80 + 0x38 + 0x25 + 0x01 + 0x01 = 0x15e -> 0x5e
        CHECK(sc[0] == 0x32u && sc[6] == 0x25u && sc[8] == 0x01u && sc[9] == 0x5eu);
        kbd_build_screen_state_cmd(sc, 0);
        CHECK(sc[8] == 0x00u && sc[9] == 0x5du);
    }
    {
        // Verify default-ON (stage 4, 0 bytes in kernel_args), explicit pipa-kbd=0 kill-switch, and 0..4 clamping.
        CHECK(kbd_default_stage(0, 0u) == (uint32_t)KBD_STAGE_ACTIVE);
        CHECK(kbd_default_stage(1, 0u) == (uint32_t)KBD_STAGE_OFF);
        CHECK(kbd_default_stage(1, 1u) == (uint32_t)KBD_STAGE_SNAPSHOT);
        CHECK(kbd_default_stage(1, 2u) == (uint32_t)KBD_STAGE_POWER_BUS);
        CHECK(kbd_default_stage(1, 3u) == (uint32_t)KBD_STAGE_IDENTIFY);
        CHECK(kbd_default_stage(1, 4u) == (uint32_t)KBD_STAGE_ACTIVE);
        CHECK(kbd_default_stage(1, 99u) == (uint32_t)KBD_STAGE_ACTIVE);
    }
    {
        // Verify 2-finger horizontal scroll (hwheel) and 2-finger right-click tap (Report ID 4, 6 bytes).
        CHECK(sizeof(struct kbd_hid_mouse_report) == 6u);
        struct kbd_tp_tracker gtr;
        struct kbd_hid_mouse_report gmr;
        struct kbd_touchpad_frame f;
        memset(&gtr, 0, sizeof gtr);

        // 2-finger horizontal drag -> hwheel != 0, no right-click tap on lift.
        memset(&f, 0, sizeof f);
        f.count = 2u;
        f.slots[0].active = 1u; f.slots[0].finger_id = 1u; f.slots[0].x = 500u; f.slots[0].y = 500u;
        f.slots[1].active = 1u; f.slots[1].finger_id = 2u; f.slots[1].x = 700u; f.slots[1].y = 500u;
        CHECK(kbd_tp_to_mouse(&gtr, &f, &gmr) == 0);
        f.slots[0].x = 564u; f.slots[1].x = 764u; // dx = +64 -> /4 = +16 -> hwheel = +4
        CHECK(kbd_tp_to_mouse(&gtr, &f, &gmr) == 1 && gmr.hwheel == 4 && gmr.wheel == 0 && gmr.buttons == 0u);
        memset(&f, 0, sizeof f); // lift after drag -> MUST NOT trigger right-click tap
        CHECK(kbd_tp_to_mouse(&gtr, &f, &gmr) == 0);

        // 2-finger stationary tap -> emits synthesized right-click button bit 0x02 on lift.
        memset(&f, 0, sizeof f);
        f.count = 2u;
        f.slots[0].active = 1u; f.slots[0].finger_id = 1u; f.slots[0].x = 800u; f.slots[0].y = 600u;
        f.slots[1].active = 1u; f.slots[1].finger_id = 2u; f.slots[1].x = 950u; f.slots[1].y = 600u;
        CHECK(kbd_tp_to_mouse(&gtr, &f, &gmr) == 0);
        memset(&f, 0, sizeof f); // lift without moving -> right-click tap
        CHECK(kbd_tp_to_mouse(&gtr, &f, &gmr) == 1 && (gmr.buttons & 0x02u) == 0x02u);
    }
    return 0;
}
