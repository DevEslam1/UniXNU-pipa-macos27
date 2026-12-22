// SPDX-License-Identifier: BSD-2-Clause-Patent
// Unit tests for PipaIoSurfaceTable (zero-copy 0x7e lookup, 64B-pitch shadow planner, seed cache-clean).
#include "PipaIoSurfaceTable.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    pipa_iosurface_table_t tbl;
    pipa_iosurface_table_init(&tbl);

    /* 1. Contiguous 64B-pitch 1800x2880 BGRA surface (pipa native panel) -> zero-copy (needs_shadow == 0). */
    uint32_t pitch_native = 1800u * 4u; /* 7200 bytes = 112.5 * 64 -> NOT 64B aligned! */
    assert(pipa_iosurface_table_register(&tbl, 42u, 0x9c000000ULL, (uint64_t)pitch_native * 2880ULL,
                                         1800u, 2880u, pitch_native, PIPA_FOURCC_BGRA, 1u, 1u, NULL) == 0);
    pipa_iosurface_entry_t e;
    assert(pipa_iosurface_table_lookup(&tbl, 42u, &e) == 0);
    pipa_iosurface_shadow_plan_t plan;
    assert(pipa_iosurface_plan_shadow(&e, &plan) == 0);
    assert(plan.needs_shadow == 1u);
    assert(plan.gpu_pitch == 7232u); /* rounded up to 64B boundary for Adreno 650 TPL1/RB */
    assert((plan.gpu_size % 4096ULL) == 0ULL);

    /* 2. Already 64B-aligned contiguous RGhA surface (1024x1024, pitch 8192) -> pure zero-copy! */
    assert(pipa_iosurface_table_register(&tbl, 99u, 0xa0000000ULL, 8192ULL * 1024ULL,
                                         1024u, 1024u, 8192u, PIPA_FOURCC_RGHA, 5u, 1u, NULL) == 0);
    assert(pipa_iosurface_table_lookup(&tbl, 99u, &e) == 0);
    assert(pipa_iosurface_plan_shadow(&e, &plan) == 0);
    assert(plan.needs_shadow == 0u);
    assert(plan.bpp_bytes == 8u);

    /* 3. Seed-tracked cache clean skips redundant flush when seed unchanged. */
    assert(pipa_iosurface_needs_cache_clean(&tbl, 99u, 5u) == 1);
    pipa_iosurface_mark_cleaned(&tbl, 99u, 5u);
    assert(pipa_iosurface_needs_cache_clean(&tbl, 99u, 5u) == 0);
    assert(tbl.cache_cleans_skipped == 1u);
    assert(pipa_iosurface_needs_cache_clean(&tbl, 99u, 6u) == 1);

    /* 4. Unregister returns -ENOENT on subsequent lookup. */
    assert(pipa_iosurface_table_unregister(&tbl, 99u) == 0);
    assert(pipa_iosurface_table_lookup(&tbl, 99u, &e) == -2);

    /* 5. Both XR10 FourCCs (w30r and b3a8) map to 4 bpp consistently with Dpu6BackendBoard.h. */
    assert(pipa_iosurface_fourcc_bpp(PIPA_FOURCC_XR10) == 4u);
    assert(pipa_iosurface_fourcc_bpp(PIPA_FOURCC_XR10_B3A8) == 4u);

    printf("PASS: PipaIoSurfaceTable (0x7e zero-copy lookup, 64B-pitch shadow planner, seed cache-clean)\n");
    return 0;
}
