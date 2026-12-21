// SPDX-License-Identifier: MIT
// Unified C11 unit test suite for all 4 Adreno 650 Max-Perf modules:
//   1. A650UbwcScanout (UBWC 4.0 + DPU v6.0 direct scanout)
//   2. A650GmemPlanner (1152 KiB GMEM, 96x16 tiles, VSC, dirty-rect resolve, LRZ)
//   3. A650StatusPage  (64B lock-free RO StatusPage matching UniXNU/NativeMetal)
//   4. A650Ir3PerfPolicy (FP16 2x ALU, SHPS preamble, wave occupancy, pre-prime inventory)
#include "A650UbwcScanout.h"
#include "A650GmemPlanner.h"
#include "A650StatusPage.h"
#include "A650Ir3PerfPolicy.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    /* 1. UBWC 4.0 + DPU v6.0 direct scanout for pipa 1800x2880 BGRA8 panel */
    a650_ubwc4_layout_t ubwc;
    assert(a650_ubwc4_compute_layout(1800u, 2880u, 4u, &ubwc) == 0);
    assert(ubwc.dpu6_scanout_ok == 1u);
    assert(ubwc.ubwc_version == 4u && ubwc.highest_bank_bit == 16u &&
           ubwc.ubwc_swizzle == 6u && ubwc.macrotile_mode == 1u);
    assert((ubwc.pixel_offset % 4096u) == 0u);
    assert((ubwc.pixel_pitch % 256u) == 0u);
    assert((ubwc.flag_pitch % 64u) == 0u);
    assert(ubwc.total_bytes <= A650_UBWC_MAX_TOTAL_BYTES);

    /* 2. GMEM Planner: 1800x2880 BGRA + Depth with small dirty rect -> partial resolve + VSC + LRZ */
    a650_gmem_pass_desc_t pd = {
        .fb_width = 1800u, .fb_height = 2880u,
        .color_cpp = 4u, .depth_cpp = 4u, .msaa_samples = 1u,
        .draw_count = 16u, .has_dirty_rect = 1u, .allow_lrz = 1u,
        .dirty_rect = { .x = 0u, .y = 0u, .w = 400u, .h = 400u },
    };
    a650_gmem_plan_t gp;
    assert(a650_gmem_plan_pass(&pd, &gp) == 0);
    assert(gp.use_gmem == 1u);
    assert((gp.bin_w % A650_TILE_ALIGN_W) == 0u);
    assert((gp.bin_h % A650_TILE_ALIGN_H) == 0u);
    assert(gp.gmem_used_bytes <= A650_GMEM_TOTAL_BYTES);
    assert(gp.partial_resolve == 1u);
    assert(gp.active_tile_count < (gp.nbins_x * gp.nbins_y));
    assert(gp.use_lrz == 1u);

    /* Full-screen complex pass triggers VSC */
    pd.has_dirty_rect = 0u;
    assert(a650_gmem_plan_pass(&pd, &gp) == 0);
    assert(gp.use_vsc == 1u && gp.vsc_buffer_bytes > 0u);

    /* 3. Zero-syscall RO StatusPage (exact 64B NativeMetal ABI) */
    a650_shared_status_page_t page;
    a650_status_page_init(&page, A650_STATUS_FLAG_IRQ_RETIRE);
    assert(a650_status_page_fence_retired(&page, 5u) == 0);
    a650_status_page_publish(&page, 10u, 7u, 7u, 0u, 0u, 0u, A650_STATUS_FLAG_IRQ_RETIRE);
    assert(a650_status_page_fence_retired(&page, 5u) == 1);
    assert(a650_status_page_fence_retired(&page, 7u) == 1);
    assert(a650_status_page_fence_retired(&page, 8u) == 0);

    /* 4. IR3 Performance Policy (FP16 + SHPS preamble + wave occupancy + pre-prime list) */
    a650_ir3_perf_policy_t pol;
    a650_ir3_perf_policy_default(&pol);
    assert(pol.enable_fp16_fast_math == 1u && pol.push_ubo_with_preamble == 1u);
    assert(a650_ir3_estimate_waves_per_sp(12u, 8u) == 16u);
    assert(a650_ir3_estimate_waves_per_sp(32u, 0u) == 8u);
    size_t fw_count = 0;
    const char *const *fws = a650_ir3_preprime_framework_list(&fw_count);
    assert(fws != NULL && fw_count == 4u);

    printf("PASS: A650MaxPerfTests (UBWC4+DPU6, GMEM+VSC+DirtyRect+LRZ, 64B RO StatusPage, IR3 FP16/SHPS)\n");
    return 0;
}
