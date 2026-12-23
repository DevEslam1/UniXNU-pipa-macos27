// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11 host tests for package/ExtraDriversPolicy.h (`pipa-extra=<0|1|2>`).
#include "ExtraDriversPolicy.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond) do {     if (!(cond)) {         fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         exit(1);     } } while (0)

int main(void) {
    // 1. Default (pipa-extra=0, no explicit arg): every opt-in driver stays disabled (0).
    for (int d = 0; d < PIPA_EXTRA_COUNT; ++d) {
        CHECK(pipa_extra_resolve_stage((enum pipa_extra_driver)d, 0, 0u, 0u) == 0u);
    }

    // 2. Safe bring-up (pipa-extra=1): each driver activates at its hardware-safe stage.
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SENSORS,     0, 0u, 1u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SLEEP,       0, 0u, 1u) == 2u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_FASTCHARGE,  0, 0u, 1u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_PEN,         0, 0u, 1u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_DISPLAYPORT, 0, 0u, 1u) == 0u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_VENUS,       0, 0u, 1u) == 1u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_CAMERA,      0, 0u, 1u) == 0u);

    // 3. Full bring-up (pipa-extra=2): every driver promotes to its max stage.
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SENSORS,     0, 0u, 2u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SLEEP,       0, 0u, 2u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_FASTCHARGE,  0, 0u, 2u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_PEN,         0, 0u, 2u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_DISPLAYPORT, 0, 0u, 2u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_VENUS,       0, 0u, 2u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_CAMERA,      0, 0u, 2u) == 4u);

    // 4. Explicit per-driver override ALWAYS wins (including =0 kill-switch under pipa-extra=1/2).
    for (int d = 0; d < PIPA_EXTRA_COUNT; ++d) {
        CHECK(pipa_extra_resolve_stage((enum pipa_extra_driver)d, 1, 0u, 1u) == 0u);
        CHECK(pipa_extra_resolve_stage((enum pipa_extra_driver)d, 1, 0u, 2u) == 0u);
    }
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_FASTCHARGE, 1, 4u, 1u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_VENUS,      1, 3u, 0u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SLEEP,      1, 3u, 1u) == 3u);

    // 5. Out-of-range clamping and invalid driver enum safety.
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_SENSORS, 1, 99u, 0u) == 3u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_CAMERA,  1, 99u, 0u) == 4u);
    CHECK(pipa_extra_resolve_stage(PIPA_EXTRA_COUNT,   1,  4u, 2u) == 0u);

    puts("PASS: pipa extra drivers policy (pipa-extra=0/1/2 safe stages, explicit overrides, clamping)");
    return 0;
}
