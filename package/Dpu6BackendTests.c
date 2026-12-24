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
    CHECK(dpu6_select_intf_panel_format(1) == 0x0000213fu);

    uint64_t bytes = 7424ULL * 2880ULL;
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1800u, 2880u, 7424u, bytes) == 1);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 2u, 1800u, 2880u, 7424u, bytes) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1801u, 2880u, 7424u, bytes) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_XR10, 1u, 1800u, 2880u, 7424u, bytes - 8000ULL) == 0);
    CHECK(dpu6_validate_xr10_surface(DPU6_FMT_BGRA8, 1u, 1800u, 2880u, 7424u, bytes) == 0);
}

typedef struct mock_rw_dpu6 {
    uint32_t regs[0x8000 / 4];
    uint32_t writes;
} mock_rw_dpu6_t;

static void mock_rw_wr32(void *ctx, uint32_t off, uint32_t val) {
    mock_rw_dpu6_t *m = (mock_rw_dpu6_t *)ctx;
    if (off + 4u <= sizeof(m->regs)) m->regs[off / 4u] = val;
    m->writes++;
}

static uint32_t mock_rw_rd32(void *ctx, uint32_t off) {
    mock_rw_dpu6_t *m = (mock_rw_dpu6_t *)ctx;
    return (off + 4u <= sizeof(m->regs)) ? m->regs[off / 4u] : 0u;
}

static void test_ubwc4_present_and_clear(void) {
    CHECK(DPU6_SSPP_SRC_OP_MODE == 0x038u);
    CHECK(DPU6_SSPP_FETCH_CONFIG == 0x048u);
    CHECK(DPU6_FETCH_CONFIG_SM8250 == 0x000c0087u);

    dpu6_ubwc_info_t u = { 1u, 4u, 16u, 6u, 1u, 131072u, 7424u, 128u, 131072u + 7424u * 2880u };
    CHECK(dpu6_ubwc4_validate_addr(&u, 0xc0000000ULL) == 1);
    CHECK(dpu6_ubwc4_validate_addr(&u, 0xc0000010ULL) == 0);
    CHECK(dpu6_ubwc4_validate_addr(&u, 0xfffff000ULL) == 0);

    mock_rw_dpu6_t m;
    memset(&m, 0, sizeof(m));
    m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] = 0x000237ffu;
    m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] = 0x000237ffu;
    m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] = 0x00000010u;
    m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] = 0x00000010u;

    dpu6_guard_state_t g = { 1u, 1u, 0u, 0u };
    dpu6_mmio_ops_t ops_nord = { mock_rw_wr32, &m, NULL };
    CHECK(dpu6_present_ubwc4(&g, &ops_nord, 0xc0000000ULL, 1800u, 2880u, &u) == -22);
    CHECK(m.writes == 0u);

    dpu6_mmio_ops_t ops = { mock_rw_wr32, &m, mock_rw_rd32 };
    CHECK(dpu6_present_ubwc4(&g, &ops, 0xc0000000ULL, 1800u, 2880u, &u) == 0);
    CHECK(m.writes == 23u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_DANGER_LUT) / 4u] == DPU6_UBWC_DANGER_LUT);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SAFE_LUT) / 4u] == DPU6_UBWC_SAFE_LUT);
    CHECK(dpu6_swap_rb_unpack(0x03020001u) == 0x03010002u);
    CHECK(dpu6_swap_rb_unpack(0x03010002u) == 0x03020001u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] == 0x800237ffu);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] == 0x800237ffu);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] == 0x80000011u);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] == 0x80000011u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_FETCH_CONFIG) / 4u] == 0x000c0087u);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_FETCH_CONFIG) / 4u] == 0x000c0087u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_UBWC_STATIC_CTRL) / 4u] == (1u << 30));
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_CDP_CNTL) / 4u] == DPU6_CDP_UBWC4_EN);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_CDP_CNTL) / 4u] == DPU6_CDP_UBWC4_EN);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC0_ADDR) / 4u] == 0xc0020000u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC2_ADDR) / 4u] == 0xc0000000u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE0) / 4u] == 7424u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE1) / 4u] == 128u);
    CHECK(m.regs[DPU6_CTL0_FLUSH / 4u] == DPU6_CTL_FLUSH_DUAL_VIG);

    CHECK(dpu6_clear_ubwc_ctrl(&g, &ops) == 0);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] == 0x000237ffu);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_FORMAT) / 4u] == 0x000237ffu);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] == 0x00000010u);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_SRC_OP_MODE) / 4u] == 0x00000010u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_UBWC_STATIC_CTRL) / 4u] == 0u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_CDP_CNTL) / 4u] == 0u);
    CHECK(m.regs[(DPU6_VIG1_OFF + DPU6_SSPP_CDP_CNTL) / 4u] == 0u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_FETCH_CONFIG) / 4u] == DPU6_FETCH_CONFIG_RESET);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE1) / 4u] == 0u);
    CHECK(m.regs[(DPU6_VIG0_OFF + DPU6_SSPP_SRC2_ADDR) / 4u] == 0u);
}

static void test_clock_guard_and_present(void) {
    mock_dpu6_t m;
    memset(&m, 0, sizeof(m));
    dpu6_mmio_ops_t ops = { mock_wr32, &m, NULL };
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

    // Valid linear dual-pipe flip (with SM8250 0213 linear danger/safe LUTs)
    CHECK(dpu6_present_linear(&g, &ops, 0xc0000000ULL, 1800u, 2880u, 7424u, 0) == 0);
    CHECK(m.count == 9u);
    CHECK(m.offs[0] == DPU6_VIG0_OFF + DPU6_SSPP_DANGER_LUT   && m.vals[0] == 0x000000ffu);
    CHECK(m.offs[1] == DPU6_VIG0_OFF + DPU6_SSPP_SAFE_LUT     && m.vals[1] == 0x0000fff0u);
    CHECK(m.offs[2] == DPU6_VIG0_OFF + DPU6_SSPP_SRC_YSTRIDE0 && m.vals[2] == 7424u);
    CHECK(m.offs[3] == DPU6_VIG0_OFF + DPU6_SSPP_SRC0_ADDR    && m.vals[3] == 0xc0000000u);
    CHECK(m.offs[4] == DPU6_VIG1_OFF + DPU6_SSPP_DANGER_LUT   && m.vals[4] == 0x000000ffu);
    CHECK(m.offs[5] == DPU6_VIG1_OFF + DPU6_SSPP_SAFE_LUT     && m.vals[5] == 0x0000fff0u);
    CHECK(m.offs[6] == DPU6_VIG1_OFF + DPU6_SSPP_SRC_YSTRIDE0 && m.vals[6] == 7424u);
    CHECK(m.offs[7] == DPU6_VIG1_OFF + DPU6_SSPP_SRC0_ADDR    && m.vals[7] == 0xc0000000u);
    CHECK(m.offs[8] == DPU6_CTL0_FLUSH                        && m.vals[8] == 0x3u);
    CHECK(g.writes_allowed == 9u);
}

static void test_smmu_cb4_l3_slots_and_latch(void) {
    CHECK(DPU6_SLOT_COUNT == 8u);
    CHECK(DPU6_INTERNAL_SLOT_MASK == 0x00ffu);
    CHECK(dpu6_smmu_pool_pages() == 133u);
    CHECK(dpu6_smmu_slot_iova(0u) == 0xc0000000u);
    CHECK(dpu6_smmu_slot_iova(1u) == 0xc2000000u);
    CHECK(dpu6_smmu_slot_iova(2u) == 0xc4000000u);
    CHECK(dpu6_smmu_slot_iova(3u) == 0xc6000000u);
    CHECK(dpu6_smmu_slot_iova(4u) == 0xc8000000u);
    CHECK(dpu6_smmu_slot_iova(5u) == 0xca000000u);
    CHECK(dpu6_smmu_slot_iova(6u) == 0xcc000000u);
    CHECK(dpu6_smmu_slot_iova(7u) == 0xce000000u);
    CHECK(dpu6_smmu_slot_iova(8u) == 0u);

    static uint64_t l1[4];
    static uint64_t l2[DPU6_SMMU_L2_TABLES][DPU6_SMMU_BLOCKS_PER_L2];
    static uint64_t l3_slots[DPU6_SLOT_COUNT][DPU6_SLOT_MAX_PAGES];
    const uint64_t l2_phys[4] = { 0x100001000ULL, 0x100002000ULL, 0x100003000ULL, 0x100004000ULL };
    const uint64_t black_pa = 0x100200000ULL;

    CHECK(dpu6_smmu_build_32bit_map(l1, l2, l2_phys, black_pa, black_pa) == 0);

    // Wire all 4 slots' 16 L3 tables into L2[3]
    for (unsigned s = 0u; s < DPU6_SLOT_COUNT; ++s) {
        uint64_t l3_phys[DPU6_SLOT_L3_TABLES];
        for (unsigned b = 0u; b < DPU6_SLOT_L3_TABLES; ++b) {
            l3_phys[b] = 0x101000000ULL + ((uint64_t)s * DPU6_SLOT_L3_TABLES + b) * 4096ULL;
        }
        CHECK(dpu6_smmu_wire_slot_l2(l2, s, l3_phys) == 0);
        // First 16 L2 entries of each 64 MiB stride are L3 table descriptors; upper 16 stay 2 MiB black blocks.
        for (unsigned b = 0u; b < DPU6_SLOT_L3_TABLES; ++b) {
            uint64_t d = l2[3][s * DPU6_SMMU_L2_SLOT_STRIDE + b];
            CHECK((d & 3ULL) == DPU6_SMMU_DESC_TABLE);
            CHECK((d & DPU6_SMMU_OA_MASK_4K) == l3_phys[b]);
        }
        for (unsigned b = DPU6_SLOT_L3_TABLES; b < DPU6_SMMU_L2_SLOT_STRIDE; ++b) {
            uint64_t d = l2[3][s * DPU6_SMMU_L2_SLOT_STRIDE + b];
            CHECK((d & 3ULL) == DPU6_SMMU_DESC_BLOCK);
            CHECK((d & DPU6_SMMU_OA_MASK_2M) == black_pa);
        }
    }

    // Reject bad slot / unaligned / >= 36-bit OA in wire_slot_l2
    uint64_t bad_l3[DPU6_SLOT_L3_TABLES];
    for (unsigned b = 0u; b < DPU6_SLOT_L3_TABLES; ++b) bad_l3[b] = 0x101000000ULL + b * 4096ULL;
    CHECK(dpu6_smmu_wire_slot_l2(l2, 8u, bad_l3) == -22);
    bad_l3[3] += 128ULL;
    CHECK(dpu6_smmu_wire_slot_l2(l2, 0u, bad_l3) == -22);
    bad_l3[3] = DPU6_SMMU_OA_LIMIT;
    CHECK(dpu6_smmu_wire_slot_l2(l2, 0u, bad_l3) == -22);

    // Map 5220 pages (~21.38 MB, matching 1800x2880 stride 7424) above 4 GiB into slot 2
    static uint64_t pages[5220];
    for (unsigned i = 0u; i < 5220u; ++i) {
        pages[i] = 0x240000000ULL + (uint64_t)i * 4096ULL;  // > 4 GiB, within 36-bit OA
    }
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[2], pages, 5220u, black_pa) == 0);

    // Verify mapped pages translate accurately and tail [5220..8191] maps to black_pa (slot 2 = 0xc4000000)
    const uint32_t s2_base = dpu6_smmu_slot_iova(2u);
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, s2_base + 0x123u) == 0x240000123ULL);
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, s2_base + 5219u * 4096u + 0xabcu) ==
          0x240000000ULL + 5219ULL * 4096ULL + 0xabcULL);
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, s2_base + 5220u * 4096u + 0x40u) ==
          black_pa + 0x40ULL);
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, s2_base + 8191u * 4096u) == black_pa);
    // Out-of-slot VA returns 0
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, s2_base + 8192u * 4096u) == 0ULL);
    CHECK(dpu6_smmu_translate_slot_4k(l3_slots[2], 2u, dpu6_smmu_slot_iova(1u)) == 0ULL);

    // Reject count=0, count>8192, unaligned page, zero page, >= 36-bit OA page
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[0], pages, 0u, black_pa) == -22);
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[0], pages, DPU6_SLOT_MAX_PAGES + 1u, black_pa) == -22);
    uint64_t bad_pages[2] = { 0x180000000ULL, 0x180001004ULL };
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[0], bad_pages, 2u, black_pa) == -22);
    bad_pages[1] = 0ULL;
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[0], bad_pages, 2u, black_pa) == -22);
    bad_pages[1] = DPU6_SMMU_OA_LIMIT;
    CHECK(dpu6_smmu_map_slot_l3(l3_slots[0], bad_pages, 2u, black_pa) == -22);

    // Verify SM8250 DPU6_CTL0_FLUSH (0x01018) latch helper
    CHECK(dpu6_ctl_flush_latched(0x00000000u) == 1);
    CHECK(dpu6_ctl_flush_latched(0x00000001u) == 0);  // VIG0 still pending
    CHECK(dpu6_ctl_flush_latched(0x00000002u) == 0);  // VIG1 still pending
    CHECK(dpu6_ctl_flush_latched(0x00000003u) == 0);  // Both pending
    CHECK(dpu6_ctl_flush_latched(0x80000000u) == 1);  // Unrelated bits don't block VIG0|VIG1 latch
    CHECK(dpu6_ctl_flush_latched_mask(0x00000800u, (1u << 11) | (1u << 0)) == 0);
    CHECK(dpu6_ctl_flush_latched_mask(0x00000000u, (1u << 11) | (1u << 0)) == 1);
    CHECK((DPU6_BACKEND_CAPS_MULTI_LAYER & DPU6_CAP_MULTI_LAYER) != 0ULL);
    CHECK((DPU6_BACKEND_CAPS_MULTI_LAYER & DPU6_CAP_SMART_DMA) != 0ULL);
    CHECK((DPU6_BACKEND_CAPS_MULTI_LAYER & DPU6_CAP_DEFAULT_MULTI_LAYER) != 0ULL);

    // Verify VSync-IRQ-deferred poll gating helper (requires armed/unmasked IRQ)
    CHECK(dpu6_poll_defer_until_vsync_irq(1u, 1u, 100u, 100u) == 1);
    CHECK(dpu6_poll_defer_until_vsync_irq(1u, 1u, 101u, 100u) == 0);
    CHECK(dpu6_poll_defer_until_vsync_irq(0u, 1u, 100u, 100u) == 0);
    CHECK(dpu6_poll_defer_until_vsync_irq(1u, 0u, 100u, 100u) == 0);
    // Verify stale VSync clear-on-arm & one-shot flip IRQ disarm policies
    CHECK(dpu6_vblank_should_clear_on_arm(0u, 100u, 100u) == 1);
    CHECK(dpu6_vblank_should_clear_on_arm(1u, 100u, 100u) == 1);
    CHECK(dpu6_vblank_should_clear_on_arm(1u, 101u, 100u) == 0);
    CHECK(dpu6_should_disarm_vsync_after_latch(0u, 1u) == 1);
    CHECK(dpu6_should_disarm_vsync_after_latch(1u, 1u) == 0);
    CHECK(dpu6_should_disarm_vsync_after_latch(0u, 0u) == 0);
    CHECK(DPU6_CTL0_FLUSH == 0x01018u);
}

int main(void) {
    test_constants();
    test_smmu_cb4_map();
    test_smmu_cb4_l3_slots_and_latch();
    test_ubwc4_validation();
    test_ubwc4_present_and_clear();
    test_xr10_and_intf_format();
    CHECK(dpu6_is_xr10_format(DPU6_FMT_XR10) == 1);
    CHECK(dpu6_is_xr10_format(DPU6_FMT_XR10_W30R) == 1);
    CHECK(dpu6_is_xr10_format(DPU6_FMT_L10R) == 1);
    CHECK(dpu6_is_xr10_format(0x42475241u) == 0);
    CHECK(DPU6_MDSS_UBWC4_CTRL_2_SM8250 == 2u);
    CHECK(DPU6_MDSS_UBWC4_PRED_SM8250 == 1u);
    CHECK(dpu6_select_sspp_format(0) == 0x000237ffu);
    CHECK(dpu6_select_sspp_format(1) == 0x000277ffu);
    CHECK(dpu6_select_sspp_format(0) == DPU6_SSPP_FMT_BGRA8888);
    CHECK(dpu6_select_sspp_format(1) == DPU6_SSPP_FMT_ARGB2101010);
    CHECK(dpu6_select_sspp_unpack(0) == DPU6_SSPP_UNPACK_BGRA);
    CHECK(dpu6_select_sspp_unpack(1) == DPU6_SSPP_UNPACK_ARGB2101010);
    test_clock_guard_and_present();
    printf("PASS: Dpu6BackendTests (all checks passed)\n");
    return 0;
}
