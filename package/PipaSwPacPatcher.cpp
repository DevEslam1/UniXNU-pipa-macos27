// SPDX-License-Identifier: BSD-2-Clause-Patent
// Tier 2 Trap-Once Dynamic In-Place Code Patcher (`PipaSwPacPatcher`) for Xiaomi Pad 6 (pipa, SM8250)
// under UniXNU (macOS 27 / iPadOS 26/27).
//
// Execution context & safety invariants:
//   - Called synchronously from Tier 3 (`PipaSwPac`) inside EL0 or non-reentrant EL1 trap handling.
//   - ZERO heap allocation, ZERO locks, ZERO sleeping, ZERO user-space page faults:
//     uses hardware ARM64 `AT S1E0R` / `AT S1E1R` + `PAR_EL1` to resolve VA -> PA lock-free,
//     validates Normal Cacheable memory + `[gPhysBase, gPhysBase + gPhysSize)` DRAM bounds,
//     obtains the writable kernel direct-map alias via `phystokv(pa)`, performs an atomic
//     compare-and-swap (`__atomic_compare_exchange_n`) verifying the backing word matches `orig_insn`,
//     and issues exact PoU cache coherency: `dsb ish; dc cvau; dsb ish; ic ivau; dsb ish; isb`.
//   - Strictly gated by `sw-pac-rewrite=1` AND `canonical_mode != 0`.
//   - Pure encoding/rewriting/bounds/CAS engine lives in SwPacPatcherBoard.h (host-tested by SwPacPatcherTests.c).
#include <stdint.h>
#include <stddef.h>

#include "PipaSwPacPatcher.h"
extern "C" {
#include "SwPacPatcherBoard.h"
}

extern "C" {
extern uint64_t gPhysBase;
extern uint64_t gPhysSize;
extern uint64_t vm_first_phys __attribute__((weak_import));
extern uint64_t vm_last_phys  __attribute__((weak_import));
extern int pmap_valid_page(uint32_t pn) __attribute__((weak_import));
uintptr_t phystokv(uint64_t pa);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
int proc_selfpid(void);
void proc_selfname(char *buf, int size);
int pipa_swpac_pa_is_cs_ready(uint64_t pa) __attribute__((weak_import));
int snprintf(char *, unsigned long, const char *, ...);

char native_swpac_patcher_row[160];
volatile uint32_t native_swpac_patcher_stats[18];
}

namespace {

volatile uint32_t gPatcherClaimed = 0u;
volatile uint32_t gPatcherReady   = 0u;
volatile uint32_t gPatcherEnabled    = 0u;
volatile uint32_t gStandaloneEnabled = 0u;
volatile uint32_t gBatchEnabled      = 0u;
volatile uint32_t gCsRelaxEnabled    = 0u;
volatile uint32_t gFipsPassed        = 0u;
volatile uint32_t gFaultPar          = 0u;
volatile uint32_t gFaultBounds       = 0u;
volatile uint32_t gFaultCs           = 0u;
volatile uint32_t gFaultAlias        = 0u;
volatile uint32_t gStandalonePatched = 0u;
swpac_patcher_stats_t gStats = {};

// Lock-free hardware VA -> PA translation via ARM64 `AT S1E0R` / `AT S1E1R` + `PAR_EL1`.
int xnuVaToPa(void *, uint64_t va, int is_el1, uint64_t *pa_out) {
#if defined(__aarch64__)
    uint64_t daif = 0ULL;
    uint64_t par  = 1ULL;
    // Mask IRQs/FIQs briefly around AT + MRS PAR_EL1 so PAR_EL1 cannot be clobbered by preemption.
    __asm__ volatile("mrs %[daif], daif\n\tmsr daifset, #3"
                     : [daif] "=r"(daif) :: "memory");
    if (is_el1) {
        __asm__ volatile("at s1e1r, %[va]\n\tisb\n\tmrs %[par], par_el1"
                         : [par] "=&r"(par) : [va] "r"(va) : "memory");
    } else {
        __asm__ volatile("at s1e0r, %[va]\n\tisb\n\tmrs %[par], par_el1"
                         : [par] "=&r"(par) : [va] "r"(va) : "memory");
    }
    __asm__ volatile("msr daif, %[daif]" :: [daif] "r"(daif) : "memory");
    if ((par & SWPAC_PAR_FAULT_BIT) != 0ULL ||
        (((par >> SWPAC_PAR_ATTR_SHIFT) & 0xffu) & SWPAC_PAR_ATTR_NORMAL_MASK) == 0u) {
        __atomic_fetch_add(&gFaultPar, 1u, __ATOMIC_RELAXED);
        return SWPAC_PATCH_ERR_FAULT;
    }
    // Xiaomi Pad 6 (pipa) has discontiguous DRAM banks (Bank 1 + carveout hole + Bank 2).
    // Validate against XNU's real managed DRAM page table (pmap_valid_page / vm_first_phys..vm_last_phys)
    // instead of clipping Bank 2 pages against contiguous boot gPhysBase + gPhysSize (which rejected
    // 177.6M EL0 traps in boot_id=fc789134).
    int rc = swpac_par_to_pa(par, va, 0ULL, 0ULL, pa_out);
    if (rc != SWPAC_PATCH_OK) {
        __atomic_fetch_add(&gFaultBounds, 1u, __ATOMIC_RELAXED);
        return rc;
    }
    const uint64_t pa = *pa_out;
    bool inDram = false;
    if (&pmap_valid_page != nullptr) {
        inDram = (pmap_valid_page(static_cast<uint32_t>(pa >> 12)) != 0);
    } else if (&vm_first_phys != nullptr && &vm_last_phys != nullptr && vm_last_phys > vm_first_phys) {
        inDram = (pa >= vm_first_phys && (pa + 4ULL) <= vm_last_phys);
    } else if (gPhysSize != 0ULL) {
        inDram = (pa >= gPhysBase && (pa + 4ULL) <= gPhysBase + gPhysSize);
    }
    if (!inDram) {
        __atomic_fetch_add(&gFaultBounds, 1u, __ATOMIC_RELAXED);
        return SWPAC_PATCH_ERR_FAULT;
    }
    if (!is_el1 && __atomic_load_n(&gCsRelaxEnabled, __ATOMIC_ACQUIRE) == 0u &&
        &pipa_swpac_pa_is_cs_ready != nullptr && !pipa_swpac_pa_is_cs_ready(pa)) {
        __atomic_fetch_add(&gFaultCs, 1u, __ATOMIC_RELAXED);
        return SWPAC_PATCH_ERR_FAULT;
    }
    return SWPAC_PATCH_OK;
#else
    (void)va;
    (void)is_el1;
    (void)pa_out;
    return SWPAC_PATCH_ERR_FAULT;
#endif
}

uint32_t *xnuPaToAlias(void *, uint64_t pa) {
    bool inDram = false;
    if (&pmap_valid_page != nullptr) {
        inDram = (pmap_valid_page(static_cast<uint32_t>(pa >> 12)) != 0);
    } else if (&vm_first_phys != nullptr && &vm_last_phys != nullptr && vm_last_phys > vm_first_phys) {
        inDram = (pa >= vm_first_phys && (pa + 4ULL) <= vm_last_phys);
    } else if (gPhysSize != 0ULL) {
        inDram = (pa >= gPhysBase && (pa + 4ULL) <= gPhysBase + gPhysSize);
    }
    if (!inDram) {
        __atomic_fetch_add(&gFaultBounds, 1u, __ATOMIC_RELAXED);
        return nullptr;
    }
    uintptr_t kv = phystokv(pa);
    if (!kv) {
        __atomic_fetch_add(&gFaultAlias, 1u, __ATOMIC_RELAXED);
        return nullptr;
    }
    return reinterpret_cast<uint32_t *>(kv);
}

int xnuCasU32(void *, uint32_t *alias, uint32_t *expected, uint32_t desired) {
    return __atomic_compare_exchange_n(alias, expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ? 1 : 0;
}

void xnuSyncIcache(void *, uint64_t alias_va, uint64_t exec_va) {
#if defined(__aarch64__)
    // Clean D-cache to PoU on the written kernel alias, then invalidate I-cache to PoU across ISH
    // on the execution VA (and alias VA if distinct, covering both VIPT and PIPT I-caches).
    __asm__ volatile(
        "dsb ish\n\t"
        "dc cvau, %[alias]\n\t"
        "dsb ish\n\t"
        "ic ivau, %[exec]\n\t"
        "dsb ish\n\t"
        "isb\n\t"
        :
        : [alias] "r"(alias_va), [exec] "r"(exec_va)
        : "memory"
    );
    if (alias_va != exec_va) {
        __asm__ volatile(
            "ic ivau, %[alias]\n\t"
            "dsb ish\n\t"
            "isb\n\t"
            :
            : [alias] "r"(alias_va)
            : "memory"
        );
    }
#else
    (void)alias_va;
    (void)exec_va;
#endif
}

inline void mirrorStatsToTelemetry() {
    native_swpac_patcher_stats[0]  = gStats.patched_total;
    native_swpac_patcher_stats[1]  = gStats.patched_el0;
    native_swpac_patcher_stats[2]  = gStats.patched_el1;
    native_swpac_patcher_stats[3]  = gStats.refused_mode;
    native_swpac_patcher_stats[4]  = gStats.refused_opcode;
    native_swpac_patcher_stats[5]  = gStats.refused_range;
    native_swpac_patcher_stats[6]  = gStats.refused_cas;
    native_swpac_patcher_stats[7]  = gStats.refused_fault;
    native_swpac_patcher_stats[8]  = gStats.already_patched;
    native_swpac_patcher_stats[9]  = gStats.patched_ret;
    native_swpac_patcher_stats[10] = gStats.patched_br;
    native_swpac_patcher_stats[11] = gStats.patched_blr;
    native_swpac_patcher_stats[12] = gStats.patched_nop;
    native_swpac_patcher_stats[13] = gStats.patched_ldraa;
    native_swpac_patcher_stats[14] = gPatcherEnabled;
    native_swpac_patcher_stats[15] = gStats.patched_ldapr;
    native_swpac_patcher_stats[16] = gStats.patched_pstate;
    native_swpac_patcher_stats[17] = gStats.patched_batch;
}

static inline bool commEq(const char *a, const char *b) {
    while (*a && *b && *a == *b) { ++a; ++b; }
    return (*a == '\0' && *b == '\0');
}

// Strict allowlist of long-lived macOS UI/compositor/browser processes whose standalone
// [0x100000000, 0x180000000) Mach-O pages are safe to trap-once rewrite in RAM without
// ever touching launchd, xpcproxy, amfid, trustd, or respawned system daemons.
static bool isSafeStandaloneUiProcess(void) {
    char comm[16] = {0};
    proc_selfname(comm, static_cast<int>(sizeof(comm)));
    switch (comm[0]) {
    case 'W':
        return commEq(comm, "WindowServer") || commEq(comm, "WallpaperAgent") ||
               commEq(comm, "WallpaperImageE") || commEq(comm, "WallpaperAerial") ||
               commEq(comm, "WebContent");
    case 'D':
        return commEq(comm, "Dock");
    case 'F':
        return commEq(comm, "Finder");
    case 'C':
        return commEq(comm, "ControlCenter") || commEq(comm, "CoreServicesUIA") ||
               commEq(comm, "Calendar");
    case 'S':
        return commEq(comm, "SystemUIServer") || commEq(comm, "Spotlight") ||
               commEq(comm, "Safari") || commEq(comm, "System Settings");
    case 'l':
        return commEq(comm, "loginwindow");
    case 'N':
        return commEq(comm, "NotificationCen") || commEq(comm, "Notes");
    case 'c':
        return commEq(comm, "com.apple.WebKi");
    case 'T':
        return commEq(comm, "Terminal") || commEq(comm, "TextEdit");
    case 'A':
        return commEq(comm, "Activity Monito") || commEq(comm, "AppStore");
    case 'M':
        return commEq(comm, "MTLCompilerServ") || commEq(comm, "MenuBarAgent") ||
               commEq(comm, "Music") || commEq(comm, "Mail") || commEq(comm, "Messages") ||
               commEq(comm, "Maps");
    case 'P':
        return commEq(comm, "Photos") || commEq(comm, "Preview");
    case 'Q':
        return commEq(comm, "QuickLookUIServ");
    case 'V':
        return commEq(comm, "VTDecoderXPCSer");
    case 'u':
        return commEq(comm, "unixnu-wpa_supp");
    default:
        return false;
    }
}

volatile uint32_t gBlockedVaLoHits = 0u;
char gBlockedVaLoComm[16] = {0};

void noteBlockedVaLo(void) {
    uint32_t n = __atomic_fetch_add(&gBlockedVaLoHits, 1u, __ATOMIC_RELAXED) + 1u;
    if ((n & 0x3ffu) == 1u) {
        char comm[16] = {0};
        proc_selfname(comm, static_cast<int>(sizeof(comm)));
        for (size_t i = 0; i < sizeof(gBlockedVaLoComm) - 1u; ++i) {
            gBlockedVaLoComm[i] = comm[i];
            if (comm[i] == '\0') break;
        }
        gBlockedVaLoComm[sizeof(gBlockedVaLoComm) - 1u] = '\0';
    }
}

void formatRow() {
    snprintf(native_swpac_patcher_row, sizeof(native_swpac_patcher_row),
             "en=%u tot=%u ui=%u ret=%u br=%u blr=%u nop=%u ldr=%u lrc=%u ps=%u blk=%u:%s ref(op=%u c=%u f=%u[%u/%u/%u/%u])",
             gPatcherEnabled, gStats.patched_total, gStandalonePatched,
             gStats.patched_ret, gStats.patched_br, gStats.patched_blr,
             gStats.patched_nop, gStats.patched_ldraa, gStats.patched_ldapr,
             gStats.patched_pstate,
             __atomic_load_n(&gBlockedVaLoHits, __ATOMIC_RELAXED),
             gBlockedVaLoComm[0] ? gBlockedVaLoComm : "-",
             gStats.refused_opcode, gStats.refused_cas, gStats.refused_fault,
             gFaultPar, gFaultBounds, gFaultCs, gFaultAlias);
}

}  // namespace

extern "C" void pipa_swpac_patcher_init(void) {
    if (__atomic_load_n(&gPatcherReady, __ATOMIC_ACQUIRE) != 0u) return;
    if (__atomic_exchange_n(&gPatcherClaimed, 1u, __ATOMIC_ACQ_REL) != 0u) {
        // Another CPU is finishing boot-arg parse; return without spinning in trap context.
        return;
    }
    uint32_t rewrite = 0u;
    if (PE_parse_boot_argn("sw-pac-rewrite", &rewrite, sizeof(rewrite)) && rewrite != 0u) {
        __atomic_store_n(&gPatcherEnabled, 1u, __ATOMIC_RELEASE);
    }
    uint32_t standalone = 0u;
    PE_parse_boot_argn("sw-pac-standalone", &standalone, sizeof(standalone));
    __atomic_store_n(&gStandaloneEnabled, standalone, __ATOMIC_RELEASE);
    uint32_t batch = 0u;
    PE_parse_boot_argn("sw-pac-batch", &batch, sizeof(batch));
    __atomic_store_n(&gBatchEnabled, batch ? 1u : 0u, __ATOMIC_RELEASE);
    uint32_t csRelax = 0u;
    PE_parse_boot_argn("sw-pac-cs-relax", &csRelax, sizeof(csRelax));
    __atomic_store_n(&gCsRelaxEnabled, csRelax ? 1u : 0u, __ATOMIC_RELEASE);
    mirrorStatsToTelemetry();
    formatRow();
    __atomic_store_n(&gPatcherReady, 1u, __ATOMIC_RELEASE);
}

extern "C" int pipa_swpac_atomic_read_el0_insn(uint64_t va, uint32_t *out_insn) {
#if defined(__aarch64__)
    if (!out_insn || (va & 3ULL) != 0ULL) return -1;
    uint64_t daif = 0ULL;
    uint64_t par  = 1ULL;
    __asm__ volatile("mrs %[daif], daif\n\tmsr daifset, #3"
                     : [daif] "=r"(daif) :: "memory");
    __asm__ volatile("at s1e0r, %[va]\n\tisb\n\tmrs %[par], par_el1"
                     : [par] "=&r"(par) : [va] "r"(va) : "memory");
    __asm__ volatile("msr daif, %[daif]" :: [daif] "r"(daif) : "memory");
    if ((par & SWPAC_PAR_FAULT_BIT) != 0ULL ||
        (((par >> SWPAC_PAR_ATTR_SHIFT) & 0xffu) & SWPAC_PAR_ATTR_NORMAL_MASK) == 0u) {
        return -1;
    }
    uint64_t pa = 0ULL;
    if (swpac_par_to_pa(par, va, 0ULL, 0ULL, &pa) != SWPAC_PATCH_OK) return -1;
    bool inDram = false;
    if (&pmap_valid_page != nullptr) {
        inDram = (pmap_valid_page(static_cast<uint32_t>(pa >> 12)) != 0);
    } else if (&vm_first_phys != nullptr && &vm_last_phys != nullptr && vm_last_phys > vm_first_phys) {
        inDram = (pa >= vm_first_phys && (pa + 4ULL) <= vm_last_phys);
    } else if (gPhysSize != 0ULL) {
        inDram = (pa >= gPhysBase && (pa + 4ULL) <= gPhysBase + gPhysSize);
    }
    if (!inDram) return -1;
    uintptr_t kv = phystokv(pa);
    if (!kv) return -1;
    *out_insn = __atomic_load_n(reinterpret_cast<const volatile uint32_t *>(kv), __ATOMIC_ACQUIRE);
    return 0;
#else
    (void)va;
    (void)out_insn;
    return -1;
#endif
}

extern "C" int pipa_swpac_patcher_is_enabled(void) {
    if (__atomic_load_n(&gPatcherReady, __ATOMIC_ACQUIRE) == 0u) {
        pipa_swpac_patcher_init();
    }
    return __atomic_load_n(&gPatcherEnabled, __ATOMIC_ACQUIRE) ? 1 : 0;
}

extern "C" int pipa_swpac_try_patch(uint64_t va, uint32_t orig_insn,
                                    int is_el1, int canonical_mode) {
    if (__atomic_load_n(&gPatcherReady, __ATOMIC_ACQUIRE) == 0u) {
        pipa_swpac_patcher_init();
        if (__atomic_load_n(&gPatcherReady, __ATOMIC_ACQUIRE) == 0u) {
            return SWPAC_PATCH_ERR_DISABLED;
        }
    }
    int enabled = __atomic_load_n(&gPatcherEnabled, __ATOMIC_ACQUIRE) ? 1 : 0;
    if (!enabled) return SWPAC_PATCH_ERR_DISABLED;

    // Defer EL0 in-place patching until after early boot cc_fips_test (pid 10)
    // has verified libcorecrypto.dylib's unmodified __TEXT FIPS HMAC in RAM.
    if (!is_el1 && __atomic_load_n(&gFipsPassed, __ATOMIC_ACQUIRE) == 0u) {
        if (proc_selfpid() >= 25) {
            __atomic_store_n(&gFipsPassed, 1u, __ATOMIC_RELEASE);
        } else {
            return SWPAC_PATCH_ERR_DISABLED;
        }
    }

    // Allow EL0 Tier 2 patching on uncompressed dyld_shared_cache [0x180000000, 0x380000000).
    // Keep standalone 64-bit Mach-O executables [0x100000000, 0x180000000) strictly opt-in:
    //   sw-pac-standalone=0       -> disabled (default; avoids launchd/xpcproxy spawn loop in boot_id=1b7f472b)
    //   sw-pac-standalone=1       -> allow all PIDs >= 25 (legacy opt-in)
    //   sw-pac-standalone=<N>=2+  -> per-trap PID floor (e.g. 160 skips launchd/xpcproxy/amfid while patching WindowServer+)
    uint32_t standaloneCfg = __atomic_load_n(&gStandaloneEnabled, __ATOMIC_ACQUIRE);
    int allowStandalone = 0;
    if (!is_el1 && va >= SWPAC_EL0_STANDALONE_MIN && va < SWPAC_EL0_SHARED_CACHE_MIN) {
        if (standaloneCfg == 1u) {
            allowStandalone = 1;
        } else if (standaloneCfg == 0u) {
            // Default safe mode: allow ONLY verified long-lived UI/compositor processes (WindowServer,
            // Dock, Finder, ControlCenter, Safari, etc.); strictly excludes launchd/xpcproxy/amfid.
            if (isSafeStandaloneUiProcess()) {
                allowStandalone = 1;
            }
        } else if (standaloneCfg < 999999u && proc_selfpid() >= static_cast<int>(standaloneCfg)) {
            allowStandalone = 1;
        }
    }
    if (!is_el1 && !swpac_patcher_el0_va_allowed(va, allowStandalone)) {
        if (va >= SWPAC_EL0_STANDALONE_MIN && va < SWPAC_EL0_SHARED_CACHE_MIN) {
            noteBlockedVaLo();
        }
        return SWPAC_PATCH_ERR_DISABLED;
    }

    const swpac_patcher_ops_t ops = {
        xnuVaToPa,
        xnuPaToAlias,
        xnuCasU32,
        xnuSyncIcache,
        nullptr
    };

    swpac_patcher_stats_t delta = {};
    // Keep single-instruction trap-once patching by default. Keep page-batch scanning strictly
    // opt-in via sw-pac-batch=1 because linear page scanning can rewrite embedded literal pool
    // words and broke launchd/xpcproxy (exit status 0x1 loop in LOG.BIN v28).
    int allowBatch = (!is_el1 && __atomic_load_n(&gBatchEnabled, __ATOMIC_ACQUIRE) != 0u) ? 1 : 0;
    int rc = allowBatch
        ? swpac_patcher_apply_page_batch(enabled, va, orig_insn, 0, canonical_mode, &ops, &delta)
        : swpac_patcher_apply(enabled, va, orig_insn, is_el1, canonical_mode, &ops, &delta);

    // Accumulate lock-free atomic counters so concurrent EL0/EL1 traps on SMP never lose counts.
    if (delta.patched_total) {
        __atomic_fetch_add(&gStats.patched_total, delta.patched_total, __ATOMIC_RELAXED);
        if (allowStandalone) {
            __atomic_fetch_add(&gStandalonePatched, delta.patched_total, __ATOMIC_RELAXED);
        }
    }
    if (delta.patched_el0)     __atomic_fetch_add(&gStats.patched_el0,     delta.patched_el0,     __ATOMIC_RELAXED);
    if (delta.patched_el1)     __atomic_fetch_add(&gStats.patched_el1,     delta.patched_el1,     __ATOMIC_RELAXED);
    if (delta.already_patched) __atomic_fetch_add(&gStats.already_patched, delta.already_patched, __ATOMIC_RELAXED);
    if (delta.refused_mode)    __atomic_fetch_add(&gStats.refused_mode,    delta.refused_mode,    __ATOMIC_RELAXED);
    if (delta.refused_opcode)  __atomic_fetch_add(&gStats.refused_opcode,  delta.refused_opcode,  __ATOMIC_RELAXED);
    if (delta.refused_range)   __atomic_fetch_add(&gStats.refused_range,   delta.refused_range,   __ATOMIC_RELAXED);
    if (delta.refused_cas)     __atomic_fetch_add(&gStats.refused_cas,     delta.refused_cas,     __ATOMIC_RELAXED);
    if (delta.refused_fault)   __atomic_fetch_add(&gStats.refused_fault,   delta.refused_fault,   __ATOMIC_RELAXED);
    if (delta.patched_ret)     __atomic_fetch_add(&gStats.patched_ret,     delta.patched_ret,     __ATOMIC_RELAXED);
    if (delta.patched_br)      __atomic_fetch_add(&gStats.patched_br,      delta.patched_br,      __ATOMIC_RELAXED);
    if (delta.patched_blr)     __atomic_fetch_add(&gStats.patched_blr,     delta.patched_blr,     __ATOMIC_RELAXED);
    if (delta.patched_nop)     __atomic_fetch_add(&gStats.patched_nop,     delta.patched_nop,     __ATOMIC_RELAXED);
    if (delta.patched_ldraa)   __atomic_fetch_add(&gStats.patched_ldraa,   delta.patched_ldraa,   __ATOMIC_RELAXED);
    if (delta.patched_ldapr)   __atomic_fetch_add(&gStats.patched_ldapr,   delta.patched_ldapr,   __ATOMIC_RELAXED);
    if (delta.patched_pstate)  __atomic_fetch_add(&gStats.patched_pstate,  delta.patched_pstate,  __ATOMIC_RELAXED);
    if (delta.patched_batch)   __atomic_fetch_add(&gStats.patched_batch,   delta.patched_batch,   __ATOMIC_RELAXED);

    uint32_t patched_total = __atomic_load_n(&gStats.patched_total, __ATOMIC_RELAXED);
    if (rc == SWPAC_PATCH_OK && (patched_total <= 16u || (patched_total & 0x3ffu) == 0u)) {
        mirrorStatsToTelemetry();
        formatRow();
    } else if (delta.patched_total || delta.refused_mode || delta.refused_opcode ||
               delta.refused_range || delta.refused_cas || delta.refused_fault) {
        mirrorStatsToTelemetry();
    }
    return rc;
}
