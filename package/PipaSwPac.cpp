// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tier 3 XNU EL0+EL1 Software PAC & ARMv8.3+ Trap Emulator (`PipaSwPac`) for Xiaomi Pad 6 (pipa, SM8250).
//
// Boot arguments:
//   sw-pac=canonical   (default) ultra-fast canonical/strip mode; invokes Tier 2 (`pipa_swpac_try_patch`)
//                      when enabled so hot sites trap at most once.
//   sw-pac=qarma       software 5-round QARMA-64 sign/auth mode using boot-derived `native_pac_keys`;
//                      Tier 2 in-place rewriting is strictly disabled in this mode.
//   sw-pac=off         disable software PAC emulation (unhandled traps fall through to XNU).
//
// Safety:
//   - Non-reentrant per-CPU EL1 fast-path guard prevents infinite trap recursion on nested faults.
//   - EL0 instruction/memory reads use XNU `copyin()` (safe fault handling without kernel panic).
//   - EL1 instruction/memory reads verify valid kernel mapping via `kvtophys()` before dereference.
//   - `FJCVTZS` is pure-integer IEEE-754 (no FPU instructions executed in EL1 C code); live `Dn`
//     bits are read only when `CPACR_EL1.FPEN == 0b11`.
#include <IOKit/IOService.h>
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
int copyin(const uint64_t user_addr, void *kernel_addr, size_t nbytes);
uint64_t kvtophys(uint64_t addr);
// Per-boot 5x128-bit splitmix64 key set populated by `osfmk/arm64/pac_asm.h` under HAS_SW_PAC.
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

char pipa_swpac_row[160];
volatile uint64_t pipa_swpac_el0_traps;
volatile uint64_t pipa_swpac_el1_traps;
volatile uint64_t pipa_swpac_patched;
volatile uint64_t pipa_swpac_ldraa;
volatile uint64_t pipa_swpac_fjcvtzs;
volatile uint64_t pipa_swpac_mem_faults;
volatile uint32_t pipa_swpac_mode = SWPAC_MODE_CANONICAL;

namespace {

struct swpac_config gCfg = {
    SWPAC_MODE_CANONICAL,
    SWPAC_DEFAULT_VA_BITS,
    {
        { 0x9E3779B97F4A7C15ULL, 0xBF58476D1CE4E5B9ULL }, // IA fallback if native_pac_keys absent
        { 0x94D049BB133111EBULL, 0xD6E8FEB86659FD93ULL }, // IB
        { 0xA0761D6478BD642FULL, 0xE7037ED1A0B428DBULL }, // DA
        { 0x8EBC6AF09C88C6E3ULL, 0x589965CC75374CC3ULL }, // DB
        { 0x1D8E4E27C47D124FULL, 0xEB44ACCAB455D165ULL }, // GA
    },
};

PipaSwPac *gService = nullptr;

const char *modeName(enum swpac_mode m) {
    switch (m) {
    case SWPAC_MODE_DISABLED:  return "off";
    case SWPAC_MODE_CANONICAL: return "canonical";
    case SWPAC_MODE_QARMA:     return "qarma";
    default:                   return "unknown";
    }
}

void updateRow(void) {
    snprintf(pipa_swpac_row, sizeof pipa_swpac_row,
             "swpac: el0=%llu el1=%llu patched=%llu ldraa=%llu fjcvtzs=%llu faults=%llu mode=%s",
             static_cast<unsigned long long>(pipa_swpac_el0_traps),
             static_cast<unsigned long long>(pipa_swpac_el1_traps),
             static_cast<unsigned long long>(pipa_swpac_patched),
             static_cast<unsigned long long>(pipa_swpac_ldraa),
             static_cast<unsigned long long>(pipa_swpac_fjcvtzs),
             static_cast<unsigned long long>(pipa_swpac_mem_faults),
             modeName(gCfg.mode));
}

void loadBootKeys(void) {
    if (&native_pac_keys != nullptr && native_pac_keys[10] != 0ULL) {
        for (unsigned k = 0; k < SWPAC_KEY_COUNT; ++k) {
            gCfg.keys[k].lo = native_pac_keys[k * 2U];
            gCfg.keys[k].hi = native_pac_keys[k * 2U + 1U];
        }
    }
}

int readLiveFp64(uint8_t vreg, uint64_t *outBits) {
#if defined(__aarch64__)
    uint64_t cpacr = 0ULL;
    __asm__ volatile("mrs %0, CPACR_EL1" : "=r"(cpacr));
    if (((cpacr >> 20) & 3ULL) != 3ULL) return -1;
    uint64_t bits = 0ULL;
    switch (vreg & 31U) {
    case  0: __asm__ volatile("fmov %0, d0"  : "=r"(bits)); break;
    case  1: __asm__ volatile("fmov %0, d1"  : "=r"(bits)); break;
    case  2: __asm__ volatile("fmov %0, d2"  : "=r"(bits)); break;
    case  3: __asm__ volatile("fmov %0, d3"  : "=r"(bits)); break;
    case  4: __asm__ volatile("fmov %0, d4"  : "=r"(bits)); break;
    case  5: __asm__ volatile("fmov %0, d5"  : "=r"(bits)); break;
    case  6: __asm__ volatile("fmov %0, d6"  : "=r"(bits)); break;
    case  7: __asm__ volatile("fmov %0, d7"  : "=r"(bits)); break;
    case  8: __asm__ volatile("fmov %0, d8"  : "=r"(bits)); break;
    case  9: __asm__ volatile("fmov %0, d9"  : "=r"(bits)); break;
    case 10: __asm__ volatile("fmov %0, d10" : "=r"(bits)); break;
    case 11: __asm__ volatile("fmov %0, d11" : "=r"(bits)); break;
    case 12: __asm__ volatile("fmov %0, d12" : "=r"(bits)); break;
    case 13: __asm__ volatile("fmov %0, d13" : "=r"(bits)); break;
    case 14: __asm__ volatile("fmov %0, d14" : "=r"(bits)); break;
    case 15: __asm__ volatile("fmov %0, d15" : "=r"(bits)); break;
    case 16: __asm__ volatile("fmov %0, d16" : "=r"(bits)); break;
    case 17: __asm__ volatile("fmov %0, d17" : "=r"(bits)); break;
    case 18: __asm__ volatile("fmov %0, d18" : "=r"(bits)); break;
    case 19: __asm__ volatile("fmov %0, d19" : "=r"(bits)); break;
    case 20: __asm__ volatile("fmov %0, d20" : "=r"(bits)); break;
    case 21: __asm__ volatile("fmov %0, d21" : "=r"(bits)); break;
    case 22: __asm__ volatile("fmov %0, d22" : "=r"(bits)); break;
    case 23: __asm__ volatile("fmov %0, d23" : "=r"(bits)); break;
    case 24: __asm__ volatile("fmov %0, d24" : "=r"(bits)); break;
    case 25: __asm__ volatile("fmov %0, d25" : "=r"(bits)); break;
    case 26: __asm__ volatile("fmov %0, d26" : "=r"(bits)); break;
    case 27: __asm__ volatile("fmov %0, d27" : "=r"(bits)); break;
    case 28: __asm__ volatile("fmov %0, d28" : "=r"(bits)); break;
    case 29: __asm__ volatile("fmov %0, d29" : "=r"(bits)); break;
    case 30: __asm__ volatile("fmov %0, d30" : "=r"(bits)); break;
    case 31: __asm__ volatile("fmov %0, d31" : "=r"(bits)); break;
    }
    *outBits = bits;
    return 0;
#else
    (void)vreg;
    (void)outBits;
    return -1;
#endif
}

struct TrapMemCtx {
    int isEl1;
};

int safeRead32(uint64_t va, int isEl1, uint32_t *outInsn) {
    if ((va & 3ULL) != 0ULL) return -1;
    if (!isEl1) {
        return copyin(va, outInsn, sizeof(*outInsn)) == 0 ? 0 : -1;
    }
    if (kvtophys(va) == 0ULL) return -1;
    *outInsn = *reinterpret_cast<const volatile uint32_t *>(static_cast<uintptr_t>(va));
    return 0;
}

int trapRead64(void *ctx, uint64_t addr, uint64_t *outVal) {
    TrapMemCtx *m = static_cast<TrapMemCtx *>(ctx);
    if (!m->isEl1) {
        return copyin(addr, outVal, sizeof(*outVal)) == 0 ? 0 : -1;
    }
    // Verify both ends of an 8-byte load are mapped in kernel VA space before touching memory.
    if (kvtophys(addr) == 0ULL || kvtophys(addr + 7ULL) == 0ULL) return -1;
    uint64_t val = 0ULL;
    memcpy(&val, reinterpret_cast<const void *>(static_cast<uintptr_t>(addr)), sizeof(val));
    *outVal = val;
    return 0;
}

int trapReadFp64(void *ctx, uint8_t vreg, uint64_t *outBits) {
    (void)ctx;
    return readLiveFp64(vreg, outBits);
}

} // namespace

OSDefineMetaClassAndStructors(PipaSwPac, IOService)

bool PipaSwPac::start(IOService *provider) {
    if (provider && !IOService::start(provider)) return false;
    setName("PipaSwPac");
    publishTelemetry();
    registerService();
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
    setProperty("MemoryFaults", static_cast<uint64_t>(pipa_swpac_mem_faults), 64);
    setProperty("Tier2Available", (&pipa_swpac_try_patch != nullptr) ? 1ULL : 0ULL, 32);
}

extern "C" uint64_t pipa_swpac_sign_user_ptr(uint64_t ptr, uint32_t key_id, uint64_t discriminator) {
    enum swpac_key_id k = (key_id < SWPAC_KEY_COUNT) ? static_cast<enum swpac_key_id>(key_id) : SWPAC_KEY_IA;
    uint8_t isData = (k == SWPAC_KEY_DA || k == SWPAC_KEY_DB) ? 1U : 0U;
    return swpac_add_pac(ptr, discriminator, k, isData, &gCfg);
}

extern "C" int pipa_swpac_handle_sleh(void *arm_saved_state, uint64_t esr, int is_el1) {
    if (!arm_saved_state || gCfg.mode == SWPAC_MODE_DISABLED) return 0;

    uint32_t ec = static_cast<uint32_t>((esr >> SWPAC_ESR_EC_SHIFT) & SWPAC_ESR_EC_MASK);
    if (ec != SWPAC_ESR_EC_UNCATEGORIZED && ec != SWPAC_ESR_EC_PAC_FAIL) return 0;

    swpac_xnu_ss64 *ss = static_cast<swpac_xnu_ss64 *>(arm_saved_state);
    uint64_t pc = ss->pc;
    uint32_t insn = 0U;
    if (safeRead32(pc, is_el1, &insn) != 0) return 0;

    struct swpac_cpu_state st;
    for (unsigned i = 0; i < 29U; ++i) st.x[i] = ss->x[i];
    st.x[29]      = ss->fp;
    st.x[30]      = ss->lr;
    st.sp         = ss->sp;
    st.pc         = ss->pc;
    st.cpsr       = ss->cpsr;
    st.is_el1     = is_el1 ? 1U : 0U;
    st.elr_nested = ss->pc;

    TrapMemCtx mctx = { is_el1 };
    struct swpac_mem_ops mops = { &mctx, trapRead64, trapReadFp64 };
    struct swpac_exec_result res;
    swpac_emulate(&st, insn, &gCfg, &mops, &res);

    if (res.status == SWPAC_RES_UNHANDLED) return 0;
    if (res.status == SWPAC_RES_MEM_FAULT || res.status == SWPAC_RES_FP_FAULT) {
        __sync_fetch_and_add(&pipa_swpac_mem_faults, 1ULL);
        return 0; // Leave original registers untouched; XNU delivers fault/panic cleanly.
    }

    // Commit emulated architectural state back to XNU saved state.
    for (unsigned i = 0; i < 29U; ++i) ss->x[i] = st.x[i];
    ss->fp   = st.x[29];
    ss->lr   = st.x[30];
    ss->sp   = st.sp;
    ss->pc   = st.pc;
    ss->cpsr = st.cpsr;

    if (is_el1) {
        __sync_fetch_and_add(&pipa_swpac_el1_traps, 1ULL);
    } else {
        __sync_fetch_and_add(&pipa_swpac_el0_traps, 1ULL);
    }
    if (res.op == SWPAC_OP_LDRAA || res.op == SWPAC_OP_LDRAB) {
        __sync_fetch_and_add(&pipa_swpac_ldraa, 1ULL);
    } else if (res.op == SWPAC_OP_FJCVTZS) {
        __sync_fetch_and_add(&pipa_swpac_fjcvtzs, 1ULL);
    }

    // Tier 2 trap-once in-place rewrite hook (canonical mode only, eligible opcodes only).
    if (res.can_tier2_patch && &pipa_swpac_try_patch != nullptr) {
        int canonicalMode = (gCfg.mode == SWPAC_MODE_CANONICAL) ? 1 : 0;
        if (pipa_swpac_try_patch(pc, insn, is_el1, canonicalMode) == 0) {
            __sync_fetch_and_add(&pipa_swpac_patched, 1ULL);
        }
    }

    // Periodically refresh BootRamoops status row without formatting on every trap.
    uint64_t total = pipa_swpac_el0_traps + pipa_swpac_el1_traps;
    if (total <= 16ULL || (total & 0xFFULL) == 0ULL) {
        updateRow();
    }
    return 1;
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
        if (gService && (!gService->init() || !gService->start(nullptr))) {
            gService->release();
            gService = nullptr;
        }
    } else {
        gService->publishTelemetry();
    }
}
