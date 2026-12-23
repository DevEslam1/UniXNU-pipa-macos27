// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel interface for Xiaomi Pad 6 (pipa, SM8250) Official Magnetic Keyboard (nanosic,803 on i2c2 @ 0x4c).
// Boot argument: `pipa-kbd=<stage>` (1..4):
//   1  read-only GCC/TLMM/Hall snapshot
//   2  RPMh ldoc4/ldoc10 + GCC wrap0/s2 clocks + TLMM pinmux + Nanosic reset/wakeup + GENI I2C init
//   3  Nanosic 803 read-version probe over i2c2@0x4c (66B cmd -> 68B rsp)
//   4  live keyboard + 3-finger touchpad HID reporting (IOHIDDevice + optional ShengHidInput sink)
#ifndef PIPA_KEYBOARD_H
#define PIPA_KEYBOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Diagnostic telemetry rows for BootRamoops.c / kernel log.
extern char native_kbd_rows[4][120];
extern volatile uint32_t native_kbd_stage_req;
extern volatile uint32_t native_kbd_stage_done;
extern volatile int native_kbd_error;
extern volatile uint32_t native_kbd_packets;
extern volatile uint32_t native_kbd_key_reports;
extern volatile uint32_t native_kbd_tp_reports;
extern volatile uint32_t native_kbd_status_wakes;

// Entry point invoked from board late boot when `pipa-kbd=<1..4>` is present.
void pipa_keyboard_probe(void);

// Optional sink callback (mirrors native_buttons_set_sink in Buttons.c) delivering standard 9-byte HID boot keyboard
// reports (Report ID 1) and 5-byte relative pointer/scroll reports (Report ID 4).
typedef void (*pipa_kbd_report_sink_fn)(void *ctx, const uint8_t *report, size_t len);
void native_keyboard_set_sink(pipa_kbd_report_sink_fn sink, void *ctx);

// Update keyboard Caps Lock LED over i2c2@0x4c (no-op unless Stage >= 3 completed).
int pipa_keyboard_set_caps_led(int enable);

// Shared TLMM summary IRQ (INTID 240) fan-out hook invoked by TouchProbe when sharing the interrupt line.
// Returns 1 if a Nanosic IRQ or status-line edge was latched and cleared, 0 otherwise.
int pipa_kbd_on_tlmm_irq(void);

// Suspend/resume power hook matching Linux patch 0240 (keeps regulators powered across suspend).
int pipa_kbd_set_power(int on);

#ifdef __cplusplus
}
#endif
#endif // PIPA_KEYBOARD_H
