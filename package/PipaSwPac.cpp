// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tier 3 XNU EL0+EL1 Software PAC & ARMv8.3+/v8.4+ Trap Emulator (`PipaSwPac`) for Xiaomi Pad 6 (pipa, SM8250).
//
// Emulates:
//   - FEAT_PAuth (PAC*/AUT*/XPAC*/PACGA/BRAA*/BLRAA*/RETAA/B/ERETAA/B/LDRAA/B)
//   - FEAT_JSCVT (FJCVTZS)
//   - FEAT_LRCPC (LDAPRB/LDAPRH/LDAPR32/LDAPR64)
//   - FEAT_FCMA  (FCADD 4H/8H/2S/4S/2D, FCMLA vector & indexed — pure-integer IEEE-754!)
//   - FEAT_FlagM (CFINV/RMIF/SETF8/SETF16)
//   - DIT / SSBS (MRS/MSR sysreg & PSTATE immediate forms)
//
// Boot arguments:
//   sw-pac=canonical   (default) ultra-fast canonical/strip mode; invokes Tier 2 (`pipa_swpac_try_patch`)
//                      when enabled so hot sites trap at most once.
//   sw-pac=qarma       software 5-round QARMA-64 sign/auth mode using boot-derived `native_pac_keys`;
//                      Tier 2 in-place rewriting is strictly disabled in this mode.
//   sw-pac=off         disable software PAC emulation (unhandled traps fall through to XNU).
//
// Safety:
//   - Non-reentrant per-CPU EL1 fast-path guard in sleh.c prevents infinite trap recursion.
//   - EL0 instruction/memory reads use XNU `copyin()`; EL1 reads verify `kvtophys()`.
//   - All FP/complex arithmetic is pure integer; live NEON registers are accessed via pure load/store
//     (`str qN`/`ldr qN`/`fmov`) only when `CPACR_EL1.FPEN == 0b11`, never touching `FPSR`/`FPCR`.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "SwPacBoard.h"
#include "PipaSwPac.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
#ifndef copyin
int copyin(const uint64_t user_addr, void *kernel_addr, size_t nbytes);
#endif
uint64_t kvtophys(uint64_t addr);
extern int pipa_swpac_atomic_read_el0_insn(uint64_t va, uint32_t *out_insn) __attribute__((weak_import));
extern uint64_t native_pac_keys[11] __attribute__((weak_import));
}

// Binary-compatible mirror of XNU `arm_saved_state64_t` (`osfmk/mach/arm/_structs.h`).
struct swpac_xnu_ss64 {
    uint64_t x[29];
    uint64_t fp;
    uint64_t lr;
    uint64_t sp;
    uint64_t pc;
    uint32_t cpsr;
    uint32_t pad;
};

// Binary-compatible mirror of XNU `arm_neon_saved_state64_t` (`osfmk/mach/arm/thread_status.h`).
// `SPILL_REGISTERS` saves q0..q31 here on exception entry and `exception_return` reloads them
// from here before `eret`, so NEON emulation MUST read/write this saved buffer to persist!
struct swpac_xnu_ns64 {
    uint64_t q[32][2];
    uint32_t fpsr;
    uint32_t fpcr;
};

char pipa_swpac_row[160];
volatile uint64_t pipa_swpac_el0_traps;
volatile uint64_t pipa_swpac_el1_traps;
volatile uint64_t pipa_swpac_patched;
volatile uint64_t pipa_swpac_ldraa;
volatile uint64_t pipa_swpac_fjcvtzs;
volatile uint64_t pipa_swpac_ldapr;
volatile uint64_t pipa_swpac_fcma;
volatile uint64_t pipa_swpac_flagm;
volatile uint64_t pipa_swpac_frintts;
static volatile uint32_t gUnhandledEl0Count;
static volatile uint32_t gUnhandledEl0Insn;
static volatile uint64_t gUnhandledEl0Pc;

// Strictly lock-free: never call IOLog/kprintf from sleh_synchronous exception context.
static inline void recordUnhandledEl0Undef(uint64_t pc, uint32_t insn, int is_el1) {
    if (is_el1) return;
    // Skip deliberate software traps (UDF #imm16 = 0x0000xxxx, BRK #imm16 = 0xD4200000..0xD43FFFE0)
    if ((insn & 0xFFFF0000U) == 0x00000000U || (insn & 0xFFE0001FU) == 0xD4200000U) return;
    __atomic_store_n(&gUnhandledEl0Insn, insn, __ATOMIC_RELAXED);
    __atomic_store_n(&gUnhandledEl0Pc, pc, __ATOMIC_RELAXED);
    __atomic_fetch_add(&gUnhandledEl0Count, 1U, __ATOMIC_RELAXED);
}
volatile uint64_t pipa_swpac_pstate;
volatile uint64_t pipa_swpac_sha3;
volatile uint64_t pipa_swpac_mem_faults;
volatile uint64_t pipa_swpac_fast_hits;
volatile uint64_t pipa_swpac_el0_va_lo;
volatile uint64_t pipa_swpac_el0_va_dsc;
volatile uint64_t pipa_swpac_el0_va_hi;
volatile uint32_t pipa_swpac_mode = SWPAC_MODE_CANONICAL;

namespace {

struct swpac_config gCfg = {
    SWPAC_MODE_CANONICAL,
    SWPAC_DEFAULT_VA_BITS,
    {
        { 0x9E3779B97F4A7C15ULL, 0xBF58476D1CE4E5B9ULL },
        { 0x94D049BB133111EBULL, 0xD6E8FEB86659FD93ULL },
        { 0xA0761D6478BD642FULL, 0xE7037ED1A0B428DBULL },
        { 0x8EBC6AF09C88C6E3ULL, 0x589965CC75374CC3ULL },
        { 0x1D8E4E27C47D124FULL, 0xEB44ACCAB455D165ULL },
    },
};

PipaSwPac *gService = nullptr;

const char *modeName(enum swpac_mode m) {
    switch (m) {
    case SWPAC_MODE_DISABLED:  return "off";
    case SWPAC_MODE_CANONICAL: return "canon";
    case SWPAC_MODE_QARMA:     return "qarma";
    default:                   return "?";
    }
}

void updateRow(void) {
    const uint32_t uh = __atomic_load_n(&gUnhandledEl0Count, __ATOMIC_RELAXED);
    if (uh) {
        snprintf(pipa_swpac_row, sizeof pipa_swpac_row,
                 "swpac: el0=%llu rw=%llu lrc=%llu fc=%llu fm=%llu fj=%llu ft=%llu uh=%u:%08x@%llx m=%s",
                 static_cast<unsigned long long>(pipa_swpac_el0_traps),
                 static_cast<unsigned long long>(pipa_swpac_patched),
                 static_cast<unsigned long long>(pipa_swpac_ldapr),
                 static_cast<unsigned long long>(pipa_swpac_fcma),
                 static_cast<unsigned long long>(pipa_swpac_flagm),
                 static_cast<unsigned long long>(pipa_swpac_fjcvtzs),
                 static_cast<unsigned long long>(pipa_swpac_frintts),
                 uh,
                 __atomic_load_n(&gUnhandledEl0Insn, __ATOMIC_RELAXED),
                 static_cast<unsigned long long>(__atomic_load_n(&gUnhandledEl0Pc, __ATOMIC_RELAXED)),
                 modeName(gCfg.mode));
    } else {
        snprintf(pipa_swpac_row, sizeof pipa_swpac_row,
                 "swpac: el0=%llu rw=%llu lrc=%llu fc=%llu fm=%llu fj=%llu ft=%llu va=%llu/%llu/%llu m=%s",
                 static_cast<unsigned long long>(pipa_swpac_el0_traps),
                 static_cast<unsigned long long>(pipa_swpac_patched),
                 static_cast<unsigned long long>(pipa_swpac_ldapr),
                 static_cast<unsigned long long>(pipa_swpac_fcma),
                 static_cast<unsigned long long>(pipa_swpac_flagm),
                 static_cast<unsigned long long>(pipa_swpac_fjcvtzs),
                 static_cast<unsigned long long>(pipa_swpac_frintts),
                 static_cast<unsigned long long>(pipa_swpac_el0_va_lo),
                 static_cast<unsigned long long>(pipa_swpac_el0_va_dsc),
                 static_cast<unsigned long long>(pipa_swpac_el0_va_hi),
                 modeName(gCfg.mode));
    }
}

void loadBootKeys(void) {
    if (&native_pac_keys != nullptr && native_pac_keys[10] != 0ULL) {
        for (unsigned k = 0; k < SWPAC_KEY_COUNT; ++k) {
            gCfg.keys[k].lo = native_pac_keys[k * 2U];
            gCfg.keys[k].hi = native_pac_keys[k * 2U + 1U];
        }
    }
}

#if defined(__aarch64__)
bool fpEnabled(void) {
    uint64_t cpacr = 0ULL;
    __asm__ volatile("mrs %0, CPACR_EL1" : "=r"(cpacr));
    return (((cpacr >> 20) & 3ULL) == 3ULL);
}
#endif

int readLiveVec128(uint8_t vreg, uint64_t outQ[2]) {
#if defined(__aarch64__)
    if (!fpEnabled()) return -1;
    uint64_t tmp[2] __attribute__((aligned(16))) = { 0ULL, 0ULL };
    switch (vreg & 31U) {
    case  0: __asm__ volatile("str q0,  [%0]" :: "r"(tmp) : "memory"); break;
    case  1: __asm__ volatile("str q1,  [%0]" :: "r"(tmp) : "memory"); break;
    case  2: __asm__ volatile("str q2,  [%0]" :: "r"(tmp) : "memory"); break;
    case  3: __asm__ volatile("str q3,  [%0]" :: "r"(tmp) : "memory"); break;
    case  4: __asm__ volatile("str q4,  [%0]" :: "r"(tmp) : "memory"); break;
    case  5: __asm__ volatile("str q5,  [%0]" :: "r"(tmp) : "memory"); break;
    case  6: __asm__ volatile("str q6,  [%0]" :: "r"(tmp) : "memory"); break;
    case  7: __asm__ volatile("str q7,  [%0]" :: "r"(tmp) : "memory"); break;
    case  8: __asm__ volatile("str q8,  [%0]" :: "r"(tmp) : "memory"); break;
    case  9: __asm__ volatile("str q9,  [%0]" :: "r"(tmp) : "memory"); break;
    case 10: __asm__ volatile("str q10, [%0]" :: "r"(tmp) : "memory"); break;
    case 11: __asm__ volatile("str q11, [%0]" :: "r"(tmp) : "memory"); break;
    case 12: __asm__ volatile("str q12, [%0]" :: "r"(tmp) : "memory"); break;
    case 13: __asm__ volatile("str q13, [%0]" :: "r"(tmp) : "memory"); break;
    case 14: __asm__ volatile("str q14, [%0]" :: "r"(tmp) : "memory"); break;
    case 15: __asm__ volatile("str q15, [%0]" :: "r"(tmp) : "memory"); break;
    case 16: __asm__ volatile("str q16, [%0]" :: "r"(tmp) : "memory"); break;
    case 17: __asm__ volatile("str q17, [%0]" :: "r"(tmp) : "memory"); break;
    case 18: __asm__ volatile("str q18, [%0]" :: "r"(tmp) : "memory"); break;
    case 19: __asm__ volatile("str q19, [%0]" :: "r"(tmp) : "memory"); break;
    case 20: __asm__ volatile("str q20, [%0]" :: "r"(tmp) : "memory"); break;
    case 21: __asm__ volatile("str q21, [%0]" :: "r"(tmp) : "memory"); break;
    case 22: __asm__ volatile("str q22, [%0]" :: "r"(tmp) : "memory"); break;
    case 23: __asm__ volatile("str q23, [%0]" :: "r"(tmp) : "memory"); break;
    case 24: __asm__ volatile("str q24, [%0]" :: "r"(tmp) : "memory"); break;
    case 25: __asm__ volatile("str q25, [%0]" :: "r"(tmp) : "memory"); break;
    case 26: __asm__ volatile("str q26, [%0]" :: "r"(tmp) : "memory"); break;
    case 27: __asm__ volatile("str q27, [%0]" :: "r"(tmp) : "memory"); break;
    case 28: __asm__ volatile("str q28, [%0]" :: "r"(tmp) : "memory"); break;
    case 29: __asm__ volatile("str q29, [%0]" :: "r"(tmp) : "memory"); break;
    case 30: __asm__ volatile("str q30, [%0]" :: "r"(tmp) : "memory"); break;
    case 31: __asm__ volatile("str q31, [%0]" :: "r"(tmp) : "memory"); break;
    }
    outQ[0] = tmp[0];
    outQ[1] = tmp[1];
    return 0;
#else
    (void)vreg;
    (void)outQ;
    return -1;
#endif
}

int writeLiveVec128(uint8_t vreg, const uint64_t inQ[2]) {
#if defined(__aarch64__)
    if (!fpEnabled()) return -1;
    uint64_t tmp[2] __attribute__((aligned(16))) = { inQ[0], inQ[1] };
    switch (vreg & 31U) {
    case  0: __asm__ volatile("ldr q0,  [%0]" :: "r"(tmp) : "memory"); break;
    case  1: __asm__ volatile("ldr q1,  [%0]" :: "r"(tmp) : "memory"); break;
    case  2: __asm__ volatile("ldr q2,  [%0]" :: "r"(tmp) : "memory"); break;
    case  3: __asm__ volatile("ldr q3,  [%0]" :: "r"(tmp) : "memory"); break;
    case  4: __asm__ volatile("ldr q4,  [%0]" :: "r"(tmp) : "memory"); break;
    case  5: __asm__ volatile("ldr q5,  [%0]" :: "r"(tmp) : "memory"); break;
    case  6: __asm__ volatile("ldr q6,  [%0]" :: "r"(tmp) : "memory"); break;
    case  7: __asm__ volatile("ldr q7,  [%0]" :: "r"(tmp) : "memory"); break;
    case  8: __asm__ volatile("ldr q8,  [%0]" :: "r"(tmp) : "memory"); break;
    case  9: __asm__ volatile("ldr q9,  [%0]" :: "r"(tmp) : "memory"); break;
    case 10: __asm__ volatile("ldr q10, [%0]" :: "r"(tmp) : "memory"); break;
    case 11: __asm__ volatile("ldr q11, [%0]" :: "r"(tmp) : "memory"); break;
    case 12: __asm__ volatile("ldr q12, [%0]" :: "r"(tmp) : "memory"); break;
    case 13: __asm__ volatile("ldr q13, [%0]" :: "r"(tmp) : "memory"); break;
    case 14: __asm__ volatile("ldr q14, [%0]" :: "r"(tmp) : "memory"); break;
    case 15: __asm__ volatile("ldr q15, [%0]" :: "r"(tmp) : "memory"); break;
    case 16: __asm__ volatile("ldr q16, [%0]" :: "r"(tmp) : "memory"); break;
    case 17: __asm__ volatile("ldr q17, [%0]" :: "r"(tmp) : "memory"); break;
    case 18: __asm__ volatile("ldr q18, [%0]" :: "r"(tmp) : "memory"); break;
    case 19: __asm__ volatile("ldr q19, [%0]" :: "r"(tmp) : "memory"); break;
    case 20: __asm__ volatile("ldr q20, [%0]" :: "r"(tmp) : "memory"); break;
    case 21: __asm__ volatile("ldr q21, [%0]" :: "r"(tmp) : "memory"); break;
    case 22: __asm__ volatile("ldr q22, [%0]" :: "r"(tmp) : "memory"); break;
    case 23: __asm__ volatile("ldr q23, [%0]" :: "r"(tmp) : "memory"); break;
    case 24: __asm__ volatile("ldr q24, [%0]" :: "r"(tmp) : "memory"); break;
    case 25: __asm__ volatile("ldr q25, [%0]" :: "r"(tmp) : "memory"); break;
    case 26: __asm__ volatile("ldr q26, [%0]" :: "r"(tmp) : "memory"); break;
    case 27: __asm__ volatile("ldr q27, [%0]" :: "r"(tmp) : "memory"); break;
    case 28: __asm__ volatile("ldr q28, [%0]" :: "r"(tmp) : "memory"); break;
    case 29: __asm__ volatile("ldr q29, [%0]" :: "r"(tmp) : "memory"); break;
    case 30: __asm__ volatile("ldr q30, [%0]" :: "r"(tmp) : "memory"); break;
    case 31: __asm__ volatile("ldr q31, [%0]" :: "r"(tmp) : "memory"); break;
    }
    return 0;
#else
    (void)vreg;
    (void)inQ;
    return -1;
#endif
}

struct TrapMemCtx {
    int isEl1;
    swpac_xnu_ns64 *neon;
};

int safeRead32(uint64_t va, int isEl1, uint32_t *outInsn) {
    if ((va & 3ULL) != 0ULL) return -1;
    if (!isEl1) {
        // Prefer single-copy atomic 32-bit load via AT S1E0R + phystokv so concurrent
        // SMP Tier-2 xnuCasU32() rewrites can never produce a byte/halfword torn word.
        if (&pipa_swpac_atomic_read_el0_insn != nullptr &&
            pipa_swpac_atomic_read_el0_insn(va, outInsn) == 0) {
            return 0;
        }
        uint32_t w1 = 0U, w2 = 0U;
        if (copyin(va, &w1, sizeof(w1)) != 0) return -1;
        // Page is now resident; re-read atomically (or confirm stable word) to defeat torn copyin.
        if (&pipa_swpac_atomic_read_el0_insn != nullptr &&
            pipa_swpac_atomic_read_el0_insn(va, outInsn) == 0) {
            return 0;
        }
        if (copyin(va, &w2, sizeof(w2)) == 0 && w2 != w1) {
            w1 = w2;
        }
        *outInsn = w1;
        return 0;
    }
    if (kvtophys(va) == 0ULL) return -1;
    *outInsn = __atomic_load_n(reinterpret_cast<const volatile uint32_t *>(static_cast<uintptr_t>(va)), __ATOMIC_ACQUIRE);
    return 0;
}

int trapReadMem(void *ctx, uint64_t addr, uint8_t sizeBytes, uint64_t *outVal) {
    if (sizeBytes != 1U && sizeBytes != 2U && sizeBytes != 4U && sizeBytes != 8U) return -1;
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    uint64_t val = 0ULL;
    if (!m->isEl1) {
        if (copyin(addr, &val, sizeBytes) != 0) return -1;
        *outVal = val;
        return 0;
    }
    if (kvtophys(addr) == 0ULL || kvtophys(addr + (uint64_t)(sizeBytes - 1U)) == 0ULL) return -1;
    memcpy(&val, reinterpret_cast<const void *>(static_cast<uintptr_t>(addr)), sizeBytes);
    *outVal = val;
    return 0;
}

int trapWriteMem(void *ctx, uint64_t addr, uint8_t sizeBytes, uint64_t val) {
    if (sizeBytes != 1U && sizeBytes != 2U && sizeBytes != 4U && sizeBytes != 8U) return -1;
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    if (!m->isEl1) {
        return (copyout(&val, addr, sizeBytes) == 0) ? 0 : -1;
    }
    if (kvtophys(addr) == 0ULL || kvtophys(addr + (uint64_t)(sizeBytes - 1U)) == 0ULL) return -1;
    memcpy(reinterpret_cast<void *>(static_cast<uintptr_t>(addr)), &val, sizeBytes);
    return 0;
}

int trapRead64(void *ctx, uint64_t addr, uint64_t *outVal) {
    return trapReadMem(ctx, addr, 8U, outVal);
}

int trapReadFp64(void *ctx, uint8_t vreg, uint64_t *outBits) {
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    if (m && m->neon) {
        *outBits = m->neon->q[vreg & 31U][0];
        return 0;
    }
    uint64_t q[2] = { 0ULL, 0ULL };
    if (readLiveVec128(vreg, q) != 0) return -1;
    *outBits = q[0];
    return 0;
}

int trapReadVec128(void *ctx, uint8_t vreg, uint64_t outQ[2]) {
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    if (m && m->neon) {
        outQ[0] = m->neon->q[vreg & 31U][0];
        outQ[1] = m->neon->q[vreg & 31U][1];
        return 0;
    }
    return readLiveVec128(vreg, outQ);
}

int trapWriteVec128(void *ctx, uint8_t vreg, const uint64_t inQ[2]) {
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    if (m && m->neon) {
        m->neon->q[vreg & 31U][0] = inQ[0];
        m->neon->q[vreg & 31U][1] = inQ[1];
        return 0;
    }
    return writeLiveVec128(vreg, inQ);
}

inline uint64_t incRelaxed(volatile uint64_t *ctr) {
    return __atomic_fetch_add(ctr, 1ULL, __ATOMIC_RELAXED) + 1ULL;
}

inline uint64_t readSsGprXzr(const swpac_xnu_ss64 *ss, uint8_t reg) {
    if (reg < 29U) return ss->x[reg];
    if (reg == 29U) return ss->fp;
    if (reg == 30U) return ss->lr;
    return 0ULL;
}

inline void writeSsGprXzr(swpac_xnu_ss64 *ss, uint8_t reg, uint64_t val) {
    if (reg < 29U) ss->x[reg] = val;
    else if (reg == 29U) ss->fp = val;
    else if (reg == 30U) ss->lr = val;
}

} // namespace

OSDefineMetaClassAndStructors(PipaSwPac, IOService)

bool PipaSwPac::start(IOService *provider) {
    if (provider && !IOService::start(provider)) return false;
    setName("PipaSwPac");
    publishTelemetry();
    if (provider) registerService();
    return true;
}

void PipaSwPac::stop(IOService *provider) {
    if (provider) IOService::stop(provider);
}

void PipaSwPac::publishTelemetry(void) {
    setProperty("Mode", modeName(gCfg.mode));
    setProperty("VABits", static_cast<uint64_t>(gCfg.va_bits), 32);
    setProperty("EL0Traps", static_cast<uint64_t>(pipa_swpac_el0_traps), 64);
    setProperty("EL1Traps", static_cast<uint64_t>(pipa_swpac_el1_traps), 64);
    setProperty("Tier2Patched", static_cast<uint64_t>(pipa_swpac_patched), 64);
    setProperty("LDRAAEmulated", static_cast<uint64_t>(pipa_swpac_ldraa), 64);
    setProperty("FJCVTZSEmulated", static_cast<uint64_t>(pipa_swpac_fjcvtzs), 64);
    setProperty("LRCPCEmulated", static_cast<uint64_t>(pipa_swpac_ldapr), 64);
    setProperty("FCMAEmulated", static_cast<uint64_t>(pipa_swpac_fcma), 64);
    setProperty("FlagMEmulated", static_cast<uint64_t>(pipa_swpac_flagm), 64);
    setProperty("FRINTTSEmulated", static_cast<uint64_t>(pipa_swpac_frintts), 64);
    setProperty("PstateEmulated", static_cast<uint64_t>(pipa_swpac_pstate), 64);
    setProperty("SHA3Emulated", static_cast<uint64_t>(pipa_swpac_sha3), 64);
    setProperty("MemoryFaults", static_cast<uint64_t>(pipa_swpac_mem_faults), 64);
    setProperty("FastPathHits", static_cast<uint64_t>(pipa_swpac_fast_hits), 64);
    setProperty("Tier2Available", (&pipa_swpac_try_patch != nullptr) ? 1ULL : 0ULL, 32);
}

extern "C" uint64_t pipa_swpac_sign_user_ptr(uint64_t ptr, uint32_t key_id, uint64_t discriminator) {
    enum swpac_key_id k = (key_id < SWPAC_KEY_COUNT) ? static_cast<enum swpac_key_id>(key_id) : SWPAC_KEY_IA;
    uint8_t isData = (k == SWPAC_KEY_DA || k == SWPAC_KEY_DB) ? 1U : 0U;
    return swpac_add_pac(ptr, discriminator, k, isData, &gCfg);
}

static inline bool swpacIsPatchedNativeInsn(uint32_t insn) {
    return (insn == 0xd503201fu || insn == 0xd65f03c0u ||
            (insn & 0xfffffc1fu) == 0xd61f0000u || (insn & 0xfffffc1fu) == 0xd63f0000u ||
            (insn & 0xffc00000u) == 0xf9400000u || (insn & 0xffe00c00u) == 0xf8400000u ||
            (insn & 0xffe00c00u) == 0xf8400c00u || (insn & 0x3ffffc00u) == 0x08dffc00u || (insn & 0x3ffffc00u) == 0x089ffc00u ||
            (insn & 0xffffffe0u) == 0xaa1f03e0u);
}

extern "C" int pipa_swpac_handle_sleh_ctx(void *arm_saved_state, void *arm_neon_state, uint64_t esr, int is_el1) {
    if (__builtin_expect(!arm_saved_state || gCfg.mode == SWPAC_MODE_DISABLED, 0)) return 0;

    uint32_t ec = static_cast<uint32_t>((esr >> SWPAC_ESR_EC_SHIFT) & SWPAC_ESR_EC_MASK);
    if (__builtin_expect(ec != SWPAC_ESR_EC_UNCATEGORIZED && ec != SWPAC_ESR_EC_PAC_FAIL, 0)) return 0;

    swpac_xnu_ss64 *ss = static_cast<swpac_xnu_ss64 *>(arm_saved_state);
    swpac_xnu_ns64 *ns = static_cast<swpac_xnu_ns64 *>(arm_neon_state);
    uint64_t pc = ss->pc;
    uint32_t insn = 0U;
    if (__builtin_expect(safeRead32(pc, is_el1, &insn) != 0, 0)) return 0;

    // Fast O(1) top-byte pre-filter: bail out immediately for non-emulated UNDEF opcodes.
    if (__builtin_expect(!swpac_may_be_emulated(insn), 0)) {
        // SMP I-cache race with swpac-rw: another CPU patched this PAC/LDAPR instruction to a
        // base ARMv8.0 opcode (NOP/RET/BR/BLR/LDR/LDUR/LDAR) in D-cache while our I-cache still
        // held the old trapping word. Invalidate our I-cache line and replay PC natively.
        if (ec == SWPAC_ESR_EC_UNCATEGORIZED && swpacIsPatchedNativeInsn(insn)) {
            __asm__ volatile("ic ivau, %0\n\tdsb ish\n\tisb" :: "r"(pc) : "memory");
            return 1;
        }
        if (ec == SWPAC_ESR_EC_UNCATEGORIZED) recordUnhandledEl0Undef(pc, insn, is_el1);
        return 0;
    }

    struct swpac_decoded d = swpac_decode(insn);
    if (__builtin_expect(d.op == SWPAC_OP_NONE, 0)) {
        // Same SMP I-cache race for patched opcodes whose top byte is in swpac_may_be_emulated()
        // (e.g. NOP 0xD5, RET/BR/BLR 0xD6, LDUR 0xF8, LDAR* 0x38/0x78/0xB8/0xF8).
        if (ec == SWPAC_ESR_EC_UNCATEGORIZED && swpacIsPatchedNativeInsn(insn)) {
            __asm__ volatile("ic ivau, %0\n\tdsb ish\n\tisb" :: "r"(pc) : "memory");
            return 1;
        }
        if (ec == SWPAC_ESR_EC_UNCATEGORIZED) recordUnhandledEl0Undef(pc, insn, is_el1);
        return 0;
    }
    if (__builtin_expect(d.priv_el1 && !is_el1, 0)) return 0;

    // Zero-copy fast path for pure 128-bit NEON crypto (FEAT_SHA3: EOR3/BCAX/RAX1/XAR & FEAT_SHA512):
    // operates directly on saved `arm_neon_saved_state64_t` (persisted across `exception_return` `ldp q0..q31`).
    if (ns && swpac_op_is_neon_crypto(d.op)) {
        swpac_exec_neon_crypto_direct(ns->q, &d);
        ss->pc = pc + 4ULL;
        incRelaxed(&pipa_swpac_sha3);
        incRelaxed(&pipa_swpac_fast_hits);
        uint64_t total = is_el1
            ? (incRelaxed(&pipa_swpac_el1_traps) + __atomic_load_n(&pipa_swpac_el0_traps, __ATOMIC_RELAXED))
            : (incRelaxed(&pipa_swpac_el0_traps) + __atomic_load_n(&pipa_swpac_el1_traps, __ATOMIC_RELAXED));
        if (__builtin_expect(total <= 16ULL || (total & 0xFFFFULL) == 0ULL, 0)) {
            updateRow();
        }
        return 1;
    }

    // Zero-copy canonical fast path for pure GPR/PC FEAT_PAuth ops (PAC*/AUT*/XPAC*/BRAA*/BLRAA*/RETAA/B):
    // updates only the 1-2 touched registers directly in `ss` without a 272-byte stack copy or barriers.
    if (__builtin_expect(gCfg.mode == SWPAC_MODE_CANONICAL && swpac_op_is_fast_canonical(d.op), 1)) {
        uint8_t vb = gCfg.va_bits;
        if (d.op >= SWPAC_OP_PACIA && d.op <= SWPAC_OP_XPACD) {
            if (d.rd < 31U) {
                uint64_t ptr = readSsGprXzr(ss, d.rd);
                writeSsGprXzr(ss, d.rd, swpac_strip_ptr(ptr, d.is_data, vb));
            }
            ss->pc = pc + 4ULL;
        } else if (d.op == SWPAC_OP_RETAA || d.op == SWPAC_OP_RETAB) {
            ss->pc = swpac_strip_ptr(ss->lr, 0U, vb);
        } else if (d.op >= SWPAC_OP_BRAA && d.op <= SWPAC_OP_BRABZ) {
            uint64_t target = readSsGprXzr(ss, d.rn);
            ss->pc = swpac_strip_ptr(target, 0U, vb);
        } else {
            uint64_t target = readSsGprXzr(ss, d.rn);
            ss->lr = pc + 4ULL;
            ss->pc = swpac_strip_ptr(target, 0U, vb);
        }

        incRelaxed(&pipa_swpac_fast_hits);
        if (!is_el1) {
            if (pc < 0x180000000ULL) incRelaxed(&pipa_swpac_el0_va_lo);
            else if (pc < 0x380000000ULL) incRelaxed(&pipa_swpac_el0_va_dsc);
            else incRelaxed(&pipa_swpac_el0_va_hi);
        }
        uint64_t total = is_el1
            ? (incRelaxed(&pipa_swpac_el1_traps) + __atomic_load_n(&pipa_swpac_el0_traps, __ATOMIC_RELAXED))
            : (incRelaxed(&pipa_swpac_el0_traps) + __atomic_load_n(&pipa_swpac_el1_traps, __ATOMIC_RELAXED));

        if (&pipa_swpac_try_patch != nullptr) {
            if (pipa_swpac_try_patch(pc, insn, is_el1, 1) == 0) {
                incRelaxed(&pipa_swpac_patched);
            }
        }
        if (__builtin_expect(total <= 16ULL || (total & 0xFFFFULL) == 0ULL, 0)) {
            updateRow();
        }
        return 1;
    }

    struct swpac_cpu_state st;
    for (unsigned i = 0; i < 29U; ++i) st.x[i] = ss->x[i];
    st.x[29]      = ss->fp;
    st.x[30]      = ss->lr;
    st.sp         = ss->sp;
    st.pc         = ss->pc;
    st.cpsr       = ss->cpsr;
    st.is_el1     = is_el1 ? 1U : 0U;
    st.elr_nested = ss->pc;
    st.fpcr       = ns ? ns->fpcr : 0U;

    TrapMemCtx mctx = { is_el1, ns };
    struct swpac_mem_ops mops = { &mctx, trapRead64, trapReadFp64, trapReadMem, trapReadVec128, trapWriteVec128, trapWriteMem };
    struct swpac_exec_result res;
    swpac_emulate_decoded(&st, &d, &gCfg, &mops, &res);

    if (res.status == SWPAC_RES_UNHANDLED) return 0;
    if (res.status == SWPAC_RES_MEM_FAULT || res.status == SWPAC_RES_FP_FAULT) {
        incRelaxed(&pipa_swpac_mem_faults);
        return 0;
    }

    for (unsigned i = 0; i < 29U; ++i) ss->x[i] = st.x[i];
    ss->fp   = st.x[29];
    ss->lr   = st.x[30];
    ss->sp   = st.sp;
    ss->pc   = st.pc;
    ss->cpsr = st.cpsr;

    uint64_t total = is_el1
        ? (incRelaxed(&pipa_swpac_el1_traps) + __atomic_load_n(&pipa_swpac_el0_traps, __ATOMIC_RELAXED))
        : (incRelaxed(&pipa_swpac_el0_traps) + __atomic_load_n(&pipa_swpac_el1_traps, __ATOMIC_RELAXED));

    switch (res.op) {
    case SWPAC_OP_LDRAA:
    case SWPAC_OP_LDRAB:
        incRelaxed(&pipa_swpac_ldraa);
        break;
    case SWPAC_OP_FJCVTZS:
        incRelaxed(&pipa_swpac_fjcvtzs);
        break;
    case SWPAC_OP_LDAPRB:
    case SWPAC_OP_LDAPRH:
    case SWPAC_OP_LDAPR32:
    case SWPAC_OP_LDAPR64:
    case SWPAC_OP_LDAPUR:
    case SWPAC_OP_STLUR:
        incRelaxed(&pipa_swpac_ldapr);
        break;
    case SWPAC_OP_FCADD:
    case SWPAC_OP_FCMLA_VEC:
    case SWPAC_OP_FCMLA_IDX:
        incRelaxed(&pipa_swpac_fcma);
        break;
    case SWPAC_OP_CFINV:
    case SWPAC_OP_RMIF:
    case SWPAC_OP_SETF8:
    case SWPAC_OP_SETF16:
    case SWPAC_OP_AXFLAG:
    case SWPAC_OP_XAFLAG:
        incRelaxed(&pipa_swpac_flagm);
        break;
    case SWPAC_OP_FRINTTS_SCALAR:
    case SWPAC_OP_FRINTTS_VEC:
        incRelaxed(&pipa_swpac_frintts);
        break;
    case SWPAC_OP_MRS_DIT:
    case SWPAC_OP_MSR_DIT_REG:
    case SWPAC_OP_MSR_DIT_IMM:
    case SWPAC_OP_MRS_SSBS:
    case SWPAC_OP_MSR_SSBS_REG:
    case SWPAC_OP_MSR_SSBS_IMM:
    case SWPAC_OP_SB:
        incRelaxed(&pipa_swpac_pstate);
        break;
    case SWPAC_OP_EOR3:
    case SWPAC_OP_BCAX:
    case SWPAC_OP_RAX1:
    case SWPAC_OP_XAR:
    case SWPAC_OP_SHA512H:
    case SWPAC_OP_SHA512H2:
    case SWPAC_OP_SHA512SU0:
    case SWPAC_OP_SHA512SU1:
        incRelaxed(&pipa_swpac_sha3);
        break;
    default:
        break;
    }

    if (res.can_tier2_patch && &pipa_swpac_try_patch != nullptr) {
        int canonicalMode = (gCfg.mode == SWPAC_MODE_CANONICAL) ? 1 : 0;
        if (pipa_swpac_try_patch(pc, insn, is_el1, canonicalMode) == 0) {
            incRelaxed(&pipa_swpac_patched);
        }
    }

    if (__builtin_expect(total <= 16ULL || (total & 0xFFFFULL) == 0ULL, 0)) {
        updateRow();
    }
    return 1;
}

extern "C" int pipa_swpac_handle_sleh(void *arm_saved_state, uint64_t esr, int is_el1) {
    return pipa_swpac_handle_sleh_ctx(arm_saved_state, nullptr, esr, is_el1);
}

extern "C" void pipa_swpac_probe(void) {
    char arg[32] = {0};
    if (PE_parse_boot_argn("sw-pac", arg, sizeof(arg))) {
        if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0) {
            gCfg.mode = SWPAC_MODE_DISABLED;
        } else if (strcmp(arg, "qarma") == 0) {
            gCfg.mode = SWPAC_MODE_QARMA;
        } else {
            gCfg.mode = SWPAC_MODE_CANONICAL;
        }
    } else {
        gCfg.mode = SWPAC_MODE_CANONICAL;
    }

    loadBootKeys();
    pipa_swpac_mode = static_cast<uint32_t>(gCfg.mode);
    updateRow();

    if (!gService) {
        gService = OSTypeAlloc(PipaSwPac);
        if (gService) {
            IOService *plat = IOService::getPlatform();
            bool ok = gService->init() &&
                      (plat ? (gService->attach(plat) && gService->start(plat)) : gService->start(nullptr));
            if (!ok) {
                gService->release();
                gService = nullptr;
            }
        }
    } else {
        gService->publishTelemetry();
    }
}
