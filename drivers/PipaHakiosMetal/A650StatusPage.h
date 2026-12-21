// SPDX-License-Identifier: BSD-2-Clause-Patent
// Zero-syscall Read-Only Shared StatusPage ('STAT' / 'ADRS') for Adreno 650 Direct Metal.
// Byte-for-byte ABI match with `UniXNU/NativeMetal/rust/backend-xnu-adreno/src/abi.rs`
// (`NativeAdrenoSharedStatus`, 64 bytes = 1 ARM64 cacheline).
#ifndef PIPA_A650_STATUS_PAGE_H
#define PIPA_A650_STATUS_PAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A650_STATUS_PAGE_MEMORY_TYPE    0x53544154u  /* 'STAT' */
#define A650_STATUS_PAGE_MAGIC          0x41445253u  /* 'ADRS' */
#define A650_STATUS_PAGE_VERSION        1u

#define A650_STATUS_FLAG_IRQ_RETIRE     (1u << 0)
#define A650_STATUS_FLAG_POISONED       (1u << 1)
#define A650_STATUS_FLAG_PREEMPTION     (1u << 2)

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t seq;             /* seqlock: odd while kernel updates, even when consistent */
    uint32_t flags;
    uint32_t submitted;
    uint32_t global_retired;
    uint32_t ring_retired[2];
    uint32_t fault_epoch;
    uint32_t suspends;
    uint32_t recovery_epoch;
    uint32_t reserved[5];
} a650_shared_status_page_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(a650_shared_status_page_t) == 64u, "StatusPage must be 64B (NativeMetal ABI)");
#endif

/* Kernel-side writer helpers (single writer under ring lock). */
void a650_status_page_init(a650_shared_status_page_t *page, uint32_t flags);
void a650_status_page_publish(a650_shared_status_page_t *page,
                              uint32_t submitted,
                              uint32_t global_retired,
                              uint32_t ring0_retired,
                              uint32_t ring1_retired,
                              uint32_t fault_epoch,
                              uint32_t recovery_epoch,
                              uint32_t flags);

/* Userland lock-free seqlock snapshot reader (zero syscall!). */
int a650_status_page_read(const a650_shared_status_page_t *page,
                          a650_shared_status_page_t *snapshot_out);

/* Returns 1 if `fence` is already retired according to the mapped RO StatusPage, 0 otherwise. */
int a650_status_page_fence_retired(const a650_shared_status_page_t *page, uint32_t fence);

#ifdef __cplusplus
}
#endif

#endif /* PIPA_A650_STATUS_PAGE_H */
