// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real IONetworkingFamily IOEthernetController subclass (en0) for macOS 27.3 (26C5035r),
// bridging BSD/IONetworkInterface TX/RX and link state to PipaWifiPcie (QCA6390 ath11k).
//
// Also preserves IOBuiltin=true and IOMACAddress on boot so IOTimeSyncClockManager derives
// the TimeSync clock ID and never blocks WindowServer during QuartzCore initialization.
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <string.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"   // the family's headers mix anonymous enums
#define __PRIVATE_SPI__   // the shipped family uses IONetworkController's reserved slots 2-5
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IONetworkMedium.h>
#pragma clang diagnostic pop
#include "PipaAirport.h"

// The subclasses are allocated with the sizes these headers give; the build passes the collection's.
static_assert(sizeof(IOEthernetController) == PIPA_ETHERNET_CONTROLLER_SIZE, "IOEthernetController as the collection has it");
static_assert(sizeof(IOEthernetInterface) == PIPA_ETHERNET_INTERFACE_SIZE, "IOEthernetInterface as the collection has it");

extern "C" {
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>
#include <net/kpi_interface.h>
#include "PipaWifiPcie.h"

// Weak references to PipaWifiPcie TX/MAC helpers so PipaEthernet links even if PipaWifiPcie is absent.
int pipa_wifi_tx_active(void) __attribute__((weak_import));
int pipa_wifi_tx_mbuf(struct __mbuf *m) __attribute__((weak_import));
int pipa_wifi_get_mac(uint8_t mac_out[6]) __attribute__((weak_import));
}

extern kmod_info_t g_kernel_kmod_info;
extern "C" void pipa_ethernet_static_init(void) __asm__("__GLOBAL__sub_I_PipaEthernet.cpp");

// The radio runs: it answers the wireless requests and reports the link (pipa_eth_set_link's first call).
static volatile bool gRadio;

// The classes PipaWifiUserClient and PipaWifiInterface are adapted from UniXNU-sheng package/ShengEthernet.cpp
// (632d260efe314b07a481d260367b4d4984a2c4b2, BSD-2-Clause-Patent).
//
// The wireless framework's connection to the interface (IOServiceOpen type 0), the transport it uses before it falls back to ioctls;
// only this one returns the request's own result, which the framework's scan needs to find the end of the result list. Methods, as
// the framework calls them (IOConnectCallStructMethod):
//   0  an Apple80211 request: input {request code, data length, data[0x3c00], the 40-byte request}, output the request's data
//      (4 bytes holding the value for a request without data); the result is the request's errno. The framework fills the
//      request's name, type and value only: the length of a set's data is the data length in front, that of a get's answer the
//      output's size.
//   1  one byte: requests go through this connection
//   5  one byte: events come through this connection's event pipe (no: the framework then listens on the kernel event socket)
//   6  large-buffer Apple80211 request (_runLargeBufferCommandHelper): same layout with data[0x3c000] and request at +0x3c008
//   7  one byte: the driver is a DriverKit one (no)
// A set needs the administrator privilege, as the wireless daemon has.
// The original sandbox profiles of the wireless daemons allow the class IO80211APIUserClient only (IO80211Family's, which is in the
// collection, so the name cannot be taken here); the interface names those daemons in NativeSandboxGrantProcess, the kernel's grant
// in place of the profile's verdict (IOUserClient.cpp, native_sandbox_grant).
#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
class PipaWifiUserClient : public IOUserClient {
    OSDeclareDefaultStructors(PipaWifiUserClient)
    enum { kDataAt = 8, kDataMax = 0x3c00, kLargeDataMax = 0x3c000 };
    bool administrator = false;
public:
    bool initWithTask(task_t owningTask, void *securityID, UInt32 type) override {
        if (!IOUserClient::initWithTask(owningTask, securityID, type)) return false;
        administrator = clientHasPrivilege(securityID, kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
        return true;
    }
    IOReturn clientClose() override { terminate(); return kIOReturnSuccess; }
    static IOReturn answerByte(IOExternalMethodArguments *args, uint8_t value) {
        if (!args->structureOutput || args->structureOutputSize < 1) return kIOReturnBadArgument;
        *static_cast<uint8_t *>(args->structureOutput) = value;
        args->structureOutputSize = 1;
        return kIOReturnSuccess;
    }
    IOReturn request(uint32_t selector, IOExternalMethodArguments *args, uint32_t dataMax) {
        if (!gRadio || !&pipa_airport_request) return ENXIO;
        const uint32_t requestAt = kDataAt + dataMax;
        const uint32_t inputSize = requestAt + 40u;
        uint8_t *input = static_cast<uint8_t *>(IOMallocData(inputSize));
        if (!input) return kIOReturnNoMemory;
        IOReturn result = kIOReturnBadArgument;
        bool have = false;
        uint32_t inLen = 0;
        if (IOMemoryDescriptor *in = args->structureInputDescriptor) {
            inLen = static_cast<uint32_t>(in->getLength());
            // The caller's pages are wired for the copy (readBytes of an unprepared descriptor panics).
            if (inLen >= inputSize && in->prepare() == kIOReturnSuccess) {
                have = in->readBytes(0, input, inputSize) == inputSize;
                in->complete();
            }
        } else if (args->structureInput) {
            inLen = args->structureInputSize;
            if (inLen >= inputSize) {
                memcpy(input, args->structureInput, inputSize);
                have = true;
            }
        }
        uint32_t code = 0, sent = 0, length = 0, room = 0;
        int32_t reqType = -1;
        if (have) {
            memcpy(&code, input, 4); memcpy(&sent, input + 4, 4);
            memcpy(&reqType, input + requestAt + 16, 4);
            memcpy(&length, input + requestAt + 24, 4);
            const bool set = code == PIPA_SIOCSA80211;
            // The request's own length field is not filled. A set's payload has the length sent in front of it; a get that brings
            // an output buffer has that buffer's size (4 bytes: the value alone).
            room = args->structureOutputDescriptor ? args->structureOutputDescriptorSize : args->structureOutputSize;
            if (!length) {
                if (set) length = sent;
                else if (room == 3 || room > 4) length = room < dataMax ? room : dataMax;
                memcpy(input + requestAt + 24, &length, 4);
            }
            if ((set || code == PIPA_SIOCGA80211) && length <= dataMax && sent <= dataMax) {
                if (set && !administrator) result = kIOReturnNotPrivileged;
                else {
                    if (sent < length) memset(input + kDataAt + sent, 0, length - sent);   // what the caller did not send is zero
                    result = static_cast<IOReturn>(pipa_airport_request(code, input + requestAt, input + kDataAt, length));
                    if (!result && !set) {
                        uint32_t value; memcpy(&value, input + requestAt + 20, 4);
                        memcpy(&length, input + requestAt + 24, 4);
                        if (length > dataMax) length = dataMax;
                        const void *from = length ? static_cast<const void *>(input + kDataAt) : &value;
                        const uint32_t bytes = length ? length : 4;
                        if (IOMemoryDescriptor *out = args->structureOutputDescriptor) {
                            const uint32_t n = bytes < args->structureOutputDescriptorSize ? bytes : args->structureOutputDescriptorSize;
                            if (out->prepare() != kIOReturnSuccess) result = kIOReturnVMError;
                            else {
                                if (out->writeBytes(0, from, n) != n) result = kIOReturnVMError;
                                else args->structureOutputDescriptorSize = n;
                                out->complete();
                            }
                        } else if (args->structureOutput) {
                            const uint32_t n = bytes < args->structureOutputSize ? bytes : args->structureOutputSize;
                            memcpy(args->structureOutput, from, n); args->structureOutputSize = n;
                        }
                    }
                }
            }
        }
        if (!have || result == kIOReturnBadArgument || result == kIOReturnNotPrivileged || result == kIOReturnVMError) {
            static unsigned rejected;
            if (rejected++ < 24) {
                IOLog("PipaEthernet: uc reject sel=%u have=%d in=%u/%u code=0x%x type=%d sent=%u len=%u room=%u admin=%d rc=0x%x\n",
                      selector, have ? 1 : 0, inLen, inputSize, code, reqType, sent, length, room, administrator ? 1 : 0, result);
            }
        }
        IOFreeData(input, inputSize);
        return result;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override {
        switch (selector) {
        case 0: return request(selector, args, kDataMax);
        case 1: return answerByte(args, 1);
        case 5: case 7: return answerByte(args, 0);
        case 6: return request(selector, args, kLargeDataMax);
        default: {
            static unsigned unsupported;
            if (unsupported++ < 24) IOLog("PipaEthernet: uc unsupported sel=%u\n", selector);
            return kIOReturnUnsupported;
        }
        }
    }
};

OSDefineMetaClassAndStructors(PipaWifiUserClient, IOUserClient)

class PipaWifiInterface : public IOEthernetInterface {
    OSDeclareDefaultStructors(PipaWifiInterface)
public:
    // The interface's ioctls arrive here (IONetworkInterface's if_ioctl: arg0 the ifnet, arg1 the request). Before the module
    // attached there is no radio to ask: ENXIO, as for a device that is not there.
    SInt32 performCommand(IONetworkController *controller, unsigned long cmd, void *arg0, void *arg1) override {
        if (cmd == PIPA_SIOCSA80211 || cmd == PIPA_SIOCGA80211) {
            return gRadio && &pipa_airport_ioctl && arg1 ? pipa_airport_ioctl(cmd, arg1) : ENXIO;
        }
        return IOEthernetInterface::performCommand(controller, cmd, arg0, arg1);
    }
    // Type 0 is the wireless framework's connection; the family's own types stay the family's.
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, IOUserClient **handler) override {
        if (type != 0) return IOEthernetInterface::newUserClient(owningTask, securityID, type, handler);
        if (!gRadio) return kIOReturnNotReady;
        PipaWifiUserClient *client = OSTypeAlloc(PipaWifiUserClient);
        if (!client || !client->initWithTask(owningTask, securityID, type)) { OSSafeReleaseNULL(client); return kIOReturnNoMemory; }
        if (!client->attach(this)) { client->release(); return kIOReturnError; }
        if (!client->start(this)) { client->detach(this); client->release(); return kIOReturnError; }
        *handler = client;
        return kIOReturnSuccess;
    }
    // The interface's subfamily is Wi-Fi (the wireless framework lists the Ethernet-family interfaces whose SIOCGIFTYPE answer
    // says so); the family takes it between init and the attach. Named once the network stack attached it: the framework
    // looks the service up by that property.
    // Publish Wi-Fi subfamily and Product Name immediately after init(), before registerService(),
    // so configd never first classifies en0 as ordinary Ethernet before attachToDataLinkLayer runs.
    void markWifiIdentity() {
        setInterfaceSubType(IFNET_SUBFAMILY_WIFI);
        setProperty("Product Name", "Wi-Fi");
    }
    IOReturn attachToDataLinkLayer(IOOptionBits options, void *parameter) override {
        setInterfaceSubType(IFNET_SUBFAMILY_WIFI);
        const IOReturn result = IOEthernetInterface::attachToDataLinkLayer(options, parameter);
        if (result == kIOReturnSuccess) {
            char name[16];
            snprintf(name, sizeof name, "%s%u", getNamePrefix(), getUnitNumber());
            setProperty("IOInterfaceName", name);
        }
        return result;
    }
};

OSDefineMetaClassAndStructors(PipaWifiInterface, IOEthernetInterface)
#ifdef __clang__
#pragma clang attribute pop
#endif

class PipaEthernetController : public IOEthernetController {
    OSDeclareDefaultStructors(PipaEthernetController)
private:
    IOWorkLoop *fWorkLoop;
    IONetworkInterface *fIface;
    bool fEnabled;
    bool fWifiLinkUp;
    UInt64 fWifiSpeedBps;
    const IONetworkMedium *fMedium;
public:
    IONetworkInterface *createInterface() override;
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
    IOReturn setMulticastList(IOEthernetAddress *addrs, UInt32 count) override;
    IOReturn setPromiscuousMode(bool active) override;

    void deliverRxMbuf(__mbuf *m, UInt32 len);
    void flushRx();
    void updateWifiLink(bool up, UInt64 speedBps);
    void updateMacProperty(const uint8_t mac[6]);
    IONetworkInterface *iface() const { return fIface; }
};

OSDefineMetaClassAndStructors(PipaEthernetController, IOEthernetController)

namespace {
PipaEthernetController *gEthCtrl = nullptr;
uint8_t gEthMac[6] = { 0x02, 0x50, 0x49, 0x50, 0x41, 0x00 };
volatile uint32_t gEthRxEnqueued = 0;
volatile uint32_t gEthRxDropped = 0;
} // namespace

bool PipaEthernetController::createWorkLoop() {
    if (!fWorkLoop) fWorkLoop = IOWorkLoop::workLoop();
    return fWorkLoop != nullptr;
}

IONetworkInterface *PipaEthernetController::createInterface() {
    PipaWifiInterface *made = OSTypeAlloc(PipaWifiInterface);
    if (made) {
        if (!made->init(this)) OSSafeReleaseNULL(made);
        else made->markWifiIdentity();
    }
    return made;
}

IOWorkLoop *PipaEthernetController::getWorkLoop() const {
    return fWorkLoop;
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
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
    // SystemConfiguration takes the interface for Wi-Fi by this property (IOObjectConformsTo reads it), as on a Mac.
    setProperty("IOClassNameOverride", "IO80211Controller");
    // An IEEE 802.11 medium: the family answers the interface's SIOCGIFMEDIA from this dictionary.
    if (OSDictionary *media = OSDictionary::withCapacity(1)) {
        IONetworkMedium *any = IONetworkMedium::medium(IOMediumType(kIOMediumIEEE80211Auto), 1000ULL * 1000 * 1000);
        if (any && IONetworkMedium::addMedium(media, any) && publishMediumDictionary(media))
            fMedium = IONetworkMedium::getMediumWithType(getMediumDictionary(), any->getType());
        OSSafeReleaseNULL(any);
        media->release();
    }
    if (!fMedium) IOLog("PipaEthernet: no IEEE 802.11 medium\n");
    if (!attachInterface(&fIface, false) || !fIface) {
        IOLog("PipaEthernet: attachInterface failed\n");
        return false;
    }
    fIface->setProperty("IOBuiltin", kOSBooleanTrue);
    fIface->setProperty("IOPrimaryInterface", kOSBooleanTrue);
    fIface->setProperty("IO80211InterfaceRole", "Infrastructure");
    // The daemons whose sandbox profiles allow the original Wi-Fi user client and that open this one (IOUserClient.cpp).
    fIface->setProperty("NativeSandboxGrantProcess",
                        "airportd,configd,networksetup,sharingd,wifivelocityd,wifip2pd,Wi-Fi,WiFiAgent,ControlCenter,SystemUIServer,SCHelper,SystemSettings");
    fIface->registerService();
    registerService();
    gEthCtrl = this;
    IOLog("PipaEthernet: attached IOEthernetInterface %p (MAC %02x:%02x:%02x:%02x:%02x:%02x, IOBuiltin=true)\n",
          fIface, gEthMac[0], gEthMac[1], gEthMac[2], gEthMac[3], gEthMac[4], gEthMac[5]);
    return true;
}
#ifdef __clang__
#pragma clang attribute pop
#endif

void PipaEthernetController::free() {
    if (gEthCtrl == this) gEthCtrl = nullptr;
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
    // Until the radio runs, the link is reported up (IOTimeSyncFamily and configd want one); then it is the radio's.
    if (!gRadio) setLinkStatus(kIONetworkLinkValid | kIONetworkLinkActive, fMedium, 1000000000ULL, nullptr);
    else updateWifiLink(fWifiLinkUp, fWifiSpeedBps);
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
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setMulticastList(IOEthernetAddress *addrs, UInt32 count) {
    (void)addrs;
    (void)count;
    return kIOReturnSuccess;
}

IOReturn PipaEthernetController::setPromiscuousMode(bool active) {
    (void)active;
    return kIOReturnSuccess;
}

void PipaEthernetController::deliverRxMbuf(__mbuf *m, UInt32 len) {
    if (!m) return;
    if (!fEnabled || !fIface) {
        mbuf_freem(m);
        __atomic_fetch_add(&gEthRxDropped, 1u, __ATOMIC_RELAXED);
        return;
    }
    // Queued until flushInputQueue().
    (void)fIface->inputPacket(m, len, IONetworkInterface::kInputOptionQueuePacket);
    __atomic_fetch_add(&gEthRxEnqueued, 1u, __ATOMIC_RELAXED);
}

void PipaEthernetController::flushRx() {
    if (fEnabled && fIface) (void)fIface->flushInputQueue();
}

static int applyLinkAddress(void);

void PipaEthernetController::updateWifiLink(bool up, UInt64 speedBps) {
    if (up) applyLinkAddress(); // before the link is reported, so DHCP starts with the right address
    fWifiLinkUp = up;
    fWifiSpeedBps = speedBps;
    if (!fEnabled) return;
    UInt32 flags = up ? 0x3u : 0x1u;
    setLinkStatus(flags, fMedium, up ? (speedBps ? speedBps : 150000000ULL) : 0ULL, nullptr);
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

extern "C" int pipa_eth_ifname(char name[16]) {
    PipaEthernetController *ctrl = gEthCtrl;
    ifnet_t ifp = ctrl && ctrl->iface() ? ctrl->iface()->getIfnet() : nullptr;
    if (!ifp) return 0;
    snprintf(name, 16, "%s%u", ifnet_name(ifp), (unsigned)ifnet_unit(ifp));
    return 1;
}

extern "C" void pipa_eth_set_link(int up, uint64_t speed_bps) {
    const bool firstReady = !__atomic_exchange_n(&gRadio, true, __ATOMIC_ACQ_REL);
    if (PipaEthernetController *ctrl = gEthCtrl) {
        if (firstReady) {
            ctrl->updateMacProperty(gEthMac);
            (void)applyLinkAddress();
            if (IONetworkInterface *iface = ctrl->iface()) {
                iface->setProperty("IO80211RadioReady", kOSBooleanTrue);
                iface->registerService();
            }
            ctrl->registerService();
        }
        ctrl->updateWifiLink(up != 0, speed_bps);
    }
}

// The address the en0 ifnet carries (ARP, DHCP, IPv6 and the unicast frames the access point sends all use it).
static uint8_t gEthApplied[6];
static bool gEthAppliedValid = false;

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
static int applyLinkAddress(void) {
    if (gEthAppliedValid && !memcmp(gEthApplied, gEthMac, sizeof gEthMac)) return 0;
    // en0 was attached before the radio had its address, and the IOMACAddress property alone does not change the interface's
    // link-layer address: set it as ifconfig ether does. Before BSD has attached en0 this fails (ENXIO) and is retried later.
    uint8_t mac[6];
    memcpy(mac, gEthMac, sizeof mac);
    // Find our ifnet by its softc (the IONetworkInterface) rather than by name: since the controller is typed Wi-Fi,
    // configd's NetworkInterfaces.plist can give it another unit (en1 when en0 is recorded as Ethernet).
    const void *want = gEthCtrl ? static_cast<const void *>(gEthCtrl->iface()) : nullptr;
    ifnet_t *list = nullptr;
    u_int32_t count = 0;
    errno_t rc = ENXIO;
    char name[16] = "?";  // IFNAMSIZ
    if (want && !ifnet_list_get(IFNET_FAMILY_ETHERNET, &list, &count)) {
        for (u_int32_t i = 0; i < count; ++i) {
            if (ifnet_softc(list[i]) != want) continue;
            snprintf(name, sizeof name, "%s%u", ifnet_name(list[i]), (unsigned)ifnet_unit(list[i]));
            rc = ifnet_set_lladdr(list[i], mac, sizeof mac);
            break;
        }
        ifnet_list_free(list);
    }
    static errno_t lastErr = 0;
    if (!rc) {
        memcpy(gEthApplied, mac, sizeof mac);
        gEthAppliedValid = true;
    }
    if (!rc || rc != lastErr) {
        lastErr = rc;
        IOLog("PipaEthernet: %s link address -> %02x:%02x:%02x:%02x:%02x:%02x (rc=%d)\n",
              name, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], rc);
    }
    return rc == 0 ? 0 : -rc;
}

// Retried by the Wi-Fi driver until BSD has attached en0 (cheap once applied).
extern "C" int pipa_eth_apply_mac(void) {
    return gEthCtrl ? applyLinkAddress() : -ENXIO;
}

extern "C" void pipa_eth_set_mac(const uint8_t mac[6]) {
    if (!mac) return;
    if (memcmp(gEthMac, mac, sizeof gEthMac) == 0) return;
    memcpy(gEthMac, mac, sizeof gEthMac);
    PipaEthernetController *ctrl = gEthCtrl;
    if (!ctrl) return; // start() has not run yet: it attaches en0 with gEthMac
    ctrl->updateMacProperty(gEthMac);
    applyLinkAddress();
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
    if (!ctrl->init(nullptr)) {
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
#ifdef __clang__
#pragma clang attribute pop
#endif
