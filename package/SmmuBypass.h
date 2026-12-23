// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pass-through stream mapping in the firmware-managed apps SMMU, for a device whose DMA must reach physical memory
// (not a page-table mapping, not an Adreno context). This is the sequence Linux's qcom_smmu bypass quirk describes and the
// UFS driver already uses on this board (docs/native-ufs.md): the last context bank (SCTLR=0, CBAR.TYPE=S1_TRANS_S2_BYPASS,
// CBA2R.VA64=1) is shared by every bypass stream; a stream maps to it with S2CR TYPE=TRANSLATE (a TYPE=BYPASS S2CR reads
// back as FAULT on this firmware) and S2CR is written before SMR. Unlike the UFS planner this one lets several streams share
// the bank. Pure planning/configuration over register callbacks; host-tested by TouchBoardTests.c.
// UniXNU-sheng's, unchanged, for pipa's QUP wrapper 0 stream 0x5a3 when its SPI engine's FIFO is disabled. pipa's apps SMMU (128
// global pages and 74 context banks, 0xca000 bytes, read on the tablet 2026-10-23) passes the geometry check written for sheng's;
// its top bank (73) was free of other streams then.
#ifndef SHENG_SMMU_BYPASS_H
#define SHENG_SMMU_BYPASS_H
#include <stdint.h>

struct smmu_io {
    void *ctx;
    uint32_t (*rd)(void *ctx, unsigned offset);
    void (*wr)(void *ctx, unsigned offset, uint32_t value);   // must complete an MMIO barrier before returning
};
struct smmu_plan {
    unsigned slot, bank, pages;
    int reuse;               // the stream already maps to the bank
    int bank_ready;          // another stream (or an earlier run) already left the bank in bypass state
    const char *error;
};
static inline unsigned smmu_bits(unsigned code) {
    switch (code) {case 0: return 32; case 1: return 36; case 2: return 40; case 3: return 42; case 4: return 44; case 5: return 48; default: return 0;}
}
// dma/bytes: the physical range the device will access; refused when it exceeds the input, output or intermediate width.
static inline struct smmu_plan smmu_plan_bypass(const struct smmu_io *io, uint16_t stream, uint64_t dma, uint64_t bytes) {
    struct smmu_plan p = {0xffffffffu, 0, 0, 0, 0, 0};
    uint32_t idr0 = io->rd(io->ctx, 0x20), idr1 = io->rd(io->ctx, 0x24), idr2 = io->rd(io->ctx, 0x28);
    unsigned count = idr0 & 255;
    if (!(idr0 & (1u << 30)) || !(idr2 & (1u << 12))) {p.error = "SMMU AArch64 stage 1 unsupported"; return p;}
    for (unsigned shift = 0; shift <= 8; shift += 4) {
        unsigned bits = smmu_bits((idr2 >> shift) & 15);
        if (!bits || !bytes || dma >= (1ull << bits) || bytes > (1ull << bits) - dma) {p.error = "DMA exceeds SMMU address width"; return p;}
    }
    unsigned banks = idr1 & 255;
    p.pages = 1u << (((idr1 >> 28) & 7) + 1);
    if ((idr1 >> 31) || !count || p.pages > 128 || banks < 2 || banks > 128 || (p.pages + banks) * 4096u > 0xd0000u) {
        p.error = "unsupported SMMU geometry"; return p;
    }
    if (count > 128) count = 128;   // the firmware's reliably accessible groups only
    p.bank = banks - 1;
    unsigned matches = 0, sharing = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t smr = io->rd(io->ctx, 0x800 + 4 * i);
        if (!(smr & 0x80000000u)) {if (p.slot == 0xffffffffu) p.slot = i; continue;}
        uint32_t s2cr = io->rd(io->ctx, 0xc00 + 4 * i);
        uint32_t mask = (smr >> 16) & 0x7fff;
        int ourBank = ((s2cr >> 16) & 3) == 0 && (s2cr & 255) == p.bank;
        if (((smr ^ stream) & 0xffff & ~mask) == 0) {
            if (++matches > 1 || mask || !ourBank) {p.slot = i; p.error = "conflicting stream mapping"; return p;}
            p.reuse = 1; p.slot = i;
        } else if (ourBank) {
            ++sharing;
        }
    }
    uint32_t sctlr = io->rd(io->ctx, (p.pages + p.bank) * 4096u);
    uint32_t cbar = io->rd(io->ctx, 0x1000 + 4 * p.bank), cba2r = io->rd(io->ctx, 0x1800 + 4 * p.bank);
    p.bank_ready = (sctlr == 0 && cbar == 0x10000 && (cba2r & ~1u) == 0 && (cba2r & 1u));
    if ((sctlr & 1) || ((sharing || p.reuse) && !p.bank_ready)) {p.error = "reserved context bank is not a bypass bank"; return p;}
    if (p.slot == 0xffffffffu) p.error = "no free stream-match group";
    return p;
}
static inline const char *smmu_configure_bypass(const struct smmu_io *io, const struct smmu_plan *p, uint16_t stream) {
    if (p->error) return p->error;
    unsigned cb = (p->pages + p->bank) * 4096u;
    if (!p->bank_ready) {
        io->wr(io->ctx, cb, 0);
        io->wr(io->ctx, 0x1800 + 4 * p->bank, 1);
        io->wr(io->ctx, 0x1000 + 4 * p->bank, 0x10000);
    }
    if (io->rd(io->ctx, cb) != 0 || io->rd(io->ctx, 0x1800 + 4 * p->bank) != 1 || io->rd(io->ctx, 0x1000 + 4 * p->bank) != 0x10000)
        return "SMMU bypass bank readback";
    if (!p->reuse) {
        io->wr(io->ctx, 0xc00 + 4 * p->slot, p->bank);
        if (io->rd(io->ctx, 0xc00 + 4 * p->slot) != p->bank) return "SMMU stream context readback";
        io->wr(io->ctx, 0x800 + 4 * p->slot, 0x80000000u | stream);
    }
    if (io->rd(io->ctx, 0x800 + 4 * p->slot) != (0x80000000u | stream) || io->rd(io->ctx, 0xc00 + 4 * p->slot) != p->bank)
        return "SMMU stream mapping readback";
    return 0;
}

// SM8250 Platform DMA window & IOVA alignment helpers.
//   - DMA ceiling: 0xE0000000ULL (maakiopus/linux-pipa-patches 0088-media-venus-add-SM8250-secure-CP-layout.patch,
//     core.c sm8250_res.dma_mask = 0xe0000000 - 1).
//   - Large IOVA alignment cap: 2 MiB (9 + PAGE_SHIFT = 21) restricted to qcom,sm8250-venus only
//     (0200-iommu-restrict-large-IOVA-alignment-workaround-to-SM.patch). Other DMA devices retain natural alignment.
//   - Non-coherent DMA metadata key: "dma-noncoherent" (patches/xnu-12377/11-iodmacommand-dma-noncoherent.patch).
#define SM8250_DMA_ADDR_LIMIT           0xe0000000ULL
#define SM8250_DMA_MASK                 (SM8250_DMA_ADDR_LIMIT - 1ULL)
#define SM8250_DMA_PAGE_SIZE            4096ULL
#define SM8250_IOVA_MAX_ALIGN_SHIFT     21u
#define SM8250_IOVA_MAX_ALIGN_BYTES     (1ULL << SM8250_IOVA_MAX_ALIGN_SHIFT)

static inline const char *smmu_dma_noncoherent_key(void) {
    return "dma-noncoherent";
}

static inline int sm8250_dma_window_valid(uint64_t dma_addr, uint64_t bytes,
                                          uint64_t limit, uint64_t page_align) {
    if (!bytes || !limit || dma_addr >= limit) return 0;
    if (bytes > limit - dma_addr) return 0;
    if (page_align > 1ULL) {
        if ((page_align & (page_align - 1ULL)) != 0ULL) return 0;
        if ((dma_addr & (page_align - 1ULL)) != 0ULL) return 0;
    }
    return 1;
}

static inline uint64_t sm8250_iova_align_bytes(uint64_t size, int is_sm8250_venus) {
    if (size <= SM8250_DMA_PAGE_SIZE) return SM8250_DMA_PAGE_SIZE;
    uint64_t align = SM8250_DMA_PAGE_SIZE;
    uint64_t cap = is_sm8250_venus ? SM8250_IOVA_MAX_ALIGN_BYTES : (1ULL << 62);
    while (align < size && align < cap) {
        align <<= 1;
    }
    return align;
}

static inline int smmu_bank_index_valid(unsigned bank, unsigned num_banks, unsigned global_pages) {
    if (num_banks < 2u || num_banks > 128u || bank >= num_banks) return 0;
    if (global_pages == 0u || global_pages > 128u) return 0;
    if ((global_pages + num_banks) * 4096u > 0xd0000u) return 0;
    return 1;
}

static inline int smmu_sid_collision(uint32_t smr_a, uint32_t smr_b) {
    if (!(smr_a & 0x80000000u) || !(smr_b & 0x80000000u)) return 0;
    uint32_t id_a = smr_a & 0x7fffu;
    uint32_t id_b = smr_b & 0x7fffu;
    uint32_t mask_a = (smr_a >> 16) & 0x7fffu;
    uint32_t mask_b = (smr_b >> 16) & 0x7fffu;
    uint32_t common_bits = ~(mask_a | mask_b) & 0x7fffu;
    return ((id_a ^ id_b) & common_bits) == 0u;
}

static inline const char *smmu_validate_bypass_bank(const struct smmu_io *io,
                                                    unsigned bank,
                                                    unsigned num_banks,
                                                    unsigned global_pages) {
    if (!io || !io->rd) return "SMMU io callbacks missing";
    if (!smmu_bank_index_valid(bank, num_banks, global_pages)) return "SMMU bank index out of bounds";
    unsigned cb = (global_pages + bank) * 4096u;
    uint32_t sctlr = io->rd(io->ctx, cb);
    uint32_t cbar  = io->rd(io->ctx, 0x1000u + 4u * bank);
    uint32_t cba2r = io->rd(io->ctx, 0x1800u + 4u * bank);
    if (sctlr != 0u) return "SMMU bypass bank SCTLR nonzero";
    if (cbar != 0x10000u) return "SMMU bypass bank CBAR mismatch";
    if ((cba2r & ~1u) != 0u || (cba2r & 1u) == 0u) return "SMMU bypass bank CBA2R not VA64";
    return 0;
}
#endif
