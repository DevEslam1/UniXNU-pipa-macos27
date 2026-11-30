// SPDX-License-Identifier: BSD-2-Clause-Patent
// Userland SEP / AppleKeyStore compatibility shim for Xiaomi Pad 6 (pipa, SM8250) on UniXNU.
//
// Clean BSD-2-Clause-Patent implementation informed by Darwin MobileKeyBag / libaks / securityd IOKit ABI
// documented in:
//   - hakios-xnu-kernel (https://github.com/oosexgang/hakios-xnu-kernel, NOTICE.md, APSL-2.0):
//     drivers/iokit/MiniAppleKeyStore.cpp & components/sep/keychain_test.c
//   - package/KeyStoreProbe.cpp (sheng-aks=1, sheng-aks-sls=<0..7>, selector telemetry counters)
//
// SECURITY NOTICE:
//   SM8250 (Xiaomi Pad 6) has no Apple Secure Enclave Processor (SEP). The key-wrap envelope provided here is a
//   deterministic, reversible RFC 3394-sized (+8 byte) software transform intended solely to unblock Darwin
//   securityd / MobileKeyBag / SpringBoard bring-up on ephemeral or development data volumes. It provides NO
//   cryptographic secrecy on persistent storage.
#ifndef PIPA_SEP_SHIM_H
#define PIPA_SEP_SHIM_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================================================================
// 1. Darwin AppleKeyStore External Method Selectors (MobileKeyBag.framework / libaks ABI)
// ============================================================================================================================
enum pipa_aks_selector {
    PIPA_AKS_SEL_OPEN_CHECK          = 0x00u,
    PIPA_AKS_SEL_GET_LOCK_STATE      = 0x07u, // in: handle; out: scalar[0] = state flags
    PIPA_AKS_SEL_LOCK_DEVICE         = 0x08u,
    PIPA_AKS_SEL_UNLOCK_DEVICE       = 0x09u,
    PIPA_AKS_SEL_WRAP_KEY            = 0x0au, // in: scalar[handle, class], struct[key]; out: scalar[class], struct[8+len]
    PIPA_AKS_SEL_UNWRAP_KEY          = 0x0bu, // in: scalar[handle, class], struct[8+len]; out: struct[key]
    PIPA_AKS_SEL_UNLOCK_BAG          = 0x0cu,
    PIPA_AKS_SEL_GET_SYSTEM          = 0x0eu, // out: scalar[0] = system keybag handle (0)
    PIPA_AKS_SEL_GET_DEVICE_STATE    = 0x11u, // in: handle; out: DER SET { SEQUENCE { UTF8String, INTEGER } ... }
    PIPA_AKS_SEL_GET_BAG_UUID        = 0x17u, // out: 16-byte system bag UUID
    PIPA_AKS_SEL_ASSERT_HOLD         = 0x1au,
    PIPA_AKS_SEL_ASSERT_DROP         = 0x1bu,
    PIPA_AKS_SEL_GET_CONFIGURATION   = 0x1fu, // in: handle; out: DER SET { bd, gp, mua }
    PIPA_AKS_SEL_LOCK_DEVICE_NOW     = 0x20u,
    PIPA_AKS_SEL_GET_EXTENDED_STATE  = 0x23u, // same DER layout as GET_DEVICE_STATE
    PIPA_AKS_SEL_GENERATION          = 0x28u, // out: scalar[0] = generation
    PIPA_AKS_SEL_ASSERT_PROMOTE      = 0x64u,
    PIPA_AKS_SEL_ASSERT_CONSUME      = 0x65u,
    PIPA_AKS_SEL_NOTIFY_STATE_SET    = 0x66u, // records that first-unlock notification was posted
    PIPA_AKS_SEL_NOTIFY_STATE_IS_SET = 0x67u, // out: scalar[0] = 0/1
    PIPA_AKS_SEL_PREWARM             = 0x73u,
};

// Protection classes matching Security's SecKeybagSupport.h / libaks numbering.
enum pipa_aks_key_class {
    PIPA_AKS_CLASS_AK   = 6u,  // kSecAttrAccessibleWhenUnlocked
    PIPA_AKS_CLASS_CK   = 7u,  // kSecAttrAccessibleAfterFirstUnlock
    PIPA_AKS_CLASS_DK   = 8u,  // kSecAttrAccessibleAlways
    PIPA_AKS_CLASS_AKU  = 9u,  // kSecAttrAccessibleWhenUnlockedThisDeviceOnly
    PIPA_AKS_CLASS_CKU  = 10u, // kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
    PIPA_AKS_CLASS_DKU  = 11u, // kSecAttrAccessibleAlwaysThisDeviceOnly
    PIPA_AKS_CLASS_AKPU = 12u, // kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly (refused when no passcode)
};

// Device lock states (matching MobileKeyBag & package/KeyStoreProbe.cpp sheng-aks-sls=<0..7>).
enum pipa_aks_lock_state {
    PIPA_AKS_LOCK_UNLOCKED             = 0u,
    PIPA_AKS_LOCK_LOCKED               = 1u,
    PIPA_AKS_LOCK_LOCKING              = 2u,
    PIPA_AKS_LOCK_DISABLED_NO_PASSCODE = 3u,
};

// State flags returned by kAKSGetLockState and DER "ss".
#define PIPA_AKS_FLAG_LOCKED              (1u << 0)
#define PIPA_AKS_FLAG_NO_PASSCODE         (1u << 1)
#define PIPA_AKS_FLAG_UNLOCKED_SINCE_BOOT (1u << 2)
#define PIPA_AKS_DEFAULT_STATE_FLAGS      (PIPA_AKS_FLAG_NO_PASSCODE | PIPA_AKS_FLAG_UNLOCKED_SINCE_BOOT) // 0x6

// Standard IOKit-compatible IOReturn values used by AppleKeyStoreUserClient.
#define PIPA_AKS_OK                0
#define PIPA_AKS_ERR_BAD_ARG       (-536870206) // kIOReturnBadArgument  (0xe00002c2)
#define PIPA_AKS_ERR_NO_SPACE      (-536870181) // kIOReturnNoSpace      (0xe00002db)
#define PIPA_AKS_ERR_NOT_PERMITTED (-536870174) // kIOReturnNotPermitted (0xe00002e2)
#define PIPA_AKS_ERR_UNSUPPORTED   (-536870201) // kIOReturnUnsupported  (0xe00002c7)
#define PIPA_AKS_ERR_LOCKED        (-536870171) // kIOReturnNotPrivileged/locked gate (0xe00002e5)

#define PIPA_AKS_MAX_KEY_BYTES     64u
#define PIPA_AKS_WRAP_OVERHEAD     8u
#define PIPA_AKS_WRAP_MAX_BYTES    (PIPA_AKS_MAX_KEY_BYTES + PIPA_AKS_WRAP_OVERHEAD)
#define PIPA_AKS_UUID_BYTES        16u
#define PIPA_AKS_DER_MAX_BYTES     128u
#define PIPA_AKS_TRACKED_SELECTORS 128u
#define PIPA_AKS_DEFAULT_MUA       10u

// ============================================================================================================================
// 2. Context & Portable External Method Arguments
// ============================================================================================================================
struct pipa_sep_ctx {
    uint8_t lock_state;          // pipa_aks_lock_state (default 3 = disabled / no passcode, or 0 via sheng-aks-sls=0)
    uint8_t passcode_set;        // 0 = no passcode (default), 1 = passcode configured (enables lock/unlock & AKPU)
    uint8_t unlocked_since_boot; // 1 once unlocked since boot (default 1 when no passcode)
    uint8_t notify_state_set;    // toggled by PIPA_AKS_SEL_NOTIFY_STATE_SET (0x66)
    uint8_t failed_attempts;
    uint8_t backoff_delay;
    uint8_t grace_period;
    uint8_t max_unlock_attempts; // default 10 ("mua")
    uint32_t assert_count;
    uint32_t generation;
    uint8_t bag_uuid[PIPA_AKS_UUID_BYTES];
    uint32_t opens;
    uint32_t calls;
    uint32_t sel_count[PIPA_AKS_TRACKED_SELECTORS];
    int32_t sel_last_rc[PIPA_AKS_TRACKED_SELECTORS];
};

struct pipa_aks_call {
    const uint64_t *scalar_in;
    uint32_t scalar_in_count;
    uint64_t *scalar_out;
    uint32_t scalar_out_count;
    const void *struct_in;
    size_t struct_in_size;
    void *struct_out;
    size_t struct_out_size;
};

// Volatile wipe so stack key buffers are cleared before returning.
static inline void pipa_sep_zero_bytes(void *buf, size_t len) {
    volatile uint8_t *p = (volatile uint8_t *)buf;
    for (size_t i = 0; i < len; ++i) p[i] = 0u;
}

static inline uint32_t pipa_sep_compute_state_flags(const struct pipa_sep_ctx *ctx) {
    if (!ctx) return 0u;
    uint32_t flags = 0u;
    if (!ctx->passcode_set) {
        flags |= PIPA_AKS_FLAG_NO_PASSCODE;
    } else if (ctx->lock_state == PIPA_AKS_LOCK_LOCKED || ctx->lock_state == PIPA_AKS_LOCK_LOCKING) {
        flags |= PIPA_AKS_FLAG_LOCKED;
    }
    if (ctx->unlocked_since_boot) flags |= PIPA_AKS_FLAG_UNLOCKED_SINCE_BOOT;
    return flags;
}

// Initialize a pipa SEP/KeyStore shim context. Pass lock_state_override=3 (MobileKeyBag no-passcode) or 0 (sheng-aks-sls=0).
static inline void pipa_sep_init(struct pipa_sep_ctx *ctx, uint8_t lock_state_override) {
    static const uint8_t kPipaBagUuid[PIPA_AKS_UUID_BYTES] = {
        'p', 'i', 'p', 'a', '-', 's', 'm', '8', '2', '5', '0', '-', 'a', 'k', 's', 0x01u
    };
    if (!ctx) return;
    memset(ctx, 0, sizeof *ctx);
    ctx->lock_state = (lock_state_override <= 7u) ? lock_state_override : (uint8_t)PIPA_AKS_LOCK_DISABLED_NO_PASSCODE;
    ctx->passcode_set = 0u;
    ctx->unlocked_since_boot = 1u;
    ctx->max_unlock_attempts = PIPA_AKS_DEFAULT_MUA;
    memcpy(ctx->bag_uuid, kPipaBagUuid, sizeof kPipaBagUuid);
}

// Enable or disable simulated passcode mode for testing locked/unlocked state transitions and class AKPU.
static inline void pipa_sep_set_passcode_mode(struct pipa_sep_ctx *ctx, int enabled) {
    if (!ctx) return;
    ctx->passcode_set = enabled ? 1u : 0u;
    ctx->lock_state = enabled ? (uint8_t)PIPA_AKS_LOCK_UNLOCKED : (uint8_t)PIPA_AKS_LOCK_DISABLED_NO_PASSCODE;
    ctx->unlocked_since_boot = 1u;
}

// ============================================================================================================================
// 3. Minimal ASN.1 DER Codec for AppleKeyStore State & Configuration Replies
// ============================================================================================================================
// Encodes SET (0x31) of SEQUENCE (0x30) { UTF8String (0x0c) key, INTEGER (0x02) value } for non-negative values < 128.
static inline size_t pipa_sep_der_put_u7(uint8_t *buf, size_t cap, size_t pos, const char *key, uint8_t value) {
    if (!buf || !key || value >= 128u) return 0u;
    size_t klen = strlen(key);
    if (klen == 0u || klen > 32u) return 0u;
    size_t need = 2u + 2u + klen + 3u;
    if (pos + need > cap) return 0u;
    buf[pos++] = 0x30u; // SEQUENCE
    buf[pos++] = (uint8_t)(klen + 5u);
    buf[pos++] = 0x0cu; // UTF8String
    buf[pos++] = (uint8_t)klen;
    memcpy(buf + pos, key, klen);
    pos += klen;
    buf[pos++] = 0x02u; // INTEGER
    buf[pos++] = 0x01u;
    buf[pos++] = value;
    return pos;
}

static inline size_t pipa_sep_der_encode_device_state(const struct pipa_sep_ctx *ctx, uint8_t *buf, size_t cap) {
    if (!ctx || !buf || cap < 96u) return 0u;
    uint8_t ss = (uint8_t)(pipa_sep_compute_state_flags(ctx) & 0x7fu);
    uint8_t sls = (uint8_t)(ctx->lock_state & 0x7fu);
    uint8_t sas = (ctx->assert_count > 0u) ? 1u : 0u;
    uint8_t sfa = (ctx->failed_attempts < 128u) ? ctx->failed_attempts : 127u;
    uint8_t sgs = (uint8_t)(ctx->generation & 0x7fu);
    size_t pos = 2u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sb", ctx->backoff_delay & 0x7fu);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sr", 0u);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "ss", ss);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sas", sas);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sfa", sfa);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sgs", sgs);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sls", sls);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "sgpe", ctx->grace_period ? 1u : 0u);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "srcd", 0u);
    if (!pos || pos - 2u >= 128u) return 0u;
    buf[0] = 0x31u; // SET
    buf[1] = (uint8_t)(pos - 2u);
    return pos;
}

static inline size_t pipa_sep_der_encode_config(const struct pipa_sep_ctx *ctx, uint8_t *buf, size_t cap) {
    if (!ctx || !buf || cap < 40u) return 0u;
    size_t pos = 2u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "bd", ctx->backoff_delay & 0x7fu);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "gp", ctx->grace_period & 0x7fu);
    if (!pos) return 0u;
    pos = pipa_sep_der_put_u7(buf, cap, pos, "mua", ctx->max_unlock_attempts & 0x7fu);
    if (!pos || pos - 2u >= 128u) return 0u;
    buf[0] = 0x31u; // SET
    buf[1] = (uint8_t)(pos - 2u);
    return pos;
}

// Parse a DER SET produced by pipa_sep_der_encode_* and fetch the integer value for `key`.
// Returns 0 on match, -1 if not found or malformed DER.
static inline int pipa_sep_der_find_uint8(const uint8_t *buf, size_t len, const char *key, uint8_t *val_out) {
    if (!buf || !key || !val_out || len < 2u || buf[0] != 0x31u) return -1;
    size_t set_len = buf[1];
    if (2u + set_len != len) return -1;
    size_t klen = strlen(key);
    size_t pos = 2u;
    while (pos < len) {
        if (pos + 2u > len || buf[pos] != 0x30u) return -1;
        size_t seq_len = buf[pos + 1u];
        size_t seq_end = pos + 2u + seq_len;
        if (seq_end > len || seq_len < 5u) return -1;
        size_t p = pos + 2u;
        if (buf[p] != 0x0cu) return -1;
        size_t slen = buf[p + 1u];
        if (p + 2u + slen + 3u != seq_end) return -1;
        size_t ip = p + 2u + slen;
        if (buf[ip] != 0x02u || buf[ip + 1u] != 0x01u) return -1;
        if (slen == klen && memcmp(buf + p + 2u, key, klen) == 0) {
            *val_out = buf[ip + 2u];
            return 0;
        }
        pos = seq_end;
    }
    return -1;
}

// ============================================================================================================================
// 4. Protection-Class Access Gate & RFC 3394-Sized (+8 B) Software Key Wrap/Unwrap
// ============================================================================================================================
static inline int pipa_sep_class_valid(uint8_t key_class) {
    return key_class >= PIPA_AKS_CLASS_AK && key_class <= PIPA_AKS_CLASS_AKPU;
}

// Evaluate whether a key of `key_class` may be wrapped/unwrapped in the current lock & passcode state.
static inline int pipa_sep_class_allowed(const struct pipa_sep_ctx *ctx, uint8_t key_class, int is_unwrap) {
    if (!ctx || !pipa_sep_class_valid(key_class)) return PIPA_AKS_ERR_BAD_ARG;
    if (key_class == PIPA_AKS_CLASS_AKPU && !ctx->passcode_set) {
        return PIPA_AKS_ERR_NOT_PERMITTED; // passcode-only class refused without passcode
    }
    int locked = (ctx->passcode_set &&
                  (ctx->lock_state == PIPA_AKS_LOCK_LOCKED || ctx->lock_state == PIPA_AKS_LOCK_LOCKING));
    if (locked) {
        // Class A (AK/AKU/AKPU) requires device unlocked for both wrap and unwrap.
        if (key_class == PIPA_AKS_CLASS_AK || key_class == PIPA_AKS_CLASS_AKU || key_class == PIPA_AKS_CLASS_AKPU) {
            return PIPA_AKS_ERR_LOCKED;
        }
        // Class C (CK/CKU) requires unlocked-since-boot.
        if ((key_class == PIPA_AKS_CLASS_CK || key_class == PIPA_AKS_CLASS_CKU) && !ctx->unlocked_since_boot) {
            return PIPA_AKS_ERR_LOCKED;
        }
        (void)is_unwrap;
    }
    return PIPA_AKS_OK;
}

// Reversible software mask mixing class + byte position (non-cryptographic; see security notice at top of file).
static inline void pipa_sep_wrap_mix(uint8_t *bytes, size_t len, uint8_t key_class) {
    for (size_t i = 0; i < len; ++i) {
        bytes[i] ^= (uint8_t)(0x5au + (uint8_t)(37u * i) + (uint8_t)(key_class * 13u));
    }
}

static inline int pipa_sep_copy_out(struct pipa_aks_call *call, const uint8_t *src, size_t len) {
    if (!call || !call->struct_out || call->struct_out_size < len) return PIPA_AKS_ERR_NO_SPACE;
    memcpy(call->struct_out, src, len);
    call->struct_out_size = len;
    return PIPA_AKS_OK;
}

// ============================================================================================================================
// 5. AppleKeyStore External-Method Dispatcher & High-Level Convenience Helpers
// ============================================================================================================================
static inline int pipa_sep_dispatch_inner(struct pipa_sep_ctx *ctx, uint32_t selector, struct pipa_aks_call *call) {
    static const uint8_t kWrapMagic[4] = { 'P', 'K', 'S', 'W' };
    uint8_t der[PIPA_AKS_DER_MAX_BYTES];

    if (!ctx || !call) return PIPA_AKS_ERR_BAD_ARG;

    switch (selector) {
    case PIPA_AKS_SEL_OPEN_CHECK:
        ctx->opens++;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_LOCK_DEVICE:
    case PIPA_AKS_SEL_LOCK_DEVICE_NOW:
        if (ctx->passcode_set) ctx->lock_state = (uint8_t)PIPA_AKS_LOCK_LOCKED;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_UNLOCK_DEVICE:
    case PIPA_AKS_SEL_UNLOCK_BAG:
        if (ctx->passcode_set) ctx->lock_state = (uint8_t)PIPA_AKS_LOCK_UNLOCKED;
        ctx->unlocked_since_boot = 1u;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_ASSERT_HOLD:
        ctx->assert_count++;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_ASSERT_DROP:
    case PIPA_AKS_SEL_ASSERT_CONSUME:
        if (ctx->assert_count > 0u) ctx->assert_count--;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_ASSERT_PROMOTE:
    case PIPA_AKS_SEL_PREWARM:
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_GET_LOCK_STATE:
        if (!call->scalar_out || call->scalar_out_count < 1u) return PIPA_AKS_ERR_BAD_ARG;
        call->scalar_out[0] = (uint64_t)pipa_sep_compute_state_flags(ctx);
        call->scalar_out_count = 1u;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_GET_SYSTEM:
        if (call->scalar_out && call->scalar_out_count >= 1u) {
            call->scalar_out[0] = 0ULL;
            call->scalar_out_count = 1u;
        }
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_GENERATION:
        if (call->scalar_out && call->scalar_out_count >= 1u) {
            call->scalar_out[0] = (uint64_t)ctx->generation;
            call->scalar_out_count = 1u;
        }
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_GET_DEVICE_STATE:
    case PIPA_AKS_SEL_GET_EXTENDED_STATE: {
        size_t n = pipa_sep_der_encode_device_state(ctx, der, sizeof der);
        if (!n) return PIPA_AKS_ERR_NO_SPACE;
        return pipa_sep_copy_out(call, der, n);
    }

    case PIPA_AKS_SEL_GET_CONFIGURATION: {
        size_t n = pipa_sep_der_encode_config(ctx, der, sizeof der);
        if (!n) return PIPA_AKS_ERR_NO_SPACE;
        return pipa_sep_copy_out(call, der, n);
    }

    case PIPA_AKS_SEL_GET_BAG_UUID:
        return pipa_sep_copy_out(call, ctx->bag_uuid, PIPA_AKS_UUID_BYTES);

    case PIPA_AKS_SEL_NOTIFY_STATE_SET:
        ctx->notify_state_set = 1u;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_NOTIFY_STATE_IS_SET:
        if (!call->scalar_out || call->scalar_out_count < 1u) return PIPA_AKS_ERR_BAD_ARG;
        call->scalar_out[0] = ctx->notify_state_set ? 1ULL : 0ULL;
        call->scalar_out_count = 1u;
        return PIPA_AKS_OK;

    case PIPA_AKS_SEL_WRAP_KEY: {
        uint8_t wrapped[PIPA_AKS_WRAP_MAX_BYTES];
        size_t klen = call->struct_in_size;
        if (!call->struct_in || klen == 0u || klen > PIPA_AKS_MAX_KEY_BYTES ||
            !call->scalar_in || call->scalar_in_count < 2u) {
            return PIPA_AKS_ERR_BAD_ARG;
        }
        uint8_t kclass = (uint8_t)(call->scalar_in[1] & 0xffu);
        int gate = pipa_sep_class_allowed(ctx, kclass, 0);
        if (gate != PIPA_AKS_OK) return gate;

        memcpy(wrapped, kWrapMagic, sizeof kWrapMagic);
        wrapped[4] = kclass;
        wrapped[5] = (uint8_t)klen;
        wrapped[6] = 0u;
        wrapped[7] = 0u;
        memcpy(wrapped + PIPA_AKS_WRAP_OVERHEAD, call->struct_in, klen);
        pipa_sep_wrap_mix(wrapped + PIPA_AKS_WRAP_OVERHEAD, klen, kclass);

        if (call->scalar_out && call->scalar_out_count >= 1u) {
            call->scalar_out[0] = (uint64_t)kclass;
            call->scalar_out_count = 1u;
        }
        int rc = pipa_sep_copy_out(call, wrapped, PIPA_AKS_WRAP_OVERHEAD + klen);
        pipa_sep_zero_bytes(wrapped, sizeof wrapped);
        return rc;
    }

    case PIPA_AKS_SEL_UNWRAP_KEY: {
        uint8_t key[PIPA_AKS_MAX_KEY_BYTES];
        const uint8_t *wrapped = (const uint8_t *)call->struct_in;
        size_t wlen = call->struct_in_size;
        if (!wrapped || wlen <= PIPA_AKS_WRAP_OVERHEAD || wlen > PIPA_AKS_WRAP_MAX_BYTES ||
            memcmp(wrapped, kWrapMagic, sizeof kWrapMagic) != 0) {
            return PIPA_AKS_ERR_BAD_ARG;
        }
        uint8_t stored_class = wrapped[4];
        size_t klen = wlen - PIPA_AKS_WRAP_OVERHEAD;
        if (wrapped[5] != (uint8_t)klen || !pipa_sep_class_valid(stored_class)) {
            return PIPA_AKS_ERR_BAD_ARG;
        }
        if (call->scalar_in && call->scalar_in_count >= 2u &&
            stored_class != (uint8_t)(call->scalar_in[1] & 0xffu)) {
            return PIPA_AKS_ERR_NOT_PERMITTED;
        }
        int gate = pipa_sep_class_allowed(ctx, stored_class, 1);
        if (gate != PIPA_AKS_OK) return gate;

        memcpy(key, wrapped + PIPA_AKS_WRAP_OVERHEAD, klen);
        pipa_sep_wrap_mix(key, klen, stored_class);
        int rc = pipa_sep_copy_out(call, key, klen);
        pipa_sep_zero_bytes(key, sizeof key);
        return rc;
    }

    default:
        return PIPA_AKS_ERR_UNSUPPORTED;
    }
}

static inline int pipa_sep_dispatch(struct pipa_sep_ctx *ctx, uint32_t selector, struct pipa_aks_call *call) {
    if (!ctx) return PIPA_AKS_ERR_BAD_ARG;
    int rc = pipa_sep_dispatch_inner(ctx, selector, call);
    ctx->calls++;
    if (selector < PIPA_AKS_TRACKED_SELECTORS) {
        ctx->sel_count[selector]++;
        ctx->sel_last_rc[selector] = rc;
    }
    return rc;
}

// High-level convenience wrappers for MobileKeyBag / libaks callers.
static inline int pipa_mkb_get_lock_state(struct pipa_sep_ctx *ctx, uint32_t *flags_out) {
    if (!flags_out) return PIPA_AKS_ERR_BAD_ARG;
    uint64_t out = 0ULL;
    struct pipa_aks_call call;
    memset(&call, 0, sizeof call);
    call.scalar_out = &out;
    call.scalar_out_count = 1u;
    int rc = pipa_sep_dispatch(ctx, PIPA_AKS_SEL_GET_LOCK_STATE, &call);
    if (rc == PIPA_AKS_OK) *flags_out = (uint32_t)out;
    return rc;
}

static inline int pipa_aks_wrap_key(struct pipa_sep_ctx *ctx, uint32_t bag_handle, uint8_t key_class,
                                    const uint8_t *key, size_t key_len, uint8_t *wrapped_out, size_t *wrapped_len_io) {
    if (!wrapped_out || !wrapped_len_io) return PIPA_AKS_ERR_BAD_ARG;
    uint64_t in_s[2] = { bag_handle, key_class };
    uint64_t out_s = 0ULL;
    struct pipa_aks_call call;
    memset(&call, 0, sizeof call);
    call.scalar_in = in_s;
    call.scalar_in_count = 2u;
    call.scalar_out = &out_s;
    call.scalar_out_count = 1u;
    call.struct_in = key;
    call.struct_in_size = key_len;
    call.struct_out = wrapped_out;
    call.struct_out_size = *wrapped_len_io;
    int rc = pipa_sep_dispatch(ctx, PIPA_AKS_SEL_WRAP_KEY, &call);
    if (rc == PIPA_AKS_OK) *wrapped_len_io = call.struct_out_size;
    return rc;
}

static inline int pipa_aks_unwrap_key(struct pipa_sep_ctx *ctx, uint32_t bag_handle, uint8_t key_class,
                                      const uint8_t *wrapped, size_t wrapped_len, uint8_t *key_out, size_t *key_len_io) {
    if (!key_out || !key_len_io) return PIPA_AKS_ERR_BAD_ARG;
    uint64_t in_s[2] = { bag_handle, key_class };
    struct pipa_aks_call call;
    memset(&call, 0, sizeof call);
    call.scalar_in = in_s;
    call.scalar_in_count = 2u;
    call.struct_in = wrapped;
    call.struct_in_size = wrapped_len;
    call.struct_out = key_out;
    call.struct_out_size = *key_len_io;
    int rc = pipa_sep_dispatch(ctx, PIPA_AKS_SEL_UNWRAP_KEY, &call);
    if (rc == PIPA_AKS_OK) *key_len_io = call.struct_out_size;
    return rc;
}

// Exported ABI entrypoints provided by userland-shims/sep/pipa_sep_shim.c for shared-library / dylib builds.
void pipa_sep_global_init(uint8_t lock_state_override);
struct pipa_sep_ctx *pipa_sep_global_ctx(void);
int pipa_sep_global_dispatch(uint32_t selector, struct pipa_aks_call *call);
size_t pipa_sep_format_telemetry(const struct pipa_sep_ctx *ctx, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif // PIPA_SEP_SHIM_H
