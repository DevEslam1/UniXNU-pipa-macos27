// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 board constants and helpers for Qualcomm PM8150 SPMI RTC + PSCI 1.0 clean shutdown/reboot
// on Xiaomi Pad 6 (pipa, SM8250-AC); host-tested by RtcPowerTests.c.
//
// Hardware references:
//   - SM8250 SPMI PMIC Arbiter v5 (`spmi@c440000`, matching NativeBattery.cpp / sm8250.dtsi):
//       CORE   0x0C440000, CHNLS 0x0C600000, OBSRVR 0x0E600000, CNFG 0x0C40A000
//   - PM8150 (SPMI USID 0) RTC_RW peripheral: PPID 0x0060 (base 0x6000)
//       RTC_WRITE_DATA0..3: 0x40..0x43, RTC_CTRL: 0x46 (bit 7 = RTC_EN), RTC_READ_DATA0..3: 0x48..0x4B
//       (verified from Linux mainline drivers/rtc/rtc-pm8xxx.c `pm8941_rtc_regs`)
//   - ARM PSCI 1.0 SMC64/SMC32 (`arm,psci-1.0`, method `smc` in sm8250.dtsi):
//       PSCI_VERSION       0x84000000
//       PSCI_SYSTEM_OFF    0x84000008
//       PSCI_SYSTEM_RESET  0x84000009
//       PSCI_FEATURES      0x8400000A
//       PSCI_SYSTEM_RESET2 0xC4000012 (SMC64 architectural reset2)
#ifndef PIPA_RTC_POWER_BOARD_H
#define PIPA_RTC_POWER_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// SM8250 SPMI PMIC Arbiter v5 MMIO regions.
#define RTCP_SPMI_CORE              0x0C440000ULL
#define RTCP_SPMI_CHNLS             0x0C600000ULL
#define RTCP_SPMI_OBSRVR            0x0E600000ULL
#define RTCP_SPMI_CNFG              0x0C40A000ULL
#define RTCP_SPMI_APID_MAP          0x900u
#define RTCP_SPMI_CNFG_OWNER        0x700u
#define RTCP_SPMI_MAX_APIDS         512u
#define RTCP_SPMI_OBS_STRIDE        0x80ULL
#define RTCP_SPMI_CHNL_STRIDE       0x10000ULL
#define RTCP_SPMI_CMD               0x00u
#define RTCP_SPMI_STATUS            0x08u
#define RTCP_SPMI_WDATA0            0x10u
#define RTCP_SPMI_RDATA0            0x18u

// PM8150 (USID 0) RTC_RW peripheral registers.
#define RTCP_PM8150_RTC_PPID        0x0060u  // (USID 0 << 8) | 0x60
#define RTCP_RTC_WRITE_DATA0        0x40u
#define RTCP_RTC_CTRL               0x46u
#define RTCP_RTC_CTRL_ENABLE        0x80u
#define RTCP_RTC_READ_DATA0         0x48u

// PM8150 (USID 0) SDAM2 NVMEM cell `rtc_offset@bc` (4 bytes LE; linux-pipa-patches 0205).
#define RTCP_PM8150_SDAM2_PPID      0x00B1u  // (USID 0 << 8) | 0xB1
#define RTCP_SDAM2_RTC_OFFSET_REG   0xBCu

// PM8150 (USID 0) RTC_ALARM peripheral (pm8941_rtc_regs in Linux drivers/rtc/rtc-pm8xxx.c).
// Adjacent to RTC_RW (0x6000) at 0x6100.
#define RTCP_PM8150_RTC_ALARM_PPID  0x0061u  // (USID 0 << 8) | 0x61
#define RTCP_RTC_ALARM_DATA0        0x40u    // ALARM_RW_DATA0..3 (4 bytes LE)
#define RTCP_RTC_ALARM_CTRL         0x46u    // ALARM_CTRL1 (bit 7 = ALARM_EN)
#define RTCP_RTC_ALARM_CTRL_ENABLE  0x80u

// Plausible Unix epoch window: 2020-01-01T00:00:00Z .. 2100-01-01T00:00:00Z.
#define RTCP_EPOCH_MIN_SEC          1577836800u
#define RTCP_EPOCH_MAX_SEC          4102444800u

// ARM PSCI 1.0 SMC function IDs.
#define RTCP_PSCI_VERSION           0x84000000u
#define RTCP_PSCI_SYSTEM_OFF        0x84000008u
#define RTCP_PSCI_SYSTEM_RESET      0x84000009u
#define RTCP_PSCI_FEATURES          0x8400000Au
#define RTCP_PSCI_SYSTEM_RESET2_64  0xC4000012u

// XNU PE_halt_restart action codes (pexpert/pexpert.h).
#define RTCP_XNU_HALT_CPU           0u  // kPEHaltCPU
#define RTCP_XNU_RESTART_CPU        1u  // kPERestartCPU
#define RTCP_XNU_PANIC_RESTART_CPU  4u  // kPEPanicRestartCPU
#define RTCP_XNU_UPS_HALT_CPU       5u  // kPEUPSDelayHaltCPU

// Default ON (0 bytes in kernel_args) with explicit `pipa-rtcpower=0` kill-switch.
static inline int rtcp_default_enabled(int has_explicit, unsigned explicit_val) {
    return has_explicit ? (explicit_val != 0u) : 1;
}

static inline uint32_t rtcp_decode_u32_le(const uint8_t b[4]) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static inline void rtcp_encode_u32_le(uint32_t v, uint8_t out[4]) {
    out[0] = (uint8_t)(v & 0xFFu);
    out[1] = (uint8_t)((v >> 8) & 0xFFu);
    out[2] = (uint8_t)((v >> 16) & 0xFFu);
    out[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline int rtcp_epoch_plausible(uint32_t sec) {
    return (sec >= RTCP_EPOCH_MIN_SEC && sec <= RTCP_EPOCH_MAX_SEC) ? 1 : 0;
}

// Combine hardware RTC counter with PM8150 SDAM2 rtc_offset@bc when plausible.
static inline uint32_t rtcp_effective_epoch(uint32_t raw_rtc, uint32_t sdam_offset) {
    if (sdam_offset != 0u) {
        uint32_t adj = raw_rtc + sdam_offset;
        if (rtcp_epoch_plausible(adj)) return adj;
    }
    return raw_rtc;
}

// Validate a candidate SDAM2 rtc_offset@bc write against the raw hardware RTC counter.
// Offset 0 clears the offset; non-zero offsets must produce a plausible Unix epoch.
static inline int rtcp_validate_sdam2_write(uint32_t raw_rtc, uint32_t offset) {
    if (offset == 0u) return 1;
    return rtcp_epoch_plausible(raw_rtc + offset);
}

// Compute the SDAM2 rtc_offset@bc value needed to represent `desired_epoch` given `raw_rtc`.
// Returns 0 on success, -1 if `desired_epoch` is outside the plausible epoch window or `out_offset` is NULL.
static inline int rtcp_compute_sdam2_offset(uint32_t raw_rtc, uint32_t desired_epoch, uint32_t *out_offset) {
    if (!out_offset || !rtcp_epoch_plausible(desired_epoch)) return -1;
    *out_offset = desired_epoch - raw_rtc;  // modulo 2^32 matches rtcp_effective_epoch()
    return 0;
}

// Glitch-free 32-bit RTC read guard: two consecutive reads must agree (or differ by at most 1s).
static inline int rtcp_stable_read_match(uint32_t first, uint32_t second) {
    if (first == second) return 1;
    if (second > first && (second - first) <= 1u) return 1;
    return 0;
}

// Map XNU PE_halt_restart type to PSCI SMC function ID (0 = unhandled / defer to default).
static inline uint32_t rtcp_select_halt_fn(unsigned halt_type, int has_reset2) {
    switch (halt_type) {
        case RTCP_XNU_HALT_CPU:
        case RTCP_XNU_UPS_HALT_CPU:
            return RTCP_PSCI_SYSTEM_OFF;
        case RTCP_XNU_RESTART_CPU:
        case RTCP_XNU_PANIC_RESTART_CPU:
            return has_reset2 ? RTCP_PSCI_SYSTEM_RESET2_64 : RTCP_PSCI_SYSTEM_RESET;
        default:
            return 0u;
    }
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_RTC_POWER_BOARD_H
