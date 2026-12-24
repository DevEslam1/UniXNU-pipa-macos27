// SPDX-License-Identifier: BSD-2-Clause-Patent
// Lock-free seqlock RO StatusPage writer & reader (exact 64B NativeMetal ABI).
#include "A650StatusPage.h"
#include <string.h>

void a650_status_page_init(a650_shared_status_page_t *page, uint32_t flags) {
    if (!page) return;
    memset(page, 0, sizeof(*page));
    page->magic = A650_STATUS_PAGE_MAGIC;
    page->version = A650_STATUS_PAGE_VERSION;
    page->flags = flags;
    __atomic_store_n(&page->seq, 0u, __ATOMIC_RELEASE);
}

void a650_status_page_publish(a650_shared_status_page_t *page,
                              uint32_t submitted,
                              uint32_t global_retired,
                              uint32_t ring0_retired,
                              uint32_t ring1_retired,
                              uint32_t fault_epoch,
                              uint32_t recovery_epoch,
                              uint32_t flags) {
    if (!page) return;
    uint32_t s = __atomic_load_n(&page->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&page->seq, s + 1u, __ATOMIC_RELEASE); /* odd = writing */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    page->flags = flags;
    page->submitted = submitted;
    page->global_retired = global_retired;
    page->ring_retired[0] = ring0_retired;
    page->ring_retired[1] = ring1_retired;
    page->fault_epoch = fault_epoch;
    page->recovery_epoch = recovery_epoch;
    __atomic_store_n(&page->seq, s + 2u, __ATOMIC_RELEASE); /* even = stable */
}

int a650_status_page_read(const a650_shared_status_page_t *page,
                          a650_shared_status_page_t *snapshot_out) {
    if (!page || !snapshot_out) return -22;
    for (unsigned attempt = 0; attempt < 64u; ++attempt) {
        uint32_t s1 = __atomic_load_n(&page->seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) continue; /* writer active */
        memcpy(snapshot_out, page, sizeof(*snapshot_out));
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t s2 = __atomic_load_n(&page->seq, __ATOMIC_ACQUIRE);
        if (s1 == s2) {
            if (snapshot_out->magic != A650_STATUS_PAGE_MAGIC ||
                snapshot_out->version != A650_STATUS_PAGE_VERSION) {
                return -22;
            }
            return 0;
        }
    }
    return -11; /* -EAGAIN */
}

int a650_status_page_fence_retired(const a650_shared_status_page_t *page, uint32_t fence) {
    if (!page || fence == 0u) return 0;
    a650_shared_status_page_t snap;
    if (a650_status_page_read(page, &snap) != 0) return 0;
    if (snap.flags & A650_STATUS_FLAG_POISONED) return 1;
    return (int32_t)(snap.global_retired - fence) >= 0;
}
