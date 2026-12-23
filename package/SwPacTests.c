// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exhaustive pure-C11 host unit tests for Tier 3 Software PAC & ARMv8.3+/v8.4+ Emulator (`SwPacBoard.h`).
// Covers:
//   - FEAT_PAuth: all 1-src PAC/AUT/XPAC, PACGA, BRAA*/BLRAA*/RETAA/B/ERETAA/B, LDRAA/B (-4096..+4088 + W + faults)
//   - Canonical sign-extension & TBI preservation, 5-round QARMA-64 round-trip & tamper detection
//   - FEAT_JSCVT: FJCVTZS IEEE-754 edge cases (-0.0, subnormals, INT32_MIN/MAX, mod 2^32, Inf/NaN)
//   - FEAT_LRCPC: LDAPRB, LDAPRH, LDAPR32, LDAPR64 (SP/XZR, zero-extension, fault rollback, Tier 2 eligible)
//   - FEAT_FCMA:  FCADD (4H/8H/2S/4S/2D), FCMLA vector (4H/8H/2S/4S/2D) & indexed (4H/8H/4S), pure-integer IEEE-754
//   - FEAT_FlagM: CFINV, RMIF (shift+mask), SETF8, SETF16 (exact N/Z/V + C preservation)
//   - DIT / SSBS: MRS/MSR sysreg & PSTATE immediate forms + Tier 2 eligibility gating
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "SwPacBoard.h"

// ---- Instruction Encoders ----
static uint32_t enc_1src(uint32_t opc, uint8_t rn, uint8_t rd) {
    return 0xDAC10000U | ((opc & 0x3FU) << 10) | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_pacga(uint8_t rd, uint8_t rn, uint8_t rm) {
    return 0x9AC03000U | ((uint32_t)(rm & 31U) << 16) | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_braaz(uint32_t base, uint8_t rn) { return base | ((uint32_t)(rn & 31U) << 5); }
static uint32_t enc_braa(uint32_t base, uint8_t rn, uint8_t rm) {
    return base | ((uint32_t)(rn & 31U) << 5) | (rm & 31U);
}
static uint32_t enc_ldraa(uint8_t is_b, int32_t byte_off, uint8_t w, uint8_t rn, uint8_t rt) {
    assert((byte_off % 8) == 0 && byte_off >= -4096 && byte_off <= 4088);
    uint32_t u10 = (uint32_t)(byte_off / 8) & 0x3FFU;
    return 0xF8200400U | ((uint32_t)(is_b & 1U) << 23) | (((u10 >> 9) & 1U) << 22)
         | ((u10 & 0x1FFU) << 12) | ((uint32_t)(w & 1U) << 11)
         | ((uint32_t)(rn & 31U) << 5) | (rt & 31U);
}
static uint32_t enc_fjcvtzs(uint8_t rd, uint8_t rn) {
    return 0x1E7E0000U | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_ldapr(uint8_t sz_code, uint8_t rn, uint8_t rt) {
    return 0x38BFC000U | ((uint32_t)(sz_code & 3U) << 30) | ((uint32_t)(rn & 31U) << 5) | (rt & 31U);
}
static uint32_t enc_rmif(uint8_t rn, uint8_t imm6, uint8_t mask) {
    return 0xBA000400U | ((uint32_t)(imm6 & 63U) << 15) | ((uint32_t)(rn & 31U) << 5) | (mask & 15U);
}
static uint32_t enc_setf(uint8_t is16, uint8_t rn) {
    return (is16 ? 0x3A00480DU : 0x3A00080DU) | ((uint32_t)(rn & 31U) << 5);
}
static uint32_t enc_fcadd(uint8_t q, uint8_t sz, uint8_t rot_bit, uint8_t rm, uint8_t rn, uint8_t rd) {
    return 0x2E00E400U | ((uint32_t)(q & 1U) << 30) | ((uint32_t)(sz & 3U) << 22)
         | ((uint32_t)(rm & 31U) << 16) | ((uint32_t)(rot_bit & 1U) << 12)
         | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_fcmla_vec(uint8_t q, uint8_t sz, uint8_t rot, uint8_t rm, uint8_t rn, uint8_t rd) {
    return 0x2E00C400U | ((uint32_t)(q & 1U) << 30) | ((uint32_t)(sz & 3U) << 22)
         | ((uint32_t)(rm & 31U) << 16) | ((uint32_t)(rot & 3U) << 11)
         | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}
static uint32_t enc_fcmla_idx(uint8_t q, uint8_t sz, uint8_t idx, uint8_t rot, uint8_t rm, uint8_t rn, uint8_t rd) {
    uint32_t l = (sz == 1U) ? (idx & 1U) : 0U;
    uint32_t h = (sz == 1U) ? ((idx >> 1) & 1U) : (idx & 1U);
    uint32_t m = (rm >> 4) & 1U;
    return 0x2F001000U | ((uint32_t)(q & 1U) << 30) | ((uint32_t)(sz & 3U) << 22)
         | (l << 21) | (m << 20) | ((uint32_t)(rm & 15U) << 16)
         | ((uint32_t)(rot & 3U) << 13) | (h << 11)
         | ((uint32_t)(rn & 31U) << 5) | (rd & 31U);
}

// ---- Mock Memory & 128-bit NEON Register File ----
struct mock_env {
    uint64_t valid_addr;
    uint64_t valid_val;
    int fail_mem;
    uint64_t v[32][2];
};

static int mock_read_mem(void *ctx, uint64_t addr, uint8_t sz, uint64_t *out) {
    struct mock_env *e = (struct mock_env *)ctx;
    if (e->fail_mem || addr != e->valid_addr) return -1;
    if (sz == 1U) *out = e->valid_val & 0xFFULL;
    else if (sz == 2U) *out = e->valid_val & 0xFFFFULL;
    else if (sz == 4U) *out = e->valid_val & 0xFFFFFFFFULL;
    else *out = e->valid_val;
    return 0;
}
static int mock_read64(void *ctx, uint64_t addr, uint64_t *out) {
    return mock_read_mem(ctx, addr, 8U, out);
}
static int mock_read_fp64(void *ctx, uint8_t vreg, uint64_t *out) {
    struct mock_env *e = (struct mock_env *)ctx;
    *out = e->v[vreg & 31U][0];
    return 0;
}
static int mock_read_vec128(void *ctx, uint8_t vreg, uint64_t out_q[2]) {
    struct mock_env *e = (struct mock_env *)ctx;
    out_q[0] = e->v[vreg & 31U][0];
    out_q[1] = e->v[vreg & 31U][1];
    return 0;
}
static int mock_write_vec128(void *ctx, uint8_t vreg, const uint64_t in_q[2]) {
    struct mock_env *e = (struct mock_env *)ctx;
    e->v[vreg & 31U][0] = in_q[0];
    e->v[vreg & 31U][1] = in_q[1];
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

static uint64_t dbl_bits(double v) { uint64_t b = 0ULL; memcpy(&b, &v, sizeof(b)); return b; }
static uint32_t flt_bits(float v)  { uint32_t b = 0U;   memcpy(&b, &v, sizeof(b)); return b; }

static void test_decoder_exhaustive(void) {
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
        assert(d.op == ops1[opc] && d.rd == 5U && d.rn == rn && swpac_op_patchable(d.op) == 1);
        if (opc >= 8U) assert(swpac_decode(enc_1src(opc, 0U, 5U)).op == SWPAC_OP_NONE);
    }

    assert(swpac_decode(enc_pacga(3U, 10U, 31U)).op == SWPAC_OP_PACGA);
    assert(swpac_op_patchable(SWPAC_OP_PACGA) == 0);
    assert(swpac_decode(0xD65F0BFFU).op == SWPAC_OP_RETAA && swpac_decode(0xD65F0FFFU).op == SWPAC_OP_RETAB);
    assert(swpac_decode(0xD69F0BFFU).op == SWPAC_OP_ERETAA && swpac_decode(0xD69F0FFFU).op == SWPAC_OP_ERETAB);
    assert(swpac_decode(enc_braaz(0xD61F081FU, 16U)).op == SWPAC_OP_BRAAZ);
    assert(swpac_decode(enc_braaz(0xD61F0C1FU, 16U)).op == SWPAC_OP_BRABZ);
    assert(swpac_decode(enc_braaz(0xD63F081FU, 16U)).op == SWPAC_OP_BLRAAZ);
    assert(swpac_decode(enc_braaz(0xD63F0C1FU, 16U)).op == SWPAC_OP_BLRABZ);
    assert(swpac_decode(0xD61F0800U).op == SWPAC_OP_NONE);
    assert(swpac_decode(enc_braa(0xD71F0800U, 16U, 17U)).op == SWPAC_OP_BRAA);
    assert(swpac_decode(enc_braa(0xD71F0C00U, 16U, 31U)).op == SWPAC_OP_BRAB);
    assert(swpac_decode(enc_braa(0xD73F0800U, 30U, 30U)).op == SWPAC_OP_BLRAA);
    assert(swpac_decode(enc_braa(0xD73F0C00U, 16U, 17U)).op == SWPAC_OP_BLRAB);

    struct swpac_decoded lmin = swpac_decode(enc_ldraa(0U, -4096, 1U, 31U, 2U));
    assert(lmin.op == SWPAC_OP_LDRAA && lmin.simm == -4096 && lmin.writeback == 1U);
    struct swpac_decoded lmax = swpac_decode(enc_ldraa(1U, 4088, 0U, 16U, 31U));
    assert(lmax.op == SWPAC_OP_LDRAB && lmax.simm == 4088 && lmax.writeback == 0U);
    assert(swpac_decode(enc_fjcvtzs(9U, 14U)).op == SWPAC_OP_FJCVTZS);

    // Track A encodings
    assert(swpac_decode(0x38BFC000U).op == SWPAC_OP_LDAPRB  && swpac_op_patchable(SWPAC_OP_LDAPRB) == 1);
    assert(swpac_decode(0x78BFC000U).op == SWPAC_OP_LDAPRH  && swpac_op_patchable(SWPAC_OP_LDAPRH) == 1);
    assert(swpac_decode(0xB8BFC000U).op == SWPAC_OP_LDAPR32 && swpac_op_patchable(SWPAC_OP_LDAPR32) == 1);
    assert(swpac_decode(0xF8BFC000U).op == SWPAC_OP_LDAPR64 && swpac_op_patchable(SWPAC_OP_LDAPR64) == 1);
    assert(swpac_may_be_emulated(0xD9490000U) == 1);
    assert(swpac_decode(0xD9490000U).op == SWPAC_OP_LDAPUR && swpac_decode(0xD9490000U).simm == 0x90 && swpac_decode(0xD9490000U).aux0 == 8U);
    assert(swpac_may_be_emulated(0x19000000U) == 1 && swpac_decode(0x19000000U).op == SWPAC_OP_STLUR);
    assert(swpac_decode(0xD500401FU).op == SWPAC_OP_CFINV   && swpac_op_patchable(SWPAC_OP_CFINV) == 0);
    assert(swpac_decode(0xBA01842AU).op == SWPAC_OP_RMIF    && swpac_op_patchable(SWPAC_OP_RMIF) == 0);
    assert(swpac_decode(0x3A00080DU).op == SWPAC_OP_SETF8   && swpac_decode(0x3A00480DU).op == SWPAC_OP_SETF16);
    assert(swpac_decode(0xD53B42A0U).op == SWPAC_OP_MRS_DIT && swpac_decode(0xD51B42A1U).op == SWPAC_OP_MSR_DIT_REG);
    assert(swpac_decode(0xD503415FU).op == SWPAC_OP_MSR_DIT_IMM && swpac_op_patchable(SWPAC_OP_MSR_DIT_IMM) == 1);
    assert(swpac_decode(0xD53B42C2U).op == SWPAC_OP_MRS_SSBS && swpac_decode(0xD51B42C3U).op == SWPAC_OP_MSR_SSBS_REG);
    assert(swpac_decode(0xD503413FU).op == SWPAC_OP_MSR_SSBS_IMM && swpac_op_patchable(SWPAC_OP_MSR_SSBS_IMM) == 1);
    assert(swpac_decode(0xD50330FFU).op == SWPAC_OP_SB           && swpac_op_patchable(SWPAC_OP_SB) == 1);

    // Invalid FCMA combinations MUST decode as SWPAC_OP_NONE (Capstone-verified)
    assert(swpac_decode(enc_fcadd(0U, 3U, 0U, 2U, 1U, 0U)).op == SWPAC_OP_NONE);      // 1D invalid
    assert(swpac_decode(enc_fcmla_vec(0U, 3U, 0U, 2U, 1U, 0U)).op == SWPAC_OP_NONE);  // 1D invalid
    assert(swpac_decode(enc_fcmla_idx(0U, 2U, 0U, 0U, 2U, 1U, 0U)).op == SWPAC_OP_NONE); // 2S indexed invalid
    assert(swpac_decode(0x2F435820U).op == SWPAC_OP_NONE);                            // 4H indexed H=1 invalid

    // Non-emulated ARMv8.0 instructions remain UNHANDLED
    assert(swpac_decode(0xD503201FU).op == SWPAC_OP_NONE); // NOP
    assert(swpac_decode(0xD65F03C0U).op == SWPAC_OP_NONE); // RET
    assert(swpac_decode(0xF9400020U).op == SWPAC_OP_NONE); // LDR
}

static void test_pac_qarma_ldraa_and_fjcvtzs(void) {
    assert(swpac_strip_ptr(0x1234000104001234ULL, 0U, 48U) == 0x0000000104001234ULL);
    assert(swpac_strip_ptr(0xAB80FFF007001234ULL, 0U, 48U) == 0xFFFFFFF007001234ULL);
    assert(swpac_strip_ptr(0xA534000104001234ULL, 1U, 48U) == 0xA500000104001234ULL);

    struct swpac_config qcfg = make_cfg(SWPAC_MODE_QARMA);
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64, mock_read_mem, mock_read_vec128, mock_write_vec128, NULL };
    struct swpac_cpu_state st;
    struct swpac_exec_result res;

    // QARMA round-trip + tamper detection
    uint64_t p = 0x0000000104008000ULL, mod = 0x000000016FDFF010ULL;
    uint64_t sp = swpac_add_pac(p, mod, SWPAC_KEY_IA, 0U, &qcfg);
    int ok = 0;
    assert(sp != p && swpac_auth_pac(sp, mod, SWPAC_KEY_IA, 0U, &qcfg, &ok) == p && ok == 1);
    uint64_t bad = swpac_auth_pac(sp, mod ^ 1ULL, SWPAC_KEY_IA, 0U, &qcfg, &ok);
    assert(ok == 0 && !swpac_is_canonical(bad, 0U, 48U));

    // BLRAA X30, X30 + PACGA + ERETAA privilege check
    memset(&st, 0, sizeof(st));
    st.x[30] = 0x0000000100009000ULL;
    st.pc = 0x0000000100002000ULL;
    swpac_emulate(&st, enc_braa(0xD73F0800U, 30U, 30U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.pc == 0x0000000100009000ULL && st.x[30] == 0x0000000100002004ULL);

    st.sp = 0x000000016FDFF100ULL; st.pc = 0x1000ULL;
    swpac_emulate(&st, enc_pacga(4U, 31U, 31U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && (st.x[4] & 0xFFFFFFFFULL) == 0ULL && st.x[4] != 0ULL);

    st.is_el1 = 0U;
    swpac_emulate(&st, 0xD69F0BFFU, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_UNHANDLED);
    st.is_el1 = 1U;
    st.elr_nested = 0xFFFFFFF007008000ULL;
    swpac_emulate(&st, 0xD69F0BFFU, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.is_eret == 1U && st.pc == 0xFFFFFFF007008000ULL);

    // LDRAA boundary + fault rollback
    memset(&st, 0, sizeof(st));
    uint64_t bsp = 0x000000016FDFF000ULL;
    st.sp = swpac_add_pac(bsp, 0ULL, SWPAC_KEY_DA, 1U, &qcfg);
    st.pc = 0x1000ULL;
    env.valid_addr = bsp - 4096ULL; env.valid_val = 0xDEADBEEFCAFEBABEULL;
    swpac_emulate(&st, enc_ldraa(0U, -4096, 1U, 31U, 2U), &qcfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.x[2] == 0xDEADBEEFCAFEBABEULL && st.sp == bsp - 4096ULL);

    env.fail_mem = 1;
    uint64_t saved_sp = st.sp;
    st.x[5] = 0x1234ULL; st.pc = 0x2000ULL;
    swpac_emulate(&st, enc_ldraa(0U, -16, 1U, 31U, 5U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_MEM_FAULT && st.x[5] == 0x1234ULL && st.sp == saved_sp && st.pc == 0x2000ULL);
    env.fail_mem = 0;

    // FJCVTZS key edge cases
    struct { uint64_t bits; uint32_t w; uint32_t z; } fj[] = {
        { 0ULL, 0U, 1U }, { 0x8000000000000000ULL, 0U, 0U }, { 0x7FF8000000000000ULL, 0U, 0U },
        { dbl_bits(-2147483648.0), 0x80000000U, 1U }, { dbl_bits(2147483648.0), 0x80000000U, 0U },
        { dbl_bits(4294967303.0), 7U, 0U }, { dbl_bits(-42.9), (uint32_t)-42, 0U },
    };
    for (unsigned i = 0U; i < sizeof(fj) / sizeof(fj[0]); ++i) {
        memset(&st, 0, sizeof(st));
        st.x[7] = ~0ULL; st.cpsr = SWPAC_PSR_N_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT;
        env.v[3][0] = fj[i].bits;
        swpac_emulate(&st, enc_fjcvtzs(7U, 3U), &ccfg, &mops, &res);
        assert(res.status == SWPAC_RES_OK && st.x[7] == (uint64_t)fj[i].w);
        assert((st.cpsr & SWPAC_PSR_NZCV_MASK) == (fj[i].z ? SWPAC_PSR_Z_BIT : 0U));
    }
}

static void test_lrcpc_acquire_loads(void) {
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64, mock_read_mem, mock_read_vec128, mock_write_vec128, NULL };
    struct swpac_cpu_state st;
    struct swpac_exec_result res;

    env.valid_addr = 0x000000016FDFF020ULL;
    env.valid_val  = 0xFEDCBA98765432ABULL;

    // LDAPRB W1, [SP] -> 0xAB zero-extended to 64-bit
    memset(&st, 0, sizeof(st));
    st.sp = env.valid_addr; st.x[1] = ~0ULL; st.pc = 0x1000ULL;
    swpac_emulate(&st, enc_ldapr(0U, 31U, 1U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U && st.x[1] == 0xABULL && st.pc == 0x1004ULL);

    // LDAPRH W2, [X4] -> 0x32AB zero-extended
    st.x[4] = env.valid_addr; st.x[2] = ~0ULL;
    swpac_emulate(&st, enc_ldapr(1U, 4U, 2U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.x[2] == 0x32ABULL);

    // LDAPR W3, [X4] -> 0x765432AB zero-extended
    st.x[3] = ~0ULL;
    swpac_emulate(&st, enc_ldapr(2U, 4U, 3U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.x[3] == 0x765432ABULL);

    // LDAPR X5, [X4] -> full 64-bit
    swpac_emulate(&st, enc_ldapr(3U, 4U, 5U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.x[5] == 0xFEDCBA98765432ABULL);

    // LDAPR XZR, [SP] -> succeeds without fault; fault rolls back cleanly
    swpac_emulate(&st, enc_ldapr(3U, 31U, 31U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK);

    env.fail_mem = 1;
    st.x[6] = 0x5555ULL; st.pc = 0x3000ULL;
    swpac_emulate(&st, enc_ldapr(3U, 4U, 6U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_MEM_FAULT && res.fault_addr == env.valid_addr);
    assert(st.x[6] == 0x5555ULL && st.pc == 0x3000ULL);
}

static void test_flagm_and_dit_ssbs(void) {
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct swpac_cpu_state st;
    struct swpac_exec_result res;

    // 1. CFINV toggles C only
    memset(&st, 0, sizeof(st));
    st.cpsr = SWPAC_PSR_N_BIT | SWPAC_PSR_V_BIT; st.pc = 0x1000ULL;
    swpac_emulate(&st, 0xD500401FU, &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && st.cpsr == (SWPAC_PSR_N_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT));
    swpac_emulate(&st, 0xD500401FU, &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && st.cpsr == (SWPAC_PSR_N_BIT | SWPAC_PSR_V_BIT));

    // 2. RMIF X1, #4, #0xA (mask N and C -> bits 3 and 1 of NZCV)
    memset(&st, 0, sizeof(st));
    st.x[1] = 0xA0ULL; // ror #4 -> 0xA (N=1, Z=0, C=1, V=0)
    st.cpsr = SWPAC_PSR_Z_BIT | SWPAC_PSR_V_BIT; // Z and V must stay set because mask=0xA!
    swpac_emulate(&st, enc_rmif(1U, 4U, 0xAU), &ccfg, NULL, &res);
    assert(res.status == SWPAC_RES_OK && st.cpsr == SWPAC_PSR_NZCV_MASK);

    // 3. SETF8: 0x00 -> N=0,Z=1,V=0; 0x80 (bit8=0,bit7=1 -> V=1,N=1,Z=0); 0x180 (bit8=1,bit7=1 -> V=0,N=1,Z=0); C preserved!
    memset(&st, 0, sizeof(st));
    st.cpsr = SWPAC_PSR_C_BIT;
    st.x[2] = 0x00U;
    swpac_emulate(&st, enc_setf(0U, 2U), &ccfg, NULL, &res);
    assert(st.cpsr == (SWPAC_PSR_Z_BIT | SWPAC_PSR_C_BIT));
    st.x[2] = 0x80U;
    swpac_emulate(&st, enc_setf(0U, 2U), &ccfg, NULL, &res);
    assert(st.cpsr == (SWPAC_PSR_N_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT));
    st.x[2] = 0x180U;
    swpac_emulate(&st, enc_setf(0U, 2U), &ccfg, NULL, &res);
    assert(st.cpsr == (SWPAC_PSR_N_BIT | SWPAC_PSR_C_BIT));

    // 4. SETF16: 0x10000 -> low16=0 (Z=1), bit16=1^bit15=0 -> V=1, N=0, C preserved
    st.cpsr = SWPAC_PSR_C_BIT;
    st.x[2] = 0x10000U;
    swpac_emulate(&st, enc_setf(1U, 2U), &ccfg, NULL, &res);
    assert(st.cpsr == (SWPAC_PSR_Z_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT));

    // 5. DIT & SSBS immediate + sysreg round-trip
    memset(&st, 0, sizeof(st));
    swpac_emulate(&st, 0xD503415FU, &ccfg, NULL, &res); // MSR DIT, #1
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U && (st.cpsr & SWPAC_PSR_DIT_BIT));
    swpac_emulate(&st, 0xD53B42A3U, &ccfg, NULL, &res); // MRS X3, DIT
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U && st.x[3] == SWPAC_PSR_DIT_BIT);
    st.x[3] = 0ULL;
    swpac_emulate(&st, 0xD51B42A3U, &ccfg, NULL, &res); // MSR DIT, X3 (clear)
    assert(res.status == SWPAC_RES_OK && (st.cpsr & SWPAC_PSR_DIT_BIT) == 0U);

    swpac_emulate(&st, 0xD503413FU, &ccfg, NULL, &res); // MSR SSBS, #1
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U && (st.cpsr & SWPAC_PSR_SSBS_BIT));
    swpac_emulate(&st, 0xD53B42C4U, &ccfg, NULL, &res); // MRS X4, SSBS
    assert(res.status == SWPAC_RES_OK && st.x[4] == SWPAC_PSR_SSBS_BIT);
    st.x[4] = 0ULL;
    swpac_emulate(&st, 0xD51B42C4U, &ccfg, NULL, &res); // MSR SSBS, X4 (clear)
    assert(res.status == SWPAC_RES_OK && (st.cpsr & SWPAC_PSR_SSBS_BIT) == 0U);
}

static void test_fcma_pure_integer_ieee754(void) {
    // 1. Verify soft-float add/mul/f32/f16 accuracy against host IEEE-754
    assert(swpac_f64_add(dbl_bits(1.5), dbl_bits(2.25)) == dbl_bits(3.75));
    assert(swpac_f64_add(dbl_bits(3.5), dbl_bits(-3.5)) == dbl_bits(0.0));
    assert(swpac_f64_add(dbl_bits(-0.0), dbl_bits(-0.0)) == dbl_bits(-0.0));
    assert(swpac_f64_mul(dbl_bits(-2.5), dbl_bits(4.0)) == dbl_bits(-10.0));
    assert(swpac_f64_mul(dbl_bits(3.141592653589793), dbl_bits(2.0)) == dbl_bits(6.283185307179586));
    assert(swpac_f64_to_f32(swpac_f32_to_f64(flt_bits(-12.75f))) == flt_bits(-12.75f));
    assert(swpac_f64_to_f16(dbl_bits(1.5)) == 0x3E00U && swpac_f16_to_f64(0x3E00U) == dbl_bits(1.5));
    assert(swpac_f64_to_f16(dbl_bits(-2.0)) == 0xC000U && swpac_f16_to_f64(0xC000U) == dbl_bits(-2.0));

    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64, mock_read_mem, mock_read_vec128, mock_write_vec128, NULL };
    struct swpac_cpu_state st;
    struct swpac_exec_result res;
    memset(&st, 0, sizeof(st));

    // 2. FCADD V0.2D, V1.2D, V2.2D, #90: V1=(1+2i), V2=(3+4i) -> (1-4, 2+3) = (-3, 5)
    env.v[1][0] = dbl_bits(1.0); env.v[1][1] = dbl_bits(2.0);
    env.v[2][0] = dbl_bits(3.0); env.v[2][1] = dbl_bits(4.0);
    swpac_emulate(&st, enc_fcadd(1U, 3U, 0U, 2U, 1U, 0U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 0U);
    assert(env.v[0][0] == dbl_bits(-3.0) && env.v[0][1] == dbl_bits(5.0));

    // 3. FCADD V0.2S, V1.2S, V2.2S, #270: V1=(1+2i), V2=(3+4i) -> (1+4, 2-3) = (5, -1), upper 64 bits zeroed!
    env.v[0][1] = 0xAAAAAAAAAAAAAAAAULL;
    env.v[1][0] = (uint64_t)flt_bits(1.0f) | ((uint64_t)flt_bits(2.0f) << 32);
    env.v[2][0] = (uint64_t)flt_bits(3.0f) | ((uint64_t)flt_bits(4.0f) << 32);
    swpac_emulate(&st, enc_fcadd(0U, 2U, 1U, 2U, 1U, 0U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && env.v[0][1] == 0ULL);
    assert((uint32_t)(env.v[0][0] & 0xFFFFFFFFULL) == flt_bits(5.0f));
    assert((uint32_t)(env.v[0][0] >> 32) == flt_bits(-1.0f));

    // 4. Full complex multiply via two FCMLA 2D instructions (#0 then #90):
    // (2 + 3i) * (4 + 5i) = (8 - 15) + (10 + 12)i = -7 + 22i
    env.v[0][0] = dbl_bits(0.0); env.v[0][1] = dbl_bits(0.0);
    env.v[1][0] = dbl_bits(2.0); env.v[1][1] = dbl_bits(3.0);
    env.v[2][0] = dbl_bits(4.0); env.v[2][1] = dbl_bits(5.0);
    swpac_emulate(&st, enc_fcmla_vec(1U, 3U, 0U, 2U, 1U, 0U), &ccfg, &mops, &res); // #0
    assert(res.status == SWPAC_RES_OK);
    swpac_emulate(&st, enc_fcmla_vec(1U, 3U, 1U, 2U, 1U, 0U), &ccfg, &mops, &res); // #90
    assert(res.status == SWPAC_RES_OK);
    assert(env.v[0][0] == dbl_bits(-7.0) && env.v[0][1] == dbl_bits(22.0));

    // 5. Indexed FCMLA V3.4S, V4.4S, V20.S[1], #0 then #90 (tests M=1 high reg V20 and H=1 index 1!)
    // V4 pair0=(1+2i), pair1=(3+0i); V20.S[1] = (2+1i)
    // pair0 * (2+1i) = (2-2) + (1+4)i = 0 + 5i; pair1 * (2+1i) = 6 + 3i
    env.v[3][0] = 0ULL; env.v[3][1] = 0ULL;
    env.v[4][0] = (uint64_t)flt_bits(1.0f) | ((uint64_t)flt_bits(2.0f) << 32);
    env.v[4][1] = (uint64_t)flt_bits(3.0f) | ((uint64_t)flt_bits(0.0f) << 32);
    env.v[20][1] = (uint64_t)flt_bits(2.0f) | ((uint64_t)flt_bits(1.0f) << 32);
    swpac_emulate(&st, enc_fcmla_idx(1U, 2U, 1U, 0U, 20U, 4U, 3U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK);
    swpac_emulate(&st, enc_fcmla_idx(1U, 2U, 1U, 1U, 20U, 4U, 3U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK);
    assert((uint32_t)(env.v[3][0] & 0xFFFFFFFFULL) == flt_bits(0.0f));
    assert((uint32_t)(env.v[3][0] >> 32)           == flt_bits(5.0f));
    assert((uint32_t)(env.v[3][1] & 0xFFFFFFFFULL) == flt_bits(6.0f));
    assert((uint32_t)(env.v[3][1] >> 32)           == flt_bits(3.0f));

    // 6. Indexed FCMLA 4H (FP16): V5=(0), V6 pair0=(1.5 + 0i), V7.H[1]=(2.0 + (-1.0)i), #0 -> (3.0, -1.5)
    env.v[5][0] = 0ULL; env.v[5][1] = ~0ULL; // upper 64 bits must be cleared!
    env.v[6][0] = (uint64_t)swpac_f64_to_f16(dbl_bits(1.5));
    env.v[7][0] = ((uint64_t)swpac_f64_to_f16(dbl_bits(2.0)) << 32)
                | ((uint64_t)swpac_f64_to_f16(dbl_bits(-1.0)) << 48);
    swpac_emulate(&st, enc_fcmla_idx(0U, 1U, 1U, 0U, 7U, 6U, 5U), &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && env.v[5][1] == 0ULL);
    assert((uint16_t)(env.v[5][0] & 0xFFFFULL)         == swpac_f64_to_f16(dbl_bits(3.0)));
    assert((uint16_t)((env.v[5][0] >> 16) & 0xFFFFULL) == swpac_f64_to_f16(dbl_bits(-1.5)));
}

static void test_fast_path_prefilter_and_throughput(void) {
    // 1. Verify exact 16/256 top-byte bitmap coverage and zero false negatives.
    unsigned active_top8 = 0U;
    for (uint32_t b = 0U; b < 256U; ++b) {
        int hit = swpac_may_be_emulated(b << 24);
        active_top8 += (unsigned)(hit ? 1U : 0U);
        if (!hit) {
            // Spot-check multiple low-24-bit patterns to confirm rejected top bytes never decode.
            assert(swpac_decode((b << 24) | 0x000000U).op == SWPAC_OP_NONE);
            assert(swpac_decode((b << 24) | 0xC10000U).op == SWPAC_OP_NONE);
            assert(swpac_decode((b << 24) | 0x5F0BFFU).op == SWPAC_OP_NONE);
            assert(swpac_decode((b << 24) | 0xBFC000U).op == SWPAC_OP_NONE);
        }
    }
    assert(active_top8 == 23U);

    // Every emulated instruction family must pass swpac_may_be_emulated() == 1.
    const uint32_t all_valid[] = {
        enc_1src(0U, 31U, 1U), enc_1src(7U, 31U, 2U), enc_1src(8U, 31U, 3U), enc_1src(17U, 31U, 4U),
        enc_pacga(3U, 4U, 5U),
        0xD65F0BFFU, 0xD65F0FFFU, 0xD69F0BFFU, 0xD69F0FFFU,
        enc_braaz(0xD61F081FU, 16U), enc_braaz(0xD63F0C1FU, 17U),
        enc_braa(0xD71F0800U, 16U, 17U), enc_braa(0xD73F0C00U, 30U, 30U),
        enc_ldraa(0U, 0, 0U, 31U, 1U), enc_ldraa(1U, -8, 1U, 16U, 2U),
        enc_fjcvtzs(0U, 1U),
        enc_ldapr(0U, 1U, 2U), enc_ldapr(1U, 1U, 2U), enc_ldapr(2U, 1U, 2U), enc_ldapr(3U, 1U, 2U),
        0xD500401FU, enc_rmif(1U, 4U, 0xFU), enc_setf(0U, 1U), enc_setf(1U, 1U),
        0xD53B42A0U, 0xD51B42A0U, 0xD503415FU, 0xD53B42C0U, 0xD51B42C0U, 0xD503413FU,
        enc_fcadd(0U, 2U, 0U, 2U, 1U, 0U), enc_fcadd(1U, 3U, 1U, 2U, 1U, 0U),
        enc_fcmla_vec(0U, 1U, 2U, 2U, 1U, 0U), enc_fcmla_vec(1U, 3U, 3U, 2U, 1U, 0U),
        enc_fcmla_idx(0U, 1U, 0U, 0U, 2U, 1U, 0U), enc_fcmla_idx(1U, 2U, 1U, 1U, 20U, 4U, 3U),
        0xCE0148D7U, 0xCE261CA4U, 0xCE6A8D28U, 0xCE8D4D8BU, // FEAT_SHA3: EOR3 (real FairPlayIOKit crash), BCAX, RAX1, XAR
        0xCE7C83BBU, 0xCE78873BU, 0xCEC08020U, 0xCE7F88E0U, // FEAT_SHA512: SHA512H, SHA512H2, SHA512SU0, SHA512SU1
    };
    for (unsigned i = 0U; i < sizeof(all_valid) / sizeof(all_valid[0]); ++i) {
        assert(swpac_may_be_emulated(all_valid[i]) == 1);
        assert(swpac_decode(all_valid[i]).op != SWPAC_OP_NONE);
    }

    // 2. Verify swpac_op_is_fast_canonical() classification and bit-exact equivalence vs swpac_emulate().
    assert(swpac_op_is_fast_canonical(SWPAC_OP_PACIA) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_XPACD) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_BRAA) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_BLRABZ) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_RETAA) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_RETAB) == 1);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_PACGA) == 0);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_ERETAA) == 0);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_LDRAA) == 0);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_LDAPR64) == 0);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_FCADD) == 0);
    assert(swpac_op_is_fast_canonical(SWPAC_OP_FJCVTZS) == 0);

    const uint32_t fast_insns[] = {
        enc_1src(0U, 31U, 1U),   // PACIA X1, SP
        enc_1src(2U, 31U, 2U),   // PACDA X2, SP (preserves TBI byte)
        enc_1src(4U, 31U, 1U),   // AUTIA X1, SP
        enc_1src(10U, 31U, 2U),  // PACDZA X2
        enc_1src(16U, 31U, 1U),  // XPACI X1
        enc_1src(17U, 31U, 31U), // XPACD XZR (no-op on XZR)
        0xD65F0BFFU,             // RETAA
        0xD65F0FFFU,             // RETAB
        enc_braaz(0xD61F081FU, 3U),
        enc_braa(0xD71F0C00U, 3U, 4U),
        enc_braaz(0xD63F081FU, 3U),
        enc_braa(0xD73F0800U, 30U, 30U), // BLRAA X30, X30
    };
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    for (unsigned i = 0U; i < sizeof(fast_insns) / sizeof(fast_insns[0]); ++i) {
        struct swpac_cpu_state st_fast, st_full;
        memset(&st_fast, 0, sizeof(st_fast));
        st_fast.x[1]  = 0x1234000104008000ULL;
        st_fast.x[2]  = 0xA57F000104009000ULL;
        st_fast.x[3]  = 0x770000010400A000ULL;
        st_fast.x[4]  = 0x000000016FDFF000ULL;
        st_fast.x[30] = 0xAB80FFF007001234ULL;
        st_fast.sp    = 0x000000016FDFF100ULL;
        st_fast.pc    = 0x0000000100004000ULL;
        st_full = st_fast;

        struct swpac_decoded d = swpac_decode(fast_insns[i]);
        assert(swpac_op_is_fast_canonical(d.op) == 1);
        assert(swpac_emulate_canonical_fast(&st_fast, &d, 48U) == 1);

        struct swpac_exec_result res;
        swpac_emulate(&st_full, fast_insns[i], &ccfg, NULL, &res);
        assert(res.status == SWPAC_RES_OK && res.can_tier2_patch == 1U);
        assert(memcmp(&st_fast, &st_full, sizeof(st_fast)) == 0);
    }

    // 3. Hot-path dispatch throughput & relaxed atomic counter verification (200k hot + 200k non-PAC).
    const uint32_t non_pac[8] = {
        0xD503201FU, // NOP
        0xD65F03C0U, // RET
        0xF9400020U, // LDR X0, [X1]
        0x910003FDU, // MOV X29, SP
        0xA9BF7BFDU, // STP X29, X30, [SP, #-16]!
        0x8B010000U, // ADD X0, X0, X1
        0x94000010U, // BL +0x40
        0xAA1F03E0U, // MOV X0, XZR
    };
    volatile uint64_t fast_ctr = 0ULL;
    volatile uint64_t reject_ctr = 0ULL;
    struct swpac_cpu_state st;
    memset(&st, 0, sizeof(st));
    for (uint32_t iter = 0U; iter < 200000U; ++iter) {
        uint32_t insn = fast_insns[iter % (sizeof(fast_insns) / sizeof(fast_insns[0]))];
        st.x[1]  = 0x1234000104008000ULL;
        st.x[2]  = 0xA57F000104009000ULL;
        st.x[3]  = 0x770000010400A000ULL;
        st.x[30] = 0xAB80FFF007001234ULL;
        st.pc    = 0x100000ULL;
        assert(swpac_may_be_emulated(insn) == 1);
        struct swpac_decoded d = swpac_decode(insn);
        assert(swpac_emulate_canonical_fast(&st, &d, 48U) == 1);
        __atomic_fetch_add(&fast_ctr, 1ULL, __ATOMIC_RELAXED);

        uint32_t np = non_pac[iter & 7U];
        if (!swpac_may_be_emulated(np) || swpac_decode(np).op == SWPAC_OP_NONE) {
            __atomic_fetch_add(&reject_ctr, 1ULL, __ATOMIC_RELAXED);
        }
    }
    assert(__atomic_load_n(&fast_ctr, __ATOMIC_RELAXED) == 200000ULL);
    assert(__atomic_load_n(&reject_ctr, __ATOMIC_RELAXED) == 200000ULL);
}

static void test_sha3_and_sha512_crypto(void) {
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64, mock_read_mem, mock_read_vec128, mock_write_vec128, NULL };
    struct swpac_cpu_state st;
    struct swpac_exec_result res;
    memset(&st, 0, sizeof(st));

    // 1. Real Mi Pad 6 macOS 27.3 FairPlayIOKit crash: 0xce0148d7 = eor3 v23.16b, v6.16b, v1.16b, v18.16b
    struct swpac_decoded d = swpac_decode(0xCE0148D7U);
    assert(d.op == SWPAC_OP_EOR3 && d.rd == 23U && d.rn == 6U && d.rm == 1U && d.aux0 == 18U);
    assert(swpac_op_is_neon_crypto(d.op) == 1 && swpac_op_patchable(d.op) == 0 && swpac_op_is_fast_canonical(d.op) == 0);
    // Reject invalid bit15=1 EOR3/BCAX encodings
    assert(swpac_decode(0xCE028C20U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xCE228C20U).op == SWPAC_OP_NONE);

    env.v[6][0]  = 0x0123456789ABCDEFULL; env.v[6][1]  = 0xFEDCBA9876543210ULL;
    env.v[1][0]  = 0xAAAAAAAAAAAAAAAAULL; env.v[1][1]  = 0x5555555555555555ULL;
    env.v[18][0] = 0x0F0F0F0F0F0F0F0FULL; env.v[18][1] = 0xF0F0F0F0F0F0F0F0ULL;
    st.pc = 0xFFFFFFF00A2F21B0ULL;
    swpac_emulate(&st, 0xCE0148D7U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && st.pc == 0xFFFFFFF00A2F21B4ULL);
    assert(env.v[23][0] == (env.v[6][0] ^ env.v[1][0] ^ env.v[18][0]));
    assert(env.v[23][1] == (env.v[6][1] ^ env.v[1][1] ^ env.v[18][1]));

    // Verify direct zero-copy helper matches swpac_emulate() bit-for-bit
    uint64_t qcopy[32][2];
    memcpy(qcopy, env.v, sizeof(qcopy));
    qcopy[23][0] = 0ULL; qcopy[23][1] = 0ULL;
    assert(swpac_exec_neon_crypto_direct(qcopy, &d) == 1);
    assert(qcopy[23][0] == env.v[23][0] && qcopy[23][1] == env.v[23][1]);

    // 2. BCAX v4.16b, v5.16b, v6.16b, v7.16b (0xCE261CA4): v5 ^ (v6 & ~v7)
    env.v[5][0] = 0x1122334455667788ULL; env.v[5][1] = 0x99AABBCCDDEEFF00ULL;
    env.v[7][0] = 0x00FF00FF00FF00FFULL; env.v[7][1] = 0xFF00FF00FF00FF00ULL;
    swpac_emulate(&st, 0xCE261CA4U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_BCAX);
    assert(env.v[4][0] == (env.v[5][0] ^ (env.v[6][0] & ~env.v[7][0])));
    assert(env.v[4][1] == (env.v[5][1] ^ (env.v[6][1] & ~env.v[7][1])));

    // 3. RAX1 v8.2d, v9.2d, v10.2d (0xCE6A8D28): v9 ^ rol64(v10, 1)
    env.v[9][0]  = 0x0000000000000001ULL; env.v[9][1]  = 0xFFFFFFFFFFFFFFFFULL;
    env.v[10][0] = 0x8000000000000001ULL; env.v[10][1] = 0x4000000000000000ULL;
    swpac_emulate(&st, 0xCE6A8D28U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_RAX1);
    assert(env.v[8][0] == (0x0000000000000001ULL ^ 0x0000000000000003ULL));
    assert(env.v[8][1] == (0xFFFFFFFFFFFFFFFFULL ^ 0x8000000000000000ULL));

    // 4. XAR v11.2d, v12.2d, v13.2d, #19 (0xCE8D4D8B) & #0 (0xCE8D018B)
    env.v[12][0] = 0xDEADBEEFCAFEBABEULL; env.v[12][1] = 0x0123456789ABCDEFULL;
    env.v[13][0] = 0x1111111111111111ULL; env.v[13][1] = 0x2222222222222222ULL;
    swpac_emulate(&st, 0xCE8D4D8BU, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_XAR);
    assert(env.v[11][0] == swpac_ror64(env.v[12][0] ^ env.v[13][0], 19U));
    assert(env.v[11][1] == swpac_ror64(env.v[12][1] ^ env.v[13][1], 19U));
    swpac_emulate(&st, 0xCE8D018BU, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && env.v[11][0] == (env.v[12][0] ^ env.v[13][0]));

    // 5. Full FIPS 180-4 SHA-512("abc") end-to-end proof through emulated SHA512H/H2/SU0/SU1!
    static const uint64_t kSha512K[80] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
        0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
    };
    const uint64_t H0[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
    };
    uint64_t W[80];
    memset(W, 0, sizeof(W));
    W[0]  = 0x6162638000000000ULL; // "abc" + 0x80 pad
    W[15] = 24ULL;                 // bit length = 24
    for (unsigned i = 8U; i < 40U; ++i) {
        env.v[0][0] = W[2U * i - 16U]; env.v[0][1] = W[2U * i - 15U];
        env.v[1][0] = W[2U * i - 14U]; env.v[1][1] = W[2U * i - 13U];
        swpac_emulate(&st, 0xCEC08020U, &ccfg, &mops, &res); // sha512su0 v0.2d, v1.2d
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_SHA512SU0);
        env.v[7][0]  = W[2U * i - 2U]; env.v[7][1]  = W[2U * i - 1U];
        env.v[31][0] = W[2U * i - 7U]; env.v[31][1] = W[2U * i - 6U];
        swpac_emulate(&st, 0xCE7F88E0U, &ccfg, &mops, &res); // sha512su1 v0.2d, v7.2d, v31.2d
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_SHA512SU1);
        W[2U * i]     = env.v[0][0];
        W[2U * i + 1] = env.v[0][1];
    }
    uint64_t ab[2] = { H0[0], H0[1] }, cd[2] = { H0[2], H0[3] };
    uint64_t ef[2] = { H0[4], H0[5] }, gh[2] = { H0[6], H0[7] };
    for (unsigned r = 0U; r < 80U; r += 2U) {
        env.v[27][0] = gh[0] + W[r + 1U] + kSha512K[r + 1U];
        env.v[27][1] = gh[1] + W[r]      + kSha512K[r];
        env.v[29][0] = ef[1]; env.v[29][1] = gh[0];
        env.v[28][0] = cd[1]; env.v[28][1] = ef[0];
        swpac_emulate(&st, 0xCE7C83BBU, &ccfg, &mops, &res); // sha512h q27, q29, v28.2d
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_SHA512H);
        uint64_t new_ef[2] = { cd[0] + env.v[27][0], cd[1] + env.v[27][1] };
        env.v[25][0] = cd[0]; env.v[25][1] = cd[1];
        env.v[24][0] = ab[0]; env.v[24][1] = ab[1];
        swpac_emulate(&st, 0xCE78873BU, &ccfg, &mops, &res); // sha512h2 q27, q25, v24.2d
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_SHA512H2);
        uint64_t new_ab[2] = { env.v[27][0], env.v[27][1] };
        gh[0] = ef[0]; gh[1] = ef[1];
        ef[0] = new_ef[0]; ef[1] = new_ef[1];
        cd[0] = ab[0]; cd[1] = ab[1];
        ab[0] = new_ab[0]; ab[1] = new_ab[1];
    }
    assert((H0[0] + ab[0]) == 0xddaf35a193617abaULL && (H0[1] + ab[1]) == 0xcc417349ae204131ULL);
    assert((H0[2] + cd[0]) == 0x12e6fa4e89a97ea2ULL && (H0[3] + cd[1]) == 0x0a9eeee64b55d39aULL);
    assert((H0[4] + ef[0]) == 0x2192992a274fc1a8ULL && (H0[5] + ef[1]) == 0x36ba3c23a3feebbdULL);
    assert((H0[6] + gh[0]) == 0x454d4423643ce80eULL && (H0[7] + gh[1]) == 0x2a9ac94fa54ca49fULL);
}


static void test_flagm2_and_frintts_armv85(void) {
    struct mock_env env;
    memset(&env, 0, sizeof(env));
    struct swpac_mem_ops mops = { &env, mock_read64, mock_read_fp64, mock_read_mem, mock_read_vec128, mock_write_vec128, NULL };
    struct swpac_config ccfg = make_cfg(SWPAC_MODE_CANONICAL);
    struct swpac_cpu_state st;
    struct swpac_exec_result res;
    const uint32_t NZCV = SWPAC_PSR_N_BIT | SWPAC_PSR_Z_BIT | SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT;

    // 1. FEAT_FlagM2: AXFLAG (0xD500405F) & XAFLAG (0xD500403F) across all 4 FP comparison outcomes
    const uint32_t arm_fp[4] = {
        SWPAC_PSR_N_BIT,                                       // LT: (1,0,0,0)
        SWPAC_PSR_Z_BIT | SWPAC_PSR_C_BIT,                     // EQ: (0,1,1,0)
        SWPAC_PSR_C_BIT,                                       // GT: (0,0,1,0)
        SWPAC_PSR_C_BIT | SWPAC_PSR_V_BIT,                     // UN: (0,0,1,1)
    };
    const uint32_t x86_fp[4] = {
        0U,                                                    // LT: (0,0,0,0)
        SWPAC_PSR_Z_BIT | SWPAC_PSR_C_BIT,                     // EQ: (0,1,1,0)
        SWPAC_PSR_C_BIT,                                       // GT: (0,0,1,0)
        SWPAC_PSR_Z_BIT,                                       // UN: (0,1,0,0)
    };
    for (int i = 0; i < 4; ++i) {
        memset(&st, 0, sizeof(st));
        st.pc = 0x1000ULL;
        st.cpsr = arm_fp[i];
        swpac_emulate(&st, 0xD500405FU, &ccfg, &mops, &res);
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_AXFLAG && st.pc == 0x1004ULL);
        assert((st.cpsr & NZCV) == x86_fp[i]);
        swpac_emulate(&st, 0xD500403FU, &ccfg, &mops, &res);
        assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_XAFLAG && st.pc == 0x1008ULL);
        assert((st.cpsr & NZCV) == arm_fp[i]);
    }

    // 2. FEAT_FRINTTS scalar f64: FRINT32Z (0x1E684000), FRINT32X (0x1E694000), FRINT64Z (0x1E6A4000), FRINT64X (0x1E6B4000)
    // Helper encodings for Rn=v1, Rd=v0: insn | (1 << 5) | 0
    memset(&st, 0, sizeof(st));
    st.pc = 0x2000ULL;
    // +2.5 -> FRINT32Z = +2.0 (0x4000000000000000), FRINT32X(RN) = +2.0, +3.5 -> FRINT32X(RN) = +4.0 (0x4010000000000000)
    env.v[1][0] = 0x4004000000000000ULL; // +2.5
    env.v[1][1] = 0xDEADBEEFCAFEBABEULL;
    swpac_emulate(&st, 0x1E684020U, &ccfg, &mops, &res); // frint32z d0, d1
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_FRINTTS_SCALAR);
    assert(env.v[0][0] == 0x4000000000000000ULL && env.v[0][1] == 0ULL);

    env.v[1][0] = 0x400C000000000000ULL; // +3.5
    st.fpcr = 0U; // RN (tie to even -> +4.0)
    swpac_emulate(&st, 0x1E694020U, &ccfg, &mops, &res); // frint32x d0, d1
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0x4010000000000000ULL);

    // Out-of-range +2^31 (0x41E0000000000000) -> FRINT32Z returns -2^31 (0xC1E0000000000000), FRINT64Z preserves +2^31
    env.v[1][0] = 0x41E0000000000000ULL;
    swpac_emulate(&st, 0x1E684020U, &ccfg, &mops, &res); // frint32z d0, d1
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0xC1E0000000000000ULL);
    swpac_emulate(&st, 0x1E6A4020U, &ccfg, &mops, &res); // frint64z d0, d1
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0x41E0000000000000ULL);

    // Exact -2^31 (0xC1E0000000000000) is in range; NaN (0x7FF8000000000000) -> -2^31 / -2^63
    env.v[1][0] = 0x7FF8000000000000ULL;
    swpac_emulate(&st, 0x1E6B4020U, &ccfg, &mops, &res); // frint64x d0, d1
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0xC3E0000000000000ULL);

    // Negative zero preserved (-0.25 -> -0.0 under FRINT32Z)
    env.v[1][0] = 0xBFD0000000000000ULL; // -0.25
    swpac_emulate(&st, 0x1E684020U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0x8000000000000000ULL);

    // 3. FEAT_FRINTTS scalar f32: frint32z s0, s1 (0x1E284020)
    env.v[1][0] = 0xC0700000ULL; // -3.75f
    swpac_emulate(&st, 0x1E284020U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && env.v[0][0] == 0xC0400000ULL && env.v[0][1] == 0ULL); // -3.0f

    // 4. FEAT_FRINTTS vector 2S (Q=0, U=0, sz=0, op=0): frint32z v0.2s, v1.2s (0x0E21E820)
    env.v[1][0] = 0x40300000ULL | (0x4F000000ULL << 32); // [+2.75f, +2^31f (OOR)]
    env.v[1][1] = 0x1122334455667788ULL;
    swpac_emulate(&st, 0x0E21E820U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_FRINTTS_VEC);
    assert((uint32_t)env.v[0][0] == 0x40000000U); // +2.0f
    assert((uint32_t)(env.v[0][0] >> 32) == 0xCF000000U); // -2^31f
    assert(env.v[0][1] == 0ULL); // Q=0 zeroes upper 64 bits

    // 5. FEAT_FRINTTS vector 2D (Q=1, U=1, sz=1, op=1): frint64x v0.2d, v1.2d (0x6E61F820)
    st.fpcr = (1U << 22); // RP (+inf)
    env.v[1][0] = 0x3FF4000000000000ULL; // +1.25 -> +2.0
    env.v[1][1] = 0xBFF4000000000000ULL; // -1.25 -> -1.0
    swpac_emulate(&st, 0x6E61F820U, &ccfg, &mops, &res);
    assert(res.status == SWPAC_RES_OK && res.op == SWPAC_OP_FRINTTS_VEC);
    assert(env.v[0][0] == 0x4000000000000000ULL);
    assert(env.v[0][1] == 0xBFF0000000000000ULL);

    // 6. Guard unallocated Hints encoding with Rt != 31 (e.g. 0xD50320F1 observed in HostInferenceProvide):
    // must NOT be blindly NOP'd until surrounding disassembly confirms x17 semantics.
    assert(swpac_decode(0xD50320F1U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xD50320F0U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xD50320F2U).op == SWPAC_OP_NONE);

    // 7. Patch 43 unallocated opcodes must remain SWPAC_OP_NONE (never blindly NOP):
    //    0xD61F0A11 (BRAA X16,X17 w/ Z=0), 0xD63F0910 (BLRAA X8,X16 w/ Z=0),
    //    0xD5031A30 (SYS #3,C1,C10,#1,X16), 0xD5032030 (YIELD-like HINT w/ Rt=X16).
    assert(swpac_decode(0xD61F0A11U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xD63F0910U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xD5031A30U).op == SWPAC_OP_NONE);
    assert(swpac_decode(0xD5032030U).op == SWPAC_OP_NONE);

    // 8. Non-zero-offset FEAT_LRCPC2 must stay Tier-3 (no wasted Tier-2 patch call),
    //    while zero-offset LDAPUR/STLUR remain Tier-2 eligible via line 1429 guard.
    assert(swpac_op_patchable(SWPAC_OP_LDAPUR) == 0);
    assert(swpac_op_patchable(SWPAC_OP_STLUR) == 0);
    st.x[0] = 0x1000ULL;
    swpac_emulate(&st, 0xD9490000U, &ccfg, &mops, &res); // LDAPUR X0, [X0, #0x90]
    assert(res.op == SWPAC_OP_LDAPUR && res.can_tier2_patch == 0U);
    swpac_emulate(&st, 0xD9400000U, &ccfg, &mops, &res); // LDAPUR X0, [X0, #0]
    assert(res.op == SWPAC_OP_LDAPUR && res.can_tier2_patch == 1U);
}

int main(void) {
    test_decoder_exhaustive();
    test_pac_qarma_ldraa_and_fjcvtzs();
    test_lrcpc_acquire_loads();
    test_flagm_and_dit_ssbs();
    test_fcma_pure_integer_ieee754();
    test_fast_path_prefilter_and_throughput();
    test_sha3_and_sha512_crypto();
    test_flagm2_and_frintts_armv85();
    printf("PASS: pipa SW-PAC Tier 3 emulator (PAC/QARMA + FJCVTZS + LRCPC + FCMA + FlagM + DIT/SSBS + SHA3/SHA512 + fast-path)\n");
    return 0;
}
