// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and diagnostic telemetry exports for Xiaomi Pad 6 (pipa, SM8250)
// USB-C DisplayPort Alt Mode (`PipaDisplayPort` — MDSS DP @ 0x0ae90000 + QMP v4 Combo PHY @ 0x088e8000).
// Boot arguments:
//   pipa-dp=<0..4>         0 = disabled (default);
//                          1 = SError-proof read-only GCC/DISPCC/orientation/PS5169 snapshot;
//                          2 = enable DP clocks + QMP v4 DP PHY AUX + FSA4480 DP Alt Mode + HPD;
//                          3 = DPCD capability & 128-byte EDID Block 0 read over AUX;
//                          4 = DP 1.4 Link Training (CR+EQ) + Mainlink MSA + `PipaDisplayPort` IOService.
//   pipa-dp-orient=<1|2>   Optional CC1/CC2 orientation override when PipaUsbC is inactive.
#ifndef PIPA_DISPLAYPORT_H
#define PIPA_DISPLAYPORT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; started from LegacyDisplayProbe.cpp late probe).
void pipa_dp_probe(void);

// Returns 1 if external DP sink is trained & active, 0 otherwise.
int pipa_dp_is_link_trained(void);

// Type-C HPD hook enforcing 0197 (mux-before-HPD) and 0198 (defer while mux not ready).
// Returns 0 if applied, 1 if deferred pending mux readiness, <0 on invalid state.
int pipa_dp_on_typec_hpd(int high, int mux_ready);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_dp_row[160];
extern volatile uint32_t native_dp_stats[16];
extern volatile int native_dp_error;
extern volatile uint32_t native_dp_stage_done;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DISPLAYPORT_H
