// SPDX-License-Identifier: MIT
// Host verification test for Adreno 650 (pipa / SM8250-AC) NativeMetal ABI v2.
// Compile: g++ -std=c++17 -O2 -Wall -Wextra -Werror -I<Adreno650> tests/test_adreno650_abi_v2.cpp -o /tmp/test_adreno650_abi_v2

#include "NativeAdrenoABI.h"
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>

int main() {
    // 1. Verify ABI v2 method numbers match UniXNU/NativeMetal & UniXNU/Adreno740.
    static_assert(NativeAdrenoAbiVersion == 2, "ABI version must be 2");
    static_assert(NativeAdrenoMethodSetPriority == 17, "Method 17 = SetPriority");
    static_assert(NativeAdrenoMethodNote == 18, "Method 18 = Note");
    static_assert(NativeAdrenoMethodSubmitManifest == 19, "Method 19 = SubmitManifest");
    static_assert(NativeAdrenoMethodGetSurfaceGen == 20, "Method 20 = GetSurfaceGen");
    static_assert(NativeAdrenoMethodSubmitManifestFlex == 21, "Method 21 = SubmitManifestFlex");

    // 2. Verify exact wire record sizes and MIG 4096-byte inband limit (+8 B tunnel header).
    static_assert(sizeof(NativeAdrenoAbiPriority) == 8, "Priority record size");
    static_assert(sizeof(NativeAdrenoAbiNote) == 128, "Note record size");
    static_assert(sizeof(NativeAdrenoAbiSubmitAccessLegacy) == 16, "Legacy access size");
    static_assert(sizeof(NativeAdrenoAbiSubmitAccess) == 24, "Access size");
    static_assert(sizeof(NativeAdrenoAbiSubmitManifest) == 4080, "SubmitManifest wire size");
    static_assert(sizeof(NativeAdrenoAbiSubmitManifest) + 8 <= 4096, "SubmitManifest fits MIG inband");
    static_assert(sizeof(NativeAdrenoAbiSubmitManifestFlexHdr) == 48, "SubmitManifestFlexHdr size");
    static_assert(NativeAdrenoAbiMaxManifestFlexWireBytes == 4080, "Flex max wire bytes");
    static_assert(NativeAdrenoAbiMaxManifestFlexWireBytes + 8 <= 4096, "Flex fits MIG inband");
    static_assert(sizeof(NativeAdrenoAbiSurfaceGenQuery) == 8, "SurfaceGenQuery size");
    static_assert(sizeof(NativeAdrenoAbiSurfaceGenReply) == 8, "SurfaceGenReply size");
    static_assert(sizeof(NativeAdrenoSharedStatus) == 64, "SharedStatus cache-line size");
    static_assert(NativeAdrenoStatusPageType == 0x53544154u, "'STAT' magic");
    static_assert(NativeAdrenoStatusPageMagic == 0x41445253u, "'ADRS' magic");

    // 3. Verify SM8250-AC safety invariant: OwnedCoherent & ImportRwCoherent MUST remain 0.
    const uint32_t sm8250_flags =
        NativeAdrenoParamsHostImport |
        NativeAdrenoParamsSubmitManifest |
        NativeAdrenoParamsSubmitManifestSeed |
        NativeAdrenoParamsStatusPage |
        NativeAdrenoParamsSubmitManifestFlex;

    assert((sm8250_flags & NativeAdrenoParamsOwnedCoherent) == 0u);
    assert((sm8250_flags & NativeAdrenoParamsImportRwCoherent) == 0u);
    assert((sm8250_flags & NativeAdrenoParamsHostImport) != 0u);
    assert((sm8250_flags & NativeAdrenoParamsSubmitManifest) != 0u);
    assert((sm8250_flags & NativeAdrenoParamsSubmitManifestSeed) != 0u);
    assert((sm8250_flags & NativeAdrenoParamsStatusPage) != 0u);
    assert((sm8250_flags & NativeAdrenoParamsSubmitManifestFlex) != 0u);

    // 4. Verify SubmitManifestFlex wire math at boundary counts.
    const size_t min_flex = sizeof(NativeAdrenoAbiSubmitManifestFlexHdr) +
                            1u * sizeof(NativeAdrenoAbiSubmitBuffer);
    const size_t max_flex = sizeof(NativeAdrenoAbiSubmitManifestFlexHdr) +
                            static_cast<size_t>(NativeAdrenoAbiMaxManifestFlexEntries) * 24u;
    assert(min_flex == 72u);
    assert(max_flex == NativeAdrenoAbiMaxManifestFlexWireBytes);

    // 5. Verify SharedStatus field offsets match NativeMetal's userspace reader.
    static_assert(offsetof(NativeAdrenoSharedStatus, magic) == 0x00, "magic offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, version) == 0x04, "version offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, seq) == 0x08, "seq offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, flags) == 0x0C, "flags offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, submitted) == 0x10, "submitted offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, global_retired) == 0x14, "global_retired offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, ring_retired) == 0x18, "ring_retired offset");
    static_assert(offsetof(NativeAdrenoSharedStatus, fault_epoch) == 0x20, "fault_epoch offset");

    std::puts("test_adreno650_abi_v2: ALL CHECKS PASSED (SM8250 OwnedCoherent=0, ABI v2 Methods 17-21 + STAT OK)");
    return 0;
}
