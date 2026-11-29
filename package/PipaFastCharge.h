// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and diagnostic exports for Xiaomi Pad 6 (pipa, SM8250) 33W Fast Charging
// (TI BQ25970 / SC8551 / NU2105 2:1 switched-capacitor charge pump on i2c16 @ 0x66).
// Boot argument: `pipa-fastcharge=<0..4>`:
//   0 = disabled (default)
//   1 = read-only snapshot of GCC wrap2/s2 clocks & TLMM 48/49/68 pins
//   2 = enable i2c16 @ 400 kHz, probe 0x66, read REG_13 vendor ID + status/faults
//   3 = program pipa.dts safety thresholds + 30s watchdog + continuous ADC telemetry (CHG_EN=0)
//   4 = active safety-gated 2:1 charge-pump control loop (enables CHG_EN=1 only inside verified PPS window)
#ifndef PIPA_FASTCHARGE_H
#define PIPA_FASTCHARGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void pipa_fastcharge_probe(void);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_fastcharge_row[160];
extern volatile int32_t native_fastcharge_stats[16];
extern volatile int native_fastcharge_error;
extern volatile uint32_t native_fastcharge_stage_done;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_FASTCHARGE_H
