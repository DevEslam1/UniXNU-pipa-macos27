// SPDX-License-Identifier: BSD-2-Clause-Patent
// Userland SEP / AppleKeyStore shim library & optional Darwin dyld interposer for Xiaomi Pad 6 (pipa, SM8250).
//
// Attribution: Selector numbers and DER response schema are informed by hakios-xnu-kernel
// (https://github.com/oosexgang/hakios-xnu-kernel, NOTICE.md, APSL-2.0: drivers/iokit/MiniAppleKeyStore.cpp),
// aligned with package/KeyStoreProbe.cpp (`sheng-aks=1`, `sheng-aks-sls=<0..7>`).
//
// Build options:
//   - Host object / static lib: cc -std=c11 -O2 -Wall -Wextra -Werror -c userland-shims/sep/pipa_sep_shim.c
//   - Host CLI self-check:      cc -std=c11 -O2 -Wall -Wextra -Werror -DPIPA_SEP_STANDALONE_CLI userland-shims/sep/pipa_sep_shim.c
//   - Darwin arm64e dylib:      xcrun clang -arch arm64e -dynamiclib -DPIPA_SEP_DARWIN_DYLIB
//                                 userland-shims/sep/pipa_sep_shim.c -framework IOKit -framework CoreFoundation
//                                 -o libpipa_sep_shim.dylib
#include "pipa_sep_shim.h"

#include <stdio.h>
#include <stdlib.h>

static struct pipa_sep_ctx g_sep_ctx;
static int g_sep_initialized = 0;

void pipa_sep_global_init(uint8_t lock_state_override) {
    pipa_sep_init(&g_sep_ctx, lock_state_override);
    g_sep_initialized = 1;
}

struct pipa_sep_ctx *pipa_sep_global_ctx(void) {
    if (!g_sep_initialized) {
        uint8_t sls = (uint8_t)PIPA_AKS_LOCK_DISABLED_NO_PASSCODE;
        const char *env = getenv("PIPA_AKS_SLS");
        if (env && env[0] >= '0' && env[0] <= '7' && env[1] == '\0') {
            sls = (uint8_t)(env[0] - '0');
        }
        pipa_sep_global_init(sls);
    }
    return &g_sep_ctx;
}

int pipa_sep_global_dispatch(uint32_t selector, struct pipa_aks_call *call) {
    return pipa_sep_dispatch(pipa_sep_global_ctx(), selector, call);
}

// Formats a single-line telemetry summary matching package/KeyStoreProbe.cpp's boot_progress_ext format:
//   "AKS opens=<n> calls=<n> sls=<n> ss=0x<hex> [sel:cnt[e] ...]"
size_t pipa_sep_format_telemetry(const struct pipa_sep_ctx *ctx, char *out, size_t cap) {
    if (!ctx || !out || cap == 0u) return 0u;
    int n = snprintf(out, cap, "AKS opens=%u calls=%u sls=%u ss=0x%x",
                     ctx->opens, ctx->calls, (unsigned)ctx->lock_state,
                     pipa_sep_compute_state_flags(ctx));
    if (n < 0) {
        out[0] = '\0';
        return 0u;
    }
    size_t used = ((size_t)n < cap) ? (size_t)n : (cap - 1u);
    for (unsigned sel = 0u; sel < PIPA_AKS_TRACKED_SELECTORS; ++sel) {
        if (!ctx->sel_count[sel]) continue;
        char tok[24];
        int tn = snprintf(tok, sizeof tok, " %u:%u%s",
                          sel, ctx->sel_count[sel], ctx->sel_last_rc[sel] ? "e" : "");
        if (tn <= 0 || used + (size_t)tn >= cap) break;
        memcpy(out + used, tok, (size_t)tn + 1u);
        used += (size_t)tn;
    }
    return used;
}

#ifdef PIPA_SEP_DARWIN_DYLIB
// Optional Darwin userland bridge: callers injected via DYLD_INSERT_LIBRARIES can route AppleKeyStore
// IOConnectCallMethod traffic into pipa_sep_global_dispatch() when running without a kernel AppleKeyStore.
#include <IOKit/IOKitLib.h>

int pipa_sep_darwin_call_method(uint32_t selector,
                                const uint64_t *input, uint32_t inputCnt,
                                const void *inputStruct, size_t inputStructCnt,
                                uint64_t *output, uint32_t *outputCnt,
                                void *outputStruct, size_t *outputStructCnt) {
    struct pipa_aks_call call;
    memset(&call, 0, sizeof call);
    call.scalar_in = input;
    call.scalar_in_count = inputCnt;
    call.struct_in = inputStruct;
    call.struct_in_size = inputStructCnt;
    call.scalar_out = output;
    call.scalar_out_count = outputCnt ? *outputCnt : 0u;
    call.struct_out = outputStruct;
    call.struct_out_size = outputStructCnt ? *outputStructCnt : 0u;

    int rc = pipa_sep_global_dispatch(selector, &call);
    if (rc == PIPA_AKS_OK) {
        if (outputCnt) *outputCnt = call.scalar_out_count;
        if (outputStructCnt) *outputStructCnt = call.struct_out_size;
    }
    return rc;
}
#endif // PIPA_SEP_DARWIN_DYLIB

#ifdef PIPA_SEP_STANDALONE_CLI
int main(void) {
    struct pipa_sep_ctx *ctx = pipa_sep_global_ctx();
    uint32_t flags = 0u;
    if (pipa_mkb_get_lock_state(ctx, &flags) != PIPA_AKS_OK) {
        fprintf(stderr, "pipa_sep_shim: get_lock_state failed\n");
        return 1;
    }
    static const uint8_t key[32] = {
        0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87,
        0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f,
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
        0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00,
    };
    uint8_t wrapped[PIPA_AKS_WRAP_MAX_BYTES];
    uint8_t unwrapped[PIPA_AKS_MAX_KEY_BYTES];
    size_t wlen = sizeof wrapped;
    size_t ulen = sizeof unwrapped;
    if (pipa_aks_wrap_key(ctx, 0u, PIPA_AKS_CLASS_CK, key, sizeof key, wrapped, &wlen) != PIPA_AKS_OK ||
        pipa_aks_unwrap_key(ctx, 0u, PIPA_AKS_CLASS_CK, wrapped, wlen, unwrapped, &ulen) != PIPA_AKS_OK ||
        ulen != sizeof key || memcmp(key, unwrapped, sizeof key) != 0) {
        fprintf(stderr, "pipa_sep_shim: wrap/unwrap round-trip failed\n");
        return 1;
    }
    char line[160];
    pipa_sep_format_telemetry(ctx, line, sizeof line);
    printf("pipa_sep_shim: ok flags=0x%x wlen=%zu | %s\n", flags, wlen, line);
    return 0;
}
#endif // PIPA_SEP_STANDALONE_CLI
