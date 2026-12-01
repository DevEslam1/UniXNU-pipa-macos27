// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real IONetworkingFamily IOEthernetController subclass (en0) for macOS 27.3 (26C5035r).
//
// macOS 27.3's IOTimeSyncClockManager requires an IOEthernetInterface with IOBuiltin=true
// and IOMACAddress to derive the TimeSync clock ID (UniXNU docs/porting/macos.md:281);
// without it clocksyncd cannot publish the clock and WindowServer blocks indefinitely in
// TimeSync.framework during QuartzCore initialization.
#include "OriginalEthernetControllerABI.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <string.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" void pipa_ethernet_static_init(void) __asm__("__GLOBAL__sub_I_PipaEthernet.cpp");

class PipaEthernetController : public IOEthernetController {
    OSDeclareDefaultStructors(PipaEthernetController)
private:
    IOWorkLoop *fWorkLoop;
    IONetworkInterface *fIface;
public:
    bool createWorkLoop() override;
    IOWorkLoop *getWorkLoop() const override;
    bool start(IOService *provider) override;
    void free() override;
    UInt32 outputPacket(__mbuf *m, void *param) override;
    const OSString *newVendorString() const override;
    const OSString *newModelString() const override;
    IOReturn enable(IONetworkInterface *netif) override;
    IOReturn disable(IONetworkInterface *netif) override;
    IOReturn getHardwareAddress(IOEthernetAddress *addrP) override;
    IOReturn setMulticastMode(bool active) override;
    IOReturn setPromiscuousMode(bool active) override;
};

OSDefineMetaClassAndStructors(PipaEthernetController, IOEthernetController)

bool PipaEthernetController::createWorkLoop() {
    if (!fWorkLoop) fWorkLoop = IOWorkLoop::workLoop();
    return fWorkLoop != nullptr;
}

IOWorkLoop *PipaEthernetController::getWorkLoop() const {
    return fWorkLoop;
}

bool PipaEthernetController::start(IOService *provider) {
    if (!IOEthernetController::start(provider)) {
        IOLog("PipaEthernet: IOEthernetController::start failed\n");
        return false;
    }
    setProperty("IOBuiltin", kOSBooleanTrue);
    setProperty("IOPrimaryInterface", kOSBooleanTrue);
    if (!attachInterface(&fIface, false) || !fIface) {
        IOLog("PipaEthernet: attachInterface failed\n");
        return false;
    }
    fIface->setProperty("IOBuiltin", kOSBooleanTrue);
    fIface->setProperty("IOPrimaryInterface", kOSBooleanTrue);
    fIface->registerService();
    registerService();
    IOLog("PipaEthernet: attached IOEthernetInterface %p (MAC 02:50:49:50:41:00, IOBuiltin=true)\n", fIface);
    return true;
}

void PipaEthernetController::free() {
    OSSafeReleaseNULL(fIface);
    OSSafeReleaseNULL(fWorkLoop);
    IOEthernetController::free();
}

UInt32 PipaEthernetController::outputPacket(__mbuf *m, void *param) {
    (void)param;
    if (m) freePacket(m, 0);
    return 0; // kIOReturnOutputSuccess
}

const OSString *PipaEthernetController::newVendorString() const {
    return OSString::withCString("Xiaomi");
}

const OSString *PipaEthernetController::newModelString() const {
    return OSString::withCString("Pipa SM8250 Ethernet");
}

IOReturn PipaEthernetController::enable(IONetworkInterface *netif) {
    (void)netif;
    setLinkStatus(0x3 /* kIONetworkLinkValid | kIONetworkLinkActive */, nullptr, 1000000000ULL, nullptr);
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::disable(IONetworkInterface *netif) {
    (void)netif;
    setLinkStatus(0x1 /* kIONetworkLinkValid */, nullptr, 0, nullptr);
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::getHardwareAddress(IOEthernetAddress *addrP) {
    if (!addrP) return kIOReturnBadArgument;
    static const UInt8 kMac[6] = {0x02, 0x50, 0x49, 0x50, 0x41, 0x00};
    memcpy(addrP->bytes, kMac, sizeof(kMac));
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setMulticastMode(bool active) {
    (void)active;
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setPromiscuousMode(bool active) {
    (void)active;
    return kIOReturnSuccess;
}

extern "C" void pipa_ethernet_probe(void) {
    static bool started = false;
    if (started) return;
    started = true;
    const kern_return_t kext = OSKextLoadKextWithIdentifier("com.apple.iokit.IONetworkingFamily");
    if (kext) {
        IOLog("PipaEthernet: IONetworkingFamily load failed: 0x%x\n", (unsigned)kext);
        return;
    }
    const OSSymbol *sym = OSSymbol::withCString("IOEthernetController");
    const OSMetaClass *parent = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
    OSSafeReleaseNULL(sym);
    if (!parent || parent->getClassSize() != 280) {
        IOLog("PipaEthernet: IOEthernetController missing or size mismatch (%u)\n",
              parent ? (unsigned)parent->getClassSize() : 0u);
        return;
    }
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        IOLog("PipaEthernet: preModLoad failed\n");
        return;
    }
    pipa_ethernet_static_init();
    const IOReturn loaded = OSMetaClass::postModLoad(handle);
    if (loaded) {
        IOLog("PipaEthernet: postModLoad failed: 0x%x\n", (unsigned)loaded);
        return;
    }
    PipaEthernetController *ctrl = new PipaEthernetController;
    if (!ctrl) {
        IOLog("PipaEthernet: alloc failed\n");
        return;
    }
    if (!ctrl->init()) {
        IOLog("PipaEthernet: init failed\n");
        ctrl->release();
        return;
    }
    IOService *platform = IOService::getPlatform();
    if (!platform || !ctrl->attach(platform)) {
        IOLog("PipaEthernet: attach failed\n");
        ctrl->release();
        return;
    }
    if (!ctrl->start(platform)) {
        IOLog("PipaEthernet: start failed\n");
        ctrl->detach(platform);
        ctrl->release();
        return;
    }
    IOLog("PipaEthernet: en0 controller started cleanly\n");
}
