// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C11 ARMv8.3+ Software PAC & FJCVTZS decoder, QARMA-64 engine, and EL0/EL1 trap emulator
// for Xiaomi Pad 6 (pipa, SM8250 Cortex-A77/A55 — ARMv8.2-A without hardware FEAT_PAuth/FEAT_JSCVT).
//
// Encodings verified against ARM Architecture Reference Manual (ARM DDI 0487, A64 ISA):
//   - Data-processing (1 source):  0xDAC10000..0xDAC147FF  (PACIA/B/DA/B, PACIZA/B/DZA/B,
//                                                           AUTIA/B/DA/B, AUTIZA/B/DZA/B, XPACI/D)
//   - Data-processing (2 source):  0x9AC03000 / 0xFFE0FC00 (PACGA Xd, Xn, Xm|SP)
//   - Unconditional branch (reg):  0xD61F081F..0xD73F0FFF  (BRAA/B, BRAAZ/BZ, BLRAA/B, BLRAAZ/BZ,
//                                                           RETAA/B, ERETAA/B)
//   - Load register (PAC):         0xF8200400 / 0xFF200400 (LDRAA/B Xt, [Xn|SP{, #simm10*8}]{!})
//   - Floating-point JS convert:   0x1E7E0000 / 0xFFFFFC00 (FJCVTZS Wd, Dn — FEAT_JSCVT)
//
// Modes:
//   - SWPAC_MODE_CANONICAL (default, `sw-pac=canonical`): ultra-fast strip/canonical mode aligned with
//     Tier 1 static rewriter and Tier 2 trap-once in-place patcher (`pipa_swpac_try_patch`).
//   - SWPAC_MODE_QARMA (optional, `sw-pac=qarma`): full software QARMA-64 (5-round ARMv8.3 cipher)
//     sign/auth verification with per-boot 5x128-bit keys; disables Tier 2 patching.
#ifndef PIPA_SWPAC_BOARD_H
#define PIPA_SWPAC_BOARD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Modes & Key IDs ----
enum swpac_mode {
    SWPAC_MODE_DISABLED  = 0,
    SWPAC_MODE_CANONICAL = 1,
    SWPAC_MODE_QARMA     = 2,
};

enum swpac_key_id {
    SWPAC_KEY_IA = 0,
    SWPAC_KEY_IB = 1,
    SWPAC_KEY_DA = 2,
    SWPAC_KEY_DB = 3,
    SWPAC_KEY_GA = 4,
    SWPAC_KEY_COUNT = 5,
};

// Default SM8250 / XNU 48-bit virtual address width (PAC occupies bits [54:48], plus [63:56] if !TBI).
#define SWPAC_DEFAULT_VA_BITS        48U
#define SWPAC_PSR_N_BIT              (1U << 31)
#define SWPAC_PSR_Z_BIT              (1U << 30)
#define SWPAC_PSR_C_BIT              (1U << 29)
#define SWPAC_PSR_V_BIT              (1U << 28)
#define SWPAC_PSR_NZCV_MASK          0xF0000000U

// ESR_EL1 exception classes
#define SWPAC_ESR_EC_SHIFT           26U
#define SWPAC_ESR_EC_MASK            0x3FU
#define SWPAC_ESR_EC_UNCATEGORIZED   0x00U
#define SWPAC_ESR_EC_PAC_FAIL        0x1CU

// ---- Decoded Instruction Representation ----
enum swpac_op {
    SWPAC_OP_NONE = 0,
    // 1-source PAC/AUT/XPAC
    SWPAC_OP_PACIA,
    SWPAC_OP_PACIB,
    SWPAC_OP_PACDA,
    SWPAC_OP_PACDB,
    SWPAC_OP_PACIZA,
    SWPAC_OP_PACIZB,
    SWPAC_OP_PACDZA,
    SWPAC_OP_PACDZB,
    SWPAC_OP_AUTIA,
    SWPAC_OP_AUTIB,
    SWPAC_OP_AUTDA,
    SWPAC_OP_AUTDB,
    SWPAC_OP_AUTIZA,
    SWPAC_OP_AUTIZB,
    SWPAC_OP_AUTDZA,
    SWPAC_OP_AUTDZB,
    SWPAC_OP_XPACI,
    SWPAC_OP_XPACD,
    // 2-source generic PAC
    SWPAC_OP_PACGA,
    // Authenticated branches & returns
    SWPAC_OP_BRAA,
    SWPAC_OP_BRAB,
    SWPAC_OP_BRAAZ,
    SWPAC_OP_BRABZ,
    SWPAC_OP_BLRAA,
    SWPAC_OP_BLRAB,
    SWPAC_OP_BLRAAZ,
    SWPAC_OP_BLRABZ,
    SWPAC_OP_RETAA,
    SWPAC_OP_RETAB,
    SWPAC_OP_ERETAA,
    SWPAC_OP_ERETAB,
    // Authenticated loads
    SWPAC_OP_LDRAA,
    SWPAC_OP_LDRAB,
    // ARMv8.3 JS FP convert
    SWPAC_OP_FJCVTZS,
};

struct swpac_decoded {
    enum swpac_op op;
    uint8_t key;        // enum swpac_key_id
    uint8_t rd;         // destination (Rd / Rt)
    uint8_t rn;         // primary source / target / base
    uint8_t rm;         // secondary modifier register (or 31)
    uint8_t is_data;    // 1 for DA/DB/XPACD/LDRAA/LDRAB, 0 for IA/IB/XPACI/branches
    uint8_t zero_mod;   // 1 when modifier is 0 (*Z variants, LDRAA/B)
    uint8_t writeback;  // LDRAA/B W bit (bit 11)
    uint8_t priv_el1;   // 1 for ERETAA/ERETAB (illegal at EL0)
    int32_t simm;       // LDRAA/B signed byte offset (S:imm9 * 8, range -4096..+4088)
};

// ---- Exact ARMv8.3+ Instruction Decoder ----
static inline struct swpac_decoded swpac_decode(uint32_t insn) {
    struct swpac_decoded d;
    d.op        = SWPAC_OP_NONE;
    d.key       = SWPAC_KEY_IA;
    d.rd        = (uint8_t)(insn & 0x1FU);
    d.rn        = (uint8_t)((insn >> 5) & 0x1FU);
    d.rm        = 31U;
    d.is_data   = 0U;
    d.zero_mod  = 0U;
    d.writeback = 0U;
    d.priv_el1  = 0U;
    d.simm      = 0;

    // 1. Data-processing (1 source): bits [31:16] == 0xDAC1, bits [15:10] == opcode
    if ((insn & 0xFFFF0000U) == 0xDAC10000U) {
        uint32_t opc = (insn >> 10) & 0x3FU;
        switch (opc) {
        case 0x00U: d.op = SWPAC_OP_PACIA;  d.key = SWPAC_KEY_IA; d.is_data = 0U; return d;
        case 0x01U: d.op = SWPAC_OP_PACIB;  d.key = SWPAC_KEY_IB; d.is_data = 0U; return d;
        case 0x02U: d.op = SWPAC_OP_PACDA;  d.key = SWPAC_KEY_DA; d.is_data = 1U; return d;
        case 0x03U: d.op = SWPAC_OP_PACDB;  d.key = SWPAC_KEY_DB; d.is_data = 1U; return d;
        case 0x04U: d.op = SWPAC_OP_AUTIA;  d.key = SWPAC_KEY_IA; d.is_data = 0U; return d;
        case 0x05U: d.op = SWPAC_OP_AUTIB;  d.key = SWPAC_KEY_IB; d.is_data = 0U; return d;
        case 0x06U: d.op = SWPAC_OP_AUTDA;  d.key = SWPAC_KEY_DA; d.is_data = 1U; return d;
        case 0x07U: d.op = SWPAC_OP_AUTDB;  d.key = SWPAC_KEY_DB; d.is_data = 1U; return d;
        case 0x08U: if (d.rn == 31U) { d.op = SWPAC_OP_PACIZA; d.key = SWPAC_KEY_IA; d.zero_mod = 1U; } return d;
        case 0x09U: if (d.rn == 31U) { d.op = SWPAC_OP_PACIZB; d.key = SWPAC_KEY_IB; d.zero_mod = 1U; } return d;
        case 0x0AU: if (d.rn == 31U) { d.op = SWPAC_OP_PACDZA; d.key = SWPAC_KEY_DA; d.is_data = 1U; d.zero_mod = 1U; } return d;
        case 0x0BU: if (d.rn == 31U) { d.op = SWPAC_OP_PACDZB; d.key = SWPAC_KEY_DB; d.is_data = 1U; d.zero_mod = 1U; } return d;
        case 0x0CU: if (d.rn == 31U) { d.op = SWPAC_OP_AUTIZA; d.key = SWPAC_KEY_IA; d.zero_mod = 1U; } return d;
        case 0x0DU: if (d.rn == 31U) { d.op = SWPAC_OP_AUTIZB; d.key = SWPAC_KEY_IB; d.zero_mod = 1U; } return d;
        case 0x0EU: if (d.rn == 31U) { d.op = SWPAC_OP_AUTDZA; d.key = SWPAC_KEY_DA; d.is_data = 1U; d.zero_mod = 1U; } return d;
        case 0x0FU: if (d.rn == 31U) { d.op = SWPAC_OP_AUTDZB; d.key = SWPAC_KEY_DB; d.is_data = 1U; d.zero_mod = 1U; } return d;
        case 0x10U: if (d.rn == 31U) { d.op = SWPAC_OP_XPACI;  d.is_data = 0U; d.zero_mod = 1U; } return d;
        case 0x11U: if (d.rn == 31U) { d.op = SWPAC_OP_XPACD;  d.is_data = 1U; d.zero_mod = 1U; } return d;
        default: return d;
        }
    }

    // 2. Data-processing (2 source): PACGA Xd, Xn, Xm|SP -> 0x9AC03000 / mask 0xFFE0FC00
    if ((insn & 0xFFE0FC00U) == 0x9AC03000U) {
        d.op  = SWPAC_OP_PACGA;
        d.key = SWPAC_KEY_GA;
        d.rm  = (uint8_t)((insn >> 16) & 0x1FU);
        return d;
    }

    // 3. Unconditional branch (register): RETAA/B, ERETAA/B, BRAA/B/AZ/BZ, BLRAA/B/AZ/BZ
    if (insn == 0xD65F0BFFU) { d.op = SWPAC_OP_RETAA;  d.key = SWPAC_KEY_IA; d.rn = 30U; d.rm = 31U; return d; }
    if (insn == 0xD65F0FFFU) { d.op = SWPAC_OP_RETAB;  d.key = SWPAC_KEY_IB; d.rn = 30U; d.rm = 31U; return d; }
    if (insn == 0xD69F0BFFU) { d.op = SWPAC_OP_ERETAA; d.key = SWPAC_KEY_IA; d.rm = 31U; d.priv_el1 = 1U; return d; }
    if (insn == 0xD69F0FFFU) { d.op = SWPAC_OP_ERETAB; d.key = SWPAC_KEY_IB; d.rm = 31U; d.priv_el1 = 1U; return d; }

    if ((insn & 0xFFFFFC1FU) == 0xD61F081FU) { d.op = SWPAC_OP_BRAAZ;  d.key = SWPAC_KEY_IA; d.zero_mod = 1U; return d; }
    if ((insn & 0xFFFFFC1FU) == 0xD61F0C1FU) { d.op = SWPAC_OP_BRABZ;  d.key = SWPAC_KEY_IB; d.zero_mod = 1U; return d; }
    if ((insn & 0xFFFFFC1FU) == 0xD63F081FU) { d.op = SWPAC_OP_BLRAAZ; d.key = SWPAC_KEY_IA; d.zero_mod = 1U; return d; }
    if ((insn & 0xFFFFFC1FU) == 0xD63F0C1FU) { d.op = SWPAC_OP_BLRABZ; d.key = SWPAC_KEY_IB; d.zero_mod = 1U; return d; }

    if ((insn & 0xFFFFFC00U) == 0xD71F0800U) { d.op = SWPAC_OP_BRAA;  d.key = SWPAC_KEY_IA; d.rm = (uint8_t)(insn & 0x1FU); return d; }
    if ((insn & 0xFFFFFC00U) == 0xD71F0C00U) { d.op = SWPAC_OP_BRAB;  d.key = SWPAC_KEY_IB; d.rm = (uint8_t)(insn & 0x1FU); return d; }
    if ((insn & 0xFFFFFC00U) == 0xD73F0800U) { d.op = SWPAC_OP_BLRAA; d.key = SWPAC_KEY_IA; d.rm = (uint8_t)(insn & 0x1FU); return d; }
    if ((insn & 0xFFFFFC00U) == 0xD73F0C00U) { d.op = SWPAC_OP_BLRAB; d.key = SWPAC_KEY_IB; d.rm = (uint8_t)(insn & 0x1FU); return d; }

    // 4. Load register (PAC): LDRAA/LDRAB -> 1111_1000 M S 1 imm9[8:0] W 1 Rn Rt (mask 0xFF200400)
    if ((insn & 0xFF200400U) == 0xF8200400U) {
        uint32_t m    = (insn >> 23) & 1U;
        uint32_t s    = (insn >> 22) & 1U;
        uint32_t imm9 = (insn >> 12) & 0x1FFU;
        uint32_t w    = (insn >> 11) & 1U;
        uint32_t u10  = (s << 9) | imm9;
        int32_t  s10  = (u10 & 0x200U) ? (int32_t)(u10 | 0xFFFFFC00U) : (int32_t)u10;
        d.op        = m ? SWPAC_OP_LDRAB : SWPAC_OP_LDRAA;
        d.key       = m ? SWPAC_KEY_DB   : SWPAC_KEY_DA;
        d.is_data   = 1U;
        d.zero_mod  = 1U;
        d.writeback = (uint8_t)w;
        d.simm      = s10 * 8;
        return d;
    }

    // 5. Floating-point JavaScript convert: FJCVTZS Wd, Dn -> 0x1E7E0000 / mask 0xFFFFFC00
    if ((insn & 0xFFFFFC00U) == 0x1E7E0000U) {
        d.op = SWPAC_OP_FJCVTZS;
        return d;
    }

    return d;
}

// Whether this decoded op is eligible for Tier 2 trap-once rewriting in canonical mode.
// Strictly excludes ERETAA/B, PACGA, and FJCVTZS (Tier 2 also checks LDRAA/B range bounds).
static inline int swpac_op_patchable(enum swpac_op op) {
    switch (op) {
    case SWPAC_OP_NONE:
    case SWPAC_OP_PACGA:
    case SWPAC_OP_ERETAA:
    case SWPAC_OP_ERETAB:
    case SWPAC_OP_FJCVTZS:
        return 0;
    default:
        return 1;
    }
}

// ---- Pointer Canonicalization / Stripping / Error Coding ----
static inline uint64_t swpac_va_mask(uint8_t va_bits) {
    if (va_bits < 32U || va_bits > 55U) va_bits = SWPAC_DEFAULT_VA_BITS;
    return (1ULL << va_bits) - 1ULL;
}

// Mask of bits that hold the PAC signature for a given VA width and pointer type.
// Data pointers keep TBI byte [63:56] untouched; instruction pointers sign [63:56] as well.
static inline uint64_t swpac_pac_bitmask(uint8_t is_data, uint8_t va_bits) {
    uint64_t va_m = swpac_va_mask(va_bits);
    uint64_t mid  = (~va_m) & 0x007FFFFFFFFFFFFFULL; // bits [54:va_bits]
    return is_data ? mid : (mid | 0xFF00000000000000ULL);
}

// Strip PAC bits and sign-extend bit 55 across [54:va_bits] (and [63:56] for instruction pointers).
static inline uint64_t swpac_strip_ptr(uint64_t ptr, uint8_t is_data, uint8_t va_bits) {
    uint64_t va_m   = swpac_va_mask(va_bits);
    uint64_t sign55 = (ptr >> 55) & 1ULL;
    uint64_t ext    = sign55 ? ~va_m : 0ULL;
    if (is_data) {
        return (ptr & 0xFF00000000000000ULL) | (ext & 0x00FFFFFFFFFFFFFFULL) | (ptr & va_m);
    }
    return ext | (ptr & va_m);
}

static inline int swpac_is_canonical(uint64_t ptr, uint8_t is_data, uint8_t va_bits) {
    return swpac_strip_ptr(ptr, is_data, va_bits) == ptr;
}

// ARMv8.3-A Auth() failure poisoning: sets error code in bits [54:53] (01 for A key, 10 for B key,
// with bit 54/53 relative to bit 55 so the resulting address is guaranteed non-canonical).
static inline uint64_t swpac_make_auth_error(uint64_t stripped, uint8_t is_b_key) {
    uint64_t sign55 = (stripped >> 55) & 1ULL;
    uint64_t err2   = is_b_key ? 2ULL : 1ULL; // 01 for A, 10 for B
    if (sign55) err2 ^= 3ULL;                 // invert when bit 55 == 1 so it stays non-canonical
    return (stripped & ~(3ULL << 53)) | (err2 << 53);
}

// ---- Software QARMA-64 (5-Round ARMv8.3-A ComputePAC) ----
// Constants verified against ARM DDI 0487 ComputePAC() & QEMU target/arm/pauth_helper.c.
static const uint8_t swpac_sbox_fwd[16] = {
    0xBU, 0x6U, 0x8U, 0xFU, 0xCU, 0x0U, 0x9U, 0xEU,
    0x3U, 0x7U, 0x4U, 0x5U, 0xDU, 0x2U, 0x1U, 0xAU,
};
static const uint8_t swpac_sbox_inv[16] = {
    0x5U, 0xEU, 0xDU, 0x8U, 0xAU, 0xBU, 0x1U, 0x9U,
    0x2U, 0x6U, 0xFU, 0x0U, 0x4U, 0xCU, 0x7U, 0x3U,
};
static const uint8_t swpac_cell_perm[16] = {
    0U, 11U, 6U, 13U, 10U, 1U, 12U, 7U, 5U, 14U, 3U, 8U, 15U, 4U, 9U, 2U,
};
static const uint8_t swpac_cell_inv_perm[16] = {
    0U, 5U, 15U, 10U, 13U, 8U, 2U, 7U, 11U, 14U, 4U, 1U, 6U, 3U, 9U, 12U,
};
static const uint8_t swpac_tweak_perm[16] = {
    6U, 5U, 14U, 15U, 0U, 1U, 2U, 3U, 7U, 12U, 13U, 4U, 8U, 9U, 10U, 11U,
};
static const uint64_t swpac_qarma_rc[5] = {
    0x0000000000000000ULL,
    0x13198A2E03707344ULL,
    0xA4093822299F31D0ULL,
    0x082EFA98EC4E6C89ULL,
    0x452821E638D01377ULL,
};
#define SWPAC_QARMA_ALPHA 0xC0AC29B7C97C50DDULL

static inline uint64_t swpac_sub_cells(uint64_t s, const uint8_t sbox[16]) {
    uint64_t out = 0ULL;
    for (unsigned i = 0U; i < 16U; ++i) {
        out |= ((uint64_t)sbox[(s >> (i * 4U)) & 0xFU]) << (i * 4U);
    }
    return out;
}

static inline uint64_t swpac_shuffle_cells(uint64_t s, const uint8_t perm[16]) {
    uint64_t out = 0ULL;
    for (unsigned i = 0U; i < 16U; ++i) {
        uint64_t nib = (s >> (perm[i] * 4U)) & 0xFU;
        out |= nib << (i * 4U);
    }
    return out;
}

static inline uint8_t swpac_rot4(uint8_t x, unsigned n) {
    return (uint8_t)(((x << n) | (x >> (4U - n))) & 0xFU);
}

static inline uint64_t swpac_mix_columns(uint64_t s) {
    uint64_t out = 0ULL;
    for (unsigned col = 0U; col < 4U; ++col) {
        uint8_t c0 = (uint8_t)((s >> ((col + 0U) * 4U)) & 0xFU);
        uint8_t c1 = (uint8_t)((s >> ((col + 4U) * 4U)) & 0xFU);
        uint8_t c2 = (uint8_t)((s >> ((col + 8U) * 4U)) & 0xFU);
        uint8_t c3 = (uint8_t)((s >> ((col + 12U) * 4U)) & 0xFU);
        uint8_t o0 = swpac_rot4(c1, 1U) ^ swpac_rot4(c2, 2U) ^ swpac_rot4(c3, 1U);
        uint8_t o1 = swpac_rot4(c0, 1U) ^ swpac_rot4(c2, 1U) ^ swpac_rot4(c3, 2U);
        uint8_t o2 = swpac_rot4(c0, 2U) ^ swpac_rot4(c1, 1U) ^ swpac_rot4(c3, 1U);
        uint8_t o3 = swpac_rot4(c0, 1U) ^ swpac_rot4(c1, 2U) ^ swpac_rot4(c2, 1U);
        out |= ((uint64_t)o0 << ((col + 0U) * 4U))
             | ((uint64_t)o1 << ((col + 4U) * 4U))
             | ((uint64_t)o2 << ((col + 8U) * 4U))
             | ((uint64_t)o3 << ((col + 12U) * 4U));
    }
    return out;
}

static inline uint64_t swpac_tweak_step(uint64_t t) {
    t = swpac_shuffle_cells(t, swpac_tweak_perm);
    // LFSR cell rotation on cells {0,1,3,4,8,11,13}: (b0^b1)<<3 | (c>>1)
    static const uint8_t lfsr_cells[7] = { 0U, 1U, 3U, 4U, 8U, 11U, 13U };
    for (unsigned i = 0U; i < 7U; ++i) {
        unsigned shift = (unsigned)lfsr_cells[i] * 4U;
        uint8_t c = (uint8_t)((t >> shift) & 0xFU);
        uint8_t nb = (uint8_t)(((c ^ (c >> 1)) & 1U) << 3) | (c >> 1);
        t = (t & ~(0xFULL << shift)) | ((uint64_t)nb << shift);
    }
    return t;
}

static inline uint64_t swpac_tweak_inv_step(uint64_t t) {
    static const uint8_t lfsr_cells[7] = { 0U, 1U, 3U, 4U, 8U, 11U, 13U };
    for (unsigned i = 0U; i < 7U; ++i) {
        unsigned shift = (unsigned)lfsr_cells[i] * 4U;
        uint8_t c = (uint8_t)((t >> shift) & 0xFU);
        uint8_t ob = (uint8_t)(((c >> 3) ^ (c & 1U)) & 1U);
        uint8_t orig = (uint8_t)(((c << 1) & 0xEU) | ob);
        t = (t & ~(0xFULL << shift)) | ((uint64_t)orig << shift);
    }
    // Inverse of tweak_perm
    static const uint8_t tweak_inv_perm[16] = {
        4U, 5U, 6U, 7U, 11U, 1U, 0U, 8U, 12U, 13U, 14U, 15U, 9U, 10U, 2U, 3U,
    };
    return swpac_shuffle_cells(t, tweak_inv_perm);
}

static inline uint64_t swpac_qarma64(uint64_t data, uint64_t modifier, uint64_t key_lo, uint64_t key_hi) {
    uint64_t w0 = key_lo;
    uint64_t k0 = key_hi;
    uint64_t w1 = ((w0 >> 1) | (w0 << 63)) ^ (w0 >> 63);
    uint64_t k1 = k0;

    uint64_t s = data ^ w0;
    uint64_t t = modifier;

    // 5 forward rounds
    for (unsigned r = 0U; r < 5U; ++r) {
        s ^= k0 ^ t ^ swpac_qarma_rc[r];
        if (r != 0U) {
            s = swpac_shuffle_cells(s, swpac_cell_perm);
            s = swpac_mix_columns(s);
        }
        s = swpac_sub_cells(s, swpac_sbox_fwd);
        t = swpac_tweak_step(t);
    }

    // Reflector
    s ^= w1 ^ t;
    s = swpac_shuffle_cells(s, swpac_cell_perm);
    s = swpac_mix_columns(s);
    s ^= k1;
    s = swpac_shuffle_cells(s, swpac_cell_inv_perm);

    // 5 backward rounds
    for (int r = 4; r >= 0; --r) {
        t = swpac_tweak_inv_step(t);
        s = swpac_sub_cells(s, swpac_sbox_inv);
        if (r != 0) {
            s = swpac_mix_columns(s);
            s = swpac_shuffle_cells(s, swpac_cell_inv_perm);
        }
        s ^= k0 ^ t ^ swpac_qarma_rc[r] ^ SWPAC_QARMA_ALPHA;
    }

    return s ^ w1;
}

// ---- Software Sign / Auth Primitives ----
struct swpac_key {
    uint64_t lo;
    uint64_t hi;
};

struct swpac_config {
    enum swpac_mode mode;
    uint8_t va_bits;
    struct swpac_key keys[SWPAC_KEY_COUNT];
};

static inline uint64_t swpac_add_pac(uint64_t ptr, uint64_t mod, enum swpac_key_id key_id,
                                     uint8_t is_data, const struct swpac_config *cfg) {
    uint8_t vb = (cfg && cfg->va_bits >= 32U && cfg->va_bits <= 55U) ? cfg->va_bits : SWPAC_DEFAULT_VA_BITS;
    if (!cfg || cfg->mode == SWPAC_MODE_CANONICAL) {
        return swpac_strip_ptr(ptr, is_data, vb);
    }
    uint64_t ext_ptr = swpac_strip_ptr(ptr, is_data, vb);
    uint64_t pac = swpac_qarma64(ext_ptr, mod, cfg->keys[key_id].lo, cfg->keys[key_id].hi);
    uint64_t pm = swpac_pac_bitmask(is_data, vb);
    // Per ARMv8.3 AddPAC: if input was already non-canonical, flip bit 54 so subsequent Auth fails.
    if (ext_ptr != ptr) pac ^= (1ULL << 54);
    return (ext_ptr & ~pm) | (pac & pm);
}

static inline uint64_t swpac_auth_pac(uint64_t ptr, uint64_t mod, enum swpac_key_id key_id,
                                      uint8_t is_data, const struct swpac_config *cfg, int *out_ok) {
    uint8_t vb = (cfg && cfg->va_bits >= 32U && cfg->va_bits <= 55U) ? cfg->va_bits : SWPAC_DEFAULT_VA_BITS;
    uint64_t stripped = swpac_strip_ptr(ptr, is_data, vb);
    if (!cfg || cfg->mode == SWPAC_MODE_CANONICAL) {
        if (out_ok) *out_ok = 1;
        return stripped;
    }
    uint64_t pac = swpac_qarma64(stripped, mod, cfg->keys[key_id].lo, cfg->keys[key_id].hi);
    uint64_t pm = swpac_pac_bitmask(is_data, vb);
    if ((ptr & pm) == (pac & pm)) {
        if (out_ok) *out_ok = 1;
        return stripped;
    }
    if (out_ok) *out_ok = 0;
    uint8_t is_b = (key_id == SWPAC_KEY_IB || key_id == SWPAC_KEY_DB) ? 1U : 0U;
    return swpac_make_auth_error(stripped, is_b);
}

// ---- Pure-Integer Bit-Exact IEEE-754 FJCVTZS (ARM DDI 0487 FPToFixedJS) ----
// Converts IEEE-754 binary64 `dn_bits` to 32-bit signed integer modulo 2^32 (round toward zero),
// setting *out_z = 1 iff the input was an exact in-range int32 and NOT -0.0 / NaN / Inf / subnormal.
static inline void swpac_fjcvtzs(uint64_t dn_bits, uint32_t *out_w, uint32_t *out_z) {
    uint32_t sign = (uint32_t)(dn_bits >> 63);
    uint32_t raw_exp = (uint32_t)((dn_bits >> 52) & 0x7FFU);
    uint64_t frac = dn_bits & 0x000FFFFFFFFFFFFFULL;

    // NaN or Infinity -> result 0, Z = 0
    if (raw_exp == 0x7FFU) {
        *out_w = 0U;
        *out_z = 0U;
        return;
    }
    // Zero or subnormal -> result 0; Z = 1 ONLY for +0.0 (not -0.0, not subnormal)
    if (raw_exp == 0U) {
        *out_w = 0U;
        *out_z = (dn_bits == 0ULL) ? 1U : 0U;
        return;
    }

    int32_t exp = (int32_t)raw_exp - 1023;
    // |x| < 1.0 -> truncated integer is 0, inexact -> Z = 0
    if (exp < 0) {
        *out_w = 0U;
        *out_z = 0U;
        return;
    }
    // |x| >= 2^84 -> exact multiple of 2^32 -> mod 2^32 is 0, out-of-range -> Z = 0
    if (exp >= 84) {
        *out_w = 0U;
        *out_z = 0U;
        return;
    }

    uint64_t sig = (1ULL << 52) | frac;
    uint64_t mag64;
    int has_frac = 0;
    if (exp < 52) {
        unsigned rshift = (unsigned)(52 - exp);
        mag64 = sig >> rshift;
        has_frac = ((sig & ((1ULL << rshift) - 1ULL)) != 0ULL) ? 1 : 0;
    } else {
        unsigned lshift = (unsigned)(exp - 52);
        mag64 = sig << lshift;
        has_frac = 0;
    }

    uint32_t mag32 = (uint32_t)(mag64 & 0xFFFFFFFFULL);
    uint32_t res32 = sign ? (uint32_t)(0U - mag32) : mag32;

    int in_range = 0;
    if (!sign) {
        in_range = (exp < 31); // [1, 2^31 - 1]
    } else {
        in_range = (exp < 31) || (exp == 31 && frac == 0ULL); // [-2^31, -1]
    }

    *out_w = res32;
    *out_z = (!has_frac && in_range) ? 1U : 0U;
}

// ---- Architectural CPU State & Full Emulator ----
struct swpac_cpu_state {
    uint64_t x[31];     // X0..X30 (X30 = LR)
    uint64_t sp;        // SP_EL0 or SP_EL1
    uint64_t pc;        // ELR_EL1
    uint32_t cpsr;      // SPSR_EL1
    uint8_t  is_el1;    // 0 = EL0, 1 = EL1
    uint64_t elr_nested;// For EL1 ERETAA/ERETAB emulation target (saved ELR)
};

struct swpac_mem_ops {
    void *ctx;
    int (*read64)(void *ctx, uint64_t addr, uint64_t *out_val);
    int (*read_fp64)(void *ctx, uint8_t vreg, uint64_t *out_dn_bits);
};

enum swpac_exec_status {
    SWPAC_RES_UNHANDLED = 0, // Not a PAC/FJCVTZS instruction or privilege violation (e.g. ERETAA at EL0)
    SWPAC_RES_OK        = 1, // Emulated cleanly; CPU state updated (including PC)
    SWPAC_RES_MEM_FAULT = 2, // LDRAA/B memory load faulted; NO register or writeback state modified
    SWPAC_RES_FP_FAULT  = 3, // FJCVTZS FP register read unavailable
};

struct swpac_exec_result {
    enum swpac_exec_status status;
    enum swpac_op op;
    uint64_t fault_addr;
    uint8_t auth_ok;
    uint8_t can_tier2_patch;
    uint8_t is_eret;
};

static inline uint64_t swpac_read_gpr_xzr(const struct swpac_cpu_state *st, uint8_t reg) {
    return (reg < 31U) ? st->x[reg] : 0ULL;
}
static inline uint64_t swpac_read_gpr_sp(const struct swpac_cpu_state *st, uint8_t reg) {
    return (reg < 31U) ? st->x[reg] : st->sp;
}
static inline void swpac_write_gpr_xzr(struct swpac_cpu_state *st, uint8_t reg, uint64_t val) {
    if (reg < 31U) st->x[reg] = val;
}
static inline void swpac_write_gpr_sp(struct swpac_cpu_state *st, uint8_t reg, uint64_t val) {
    if (reg < 31U) st->x[reg] = val; else st->sp = val;
}

static inline void swpac_emulate(struct swpac_cpu_state *st, uint32_t insn,
                                 const struct swpac_config *cfg,
                                 const struct swpac_mem_ops *mem,
                                 struct swpac_exec_result *res) {
    struct swpac_decoded d = swpac_decode(insn);
    res->status          = SWPAC_RES_UNHANDLED;
    res->op              = d.op;
    res->fault_addr      = 0ULL;
    res->auth_ok         = 1U;
    res->can_tier2_patch = 0U;
    res->is_eret         = 0U;

    if (!st || d.op == SWPAC_OP_NONE) return;
    if (d.priv_el1 && !st->is_el1) return; // ERETAA/ERETAB at EL0 -> UNDEF

    uint8_t vb = (cfg && cfg->va_bits >= 32U && cfg->va_bits <= 55U) ? cfg->va_bits : SWPAC_DEFAULT_VA_BITS;
    int canonical = (!cfg || cfg->mode == SWPAC_MODE_CANONICAL);
    res->can_tier2_patch = (canonical && swpac_op_patchable(d.op)) ? 1U : 0U;

    int ok = 1;
    switch (d.op) {
    case SWPAC_OP_PACIA:
    case SWPAC_OP_PACIB:
    case SWPAC_OP_PACDA:
    case SWPAC_OP_PACDB:
    case SWPAC_OP_PACIZA:
    case SWPAC_OP_PACIZB:
    case SWPAC_OP_PACDZA:
    case SWPAC_OP_PACDZB: {
        uint64_t ptr = swpac_read_gpr_xzr(st, d.rd);
        uint64_t mod = d.zero_mod ? 0ULL : swpac_read_gpr_sp(st, d.rn);
        uint64_t out = swpac_add_pac(ptr, mod, (enum swpac_key_id)d.key, d.is_data, cfg);
        swpac_write_gpr_xzr(st, d.rd, out);
        st->pc += 4ULL;
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_AUTIA:
    case SWPAC_OP_AUTIB:
    case SWPAC_OP_AUTDA:
    case SWPAC_OP_AUTDB:
    case SWPAC_OP_AUTIZA:
    case SWPAC_OP_AUTIZB:
    case SWPAC_OP_AUTDZA:
    case SWPAC_OP_AUTDZB: {
        uint64_t ptr = swpac_read_gpr_xzr(st, d.rd);
        uint64_t mod = d.zero_mod ? 0ULL : swpac_read_gpr_sp(st, d.rn);
        uint64_t out = swpac_auth_pac(ptr, mod, (enum swpac_key_id)d.key, d.is_data, cfg, &ok);
        swpac_write_gpr_xzr(st, d.rd, out);
        st->pc += 4ULL;
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_XPACI:
    case SWPAC_OP_XPACD: {
        uint64_t ptr = swpac_read_gpr_xzr(st, d.rd);
        swpac_write_gpr_xzr(st, d.rd, swpac_strip_ptr(ptr, d.is_data, vb));
        st->pc += 4ULL;
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_PACGA: {
        uint64_t data = swpac_read_gpr_xzr(st, d.rn);
        uint64_t mod  = swpac_read_gpr_sp(st, d.rm);
        uint64_t klo  = cfg ? cfg->keys[SWPAC_KEY_GA].lo : 0ULL;
        uint64_t khi  = cfg ? cfg->keys[SWPAC_KEY_GA].hi : 0ULL;
        uint64_t mac  = swpac_qarma64(data, mod, klo, khi) & 0xFFFFFFFF00000000ULL;
        swpac_write_gpr_xzr(st, d.rd, mac);
        st->pc += 4ULL;
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_BRAA:
    case SWPAC_OP_BRAB:
    case SWPAC_OP_BRAAZ:
    case SWPAC_OP_BRABZ: {
        uint64_t target = swpac_read_gpr_xzr(st, d.rn);
        uint64_t mod    = d.zero_mod ? 0ULL : swpac_read_gpr_sp(st, d.rm);
        st->pc = swpac_auth_pac(target, mod, (enum swpac_key_id)d.key, 0U, cfg, &ok);
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_BLRAA:
    case SWPAC_OP_BLRAB:
    case SWPAC_OP_BLRAAZ:
    case SWPAC_OP_BLRABZ: {
        // Read target & modifier BEFORE updating X30 so BLRAA X30, X30 works identically to hardware!
        uint64_t target = swpac_read_gpr_xzr(st, d.rn);
        uint64_t mod    = d.zero_mod ? 0ULL : swpac_read_gpr_sp(st, d.rm);
        uint64_t next_lr = st->pc + 4ULL;
        uint64_t dst = swpac_auth_pac(target, mod, (enum swpac_key_id)d.key, 0U, cfg, &ok);
        st->x[30] = next_lr;
        st->pc = dst;
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_RETAA:
    case SWPAC_OP_RETAB: {
        uint64_t target = st->x[30];
        uint64_t mod    = st->sp;
        st->pc = swpac_auth_pac(target, mod, (enum swpac_key_id)d.key, 0U, cfg, &ok);
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_ERETAA:
    case SWPAC_OP_ERETAB: {
        uint64_t target = st->elr_nested;
        uint64_t mod    = st->sp;
        st->elr_nested = swpac_auth_pac(target, mod, (enum swpac_key_id)d.key, 0U, cfg, &ok);
        st->pc = st->elr_nested;
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        res->is_eret = 1U;
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_LDRAA:
    case SWPAC_OP_LDRAB: {
        uint64_t base = swpac_read_gpr_sp(st, d.rn);
        uint64_t auth_base = swpac_auth_pac(base, 0ULL, (enum swpac_key_id)d.key, 1U, cfg, &ok);
        uint64_t ea = auth_base + (uint64_t)(int64_t)d.simm;
        res->auth_ok = (uint8_t)(ok ? 1U : 0U);
        if (!ok || !mem || !mem->read64) {
            res->fault_addr = ea;
            res->status = SWPAC_RES_MEM_FAULT;
            return;
        }
        uint64_t loaded = 0ULL;
        if (mem->read64(mem->ctx, ea, &loaded) != 0) {
            res->fault_addr = ea;
            res->status = SWPAC_RES_MEM_FAULT;
            return;
        }
        if (d.writeback) swpac_write_gpr_sp(st, d.rn, ea);
        swpac_write_gpr_xzr(st, d.rd, loaded);
        st->pc += 4ULL;
        res->status = SWPAC_RES_OK;
        return;
    }

    case SWPAC_OP_FJCVTZS: {
        if (!mem || !mem->read_fp64) {
            res->status = SWPAC_RES_FP_FAULT;
            return;
        }
        uint64_t dn_bits = 0ULL;
        if (mem->read_fp64(mem->ctx, d.rn, &dn_bits) != 0) {
            res->status = SWPAC_RES_FP_FAULT;
            return;
        }
        uint32_t w = 0U, z = 0U;
        swpac_fjcvtzs(dn_bits, &w, &z);
        swpac_write_gpr_xzr(st, d.rd, (uint64_t)w); // 32-bit Wd write zero-extends upper 32 bits
        st->cpsr = (st->cpsr & ~SWPAC_PSR_NZCV_MASK) | (z ? SWPAC_PSR_Z_BIT : 0U);
        st->pc += 4ULL;
        res->status = SWPAC_RES_OK;
        return;
    }

    default:
        return;
    }
}

#ifdef __cplusplus
}
#endif

#endif
