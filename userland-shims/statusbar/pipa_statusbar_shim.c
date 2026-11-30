// SPDX-License-Identifier: BSD-2-Clause-Patent
// Darwin userland StatusBar & NativeBattery (IOPMPowerSource) shim for Xiaomi Pad 6 (pipa).
//
// Reads live battery telemetry (SOC, charging, voltage, current, time remaining) from NativeBattery's
// IOPMPowerSource IORegistry entry and optionally shifts STUIStatusBarVisualProvider_* /
// _UIStatusBarVisualProvider_* `leadingCenteringOffset` when configured (default 0 pt on pipa's
// bezel-camera panel).
//
// Attribution:
//   Darwin 27 StatusKitUI / UIKit provider names & once-per-call superclass-depth pattern informed by
//   oosexgang/hakios-xnu-kernel (components/statusbar/inject_statusbar.c, APSL-2.0).
//   Clean-room BSD-2-Clause-Patent implementation.
#include "pipa_statusbar_core.h"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <objc/runtime.h>
#include <stdlib.h>

static __thread int gSbDepth = 0;

static bool readCfInt(CFDictionaryRef dict, CFStringRef key, int32_t *out) {
    CFTypeRef v = dict ? CFDictionaryGetValue(dict, key) : NULL;
    if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return false;
    return CFNumberGetValue((CFNumberRef)v, kCFNumberSInt32Type, out);
}

static bool readCfBool(CFDictionaryRef dict, CFStringRef key, uint8_t *out) {
    CFTypeRef v = dict ? CFDictionaryGetValue(dict, key) : NULL;
    if (!v || CFGetTypeID(v) != CFBooleanGetTypeID()) return false;
    *out = CFBooleanGetValue((CFBooleanRef)v) ? 1u : 0u;
    return true;
}

int pipa_statusbar_read_native_battery(struct pipa_sb_battery_info *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->time_remaining_min = PIPA_SB_TIME_UNKNOWN;

    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault,
                                                   IOServiceMatching(PIPA_SB_IOPM_CLASS));
    if (svc == IO_OBJECT_NULL) return -2;

    CFMutableDictionaryRef props = NULL;
    kern_return_t kr = IORegistryEntryCreateCFProperties(svc, &props, kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || !props) return -3;

    int32_t tmp = 0;
    if (readCfInt(props, CFSTR("CurrentCapacity"), &tmp) && tmp >= 0) out->current_capacity = (uint32_t)tmp;
    if (readCfInt(props, CFSTR("MaxCapacity"), &tmp) && tmp > 0) out->max_capacity = (uint32_t)tmp;
    if (readCfInt(props, CFSTR("Voltage"), &tmp)) out->voltage_mv = tmp;
    if (readCfInt(props, CFSTR("InstantAmperage"), &tmp)) out->current_ma = tmp;
    if (readCfInt(props, CFSTR("Temperature"), &tmp)) out->temp_decidegc = tmp;
    if (readCfInt(props, CFSTR("TimeRemaining"), &tmp) && tmp >= 0) out->time_remaining_min = (uint32_t)tmp;
    (void)readCfBool(props, CFSTR("BatteryInstalled"), &out->battery_installed);
    (void)readCfBool(props, CFSTR("ExternalConnected"), &out->external_connected);
    (void)readCfBool(props, CFSTR("IsCharging"), &out->is_charging);
    (void)readCfBool(props, CFSTR("FullyCharged"), &out->fully_charged);

    CFRelease(props);
    return 0;
}

static Method ownClassMethod(Class cls, SEL sel) {
    Method m = class_getClassMethod(cls, sel);
    Class sup = class_getSuperclass(cls);
    return (m && (!sup || m != class_getClassMethod(sup, sel))) ? m : NULL;
}

__attribute__((constructor))
static void pipa_statusbar_shim_init(void) {
    const char *envShift = getenv("PIPA_STATUSBAR_LEADING_SHIFT");
    double shift = envShift ? pipa_sb_clamp_leading_shift(strtod(envShift, NULL))
                            : PIPA_SB_DEFAULT_LEADING_SHIFT_PT;
    if (shift <= 0.0) return; // Xiaomi Pad 6 bezel camera needs no cutout shift by default.

    SEL sel = sel_registerName("leadingCenteringOffset");
    for (size_t i = 0; i < PIPA_SB_PROVIDER_COUNT; ++i) {
        Class cls = objc_getClass(kPipaStatusBarProviders[i]);
        Method m = cls ? ownClassMethod(cls, sel) : NULL;
        const char *enc = m ? method_getTypeEncoding(m) : NULL;
        if (!enc || strcmp(enc, "d16@0:8") != 0) continue;
        double (*orig)(id, SEL) = (double (*)(id, SEL))method_getImplementation(m);
        double (^block)(id) = ^double (id self) {
            gSbDepth++;
            double base = orig(self, sel);
            gSbDepth--;
            return pipa_sb_apply_offset_once(base, shift, gSbDepth);
        };
        method_setImplementation(m, imp_implementationWithBlock((id)(void *)block));
    }
}
#else
int pipa_statusbar_shim_host_available(void) { return 1; }
#endif
