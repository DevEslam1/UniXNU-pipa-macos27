// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and diagnostic telemetry exports for the opt-in Direct Adreno 650
// Metal kernel user-client bridge (`PipaHakiosMetalBridge`) on Xiaomi Pad 6 (pipa, SM8250).
//
// Boot argument gating:
//   pipa-metal=turnip   Default: Mesa Turnip / AdrenoMetal remains active; this bridge stays inert.
//   pipa-metal=hakios   Opt-in: publishes `HakiosGPU` / `PipaHakiosMetal` IOService & IOUserClient
//                       handling selector 0x7e (IOSurface import), selector 0x7d (userptr import,
//                       plus 0x7b compat alias), selector 0x7f (zero-copy PipaDisplay scanout via
//                       weak-imported `pipa_display_present_phys()`), and msm DRM 0x09/0x40..0x4b.
#ifndef PIPA_HAKIOS_METAL_BRIDGE_H
#define PIPA_HAKIOS_METAL_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; opt-in behind `pipa-metal=hakios`).
void pipa_hakios_metal_probe(void);

// Returns 1 when `pipa-metal=hakios` is active, 0 when default `pipa-metal=turnip` is selected.
int pipa_hakios_metal_active(void);

// Diagnostic telemetry consumed by BootRamoops.c (weak_import).
extern char native_hakios_metal_row[160];
extern volatile uint32_t native_hakios_metal_stats[16];
extern volatile int native_hakios_metal_error;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_HAKIOS_METAL_BRIDGE_H
