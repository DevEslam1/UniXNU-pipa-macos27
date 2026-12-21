// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Host-compilable C11 unit test suite for drivers/PipaHakiosMetal (Adreno 650 Metal backend).
// Verifies all Mesa freedreno_devices.py a650/a6xx_gen3 constants, 12 magic registers, PM4
// type-4/type-7 odd-parity across all 128 opcodes, 3-CCU GMEM tiling & RB_CCU_CNTL, UBWC 4.0
// layout & NC_MODE_CNTL, A650 gen3 compute dispatch (zero SP_CS_CNTL_0/1 LPAC violations),
// and end-to-end command buffer + IOSurface 0x7e + userptr 0x7d + zero-copy scanout 0x7f
// execution against the pure C11 kernel bridge state machine.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "PipaHakiosMetal.h"
#include "../../package/HakiosMetalBridgeBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

// Full integrated fake Adreno 650 GPU backed by HakiosMetalBridgeBoard.h:
typedef struct fake_a650_env {
    hmb_client_t client;
    hmb_ops_t ops;
    uint64_t next_phys;
    uint32_t next_fence;
    uint32_t allocs;
    uint32_t flushes;
    uint32_t submits;
    uint32_t presents;
    uint64_t last_present_pa;
    uint32_t last_present_w;
    uint32_t last_present_h;
    uint32_t last_present_stride;
} fake_a650_env_t;

static int f_alloc_bo(void *vctx, uint64_t size, uint32_t flags, uint64_t *phys_out, void **backing_out) {
    (void)flags;
    fake_a650_env_t *e = (fake_a650_env_t *)vctx;
    *phys_out = e->next_phys;
    e->next_phys += size;
    *backing_out = (void *)(uintptr_t)(0x100u + ++e->allocs);
    return 0;
}

static int f_lookup_surface(void *vctx, uint32_t surface_id, hmb_surface_desc_t *desc) {
    (void)vctx;
    if (surface_id != 101u) return -2;
    desc->width        = 1800u;
    desc->height       = 2880u;
    desc->row_bytes    = 7424u;
    desc->offset       = 0u;
    desc->size         = ((uint64_t)7424u * 2880u + 4095ULL) & ~4095ULL;
    desc->phys_addr    = 0x9c000000ULL;
    desc->pixel_format = 0x42475241u;  // 'BGRA'
    desc->planes       = 1u;
    desc->backing_token = (void *)(uintptr_t)0x9101u;
    return 0;
}

static int f_pin_userptr(void *vctx, uint64_t user_addr, uint64_t size, uint32_t flags,
                         uint64_t *phys_out, void **backing_out) {
    (void)user_addr; (void)flags;
    fake_a650_env_t *e = (fake_a650_env_t *)vctx;
    *phys_out = e->next_phys;
    e->next_phys += size;
    *backing_out = (void *)(uintptr_t)(0x200u + ++e->allocs);
    return 0;
}

static void f_release_bo(void *vctx, void *backing, uint32_t flags) {
    (void)vctx; (void)backing; (void)flags;
}

static void f_flush_cache(void *vctx, void *backing, uint64_t phys_addr, uint64_t size) {
    (void)backing; (void)phys_addr; (void)size;
    ((fake_a650_env_t *)vctx)->flushes++;
}

static int f_submit_ibs(void *vctx, const uint64_t *iovas, const uint32_t *words,
                        uint32_t count, uint32_t *fence_out) {
    (void)iovas; (void)words; (void)count;
    fake_a650_env_t *e = (fake_a650_env_t *)vctx;
    e->submits++;
    *fence_out = ++e->next_fence;
    return 0;
}

static int f_wait_fence(void *vctx, uint32_t fence, uint64_t timeout_ns) {
    (void)vctx; (void)fence; (void)timeout_ns;
    return 0;
}

static uint64_t f_ts(void *vctx)     { (void)vctx; return 192000000ULL; }
static uint64_t f_faults(void *vctx) { (void)vctx; return 0ULL; }

static int f_copy_from_user(void *vctx, uint64_t user_ptr, void *dst, size_t len) {
    (void)vctx;
    memcpy(dst, (const void *)(uintptr_t)user_ptr, len);
    return 0;
}

static int f_present_phys(void *vctx, uint64_t fb_pa, uint32_t w, uint32_t h, uint32_t stride) {
    fake_a650_env_t *e = (fake_a650_env_t *)vctx;
    e->presents++;
    e->last_present_pa = fb_pa;
    e->last_present_w = w;
    e->last_present_h = h;
    e->last_present_stride = stride;
    return 0;
}

static int f_transport_call(void *vctx, uint32_t selector, void *io_buf, size_t io_size) {
    fake_a650_env_t *e = (fake_a650_env_t *)vctx;
    return hmb_client_dispatch(&e->client, &e->ops, selector, io_buf, io_size);
}

static void test_a650_mesa_constants(void) {
    // Verified against Mesa freedreno_devices.py L183-210 & L519-550, a6xx.xml, GpuProbe.cpp L1037-1038:
    CHECK(A650_CHIP_ID == 0x06050002u);
    CHECK(A650_GPU_ID == 650u);
    CHECK(A650_A6XX_GEN == 3u);
    CHECK(A650_GPU_REG_BASE == 0x03d00000ULL);
    CHECK(A650_GMU_BASE == 0x03d6a000ULL);
    CHECK(A650_RSCC_BASE == 0x03de0000ULL);
    CHECK(A650_SMMU_BASE == 0x03da0000ULL);
    CHECK(A650_GPUCC_BASE == 0x03d90000ULL);
    CHECK(A650_IRQ_GIC_INTID == 332u);
    CHECK(A650_GMEM_SIZE == 0x00120000u);  // 1152 KiB
    CHECK(A650_NUM_CCU == 3u && A650_NUM_SP_CORES == 3u);
    CHECK(A650_TILE_ALIGN_W == 96u && A650_TILE_ALIGN_H == 16u);
    CHECK(A650_TILE_MAX_W == 1024u && A650_TILE_MAX_H == 1024u);
    CHECK(A650_NUM_VSC_PIPES == 32u);
    CHECK(A650_CS_SHARED_MEM_SIZE == 32768u);
    CHECK(A650_WAVE_GRANULARITY == 2u);
    CHECK(A650_FIBERS_PER_SP == 4096u);
    CHECK(A650_REG_SIZE_VEC4 == 64u);
    CHECK(A650_INSTR_CACHE_SIZE == 127u);
    CHECK(A650_HAS_LPAC == 0u);  // critical a6xx_gen3 distinction vs hakios a635 gen4!
    CHECK(A650_HAS_8BPP_UBWC == 0u);
    CHECK(A650_HIGHEST_BANK_BIT == 16u);
    CHECK(A650_UBWC_SWIZZLE == 6u);
    CHECK(A650_MACROTILE_MODE == 1u);
    CHECK(A650_UBWC_VERSION == 4u);

    // Verify all 12 Mesa a650 raw_magic_regs exact offsets & values:
    CHECK(a650_magic_regs[0].reg == 0x9804u && a650_magic_regs[0].val == 0x1fu);
    CHECK(a650_magic_regs[1].reg == 0x9805u && a650_magic_regs[1].val == 2u);
    CHECK(a650_magic_regs[2].reg == 0xa0f8u && a650_magic_regs[2].val == 2u);
    CHECK(a650_magic_regs[3].reg == 0xb600u && a650_magic_regs[3].val == 0x01008000u);
    CHECK(a650_magic_regs[4].reg == 0x8600u && a650_magic_regs[4].val == 0u);
    CHECK(a650_magic_regs[5].reg == 0xae03u && a650_magic_regs[5].val == 0x00001400u);
    CHECK(a650_magic_regs[6].reg == 0xae00u && a650_magic_regs[6].val == 0x01000000u);
    CHECK(a650_magic_regs[7].reg == 0xbe04u && a650_magic_regs[7].val == 0u);
    CHECK(a650_magic_regs[8].reg == 0x9600u && a650_magic_regs[8].val == 0x02000000u);
    CHECK(a650_magic_regs[9].reg == 0x0e12u && a650_magic_regs[9].val == 1u);
    CHECK(a650_magic_regs[10].reg == 0x8e01u && a650_magic_regs[10].val == 0u);
    CHECK(a650_magic_regs[11].reg == 0x8e04u && a650_magic_regs[11].val == 0x04100000u);
}

static void test_pm4_parity_and_validation(void) {
    // Exhaustively verify all 128 type-7 opcodes round-trip with valid odd parity & fail on bit flip:
    for (uint32_t op = 0u; op < 128u; ++op) {
        uint32_t hdr = a650_pm4_pkt7_hdr(op, op & 0x3fu);
        a650_pm4_decoded_t d = a650_pm4_decode(hdr);
        CHECK(d.kind == A650_PM4_TYPE7 && d.opcode == op && d.count == (op & 0x3fu));
        // Flipping opcode parity bit (bit 23) MUST fail decode!
        CHECK(a650_pm4_decode(hdr ^ (1u << 23)).kind == A650_PM4_BAD);
        // Flipping count parity bit (bit 15) MUST fail decode!
        CHECK(a650_pm4_decode(hdr ^ (1u << 15)).kind == A650_PM4_BAD);
    }

    // Type-4 parity round-trip across both odd/even register parities + bad parity rejection:
    for (uint32_t m = 0u; m < A650_MAGIC_REG_COUNT; ++m) {
        uint32_t h4 = a650_pm4_pkt4_hdr(a650_magic_regs[m].reg, 1u);
        a650_pm4_decoded_t d4 = a650_pm4_decode(h4);
        CHECK(d4.kind == A650_PM4_TYPE4 && d4.reg == a650_magic_regs[m].reg && d4.count == 1u);
        CHECK(a650_pm4_decode(h4 ^ (1u << 27)).kind == A650_PM4_BAD);
        CHECK(a650_pm4_decode(h4 ^ (1u << 7)).kind == A650_PM4_BAD);
    }

    // Validator MUST reject gen4-only SP_CS_CNTL_0 (0xa9c2) on A650:
    uint32_t bad_lpac[2] = { a650_pm4_pkt4_hdr(A650_REG_SP_CS_CNTL_0_GEN4_ONLY, 1u), 0u };
    pipa_hm_pm4_stats_t st;
    CHECK(pipa_hm_validate_pm4(bad_lpac, 2u, &st) == -22 && st.gen4_lpac_violations == 1u);

    // Validator MUST reject CP_EVENT_WRITE with TIMESTAMP bit 31 set:
    uint32_t bad_ts[5] = {
        a650_pm4_pkt7_hdr(A650_CP_EVENT_WRITE, 4u),
        (1u << 31) | A650_EVT_CACHE_FLUSH_TS, 0x20001000u, 0u, 1u
    };
    CHECK(pipa_hm_validate_pm4(bad_ts, 5u, &st) == -22 && st.timestamp_bit_violations == 1u);
}

static void test_gmem_ccu_and_ubwc_layouts(void) {
    // Verify A650 3-CCU RB_CCU_CNTL values:
    // Sysmem: color_off=0x0f0000 (>>12 = 0xf0), depth_off=0x0c0000 (>>12 = 0xc0), both FULL (0):
    uint32_t ccu_sys = a650_rb_ccu_cntl_sysmem();
    CHECK(((ccu_sys >> 23) & 0x1ffu) == 0xf0u);
    CHECK(((ccu_sys >> 12) & 0x1ffu) == 0xc0u);
    CHECK(((ccu_sys >> 21) & 3u) == A650_CCU_SIZE_FULL);
    CHECK(((ccu_sys >> 10) & 3u) == A650_CCU_SIZE_FULL);
    CHECK((ccu_sys & (1u << 2)) == 0u);

    // GMEM: color_off=0x114000 (>>12 = 0x114), depth_off=0, both QUARTER (2), CONCURRENT_RESOLVE=1:
    uint32_t ccu_gmem = a650_rb_ccu_cntl_gmem();
    CHECK(((ccu_gmem >> 23) & 0x1ffu) == 0x114u);
    CHECK(((ccu_gmem >> 12) & 0x1ffu) == 0u);
    CHECK(((ccu_gmem >> 21) & 3u) == A650_CCU_SIZE_QUARTER);
    CHECK(((ccu_gmem >> 10) & 3u) == A650_CCU_SIZE_QUARTER);
    CHECK((ccu_gmem & (1u << 2)) != 0u);

    // Verify UBWC 4.0 NC_MODE_CNTL encodings for SM8250 (HBB=16, 8-ch macrotile):
    uint32_t rb_nc = a650_encode_rb_nc_mode_cntl();
    CHECK((rb_nc & 1u) == 1u);                 // MODE = 8-channel
    CHECK(((rb_nc >> 1) & 3u) == 3u);          // LOWER_BIT = 16 - 13 = 3
    CHECK(((rb_nc >> 3) & 1u) == 1u);          // MIN_ACCESS_LENGTH = 64B
    CHECK(((rb_nc >> 4) & 1u) == 1u);          // AMSBC (UBWC 4.0)
    CHECK(((rb_nc >> 10) & 1u) == 1u);         // UPPER_BIT = 1 (HBB >= 16)
    CHECK(a650_encode_rbbm_nc_mode_cntl() == 1u);

    // Verify A650 GMEM tile grid for Xiaomi Pad 6 native 1800x2880 BGRA8888 + Depth32F:
    a650_gmem_grid_t grid;
    CHECK(a650_compute_tile_grid(1800u, 2880u, 4u, 4u, &grid) == 0);
    CHECK((grid.tile_w % A650_TILE_ALIGN_W) == 0u && grid.tile_w <= A650_TILE_MAX_W);
    CHECK((grid.tile_h % A650_TILE_ALIGN_H) == 0u && grid.tile_h <= A650_TILE_MAX_H);
    CHECK(grid.total_gmem_bytes <= A650_GMEM_USABLE_BYTES);
    CHECK(grid.tiles_x * grid.tile_w >= 1800u && grid.tiles_y * grid.tile_h >= 2880u);
    CHECK(grid.depth_gmem_offset == grid.color_gmem_bytes);

    // Verify Linear & UBWC 4.0 2D surface layouts:
    a650_surface_layout_t lin, ubwc;
    CHECK(a650_layout_linear_2d(1800u, 2880u, 4u, 7424u, &lin) == 0);
    CHECK(lin.pitch == 7424u && lin.aligned_height == 2880u && lin.ubwc == 0u);
    CHECK((lin.total_size & 4095ULL) == 0ULL && lin.total_size >= 7424ULL * 2880ULL);
    // Reject non-64B aligned caller pitch:
    CHECK(a650_layout_linear_2d(1800u, 2880u, 4u, 7204u, &lin) == -22);

    // UBWC 4.0 refuses 8bpp (a6xx_gen3 has_8bpp_ubwc = False) and lays out 32bpp 1800x2880 cleanly:
    CHECK(a650_layout_ubwc_2d(1800u, 2880u, 1u, &ubwc) == -95);
    CHECK(a650_layout_ubwc_2d(1800u, 2880u, 4u, &ubwc) == 0);
    CHECK(ubwc.ubwc == 1u && (ubwc.ubwc_flag_pitch % 64u) == 0u && (ubwc.ubwc_flag_size % 4096u) == 0u);
    CHECK(ubwc.pixel_offset == ubwc.ubwc_flag_size && ubwc.total_size > ubwc.pixel_offset);
}

static void test_end_to_end_runtime(void) {
    fake_a650_env_t env;
    memset(&env, 0, sizeof(env));
    env.next_phys = 0x90000000ULL;
    hmb_client_init(&env.client);
    env.ops.ctx              = &env;
    env.ops.alloc_bo         = f_alloc_bo;
    env.ops.lookup_iosurface = f_lookup_surface;
    env.ops.pin_userptr      = f_pin_userptr;
    env.ops.release_bo       = f_release_bo;
    env.ops.flush_cache      = f_flush_cache;
    env.ops.submit_ibs       = f_submit_ibs;
    env.ops.wait_fence       = f_wait_fence;
    env.ops.read_timestamp   = f_ts;
    env.ops.read_faults      = f_faults;
    env.ops.copy_from_user   = f_copy_from_user;
    env.ops.present_phys     = f_present_phys;

    pipa_hm_transport_t tr = { &env, f_transport_call };
    pipa_hm_device_t dev;
    CHECK(pipa_hm_device_open(&dev, &tr) == 0);
    CHECK(dev.chip_id == A650_CHIP_ID && dev.gmem_size == A650_GMEM_SIZE &&
          dev.highest_bank_bit == A650_HIGHEST_BANK_BIT && dev.queue_id == 1u);

    // Allocate IB BO, shader BO, timestamp BO; import IOSurface (0x7e) & userptr (0x7d):
    pipa_hm_bo_t ib_bo, shader_bo, ts_bo, surf_bo, uptr_bo;
    CHECK(pipa_hm_bo_alloc(&dev, 16384ULL, 0u, &ib_bo) == 0);
    CHECK(pipa_hm_bo_alloc(&dev, 4096ULL, 0u, &shader_bo) == 0);
    CHECK(pipa_hm_bo_alloc(&dev, 4096ULL, 0u, &ts_bo) == 0);
    CHECK(pipa_hm_bo_import_iosurface(&dev, 101u, &surf_bo) == 0);
    CHECK(surf_bo.is_iosurface == 1u && surf_bo.width == 1800u && surf_bo.height == 2880u && surf_bo.row_bytes == 7424u);
    CHECK(pipa_hm_bo_import_userptr(&dev, 0x10000000ULL, 8192ULL, HMB_BO_GPU_READONLY, &uptr_bo) == 0);
    CHECK(uptr_bo.is_userptr == 1u);

    // Record blit + A650 gen3 compute dispatch + GMEM render pass into one command buffer:
    pipa_hm_cmdbuf_t cb;
    pipa_hm_cmd_begin(&cb, &dev, 1);
    CHECK(pipa_hm_cmd_blit_fill_u32(&cb, &ts_bo, 0ULL, 0xdeadbeefu, 4u) == 0);
    CHECK(pipa_hm_cmd_blit_copy(&cb, &surf_bo, 0ULL, &uptr_bo, 0ULL, 1024u) == 0);

    a650_cs_dispatch_t cs;
    memset(&cs, 0, sizeof(cs));
    cs.shader_iova    = shader_bo.iova;
    cs.instrlen       = 16u;
    cs.constlen       = 8u;
    cs.full_regs      = 4u;
    cs.half_regs      = 2u;
    cs.local_size[0]  = 64u; cs.local_size[1] = 1u; cs.local_size[2] = 1u;
    cs.num_groups[0]  = 16u; cs.num_groups[1] = 1u; cs.num_groups[2] = 1u;
    cs.local_id_regid = 0u;
    cs.wgid_regid     = 48u * 4u;
    cs.ts_iova        = ts_bo.iova;
    cs.ts_seq         = 1u;
    CHECK(pipa_hm_cmd_dispatch_compute(&cb, &shader_bo, &cs) == 0);

    a650_gmem_grid_t grid;
    CHECK(pipa_hm_cmd_render_pass_gmem(&cb, &surf_bo, 1800u, 2880u, 4u, ts_bo.iova, 2u, &grid) == 0);
    CHECK(grid.total_gmem_bytes <= A650_GMEM_USABLE_BYTES);

    // Validate the generated A650 PM4 stream directly:
    pipa_hm_pm4_stats_t pstats;
    CHECK(pipa_hm_validate_pm4(cb.words, cb.pm4.count, &pstats) == 0);
    CHECK(pstats.magic_regs_written == A650_MAGIC_REG_COUNT);
    CHECK(pstats.compute_dispatches == 1u && pstats.memcpys == 1u && pstats.mem_writes == 1u);
    CHECK(pstats.events_ts == 3u && pstats.ccu_cntl_writes == 1u);
    CHECK(pstats.gen4_lpac_violations == 0u && pstats.timestamp_bit_violations == 0u);

    // Commit -> wait fence -> zero-copy PipaDisplay present!
    uint32_t fence = 0u;
    CHECK(pipa_hm_cmd_commit(&cb, &ib_bo, &fence) == 0 && fence == 1u && env.submits == 1u);
    CHECK(env.flushes == 2u);  // IOSurface + userptr cleaned before submit
    CHECK(pipa_hm_wait_fence(&dev, fence, 1000000000ULL) == 0);
    CHECK(pipa_hm_present_iosurface(&dev, &surf_bo) == 0);
    CHECK(env.presents == 1u && env.last_present_pa == 0x9c000000ULL &&
          env.last_present_w == 1800u && env.last_present_h == 2880u && env.last_present_stride == 7424u);

    CHECK(pipa_hm_bo_close(&dev, &uptr_bo) == 0);
    CHECK(pipa_hm_bo_close(&dev, &surf_bo) == 0);
    CHECK(pipa_hm_bo_close(&dev, &ts_bo) == 0);
    CHECK(pipa_hm_bo_close(&dev, &shader_bo) == 0);
    CHECK(pipa_hm_bo_close(&dev, &ib_bo) == 0);
    pipa_hm_device_close(&dev);
    hmb_client_close(&env.client, &env.ops);
}

static int test_tile_draw_cb(pipa_hm_cmdbuf_t *cb, uint32_t tx, uint32_t ty, void *ctx) {
    uint32_t *draws = (uint32_t *)ctx;
    (void)tx; (void)ty;
    (*draws)++;
    return pipa_hm_cmd_draw_indexed_ex(cb, 4u, 0x25000000ULL, 6u, 1u, 0 /* uint16 */, 0u, 0u);
}

int main(void) {
    test_a650_mesa_constants();
    test_pm4_parity_and_validation();
    test_gmem_ccu_and_ubwc_layouts();
    test_end_to_end_runtime();

    // Priority 3: Mesa a6xx.xml-verified texture/sampler, blend, depth, u16/u32 indexed draw, and GMEM tile loop
    a650_tex_desc_t td;
    a650_samp_desc_t sd;
    a650_encode_tex_const(&td, 0x24000000ULL, 1800u, 2880u, 7200u, 0x36u, 1);
    a650_encode_tex_samp(&sd, 1, 1);
    CHECK((td.dwords[0] & 3u) == 3u);                          // TILE6_3 UBWC
    CHECK((td.dwords[1] & 0x7FFFu) == 1800u);                  // WIDTH[14:0]
    CHECK(((td.dwords[1] >> 15) & 0x7FFFu) == 2880u);          // HEIGHT[29:15]
    CHECK((td.dwords[3] & (1u << 28)) != 0u);                  // FLAG bit enabled
    CHECK(td.dwords[7] == 0x24000000u && td.dwords[10] != 0u); // UBWC 4.0 flag base & pitch populated
    CHECK(sd.dwords[0] != 0u);

    pipa_hm_device_t gfx_dev;
    memset(&gfx_dev, 0, sizeof(gfx_dev));
    pipa_hm_cmdbuf_t gfx_cb;
    pipa_hm_cmd_begin(&gfx_cb, &gfx_dev, 1);
    CHECK(pipa_hm_cmd_set_viewport(&gfx_cb, 0.0f, 0.0f, 1800.0f, 2880.0f, 0.0f, 1.0f) == 0);
    CHECK(pipa_hm_cmd_set_scissor(&gfx_cb, 0u, 0u, 1799u, 2879u) == 0);
    CHECK(pipa_hm_cmd_set_blend_state(&gfx_cb, 0u, 1) == 0);
    CHECK(pipa_hm_cmd_set_depth_stencil(&gfx_cb, 1, 1) == 0);
    CHECK(pipa_hm_cmd_draw_primitives(&gfx_cb, 4u, 0u, 3u, 1u) == 0);
    CHECK(pipa_hm_cmd_draw_indexed_ex(&gfx_cb, 4u, 0x25000000ULL, 6u, 1u, 0 /* u16 */, 0u, 0u) == 0);
    CHECK(pipa_hm_cmd_draw_indexed_ex(&gfx_cb, 4u, 0x25001000ULL, 12u, 2u, 1 /* u32 */, 3u, 1u) == 0);

    // Real multi-tile GMEM render pass with clear + per-tile draw callback + RB_RESOLVE + CP_BLIT:
    pipa_hm_bo_t rt_bo;
    memset(&rt_bo, 0, sizeof(rt_bo));
    rt_bo.handle = 99u;
    rt_bo.iova = 0x28000000ULL;
    rt_bo.size = 4u * 1024u * 1024u;
    rt_bo.row_bytes = 512u * 4u;

    uint32_t tile_draws = 0u;
    a650_gmem_pass_desc_t pdesc;
    memset(&pdesc, 0, sizeof(pdesc));
    pdesc.color_bo = &rt_bo;
    pdesc.width = 512u;
    pdesc.height = 512u;
    pdesc.cpp = 4u;
    pdesc.color_format = 0x36u;
    pdesc.ubwc = 1u;
    pdesc.clear_color = 1u;
    pdesc.clear_rgba[3] = 255u;
    pdesc.tile_draw_fn = test_tile_draw_cb;
    pdesc.tile_draw_ctx = &tile_draws;
    pdesc.ts_iova = 0x26000000ULL;
    pdesc.ts_seq = 99u;
    a650_gmem_grid_t grid;
    CHECK(pipa_hm_cmd_render_pass_gmem_ex(&gfx_cb, &pdesc, &grid) == 0);
    CHECK(tile_draws == grid.tiles_x * grid.tiles_y && tile_draws >= 1u);
    CHECK(pipa_hm_cmd_flush_a6xx_caches(&gfx_cb, 0x26000000ULL, 101u) == 0);

    pipa_hm_pm4_stats_t gfx_st;
    CHECK(pipa_hm_validate_pm4(gfx_cb.words, gfx_cb.pm4.count, &gfx_st) == 0);
    CHECK(gfx_st.gen4_lpac_violations == 0u && gfx_st.timestamp_bit_violations == 0u);

    // Step 6: LRZ layout + PM4, VSC HW binning PM4, and GMEM vs Sysmem heuristic
    uint32_t lrz_pitch = 0u, lrz_size = 0u;
    CHECK(a650_lrz_calc_layout(1800u, 2880u, &lrz_pitch, &lrz_size) == 0);
    CHECK((lrz_pitch % 64u) == 0u && lrz_pitch >= 450u && (lrz_size % 256u) == 0u && lrz_size > 0u);

    // Heuristic: single-draw 2D blit (no clear/blend/depth/LRZ) -> SYSMEM; otherwise -> GMEM
    CHECK(a650_choose_render_mode(1u, 0, 0, 0, 0) == A650_RENDER_SYSMEM);
    CHECK(a650_choose_render_mode(2u, 0, 0, 0, 0) == A650_RENDER_GMEM);
    CHECK(a650_choose_render_mode(1u, 1, 0, 0, 0) == A650_RENDER_GMEM);
    CHECK(a650_choose_render_mode(1u, 0, 1, 0, 0) == A650_RENDER_GMEM);
    CHECK(a650_choose_render_mode(1u, 0, 0, 1, 0) == A650_RENDER_GMEM);
    CHECK(a650_choose_render_mode(1u, 0, 0, 0, 1) == A650_RENDER_GMEM);

    // Direct sysmem render pass via auto dispatcher:
    pipa_hm_cmdbuf_t sys_cb;
    pipa_hm_cmd_begin(&sys_cb, &gfx_dev, 0);
    a650_gmem_pass_desc_t sys_desc;
    memset(&sys_desc, 0, sizeof(sys_desc));
    sys_desc.color_bo     = &rt_bo;
    sys_desc.width        = 1800u;
    sys_desc.height       = 2880u;
    sys_desc.cpp          = 4u;
    sys_desc.color_format = 0x36u;
    sys_desc.ubwc         = 1u;
    sys_desc.clear_color  = 0u;
    sys_desc.ts_iova      = 0x20001000ULL;
    sys_desc.ts_seq       = 77u;
    a650_gmem_grid_t sys_grid;
    a650_render_mode_t chosen_mode = A650_RENDER_GMEM;
    CHECK(pipa_hm_cmd_render_pass_auto(&sys_cb, &sys_desc, 1u, 0, 0, NULL, NULL,
                                       &sys_grid, &chosen_mode) == 0);
    CHECK(chosen_mode == A650_RENDER_SYSMEM && sys_cb.gmem_mode == 0);
    pipa_hm_pm4_stats_t sys_st;
    CHECK(pipa_hm_validate_pm4(sys_cb.words, sys_cb.pm4.count, &sys_st) == 0);
    CHECK(sys_st.gen4_lpac_violations == 0u && sys_st.timestamp_bit_violations == 0u);

    // GMEM pass with LRZ + VSC HW Binning via auto dispatcher:
    pipa_hm_cmdbuf_t opt_cb;
    pipa_hm_cmd_begin(&opt_cb, &gfx_dev, 1);
    a650_lrz_desc_t lrz_d = {
        .lrz_iova = 0x22000000ULL, .fc_iova = 0x22040000ULL, .pitch_bytes = lrz_pitch,
        .enable = 1u, .lrz_write = 1u, .greater = 0u, .fc_enable = 1u,
        .z_write_enable = 1u, .dir_write = 1u, .disable_on_wrong_dir = 1u,
    };
    a650_vsc_binning_desc_t vsc_d = {
        .size_base_iova = 0x22050000ULL, .prim_base_iova = 0x22060000ULL, .prim_stride = 4096u,
        .draw_base_iova = 0x22080000ULL, .draw_stride = 2048u, .pipe_count = 8u,
    };
    a650_gmem_grid_t opt_grid;
    sys_desc.clear_color = 1u;
    CHECK(pipa_hm_cmd_render_pass_auto(&opt_cb, &sys_desc, 4u, 1, 0, &lrz_d, &vsc_d,
                                       &opt_grid, &chosen_mode) == 0);
    CHECK(chosen_mode == A650_RENDER_GMEM && opt_grid.tiles_x >= 1u && opt_grid.tiles_y >= 1u);
    pipa_hm_pm4_stats_t opt_st;
    CHECK(pipa_hm_validate_pm4(opt_cb.words, opt_cb.pm4.count, &opt_st) == 0);
    CHECK(opt_st.gen4_lpac_violations == 0u && opt_st.timestamp_bit_violations == 0u);
    // Reject misaligned LRZ IOVA (must be 256-byte aligned per a6xx.xml):
    lrz_d.lrz_iova = 0x22000040ULL;
    CHECK(pipa_hm_cmd_set_lrz(&opt_cb, &lrz_d) == -22);


    // Step 7: Dirty-Bit State Cache, IB2 per-tile reuse, DontCare store skip, and WFI-free flush
    a650_state_cache_t sc;
    a650_state_cache_reset(&sc);
    pipa_hm_cmdbuf_t ib2_cb;
    pipa_hm_cmd_begin(&ib2_cb, &gfx_dev, 1);
    CHECK(pipa_hm_cmd_set_viewport_cached(&ib2_cb, &sc, 0.0f, 0.0f, 1800.0f, 2880.0f, 0.0f, 1.0f) == 0);
    CHECK(pipa_hm_cmd_set_viewport_cached(&ib2_cb, &sc, 0.0f, 0.0f, 1800.0f, 2880.0f, 0.0f, 1.0f) == 0);
    CHECK(pipa_hm_cmd_set_scissor_cached(&ib2_cb, &sc, 0u, 0u, 1799u, 2879u) == 0);
    CHECK(pipa_hm_cmd_set_scissor_cached(&ib2_cb, &sc, 0u, 0u, 1799u, 2879u) == 0);
    CHECK(pipa_hm_cmd_set_blend_cached(&ib2_cb, &sc, 0u, 1) == 0);
    CHECK(pipa_hm_cmd_set_blend_cached(&ib2_cb, &sc, 0u, 1) == 0);
    CHECK(pipa_hm_cmd_set_depth_cached(&ib2_cb, &sc, 1, 0) == 0);
    CHECK(pipa_hm_cmd_set_depth_cached(&ib2_cb, &sc, 1, 0) == 0);
    CHECK(sc.emitted_writes == 4u && sc.skipped_writes == 4u);

    // IB2 reuse + MTLStoreActionDontCare (skip_store_color = 1) drastically shrinks PM4 size:
    pipa_hm_cmdbuf_t gmem_store_cb, gmem_dontcare_cb;
    pipa_hm_cmd_begin(&gmem_store_cb, &gfx_dev, 1);
    pipa_hm_cmd_begin(&gmem_dontcare_cb, &gfx_dev, 1);
    a650_gmem_pass_desc_t ib2_desc;
    memset(&ib2_desc, 0, sizeof(ib2_desc));
    ib2_desc.color_bo     = &rt_bo;
    ib2_desc.width        = 512u;
    ib2_desc.height       = 512u;
    ib2_desc.cpp          = 4u;
    ib2_desc.color_format = 0x36u;
    ib2_desc.ubwc         = 1u;
    ib2_desc.clear_color  = 1u;
    ib2_desc.ib2_iova     = 0x29000000ULL;
    ib2_desc.ib2_dwords   = 32u;
    ib2_desc.ts_iova      = 0x26000000ULL;
    ib2_desc.ts_seq       = 200u;
    CHECK(pipa_hm_cmd_render_pass_gmem_ex(&gmem_store_cb, &ib2_desc, NULL) == 0);
    ib2_desc.skip_store_color = 1u;
    CHECK(pipa_hm_cmd_render_pass_gmem_ex(&gmem_dontcare_cb, &ib2_desc, NULL) == 0);
    CHECK(gmem_dontcare_cb.pm4.count < gmem_store_cb.pm4.count);
    CHECK(pipa_hm_cmd_flush_color_only(&gmem_dontcare_cb, 0x26000000ULL, 205u) == 0);
    pipa_hm_pm4_stats_t dc_st;
    CHECK(pipa_hm_validate_pm4(gmem_dontcare_cb.words, gmem_dontcare_cb.pm4.count, &dc_st) == 0);
    CHECK(dc_st.gen4_lpac_violations == 0u && dc_st.timestamp_bit_violations == 0u);
    CHECK(pipa_hm_cmd_call_ib2(&gmem_dontcare_cb, 0x29000002ULL, 4u) == -22);  // Misaligned IB2 rejected

    puts("PASS: PipaHakiosMetal (a6xx.xml TEX_CONST_0..10 UBWC4, RB_MRT_BLEND_CONTROL, u16/u32 draw, multi-tile GMEM+RB_RESOLVE, 0x79/0x7a/0x7d/0x7e/0x7f)");
    return 0;
}
