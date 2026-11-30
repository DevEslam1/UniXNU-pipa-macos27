# Xiaomi Pad 6 (`pipa`) Userland SEP / AppleKeyStore Shim

Clean BSD-2-Clause-Patent userland SEP / `AppleKeyStore` compatibility shim and keychain round-trip diagnostic for Xiaomi Pad 6 (`pipa`, SM8250) on UniXNU.

## What This Provides

- **[`pipa_sep_shim.h`](pipa_sep_shim.h)** & **[`pipa_sep_shim.c`](pipa_sep_shim.c)**:
  - Implements the Darwin `AppleKeyStoreUserClient` external-method protocol expected by `MobileKeyBag.framework`, `libaks`, `keybagd`, `securityd`, and `SpringBoard` (`0x00` open check, `0x07` lock state, `0x08`/`0x09`/`0x20` lock/unlock, `0x0a`/`0x0b` wrap/unwrap, `0x0e` system bag handle, `0x11`/`0x23` DER device state, `0x17` bag UUID, `0x1a`/`0x1b`/`0x64`/`0x65` assertions, `0x1f` DER configuration, `0x28` generation, `0x66`/`0x67` first-unlock notify state, `0x73` prewarm).
  - Aligns with `package/KeyStoreProbe.cpp` (`sheng-aks=1`, `sheng-aks-sls=<0..7>`, and `AKS opens=.. calls=..` selector telemetry formatting).
  - Enforces protection-class access rules (`AK=6`, `CK=7`, `DK=8`, `AKU=9`, `CKU=10`, `DKU=11`, `AKPU=12`): refuses passcode-only class `AKPU` when no passcode is configured, and enforces class-bound wrap/unwrap validation plus lock-state gating when passcode mode is enabled.
- **[`keychain_roundtrip.c`](keychain_roundtrip.c)** & **[`keychain_roundtrip.entitlements`](keychain_roundtrip.entitlements)**:
  - Darwin `Security.framework` round-trip smoke test (`SecItemAdd`, `SecItemCopyMatching`, `SecItemDelete`) to verify `securityd` + `AppleKeyStore` end-to-end on booted iPadOS/macOS userland.
- **Host Unit Tests**: [`package/SepShimTests.c`](../../package/SepShimTests.c) (automatically compiled & run under GCC 15 `-std=c11 -O2 -Wall -Wextra -Werror`).

## Security Notice

SM8250 (`pipa`) does not contain an Apple Secure Enclave Processor (SEP). The `+8`-byte RFC 3394-sized key-wrap envelope in `pipa_sep_shim.h` is a **non-cryptographic reversible software transform** intended strictly to satisfy Darwin keychain/daemon brings-up on ephemeral or development data volumes. Do not store sensitive secrets on persistent flash using this shim.

## Building

```sh
# 1. Host C11 unit tests (Linux/macOS):
cc -std=c11 -O2 -Wall -Wextra -Werror -Ipackage package/SepShimTests.c -o /tmp/SepShimTests && /tmp/SepShimTests

# 2. Host standalone CLI self-test:
cc -std=c11 -O2 -Wall -Wextra -Werror -DPIPA_SEP_STANDALONE_CLI userland-shims/sep/pipa_sep_shim.c -o /tmp/pipa_sep_cli && /tmp/pipa_sep_cli

# 3. Darwin arm64e userland dylib & keychain smoke tool (on macOS with iOS/macOS SDK):
xcrun clang -arch arm64e -dynamiclib -DPIPA_SEP_DARWIN_DYLIB \
  userland-shims/sep/pipa_sep_shim.c -framework IOKit -framework CoreFoundation -o libpipa_sep_shim.dylib
xcrun clang -arch arm64e userland-shims/sep/keychain_roundtrip.c \
  -framework CoreFoundation -framework Security -o keychain_roundtrip
codesign -f -s - --entitlements userland-shims/sep/keychain_roundtrip.entitlements keychain_roundtrip
```

## License & Attribution

- All code in this directory is licensed under **BSD-2-Clause-Patent**.
- Darwin `AppleKeyStore` selector numbers, DER device-state/configuration schema (`sb`, `sr`, `ss`, `sas`, `sfa`, `sgs`, `sls`, `sgpe`, `srcd`; `bd`, `gp`, `mua`), and `Security.framework` keychain verification flow are informed by the Darwin daemon ABI documented in **[hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel)** (`NOTICE.md`, APSL-2.0: `drivers/iokit/MiniAppleKeyStore.cpp` and `components/sep/keychain_test.c`). No APSL-2.0 source code was copied verbatim.
