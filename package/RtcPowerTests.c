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

    puts("PASS: RtcPowerTests");
    return 0;
}
