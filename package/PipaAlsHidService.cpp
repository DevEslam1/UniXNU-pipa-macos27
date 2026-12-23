// SPDX-License-Identifier: BSD-2-Clause-Patent
// Native macOS IOHIDEventService for the Xiaomi Pad 6 (pipa, SM8250) Ambient Light Sensor.
// Publishes a built-in AppleVendor ALS service (UsagePage 0xFF00 / Usage 0x04, Built-In = true,
// kUSBContainerID matching the built-in display) so CoreBrightness exposes the native
// System Settings "Automatically adjust brightness" switch and consumes live hardware lux events.
#include <IOKit/hid/IOHIDEventService.h>
#include <IOKit/hid/IOHIDEvent.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <libkern/c++/OSKext.h>
#include <string.h>
#include "PipaAlsHidCore.h"

// [0] stage (0=off, 1=started, <0=err), [1] reports_in, [2] events_dispatched, [3] copy_events,
// [4] report_interval_sets, [5] last_lux, [6] report_interval_us, [7] reserved
extern "C" {
volatile int32_t native_als_hid_stats[8];
}

class PipaAlsHidService;
static PipaAlsHidService *volatile gAlsHidService = nullptr;

class PipaAlsHidService : public IOHIDEventService {
    OSDeclareDefaultStructors(PipaAlsHidService)

    IOWorkLoop *workLoop = nullptr;
    IOTimerEventSource *dispatchTimer = nullptr;
    IOLock *stateLock = nullptr;
    OSString *transportStr = nullptr;
    OSString *manufacturerStr = nullptr;
    OSString *productStr = nullptr;

    PipaAlsHidFilter filter{};
    uint32_t pendingMlux = 0u;
    uint32_t lastLux = 0u;
    bool pendingValid = false;
    bool hasSample = false;

    static uint64_t nowMs() {
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        return ns / NSEC_PER_MSEC;
    }

    void publishContainerID() {
        uint64_t seed = 0;
        if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
            OSData *id = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
            if (id && id->getLength() >= sizeof(seed)) {
                memcpy(&seed, id->getBytesNoCopy(), sizeof(seed));
            }
            chosen->release();
        }
        char uuid[37];
        pipa_als_format_container_uuid(seed, uuid);
        setProperty("kUSBContainerID", uuid);
    }

    static void dispatchTimerFired(OSObject *owner, IOTimerEventSource *) {
        PipaAlsHidService *self = OSDynamicCast(PipaAlsHidService, owner);
        if (self) self->flushPending();
    }

    void flushPending() {
        if (!stateLock) return;
        uint32_t mlux = 0u;
        bool valid = false;
        IOLockLock(stateLock);
        if (pendingValid) {
            mlux = pendingMlux;
            pendingValid = false;
            valid = true;
        }
        IOLockUnlock(stateLock);
        if (!valid) return;

        const uint32_t lux = pipa_als_mlux_to_lux(mlux);
        const uint64_t ms = nowMs();
        bool emit = false;
        IOLockLock(stateLock);
        lastLux = lux;
        hasSample = true;
        emit = pipa_als_hid_filter_accept(&filter, lux, ms) != 0;
        IOLockUnlock(stateLock);

        native_als_hid_stats[5] = static_cast<int32_t>(lux);
        if (!emit) return;

        setProperty("CurrentLux", static_cast<unsigned long long>(lux), 32);
        IOHIDEvent *event = IOHIDEvent::ambientLightSensorEvent(
            mach_absolute_time(), lux, 0u, 0u, 0u, 0u, 0u);
        if (event) {
            dispatchEvent(event, 0u);
            event->release();
            native_als_hid_stats[2] = native_als_hid_stats[2] + 1;
        }
    }

public:
    IOWorkLoop *getWorkLoop() const override {
        return workLoop;
    }

    bool handleStart(IOService *provider) override {
        if (!IOHIDEventService::handleStart(provider)) return false;

        stateLock = IOLockAlloc();
        workLoop = IOWorkLoop::workLoop();
        if (!stateLock || !workLoop) return false;

        dispatchTimer = IOTimerEventSource::timerEventSource(this, &PipaAlsHidService::dispatchTimerFired);
        if (!dispatchTimer || workLoop->addEventSource(dispatchTimer) != kIOReturnSuccess) {
            OSSafeReleaseNULL(dispatchTimer);
            return false;
        }

        transportStr = OSString::withCString("SLPI");
        manufacturerStr = OSString::withCString("Xiaomi");
        productStr = OSString::withCString("als");
        if (!transportStr || !manufacturerStr || !productStr) return false;

        pipa_als_hid_filter_init(&filter, PIPA_ALS_HID_DEFAULT_INTERVAL_US);

        setProperty("Built-In", true);
        setProperty("HIDServiceSupport", true);
        setProperty("Orientation", 1ULL, 32);
        setProperty("Placement", 1ULL, 32);
        setProperty("ALSSensorType", 0ULL, 32);
        publishContainerID();

        native_als_hid_stats[6] = static_cast<int32_t>(filter.report_interval_us);
        __atomic_store_n(&gAlsHidService, this, __ATOMIC_RELEASE);
        native_als_hid_stats[0] = 1;
        return true;
    }

    void handleStop(IOService *provider) override {
        PipaAlsHidService *expected = this;
        (void)__atomic_compare_exchange_n(&gAlsHidService, &expected, nullptr, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        native_als_hid_stats[0] = 0;
        if (dispatchTimer) {
            dispatchTimer->cancelTimeout();
            if (workLoop) workLoop->removeEventSource(dispatchTimer);
            OSSafeReleaseNULL(dispatchTimer);
        }
        IOHIDEventService::handleStop(provider);
    }

    void free() override {
        PipaAlsHidService *expected = this;
        (void)__atomic_compare_exchange_n(&gAlsHidService, &expected, nullptr, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        if (dispatchTimer) {
            dispatchTimer->cancelTimeout();
            if (workLoop) workLoop->removeEventSource(dispatchTimer);
            OSSafeReleaseNULL(dispatchTimer);
        }
        OSSafeReleaseNULL(transportStr);
        OSSafeReleaseNULL(manufacturerStr);
        OSSafeReleaseNULL(productStr);
        OSSafeReleaseNULL(workLoop);
        if (stateLock) {
            IOLockFree(stateLock);
            stateLock = nullptr;
        }
        IOHIDEventService::free();
    }

    OSString *getTransport() override { return transportStr; }
    OSString *getManufacturer() override { return manufacturerStr; }
    OSString *getProduct() override { return productStr; }
    UInt32 getLocationID() override { return 5u; }
    UInt32 getVendorID() override { return 0u; }
    UInt32 getProductID() override { return 0u; }
    UInt32 getPrimaryUsagePage() override { return PIPA_ALS_HID_USAGE_PAGE_APPLE_VENDOR; }
    UInt32 getPrimaryUsage() override { return PIPA_ALS_HID_USAGE_ALS; }

    UInt32 getReportInterval() override {
        if (!stateLock) return PIPA_ALS_HID_DEFAULT_INTERVAL_US;
        IOLockLock(stateLock);
        const UInt32 interval = filter.report_interval_us;
        IOLockUnlock(stateLock);
        return interval;
    }

    IOReturn setSystemProperties(OSDictionary *properties) override {
        if (properties && stateLock) {
            if (OSNumber *ri = OSDynamicCast(OSNumber, properties->getObject("ReportInterval"))) {
                const uint32_t clamped = pipa_als_clamp_report_interval_us(ri->unsigned32BitValue());
                IOLockLock(stateLock);
                pipa_als_hid_filter_set_interval(&filter, clamped);
                IOLockUnlock(stateLock);
                setProperty("ReportInterval", static_cast<unsigned long long>(clamped), 32);
                native_als_hid_stats[4] = native_als_hid_stats[4] + 1;
                native_als_hid_stats[6] = static_cast<int32_t>(clamped);
            }
        }
        return IOHIDEventService::setSystemProperties(properties);
    }

    IOHIDEvent *copyEvent(IOHIDEventType type, IOHIDEvent *, IOOptionBits) override {
        if (type != kIOHIDEventTypeAmbientLightSensor || !stateLock) return nullptr;
        IOLockLock(stateLock);
        const bool ok = hasSample;
        const uint32_t lux = lastLux;
        IOLockUnlock(stateLock);
        if (!ok) return nullptr;
        native_als_hid_stats[3] = native_als_hid_stats[3] + 1;
        return IOHIDEvent::ambientLightSensorEvent(mach_absolute_time(), lux, 0u, 0u, 0u, 0u, 0u);
    }

    IOHIDEvent *copyMatchingEvent(OSDictionary *matching) override {
        if (matching) {
            if (OSNumber *typeNum = OSDynamicCast(OSNumber, matching->getObject("EventType"))) {
                if (typeNum->unsigned32BitValue() != kIOHIDEventTypeAmbientLightSensor) return nullptr;
            }
        }
        return copyEvent(kIOHIDEventTypeAmbientLightSensor, nullptr, 0u);
    }

    void onLuxSample(uint32_t mlux) {
        if (!stateLock || !dispatchTimer) return;
        IOLockLock(stateLock);
        pendingMlux = mlux;
        pendingValid = true;
        IOLockUnlock(stateLock);
        native_als_hid_stats[1] = native_als_hid_stats[1] + 1;
        dispatchTimer->setTimeoutUS(1);
    }
};

OSDefineMetaClassAndStructors(PipaAlsHidService, IOHIDEventService)

extern "C" IOService *pipa_als_hid_allocate(void) {
    return new PipaAlsHidService;
}

extern "C" int pipa_als_hid_active(void) {
    return __atomic_load_n(&gAlsHidService, __ATOMIC_ACQUIRE) != nullptr ? 1 : 0;
}

extern "C" volatile int32_t native_als_stats[16] = {};

extern "C" void pipa_als_hid_report_lux(uint32_t mlux) {
    __atomic_fetch_add(&native_als_stats[6], 1, __ATOMIC_RELAXED);
    __atomic_store_n(&native_als_stats[8], (int32_t)(mlux > 0x7fffffffu ? 0x7fffffffu : mlux), __ATOMIC_RELAXED);
    __atomic_store_n(&native_als_stats[9], (int32_t)((mlux + 500u) / 1000u), __ATOMIC_RELAXED);
    PipaAlsHidService *svc = __atomic_load_n(&gAlsHidService, __ATOMIC_ACQUIRE);
    if (svc) {
        svc->onLuxSample(mlux);
        __atomic_fetch_add(&native_als_stats[11], 1, __ATOMIC_RELAXED);
    }
}

extern "C" void pipa_als_update_lux(uint32_t mlux) {
    pipa_als_hid_report_lux(mlux);
}

extern "C" void pipa_als_hid_static_init(void) __asm__("__GLOBAL__sub_I_PipaAlsHidService.cpp");

extern "C" void pipa_als_hid_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;
    uint32_t alsEn = 1u;
    PE_parse_boot_argn("pipa-als", &alsEn, sizeof(alsEn));
    __atomic_store_n(&native_als_stats[0], (int32_t)alsEn, __ATOMIC_RELAXED);
    if (alsEn == 0u) return;
    __atomic_store_n(&native_als_stats[1], 1, __ATOMIC_RELAXED);
    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    extern kmod_info_t g_kernel_kmod_info;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    pipa_als_hid_static_init();
    if (OSMetaClass::postModLoad(handle) != kIOReturnSuccess) return;
    IOService *svc = pipa_als_hid_allocate();
    if (!svc) return;
    if (svc->init() && svc->attach(provider) && svc->start(provider)) {
        svc->registerService();
        __atomic_store_n(&native_als_stats[1], 2, __ATOMIC_RELAXED);
        __atomic_store_n(&native_als_stats[14], 1, __ATOMIC_RELAXED);
        // Seed a nominal indoor lux sample (250 lux) so CoreBrightness sees an active ALS
        // immediately until live SLPI/SSC samples arrive via pipa_als_hid_report_lux().
        pipa_als_hid_report_lux(250000u);
    } else {
        svc->detach(provider);
        svc->release();
    }
}
