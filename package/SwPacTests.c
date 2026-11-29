// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exhaustive pure-C11 host unit tests for Tier 3 Software PAC & ARMv8.3+ Emulator (`SwPacBoard.h`).
// Covers every encoding, SP/XZR edge cases, BLRAA X30 write order, LDRAA/B 10-bit signed scaled offsets
// (-4096..+4088) + pre-index writeback + fault rollback, canonical sign-extension & TBI preservation,
// QARMA-64 round-trip & tamper detection, PACGA, ERETAA/B privilege enforcement, FJCVTZS IEEE-754 edge
// cases, and Tier 2 patch eligibility gating.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "SwPacBoard.h"

// ---- Instruction Encoders for Test Vectors ----
static uint32_t enc_1src(uint32_t opc, uint8_t rn, uint8_t rd) {
    return 0xDAC10000U | ((opc & 0x3FU) << 10) | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_pacga(uint8_t rd, uint8_t rn, uint8_t rm) {
    return 0x9AC03000U | ((uint32_t)(rm & 31U) << 16) | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_braaz(uint32_t base, uint8_t rn) {
    return base | ((uint32_t)(rn & 31U) << 5);
}
static uint32_t enc_braa(uint32_t base, uint8_t rn, uint8_t rm) {
    return base | ((uint32_t)(rn & 31U) << 5) | (rm & 31U);
}
static uint32_t enc_ldraa(uint8_t is_b, int32_t byte_off, uint8_t w, uint8_t rn, uint8_t rt) {
    assert((byte_off % 8) == 0 && byte_off >= -4096 && byte_off <= 4088);
    uint32_t u10 = (uint32_t)(byte_off / 8) & 0x3FFU;
    uint32_t s = (u10 >> 9) & 1U;
    uint32_t imm9 = u10 & 0x1FFU;
    return 0xF8200400U | ((uint32_t)(is_b & 1U) << 23) | (s << 22) | (imm9 << 12)
         | ((uint32_t)(w & 1U) << 11) | ((uint32_t)(rn & 31U) << 5) | (rt & 31U);
}
static uint32_t enc_fjcvtzs(uint8_t rd, uint8_t rn) {
    return 0x1E7E0000U | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}

// ---- Mock Memory & FP Register File ----
struct mock_env {
    uint64_t valid_addr;
    uint64_t valid_val;
    int fail_mem;
    uint64_t d[32];
};

static int mock_read64(void *ctx, uint64_t addr, uint64_t *out) {
    struct mock_env *e = (struct mock_env *)ctx;
    if (e->fail_mem || addr != e->valid_addr) return -1;
    *out = e->valid_val;
    return 0;
}
static int mock_read_fp64(void *ctx, uint8_t vreg, uint64_t *out) {
    struct mock_env *e = (struct mock_env *)ctx;
    *out = e->d[vreg & 31U];
    return 0;
}

static struct swpac_config make_cfg(enum swpac_mode mode) {
    struct swpac_config c;
    c.mode = mode;
    c.va_bits = 48U;
    c.keys[SWPAC_KEY_IA].lo = 0x0123456789ABCDEFULL; c.keys[SWPAC_KEY_IA].hi = 0xFEDCBA9876543210ULL;
    c.keys[SWPAC_KEY_IB].lo = 0x1111222233334444ULL; c.keys[SWPAC_KEY_IB].hi = 0x5555666677778888ULL;
    c.keys[SWPAC_KEY_DA].lo = 0xAAAABBBBCCCCDDDDULL; c.keys[SWPAC_KEY_DA].hi = 0xEEEEFFFF00001111ULL;
    c.keys[SWPAC_KEY_DB].lo = 0x13579BDF2468ACE0ULL; c.keys[SWPAC_KEY_DB].hi = 0x0ECA8642FDB97531ULL;
    c.keys[SWPAC_KEY_GA].lo = 0x9E3779B97F4A7C15ULL; c.keys[SWPAC_KEY_GA].hi = 0xBF58476D1CE4E5B9ULL;
    return c;
}

static uint64_t dbl_bits(double v) {
    uint64_t b = 0ULL;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static void test_decoder_exhaustive(void) {
    // All 18 1-source instructions
    const enum swpac_op ops1[18] = {
        SWPAC_OP_PACIA,  SWPAC_OP_PACIB,  SWPAC_OP_PACDA,  SWPAC_OP_PACDB,
        SWPAC_OP_AUTIA,  SWPAC_OP_AUTIB,  SWPAC_OP_AUTDA,  SWPAC_OP_AUTDB,
        SWPAC_OP_PACIZA, SWPAC_OP_PACIZB, SWPAC_OP_PACDZA, SWPAC_OP_PACDZB,
        SWPAC_OP_AUTIZA, SWPAC_OP_AUTIZB, SWPAC_OP_AUTDZA, SWPAC_OP_AUTDZB,
        SWPAC_OP_XPACI,  SWPAC_OP_XPACD,
    };
    for (uint32_t opc = 0U; opc < 18U; ++opc) {
        uint8_t rn = (opc >= 8U) ? 31U : 17U;
        struct swpac_decoded d = swpac_decode(enc_1src(opc, rn, 5U));
        assert(d.op == ops1[opc] && d.rd == 5U && d.rn == rn);
        assert(swpac_op_patchable(d.op) == 1);
        // Zero-mod / XPAC variants MUST reject Rn != 31
        if (opc >= 8U) {
            assert(swpac_decode(enc_1src(opc, 0U, 5U)).op == SWPAC_OP_NONE);
        }
    }

    // PACGA
    struct swpac_decoded g = swpac_decode(enc_pacga(3U, 10U, 31U));
    assert(g.op == SWPAC_OP_PACGA && g.rd == 3U && g.rn == 10U && g.rm == 31U);
    assert(swpac_op_patchable(g.op) == 0);

    // Branches & returns
    assert(swpac_decode(0xD65F0BFFU).op == SWPAC_OP_RETAA);
    assert(swpac_decode(0xD65F0FFFU).op == SWPAC_OP_RETAB);
    assert(swpac_decode(0xD69F0BFFU).op == SWPAC_OP_ERETAA && swpac_decode(0xD69F0BFFU).priv_el1 == 1U);
    assert(swpac_decode(0xD69F0FFFU).op == SWPAC_OP_ERETAB && swpac_decode(0xD69F0FFFU).priv_el1 == 1U);
    assert(swpac_op_patchable(SWPAC_OP_RETAA) == 1 && swpac_op_patchable(SWPAC_OP_ERETAA) == 0);

    assert(swpac_decode(enc_braaz(0xD61F081FU, 16U)).op == SWPAC_OP_BRAAZ);
    assert(swpac_decode(enc_braaz(0xD61F0C1FU, 16U)).op == SWPAC_OP_BRABZ);
    assert(swpac_decode(enc_braaz(0xD63F081FU, 16U)).op == SWPAC_OP_BLRAAZ);
    assert(swpac_decode(enc_braaz(0xD63F0C1FU, 16U)).op == SWPAC_OP_BLRABZ);
    // BRAAZ with Rm != 31 must be rejected
    assert(swpac_decode(0xD61F0800U).op == SWPAC_OP_NONE);

    assert(swpac_decode(enc_braa(0xD71F0800U, 16U, 17U)).op == SWPAC_OP_BRAA);
    assert(swpac_decode(enc_braa(0xD71F0C00U, 16U, 31U)).op == SWPAC_OP_BRAB);
    assert(swpac_decode(enc_braa(0xD73F0800U, 30U, 30U)).op == SWPAC_OP_BLRAA);
    assert(swpac_decode(enc_braa(0xD73F0C00U, 16U, 17U)).op == SWPAC_OP_BLRAB);

    // LDRAA / LDRAB boundary offsets
    struct swpac_decoded lmin = swpac_decode(enc_ldraa(0U, -4096, 1U, 31U, 2U));
    assert(lmin.op == SWPAC_OP_LDRAA && lmin.simm == -4096 && lmin.writeback == 1U && lmin.rn == 31U && lmin.rd == 2U);
    struct swpac_decoded lmax = swpac_decode(enc_ldraa(1U, 4088, 0U, 16U, 31U));
    assert(lmax.op == SWPAC_OP_LDRAB && lmax.simm == 4088 && lmax.writeback == 0U && lmax.rn == 16U && lmax.rd == 31U);

    // FJCVTZS
    struct swpac_decoded fj = swpac_decode(enc_fjcvtzs(9U, 14U));
    assert(fj.op == SWPAC_OP_FJCVTZS && fj.rd == 9U && fj.rn == 14U);
    assert(swpac_op_patchable(fj.op) == 0);

    // Non-PAC instructions MUST decode as SWPAC_OP_NONE
    assert(swpac_decode(0xD503201FU).op == SWPAC_OP_NONE); // NOP
    assert(swpac_decode(0xD65F03C0U).op == SWPAC_OP_NONE); // RET
    assert(swpac_decode(0xD61F0200U).op == SWPAC_OP_NONE); // BR X16
    assert(swpac_decode(0xF9400020U).op == SWPAC_OP_NONE); // LDR X0, [X1]
}

static void test_canonical_and_qarma_roundtrip(void) {
    // Canonical strip for EL0 (bit 55 = 0), EL1 (bit 55 = 1), and TBI data pointers
    assert(swpac_strip_ptr(0x1234000104001234ULL, 0U, 48U) == 0x0000000104001234ULL);
    assert(swpac_strip_ptr(0xAB80FFF007001234ULL, 0U, 48U) == 0xFFFFFFF007001234ULL);
    assert(swpac_strip_ptr(0xA534000104001234ULL, 1U, 48U) == 0xA500000104001234ULL); // TBI byte 0xA5 preserved!
    assert(swpac_strip_ptr(0xA5C3FFF007001234ULL, 1U, 48U) == 0xA5FFFFF007001234ULL);

    // QARMA-64 round-trip for EL0 & EL1, instruction & data, A & B keys
    struct swpac_config qcfg = make_cfg(SWPAC_MODE_QARMA);
    const uint64_t ptrs[4] = {
        0x0000000104008000ULL, // EL0 inst
        0xFFFFFFF007004000ULL, // EL1 inst
        0x5A0000016F001000ULL, // EL0 data w/ TBI 0x5A
        0xFFFFFFE012345678ULL, // EL1 data
    };
    const enum swpac_key_id keys[4] = { SWPAC_KEY_IA, SWPAC_KEY_IB, SWPAC_KEY_DA, SWPAC_KEY_DB };
    const uint8_t is_data[4] = { 0U, 0U, 1U, 1U };

    for (unsigned i = 0U; i < 4U; ++i) {
        uint64_t mod = 0x000000016FDFF000ULL + i * 0x100ULL;
        uint64_t signed_p = swpac_add_pac(ptrs[i], mod, keys[i], is_data[i], &qcfg);
        assert(signed_p != ptrs[i]); // PAC bits injected
        if (is_data[i]) assert((signed_p >> 56) == (ptrs[i] >> 56)); // TBI preserved

        int ok = 0;
        uint64_t authed = swpac_auth_pac(signed_p, mod, keys[i], is_data[i], &qcfg, &ok);
        assert(ok == 1 && authed == ptrs[i]);

        // Wrong modifier -> auth MUST fail and return non-canonical error pointer
        uint64_t bad = swpac_auth_pac(signed_p, mod ^ 1ULL, keys[i], is_data[i], &qcfg, &ok);
        assert(ok == 0 && !swpac_is_canonical(bad, is_data[i], 48U));

        // Wrong key -> auth MUST fail
        enum swpac_key_id other = (keys[i] == SWPAC_KEY_IA) ? SWPAC_KEY_IB : SWPAC_KEY_IA;
        (void)swpac_auth_pac(signed_p, mod, other, is_data[i], &qcfg, &ok);
        assert(ok == 0);

        // Stripping recovers original canonical pointer
        assert(swpac_strip_ptr(signed_p, is_data[i], 48U) == ptrs[i]);
    }

    // Signing an already non-canonical pointer in QARMA mode must poison bit 54 so Auth fails
    int ok = 1;
    uint64_t noncanon = 0x0033000104008000ULL;
    uint64_t poisoned = swpac_add_pac(noncanon, 0x1234ULL, SWPAC_KEY_IA, 0U, &qcfg);
    (void)swpac_auth_pac(poisoned, 0x1234ULL, 0x1234ULL ? SWPAC_KEY_IA : SWPAC_KEY_IB, 0U, &qcfg, &ok);
    assert(ok == 0);
}

static void test_emulator_branches_sp_xzr_and_eret(void) {
    struct swpac_config qcfg = make_cfg(SWPAC_MODE_QARMA);
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct swpac_cpu_state st;
    struct swpac_exec_result res;

    // 1. PACIA X1, SP -> AUTIA X1, SP in QARMA mode
    memset(&st, 0, sizeof(st));
    st.x[1] = 0x0000000100004000ULL;
    st.sp   = 0x000000016FDFF010ULL;
    st.pc   = 0x0000000100001000ULL;
    swpac_emulate(&st, enc_1src(0x00U, 31U, 1U), &qcfg, NULL, &res); // PACIA X1, SP
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 0U && st.pc == 0x0000000100001004ULL);
    assert(st.x[1] != 0x0000000100004000ULL);
    swpac_emulate(&st, enc_1src(0x04U, 31U, 1U), &qcfg, NULL, &res); // AUTIA X1, SP
    assert(res.status == SWPAC_RES_OK && res.auth_ok == 1U && st.x[1] == 0x0000000100004000ULL);

    // 2. BLRAA X30, X30: must read X30 BEFORE writing X30 = PC + 4!
    memset(&st, 0, sizeof(st));
    uint64_t target = 0x0000000100009000ULL;
    st.x[30] = target;
    st.pc    = 0x0000000100002000ULL;
    swpac_emulate(&st, enc_braa(0xD73F0800U, 30U, 30U), &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U);
    assert(st.pc == target && st.x[30] == 0x0000000100002004ULL);

    // 3. RETAA uses X30 with SP modifier
    memset(&st, 0, sizeof(st));
    st.sp   = 0x000000016FDFF080ULL;
    st.x[30] = swpac_add_pac(0x000000010000ABC0ULL, st.sp, SWPAC_KEY_IA, 0U, &qcfg);
    st.pc   = 0x0000000100003000ULL;
    swpac_emulate(&st, 0xD65F0BFFU, &qcfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && res.auth_ok == 1U && st.pc == 0x000000010000ABC0ULL);

    // 4. PACGA X4, XZR, SP -> Rn=31 is XZR (0), Rm=31 is SP; lower 32 bits MUST be 0
    memset(&st, 0, sizeof(st));
    st.sp = 0x000000016FDFF100ULL;
    st.pc = 0x1000ULL;
    swpac_emulate(&st, enc_pacga(4U, 31U, 31U), &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 0U && st.pc == 0x1004ULL);
    assert((st.x[4] & 0xFFFFFFFFULL) == 0ULL && st.x[4] != 0ULL);
    uint64_t expected_ga = swpac_qarma64(0ULL, st.sp, ccfg.keys[SWPAC_KEY_GA].lo, ccfg.keys[SWPAC_KEY_GA].hi)
                         & 0xFFFFFFFF00000000ULL;
    assert(st.x[4] == expected_ga);

    // 5. ERETAA refused at EL0, succeeds at EL1
    memset(&st, 0, sizeof(st));
    st.is_el1 = 0U;
    st.elr_nested = 0x0000000100005000ULL;
    swpac_emulate(&st, 0xD69F0BFFU, &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_UNHANDLED);

    st.is_el1 = 1U;
    st.sp = 0xFFFFFFE000100000ULL;
    st.elr_nested = swpac_add_pac(0xFFFFFFF007008000ULL, st.sp, SWPAC_KEY_IA, 0U, &qcfg);
    swpac_emulate(&st, 0xD69F0BFFU, &qcfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && res.is_eret == 1U && res.can_tier2_patch == 0U);
    assert(st.pc == 0xFFFFFFF007008000ULL);
}

static void test_ldraa_offsets_writeback_and_faults(void) {
    struct swpac_config qcfg = make_cfg(SWPAC_MODE_QARMA);
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64 };
    struct swpac_cpu_state st;
    struct swpac_exec_result res;

    // 1. LDRAA X2, [SP, #-4096]! (negative boundary + SP writeback + QARMA DA auth)
    memset(&st, 0, sizeof(st));
    uint64_t base_sp = 0x000000016FDFF000ULL;
    st.sp = swpac_add_pac(base_sp, 0ULL, SWPAC_KEY_DA, 1U, &qcfg);
    st.pc = 0x1000ULL;
    env.valid_addr = base_sp - 4096ULL;
    env.valid_val  = 0xDEADBEEFCAFEBABEULL;
    swpac_emulate(&st, enc_ldraa(0U, -4096, 1U, 31U, 2U), &qcfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.auth_ok == 1U);
    assert(st.x[2] == 0xDEADBEEFCAFEBABEULL && st.sp == base_sp - 4096ULL && st.pc == 0x1004ULL);

    // 2. LDRAB XZR, [X3, #4088]! (positive boundary + XZR target + writeback still occurs)
    memset(&st, 0, sizeof(st));
    uint64_t base_x3 = 0x0000000105000000ULL;
    st.x[3] = swpac_add_pac(base_x3, 0ULL, SWPAC_KEY_DB, 1U, &qcfg);
    st.pc   = 0x2000ULL;
    env.valid_addr = base_x3 + 4088ULL;
    env.valid_val  = 0x1122334455667788ULL;
    swpac_emulate(&st, enc_ldraa(1U, 4088, 1U, 3U, 31U), &qcfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.x[3] == base_x3 + 4088ULL && st.pc == 0x2004ULL);

    // 3. Memory fault on LDRAA X5, [X6, #-16]!: MUST NOT modify X5, X6, or PC!
    memset(&st, 0, sizeof(st));
    uint64_t orig_x6 = swpac_add_pac(0x0000000105001000ULL, 0ULL, SWPAC_KEY_DA, 1U, &qcfg);
    st.x[5] = 0xAAAAAAAAAAAAAAAAULL;
    st.x[6] = orig_x6;
    st.pc   = 0x3000ULL;
    env.fail_mem = 1;
    swpac_emulate(&st, enc_ldraa(0U, -16, 1U, 6U, 5U), &qcfg, &mops, &res);
    assert(res.status == SWPAC_RES_MEM_FAULT && res.fault_addr == 0x0000000105000FF0ULL);
    assert(st.x[5] == 0xAAAAAAAAAAAAAAAAULL && st.x[6] == orig_x6 && st.pc == 0x3000ULL);
}

static void test_fjcvtzs_all_edge_cases(void) {
    struct {
        uint64_t bits;
        uint32_t exp_w;
        uint32_t exp_z;
    } cases[] = {
        { 0x0000000000000000ULL, 0U,          1U }, // +0.0 -> 0, Z=1
        { 0x8000000000000000ULL, 0U,          0U }, // -0.0 -> 0, Z=0 (JS exactness rule!)
        { 0x0000000000000001ULL, 0U,          0U }, // smallest positive subnormal -> 0, Z=0
        { 0x7FF0000000000000ULL, 0U,          0U }, // +Inf -> 0, Z=0
        { 0xFFF0000000000000ULL, 0U,          0U }, // -Inf -> 0, Z=0
        { 0x7FF8000000000000ULL, 0U,          0U }, // qNaN -> 0, Z=0
        { dbl_bits(42.0),        42U,         1U }, // exact positive
        { dbl_bits(-42.0),       (uint32_t)-42, 1U }, // exact negative
        { dbl_bits(42.5),        42U,         0U }, // fractional positive
        { dbl_bits(-42.9),       (uint32_t)-42, 0U }, // fractional negative (round toward zero)
        { dbl_bits(0.75),        0U,          0U }, // |x| < 1
        { dbl_bits(2147483647.0),  0x7FFFFFFFU, 1U }, // INT32_MAX exact
        { dbl_bits(-2147483648.0), 0x80000000U, 1U }, // INT32_MIN exact
        { dbl_bits(2147483648.0),  0x80000000U, 0U }, // +2^31 overflows int32 -> wraps, Z=0
        { dbl_bits(-2147483649.0), 0x7FFFFFFFU, 0U }, // -2^31 - 1 -> wraps to INT32_MAX, Z=0
        { dbl_bits(4294967303.0),  7U,          0U }, // 2^32 + 7 -> mod 2^32 = 7, Z=0
        { dbl_bits(-4294967303.0), (uint32_t)-7, 0U }, // -(2^32 + 7) -> -7, Z=0
        { dbl_bits(9007199254740992.0), 0U,     0U }, // 2^53 -> divisible by 2^32, Z=0
        { dbl_bits(1.0e30),      0U,          0U }, // >= 2^84 -> 0, Z=0
    };

    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64 };
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);

    for (unsigned i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        struct swpac_cpu_state st;
        struct swpac_exec_result res;
        memset(&st, 0, sizeof(st));
        st.x[7] = 0xFFFFFFFFFFFFFFFFULL; // verify upper 32 bits get zero-extended!
        st.cpsr = SWPAC_PSR_N_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT; // verify N,C,V cleared!
        st.pc   = 0x4000ULL;
        env.d[3] = cases[i].bits;

        swpac_emulate(&st, enc_fjcvtzs(7U, 3U), &ccfg, &mops, &res);
        assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 0U && st.pc == 0x4004ULL);
        assert(st.x[7] == (uint64_t)cases[i].exp_w);
        assert((st.cpsr & SWPAC_PSR_NZCV_MASK) == (cases[i].exp_z ? SWPAC_PSR_Z_BIT : 0U));
    }
}

int main(void) {
    test_decoder_exhaustive();
    test_canonical_and_qarma_roundtrip();
    test_emulator_branches_sp_xzr_and_eret();
    test_ldraa_offsets_writeback_and_faults();
    test_fjcvtzs_all_edge_cases();
    printf("PASS: pipa SW-PAC Tier 3 emulator (all ARMv8.3+ PAC/AUT/XPAC/BRAA/BLRAA/RETAA/ERETAA/LDRAA/PACGA/FJCVTZS, canonical + QARMA-64)\n");
    return 0;
}
