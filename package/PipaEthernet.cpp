// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real IONetworkingFamily IOEthernetController subclass (en0) for macOS 27.3 (26C5035r),
// bridging BSD/IONetworkInterface TX/RX and link state to PipaWifiPcie (QCA6390 ath11k).
//
// Also preserves IOBuiltin=true and IOMACAddress on boot so IOTimeSyncClockManager derives
// the TimeSync clock ID and never blocks WindowServer during QuartzCore initialization.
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

extern "C" {
#include <net/if.h>
#include <net/kpi_interface.h>
#include <net/kpi_interfacefilter.h>
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>
#include <sys/sockio.h>
#include "PipaWifiPcie.h"

// Direct AAPCS64 bindings into 26C5035r IONetworkingFamily::IONetworkInterface (wired in build-gop-legacy-display.py ebind).
UInt32 pipa_ionetif_input_packet(IONetworkInterface *self, __mbuf *m, UInt32 length,
                                 IOOptionBits options, void *param)
    __asm__("__ZN18IONetworkInterface11inputPacketEP6__mbufjjPv") __attribute__((weak_import));
void pipa_ionetif_flush_input_queue(IONetworkInterface *self)
    __asm__("__ZN18IONetworkInterface15flushInputQueueEv") __attribute__((weak_import));

// Weak references to PipaWifiPcie TX/MAC helpers so PipaEthernet links even if PipaWifiPcie is absent.
int pipa_wifi_tx_active(void) __attribute__((weak_import));
int pipa_wifi_tx_mbuf(struct __mbuf *m) __attribute__((weak_import));
int pipa_wifi_get_mac(uint8_t mac_out[6]) __attribute__((weak_import));
}

extern kmod_info_t g_kernel_kmod_info;
extern "C" void pipa_ethernet_static_init(void) __asm__("__GLOBAL__sub_I_PipaEthernet.cpp");

class PipaEthernetController : public IOEthernetController {
    OSDeclareDefaultStructors(PipaEthernetController)
private:
    IOWorkLoop *fWorkLoop;
    IONetworkInterface *fIface;
    bool fEnabled;
    bool fWifiLinkUp;
    UInt64 fWifiSpeedBps;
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

    void deliverRxMbuf(__mbuf *m, UInt32 len);
    void flushRx();
    void updateWifiLink(bool up, UInt64 speedBps);
    void updateMacProperty(const uint8_t mac[6]);
};

OSDefineMetaClassAndStructors(PipaEthernetController, IOEthernetController)

namespace {
PipaEthernetController *gEthCtrl = nullptr;
interface_filter_t gEthIfFilter = nullptr;
uint8_t gEthMac[6] = { 0x02, 0x50, 0x49, 0x50, 0x41, 0x00 };
volatile uint32_t gEthRxEnqueued = 0;
volatile uint32_t gEthRxDropped = 0;
volatile uint32_t gEthExtIoctlLogs = 0;

errno_t ethFilterIoctl(void *cookie, ifnet_t interface, protocol_family_t protocol,
                       unsigned long ioctl_cmd, void *ioctl_arg) {
    (void)cookie;
    (void)interface;
    (void)protocol;
    (void)ioctl_arg;
    // Handle SIOCADDMULTI (0x80206931) / SIOCDELMULTI cleanly so IOEthernetInterface does not
    // fail with EOPNOTSUPP (102) on missing IOEthernetController::setMulticastList.
    if (ioctl_cmd == SIOCADDMULTI || ioctl_cmd == SIOCDELMULTI) {
        return EJUSTRETURN;
    }
    if ((((ioctl_cmd >> 8) & 0xffu) == 'i') && ((ioctl_cmd & 0xffu) >= 190u)) {
        if (__atomic_fetch_add(&gEthExtIoctlLogs, 1u, __ATOMIC_RELAXED) < 8u) {
            IOLog("PipaEthernet: en0 ext ioctl cmd=0x%lx proto=%u\n", ioctl_cmd,
                  static_cast<unsigned>(protocol));
        }
    }
    return EOPNOTSUPP;
}

void ethFilterDetached(void *cookie, ifnet_t interface) {
    (void)cookie;
    (void)interface;
    gEthIfFilter = nullptr;
}

const struct iff_filter kEthFilter = {
    nullptr,
    "org.unixnu.pipa.ethfilter",
    0,
    nullptr,
    nullptr,
    nullptr,
    ethFilterIoctl,
    ethFilterDetached,
};

void attachEn0Filter() {
    if (gEthIfFilter) return;
    ifnet_t ifp = nullptr;
    if (ifnet_find_by_name("en0", &ifp) != 0 || !ifp) return;
    const errno_t rc = iflt_attach(ifp, &kEthFilter, &gEthIfFilter);
    ifnet_release(ifp);
    if (rc != 0) {
        gEthIfFilter = nullptr;
        IOLog("PipaEthernet: iflt_attach(en0) failed rc=%d\n", rc);
    }
}
} // namespace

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
    uint8_t wifiMac[6];
    if (&pipa_wifi_get_mac && pipa_wifi_get_mac(wifiMac) == 0) {
        memcpy(gEthMac, wifiMac, sizeof gEthMac);
    }
    setProperty("IOBuiltin", kOSBooleanTrue);
    setProperty("IOPrimaryInterface", kOSBooleanTrue);
    updateMacProperty(gEthMac);
    if (!attachInterface(&fIface, false) || !fIface) {
        IOLog("PipaEthernet: attachInterface failed\n");
        return false;
    }
    fIface->setProperty("IOBuiltin", kOSBooleanTrue);
    fIface->setProperty("IOPrimaryInterface", kOSBooleanTrue);
    fIface->registerService();
    registerService();
    gEthCtrl = this;
    IOLog("PipaEthernet: attached IOEthernetInterface %p (MAC %02x:%02x:%02x:%02x:%02x:%02x, IOBuiltin=true)\n",
          fIface, gEthMac[0], gEthMac[1], gEthMac[2], gEthMac[3], gEthMac[4], gEthMac[5]);
    return true;
}

void PipaEthernetController::free() {
    if (gEthCtrl == this) gEthCtrl = nullptr;
    if (gEthIfFilter) {
        iflt_detach(gEthIfFilter);
        gEthIfFilter = nullptr;
    }
    OSSafeReleaseNULL(fIface);
    OSSafeReleaseNULL(fWorkLoop);
    IOEthernetController::free();
}

UInt32 PipaEthernetController::outputPacket(__mbuf *m, void *param) {
    (void)param;
    if (!m) return 0; // kIOReturnOutputSuccess
    if (&pipa_wifi_tx_active && &pipa_wifi_tx_mbuf && pipa_wifi_tx_active()) {
        // Ownership transfers to PipaAth11kWifi worker on rc == 0 (released via mbuf_freem after DMA copy).
        if (pipa_wifi_tx_mbuf(m) == 0) return 0;
    }
    freePacket(m, 0);
    return 0; // kIOReturnOutputSuccess
}

const OSString *PipaEthernetController::newVendorString() const {
    return OSString::withCString("Xiaomi");
}

const OSString *PipaEthernetController::newModelString() const {
    return OSString::withCString("Xiaomi Pipa QCA6390 Wi-Fi / Ethernet");
}

IOReturn PipaEthernetController::enable(IONetworkInterface *netif) {
    (void)netif;
    fEnabled = true;
    attachEn0Filter();
    // Keep en0 link reported up (for TimeSync / configd) until Wi-Fi reports real link speed.
    UInt64 speed = fWifiLinkUp && fWifiSpeedBps ? fWifiSpeedBps : 1000000000ULL;
    setLinkStatus(0x3 /* kIONetworkLinkValid | kIONetworkLinkActive */, nullptr, speed, nullptr);
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::disable(IONetworkInterface *netif) {
    (void)netif;
    fEnabled = false;
    setLinkStatus(0x1 /* kIONetworkLinkValid */, nullptr, 0, nullptr);
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::getHardwareAddress(IOEthernetAddress *addrP) {
    if (!addrP) return kIOReturnBadArgument;
    memcpy(addrP->bytes, gEthMac, sizeof gEthMac);
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setMulticastMode(bool active) {
    (void)active;
    attachEn0Filter();
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setPromiscuousMode(bool active) {
    (void)active;
    return kIOReturnSuccess;
}

void PipaEthernetController::deliverRxMbuf(__mbuf *m, UInt32 len) {
    if (!m) return;
    if (!fEnabled || !fIface || !&pipa_ionetif_input_packet) {
        mbuf_freem(m);
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    // kInputOptionQueuePacket = 0x1 batches packets until flushInputQueue().
    (void)pipa_ionetif_input_packet(fIface, m, len, 0x1u, nullptr);
    __atomic_fetch_add(&gEthRxEnqueued, 1u, __ATOMIC_RELAXED);
}

void PipaEthernetController::flushRx() {
    if (fEnabled && fIface && &pipa_ionetif_flush_input_queue) {
        pipa_ionetif_flush_input_queue(fIface);
    }
}

void PipaEthernetController::updateWifiLink(bool up, UInt64 speedBps) {
    fWifiLinkUp = up;
    fWifiSpeedBps = speedBps;
    if (!fEnabled) return;
    UInt32 flags = up ? 0x3u : 0x1u;
    setLinkStatus(flags, nullptr, up ? (speedBps ? speedBps : 150000000ULL) : 0ULL, nullptr);
}

void PipaEthernetController::updateMacProperty(const uint8_t mac[6]) {
    if (OSData *macData = OSData::withBytes(mac, 6u)) {
        setProperty("IOMACAddress", macData);
        macData->release();
    }
}

extern "C" void pipa_eth_rx_frame(const uint8_t *eth, size_t len) {
    PipaEthernetController *ctrl = gEthCtrl;
    if (!ctrl || !eth || len < 14u || len > 2048u) return;
    mbuf_t m = nullptr;
    unsigned int maxchunks = 1u;
    if (mbuf_allocpacket(MBUF_DONTWAIT, len, &maxchunks, &m) != 0 || !m) {
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    if (mbuf_copyback(m, 0, len, eth, MBUF_DONTWAIT) != 0) {
        mbuf_freem(m);
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    mbuf_pkthdr_setlen(m, len);
    ctrl->deliverRxMbuf(m, static_cast<UInt32>(len));
}

extern "C" void pipa_eth_rx_packet(void *context, size_t length, pipa_wifi_pkt_reader_fn reader) {
    PipaEthernetController *ctrl = gEthCtrl;
    if (!ctrl || !reader || length < 14u || length > 2048u) return;
    mbuf_t m = nullptr;
    unsigned int maxchunks = 1u;
    if (mbuf_allocpacket(MBUF_DONTWAIT, length, &maxchunks, &m) != 0 || !m) {
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    void *dst = mbuf_data(m);
    if (!dst || reader(context, 0, dst, length) != 0) {
        mbuf_freem(m);
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    mbuf_setlen(m, length);
    mbuf_pkthdr_setlen(m, length);
    ctrl->deliverRxMbuf(m, static_cast<UInt32>(length));
}

extern "C" void pipa_eth_rx_flush(void) {
    if (PipaEthernetController *ctrl = gEthCtrl) ctrl->flushRx();
}

extern "C" void pipa_eth_set_link(int up, uint64_t speed_bps) {
    if (PipaEthernetController *ctrl = gEthCtrl) ctrl->updateWifiLink(up != 0, speed_bps);
}

extern "C" void pipa_eth_set_mac(const uint8_t mac[6]) {
    if (!mac) return;
    memcpy(gEthMac, mac, sizeof gEthMac);
    if (PipaEthernetController *ctrl = gEthCtrl) ctrl->updateMacProperty(gEthMac);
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
