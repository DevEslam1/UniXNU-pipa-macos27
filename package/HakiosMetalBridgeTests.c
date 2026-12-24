// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-compilable C11 unit tests for package/HakiosMetalBridgeBoard.h:
// Verifies opt-in `pipa-metal=hakios` gating (default `turnip`), Adreno 650 GET_PARAM responses,
// GEM alloc/info/close lifecycle, selector 0x7e (IOSurface describe/import/dedup), selector 0x7d
// (and 0x7b compat) userptr import + alignment/overflow guards + cache flush on submit,
// GEM_SUBMIT + WAIT_FENCE safety, and selector 0x7f zero-copy PipaDisplay scanout hook.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "HakiosMetalBridgeBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct mock_bridge {
    uint64_t next_phys;
    uint32_t next_fence;
    uint32_t completed_fence;
    uint32_t allocs;
    uint32_t releases;
    uint32_t flushes;
    uint32_t submits;
    uint32_t waits;
    uint32_t presents;
    uint64_t last_present_pa;
    uint32_t last_present_w;
    uint32_t last_present_h;
    uint32_t last_present_stride;
    uint64_t last_ib_iova;
    uint32_t last_ib_words;
    uint64_t faults;
    uint64_t ts;
    int      fail_wait;
    uint64_t surf_phys;
    uint32_t surf_w;
    uint32_t surf_h;
    uint32_t surf_stride;
} mock_bridge_t;

static int m_alloc_bo(void *vctx, uint64_t size, uint32_t flags, uint64_t *phys_out, void **backing_out) {
    (void)flags;
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    *phys_out = m->next_phys;
    m->next_phys += size;
    *backing_out = (void *)(uintptr_t)(0x1000u + ++m->allocs);
    return 0;
}

static int m_lookup_iosurface(void *vctx, uint32_t surface_id, hmb_surface_desc_t *desc) {
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    if (surface_id == 42u) {
        desc->width        = m->surf_w;
        desc->height       = m->surf_h;
        desc->row_bytes    = m->surf_stride;
        desc->offset       = 0u;
        desc->size         = ((uint64_t)m->surf_stride * m->surf_h + 4095ULL) & ~4095ULL;
        desc->phys_addr    = m->surf_phys;
        desc->pixel_format = 0x42475241u;  // 'BGRA'
        desc->planes       = 1u;
        desc->backing_token = (void *)(uintptr_t)0x5042u;
        return 0;
    }
    if (surface_id == 99u) {
        // Deliberately unaligned row_bytes (not 64B multiple) to test validation:
        desc->width = 64u; desc->height = 64u; desc->row_bytes = 260u;
        desc->size = 20480ULL; desc->phys_addr = 0x90000000ULL; desc->planes = 1u;
        desc->backing_token = (void *)(uintptr_t)0x5099u;
        return 0;
    }
    return -2;
}

static int m_pin_userptr(void *vctx, uint64_t user_addr, uint64_t size, uint32_t flags,
                         uint64_t *phys_out, void **backing_out) {
    (void)user_addr; (void)flags;
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    *phys_out = m->next_phys;
    m->next_phys += size;
    *backing_out = (void *)(uintptr_t)(0x2000u + ++m->allocs);
    return 0;
}

static void m_release_bo(void *vctx, void *backing, uint32_t flags) {
    (void)backing; (void)flags;
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    m->releases++;
}

static void m_flush_cache(void *vctx, void *backing, uint64_t phys_addr, uint64_t size) {
    (void)backing; (void)phys_addr; (void)size;
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    m->flushes++;
}

static int m_submit_ibs(void *vctx, const uint64_t *iovas, const uint32_t *words,
                        uint32_t count, uint32_t *fence_out) {
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    m->submits++;
    m->last_ib_iova  = iovas[count - 1u];
    m->last_ib_words = words[count - 1u];
    *fence_out = ++m->next_fence;
    return 0;
}

static int m_wait_fence(void *vctx, uint32_t fence, uint64_t timeout_ns) {
    (void)timeout_ns;
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    m->waits++;
    if (m->fail_wait) return -110;
    if (fence > m->completed_fence) m->completed_fence = fence;
    return 0;
}

static uint64_t m_read_ts(void *vctx)     { return ((mock_bridge_t *)vctx)->ts; }
static uint64_t m_read_faults(void *vctx) { return ((mock_bridge_t *)vctx)->faults; }

static int m_copy_from_user(void *vctx, uint64_t user_ptr, void *dst, size_t len) {
    (void)vctx;
    if (user_ptr == 0ULL) return -14;
    memcpy(dst, (const void *)(uintptr_t)user_ptr, len);
    return 0;
}

static int m_present_phys(void *vctx, uint64_t fb_pa, uint32_t w, uint32_t h, uint32_t stride) {
    mock_bridge_t *m = (mock_bridge_t *)vctx;
    m->presents++;
    m->last_present_pa = fb_pa;
    m->last_present_w = w;
    m->last_present_h = h;
    m->last_present_stride = stride;
    return 0;
}

static void test_backend_gating(void) {
    // Strictly opt-in: default MUST remain pipa-metal=turnip!
    CHECK(hmb_resolve_backend(NULL) == HMB_BACKEND_TURNIP);
    CHECK(hmb_resolve_backend("") == HMB_BACKEND_TURNIP);
    CHECK(hmb_resolve_backend("turnip") == HMB_BACKEND_TURNIP);
    CHECK(hmb_resolve_backend("auto") == HMB_BACKEND_TURNIP);
    CHECK(hmb_resolve_backend("hakios2") == HMB_BACKEND_TURNIP);
    CHECK(hmb_resolve_backend("hakios") == HMB_BACKEND_HAKIOS);
}

static void test_params_and_gem_lifecycle(void) {
    mock_bridge_t m;
    memset(&m, 0, sizeof(m));
    m.next_phys = 0x90000000ULL;
    m.ts = 19200000ULL;
    m.faults = 2ULL;

    hmb_ops_t ops = {
        &m, m_alloc_bo, m_lookup_iosurface, m_pin_userptr, m_release_bo,
        m_flush_cache, m_submit_ibs, m_wait_fence, m_read_ts, m_read_faults,
        m_copy_from_user, m_present_phys
    };
    hmb_client_t c;
    hmb_client_init(&c);

    // 1. GET_PARAM (0x40) verifies exact Adreno 650 hardware facts:
    hmb_param_req_t p;
    memset(&p, 0, sizeof(p));
    p.param = HMB_PARAM_CHIP_ID;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 0x06050002ULL);
    p.param = HMB_PARAM_GPU_ID;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 650ULL);
    p.param = HMB_PARAM_GMEM_SIZE;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 0x120000ULL);
    p.param = HMB_PARAM_MAX_FREQ;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 670000000ULL);
    p.param = HMB_PARAM_HIGHEST_BANK_BIT;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 16ULL);
    p.param = HMB_PARAM_UBWC_SWIZZLE;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 6ULL);
    p.param = HMB_PARAM_MACROTILE_MODE;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 1ULL);
    p.param = HMB_PARAM_FAULTS;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 2ULL);
    p.param = HMB_PARAM_TIMESTAMP;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GET_PARAM, &p, sizeof(p)) == 0 && p.value == 19200000ULL);

    // 2. GEM_NEW (0x42) + GEM_INFO (0x43) + GEM_CLOSE (0x09):
    hmb_gem_new_req_t gn = { 8192ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &gn, sizeof(gn)) == 0);
    CHECK(gn.handle == 1u && c.live_bos == 1u);

    hmb_gem_info_req_t gi = { gn.handle, HMB_INFO_GET_IOVA, 0ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_INFO, &gi, sizeof(gi)) == 0);
    CHECK(gi.value == HMB_A650_VA_START);

    hmb_gem_close_req_t gc = { gn.handle, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &gc, sizeof(gc)) == 0);
    CHECK(c.live_bos == 0u && m.releases == 1u);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &gc, sizeof(gc)) == -2);

    hmb_client_close(&c, &ops);
}

static void test_iosurface_userptr_submit_and_scanout(void) {
    mock_bridge_t m;
    memset(&m, 0, sizeof(m));
    m.next_phys   = 0x94000000ULL;
    m.surf_phys   = 0x9e000000ULL;
    m.surf_w      = 1800u;
    m.surf_h      = 2880u;
    m.surf_stride = 7424u;  // 64B-aligned Pad 6 compositor surface stride

    hmb_ops_t ops = {
        &m, m_alloc_bo, m_lookup_iosurface, m_pin_userptr, m_release_bo,
        m_flush_cache, m_submit_ibs, m_wait_fence, m_read_ts, m_read_faults,
        m_copy_from_user, m_present_phys
    };
    hmb_client_t c;
    hmb_client_init(&c);

    // 1. Selector 0x7e: describe-only mode (HMB_SURFACE_DESCRIBE) does NOT allocate a BO handle:
    hmb_surface_req_t sr;
    memset(&sr, 0, sizeof(sr));
    sr.surface = 42u;
    sr.handle  = HMB_SURFACE_DESCRIBE;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_IOSURFACE_IMPORT, &sr, sizeof(sr)) == 0);
    CHECK(sr.handle == 0u && sr.width == 1800u && sr.height == 2880u && sr.row_bytes == 7424u);
    CHECK(c.live_bos == 0u);

    // 2. Selector 0x7e: import IOSurface 42 + deduplicate on second import:
    memset(&sr, 0, sizeof(sr));
    sr.surface = 42u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_IOSURFACE_IMPORT, &sr, sizeof(sr)) == 0);
    uint32_t surf_handle = sr.handle;
    CHECK(surf_handle != 0u && c.live_bos == 1u && c.iosurface_imports == 1u);

    hmb_surface_req_t sr_dup;
    memset(&sr_dup, 0, sizeof(sr_dup));
    sr_dup.surface = 42u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_IOSURFACE_IMPORT, &sr_dup, sizeof(sr_dup)) == 0);
    CHECK(sr_dup.handle == surf_handle && c.live_bos == 1u);  // deduplicated!

    // Reject unknown surface and unaligned stride surface (id=99):
    hmb_surface_req_t sr_bad;
    memset(&sr_bad, 0, sizeof(sr_bad));
    sr_bad.surface = 777u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_IOSURFACE_IMPORT, &sr_bad, sizeof(sr_bad)) == -2);
    sr_bad.surface = 99u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_IOSURFACE_IMPORT, &sr_bad, sizeof(sr_bad)) == -22);

    // 3. Selector 0x7d: userptr import + strict validation + 0x7b compat alias:
    hmb_userptr_req_t ur = { 0x10000100ULL, 4096ULL, 0u, 0u };  // unaligned VA
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &ur, sizeof(ur)) == -22);
    ur.address = 0x10000000ULL; ur.size = 100ULL;               // unaligned size
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &ur, sizeof(ur)) == -22);
    ur.address = 0xfffffffffffff000ULL; ur.size = 8192ULL;      // wraparound overflow
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &ur, sizeof(ur)) == -22);
    ur.address = 0x10000000ULL; ur.size = (512ULL << 20);       // > 256 MiB max
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &ur, sizeof(ur)) == -22);

    // Valid selector 0x7d userptr import (read-only vertex/uniform buffer):
    ur.address = 0x10000000ULL; ur.size = 16384ULL; ur.flags = HMB_BO_GPU_READONLY; ur.handle = 0u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &ur, sizeof(ur)) == 0);
    uint32_t uptr_handle = ur.handle;
    CHECK(uptr_handle != 0u && c.userptr_imports == 1u);

    // Compat alias selector 0x7b also works:
    hmb_userptr_req_t ur2 = { 0x20000000ULL, 4096ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_COMPAT, &ur2, sizeof(ur2)) == 0);
    CHECK(ur2.handle != 0u && c.userptr_imports == 2u);

    // 4. Allocate IB BO & submit command buffer referencing IOSurface + userptr:
    //    Verify both cached imported BOs trigger cache flushes before submit!
    hmb_gem_new_req_t ib_bo = { 4096ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &ib_bo, sizeof(ib_bo)) == 0);

    hmb_submit_bo_t sbos[3] = {
        { HMB_SUBMIT_BO_READ,  ib_bo.handle, 0ULL },
        { HMB_SUBMIT_BO_READ,  uptr_handle,  0ULL },
        { HMB_SUBMIT_BO_WRITE, surf_handle,  0ULL },
    };
    hmb_submit_cmd_t scmd = { HMB_SUBMIT_CMD_BUF, 0u, 0u, 256u, 0u, 0u, 0ULL };
    hmb_gem_submit_req_t sub;
    memset(&sub, 0, sizeof(sub));
    sub.nr_bos = 3u;
    sub.nr_cmds = 1u;
    sub.bos  = (uint64_t)(uintptr_t)sbos;
    sub.cmds = (uint64_t)(uintptr_t)&scmd;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_SUBMIT, &sub, sizeof(sub)) == 0);
    CHECK(sub.fence == 1u && m.submits == 1u && m.last_ib_words == 64u);
    CHECK(m.flushes == 2u && c.cache_flushes == 2u);  // uptr + iosurface both flushed!

    // Writing to a HMB_BO_GPU_READONLY BO MUST be rejected with -13 (-EACCES):
    hmb_submit_bo_t sbos_ro_write[2] = {
        { HMB_SUBMIT_BO_READ,  ib_bo.handle, 0ULL },
        { HMB_SUBMIT_BO_WRITE, uptr_handle,  0ULL },
    };
    hmb_gem_submit_req_t sub_ro;
    memset(&sub_ro, 0, sizeof(sub_ro));
    sub_ro.nr_bos = 2u; sub_ro.nr_cmds = 1u;
    sub_ro.bos  = (uint64_t)(uintptr_t)sbos_ro_write;
    sub_ro.cmds = (uint64_t)(uintptr_t)&scmd;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_SUBMIT, &sub_ro, sizeof(sub_ro)) == -13);

    // Future unissued fence MUST be refused:
    hmb_wait_fence_req_t wf = { 99u, 0u, { 1, 0 }, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_WAIT_FENCE, &wf, sizeof(wf)) == -22);
    wf.fence = sub.fence;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_WAIT_FENCE, &wf, sizeof(wf)) == 0);

    // 5. Selector 0x7f: zero-copy PipaDisplay scanout hook waits for surface fence, flushes, & flips!
    uint32_t waits_before = m.waits;
    hmb_present_req_t pr;
    memset(&pr, 0, sizeof(pr));
    pr.handle = surf_handle;  // inherits PA 0x9e000000, 1800x2880, stride 7424
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_PRESENT_SCANOUT, &pr, sizeof(pr)) == 0);
    CHECK(m.waits == waits_before + 1u);
    CHECK(m.presents == 1u && c.scanout_presents == 1u);
    CHECK(m.last_present_pa == 0x9e000000ULL && m.last_present_w == 1800u &&
          m.last_present_h == 2880u && m.last_present_stride == 7424u);

    // Reject explicit PA >= 4 GiB (-75 EOVERFLOW) and missing display hook (-38 ENOSYS):
    memset(&pr, 0, sizeof(pr));
    pr.fb_pa = 0x100080000ULL; pr.width = 1800u; pr.height = 2880u; pr.stride = 7424u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_PRESENT_SCANOUT, &pr, sizeof(pr)) == -22);  // raw PA refused

    ops.present_phys = NULL;
    memset(&pr, 0, sizeof(pr));
    pr.handle = surf_handle;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_PRESENT_SCANOUT, &pr, sizeof(pr)) == -38);

    // Dedup refcount check: first GEM_CLOSE decrements import_refs (2 -> 1), second releases:
    uint32_t rel_before = m.releases;
    hmb_gem_close_req_t gc = { surf_handle, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &gc, sizeof(gc)) == 0);
    CHECK(m.releases == rel_before);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &gc, sizeof(gc)) == 0);
    CHECK(m.releases == rel_before + 1u);

    hmb_client_close(&c, &ops);
    CHECK(c.live_bos == 0u && c.open == 0u);
}

static int mock_alloc_fail(void *ctx, uint64_t sz, uint32_t fl, uint64_t *pa, void **tok) {
    (void)ctx; (void)sz; (void)fl; (void)pa; (void)tok;
    return -12;
}

static void test_iova_reclaim_and_userptr_overlap(void) {
    hmb_client_t c;
    hmb_client_init(&c);
    mock_bridge_t m;
    memset(&m, 0, sizeof(m));
    m.next_phys = 0x90000000ULL;
    hmb_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.ctx = &m;
    ops.alloc_bo = m_alloc_bo;
    ops.pin_userptr = m_pin_userptr;
    ops.release_bo = m_release_bo;

    // Allocate BO1 and BO2, close BO1, allocate BO3 of same size -> must reuse BO1's IOVA:
    hmb_gem_new_req_t n1 = { 65536ULL, 0u, 0u }, n2 = { 65536ULL, 0u, 0u }, n3 = { 65536ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &n1, sizeof(n1)) == 0);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &n2, sizeof(n2)) == 0);
    hmb_gem_info_req_t i1;
    memset(&i1, 0, sizeof(i1));
    i1.handle = n1.handle; i1.info = HMB_INFO_GET_IOVA;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_INFO, &i1, sizeof(i1)) == 0);
    uint64_t va_before_close = c.next_va;
    hmb_gem_close_req_t cl1 = { n1.handle, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &cl1, sizeof(cl1)) == 0);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &n3, sizeof(n3)) == 0);
    hmb_gem_info_req_t i3;
    memset(&i3, 0, sizeof(i3));
    i3.handle = n3.handle; i3.info = HMB_INFO_GET_IOVA;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_INFO, &i3, sizeof(i3)) == 0);
    CHECK(i3.value == i1.value && c.next_va == va_before_close);

    // Failed alloc_bo must roll back next_va instead of leaking IOVA space:
    uint64_t va_pre_fail = c.next_va;
    ops.alloc_bo = mock_alloc_fail;
    hmb_gem_new_req_t nf = { 65536ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &nf, sizeof(nf)) == -12);
    CHECK(c.next_va == va_pre_fail);
    ops.alloc_bo = m_alloc_bo;

    // Overlapping userptr ranges must be rejected with -16 (EBUSY):
    hmb_userptr_req_t u1 = { 0x10000000ULL, 16384ULL, 0u, 0u };
    hmb_userptr_req_t u2 = { 0x10002000ULL, 8192ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &u1, sizeof(u1)) == 0);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_USERPTR_IMPORT, &u2, sizeof(u2)) == -16);

    hmb_client_close(&c, &ops);
}

static int m_wait_fence_pending(void *ctx, uint32_t fence, uint64_t timeout_ns) {
    uint32_t *completed = (uint32_t *)ctx;
    (void)timeout_ns;
    return (fence <= *completed) ? 0 : -110;  // ETIMEDOUT if still in-flight
}

static int m_submit_seq(void *ctx, const uint64_t *iovas, const uint32_t *words, uint32_t n, uint32_t *fence_out) {
    (void)ctx; (void)iovas; (void)words; (void)n;
    static uint32_t seq = 10u;
    *fence_out = ++seq;
    return 0;
}

static int m_copy_from_user_direct(void *ctx, uint64_t ptr, void *dst, size_t len) {
    (void)ctx;
    memcpy(dst, (const void *)(uintptr_t)ptr, len);
    return 0;
}

static void test_dispatch_0x79_0x7a_quota_and_deferred_retire(void) {
    hmb_va_quota_mgr_t qm;
    hmb_va_quota_init(&qm);

    hmb_client_t c;
    hmb_client_init(&c);
    CHECK(hmb_client_attach_quota(&c, &qm, HMB_CLIENT_BACKGROUND) == 0);  // 16 MiB quota

    mock_bridge_t m;
    memset(&m, 0, sizeof(m));
    m.next_phys = 0x91000000ULL;
    uint32_t hw_completed_fence = 0u;

    hmb_ops_t ops;
    memset(&ops, 0, sizeof(ops));
    ops.ctx = &m;
    ops.alloc_bo = m_alloc_bo;
    ops.release_bo = m_release_bo;
    ops.submit_ibs = m_submit_seq;
    ops.copy_from_user = m_copy_from_user_direct;

    // 1. Selector 0x79 (HMB_SEL_SHADER_CACHE_V3) via hmb_client_dispatch()
    const uint8_t ir[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    hmb_shader_cache_v3_hdr_t sh;
    memset(&sh, 0, sizeof(sh));
    sh.magic = HMB_SHADER_CACHE_V3_MAGIC;
    sh.version = HMB_SHADER_CACHE_V3_VERSION;
    sh.gpu_id = HMB_A650_CHIP_ID;
    sh.payload_bytes = sizeof(ir);
    sh.pipeline_hash = hmb_shader_hash64(ir, sizeof(ir));
    sh.flags = 1u;
    sh.payload_checksum = hmb_shader_payload_checksum(ir, sizeof(ir));
    sh.header_checksum = hmb_shader_hdr_checksum(&sh);

    uint8_t wire[sizeof(sh) + sizeof(ir)];
    memcpy(wire, &sh, sizeof(sh));
    memcpy(wire + sizeof(sh), ir, sizeof(ir));
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_SHADER_CACHE_V3, &sh, sizeof(sh)) == 0);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_SHADER_CACHE_V3, wire, sizeof(wire)) == 0);
    wire[sizeof(sh) + 3] ^= 0x55u;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_SHADER_CACHE_V3, wire, sizeof(wire)) == -6);

    // 2. Selector 0x7a (HMB_SEL_GMEM_PLAN) via hmb_client_dispatch()
    uint8_t gbuf[12u + sizeof(hmb_a650_gmem_plan_t)];
    memset(gbuf, 0, sizeof(gbuf));
    uint32_t gin[3] = { 1800u, 2880u, 4u };
    memcpy(gbuf, gin, sizeof(gin));
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GMEM_PLAN, gbuf, sizeof(gbuf)) == 0);
    hmb_a650_gmem_plan_t gp;
    memcpy(&gp, gbuf + 12u, sizeof(gp));
    CHECK(gp.tile_w > 0u && (gp.tile_w % HMB_A650_TILE_ALIGN_W) == 0u);
    CHECK(gp.tile_h > 0u && (gp.tile_h % HMB_A650_TILE_ALIGN_H) == 0u);
    CHECK(gp.gmem_bytes_used <= HMB_A650_GMEM_BYTES);

    // 3. VA quota enforcement inside HMB_SEL_GEM_NEW (background client = 16 MiB cap)
    hmb_gem_new_req_t b1 = { 12ULL * 1024ULL * 1024ULL, 0u, 0u };
    hmb_gem_new_req_t b2 = {  8ULL * 1024ULL * 1024ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &b1, sizeof(b1)) == 0);
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &b2, sizeof(b2)) == -12);  // exceeds 16 MiB

    // 4. Deferred t970-bo-safe BO retirement inside HMB_SEL_GEM_CLOSE + HMB_SEL_GEM_SUBMIT + HMB_SEL_WAIT_FENCE
    // Allocate a second small BO so handle >= 2 (verifies .flags and .handle are NOT swapped!).
    hmb_gem_new_req_t b_small = { 4096ULL, 0u, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &b_small, sizeof(b_small)) == 0);
    CHECK(b_small.handle >= 2u && b_small.handle != HMB_SUBMIT_BO_READ);
    hmb_submit_bo_t sbo_small = { .flags = HMB_SUBMIT_BO_READ, .handle = b_small.handle, .presumed = 0ULL };
    hmb_submit_cmd_t scmd_small = { HMB_SUBMIT_CMD_BUF, 0u, 0u, 16u, 0u, 0u, 0ULL };
    hmb_gem_submit_req_t sub_small;
    memset(&sub_small, 0, sizeof(sub_small));
    sub_small.nr_bos = 1u; sub_small.nr_cmds = 1u;
    sub_small.bos = (uint64_t)(uintptr_t)&sbo_small;
    sub_small.cmds = (uint64_t)(uintptr_t)&scmd_small;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_SUBMIT, &sub_small, sizeof(sub_small)) == 0);
    // Close b_small after completing its fence so only b1 remains for deferred-retire test:
    hmb_client_mark_fence_complete(&c, sub_small.fence);
    hmb_gem_close_req_t cl_small = { b_small.handle, 0u };
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_CLOSE, &cl_small, sizeof(cl_small)) == 0);

    hmb_submit_bo_t sbo = { .flags = HMB_SUBMIT_BO_READ, .handle = b1.handle, .presumed = 0ULL };
    hmb_submit_cmd_t scmd = { HMB_SUBMIT_CMD_BUF, 0u, 0u, 16u, 0u, 0u, 0ULL };
    hmb_gem_submit_req_t sub;
    memset(&sub, 0, sizeof(sub));
    sub.nr_bos = 1u; sub.nr_cmds = 1u;
    sub.bos = (uint64_t)(uintptr_t)&sbo;
    sub.cmds = (uint64_t)(uintptr_t)&scmd;
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_SUBMIT, &sub, sizeof(sub)) == 0);
    CHECK(sub.fence > 0u);

    // Switch wait_fence to pending (hw_completed_fence = 0 < sub.fence):
    hmb_ops_t ops_wait = ops;
    ops_wait.ctx = &hw_completed_fence;
    ops_wait.wait_fence = m_wait_fence_pending;
    ops_wait.release_bo = NULL;

    // Close b1 while in-flight -> MUST defer retirement (live_bos stays 1, deferred_retires == 1)
    hmb_gem_close_req_t cl = { b1.handle, 0u };
    CHECK(hmb_client_dispatch(&c, &ops_wait, HMB_SEL_GEM_CLOSE, &cl, sizeof(cl)) == 0);
    CHECK(c.deferred_retires == 1u && c.live_bos == 1u);

    // Re-submitting a retiring BO MUST be rejected with -2 (ENOENT)
    CHECK(hmb_client_dispatch(&c, &ops_wait, HMB_SEL_GEM_SUBMIT, &sub, sizeof(sub)) == -2);

    // Complete fence via HMB_SEL_WAIT_FENCE -> MUST reap retired BO and free VA quota!
    hw_completed_fence = sub.fence;
    hmb_wait_fence_req_t wf;
    memset(&wf, 0, sizeof(wf));
    wf.fence = sub.fence;
    CHECK(hmb_client_dispatch(&c, &ops_wait, HMB_SEL_WAIT_FENCE, &wf, sizeof(wf)) == 0);
    CHECK(c.reaped_retires == 1u && c.live_bos == 0u);
    CHECK(qm.client_used[c.va_quota_cid] == 0ULL);

    // Now 8 MiB allocation succeeds because quota was released!
    CHECK(hmb_client_dispatch(&c, &ops, HMB_SEL_GEM_NEW, &b2, sizeof(b2)) == 0);
    hmb_client_close(&c, &ops);
    CHECK(qm.active_clients == 0u && qm.allocated_bytes == 0ULL);
}

int main(void) {
    test_backend_gating();
    test_params_and_gem_lifecycle();
    test_iosurface_userptr_submit_and_scanout();
    test_iova_reclaim_and_userptr_overlap();
    test_dispatch_0x79_0x7a_quota_and_deferred_retire();
    puts("PASS: pipa hakios-metal kernel bridge (opt-in gating, a650 params, 0x79/0x7a/0x7d/0x7e/0x7f dispatch, VA quota, t970-bo-safe deferred retire)");

    // Per-process SMMU TTBR0 & CP_SMMU_TABLE_UPDATE (0x53) tests:
    hmb_pt_manager_t ptm;
    hmb_pt_mgr_init(&ptm);
    uint32_t asid1 = 0u, asid2 = 0u;
    CHECK(hmb_pt_create(&ptm, 1001u, 0x88000000ULL, &asid1) == 0 && asid1 == 1u);
    CHECK(hmb_pt_create(&ptm, 1002u, 0x89000000ULL, &asid2) == 0 && asid2 == 2u);
    CHECK(hmb_pt_create(&ptm, 1003u, 0x89000080ULL, &asid2) == -22);  // Misaligned TTBR0 rejected
    uint32_t sw_words[8];
    uint32_t sw_n = 0u;
    CHECK(hmb_pt_emit_switch_pm4(&ptm, asid1, sw_words, 8u, &sw_n) == 0 && sw_n == 7u);
    CHECK(((sw_words[2] >> 16) & 0x7Fu) == HMB_CP_SMMU_TABLE_UPDATE);
    CHECK(sw_words[3] == 0x88000000u && (sw_words[4] >> 16) == asid1 && sw_words[5] == 1001u);
    // Same-ASID switch is a 0-word no-op:
    CHECK(hmb_pt_emit_switch_pm4(&ptm, asid1, sw_words, 8u, &sw_n) == 0 && sw_n == 0u);
    CHECK(ptm.switches_emitted == 1u && ptm.switches_skipped == 1u);
    CHECK(hmb_pt_destroy(&ptm, asid1) == 0 && ptm.active_asid == 0u);
    return 0;
}
