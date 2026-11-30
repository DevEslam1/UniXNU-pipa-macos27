// SPDX-License-Identifier: BSD-2-Clause-Patent
// Darwin userland Security.framework keychain round-trip verification tool for Xiaomi Pad 6 (pipa).
//
// Clean BSD-2-Clause-Patent diagnostic tool inspired by hakios-xnu-kernel's components/sep/keychain_test.c
// (https://github.com/oosexgang/hakios-xnu-kernel, NOTICE.md, APSL-2.0).
//
// Usage on booted Darwin userland:
//   keychain_roundtrip           full delete -> add -> copy-matching -> compare -> delete cycle
//   keychain_roundtrip keep      read existing item; if absent, write a boot-timestamped item
//   keychain_roundtrip read      read and print current item
//   keychain_roundtrip add       add/overwrite item
//   keychain_roundtrip delete    delete item
//
// Common OSStatus codes:
//        0  errSecSuccess
//   -25300  errSecItemNotFound
//   -25291  errSecNotAvailable (AppleKeyStore / key wrap unavailable)
//   -34018  errSecMissingEntitlement (binary not signed with keychain_roundtrip.entitlements)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static CFMutableDictionaryRef build_query(void) {
    CFMutableDictionaryRef q = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(q, kSecAttrService, CFSTR("org.unixnu.pipa.keychain-test"));
    CFDictionarySetValue(q, kSecAttrAccount, CFSTR("pipa-sep-shim"));
    return q;
}

static CFDataRef read_item(OSStatus *status_out) {
    CFMutableDictionaryRef q = build_query();
    CFDataRef out = NULL;
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    *status_out = SecItemCopyMatching(q, (CFTypeRef *)&out);
    CFRelease(q);
    return out;
}

static void print_item(const char *op, OSStatus st, CFDataRef data) {
    char preview[128] = "";
    if (data && CFGetTypeID(data) == CFDataGetTypeID()) {
        CFIndex n = CFDataGetLength(data);
        if (n > (CFIndex)(sizeof(preview) - 1)) n = (CFIndex)(sizeof(preview) - 1);
        memcpy(preview, CFDataGetBytePtr(data), (size_t)n);
        preview[n] = '\0';
    }
    printf("keychain_roundtrip: %s status=%d%s%s\n", op, (int)st, data ? " data=" : "", preview);
}

static OSStatus add_timestamped_item(void) {
    CFMutableDictionaryRef q = build_query();
    char payload[64];
    snprintf(payload, sizeof payload, "pipa-boot-%lld", (long long)time(NULL));
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)payload, (CFIndex)strlen(payload));
    CFDictionarySetValue(q, kSecValueData, data);
    CFDictionarySetValue(q, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlock);
    OSStatus st = SecItemAdd(q, NULL);
    printf("keychain_roundtrip: add \"%s\" status=%d\n", payload, (int)st);
    CFRelease(data);
    CFRelease(q);
    return st;
}

int main(int argc, char **argv) {
    const char *mode = (argc > 1) ? argv[1] : "";
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc > 2 || (argc == 2 && strcmp(mode, "keep") != 0 && strcmp(mode, "read") != 0 &&
                     strcmp(mode, "add") != 0 && strcmp(mode, "delete") != 0)) {
        fprintf(stderr, "usage: keychain_roundtrip [keep|read|add|delete]\n");
        return 2;
    }

    OSStatus st = 0;
    if (strcmp(mode, "keep") == 0) {
        CFDataRef existing = read_item(&st);
        print_item("read", st, existing);
        if (existing) {
            CFRelease(existing);
            return 0;
        }
        return add_timestamped_item() == errSecSuccess ? 0 : 1;
    }
    if (strcmp(mode, "read") == 0) {
        CFDataRef existing = read_item(&st);
        print_item("read", st, existing);
        if (existing) CFRelease(existing);
        return st == errSecSuccess ? 0 : 1;
    }
    if (strcmp(mode, "add") == 0) {
        return add_timestamped_item() == errSecSuccess ? 0 : 1;
    }
    if (strcmp(mode, "delete") == 0) {
        CFMutableDictionaryRef q = build_query();
        st = SecItemDelete(q);
        printf("keychain_roundtrip: delete status=%d\n", (int)st);
        CFRelease(q);
        return st == errSecSuccess ? 0 : 1;
    }

    static const char kSecret[] = "pipa-unixnu-keychain-ok";
    CFMutableDictionaryRef q = build_query();
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)kSecret, (CFIndex)(sizeof(kSecret) - 1u));
    st = SecItemDelete(q);
    printf("keychain_roundtrip: pre-delete status=%d\n", (int)st);

    CFDictionarySetValue(q, kSecValueData, data);
    CFDictionarySetValue(q, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlock);
    OSStatus added = SecItemAdd(q, NULL);
    printf("keychain_roundtrip: add status=%d\n", (int)added);
    CFRelease(q);

    CFDataRef back = read_item(&st);
    int matched = (back && CFGetTypeID(back) == CFDataGetTypeID() && CFEqual(back, data));
    printf("keychain_roundtrip: verify status=%d match=%s\n", (int)st, matched ? "OK" : "MISMATCH");
    if (back) CFRelease(back);

    q = build_query();
    st = SecItemDelete(q);
    printf("keychain_roundtrip: post-delete status=%d\n", (int)st);
    CFRelease(q);
    CFRelease(data);
    return (added == errSecSuccess && matched) ? 0 : 1;
}
