// SPDX-License-Identifier: BSD-2-Clause-Patent
// Darwin userland CoreBrightness & BacklightServicesHost shim for Xiaomi Pad 6 (pipa, KTZ8866).
//
// Bridges:
//   - BrightnessSystemClient / BrightnessSystem ("DisplayBrightness", "DisplayBrightnessAuto")
//   - SpringBoard BLSHOSDisplayInterface display-mode transitions (prevents Darwin 27 BLS watchdog aborts)
// directly to PipaBacklight's IOKit service (`IOServiceMatching("PipaBacklight")`).
//
// Attribution:
//   Darwin 26/27 CoreBrightness & BLSHOSDisplayInterface ABI patterns informed by
//   oosexgang/hakios-xnu-kernel (components/brightness/inject_{backlight,brightness}.c, APSL-2.0).
//   Clean-room BSD-2-Clause-Patent implementation targeting pipa's KTZ8866 IOKit driver.
#include "pipa_brightness_core.h"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

static io_service_t gBacklightSvc = IO_OBJECT_NULL;
static bool gAutoBrightness = false;
static struct pipa_bl_transition_tracker gTracker;
static void (*gOrigTransition)(id, SEL, long long, double, id) = NULL;
static signed char (*gOrigSetProp[2])(id, SEL, id, id) = { NULL, NULL };
static id (*gOrigCopyProp[2])(id, SEL, id) = { NULL, NULL };
static CFStringRef (*gModeNameFn)(long long) = NULL;
static SEL gCompleteSel = NULL;
static int gModeIs32 = 0;

static io_service_t openBacklightService(void) {
    if (gBacklightSvc == IO_OBJECT_NULL) {
        gBacklightSvc = IOServiceGetMatchingService(kIOMainPortDefault,
                                                    IOServiceMatching(PIPA_BL_IOKIT_CLASS));
    }
    return gBacklightSvc;
}

static bool setBacklightNumberProp(CFStringRef key, uint32_t value) {
    io_service_t svc = openBacklightService();
    if (svc == IO_OBJECT_NULL) return false;
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &value);
    if (!num) return false;
    const void *keys[1] = { key };
    const void *vals[1] = { num };
    CFDictionaryRef dict = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                              &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    kern_return_t kr = dict ? IORegistryEntrySetCFProperties(svc, dict) : kIOReturnNoMemory;
    if (dict) CFRelease(dict);
    CFRelease(num);
    return kr == KERN_SUCCESS;
}

static bool setBacklightBoolProp(CFStringRef key, bool value) {
    io_service_t svc = openBacklightService();
    if (svc == IO_OBJECT_NULL) return false;
    const void *keys[1] = { key };
    const void *vals[1] = { value ? kCFBooleanTrue : kCFBooleanFalse };
    CFDictionaryRef dict = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                              &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    kern_return_t kr = dict ? IORegistryEntrySetCFProperties(svc, dict) : kIOReturnNoMemory;
    if (dict) CFRelease(dict);
    return kr == KERN_SUCCESS;
}

static bool readBacklightRaw(uint32_t *outRaw) {
    io_service_t svc = openBacklightService();
    if (svc == IO_OBJECT_NULL || !outRaw) return false;
    CFTypeRef prop = IORegistryEntryCreateCFProperty(svc, CFSTR(PIPA_BL_PROP_RO_BRIGHTNESS),
                                                     kCFAllocatorDefault, 0);
    if (!prop) return false;
    int32_t val = 0;
    bool ok = (CFGetTypeID(prop) == CFNumberGetTypeID()) &&
              CFNumberGetValue((CFNumberRef)prop, kCFNumberSInt32Type, &val) && val >= 0;
    CFRelease(prop);
    if (ok) *outRaw = (uint32_t)val;
    return ok;
}

static void applyPanelPower(enum pipa_bl_power_mode pwr) {
    if (pwr == PIPA_BL_POWER_OFF) {
        setBacklightBoolProp(CFSTR(PIPA_BL_PROP_BLANK), true);
    } else if (pwr == PIPA_BL_POWER_DIM) {
        setBacklightBoolProp(CFSTR(PIPA_BL_PROP_BLANK), false);
        setBacklightBoolProp(CFSTR(PIPA_BL_PROP_DIM), true);
    } else if (pwr == PIPA_BL_POWER_ON) {
        setBacklightBoolProp(CFSTR(PIPA_BL_PROP_DIM), false);
        setBacklightBoolProp(CFSTR(PIPA_BL_PROP_BLANK), false);
    }
}

static signed char hookedSetProperty(int idx, id self, SEL sel, id val, id key) {
    if (key && CFGetTypeID((CFTypeRef)key) == CFStringGetTypeID()) {
        if (CFEqual((CFTypeRef)key, CFSTR("DisplayBrightness")) && val &&
            CFGetTypeID((CFTypeRef)val) == CFNumberGetTypeID()) {
            double scalar = 0.0;
            if (CFNumberGetValue((CFNumberRef)val, kCFNumberDoubleType, &scalar)) {
                int raw = pipa_bl_scalar_to_ktz_raw(scalar);
                if (raw >= 0) setBacklightNumberProp(CFSTR(PIPA_BL_PROP_BRIGHTNESS_RAW), (uint32_t)raw);
            }
        } else if (CFEqual((CFTypeRef)key, CFSTR("DisplayBrightnessAuto")) && val) {
            if (CFGetTypeID((CFTypeRef)val) == CFBooleanGetTypeID()) {
                gAutoBrightness = CFBooleanGetValue((CFBooleanRef)val);
            }
        }
    }
    return gOrigSetProp[idx] ? gOrigSetProp[idx](self, sel, val, key) : 0;
}

static id hookedCopyProperty(int idx, id self, SEL sel, id key) {
    if (key && CFGetTypeID((CFTypeRef)key) == CFStringGetTypeID()) {
        if (CFEqual((CFTypeRef)key, CFSTR("DisplayBrightness"))) {
            uint32_t raw = 0;
            if (readBacklightRaw(&raw)) {
                float scalar = (float)pipa_bl_ktz_raw_to_scalar(raw);
                return (id)CFNumberCreate(kCFAllocatorDefault, kCFNumberFloatType, &scalar);
            }
        } else if (CFEqual((CFTypeRef)key, CFSTR("DisplayBrightnessAuto"))) {
            return (id)CFRetain(gAutoBrightness ? kCFBooleanTrue : kCFBooleanFalse);
        }
    }
    return gOrigCopyProp[idx] ? gOrigCopyProp[idx](self, sel, key) : nil;
}

static signed char clientSet(id s, SEL c, id v, id k) { return hookedSetProperty(0, s, c, v, k); }
static signed char serverSet(id s, SEL c, id v, id k) { return hookedSetProperty(1, s, c, v, k); }
static id clientCopy(id s, SEL c, id k) { return hookedCopyProperty(0, s, c, k); }
static id serverCopy(id s, SEL c, id k) { return hookedCopyProperty(1, s, c, k); }

static void hookedTransition(id self, SEL sel, long long mode, double duration, id curveChanged) {
    if (gModeIs32) mode = (int)mode;
    char nameBuf[64] = "";
    CFStringRef nameRef = gModeNameFn ? gModeNameFn(mode) : NULL;
    if (nameRef && CFGetTypeID(nameRef) == CFStringGetTypeID()) {
        CFStringGetCString(nameRef, nameBuf, sizeof(nameBuf), kCFStringEncodingUTF8);
    }
    enum pipa_bl_power_mode pwr = pipa_bl_classify_mode_name(nameBuf);
    if (pwr == PIPA_BL_POWER_ON || pwr == PIPA_BL_POWER_DIM) {
        applyPanelPower(pwr);
    }
    if (gOrigTransition) gOrigTransition(self, sel, mode, duration, curveChanged);
    CFRetain((CFTypeRef)self);
    dispatch_async(dispatch_get_main_queue(), ^{
        int flushPrev = 0;
        int64_t prevMode = 0;
        uint64_t seq = pipa_bl_tracker_begin(&gTracker, mode, pwr, &flushPrev, &prevMode);
        if (flushPrev) {
            ((void (*)(id, SEL, long long, id))objc_msgSend)(self, gCompleteSel, prevMode, nil);
        }
        int64_t ns = (duration > 0.0) ? (int64_t)(duration * 1e9) : 0;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ns), dispatch_get_main_queue(), ^{
            int applyOff = 0;
            int64_t doneMode = 0;
            if (pipa_bl_tracker_finish(&gTracker, seq, &applyOff, &doneMode)) {
                if (applyOff) applyPanelPower(PIPA_BL_POWER_OFF);
                ((void (*)(id, SEL, long long, id))objc_msgSend)(self, gCompleteSel, doneMode, nil);
            }
            CFRelease((CFTypeRef)self);
        });
    });
}

__attribute__((constructor))
static void pipa_brightness_shim_init(void) {
    pipa_bl_tracker_init(&gTracker);
    static const char *const kClasses[2] = { "BrightnessSystemClient", "BrightnessSystem" };
    static const IMP kSets[2] = { (IMP)clientSet, (IMP)serverSet };
    static const IMP kCopies[2] = { (IMP)clientCopy, (IMP)serverCopy };
    for (int i = 0; i < 2; ++i) {
        Class cls = objc_getClass(kClasses[i]);
        if (!cls) continue;
        Method ms = class_getInstanceMethod(cls, sel_registerName("setProperty:forKey:"));
        Method mc = class_getInstanceMethod(cls, sel_registerName("copyPropertyForKey:"));
        char enc[32];
        if (ms && pipa_objc_strip_type_offsets(method_getTypeEncoding(ms), enc, sizeof(enc)) &&
            (strcmp(enc, "B@:@@") == 0 || strcmp(enc, "c@:@@") == 0)) {
            gOrigSetProp[i] = (signed char (*)(id, SEL, id, id))method_getImplementation(ms);
            method_setImplementation(ms, kSets[i]);
        }
        if (mc && pipa_objc_strip_type_offsets(method_getTypeEncoding(mc), enc, sizeof(enc)) &&
            strcmp(enc, "@@:@") == 0) {
            gOrigCopyProp[i] = (id (*)(id, SEL, id))method_getImplementation(mc);
            method_setImplementation(mc, kCopies[i]);
        }
    }

    static const char *const kModeNames[4] = {
        "NSStringFromBLSBacklightDisplayMode", "NSStringFromBLSDisplayMode",
        "NSStringFromBLSHDisplayMode", "BLSBacklightDisplayModeDescription",
    };
    for (unsigned i = 0; i < 4u && !gModeNameFn; ++i) {
        gModeNameFn = (CFStringRef (*)(long long))dlsym(RTLD_DEFAULT, kModeNames[i]);
    }
    Class osdi = objc_getClass("BLSHOSDisplayInterface");
    SEL tsel = sel_registerName("transitionToDisplayMode:withDuration:didChangeAlwaysOnBrightnessCurve:");
    gCompleteSel = sel_registerName("didCompleteTransitionToDisplayMode:withError:");
    Method mt = osdi ? class_getInstanceMethod(osdi, tsel) : NULL;
    Method md = osdi ? class_getInstanceMethod(osdi, gCompleteSel) : NULL;
    if (mt && md && pipa_bl_validate_transition_sigs(method_getTypeEncoding(mt),
                                                     method_getTypeEncoding(md), &gModeIs32)) {
        gOrigTransition = (void (*)(id, SEL, long long, double, id))method_getImplementation(mt);
        method_setImplementation(mt, (IMP)hookedTransition);
    }
}
#else
// Host C11 syntax-check entry point (pure-C logic tested via package/UserlandShimsTests.c).
int pipa_brightness_shim_host_available(void) { return 1; }
#endif
