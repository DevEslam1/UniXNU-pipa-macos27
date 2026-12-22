// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exhaustive host-compilable C11 unit test suite for Tier 2 Trap-Once Dynamic In-Place Code Patcher
// (`SwPacPatcherBoard.h`). Covers every ARMv8.3-A PAC opcode, exact ARMv8.2-A rewrite bit-patterns,
// all 10-bit signed LDRAA/LDRAB immediate boundary cases (W=0 and W=1), constrained-unpredictable
// rejection, strict refusal of ERETAA/B, PACGA, FJCVTZS, unallocated encodings, and non-canonical
// (QARMA) mode, PAR_EL1 Normal vs Device/Fault/DRAM-bounds validation, atomic CAS verification,
// concurrent SMP benign-race handling, and D/I-cache sync sequencing.
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "SwPacPatcherBoard.h"

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static uint32_t enc_ldraa_b(uint32_t m_bit, int32_t simm10, uint32_t w_bit, uint32_t rn, uint32_t rt) {
    uint32_t raw10 = ((uint32_t)simm10) & 0x3ffu;
    uint32_t s_bit = (raw10 >> 9) & 1u;
    uint32_t imm9  = raw10 & 0x1ffu;
    return 0xf8200400u | (m_bit << 23) | (s_bit << 22) | (imm9 << 12) | (w_bit << 11) | (rn << 5) | rt;
}

static void test_ret_br_blr_rewrites(void) {
    swpac_rewrite_plan_t p;

    // RETAA / RETAB -> RET (0xD65F03C0)
    CHECK(swpac_compute_rewrite(0xd65f0bffu, 1, &p) == SWPAC_PATCH_OK);
    CHECK(p.new_insn == 0xd65f03c0u && p.kind == SWPAC_RW_RET);
    CHECK(swpac_compute_rewrite(0xd65f0fffu, 1, &p) == SWPAC_PATCH_OK);
    CHECK(p.new_insn == 0xd65f03c0u && p.kind == SWPAC_RW_RET);
    // Unallocated RETAA variant (Rn != 31 or Rm != 31) MUST refuse!
    CHECK(swpac_compute_rewrite(0xd65f0be0u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd65f0bfeu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);

    // BRAAZ / BRABZ / BRAA / BRAB -> BR Xn (all 32 Rn values)
    for (uint32_t rn = 0; rn < 32u; ++rn) {
        uint32_t exp_br = 0xd61f0000u | (rn << 5);
        CHECK(swpac_compute_rewrite(0xd61f081fu | (rn << 5), 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_br && p.kind == SWPAC_RW_BR && p.rn == rn);
        CHECK(swpac_compute_rewrite(0xd61f0c1fu | (rn << 5), 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_br && p.kind == SWPAC_RW_BR);
        CHECK(swpac_compute_rewrite(0xd71f0800u | (rn << 5) | ((rn + 7u) & 31u), 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_br && p.kind == SWPAC_RW_BR);
        CHECK(swpac_compute_rewrite(0xd71f0c00u | (rn << 5) | 31u, 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_br && p.kind == SWPAC_RW_BR);
    }
    // Unallocated BRAAZ with Rm != 31 MUST refuse!
    CHECK(swpac_compute_rewrite(0xd61f0900u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);

    // BLRAAZ / BLRABZ / BLRAA / BLRAB -> BLR Xn (all 32 Rn values)
    for (uint32_t rn = 0; rn < 32u; ++rn) {
        uint32_t exp_blr = 0xd63f0000u | (rn << 5);
        CHECK(swpac_compute_rewrite(0xd63f081fu | (rn << 5), 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_blr && p.kind == SWPAC_RW_BLR && p.rn == rn);
        CHECK(swpac_compute_rewrite(0xd63f0c1fu | (rn << 5), 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_blr && p.kind == SWPAC_RW_BLR);
        CHECK(swpac_compute_rewrite(0xd73f0800u | (rn << 5) | 17u, 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_blr && p.kind == SWPAC_RW_BLR);
        CHECK(swpac_compute_rewrite(0xd73f0c00u | (rn << 5) | 31u, 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == exp_blr && p.kind == SWPAC_RW_BLR);
    }
    // Unallocated BLRAAZ with Rm != 31 MUST refuse!
    CHECK(swpac_compute_rewrite(0xd63f0901u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
}

static void test_pac_aut_xpac_and_refusals(void) {
    swpac_rewrite_plan_t p;

    // PACIA/B/DA/B & AUTIA/B/DA/B -> NOP
    const uint32_t pac_2op[4] = { 0xdac10020u, 0xdac107e0u, 0xdac10820u, 0xdac10c20u };
    const uint32_t aut_2op[4] = { 0xdac11020u, 0xdac117e0u, 0xdac11820u, 0xdac11c20u };
    for (int i = 0; i < 4; ++i) {
        CHECK(swpac_compute_rewrite(pac_2op[i], 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_PAC);
        CHECK(swpac_compute_rewrite(aut_2op[i], 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_AUT);
    }

    // PACIZA/B/DZA/B & AUTIZA/B/DZA/B & XPACI/D (Rn==31) -> NOP
    const uint32_t pac_1op[4] = { 0xdac123e0u, 0xdac127e1u, 0xdac12be2u, 0xdac12fe3u };
    const uint32_t aut_1op[4] = { 0xdac133e0u, 0xdac137e1u, 0xdac13be2u, 0xdac13fe3u };
    for (int i = 0; i < 4; ++i) {
        CHECK(swpac_compute_rewrite(pac_1op[i], 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_PAC);
        CHECK(swpac_compute_rewrite(aut_1op[i], 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_AUT);
    }
    CHECK(swpac_compute_rewrite(0xdac143e0u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_XPAC);
    CHECK(swpac_compute_rewrite(0xdac147fdu, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_XPAC);

    // Unallocated PACIZ*/AUTIZ*/XPAC* with Rn != 31 MUST refuse!
    CHECK(swpac_compute_rewrite(0xdac12000u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xdac13020u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xdac14000u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xdac14be0u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);

    // Strictly refused ARMv8.3+ opcodes: ERETAA, ERETAB, PACGA, FJCVTZS
    CHECK(swpac_compute_rewrite(SWPAC_INSN_ERETAA, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(SWPAC_INSN_ERETAB, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0x9ac23020u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // PACGA x0, x1, x2
    CHECK(swpac_compute_rewrite(0x1e7e0020u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // FJCVTZS w0, d1

    // Ordinary non-PAC instructions & HINT PAC instructions MUST NOT be rewritten
    CHECK(swpac_compute_rewrite(SWPAC_INSN_NOP, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd503233fu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // PACIASP (HINT)
    CHECK(swpac_compute_rewrite(0x910003fdu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // MOV x29, sp

    // Strictly refuse ANY rewrite when canonical_mode == 0 (QARMA / non-canonical mode)!
    CHECK(swpac_compute_rewrite(SWPAC_INSN_RETAA, 0, &p) == SWPAC_PATCH_ERR_MODE);
    CHECK(swpac_compute_rewrite(0xdac10020u, 0, &p) == SWPAC_PATCH_ERR_MODE);
    CHECK(swpac_compute_rewrite(enc_ldraa_b(0u, 0, 0u, 1u, 0u), 0, &p) == SWPAC_PATCH_ERR_MODE);
}

static void test_ldraa_ldrab_exhaustive_bounds(void) {
    swpac_rewrite_plan_t p;

    // Exhaustively test EVERY single 10-bit signed offset [-512, +511] for both W=0 and W=1, M=0 and M=1!
    for (uint32_t m = 0; m < 2u; ++m) {
        for (int32_t simm10 = -512; simm10 <= 511; ++simm10) {
            int32_t boff = simm10 * 8;

            // W = 0 (non-writeback), Rn = x1, Rt = x0
            uint32_t w0 = enc_ldraa_b(m, simm10, 0u, 1u, 0u);
            int rc0 = swpac_compute_rewrite(w0, 1, &p);
            if (boff >= 0 && boff <= 4088) {
                CHECK(rc0 == SWPAC_PATCH_OK && p.kind == SWPAC_RW_LDR_UOFF);
                CHECK(p.new_insn == (0xf9400000u | (((uint32_t)(boff >> 3) & 0xfffu) << 10) | (1u << 5) | 0u));
            } else if (boff >= -256 && boff <= -8) {
                CHECK(rc0 == SWPAC_PATCH_OK && p.kind == SWPAC_RW_LDUR_SIMM9);
                CHECK(p.new_insn == (0xf8400000u | (((uint32_t)boff & 0x1ffu) << 12) | (1u << 5) | 0u));
            } else {
                CHECK(rc0 == SWPAC_PATCH_ERR_RANGE);
            }

            // W = 1 (pre-index writeback), Rn = sp (31), Rt = x0
            uint32_t w1 = enc_ldraa_b(m, simm10, 1u, 31u, 0u);
            int rc1 = swpac_compute_rewrite(w1, 1, &p);
            if (boff >= -256 && boff <= 248) {
                CHECK(rc1 == SWPAC_PATCH_OK && p.kind == SWPAC_RW_LDR_PRE_SIMM9);
                CHECK(p.new_insn == (0xf8400c00u | (((uint32_t)boff & 0x1ffu) << 12) | (31u << 5) | 0u));
            } else {
                CHECK(rc1 == SWPAC_PATCH_ERR_RANGE);
            }
        }
    }

    // Spot-check exact Capstone-verified binary encodings:
    CHECK(swpac_compute_rewrite(0xf8200420u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf9400020u);  // ldraa x0,[x1] -> ldr x0,[x1]
    CHECK(swpac_compute_rewrite(0xf83ff420u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf947fc20u);  // ldraa x0,[x1,#4088] -> ldr x0,[x1,#4088]
    CHECK(swpac_compute_rewrite(0xf87ff420u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf85f8020u);  // ldraa x0,[x1,#-8] -> ldur x0,[x1,#-8]
    CHECK(swpac_compute_rewrite(0xf87e0420u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf8500020u);  // ldraa x0,[x1,#-256] -> ldur x0,[x1,#-256]
    CHECK(swpac_compute_rewrite(0xf87df420u, 1, &p) == SWPAC_PATCH_ERR_RANGE);                        // ldraa x0,[x1,#-264] -> REFUSE
    CHECK(swpac_compute_rewrite(0xf8a1fc20u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf84f8c20u);  // ldrab x0,[x1,#248]! -> ldr x0,[x1,#248]!
    CHECK(swpac_compute_rewrite(0xf8a20c20u, 1, &p) == SWPAC_PATCH_ERR_RANGE);                        // ldrab x0,[x1,#256]! -> REFUSE
    CHECK(swpac_compute_rewrite(0xf8fe0fe0u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xf8500fe0u);  // ldrab x0,[sp,#-256]! -> ldr x0,[sp,#-256]!
    CHECK(swpac_compute_rewrite(0xf8fdffe0u, 1, &p) == SWPAC_PATCH_ERR_RANGE);                        // ldrab x0,[sp,#-264]! -> REFUSE

    // Constrained-unpredictable writeback: `ldraa x5, [x5, #8]!` (W=1, Rt==Rn!=31) MUST refuse!
    CHECK(swpac_compute_rewrite(enc_ldraa_b(0u, 1, 1u, 5u, 5u), 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    // Whereas `ldraa xzr, [sp, #-8]!` (W=1, Rt==31, Rn==31) IS architecturally valid (XZR != SP)!
    CHECK(swpac_compute_rewrite(enc_ldraa_b(0u, -1, 1u, 31u, 31u), 1, &p) == SWPAC_PATCH_OK);
}

static void test_par_el1_validation(void) {
    uint64_t pa = 0ULL;
    const uint64_t base = 0x80000000ULL;
    const uint64_t size = 0x200000000ULL;  // 8 GiB DRAM

    // Normal Write-Back Cacheable (ATTR=0xFF), F=0, PA page = 0x90123000, VA offset = 0x41c
    uint64_t par_ok = (0xffULL << 56) | 0x90123000ULL;
    CHECK(swpac_par_to_pa(par_ok, 0x10040041cULL, base, size, &pa) == SWPAC_PATCH_OK);
    CHECK(pa == 0x9012341cULL);

    // Translation fault (F=1) -> refuse
    CHECK(swpac_par_to_pa(par_ok | 1ULL, 0x10040041cULL, base, size, &pa) == SWPAC_PATCH_ERR_FAULT);

    // Device-nGnRnE memory (ATTR=0x00) -> refuse (never write to MMIO!)
    uint64_t par_dev = (0x00ULL << 56) | 0x90123000ULL;
    CHECK(swpac_par_to_pa(par_dev, 0x10040041cULL, base, size, &pa) == SWPAC_PATCH_ERR_FAULT);

    // Outside DRAM aperture -> refuse (never panic phystokv!)
    uint64_t par_oob = (0xffULL << 56) | 0x0ae01000ULL;
    CHECK(swpac_par_to_pa(par_oob, 0x10040041cULL, base, size, &pa) == SWPAC_PATCH_ERR_FAULT);
}

typedef struct mock_mem {
    uint32_t page[1024];
    uint64_t va_base;
    uint64_t pa_base;
    uint32_t sync_calls;
    uint64_t last_alias_va;
    uint64_t last_exec_va;
    int      force_fault;
    int      race_already_patched;
    int      race_corrupt_word;
} mock_mem_t;

static int mock_va_to_pa(void *vctx, uint64_t va, int is_el1, uint64_t *pa_out) {
    (void)is_el1;
    mock_mem_t *m = (mock_mem_t *)vctx;
    if (m->force_fault) return SWPAC_PATCH_ERR_FAULT;
    if (va < m->va_base || va >= m->va_base + sizeof(m->page)) return SWPAC_PATCH_ERR_FAULT;
    *pa_out = m->pa_base + (va - m->va_base);
    return SWPAC_PATCH_OK;
}

static uint32_t *mock_pa_to_alias(void *vctx, uint64_t pa) {
    mock_mem_t *m = (mock_mem_t *)vctx;
    if (pa < m->pa_base || pa >= m->pa_base + sizeof(m->page)) return NULL;
    return &m->page[(pa - m->pa_base) / 4u];
}

static int mock_cas_u32(void *vctx, uint32_t *alias, uint32_t *expected, uint32_t desired) {
    mock_mem_t *m = (mock_mem_t *)vctx;
    if (m->race_already_patched) {
        *alias = desired;
        *expected = desired;
        return 0;
    }
    if (m->race_corrupt_word) {
        *alias = 0xdeadbeefu;
        *expected = 0xdeadbeefu;
        return 0;
    }
    if (*alias == *expected) {
        *alias = desired;
        return 1;
    }
    *expected = *alias;
    return 0;
}

static void mock_sync_icache(void *vctx, uint64_t alias_va, uint64_t exec_va) {
    mock_mem_t *m = (mock_mem_t *)vctx;
    m->sync_calls++;
    m->last_alias_va = alias_va;
    m->last_exec_va  = exec_va;
}

static void test_atomic_patch_pipeline(void) {
    mock_mem_t m;
    memset(&m, 0, sizeof(m));
    m.va_base = 0x0000000100400000ULL;
    m.pa_base = 0x0000000090000000ULL;

    m.page[0] = SWPAC_INSN_RETAA;                // -> RET
    m.page[1] = 0xd73f0909u;                     // BLRAA x8, x9 -> BLR x8
    m.page[2] = 0xdac10020u;                     // PACIA x0, x1 -> NOP
    m.page[3] = 0xf87e0420u;                     // LDRAA x0, [x1, #-256] -> LDUR x0, [x1, #-256]
    m.page[4] = 0xf87df420u;                     // LDRAA x0, [x1, #-264] -> OUT OF RANGE
    m.page[5] = SWPAC_INSN_ERETAA;               // ERETAA -> REFUSE
    m.page[6] = 0xd65f0fffu;                     // RETAB (for race & disabled tests)

    const swpac_patcher_ops_t ops = { mock_va_to_pa, mock_pa_to_alias, mock_cas_u32, mock_sync_icache, &m };
    swpac_patcher_stats_t st;
    memset(&st, 0, sizeof(st));

    // 1. Disabled (`sw-pac-rewrite=0`) -> strictly no-op
    CHECK(swpac_patcher_apply(0, m.va_base + 0u, m.page[0], 0, 1, &ops, &st) == SWPAC_PATCH_ERR_DISABLED);
    CHECK(m.page[0] == SWPAC_INSN_RETAA && m.sync_calls == 0u);

    // 2. Non-canonical / QARMA mode (`canonical_mode=0`) -> refuse & increment refused_mode
    CHECK(swpac_patcher_apply(1, m.va_base + 0u, m.page[0], 0, 0, &ops, &st) == SWPAC_PATCH_ERR_MODE);
    CHECK(m.page[0] == SWPAC_INSN_RETAA && st.refused_mode == 1u);

    // 3. Unaligned VA -> refuse
    CHECK(swpac_patcher_apply(1, m.va_base + 2u, m.page[0], 0, 1, &ops, &st) == SWPAC_PATCH_ERR_ALIGN);
    CHECK(st.refused_fault == 1u);

    // 4. Successful EL0 + EL1 rewrites with cache sync!
    CHECK(swpac_patcher_apply(1, m.va_base + 0u,  m.page[0], 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[0] == SWPAC_INSN_RET && m.sync_calls == 1u && m.last_exec_va == m.va_base + 0u);
    CHECK(swpac_patcher_apply(1, m.va_base + 4u,  m.page[1], 1, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[1] == 0xd63f0100u && st.patched_el1 == 1u);
    CHECK(swpac_patcher_apply(1, m.va_base + 8u,  m.page[2], 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[2] == SWPAC_INSN_NOP);
    CHECK(swpac_patcher_apply(1, m.va_base + 12u, m.page[3], 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[3] == 0xf8500020u);

    // 5. Refused out-of-range LDRAA & ERETAA leave backing page untouched
    CHECK(swpac_patcher_apply(1, m.va_base + 16u, m.page[4], 0, 1, &ops, &st) == SWPAC_PATCH_ERR_RANGE);
    CHECK(m.page[4] == 0xf87df420u && st.refused_range == 1u);
    CHECK(swpac_patcher_apply(1, m.va_base + 20u, m.page[5], 1, 1, &ops, &st) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(m.page[5] == SWPAC_INSN_ERETAA && st.refused_opcode == 1u);

    // 6. Benign SMP race (peer CPU already wrote desired word) -> returns OK & still syncs local I-cache!
    uint32_t prev_sync = m.sync_calls;
    m.race_already_patched = 1;
    CHECK(swpac_patcher_apply(1, m.va_base + 24u, SWPAC_INSN_RETAB, 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(st.already_patched == 1u && m.sync_calls == prev_sync + 1u);
    m.race_already_patched = 0;

    // 7. Malicious / unexpected CAS mismatch -> refuse without syncing
    m.race_corrupt_word = 1;
    CHECK(swpac_patcher_apply(1, m.va_base + 24u, SWPAC_INSN_RETAB, 0, 1, &ops, &st) == SWPAC_PATCH_ERR_CAS);
    CHECK(st.refused_cas == 1u);
    m.race_corrupt_word = 0;

    // 8. Translation fault -> refuse
    m.force_fault = 1;
    CHECK(swpac_patcher_apply(1, m.va_base + 24u, SWPAC_INSN_RETAB, 0, 1, &ops, &st) == SWPAC_PATCH_ERR_FAULT);
    CHECK(st.refused_fault == 2u);
    m.force_fault = 0;

    CHECK(st.patched_total == 4u && st.patched_el0 == 3u && st.patched_el1 == 1u);
    CHECK(st.patched_ret == 1u && st.patched_blr == 1u && st.patched_nop == 1u && st.patched_ldraa == 1u);

    // 9. Patch LDAPR64 -> LDAR64 and MSR DIT, #1 -> NOP via atomic pipeline & verify stats!
    m.page[7] = 0xf8bfc3ffu;  // ldapr xzr, [sp] -> ldar xzr, [sp] (0xc8dfffff)
    m.page[8] = 0xd503415fu;  // msr dit, #1     -> nop (0xd503201f)
    m.page[9] = 0xd503413fu;  // msr ssbs, #1    -> nop (0xd503201f)
    CHECK(swpac_patcher_apply(1, m.va_base + 28u, m.page[7], 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[7] == 0xc8dfffffu && st.patched_ldapr == 1u);
    CHECK(swpac_patcher_apply(1, m.va_base + 32u, m.page[8], 0, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[8] == SWPAC_INSN_NOP && st.patched_pstate == 1u);
    CHECK(swpac_patcher_apply(1, m.va_base + 36u, m.page[9], 1, 1, &ops, &st) == SWPAC_PATCH_OK);
    CHECK(m.page[9] == SWPAC_INSN_NOP && st.patched_pstate == 2u && st.patched_el1 == 2u);
}

static void test_lrcpc_and_pstate_imm_rewrites(void) {
    swpac_rewrite_plan_t p;

    // Exhaustively verify all 4 FEAT_LRCPC sizes (B/H/32/64) across all Rn (0..31 incl. SP) & Rt (0..31 incl. WZR/XZR)
    const uint32_t src_bases[4] = { 0x38bfc000u, 0x78bfc000u, 0xb8bfc000u, 0xf8bfc000u };
    const uint32_t dst_bases[4] = { 0x08dffc00u, 0x48dffc00u, 0x88dffc00u, 0xc8dffc00u };
    for (int sz = 0; sz < 4; ++sz) {
        for (uint32_t rn = 0; rn < 32u; ++rn) {
            uint32_t rt = (rn * 7u + 3u) & 31u;
            uint32_t insn = src_bases[sz] | (rn << 5) | rt;
            CHECK(swpac_compute_rewrite(insn, 1, &p) == SWPAC_PATCH_OK);
            CHECK(p.kind == SWPAC_RW_LDAR_LRCPC);
            CHECK(p.new_insn == (dst_bases[sz] | (rn << 5) | rt));
            CHECK(p.rn == rn && p.rt == rt);
        }
        // Explicitly check SP (31) + WZR/XZR (31)
        uint32_t sp_zr = src_bases[sz] | (31u << 5) | 31u;
        CHECK(swpac_compute_rewrite(sp_zr, 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == (dst_bases[sz] | 0x3ffu));
        // Flipping fixed opcode bits in LDAPR: bit 10 on sz==3 (0xF8BFC400) is valid LDRAB [x0,#4088];
        // on sz<3 bit 10 is unallocated, and bits 11/16/21 are unallocated across all 4 sizes!
        if (sz < 3) {
            CHECK(swpac_compute_rewrite(src_bases[sz] ^ (1u << 10), 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
        } else {
            CHECK(swpac_compute_rewrite(src_bases[sz] ^ (1u << 10), 1, &p) == SWPAC_PATCH_OK && p.kind == SWPAC_RW_LDR_UOFF);
        }
        CHECK(swpac_compute_rewrite(src_bases[sz] ^ (1u << 11), 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
        CHECK(swpac_compute_rewrite(src_bases[sz] ^ (1u << 16), 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
        CHECK(swpac_compute_rewrite(src_bases[sz] ^ (1u << 21), 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
        // Non-canonical / QARMA mode MUST still refuse!
        CHECK(swpac_compute_rewrite(sp_zr, 0, &p) == SWPAC_PATCH_ERR_MODE);
    }

    // Verify all 16 CRm immediates (0..15) for MSR DIT, #imm & MSR SSBS, #imm -> NOP
    for (uint32_t imm = 0; imm < 16u; ++imm) {
        uint32_t dit  = SWPAC_VAL_MSR_DIT_IMM  | (imm << 8);
        uint32_t ssbs = SWPAC_VAL_MSR_SSBS_IMM | (imm << 8);
        CHECK(swpac_compute_rewrite(dit,  1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_PSTATE_IMM);
        CHECK(swpac_compute_rewrite(ssbs, 1, &p) == SWPAC_PATCH_OK);
        CHECK(p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_PSTATE_IMM);
        CHECK(swpac_compute_rewrite(dit,  0, &p) == SWPAC_PATCH_ERR_MODE);
        CHECK(swpac_compute_rewrite(ssbs, 0, &p) == SWPAC_PATCH_ERR_MODE);
    }
    // Non-31 Rt on MSR PSTATE imm MUST refuse (unallocated)!
    CHECK(swpac_compute_rewrite(0xd503415eu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd503413eu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    // Other PSTATE fields (e.g. MSR PAN, #1 = 0xD500419F, MSR DAIFSet, #3 = 0xD50343DF) MUST NEVER be rewritten!
    CHECK(swpac_compute_rewrite(0xd500419fu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd50343dfu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);

    // FEAT_SB (SB 0xD50330FF -> NOP) and system-register forms of DIT/SSBS (parity with Tier-1 static rewriter):
    CHECK(swpac_compute_rewrite(SWPAC_INSN_SB, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP && p.kind == SWPAC_RW_NOP_PSTATE_IMM);
    CHECK(swpac_compute_rewrite(SWPAC_INSN_SB, 0, &p) == SWPAC_PATCH_ERR_MODE);
    CHECK(swpac_compute_rewrite(0xd51b42a0u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP);       // MSR DIT, x0 -> NOP
    CHECK(swpac_compute_rewrite(0xd53b42a0u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xaa1f03e0u);          // MRS x0, DIT -> MOV x0, xzr
    CHECK(swpac_compute_rewrite(0xd53b42bfu, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP);       // MRS xzr, DIT -> NOP
    CHECK(swpac_compute_rewrite(0xd51b42c3u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP);       // MSR SSBS, x3 -> NOP
    CHECK(swpac_compute_rewrite(0xd53b42c2u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xaa1f03e2u);          // MRS x2, SSBS -> MOV x2, xzr
    CHECK(swpac_compute_rewrite(0xd53b42dfu, 1, &p) == SWPAC_PATCH_OK && p.new_insn == SWPAC_INSN_NOP);       // MRS xzr, SSBS -> NOP
    CHECK(swpac_compute_rewrite(0xd53b42a0u, 0, &p) == SWPAC_PATCH_ERR_MODE);                                 // QARMA mode still refuses!
    // FEAT_FCMA + FEAT_FlagM MUST remain strict Tier-3 fallbacks!
    CHECK(swpac_compute_rewrite(0x6e82e420u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // FCADD v0.4s, v1.4s, v2.4s, #90
    CHECK(swpac_compute_rewrite(0x6e82c420u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // FCMLA v0.4s, v1.4s, v2.4s, #0
    // ARMv8.4 FEAT_LRCPC2 zero-offset LDAPUR* -> LDAR* and STLUR* -> STLR*
    CHECK(swpac_compute_rewrite(0xd9400041u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xc8dffc41u && p.kind == SWPAC_RW_LDAR_LRCPC);
    CHECK(swpac_compute_rewrite(0x994003e0u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0x88dfffe0u && p.kind == SWPAC_RW_LDAR_LRCPC);
    CHECK(swpac_compute_rewrite(0xd9000041u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0xc89ffc41u && p.kind == SWPAC_RW_LDAR_LRCPC);
    CHECK(swpac_compute_rewrite(0x19000041u, 1, &p) == SWPAC_PATCH_OK && p.new_insn == 0x089ffc41u && p.kind == SWPAC_RW_LDAR_LRCPC);
    CHECK(swpac_compute_rewrite(0xd9408041u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd9008041u, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);
    CHECK(swpac_compute_rewrite(0xd500401fu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // CFINV
    CHECK(swpac_compute_rewrite(0x3a00080du, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // SETF8 w0
    CHECK(swpac_compute_rewrite(0x3a00480du, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // SETF16 w0
    CHECK(swpac_compute_rewrite(0xba00040fu, 1, &p) == SWPAC_PATCH_ERR_OPNOTSUPP);  // RMIF x0, #0, #0xf
}

static void test_el0_va_allowed(void) {
    // Below standalone minimum (PAGEZERO / NULL) -> always refused
    CHECK(swpac_patcher_el0_va_allowed(0x0000000000000000ULL, 1) == 0);
    CHECK(swpac_patcher_el0_va_allowed(0x00000000ffffffffULL, 1) == 0);
    CHECK(swpac_patcher_el0_va_allowed(0x00000000ffffffffULL, 0) == 0);

    // Standalone Mach-O range [0x100000000, 0x180000000) -> gated by allow_standalone
    CHECK(swpac_patcher_el0_va_allowed(0x0000000100000000ULL, 1) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000100400000ULL, 1) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x000000017ffffffcULL, 1) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000100000000ULL, 0) == 0);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000100400000ULL, 0) == 0);
    CHECK(swpac_patcher_el0_va_allowed(0x000000017ffffffcULL, 0) == 0);

    // Dyld shared cache [0x180000000, 0x380000000) -> always allowed (8 GiB macOS 27 shared region)
    CHECK(swpac_patcher_el0_va_allowed(0x0000000180000000ULL, 0) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000180000000ULL, 1) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000280000000ULL, 0) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x000000037ffffffcULL, 0) == 1);
    CHECK(swpac_patcher_el0_va_allowed(0x000000037ffffffcULL, 1) == 1);

    // Above shared cache max -> refused
    CHECK(swpac_patcher_el0_va_allowed(0x0000000380000000ULL, 0) == 0);
    CHECK(swpac_patcher_el0_va_allowed(0x0000000380000000ULL, 1) == 0);
}

int main(void) {
    test_el0_va_allowed();
    test_ret_br_blr_rewrites();
    test_pac_aut_xpac_and_refusals();
    test_ldraa_ldrab_exhaustive_bounds();
    test_lrcpc_and_pstate_imm_rewrites();
    test_par_el1_validation();
    test_atomic_patch_pipeline();
    printf("SwPacPatcherTests: all tests passed (2048 LDRAA/B bounds, RET/BR/BLR/PAC/AUT/XPAC, FEAT_LRCPC LDAPR->LDAR, MSR DIT/SSBS->NOP, FCMA/FlagM/QARMA refusals, PAR_EL1, atomic CAS)\n");
    return 0;
}
