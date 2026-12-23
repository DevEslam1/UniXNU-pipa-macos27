// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "RtcPowerBoard.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    uint8_t raw[4] = {};
    rtcp_encode_u32_le(1797792000u, raw);
    assert(rtcp_decode_u32_le(raw) == 1797792000u);
    assert(rtcp_epoch_plausible(1797792000u) == 1);
    assert(rtcp_epoch_plausible(1000u) == 0);
    assert(rtcp_epoch_plausible(0xFFFFFFFFu) == 0);
    assert(rtcp_effective_epoch(1000u, 1797791000u) == 1797792000u);
    assert(rtcp_effective_epoch(1797792000u, 0u) == 1797792000u);
    assert(rtcp_effective_epoch(1797792000u, 0xDEADBEEFu) == 1797792000u);

    assert(rtcp_stable_read_match(1797792000u, 1797792000u) == 1);
    assert(rtcp_stable_read_match(1797792000u, 1797792001u) == 1);
    assert(rtcp_stable_read_match(1797792000u, 1797792005u) == 0);
    assert(rtcp_stable_read_match(1797792001u, 1797792000u) == 0);

    assert(rtcp_select_halt_fn(RTCP_XNU_HALT_CPU, 1) == RTCP_PSCI_SYSTEM_OFF);
    assert(rtcp_select_halt_fn(RTCP_XNU_UPS_HALT_CPU, 0) == RTCP_PSCI_SYSTEM_OFF);
    assert(rtcp_select_halt_fn(RTCP_XNU_RESTART_CPU, 0) == RTCP_PSCI_SYSTEM_RESET);
    assert(rtcp_select_halt_fn(RTCP_XNU_RESTART_CPU, 1) == RTCP_PSCI_SYSTEM_RESET2_64);
    assert(rtcp_select_halt_fn(RTCP_XNU_PANIC_RESTART_CPU, 1) == RTCP_PSCI_SYSTEM_RESET2_64);
    assert(rtcp_select_halt_fn(99u, 1) == 0u);

    // Default-ON (0 bytes in kernel_args) with explicit pipa-rtcpower=0 kill-switch.
    assert(rtcp_default_enabled(0, 0u) == 1);
    assert(rtcp_default_enabled(1, 0u) == 0);
    assert(rtcp_default_enabled(1, 1u) == 1);

    // SDAM2 rtc_offset@bc (PPID 0x00B1) encode/decode/compute/validate round-trip.
    assert(RTCP_PM8150_SDAM2_PPID == 0x00B1u && RTCP_SDAM2_RTC_OFFSET_REG == 0xBCu);
    assert(RTCP_PM8150_RTC_ALARM_PPID == 0x0061u && RTCP_RTC_ALARM_DATA0 == 0x40u && RTCP_RTC_ALARM_CTRL == 0x46u);
    uint32_t off = 0u;
    assert(rtcp_compute_sdam2_offset(1000u, 1797792000u, &off) == 0);
    assert(off == 1797791000u);
    assert(rtcp_validate_sdam2_write(1000u, off) == 1);
    assert(rtcp_effective_epoch(1000u, off) == 1797792000u);
    // Clearing offset to 0 is always valid.
    assert(rtcp_validate_sdam2_write(1000u, 0u) == 1);
    // Out-of-bounds offset and desired epoch rejected.
    assert(rtcp_validate_sdam2_write(1000u, 100u) == 0);
    assert(rtcp_compute_sdam2_offset(1000u, 12345u, &off) == -1);
    assert(rtcp_compute_sdam2_offset(1000u, 1797792000u, NULL) == -1);

    // Wrap-safe offset round-trip when raw hardware RTC is ahead of desired epoch.
    assert(rtcp_compute_sdam2_offset(2000000000u, 1797792000u, &off) == 0);
    assert(rtcp_validate_sdam2_write(2000000000u, off) == 1);
    assert(rtcp_effective_epoch(2000000000u, off) == 1797792000u);

    puts("PASS: RtcPowerTests (default-ON/kill-switch, SDAM2 offset round-trip, RTC_ALARM, PSCI reset/off)");
    return 0;
}
