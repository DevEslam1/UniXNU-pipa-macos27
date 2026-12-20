// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS userspace VideoToolbox <-> PipaVenus IOUserClient bridge scaffold.
// Probes IOKit service "PipaVenus"; when Venus HFI is active (`pipa-extra=2`), submits H.264/HEVC/VP9
// bitstreams through PIPA_VENUS_SEL_* selectors. When inactive, cleanly signals software-decode fallback.
#include "pipa_media_abi.h"

#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <IOKit/IOKitLib.h>
#endif

struct pipa_vt_bridge {
    int connected;
    struct pipa_venus_caps caps;
#if defined(__APPLE__)
    io_connect_t conn;
#endif
};

int pipa_vt_bridge_open(struct pipa_vt_bridge *br) {
    if (!br) return -1;
    memset(br, 0, sizeof(*br));
#if defined(__APPLE__)
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PipaVenus"));
    if (!svc) return -2;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &br->conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) return -3;

    size_t outSize = sizeof(br->caps);
    kr = IOConnectCallStructMethod(br->conn, PIPA_VENUS_SEL_QUERY_CAPS,
                                   NULL, 0, &br->caps, &outSize);
    if (kr != KERN_SUCCESS || outSize != sizeof(br->caps) || !br->caps.hfi_ready) {
        IOServiceClose(br->conn);
        br->conn = 0;
        return -4;  // Caller falls back to VideoToolbox software decode.
    }
    br->connected = 1;
    return 0;
#else
    return -2;
#endif
}

void pipa_vt_bridge_close(struct pipa_vt_bridge *br) {
    if (!br) return;
#if defined(__APPLE__)
    if (br->connected && br->conn) {
        IOServiceClose(br->conn);
        br->conn = 0;
    }
#endif
    br->connected = 0;
}
