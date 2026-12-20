// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS CoreMediaIO (CMIOExtension) <-> PipaCamera IOUserClient bridge scaffold.
// Probes IOKit service "PipaCamera" (OV13B10 13MP rear + Hi-846 8MP front) when `pipa-extra=2` is active.
#include "pipa_media_abi.h"

#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <IOKit/IOKitLib.h>
#endif

struct pipa_cmio_bridge {
    int connected;
    struct pipa_cam_sensor_info sensors[PIPA_CAM_SENSOR_COUNT];
#if defined(__APPLE__)
    io_connect_t conn;
#endif
};

int pipa_cmio_bridge_open(struct pipa_cmio_bridge *br) {
    if (!br) return -1;
    memset(br, 0, sizeof(*br));
#if defined(__APPLE__)
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PipaCamera"));
    if (!svc) return -2;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &br->conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) return -3;

    size_t outSize = sizeof(br->sensors);
    kr = IOConnectCallStructMethod(br->conn, PIPA_CAM_SEL_ENUM_SENSORS,
                                   NULL, 0, br->sensors, &outSize);
    if (kr != KERN_SUCCESS || outSize < sizeof(struct pipa_cam_sensor_info)) {
        IOServiceClose(br->conn);
        br->conn = 0;
        return -4;
    }
    br->connected = 1;
    return 0;
#else
    return -2;
#endif
}

void pipa_cmio_bridge_close(struct pipa_cmio_bridge *br) {
    if (!br) return;
#if defined(__APPLE__)
    if (br->connected && br->conn) {
        IOServiceClose(br->conn);
        br->conn = 0;
    }
#endif
    br->connected = 0;
}
