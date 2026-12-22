// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and diagnostic exports for Xiaomi Pad 6 (pipa, SM8250) TSENS + EPSS thermal governor.
// Controlled by boot arguments:
//   pipa-thermal=<0|1|2>      0 = disabled
//                             1 = read-only TSENS0/TSENS1 + EPSS/LMh telemetry monitor (default)
//                             2 = active hysteresis-protected EPSS frequency capping
//   pipa-thermal-perf=<0|1>   0 = Balanced profile (default, strictly opt-in)
//                             1 = Turbo profile (full 3.19 GHz Prime / 2.42 GHz Gold < 75 C,
//                                 smooth multi-step ramp 75..92 C, hard safety clamp >= 95 C)
//   pipa-perf=<0|1>           0 = default; 1 = opt-in global perf preset (enables Turbo unless
//                                 pipa-thermal-perf=0 is explicitly set)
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
int32_t pipa_thermal_max_temp_mc(void);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_THERMAL_H
