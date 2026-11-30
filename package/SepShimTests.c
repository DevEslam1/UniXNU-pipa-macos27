// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host C11 unit tests for the Xiaomi Pad 6 (pipa) userland SEP / AppleKeyStore shim
// (userland-shims/sep/pipa_sep_shim.h & userland-shims/sep/pipa_sep_shim.c).
// Build & run: cc -std=c11 -O2 -Wall -Wextra -Werror -Ipackage package/SepShimTests.c -o /tmp/SepShimTests && /tmp/SepShimTests
#include "../userland-shims/sep/pipa_sep_shim.c"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

int main(void) {
    struct pipa_sep_ctx ctx;
    struct pipa_aks_call call;

    // 1. Default initialization matches MobileKeyBag no-passcode state (sls=3, ss=0x6).
    pipa_sep_init(&ctx, PIPA_AKS_LOCK_DISABLED_NO_PASSCODE);
    uint32_t flags = 0u;
    CHECK(pipa_mkb_get_lock_state(&ctx, &flags) == PIPA_AKS_OK);
    CHECK(flags == PIPA_AKS_DEFAULT_STATE_FLAGS && flags == 0x6u);

    // 2. Open check, system handle, generation, prewarm, and assertions.
    memset(&call, 0, sizeof call);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_OPEN_CHECK, &call) == PIPA_AKS_OK);
    CHECK(ctx.opens == 1u);

    uint64_t scalar_out = 99ULL;
    memset(&call, 0, sizeof call);
    call.scalar_out = &scalar_out;
    call.scalar_out_count = 1u;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GET_SYSTEM, &call) == PIPA_AKS_OK && scalar_out == 0ULL);

    scalar_out = 99ULL;
    call.scalar_out_count = 1u;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GENERATION, &call) == PIPA_AKS_OK && scalar_out == 0ULL);

    memset(&call, 0, sizeof call);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_PREWARM, &call) == PIPA_AKS_OK);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_ASSERT_HOLD, &call) == PIPA_AKS_OK && ctx.assert_count == 1u);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_ASSERT_PROMOTE, &call) == PIPA_AKS_OK);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_ASSERT_DROP, &call) == PIPA_AKS_OK && ctx.assert_count == 0u);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_ASSERT_CONSUME, &call) == PIPA_AKS_OK && ctx.assert_count == 0u);

    // 3. First-unlock notification state latch (0x66 / 0x67).
    memset(&call, 0, sizeof call);
    call.scalar_out = &scalar_out;
    call.scalar_out_count = 1u;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_NOTIFY_STATE_IS_SET, &call) == PIPA_AKS_OK && scalar_out == 0ULL);
    memset(&call, 0, sizeof call);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_NOTIFY_STATE_SET, &call) == PIPA_AKS_OK);
    call.scalar_out = &scalar_out;
    call.scalar_out_count = 1u;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_NOTIFY_STATE_IS_SET, &call) == PIPA_AKS_OK && scalar_out == 1ULL);

    // 4. DER device state (0x11 & 0x23) and configuration (0x1f) round-trip parsing.
    uint8_t der[PIPA_AKS_DER_MAX_BYTES];
    uint8_t val = 0xffu;
    memset(&call, 0, sizeof call);
    call.struct_out = der;
    call.struct_out_size = sizeof der;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GET_DEVICE_STATE, &call) == PIPA_AKS_OK);
    CHECK(call.struct_out_size > 20u && der[0] == 0x31u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sb", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sr", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "ss", &val) == 0 && val == 0x6u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sls", &val) == 0 && val == 3u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sfa", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sgpe", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "srcd", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "nonexistent", &val) < 0);

    // Extended state (0x23) returns the same DER payload; tiny buffer returns NO_SPACE.
    uint8_t small[8];
    memset(&call, 0, sizeof call);
    call.struct_out = small;
    call.struct_out_size = sizeof small;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GET_EXTENDED_STATE, &call) == PIPA_AKS_ERR_NO_SPACE);

    memset(&call, 0, sizeof call);
    call.struct_out = der;
    call.struct_out_size = sizeof der;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GET_CONFIGURATION, &call) == PIPA_AKS_OK);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "bd", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "gp", &val) == 0 && val == 0u);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "mua", &val) == 0 && val == 10u);

    // 5. Bag UUID (0x17).
    uint8_t uuid[PIPA_AKS_UUID_BYTES];
    memset(&call, 0, sizeof call);
    call.struct_out = uuid;
    call.struct_out_size = sizeof uuid;
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_GET_BAG_UUID, &call) == PIPA_AKS_OK);
    CHECK(call.struct_out_size == PIPA_AKS_UUID_BYTES && memcmp(uuid, "pipa-sm8250-aks", 15u) == 0);

    // 6. Key wrap / unwrap round-trip across protection classes AK/CK/DK/AKU/CKU/DKU.
    static const uint8_t key32[32] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
        0xaa, 0x55, 0xcc, 0x33, 0xf0, 0x0f, 0x12, 0x34,
        0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0, 0x13, 0x57,
    };
    uint8_t wrapped[PIPA_AKS_WRAP_MAX_BYTES];
    uint8_t unwrapped[PIPA_AKS_MAX_KEY_BYTES];
    for (uint8_t cls = PIPA_AKS_CLASS_AK; cls <= PIPA_AKS_CLASS_DKU; ++cls) {
        size_t wlen = sizeof wrapped;
        size_t ulen = sizeof unwrapped;
        CHECK(pipa_aks_wrap_key(&ctx, 0u, cls, key32, sizeof key32, wrapped, &wlen) == PIPA_AKS_OK);
        CHECK(wlen == sizeof key32 + PIPA_AKS_WRAP_OVERHEAD);
        CHECK(memcmp(wrapped + PIPA_AKS_WRAP_OVERHEAD, key32, sizeof key32) != 0);
        CHECK(pipa_aks_unwrap_key(&ctx, 0u, cls, wrapped, wlen, unwrapped, &ulen) == PIPA_AKS_OK);
        CHECK(ulen == sizeof key32 && memcmp(unwrapped, key32, sizeof key32) == 0);
    }

    // 7. Passcode-only class (AKPU=12) refused when no passcode is configured.
    size_t wlen = sizeof wrapped;
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_AKPU, key32, sizeof key32, wrapped, &wlen) == PIPA_AKS_ERR_NOT_PERMITTED);

    // Cross-class unwrap must be rejected; corrupted magic / length must be rejected.
    wlen = sizeof wrapped;
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_CK, key32, sizeof key32, wrapped, &wlen) == PIPA_AKS_OK);
    size_t ulen = sizeof unwrapped;
    CHECK(pipa_aks_unwrap_key(&ctx, 0u, PIPA_AKS_CLASS_DK, wrapped, wlen, unwrapped, &ulen) == PIPA_AKS_ERR_NOT_PERMITTED);
    wrapped[0] ^= 0xffu;
    ulen = sizeof unwrapped;
    CHECK(pipa_aks_unwrap_key(&ctx, 0u, PIPA_AKS_CLASS_CK, wrapped, wlen, unwrapped, &ulen) == PIPA_AKS_ERR_BAD_ARG);
    // Reject empty & oversize (>64B) keys.
    uint8_t bigkey[65];
    memset(bigkey, 0x42, sizeof bigkey);
    wlen = sizeof wrapped;
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_CK, key32, 0u, wrapped, &wlen) == PIPA_AKS_ERR_BAD_ARG);
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_CK, bigkey, sizeof bigkey, wrapped, &wlen) == PIPA_AKS_ERR_BAD_ARG);

    // 8. Passcode-mode lock/unlock state transitions: AK/AKPU blocked while locked, CK/DK remain accessible after first unlock.
    pipa_sep_set_passcode_mode(&ctx, 1);
    CHECK(pipa_mkb_get_lock_state(&ctx, &flags) == PIPA_AKS_OK && flags == PIPA_AKS_FLAG_UNLOCKED_SINCE_BOOT);
    wlen = sizeof wrapped;
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_AKPU, key32, sizeof key32, wrapped, &wlen) == PIPA_AKS_OK);

    memset(&call, 0, sizeof call);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_LOCK_DEVICE_NOW, &call) == PIPA_AKS_OK);
    CHECK(pipa_mkb_get_lock_state(&ctx, &flags) == PIPA_AKS_OK &&
          flags == (PIPA_AKS_FLAG_LOCKED | PIPA_AKS_FLAG_UNLOCKED_SINCE_BOOT));
    // While locked: AKPU unwrap & AK wrap must fail with LOCKED, while DK wrap succeeds.
    ulen = sizeof unwrapped;
    CHECK(pipa_aks_unwrap_key(&ctx, 0u, PIPA_AKS_CLASS_AKPU, wrapped, wlen, unwrapped, &ulen) == PIPA_AKS_ERR_LOCKED);
    size_t wlen2 = sizeof wrapped;
    uint8_t wrapped_dk[PIPA_AKS_WRAP_MAX_BYTES];
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_AK, key32, sizeof key32, wrapped_dk, &wlen2) == PIPA_AKS_ERR_LOCKED);
    CHECK(pipa_aks_wrap_key(&ctx, 0u, PIPA_AKS_CLASS_DK, key32, sizeof key32, wrapped_dk, &wlen2) == PIPA_AKS_OK);

    // Unlock restores AKPU unwrap.
    memset(&call, 0, sizeof call);
    CHECK(pipa_sep_dispatch(&ctx, PIPA_AKS_SEL_UNLOCK_DEVICE, &call) == PIPA_AKS_OK);
    ulen = sizeof unwrapped;
    CHECK(pipa_aks_unwrap_key(&ctx, 0u, PIPA_AKS_CLASS_AKPU, wrapped, wlen, unwrapped, &ulen) == PIPA_AKS_OK);
    CHECK(ulen == sizeof key32 && memcmp(unwrapped, key32, sizeof key32) == 0);

    // 9. Alignment with package/KeyStoreProbe.cpp sheng-aks-sls=0 override, unsupported selector tracking & telemetry.
    pipa_sep_global_init(PIPA_AKS_LOCK_UNLOCKED);
    struct pipa_sep_ctx *gctx = pipa_sep_global_ctx();
    memset(&call, 0, sizeof call);
    call.struct_out = der;
    call.struct_out_size = sizeof der;
    CHECK(pipa_sep_global_dispatch(PIPA_AKS_SEL_GET_DEVICE_STATE, &call) == PIPA_AKS_OK);
    CHECK(pipa_sep_der_find_uint8(der, call.struct_out_size, "sls", &val) == 0 && val == 0u);
    CHECK(pipa_sep_global_dispatch(0x55u, &call) == PIPA_AKS_ERR_UNSUPPORTED);
    CHECK(gctx->sel_count[0x55u] == 1u && gctx->sel_last_rc[0x55u] == PIPA_AKS_ERR_UNSUPPORTED);

    char tel[160];
    size_t tlen = pipa_sep_format_telemetry(gctx, tel, sizeof tel);
    CHECK(tlen > 0u && strstr(tel, "AKS opens=0 calls=2 sls=0 ss=0x6") != NULL && strstr(tel, "85:1e") != NULL);

    puts("PASS: pipa userland SEP / AppleKeyStore shim (selectors, DER state/config, wrap/unwrap, lock gates, telemetry)");
    return 0;
}
