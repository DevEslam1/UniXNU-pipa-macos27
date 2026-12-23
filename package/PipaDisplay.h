// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point, refresh-rate switch API, and diagnostic telemetry exports for
// Xiaomi Pad 6 (pipa, SM8250) Native MDSS/DPU + Dual-DSI NT36532 Display (`PipaDisplay`).
// Boot arguments:
//   pipa-display=<0..4>     0 = disabled (default);
//                           1 = SError-proof read-only GCC/DISPCC/GDSC/TLMM snapshot;
//                           2 = enable GCC/DISPCC/MDSS_GDSC + probe DPU SDE 6.0 & Dual-DSI IDs;
//                           3 = configure 7nm Dual-DSI PHYs, VESA DSC v1.1 PPS, and target Hz mode;
//                           4 = activate Dual-DSI video + INTF1/2 timing & publish `PipaDisplay` IOService.
//   pipa-display-hz=<hz>    60, 90, 120 (performance preset / default), or 144 Hz.
//   pipa-display-irq=<0|1>  0 = default (100 us INTF1 poll); 1 = opt-in GIC SPI 83 (INTID 115) VSync IRQ.
//   pipa-perf=<0|1>         0 = default; 1 = opt-in performance preset (selects 120 Hz if hz omitted).
#ifndef PIPA_DISPLAY_H
#define PIPA_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; started from LegacyDisplayProbe.cpp late probe).
void pipa_display_probe(void);

// Runtime DFPS refresh-rate switch (60 / 90 / 120 / 144 Hz); returns 0 on success.
int pipa_display_set_refresh_hz(uint32_t hz);

// Returns current active refresh rate in Hz (0 if not initialized).
uint32_t pipa_display_get_refresh_hz(void);

// Platform sleep/wake hook: 0 = backlight off + DCS 0x28/0x10; 1 = DCS 0x11/0x29 + backlight on.
void pipa_display_set_power(int on);

// Zero-copy scanout present: programs DPU SDE 6.0 SSPP VIG0/VIG1 source address & stride and
// triggers a CTL0 video-mode flush with no CPU copy-blit. `fb_pa` must be 16-byte aligned and
// < 4 GiB (either low physical address or 32-bit SMMU-translated IOVA). Returns 0 on success.
int pipa_display_present_phys(uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride);

// Wait for the next hardware VSync boundary (bounded by timeout_us); returns 0 on VSync or -ETIMEDOUT.
int pipa_display_wait_vsync(uint32_t timeout_us);

// Hardware DPU VBlank IRQ hooks consumed by GopFramebuffer (NativeLegacyDisplay.cpp, dpu-vblank=1).
int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx);
void sheng_dpu_vblank_arm(bool enable);
uint64_t sheng_dpu_vblank_last_abs(void);
void pipa_dpu_vblank_telemetry(uint32_t *irqs, uint32_t *arms, uint32_t *wanted,
                               uint32_t *reg, uint32_t *faulted,
                               uint32_t *last_unexp_st, uint64_t *last_abs);
void sheng_display_standby_notify(bool off);
void sheng_display_standby_wait_awake(void);
void native_dpu_set_scanout_slot(unsigned slot, uint64_t pa);
bool native_dpu_ubwc_ready(void);

// SM8250 apps_smmu CB4 direct-scanout page mapper and readiness state consumed by GopFramebuffer
// (NativeLegacyDisplay.cpp weak imports). Bit 31 of `native_ufs_dpu_state` is set only after CB4
// translation is live AND `NativeDpuBackendOps` for SM8250 DPU v6.0 is registered.
uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count);
extern volatile uint32_t native_ufs_dpu_state;

// Bounded wait for DPU v6.0 CB4 + backend registration before NativeLegacyDisplay::startDirect().
void pipa_display_wait_dpu6_ready(uint32_t timeout_ms);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_display_row[160];
extern volatile uint32_t native_display_stats[16];
extern volatile int native_display_error;
extern volatile uint32_t native_display_stage_done;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DISPLAY_H
