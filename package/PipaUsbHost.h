// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public kernel entry point and ramoops/diagnostic exports for Xiaomi Pad 6 (pipa, SM8250) USB Host driver.
// Started from LegacyDisplayProbe.cpp's late probe; controlled by boot argument `pipa-usb=<stage>` (0 = off,
// 1 = read-only snapshot, 2 = clocks/GDSC/SMMU, 3 = QUSB2+QMP PHYs, 4 = DWC3 Host + xHCI verify, 5 = publish
// IOPlatformDevice / AppleUSBXHCI nub for macOS IOUSBHostFamily).
#ifndef PIPA_USB_HOST_H
#define PIPA_USB_HOST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Kernel entry point (idempotent; checks PE_parse_boot_argn("pipa-usb", ...)).
void pipa_usb_host_probe(void);

// Optional callback from NativeBattery/Type-C poller when external VBUS state changes.
void pipa_usb_host_notify_vbus(int vbus_present);

// Diagnostic log line and counters consumed by BootRamoops.c (weak_import).
extern char native_usb_row[160];
extern volatile uint32_t native_usb_stats[16];
extern volatile int native_usb_error;
extern volatile uint32_t native_usb_stage_done;

#ifdef __cplusplus
}
#endif

#endif  // PIPA_USB_HOST_H
