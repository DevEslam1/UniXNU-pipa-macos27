// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Host test for A650SubAlloc (zero-syscall slab/ring sub-allocator with fence retirement).
#include "A650SubAlloc.h"
#include "HakiosMetalBridgeBoard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

typedef struct mock_ctx {
    uint32_t next_handle;
    uint64_t next_iova;
    uint32_t userptr_calls;
    uint32_t close_calls;
} mock_ctx_t;

static int mock_call(void *ctx, uint32_t sel, void *buf, size_t sz) {
    mock_ctx_t *mc = (mock_ctx_t *)ctx;
    if (sel == PIPA_HM_SEL_GET_PARAM && sz >= sizeof(hmb_param_req_t)) {
        hmb_param_req_t *p = (hmb_param_req_t *)buf;
        if (p->param == HMB_PARAM_GPU_ID) p->value = 650u;
        else if (p->param == HMB_PARAM_CHIP_ID) p->value = A650_CHIP_ID;
        else if (p->param == HMB_PARAM_GMEM_SIZE) p->value = 0x00120000u;
        else if (p->param == HMB_PARAM_MAX_FREQ) p->value = A650_MAX_FREQ_HZ;
        else if (p->param == HMB_PARAM_HIGHEST_BANK_BIT) p->value = A650_HIGHEST_BANK_BIT;
        else if (p->param == HMB_PARAM_UBWC_SWIZZLE) p->value = A650_UBWC_SWIZZLE;
        else if (p->param == HMB_PARAM_MACROTILE_MODE) p->value = A650_MACROTILE_MODE;
        else p->value = 0u;
        return 0;
    }
    if (sel == PIPA_HM_SEL_SUBMITQUEUE_NEW && sz >= sizeof(hmb_submitqueue_req_t)) {
        ((hmb_submitqueue_req_t *)buf)->id = 1u;
        return 0;
    }
    if (sel == PIPA_HM_SEL_SUBMITQUEUE_CLOSE) {
        return 0;
    }
    if (sel == PIPA_HM_SEL_USERPTR_IMPORT && sz >= sizeof(hmb_userptr_req_t)) {
        hmb_userptr_req_t *u = (hmb_userptr_req_t *)buf;
        mc->userptr_calls++;
        u->handle = ++mc->next_handle;
        return 0;
    }
    if (sel == PIPA_HM_SEL_GEM_INFO && sz >= sizeof(hmb_gem_info_req_t)) {
        hmb_gem_info_req_t *gi = (hmb_gem_info_req_t *)buf;
        gi->value = mc->next_iova;
        mc->next_iova += 0x10000ULL;
        return 0;
    }
    if (sel == PIPA_HM_SEL_GEM_CLOSE && sz >= sizeof(hmb_gem_close_req_t)) {
        mc->close_calls++;
        return 0;
    }
    return 0;
}

int main(void) {
    mock_ctx_t mc = { .next_handle = 0u, .next_iova = 0x30000000ULL, .userptr_calls = 0u, .close_calls = 0u };
    pipa_hm_transport_t tr = { .ctx = &mc, .call = mock_call };
    pipa_hm_device_t dev;
    CHECK(pipa_hm_device_open(&dev, &tr) == 0);

    a650_suballoc_t sa;
    // Use 16 KiB slabs (max 2 slabs) to exercise fast-path, slab growth, and fence recycling.
    CHECK(a650_suballoc_init(&sa, &dev, 16384u, 2u) == 0);

    // 1. Allocate 100 texture descriptors (44 bytes, 64B aligned) -> strictly 1 userptr syscall!
    a650_suballoc_slice_t sl;
    uint64_t prev_iova = 0ULL;
    for (int i = 0; i < 100; ++i) {
        CHECK(a650_suballoc_alloc(&sa, sizeof(a650_tex_desc_t), 64u, &sl) == 0);
        CHECK((sl.gpu_iova & 63ULL) == 0ULL);
        CHECK(sl.cpu_ptr != NULL && sl.bo.handle != 0u);
        if (i > 0) CHECK(sl.gpu_iova >= prev_iova + 64ULL);
        prev_iova = sl.gpu_iova;
    }
    CHECK(mc.userptr_calls == 1u);
    CHECK(sa.slab_count == 1u);

    // 2. Tag slab 0 with fence 10 and fill past 16 KiB -> grows to slab 1 (2nd userptr syscall).
    a650_suballoc_mark_fence(&sa, 10u);
    CHECK(a650_suballoc_alloc(&sa, 12000u, 256u, &sl) == 0);
    CHECK(sa.slab_count == 2u && sl.slab_index == 1u && (sl.gpu_iova & 255ULL) == 0ULL);
    CHECK(mc.userptr_calls == 2u);

    // 3. Before fence 10 retires, another 12000B allocation returns -ENOMEM (-12).
    CHECK(a650_suballoc_alloc(&sa, 12000u, 256u, &sl) == -12);

    // 4. Retire fence 10 -> slab 0 resets and is recycled with ZERO new syscalls!
    CHECK(a650_suballoc_retire_fence(&sa, 10u) == 1u);
    CHECK(a650_suballoc_alloc(&sa, 12000u, 256u, &sl) == 0);
    CHECK(sl.slab_index == 0u && sl.offset == 0u && sa.slab_recycles == 1u);
    CHECK(mc.userptr_calls == 2u);

    // 5. Reject non-power-of-2 alignment or oversized request.
    CHECK(a650_suballoc_alloc(&sa, 64u, 48u, &sl) == -22);
    CHECK(a650_suballoc_alloc(&sa, 32768u, 64u, &sl) == -22);

    a650_suballoc_destroy(&sa);
    CHECK(sa.slab_count == 0u && mc.close_calls == 2u);
    pipa_hm_device_close(&dev);
    puts("PASS: A650SubAllocTests (zero-syscall 64B/256B suballoc, slab growth, fence recycle, clean teardown)");
    return 0;
}
