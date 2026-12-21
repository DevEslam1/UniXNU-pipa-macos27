// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for SM8250 DPU v6.0 backend spec (`Dpu6BackendBoard.h`).
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "Dpu6BackendBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct mock_dpu6 {
    uint32_t offs[32];
    uint32_t vals[32];
    uint32_t count;
} mock_dpu6_t;

static void mock_wr32(void *ctx, uint32_t off, uint32_t val) {
    mock_dpu6_t *m = (mock_dpu6_t *)ctx;
    if (m->count < 32u) {
        m->offs[m->count] = off;
        m->vals[m->count] = val;
    }
    m->count++;
}

static void test_constants(void) {
    CHECK(DPU6_HW_VERSION_EXPECTED == 0x60000000u);
    CHECK(DPU6_CTL0_OFF == 0x01000u);
    CHECK(DPU6_CTL0_FLUSH == 0x01018u);
    CHECK(DPU6_VIG0_OFF == 0x04000u);
    CHECK(DPU6_VIG1_OFF == 0x06000u);
    CHECK(DPU6_SSPP_SRC0_ADDR == 0x014u);
    CHECK(DPU6_SSPP_SRC_YSTRIDE0 == 0x024u);
    CHECK(DPU6_INTF1_OFF == 0x6a800u);
    CHECK(DPU6_INTF2_OFF == 0x6b000u);
    CHECK(DPU6_BOOT_FB_PA == 0x9c000000u);
    CHECK(DPU6_BOOT_FB_STRIDE == 7200u);
    CHECK((DPU6_BACKEND_CAPS_UBWC4 & DPU6_CAP_UBWC_DIRECT) != 0ULL);
    CHECK((DPU6_BACKEND_CAPS_UBWC4 & DPU6_CAP_UBWC_COMPANION) != 0ULL);
    CHECK((DPU6_BACKEND_CAPS_UBWC4 & DPU6_CAP_FAST_FLIP) != 0ULL);
}

static void test_smmu_cb4_map(void) {
    dpu6_smmu_cb_cfg_t cfg = dpu6_default_cb4_cfg();
    CHECK(dpu6_smmu_cb_cfg_safe(&cfg) == 1);
    cfg.sid = 0x1c00u;  // SM8550 SID must be rejected
    CHECK(dpu6_smmu_cb_cfg_safe(&cfg) == 0);
    cfg = dpu6_default_cb4_cfg();
    cfg.stall_on_fault = 1u;
    CHECK(dpu6_smmu_cb_cfg_safe(&cfg) == 0);
    cfg = dpu6_default_cb4_cfg();
    cfg.tcr2_sep = 0u;
    CHECK(dpu6_smmu_cb_cfg_safe(&cfg) == 0);

    static uint64_t l1[4];
    static uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2];
    const uint64_t l2_phys[4] = { 0x100001000ULL, 0x100002000ULL, 0x100003000ULL, 0x100004000ULL };
    const uint64_t black_pa = 0x100200000ULL;
    const uint64_t slot_pa  = 0x100400000ULL;

    CHECK(dpu6_smmu_build_32bit_map(l1, l2, l2_phys, black_pa + 4096ULL, slot_pa) == -22);
    CHECK(dpu6_smmu_build_32bit_map(l1, l2, l2_phys, black_pa, slot_pa) == 0);
    CHECK(dpu6_smmu_validate_32bit_map(l1, l2, l2_phys, black_pa, slot_pa) == 0u);

    // Check translation across all 5 regions
    CHECK(dpu6_smmu_translate_32bit(l2, 0x00000000u) == black_pa);
    CHECK(dpu6_smmu_translate_32bit(l2, 0x7ff00123u) == black_pa + 0x100123ULL);
    CHECK(dpu6_smmu_translate_32bit(l2, DPU6_BOOT_FB_PA) == (uint64_t)DPU6_BOOT_FB_PA);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xb7400000u) == 0xb7400000ULL);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xb7800000u) == black_pa);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xc0000000u) == slot_pa);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xcfe00000u) == slot_pa);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xd0000000u) == 0xd0000000ULL);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xffe00000u) == 0xffe00000ULL);

    // Boundary block straddling 0xb7700000 must map to black, not identity
    CHECK(dpu6_smmu_classify_block(0xb7600000ULL) == DPU6_VA_CLASS_BLACK_GAP);
    CHECK(dpu6_smmu_translate_32bit(l2, 0xb7600000u) == black_pa);

    // Detect single corrupted descriptor
    l2[2][10] ^= 0x00200000ULL;
    CHECK(dpu6_smmu_validate_32bit_map(l1, l2, l2_phys, black_pa, slot_pa) == 1u);
}

static void test_ubwc4_validation(void) {
    dpu6_ubwc_info_t u;
    memset(&u, 0, sizeof(u));
    u.active = 1u;
    u.ubwc_version = 4u;
    u.highest_bank_bit = 16u;
    u.ubwc_swizzle = 6u;
    u.macrotile_mode = 1u;
    // 1800x2880: pixel_pitch = 7424 (256 B aligned: 29*256), flag_pitch = 128 (64 B aligned)
    // flags: 720 * 128 = 92160 B -> round up to 4 KiB = 94208 (0x17000)
    // pixels: 2880 * 7424 = 21381120 B
    u.pixel_pitch = 7424u;
    u.flag_pitch = 128u;
    u.pixel_offset = 0x17000u;
    u.total_bytes = u.pixel_offset + 2880u * 7424u;
    CHECK(dpu6_ubwc4_validate(&u, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 1);

    // Wrong alignment / A650 params must fail
    dpu6_ubwc_info_t bad = u;
    bad.pixel_offset += 256u;
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.pixel_pitch = 7200u;  // not 256 B aligned
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.flag_pitch = 96u;     // not 64 B aligned
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.highest_bank_bit = 15u;
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.ubwc_swizzle = 7u;
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.macrotile_mode = 0u;
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);

    bad = u;
    bad.total_bytes -= 4096u;
    CHECK(dpu6_ubwc4_validate(&bad, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT) == 0);
}

static void test_xr10_and_intf_format(void) {
    CHECK(dpu6_is_xr10_format(DPU6_FMT_XR10) == 1);
    CHECK(dpu6_is_xr10_format(DPU6_FMT_BGRA8) == 0);
    CHECK(dpu6_select_intf_panel_format(0) == 0x0000213fu);
    CHECK(dpu6_select_intf_panel_format(1) == 0x00002115u);

    uint64_t bytes = 7424ULL * 2880ULL;
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1800u, 2880u, 7424u, bytes) == 1);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 2u, 1800u, 2880u, 7424u, bytes) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1801u, 2880u, 7424u, bytes) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1800u, 2880u, 7424u, bytes - 8000ULL) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_BGRA8, 1u, 1800u, 2880u, 7424u, bytes) == 0);
}

static void test_clock_guard_and_present(void) {
    mock_dpu6_t m;
    memset(&m, 0, sizeof(m));
    dpu6_mmio_ops_t ops = { mock_wr32, &m };
    dpu6_guard_state_t g;
    memset(&g, 0, sizeof(g));

    // Unguarded: clocks_safe=0, mdss_mapped=0 -> zero writes!
    CHECK(dpu6_guarded_wr32(&g, &ops, DPU6_CTL0_FLUSH, DPU6_CTL_FLUSH_DUAL_VIG) == -13);
    CHECK(dpu6_present_linear(&g, &ops, DPU6_BOOT_FB_PA, 1800u, 2880u, 7200u, 0) == -13);
    CHECK(m.count == 0u);
    CHECK(g.writes_blocked == 2u);

    // Partial guard: clocks_safe=1, mdss_mapped=0 -> still zero writes!
    g.clocks_safe = 1u;
    CHECK(dpu6_present_linear(&g, &ops, DPU6_BOOT_FB_PA, 1800u, 2880u, 7200u, 0) == -13);
    CHECK(m.count == 0u);

    // Full guard active
    g.mdss_mapped = 1u;
    // Refuse UBWC on linear path
    CHECK(dpu6_present_linear(&g, &ops, DPU6_BOOT_FB_PA, 1800u, 2880u, 7424u, 1) == -22);
    // Refuse > 4 GiB PA
    CHECK(dpu6_present_linear(&g, &ops, 0x100000000ULL, 1800u, 2880u, 7200u, 0) == -75);
    // Refuse out-of-range offset
    CHECK(dpu6_guarded_wr32(&g, &ops, DPU6_DPU_SIZE, 1u) == -22);
    CHECK(m.count == 0u);

    // Valid linear dual-pipe flip
    CHECK(dpu6_present_linear(&g, &ops, 0xc0000000ULL, 1800u, 2880u, 7424u, 0) == 0);
    CHECK(m.count == 5u);
    CHECK(m.offs[0] == DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE0 && m.vals[0] == 7424u);
    CHECK(m.offs[1] == DPU6_VIG0_OFF + DPU6_SSPP_SRC0_ADDR    && m.vals[1] == 0xc0000000u);
    CHECK(m.offs[2] == DPU6_VIG1_OFF + DPU6_SSPP_SRC_YSTRIDE0 && m.vals[2] == 7424u);
    CHECK(m.offs[3] == DPU6_VIG1_OFF + DPU6_SSPP_SRC0_ADDR    && m.vals[3] == 0xc0000000u);
    CHECK(m.offs[4] == DPU6_CTL0_FLUSH                        && m.vals[4] == 0x3u);
    CHECK(g.writes_allowed == 5u);
}

int main(void) {
    test_constants();
    test_smmu_cb4_map();
    test_ubwc4_validation();
    test_xr10_and_intf_format();
    test_clock_guard_and_present();
    printf("PASS: Dpu6BackendTests (all checks passed)\n");
    return 0;
}
