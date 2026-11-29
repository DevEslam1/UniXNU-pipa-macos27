// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and diagnostic exports for Xiaomi Pad 6 (pipa, SM8250) TSENS + EPSS thermal governor.
// Controlled by boot argument `pipa-thermal=<mode>`:
//   0 = disabled
//   1 = read-only TSENS0/TSENS1 + EPSS/LMh telemetry monitor (default)
//   2 = active hysteresis-protected EPSS frequency capping (prevents overheating when pipa-cpufreq=1 is set)
#ifndef PIPA_THERMAL_H
#define PIPA_THERMAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; started from LegacyDisplayProbe.cpp late probe).
void pipa_thermal_probe(void);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_thermal_row[160];
extern volatile int32_t native_thermal_stats[16];
extern volatile int native_thermal_error;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_THERMAL_H
