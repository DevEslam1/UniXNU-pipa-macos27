// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point, decoupled Audio/USB-Host interop API, and diagnostic exports for
// Xiaomi Pad 6 (pipa, SM8250) USB-C Role Switch (PM8150B Type-C/PD) + FSA4480 Orientation/Audio Mux.
// Boot argument: `pipa-usbc=<0..4>` (0 = off, 1 = read-only snapshot, 2 = I2C15 + FSA4480 probe,
// 3 = FSA4480 init + CC sync, 4 = PD PHY enable + live role/orientation/audio-accessory monitor).
#ifndef PIPA_USBC_H
#define PIPA_USBC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; started from LegacyDisplayProbe.cpp late probe).
void pipa_usbc_probe(void);

// Clean decoupled interop for PipaWcd9380 (analog USB-C headset) & PipaUsbHost:
// Returns 0 on success, negative error if FSA4480 is not initialized.
int pipa_usbc_set_audio_accessory(int enable);
int pipa_usbc_set_dp_altmode(int enable);
// Returns current CC orientation (0 = none, 1 = CC1 normal, 2 = CC2 reverse).
int pipa_usbc_get_orientation(void);
// Returns current Type-C data role (0 = none, 1 = host/DFP, 2 = device/UFP, 3 = audio accessory).
int pipa_usbc_get_role(void);
// 0209: Recheck CC and VBUS state after resume (PM8150B Type-C IRQs are not s2idle wakeups).
int pipa_usbc_recheck_port(void);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_usbc_row[160];
extern volatile uint32_t native_usbc_stats[16];
extern volatile int native_usbc_error;
extern volatile uint32_t native_usbc_stage_done;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_USBC_H
