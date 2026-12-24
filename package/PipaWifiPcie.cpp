// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of Xiaomi Pad 6 (pipa, SM8250) PCIe0 + QCA6390 Wi-Fi (`pipa-wifi=<stage>`), matching
// TouchProbe.cpp and GpuProbe.cpp conventions and UniXNU/Ath12kWifi's include/nw_abi.h callback ABI:
//   1  read-only snapshot of PCIE_0_GDSC, GCC PCIe0 branches/RCGs, TLMM pins (GPIO 20/79/80/81), and PARF LTSSM (if on)
//   2  RPMh VRM rail votes (ldoa5, ldoa9, smpa4, smpa5, smpa6, smpc8, ldoa16), GCC clocks/GDSC/resets, TLMM pinmux,
//      PARF RC setup, and verbatim SM8250 QMP Gen3x1 PCIe0 PHY init
//   3  deassert PERST# (GPIO 79), train DWC PCIe0 link (LTSSM), program outbound MEM/CFG0 iATUs, enumerate QCA6390
//      (0x17cb:0x1101) at BDF 01:00.0 and locate its MSI & PCIe capabilities
//   4  size/assign/map BAR0, program DWC MSI target + PARF BDF->SID (0x1c00/0x1c01) + apps_smmu pass-through (SmmuBypass.h),
//      allocate 64 MiB contiguous DMA window, and publish struct nw_board / struct lx_platform
//   5  hand off to PipaAth11kWifi (nw_wifi_set_platform / nw_wifi_start / worker stepping loop & MSI delivery)
//
// Hardware constants and pure helpers live in WifiPcieBoard.h (host-tested by WifiPcieTests.c).
//
// Darwin IOKit Wi-Fi registry & IONetworkStack publication patterns are cleanly implemented from Darwin daemon ABI
// expectations documented in hakios-xnu-kernel (https://github.com/oosexgang/hakios-xnu-kernel, NOTICE.md, APSL-2.0:
// drivers/iokit/BoardWLAN.cpp & drivers/iokit/MiniIONetworkStack.cpp) and ios-sapphire patches 0157/0158.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include <libkern/zlib.h>
#include <sys/errno.h>
#include <sys/kern_control.h>
#include <sys/kpi_mbuf.h>
#include "GpuPowerBoard.h"
#include "PipaWifiPcie.h"
#include "PipaAirport.h"
#include "SmmuBypass.h"
#include "WifiPcieBoard.h"
#include "pipa_ath11k_abi.h"

extern uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router) __attribute__((weak_import));
IOReturn armcpu_spi_mask(uint32_t intid, bool masked) __attribute__((weak_import));
extern int native_ram_block_gpu_addon(const uint8_t **data, uint64_t *bytes) __attribute__((weak_import));

// Weak imports for PipaAth11kWifi / Ath12kWifi core symbols so stages 1-4 link even without the Wi-Fi archive.
int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b) __attribute__((weak_import));
void nw_board_mac(uint8_t *a) __attribute__((weak_import)); // the address ath11k gives a radio whose firmware reports none
void nw_wifi_set_platform(const struct lx_platform *p) __attribute__((weak_import));
extern unsigned int ath11k_debug_mask __attribute__((weak_import));
void nw_wifi_set_events(const struct nw_wifi_events *ev) __attribute__((weak_import));
void nw_wifi_status_get(struct nw_wifi_status *st) __attribute__((weak_import));
int nw_wifi_bss_count(void) __attribute__((weak_import));
int nw_wifi_bss_get(int i, struct nw_bss_info *out) __attribute__((weak_import));
int nw_wifi_scan(const uint8_t *ssid, size_t len) __attribute__((weak_import));
int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen) __attribute__((weak_import));
void nw_wifi_disconnect(void) __attribute__((weak_import));
int nw_wifi_tx_packet(void *context, size_t length, nw_packet_reader reader, void (*release)(void *)) __attribute__((weak_import));
int nw_wifi_step(void) __attribute__((weak_import));
void nw_wifi_irq_mode(int delivered) __attribute__((weak_import));
void nw_wifi_irq_pending(uint32_t vectors) __attribute__((weak_import));
void nw_wifi_poll(void) __attribute__((weak_import));
unsigned nw_wifi_wait_ms(unsigned maximum) __attribute__((weak_import));
void nw_wifi_stop(void) __attribute__((weak_import));

// Native kernel control endpoint hooks (org.unixnu.wifi.control, Ath12kWifi src/nw_control.c).
int nw_wifi_control_transport_set(const struct nw_control_transport *transport) __attribute__((weak_import));
int nw_wifi_control_attach(uint64_t *session) __attribute__((weak_import));
void nw_wifi_control_detach(uint64_t session) __attribute__((weak_import));
int nw_wifi_control_receive(uint64_t session, size_t length, int (*reader)(void *, void *, size_t), void *context) __attribute__((weak_import));
void nw_wifi_control_writable(uint64_t session) __attribute__((weak_import));

// Embedded QCA6390 hw2.0 firmware blobs assembled in non-const __DATA,__data by build-pipa-ath11k.py.
extern uint8_t pipa_wifi_fw_amss[] __attribute__((weak_import));
extern uint32_t pipa_wifi_fw_amss_size __attribute__((weak_import));
extern uint8_t pipa_wifi_fw_m3[] __attribute__((weak_import));
extern uint32_t pipa_wifi_fw_m3_size __attribute__((weak_import));
extern uint8_t pipa_wifi_fw_board2[] __attribute__((weak_import));
extern uint32_t pipa_wifi_fw_board2_size __attribute__((weak_import));
extern uint8_t pipa_wifi_fw_board[] __attribute__((weak_import));
extern uint32_t pipa_wifi_fw_board_size __attribute__((weak_import));
extern uint8_t pipa_wifi_fw_mac[] __attribute__((weak_import));
extern uint32_t pipa_wifi_fw_mac_size __attribute__((weak_import));

char native_wifi_rows[6][120];
volatile uint32_t native_wifi_stage_req;
volatile uint32_t native_wifi_stage_done;
volatile int native_wifi_error;
volatile uint32_t native_wifi_msi_count;
volatile uint32_t native_wifi_irq_delivered;
volatile uint32_t native_wifi_netstack_ready;
volatile uint32_t native_wifi_wlan_published;
}

// ============================================================================================================================
// Darwin IOKit Registry Stand-Ins for configd InterfaceNamer, wifid, SystemConfiguration, and MobileGestalt
// ============================================================================================================================
// By default we use Pipa-prefixed IOKit classes so linking against kernelcaches that already include IONetworkingFamily or
// IO80211Family causes zero symbol collisions. Define PIPA_WIFI_PROVIDE_MINI_IONET_CLASSES in stripped kernels lacking those
// kexts to expose the exact Darwin class hierarchy (IONetworkStack, IO80211Controller : IOEthernetController : IONetworkController,
// IONetworkInterface).
#ifdef PIPA_WIFI_PROVIDE_MINI_IONET_CLASSES
class IONetworkStack : public IOService {
    OSDeclareDefaultStructors(IONetworkStack)
public:
    bool start(IOService *provider) override;
};
OSDefineMetaClassAndStructors(IONetworkStack, IOService)

class IONetworkStackUserClient : public IOUserClient {
    OSDeclareDefaultStructors(IONetworkStackUserClient)
public:
    bool start(IOService *provider) override;
    IOReturn clientClose(void) override;
    IOReturn setProperties(OSObject *properties) override;
};
OSDefineMetaClassAndStructors(IONetworkStackUserClient, IOUserClient)

class IONetworkController : public IOService {
    OSDeclareDefaultStructors(IONetworkController)
};
OSDefineMetaClassAndStructors(IONetworkController, IOService)

class IOEthernetController : public IONetworkController {
    OSDeclareDefaultStructors(IOEthernetController)
};
OSDefineMetaClassAndStructors(IOEthernetController, IONetworkController)

class IO80211Controller : public IOEthernetController {
    OSDeclareDefaultStructors(IO80211Controller)
};
OSDefineMetaClassAndStructors(IO80211Controller, IOEthernetController)

class IONetworkInterface : public IOService {
    OSDeclareDefaultStructors(IONetworkInterface)
};
OSDefineMetaClassAndStructors(IONetworkInterface, IOService)

using PipaNetStackBase = IONetworkStack;
using PipaNetStackUCBase = IONetworkStackUserClient;
using PipaWlanCtrlClass = IO80211Controller;
using PipaWlanIfaceBase = IONetworkInterface;
#else
class PipaNetworkStack : public IOService {
    OSDeclareDefaultStructors(PipaNetworkStack)
public:
    bool start(IOService *provider) override;
};
OSDefineMetaClassAndStructors(PipaNetworkStack, IOService)

class PipaNetworkStackUserClient : public IOUserClient {
    OSDeclareDefaultStructors(PipaNetworkStackUserClient)
public:
    bool start(IOService *provider) override;
    IOReturn clientClose(void) override;
    IOReturn setProperties(OSObject *properties) override;
};
OSDefineMetaClassAndStructors(PipaNetworkStackUserClient, IOUserClient)

class PipaWLANController : public IOService {
    OSDeclareDefaultStructors(PipaWLANController)
};
OSDefineMetaClassAndStructors(PipaWLANController, IOService)

using PipaNetStackBase = PipaNetworkStack;
using PipaNetStackUCBase = PipaNetworkStackUserClient;
using PipaWlanCtrlClass = PipaWLANController;
using PipaWlanIfaceBase = IOService;
#endif

class PipaWLANInterface : public PipaWlanIfaceBase {
    OSDeclareDefaultStructors(PipaWLANInterface)
public:
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
                           OSDictionary *properties, IOUserClient **handler) override;
};
OSDefineMetaClassAndStructors(PipaWLANInterface, PipaWlanIfaceBase)

namespace {

wpb_netstack_state gNetStack;

bool serviceMetaClassPresent(const char *className) {
    const OSSymbol *sym = OSSymbol::withCString(className);
    if (!sym) return false;
    bool exists = (OSMetaClass::getMetaClassWithName(sym) != nullptr);
    sym->release();
    return exists;
}

IOService *publishChildService(IOService *service, IOService *provider, const char *name) {
    if (!service || !provider || !service->attach(provider)) {
        OSSafeReleaseNULL(service);
        return nullptr;
    }
    service->setName(name);
    if (!service->start(provider)) {
        service->detach(provider);
        service->release();
        return nullptr;
    }
    service->registerService();
    return service;
}

} // namespace

bool PipaNetStackBase::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
#ifdef PIPA_WIFI_PROVIDE_MINI_IONET_CLASSES
    setProperty(kIOUserClientClassKey, WPB_REG_NETSTACK_UC_CLASS);
#else
    setProperty(kIOUserClientClassKey, "PipaNetworkStackUserClient");
#endif
    setName(WPB_REG_NETSTACK_CLASS);
    registerService();
    return true;
}

bool PipaNetStackUCBase::start(IOService *provider) {
    if (!IOUserClient::start(provider)) return false;
    (void)wpb_netstack_open(&gNetStack);
    if (gNetStack.stack_open_count <= 8u) {
        IOLog("PipaWifiPcie: %s opened (%u); registry busy=%u\n",
              WPB_REG_NETSTACK_CLASS, gNetStack.stack_open_count,
              static_cast<unsigned>(IOService::getServiceRoot()->getBusyState()));
    }
    return true;
}

IOReturn PipaNetStackUCBase::clientClose(void) {
    if (!isInactive()) terminate();
    return kIOReturnSuccess;
}

IOReturn PipaNetStackUCBase::setProperties(OSObject *properties) {
    (void)properties;
    (void)wpb_netstack_handle_name_req(&gNetStack);
    if (gNetStack.stack_name_refused <= 4u) {
        IOLog("PipaWifiPcie: %s naming request refused (BSD interface already named)\n", WPB_REG_NETSTACK_CLASS);
    }
    return kIOReturnUnsupported;
}

IOReturn PipaWLANInterface::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                          OSDictionary *properties, IOUserClient **handler) {
    (void)owningTask;
    (void)securityID;
    (void)properties;
    (void)handler;
    (void)wpb_netstack_wlan_uc_refuse(&gNetStack);
    if (gNetStack.wlan_uc_refused <= 8u) {
        IOLog("PipaWifiPcie: PipaWLANInterface newUserClient(type=%u) -> kIOReturnUnsupported (IOCTL fallback)\n",
              static_cast<unsigned>(type));
    }
    return kIOReturnUnsupported;
}

// BHI download report rows (before/after the doorbell: link status, iATU/image), printed again by BootRamoops.c before the timed
// restart because the boot-time lines are overwritten once the 2 MiB console ring wraps.
extern "C" {
char pipa_wifi_bhi_row[6][240];
}

namespace {

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
    size_t len = 0;
};

bool mapRegion(uint64_t phys, uint64_t length, Region &region) {
    IODeviceMemory *memory = IODeviceMemory::withRange(phys, length);
    if (!memory) return false;
    region.keep = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    memory->release();
    region.va = region.keep ? static_cast<uintptr_t>(region.keep->getVirtualAddress()) : 0;
    region.len = region.va ? static_cast<size_t>(length) : 0;
    return region.va != 0;
}

void unmapRegion(Region &region) {
    region.va = 0;
    region.len = 0;
    region.keep.reset();
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

void cacheRange(void *p, size_t len, int op) { // 0 clean, 1 clean+invalidate, 2 invalidate
    if (!p || !len) return;
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    size_t line = 4u << ((ctr >> 16) & 15u);
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1u);
    uintptr_t end = reinterpret_cast<uintptr_t>(p) + len;
    for (; a < end; a += line) {
        if (op == 0) __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
        else if (op == 1) __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
        else __asm__ volatile("dc ivac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

// Simple lock-guarded block allocator over the 64 MiB physically contiguous DMA pool.
// Every allocation is 4 KiB-aligned for MHI/CE/DP descriptor rings and packet buffers.
struct DmaBlock {
    uint32_t offset;
    uint32_t size;
    bool used;
};

constexpr unsigned kMaxDmaBlocks = 16384;   // 2026-12-09: ath11k fills a 4096-entry RX refill ring at pdev attach

struct WifiSession {
    Region gcc, tlmm, parf, phy, dbi, atu, cfg, smmu, bar0;
    IOBufferMemoryDescriptor *dmaDesc = nullptr;
    IOBufferMemoryDescriptor *msiDesc = nullptr;
    IOMemoryMap *dmaMap = nullptr;     // unused: the pool now has one cacheable view (2026-12-08)
    uint8_t *dmaVirt = nullptr;
    uint64_t dmaPhys = 0;
    uint64_t dmaBus = 0;               // device-visible (32-bit) address of the pool through inbound iATU region 0
    size_t dmaTotal = 0;
    uint64_t msiTargetPhys = 0;
    uint64_t msiBus = 0;               // 32-bit MSI target: the pool's last page through the inbound iATU window
    uint32_t vregsVoted = 0;
    int smmuSlotRc = -1, smmuSlotEp = -1, smmuBank = -1;
    wpb_snapshot snap = {};
    wpb_enum_info ep = {};
    wpb_bar_msi_info barMsi = {};
    DmaBlock blocks[kMaxDmaBlocks];
    unsigned blockCount = 0;
    IOLock *dmaLock = nullptr;
    bool ready = false;
    bool running = false;
    bool linkUp = false;
    bool hasMac = false;
    uint8_t mac[6] = {};
    bool diagnostics = false;
    volatile uint32_t wakePending = 0;
    volatile uint32_t pendingMsiBits = 0;
    volatile uint32_t stopRequested = 0;
    bool irqAttached = false;
    bool irqModeEnabled = false;
    volatile uint32_t txQueued = 0;
    volatile uint32_t txDropped = 0;
    volatile uint32_t rxFrames = 0;
    volatile uint32_t ctlConnects = 0;
    volatile uint32_t fwServedMask = 0;
};

WifiSession gWifi;

inline void signalWorkerWake(void) {
    __atomic_store_n(&gWifi.wakePending, 1u, __ATOMIC_RELEASE);
    thread_wakeup(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gWifi.wakePending)));
}

void wifiMsiSpiHandler(void *) {
    if (!gWifi.dbi.va) return;
    uint32_t status = rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS);
    if (!status) return;
    wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS, status);
    __atomic_fetch_or(&gWifi.pendingMsiBits, status, __ATOMIC_RELEASE);
    __atomic_fetch_add(&native_wifi_msi_count, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&native_wifi_irq_delivered, 1u, __ATOMIC_RELEASE);
    signalWorkerWake();
}
pipa_wifi_fw_loader_fn gFwLoader = nullptr;

// ---- org.unixnu.wifi.control kernel control socket transport ----
constexpr unsigned kMaxCtrlClients = 8u;
struct CtrlClient {
    uint32_t unit;
    uint64_t session;
    bool active;
};
IOLock *gCtrlLock = nullptr;
kern_ctl_ref gCtrlRef = nullptr;
CtrlClient gCtrlClients[kMaxCtrlClients] = {};

int ctrlMbufRead(void *ctx, void *dst, size_t len) {
    mbuf_t m = static_cast<mbuf_t>(ctx);
    if (!m || !dst) return -EINVAL;
    return mbuf_copydata(m, 0, len, dst) == 0 ? 0 : -EIO;
}

errno_t ctrlError(int status);
errno_t ctrlOnConnect(kern_ctl_ref kctlref, struct sockaddr_ctl *sac, void **unitinfo) {
    (void)kctlref;
    if (!sac || !unitinfo || !&nw_wifi_control_attach || !gCtrlLock) return ENOTSUP;
    uint64_t session = 0;
    int rc = nw_wifi_control_attach(&session);
    if (rc != 0) return ctrlError(rc);

    IOLockLock(gCtrlLock);
    int slot = -1;
    for (unsigned i = 0; i < kMaxCtrlClients; ++i) {
        if (!gCtrlClients[i].active) {
            gCtrlClients[i] = { sac->sc_unit, session, true };
            slot = static_cast<int>(i);
            break;
        }
    }
    IOLockUnlock(gCtrlLock);

    if (slot < 0) {
        if (&nw_wifi_control_detach) nw_wifi_control_detach(session);
        return ENOBUFS;
    }
    *unitinfo = reinterpret_cast<void *>(static_cast<uintptr_t>(session));
    __atomic_fetch_add(&gWifi.ctlConnects, 1u, __ATOMIC_RELAXED);
    signalWorkerWake();
    IOLog("PipaWifiPcie: control client connected (unit=%u slot=%d)\n", sac->sc_unit, slot);
    return 0;
}

errno_t ctrlOnDisconnect(kern_ctl_ref kctlref, u_int32_t unit, void *unitinfo) {
    (void)kctlref;
    uint64_t session = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(unitinfo));
    if (gCtrlLock) {
        IOLockLock(gCtrlLock);
        for (unsigned i = 0; i < kMaxCtrlClients; ++i) {
            if (gCtrlClients[i].active && gCtrlClients[i].unit == unit) {
                if (!session) session = gCtrlClients[i].session;
                gCtrlClients[i].active = false;
                break;
            }
        }
        IOLockUnlock(gCtrlLock);
    }
    if (session && &nw_wifi_control_detach) nw_wifi_control_detach(session);
    signalWorkerWake();
    return 0;
}

// UniXNU include/nw_control.h status order (pipa does not include that header); errno mapping as UniXNU-sheng WifiProbe.cpp.
errno_t ctrlError(int status) {
    switch (status) {
    case 0: return 0;           // NW_CONTROL_OK
    case 1: return EINVAL;      // INVALID
    case 2: return EWOULDBLOCK; // BUSY
    case 3: return ENXIO;       // NOT_READY
    case 4: return EACCES;      // AUTH_FAILED
    case 5: return ETIMEDOUT;   // TIMED_OUT
    case 6: return EOPNOTSUPP;  // UNSUPPORTED
    case 7: return ENOBUFS;     // NO_MEMORY
    case 8: return ENOENT;      // NOT_FOUND
    case 10: return ESTALE;     // STALE
    default: return EIO;
    }
}

// The supplicant's client (Ath12kWifi userspace/nw_control_client.c) reads its session with getsockopt(NW_CONTROL_GET_SESSION = 1)
// right after connect; without this handler the open fails and the supplicant exits with status 255 (wifi-supp trials).
errno_t ctrlOnGetOpt(kern_ctl_ref, u_int32_t, void *unitinfo, int opt, void *data, size_t *len) {
    if (opt != 1) return ENOPROTOOPT;
    if (!len) return EINVAL;
    if (!data || *len < sizeof(uint64_t)) { *len = sizeof(uint64_t); return EMSGSIZE; }
    const uint64_t session = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(unitinfo));
    memcpy(data, &session, sizeof session);
    *len = sizeof session;
    return 0;
}

void ctrlOnRcvd(kern_ctl_ref, u_int32_t, void *unitinfo, int) {
    const uint64_t session = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(unitinfo));
    if (session && &nw_wifi_control_writable) nw_wifi_control_writable(session);
}

errno_t ctrlOnSend(kern_ctl_ref kctlref, u_int32_t unit, void *unitinfo, mbuf_t m, int flags) {
    (void)kctlref;
    (void)unit;
    (void)flags;
    uint64_t session = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(unitinfo));
    if (!m) return EINVAL;
    size_t len = mbuf_pkthdr_len(m);
    errno_t err = 0;
    if (!session || !&nw_wifi_control_receive) {
        err = ENOTCONN;
    } else {
        int rc = nw_wifi_control_receive(session, len, ctrlMbufRead, m);
        err = ctrlError(rc);
    }
    mbuf_freem(m);
    signalWorkerWake();
    return err;
}

int ctrlTransportSend(void *ctx, uint64_t session, const void *bytes, size_t length) {
    (void)ctx;
    if (!gCtrlRef || !gCtrlLock || !bytes || !length) return NW_CONTROL_SEND_CLOSED;
    uint32_t unit = 0;
    bool found = false;
    IOLockLock(gCtrlLock);
    for (unsigned i = 0; i < kMaxCtrlClients; ++i) {
        if (gCtrlClients[i].active && gCtrlClients[i].session == session) {
            unit = gCtrlClients[i].unit;
            found = true;
            break;
        }
    }
    IOLockUnlock(gCtrlLock);
    if (!found) return NW_CONTROL_SEND_CLOSED;
    errno_t err = ctl_enqueuedata(gCtrlRef, unit, const_cast<void *>(bytes), length, CTL_DATA_EOR);
    if (err == 0) return NW_CONTROL_SEND_OK;
    if (err == ENOBUFS || err == EAGAIN) return NW_CONTROL_SEND_AGAIN;
    return NW_CONTROL_SEND_CLOSED;
}

void ctrlTransportWake(void *ctx) {
    (void)ctx;
    signalWorkerWake();
}

bool registerWifiControlSocket() {
    if (gCtrlRef) return true;
    if (!gCtrlLock) gCtrlLock = IOLockAlloc();
    if (!gCtrlLock) return false;
    if (&nw_wifi_control_transport_set) {
        const nw_control_transport transport = { nullptr, ctrlTransportSend, ctrlTransportWake };
        (void)nw_wifi_control_transport_set(&transport);
    }
    struct kern_ctl_reg reg = {};
    strlcpy(reg.ctl_name, PIPA_WIFI_CONTROL_NAME, sizeof reg.ctl_name);
    reg.ctl_flags = CTL_FLAG_PRIVILEGED | CTL_FLAG_REG_EXTENDED;
    reg.ctl_sendsize = 256u * 1024u;
    reg.ctl_recvsize = 512u * 1024u;
    reg.ctl_connect = ctrlOnConnect;
    reg.ctl_disconnect = ctrlOnDisconnect;
    reg.ctl_send = ctrlOnSend;
    reg.ctl_getopt = ctrlOnGetOpt;
    reg.ctl_rcvd = ctrlOnRcvd;
    errno_t err = ctl_register(&reg, &gCtrlRef);
    if (err != 0) {
        IOLog("PipaWifiPcie: ctl_register(%s) failed: %d\n", PIPA_WIFI_CONTROL_NAME, err);
        gCtrlRef = nullptr;
        return false;
    }
    IOLog("PipaWifiPcie: registered kernel control socket %s\n", PIPA_WIFI_CONTROL_NAME);
    return true;
}

// ---- ath11k/mac80211 -> PipaEthernet (en0) RX & link events ----
void wifiEvScanDone(void) {
    int n = (&nw_wifi_bss_count) ? nw_wifi_bss_count() : 0;
    static unsigned said;
    if (said++ < 32) IOLog("PipaWifiPcie: scan complete (%d BSS seen)\n", n);
    if (&pipa_airport_scan_done) pipa_airport_scan_done();
}

void wifiEvConnectDone(int result) {
    bool up = (result == NW_RES_OK) && !(&pipa_airport_link_hidden && pipa_airport_link_hidden());
    gWifi.linkUp = up;
    uint64_t speedBps = up ? 150000000ULL : 0ULL;
    if (&nw_wifi_status_get) {
        nw_wifi_status st = {};
        nw_wifi_status_get(&st);
        if (wpb_wlan_mac_valid(st.mac)) {
            memcpy(gWifi.mac, st.mac, 6u);
            gWifi.hasMac = true;
            if (&pipa_eth_set_mac) pipa_eth_set_mac(st.mac);
        }
        if (up && st.tx_rate_100kbps > 0u) {
            speedBps = static_cast<uint64_t>(st.tx_rate_100kbps) * 100000ULL;
        }
    }
    if (&pipa_eth_set_link) pipa_eth_set_link(up ? 1 : 0, speedBps);
    IOLog("PipaWifiPcie: connect_done result=%d link=%d speed=%llu\n",
          result, up ? 1 : 0, static_cast<unsigned long long>(speedBps));
    if (&pipa_airport_connect_done) pipa_airport_connect_done(result);
}

void wifiEvLinkLost(int reason) {
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
    IOLog("PipaWifiPcie: link_lost reason=%d\n", reason);
    if (&pipa_airport_link_lost) pipa_airport_link_lost(reason);
}

void wifiEvRx(const uint8_t *eth, size_t len) {
    if (!eth || len < 14u) return;
    __atomic_fetch_add(&gWifi.rxFrames, 1u, __ATOMIC_RELAXED);
    if (&pipa_eth_rx_frame) pipa_eth_rx_frame(eth, len);
}

void wifiEvRxFlush(void) {
    if (&pipa_eth_rx_flush) pipa_eth_rx_flush();
}

void wifiEvRxPacket(void *context, size_t length, nw_packet_reader reader) {
    if (!reader || length < 14u) return;
    __atomic_fetch_add(&gWifi.rxFrames, 1u, __ATOMIC_RELAXED);
    if (&pipa_eth_rx_packet) pipa_eth_rx_packet(context, length, reader);
}

void wifiEvLinkUpdate(const struct nw_wifi_status *st) {
    if (!st) return;
    if (wpb_wlan_mac_valid(st->mac)) {
        memcpy(gWifi.mac, st->mac, 6u);
        gWifi.hasMac = true;
        if (&pipa_eth_set_mac) pipa_eth_set_mac(st->mac);
    }
    if (st->state == NW_STA_UP && !(&pipa_airport_link_hidden && pipa_airport_link_hidden())) {
        gWifi.linkUp = true;
        uint64_t speedBps = st->tx_rate_100kbps ? static_cast<uint64_t>(st->tx_rate_100kbps) * 100000ULL : 150000000ULL;
        if (&pipa_eth_set_link) pipa_eth_set_link(1, speedBps);
    }
    if (&pipa_airport_link_update) pipa_airport_link_update(st);
}

const nw_wifi_events kWifiEvents = {
    wifiEvScanDone,
    wifiEvConnectDone,
    wifiEvLinkLost,
    wifiEvRx,
    wifiEvRxFlush,
    wifiEvRxPacket,
    wifiEvLinkUpdate,
    nullptr,  // rx_packet_ex: optional, no HW-checksum RX hook
};

int txMbufRead(void *context, size_t offset, void *destination, size_t length) {
    mbuf_t m = static_cast<mbuf_t>(context);
    if (!m || !destination) return -EINVAL;
    return mbuf_copydata(m, offset, length, destination) == 0 ? 0 : -EIO;
}

void txMbufRelease(void *context) {
    mbuf_t m = static_cast<mbuf_t>(context);
    if (m) mbuf_freem(m);
}

uintptr_t winBase(const WifiSession &s, unsigned win) {
    switch (win) {
    case WPB_WIN_GCC:  return s.gcc.va;
    case WPB_WIN_TLMM: return s.tlmm.va;
    case WPB_WIN_PARF: return s.parf.va;
    case WPB_WIN_PHY:  return s.phy.va;
    case WPB_WIN_DBI:  return s.dbi.va;
    case WPB_WIN_ATU:  return s.atu.va;
    case WPB_WIN_CFG:  return s.cfg.va;
    case WPB_WIN_SMMU: return s.smmu.va;
    default: return 0;
    }
}

uint32_t wpbRd(void *ctx, unsigned win, uint32_t off) {
    uintptr_t b = winBase(*static_cast<WifiSession *>(ctx), win);
    return b ? rd32(b, off) : 0xffffffffu;
}

void wpbWr(void *ctx, unsigned win, uint32_t off, uint32_t val) {
    uintptr_t b = winBase(*static_cast<WifiSession *>(ctx), win);
    if (b) wr32(b, off, val);
}

void wpbDelayUs(void *, unsigned us) {
    if (us >= 2000u) IOSleep(us / 1000u);
    else IODelay(us);
}

extern "C" void pipa_wifi_fault_snapshot(unsigned poll);

uint32_t smmuRd(void *ctx, unsigned off) {
    return rd32(reinterpret_cast<uintptr_t>(ctx), off);
}

void smmuWr(void *ctx, unsigned off, uint32_t val) {
    wr32(reinterpret_cast<uintptr_t>(ctx), off, val);
}

// Diagnostics for the BHI download (called from the MHI status poll): the SMMU's global fault state, the shared bypass bank's fault
// state, and PCIe0's PARF interrupt status, LTSSM and the root port's PCI status word, to see a fault latched before a reset.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
extern "C" void pipa_wifi_fault_snapshot(unsigned poll) {
    if (!gWifi.smmu.va || !gWifi.parf.va || !gWifi.dbi.va) return;
    const uintptr_t smmu = gWifi.smmu.va;
    const uint32_t idr1 = rd32(smmu, 0x24u);
    const uint32_t pages = 1u << (((idr1 >> 28) & 7u) + 1u);
    const uint32_t bank = gWifi.smmuBank >= 0 ? static_cast<uint32_t>(gWifi.smmuBank) : 0u;
    const uintptr_t cb = smmu + static_cast<uintptr_t>(pages + bank) * 4096u;
    IOLog("PipaWifiPcie: snap %u sGFSR=%08x sGFSYNR=%08x/%08x cb%u FSR=%08x FAR=%08x%08x FSYNR0=%08x parf int=%08x ltssm=%08x rp_sts=%08x\n",
          poll, rd32(smmu, 0x48u), rd32(smmu, 0x50u), rd32(smmu, 0x54u), bank, rd32(cb, 0x58u), rd32(cb, 0x64u), rd32(cb, 0x60u),
          rd32(cb, 0x68u), rd32(gWifi.parf.va, WPB_PARF_INT_ALL_STATUS), rd32(gWifi.parf.va, WPB_PARF_LTSSM), rd32(gWifi.dbi.va, 0x04u));
}

// Offset of a standard (id < 0x100) or extended (id >= 0x100, id - 0x100 is the extended id) capability, or 0.
static unsigned pipaFindCap(uintptr_t cfg, unsigned id) {
    if (id < 0x100u) {
        unsigned off = rd32(cfg, 0x34u) & 0xfcu;
        for (unsigned i = 0; off >= 0x40u && i < 48u; ++i) {
            const uint32_t hdr = rd32(cfg, off);
            if ((hdr & 0xffu) == id) return off;
            off = (hdr >> 8) & 0xfcu;
        }
        return 0;
    }
    unsigned off = 0x100u;
    for (unsigned i = 0; off >= 0x100u && off < 0x1000u && i < 48u; ++i) {
        const uint32_t hdr = rd32(cfg, off);
        if (hdr == 0u || hdr == 0xffffffffu) return 0;
        if ((hdr & 0xffffu) == id - 0x100u) return off;
        off = (hdr >> 20) & 0xffcu;
    }
    return 0;
}

// BHI download report (before and after the doorbell): the endpoint's and root port's PCI status words (received/signalled
// master and target aborts), PCIe device status and AER uncorrectable status, inbound iATU region 0 as read back, and the
// first words the device should fetch. A failed upstream read shows up as an abort bit; a clean path points at the image.
extern "C" void pipa_wifi_bhi_report(unsigned phase, unsigned long long bus, unsigned long len) {
    if (!gWifi.cfg.va || !gWifi.dbi.va || !gWifi.atu.va) return;
    const uintptr_t ep = gWifi.cfg.va, rp = gWifi.dbi.va, atu = gWifi.atu.va;
    const unsigned epX = pipaFindCap(ep, 0x10u), rpX = pipaFindCap(rp, 0x10u);
    const unsigned epA = pipaFindCap(ep, 0x101u), rpA = pipaFindCap(rp, 0x101u);
    const uint32_t ib = WPB_ATU_IB_BASE(0);
    uint32_t w[4] = { 0, 0, 0, 0 };
    if (gWifi.dmaVirt && bus >= gWifi.dmaBus && bus + 16u <= gWifi.dmaBus + gWifi.dmaTotal) {
        const volatile uint32_t *p = reinterpret_cast<const volatile uint32_t *>(gWifi.dmaVirt + (bus - gWifi.dmaBus));
        for (unsigned i = 0; i < 4u; ++i) w[i] = p[i];
    }
    char *rowA = pipa_wifi_bhi_row[(phase & 1u) * 2u], *rowB = pipa_wifi_bhi_row[(phase & 1u) * 2u + 1u];
    snprintf(rowA, sizeof pipa_wifi_bhi_row[0], "bhi%u ep sts=%08x devsts=%08x aer=%x:%08x/%08x | rp sts=%08x secsts=%08x devsts=%08x aer=%x:%08x/%08x",
          phase, rd32(ep, 0x04u), epX ? rd32(ep, epX + 0x08u) : 0u, epA, epA ? rd32(ep, epA + 0x04u) : 0u,
          epA ? rd32(ep, epA + 0x10u) : 0u, rd32(rp, 0x04u), rd32(rp, 0x1cu), rpX ? rd32(rp, rpX + 0x08u) : 0u, rpA,
          rpA ? rd32(rp, rpA + 0x04u) : 0u, rpA ? rd32(rp, rpA + 0x10u) : 0u);
    snprintf(rowB, sizeof pipa_wifi_bhi_row[0], "bhi%u ib0 ctrl=%08x/%08x base=%08x%08x limit=%08x target=%08x%08x | img bus=%llx len=%lx words=%08x %08x %08x %08x",
          phase, rd32(atu, ib + WPB_ATU_UNR_CTRL1), rd32(atu, ib + WPB_ATU_UNR_CTRL2), rd32(atu, ib + WPB_ATU_UNR_UPPER_BASE),
          rd32(atu, ib + WPB_ATU_UNR_LOWER_BASE), rd32(atu, ib + WPB_ATU_UNR_LOWER_LIMIT), rd32(atu, ib + WPB_ATU_UNR_UPPER_TARGET),
          rd32(atu, ib + WPB_ATU_UNR_LOWER_TARGET), bus, len, w[0], w[1], w[2], w[3]);
    IOLog("PipaWifiPcie: %s\nPipaWifiPcie: %s\n", rowA, rowB);
}

// Write the CPU's view of the whole DMA pool back to DRAM before a firmware doorbell (BHI image, BHIe vector table and segments).
extern "C" void pipa_wifi_dma_clean_all(void) {
    if (gWifi.dmaVirt && gWifi.dmaTotal) cacheRange(gWifi.dmaVirt, gWifi.dmaTotal, 1);
}

// MHI event rings (2026-12-09 trial: device in SBL and M0, the host never handled an event). Coherent MHI memory lives in
// the one cacheable pool view. pipa-wifi-evinv (default 1) lets the MHI core invalidate event ring context and elements before
// it reads the device's read pointer and clean the CPU-written write pointers; 0 keeps the previous behaviour for A/B.
static int gWifiEvInv = 1;
// pipa-ath11k-dbg=<mask>: ath11k debug mask (BOOT 0x20, QMI 0x40, HTC 0x4, WMI 0x2, MAC 0x10). Level-7 lines print when set.
static unsigned gAth11kDbg = 0;
extern "C" void pipa_wifi_dma_sync_cpu(const volatile void *p, unsigned long len, int op) {
    if (!gWifiEvInv || !gWifi.dmaVirt || !p || !len) return;
    const uintptr_t base = reinterpret_cast<uintptr_t>(gWifi.dmaVirt), a = reinterpret_cast<uintptr_t>(p);
    if (a < base || a + len > base + gWifi.dmaTotal) return;
    cacheRange(const_cast<void *>(const_cast<const void *>(p)), len, op == 0 ? 0 : 2);
}

// Event ring report (late row 1, which repeats the bhi1 iATU row before it): logs each change of the device read pointer per ring (first 64) and whether the cached copy differed.
extern "C" void pipa_wifi_ev_report(unsigned er, unsigned long long cached, unsigned long long fresh, unsigned long long local,
                                    unsigned long long base, unsigned long long len, const void *first) {
    static unsigned long long last[8];
    static uint32_t calls[8], logged, stale;
    if (er >= 8u) return;
    ++calls[er];
    if (cached != fresh) ++stale;
    if (fresh == last[er] && calls[er] != 1u && calls[er] != 5000u) return;
    last[er] = fresh;
    const uint32_t *w = static_cast<const uint32_t *>(first);
    if (++logged <= 64u)
        IOLog("PipaWifiPcie: ev er=%u calls=%u cached=%llx fresh=%llx local=%llx base=%llx len=%llx stale=%u msi=%u el=%08x %08x %08x %08x\n",
              er, calls[er], cached, fresh, local, base, len, stale, native_wifi_msi_count, w ? w[0] : 0u, w ? w[1] : 0u,
              w ? w[2] : 0u, w ? w[3] : 0u);
    snprintf(pipa_wifi_bhi_row[1], sizeof pipa_wifi_bhi_row[1],
             "ev er=%u calls=%u cached=%llx fresh=%llx local=%llx stale=%u msi=%u evinv=%d", er, calls[er], cached, fresh, local,
             stale, native_wifi_msi_count, gWifiEvInv);
}

// BHI error registers after a failed download (ERROR_CODE, DBG1..3), kept for the late re-print.
extern "C" void pipa_wifi_bhi_error_row(unsigned status, unsigned code, unsigned dbg1, unsigned dbg2, unsigned dbg3) {
    snprintf(pipa_wifi_bhi_row[4], sizeof pipa_wifi_bhi_row[4], "bhi status=%u error_code=%08x dbg=%08x/%08x/%08x", status, code, dbg1,
             dbg2, dbg3);
}

// Send an active-only 3-command VRM regulator vote (voltage, mode, enable) via SM8250 apps_rsc DRV2 (0x18220000),
// matching the exact RPMh RSC sequence verified on pipa in GpuProbe.cpp:377-428.
int rpmhVoteVreg(volatile uint32_t *drv, uint32_t baseAddr, uint32_t mv, uint32_t mode) {
    auto r = [&](uint32_t off) -> uint32_t { return drv[off / 4u]; };
    auto w = [&](uint32_t off, uint32_t v) {
        drv[off / 4u] = v;
        __asm__ volatile("dsb sy" ::: "memory");
    };
    const uint32_t config = r(0x0cu);
    const uint32_t tcsCount = (config >> 12) & 0x3fu;
    const uint32_t perTcs = (config >> 27) & 0x1fu;
    constexpr uint32_t kTcsBase = 0xd00u, kTcsStride = 672u, kCmdStride = 20u;
    auto tcs = [&](unsigned id, uint32_t reg) -> uint32_t { return kTcsBase + kTcsStride * id + reg; };

    if (tcsCount < 2u || perTcs < 3u) return -1;
    unsigned id = 2u;
    for (unsigned wait = 0; wait < 50u && id == 2u; ++wait) {
        for (unsigned cand = 0; cand < 2u; ++cand) {
            if (r(tcs(cand, 0x18u))) { id = cand; break; }
        }
        if (id == 2u) IODelay(20u);
    }
    if (id == 2u) return -1;

    const uint32_t addrs[3] = {
        baseAddr + WPB_VRM_REG_VOLTAGE,
        baseAddr + WPB_VRM_REG_MODE,
        baseAddr + WPB_VRM_REG_ENABLE,
    };
    const uint32_t datas[3] = { mv & 0x1fffu, mode & 0x7u, 1u };

    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) | (1u << id));
    for (unsigned c = 0; c < 3u; ++c) {
        w(tcs(id, 0x30u) + kCmdStride * c, 8u | (1u << 16) | (1u << 8)); // len=8, write, response required
        w(tcs(id, 0x34u) + kCmdStride * c, addrs[c]);
        w(tcs(id, 0x38u) + kCmdStride * c, datas[c]);
    }
    w(tcs(id, 0x1cu), 0x7u);
    uint32_t ctrl = r(tcs(id, 0x14u));
    ctrl &= ~(1u << 24); w(tcs(id, 0x14u), ctrl);
    ctrl &= ~(1u << 16); w(tcs(id, 0x14u), ctrl);
    w(tcs(id, 0x14u), 1u << 16);
    w(tcs(id, 0x14u), (1u << 16) | (1u << 24));

    unsigned polls = 0;
    for (; polls < 2000u && !(r(kTcsBase + 0x04u) & (1u << id)); ++polls) IODelay(5u);
    w(kTcsBase + 0x08u, 1u << id);
    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) & ~(1u << id));
    return (polls < 2000u) ? 0 : -2;
}

// One active-only RPMh BCM vote through apps_rsc DRV2: the encoding and TCS sequence of GpuProbe.cpp rpmhVoteDdr (device-verified).
// Returns the command status word (bit 16 = completed), or a negative value when no TCS is idle / the request does not complete.
int rpmhVoteBcm(volatile uint32_t *drv, uint32_t addr, uint32_t data) {
    auto r = [&](uint32_t off) -> uint32_t { return drv[off / 4u]; };
    auto w = [&](uint32_t off, uint32_t v) { drv[off / 4u] = v; __asm__ volatile("dsb sy" ::: "memory"); };
    constexpr uint32_t kTcsBase = 0xd00u, kTcsStride = 672u;
    auto tcs = [&](unsigned id, uint32_t reg) -> uint32_t { return kTcsBase + kTcsStride * id + reg; };
    unsigned id = 2u;
    for (unsigned wait = 0; wait < 50u && id == 2u; ++wait) {
        for (unsigned cand = 0; cand < 2u; ++cand) {
            if (r(tcs(cand, 0x18u))) { id = cand; break; }
        }
        if (id == 2u) IODelay(20u);
    }
    if (id == 2u) return -1;
    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) | (1u << id));
    w(tcs(id, 0x30u), 8u | (1u << 16) | (1u << 8));
    w(tcs(id, 0x34u), addr);
    w(tcs(id, 0x38u), data);
    w(tcs(id, 0x1cu), 1u);
    uint32_t ctrl = r(tcs(id, 0x14u));
    ctrl &= ~(1u << 24); w(tcs(id, 0x14u), ctrl);
    ctrl &= ~(1u << 16); w(tcs(id, 0x14u), ctrl);
    w(tcs(id, 0x14u), 1u << 16);
    w(tcs(id, 0x14u), (1u << 16) | (1u << 24));
    unsigned polls = 0;
    for (; polls < 2000u && !(r(kTcsBase + 0x04u) & (1u << id)); ++polls) IODelay(5u);
    uint32_t status = r(tcs(id, 0x3cu));
    w(kTcsBase + 0x08u, 1u << id);
    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) & ~(1u << id));
    return (polls < 2000u) ? static_cast<int>(status) : -2;
}

// Vote all 7 SM8250 PCIe0 PHY + QCA6390 PMU power rails using CMD-DB (0x80860000) and apps_rsc DRV2 (0x18220000).
unsigned enableWifiRegulators() {
    uint64_t dbVa = ml_io_map(WPB_CMD_DB_BASE, WPB_CMD_DB_SIZE);
    uint64_t rscVa = ml_io_map(WPB_RPMH_RSC_DRV2_BASE, WPB_RPMH_RSC_DRV2_SIZE);
    if (!dbVa || !rscVa) {
        IOLog("PipaWifiPcie: RPMh map failed (db=%llx rsc=%llx)\n",
              static_cast<unsigned long long>(dbVa), static_cast<unsigned long long>(rscVa));
        return 0u;
    }
    const uint8_t *db = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(dbVa));
    volatile uint32_t *drv = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(rscVa));

    unsigned ok = 0;
    for (unsigned i = 0; i < WPB_WIFI_VREG_COUNT; ++i) {
        gpb_cmd_db_entry entry = {};
        int found = gpb_cmd_db_find(db, WPB_CMD_DB_SIZE, wpb_wifi_vregs[i].cmd_db_name, &entry);
        if (found == 0 && entry.address) {
            int vr = rpmhVoteVreg(drv, entry.address, wpb_wifi_vregs[i].mv, wpb_wifi_vregs[i].mode);
            if (vr == 0) ++ok;
            else IOLog("PipaWifiPcie: vreg %s (@%#x %umV) vote failed: %d\n",
                       wpb_wifi_vregs[i].cmd_db_name, entry.address, wpb_wifi_vregs[i].mv, vr);
        } else {
            IOLog("PipaWifiPcie: vreg %s not found in CMD-DB (rc=%d addr=%#x)\n",
                  wpb_wifi_vregs[i].cmd_db_name, found, entry.address);
        }
    }
    // PCIe0's DMA path to DRAM: xm_pcie3_0 -> qns_pcie_mem_noc (BCM SN12, Linux v6.6 interconnect/qcom/sm8250.c bcm_sn12)
    // -> qnm_pcie -> qns_llcc (SH0) -> llcc -> ebi (MC0, ACV). The CPU keeps SH0/MC0/ACV alive; SN12 serves only the PCIe
    // masters, and nothing under XNU votes it. Linux's interconnect provider holds every path at its top level until sync_state.
    // Vote SN12 at its top level (commit, valid, x = y = 0x3fff) before the endpoint's first DMA.
    gpb_cmd_db_entry sn12 = {};
    int sn12Found = gpb_cmd_db_find(db, WPB_CMD_DB_SIZE, "SN12", &sn12);
    if (sn12Found == 0 && sn12.address) {
        const uint32_t top = (1u << 30) | (1u << 29) | (0x3fffu << 14) | 0x3fffu;
        int st = rpmhVoteBcm(drv, sn12.address, top);
        IOLog("PipaWifiPcie: BCM SN12 @%#x vote %08x -> status %d (%#x)\n", sn12.address, top, st, static_cast<unsigned>(st));
    } else {
        IOLog("PipaWifiPcie: BCM SN12 not found in CMD-DB (rc=%d addr=%#x)\n", sn12Found, sn12.address);
    }
    IODelay(2000u);
    return ok;
}
#pragma clang attribute pop

// ---- Ath12kWifi / PipaAth11kWifi lx_platform & nw_board callbacks ----

uint64_t platNowNs(void) {
    uint64_t absTime = 0, ns = 0;
    clock_get_uptime(&absTime);
    absolutetime_to_nanoseconds(absTime, &ns);
    return ns;
}

uint64_t platNowMs(void) {
    return platNowNs() / 1000000ULL;
}

uint64_t platBootTimeNs(void) {
    return platNowNs();
}

void platSleepMs(unsigned int ms) {
    IOSleep(ms ? ms : 1u);
}

void platBusyDelayUs(unsigned int us) {
    IODelay(us);
}

// MHI state samples while ath11k waits for the device after BHI (2026-12-08: SBL loaded, then 19 s without SBL/mission mode):
// MHISTATUS, MHICTRL, the BHI execution environment, status and error code, and the BHIe TX vector status. Each change is
// logged (first 48), and the latest sample is kept as row 5 for the late re-print.
static void pipaSampleMhi(void) {
    if (!gWifi.bar0.va) return;
    static uint64_t lastNs;
    static uint32_t last[6], changes, samples;
    const uint64_t now = platNowNs();
    if (now - lastNs < 100000000ULL) return;
    lastNs = now;
    const uintptr_t b = gWifi.bar0.va;
    const uint32_t bhi = rd32(b, 0x28u), bhie = rd32(b, 0x2cu);
    if (bhi >= gWifi.barMsi.bar0_size || bhie >= gWifi.barMsi.bar0_size) return;
    const uint32_t v[6] = { rd32(b, 0x48u), rd32(b, 0x38u), rd32(b, bhi + 0x28u), rd32(b, bhi + 0x2cu), rd32(b, bhi + 0x30u),
                            rd32(b, bhie + 0x44u) };
    ++samples;
    if (memcmp(v, last, sizeof v) != 0) {
        memcpy(last, v, sizeof v);
        ++changes;
        if (changes <= 48u)
            IOLog("PipaWifiPcie: mhi t=%llums mhists=%08x mhictrl=%08x ee=%08x bhists=%08x err=%08x bhie_tx=%08x\n",
                  static_cast<unsigned long long>(now / 1000000ULL), v[0], v[1], v[2], v[3], v[4], v[5]);
    }
    snprintf(pipa_wifi_bhi_row[5], sizeof pipa_wifi_bhi_row[5],
             "mhi last t=%llums samples=%u changes=%u mhists=%08x mhictrl=%08x ee=%08x bhists=%08x err=%08x bhie_tx=%08x",
             static_cast<unsigned long long>(now / 1000000ULL), samples, changes, v[0], v[1], v[2], v[3], v[4], v[5]);
}

void platPoll(void) {
    pipaSampleMhi();
    uint32_t status = __atomic_exchange_n(&gWifi.pendingMsiBits, 0u, __ATOMIC_ACQ_REL);
    if (gWifi.dbi.va) {
        uint32_t live = rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS);
        if (live) {
            wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS, live);
            __atomic_fetch_add(&native_wifi_msi_count, 1u, __ATOMIC_RELAXED);
            status |= live;
        }
    }
    if (!status) return;
    if (&nw_wifi_irq_pending) nw_wifi_irq_pending(status);
}

void platLog(int level, const char *line) {
    if (!line) return;
    static volatile uint32_t infoBudget = 0;
    // Info lines were capped at 400 and BHI polling used them up before the firmware-ready stage; the repeat suppression
    // below now bounds floods, so the cap is 20000.
    if (!(level <= 4 || gWifi.diagnostics || (level == 7 && gAth11kDbg) ||
          (level <= 6 && __atomic_fetch_add(&infoBudget, 1u, __ATOMIC_RELAXED) < 20000u)))
        return;
    // Repeated identical printed lines (the RDDM status callback fires on every polled interrupt round) flooded the 2 MiB
    // console ring and erased the lines before the crash. Print a repeat once, then every 1000th time.
    static char lastLine[160];
    static uint32_t repeats;
    if (strncmp(line, lastLine, sizeof lastLine - 1u) == 0) {
        if ((++repeats % 1000u) == 0u) IOLog("pipa-wifi[%d]: (repeated %u times) %s\n", level, repeats, line);
        return;
    }
    if (repeats) IOLog("pipa-wifi: previous line repeated %u times\n", repeats);
    repeats = 0;
    strlcpy(lastLine, line, sizeof lastLine);
    IOLog("pipa-wifi[%d]: %s\n", level, line);
}

void platHalt(void) {
    IOLog("pipa-wifi: halt requested\n");
}

void *platAlloc(size_t n) {
    constexpr size_t kHdr = 16u;
    size_t total = kHdr + (n ? n : 1u);
    uint8_t *raw = static_cast<uint8_t *>(IOMallocZero(total));
    if (!raw) return nullptr;
    *reinterpret_cast<size_t *>(raw) = total;
    return raw + kHdr;
}

void platFree(void *p) {
    if (!p) return;
    constexpr size_t kHdr = 16u;
    uint8_t *raw = static_cast<uint8_t *>(p) - kHdr;
    size_t total = *reinterpret_cast<size_t *>(raw);
    IOFree(raw, total);
}

void *platDmaAlloc(size_t n, uint64_t *bus) {
    if (!gWifi.dmaVirt || !n || !bus) return nullptr;
    size_t aligned = (n + 4095u) & ~size_t(4095u);
    if (aligned > gWifi.dmaTotal) return nullptr;
    // Natural alignment up to 1 MiB, as Linux's page allocator gives dma_alloc_coherent (2026-12-09: QCA6390 got through QMI
    // only in the one boot whose window, and so every allocation, happened to be 64 KiB-aligned; the 4 KiB-aligned boots
    // crashed ~100 ms after mission mode).
    uint32_t align = 4096u;
    while (align < aligned && align < (1u << 20)) align <<= 1;

    IOLockLock(gWifi.dmaLock);
    // Reuse a free block of sufficient size and alignment first.
    for (unsigned i = 0; i < gWifi.blockCount; ++i) {
        if (!gWifi.blocks[i].used && gWifi.blocks[i].size >= aligned && (gWifi.blocks[i].offset & (align - 1u)) == 0) {
            gWifi.blocks[i].used = true;
            uint32_t off = gWifi.blocks[i].offset;
            IOLockUnlock(gWifi.dmaLock);
            void *va = gWifi.dmaVirt + off;
            memset(va, 0, aligned);
            cacheRange(va, aligned, 1);
            *bus = gWifi.dmaBus + off;
            return va;
        }
    }
    uint32_t top = 0;
    if (gWifi.blockCount > 0) {
        const DmaBlock &last = gWifi.blocks[gWifi.blockCount - 1u];
        top = last.offset + last.size;
    }
    const uint32_t start = (top + align - 1u) & ~(align - 1u);
    if (gWifi.blockCount + 2u > kMaxDmaBlocks || (uint64_t)start + aligned > gWifi.dmaTotal) {
        IOLockUnlock(gWifi.dmaLock);
        return nullptr;
    }
    if (start != top) gWifi.blocks[gWifi.blockCount++] = { top, start - top, false };   // alignment gap stays reusable
    top = start;
    gWifi.blocks[gWifi.blockCount++] = { top, static_cast<uint32_t>(aligned), true };
    IOLockUnlock(gWifi.dmaLock);

    void *va = gWifi.dmaVirt + top;
    memset(va, 0, aligned);
    cacheRange(va, aligned, 1);
    *bus = gWifi.dmaBus + top;
    return va;
}

void platDmaFree(size_t n, void *p, uint64_t bus) {
    (void)n;
    (void)bus;
    if (!gWifi.dmaVirt || !p) return;
    uintptr_t base = reinterpret_cast<uintptr_t>(gWifi.dmaVirt);
    uintptr_t ptr = reinterpret_cast<uintptr_t>(p);
    if (ptr < base || ptr >= base + gWifi.dmaTotal) return;
    uint32_t off = static_cast<uint32_t>(ptr - base);
    IOLockLock(gWifi.dmaLock);
    for (unsigned i = 0; i < gWifi.blockCount; ++i) {
        if (gWifi.blocks[i].offset == off) {
            gWifi.blocks[i].used = false;
            break;
        }
    }
    IOLockUnlock(gWifi.dmaLock);
}

uint64_t platDmaMap(void *p, size_t n, int dir) {
    if (!gWifi.dmaVirt || !p) return 0ULL;
    uintptr_t base = reinterpret_cast<uintptr_t>(gWifi.dmaVirt);
    uintptr_t ptr = reinterpret_cast<uintptr_t>(p);
    if (ptr < base || ptr + n > base + gWifi.dmaTotal) return 0ULL;
    cacheRange(p, n, dir == 1 ? 0 : 1);
    return gWifi.dmaBus + static_cast<uint64_t>(ptr - base);
}

void platDmaSync(uint64_t bus, size_t n, int dir) {
    if (!gWifi.dmaVirt || bus < gWifi.dmaBus || bus + n > gWifi.dmaBus + gWifi.dmaTotal) return;
    void *va = gWifi.dmaVirt + static_cast<size_t>(bus - gWifi.dmaBus);
    cacheRange(va, n, dir == 2 ? 2 : (dir == 1 ? 0 : 1));
}

// ---- NGPUADD2 GpuAddon zlib firmware cache (preloaded before boot-payload-release=1 frees GpuAddon) ----
struct CachedFwSlot {
    const char *fname;
    uint8_t *buf;
    size_t size;
    uint32_t bit;
};

CachedFwSlot gAddonFwCache[] = {
    { WPB_QCA6390_FW_AMSS,   nullptr, 0, 1u << 0 },
    { WPB_QCA6390_FW_M3,     nullptr, 0, 1u << 1 },
    { WPB_QCA6390_FW_BOARD2, nullptr, 0, 1u << 2 },
    { WPB_QCA6390_FW_BOARD,  nullptr, 0, 1u << 3 },
    { "wlan_mac.bin",        nullptr, 0, 1u << 4 },
    // Unattended testing only (pipa-wifi-aj=1): network name on the first line, key on the second. Never in a release addon.
    { "join.txt",            nullptr, 0, 1u << 5 },
    // Bluetooth's (PipaBluetooth.cpp takes them through pipa_addon_firmware): they do not fit the kernel's __DATA.
    { "htbtfw20.tlv",        nullptr, 0, 1u << 6 },
    { "htnv20.bin",          nullptr, 0, 1u << 7 },
};
bool gAddonFwPreloaded = false;

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
voidpf wifiZalloc(voidpf opaque, uInt items, uInt size) {
    (void)opaque;
    size_t payload = static_cast<size_t>(items) * static_cast<size_t>(size);
    size_t total = payload + 16u;
    uint8_t *block = static_cast<uint8_t *>(IOMallocZero(total));
    if (!block) return Z_NULL;
    memcpy(block, &total, sizeof total);
    return block + 16u;
}

void wifiZfree(voidpf opaque, voidpf address) {
    (void)opaque;
    if (!address) return;
    uint8_t *block = static_cast<uint8_t *>(address) - 16u;
    size_t total = 0;
    memcpy(&total, block, sizeof total);
    if (total) IOFree(block, total);
}

uint32_t addonRd32(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, sizeof v);
    return v;
}

uint64_t addonRd64(const uint8_t *p) {
    uint64_t v = 0;
    memcpy(&v, p, sizeof v);
    return v;
}

bool inflateAddonBlob(const uint8_t *packed, size_t packedSize, uint8_t *out, size_t rawSize) {
    z_stream zs = {};
    zs.zalloc = wifiZalloc;
    zs.zfree = wifiZfree;
    zs.next_in = const_cast<Bytef *>(packed);
    zs.avail_in = static_cast<uInt>(packedSize);
    zs.next_out = out;
    zs.avail_out = static_cast<uInt>(rawSize);
    if (inflateInit(&zs) != Z_OK) return false;
    int zr = inflate(&zs, Z_FINISH);
    size_t produced = zs.total_out;
    inflateEnd(&zs);
    return (zr == Z_STREAM_END) && (produced == rawSize);
}

// pipa-wifi-aj=1 (after sheng WifiNet.cpp autoJoin): every 5 s, scan until the supplicant has reported networks and log them; with
// join.txt in the addon (network name, then key), ask for that network once it is seen. Kernel requests go to the supplicant, the
// control owner, which runs SME and WPA. Network names are logged by length and signal only.
const uint8_t *addonFile(const char *name, size_t *size) {
    for (const CachedFwSlot &slot : gAddonFwCache) {
        if (slot.buf && !strcmp(slot.fname, name)) { *size = slot.size; return slot.buf; }
    }
    *size = 0;
    return nullptr;
}
static volatile uint32_t gResumeRxBaseline = 0u;
static volatile uint32_t gResumeCheckPending = 0u;
void wifiAutoJoin(void *, wait_result_t) {
    char ssid[33] = {}, psk[65] = {};
    size_t length = 0;
    const uint8_t *file = addonFile("join.txt", &length);
    if (file && length) {
        size_t i = 0, o = 0;
        while (i < length && file[i] != '\n' && file[i] != '\r' && o < 32) ssid[o++] = static_cast<char>(file[i++]);
        while (i < length && file[i] != '\n') ++i;
        ++i;
        o = 0;
        while (i < length && file[i] != '\n' && file[i] != '\r' && o < 64) psk[o++] = static_cast<char>(file[i++]);
    }
    const size_t sl = strlen(ssid), pl = strlen(psk);
    IOLog("PipaWifiPcie: auto join thread: network name %zu bytes, key %zu bytes\n", sl, pl);
    unsigned lastCount = ~0u;
    unsigned downRounds = 0;   // rounds in a row without a link
    for (unsigned round = 0; !__atomic_load_n(&gWifi.stopRequested, __ATOMIC_ACQUIRE); ++round) {
        IOSleep(downRounds < 24u ? 5000 : 30000);   // back off after about 2 minutes without a link
        if (!&nw_wifi_status_get || !&nw_wifi_bss_count || !&nw_wifi_bss_get || !&nw_wifi_scan) break;
        nw_wifi_status st = {};
        nw_wifi_status_get(&st);
        downRounds = st.state == NW_STA_UP ? 0u : downRounds + 1u;
        if (st.state == NW_STA_UP && __atomic_exchange_n(&gResumeCheckPending, 0u, __ATOMIC_ACQ_REL)) {
            const uint32_t rxNow = __atomic_load_n(&gWifi.rxFrames, __ATOMIC_RELAXED);
            if (rxNow == __atomic_load_n(&gResumeRxBaseline, __ATOMIC_RELAXED) && &nw_wifi_disconnect) {
                IOLog("PipaWifiPcie: resume link UP but RX stalled (%u); forcing reconnect\n", rxNow);
                nw_wifi_disconnect();
                downRounds = 1u;
                continue;
            }
        }
        const int n = nw_wifi_bss_count();
        // Detailed scan lines only early in the boot: the RAM log is small and this loop no longer ends.
        if (round < 110u && (static_cast<unsigned>(n) != lastCount || (round % 6u) == 0u)) {
            lastCount = static_cast<unsigned>(n);
            int best = -128, b24 = 0, b5 = 0;
            bool found = false;
            nw_bss_info b;
            for (int i = 0; i < n; ++i) {
                if (nw_wifi_bss_get(i, &b)) continue;
                if (b.signal_dbm > best) best = b.signal_dbm;
                if (b.freq_mhz < 3000u) ++b24; else ++b5;
                if (sl && b.ssid_len == sl && !memcmp(b.ssid, ssid, sl)) found = true;
            }
            IOLog("PipaWifiPcie: auto join round %u: state=%u result=%d ctl=%u bss=%d (2.4G %d, 5G+ %d) best=%d dBm wanted=%s\n",
                  round, st.state, st.result, gWifi.ctlConnects, n, b24, b5, best, sl ? (found ? "found" : "not seen") : "none");
            // Once per minute: every network by channel, signal and name length, and whether its name equals the wanted one
            // exactly ("=") or only ignoring case ("~"). Other networks' names are not printed.
            if ((round % 12u) == 0u && n > 0) {
                char line[200];
                size_t at = 0;
                for (int i = 0; i < n; ++i) {
                    if (nw_wifi_bss_get(i, &b)) continue;
                    bool ci = sl && b.ssid_len == sl;
                    for (size_t k = 0; ci && k < sl; ++k) {
                        char x = static_cast<char>(b.ssid[k]), y = ssid[k];
                        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x + 32);
                        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y + 32);
                        ci = x == y;
                    }
                    const bool exact = sl && b.ssid_len == sl && !memcmp(b.ssid, ssid, sl);
                    at += static_cast<size_t>(snprintf(line + at, sizeof line - at, " %u/%d/%u%s", b.freq_mhz, b.signal_dbm,
                                                       b.ssid_len, exact ? "=" : (ci ? "~" : "")));
                    if (at > sizeof line - 24u || i == n - 1) {
                        IOLog("PipaWifiPcie: bss freq/dBm/namelen:%s\n", line);
                        at = 0;
                        line[0] = 0;
                    }
                }
            }
        }
        if (&pipa_eth_apply_mac) pipa_eth_apply_mac();
        if (&pipa_airport_user_join && pipa_airport_user_join()) {
            IOLog("PipaWifiPcie: auto join stops: the wireless daemon took over\n");
            break;
        }
        if (st.state != NW_STA_UP && (round % 12u) == 3u && &pipa_airport_history) pipa_airport_history();
        if (&pipa_airport_link_hidden && pipa_airport_link_hidden()) continue;   // the radio is switched off
        if (st.state == NW_STA_UP) {
            if (round < 110u ? (round % 2u) == 0u : (round % 60u) == 0u)
                IOLog("PipaWifiPcie: link up freq=%u rssi=%d rate=%u00kbps tx=%u/%u rx=%u\n", st.freq_mhz, st.signal_dbm,
                      st.tx_rate_100kbps, gWifi.txQueued, gWifi.txDropped, gWifi.rxFrames);
            continue;
        }
        if (st.state >= NW_STA_AUTH) continue;
        bool seen = false;
        if (sl) {
            nw_bss_info b;
            for (int i = 0, m = nw_wifi_bss_count(); i < m && !seen; ++i)
                seen = !nw_wifi_bss_get(i, &b) && b.ssid_len == sl && !memcmp(b.ssid, ssid, sl);
        }
        if (seen && &nw_wifi_connect) {
            const int r = nw_wifi_connect(reinterpret_cast<const uint8_t *>(ssid), sl, nullptr, pl ? psk : nullptr, pl);
            IOLog("PipaWifiPcie: auto join requested: %d\n", r);
        } else {
            // Alternate broadcast scans with scans for the wanted name, which also find a network that hides its name.
            const bool directed = sl && (round & 1u);
            const int r = nw_wifi_scan(directed ? reinterpret_cast<const uint8_t *>(ssid) : nullptr, directed ? sl : 0);
            if (round < 3u || r) IOLog("PipaWifiPcie: %s scan requested: %d\n", directed ? "directed" : "broadcast", r);
        }
    }
    memset(psk, 0, sizeof psk);
    thread_terminate(current_thread());
}

void preloadWifiFwFromAddon() {
    if (gAddonFwPreloaded) return;
    gAddonFwPreloaded = true;
    if (!&native_ram_block_gpu_addon) return;
    const uint8_t *addon = nullptr;
    uint64_t bytes = 0;
    if (!native_ram_block_gpu_addon(&addon, &bytes) || !addon || bytes < 24u) return;
    if (memcmp(addon, "NGPUADD2", 8u) != 0) return;
    uint32_t count = addonRd32(addon + 8u);
    uint32_t zero = addonRd32(addon + 12u);
    uint64_t total = addonRd64(addon + 16u);
    if (zero != 0u || total != bytes || count > 256u) return;

    uint64_t off = 24u;
    unsigned loaded = 0;
    for (uint32_t idx = 0; idx < count && off + 24u <= total; ++idx) {
        uint32_t plen = addonRd32(addon + off);
        uint64_t rawSize = addonRd64(addon + off + 8u);
        uint64_t packedSize = addonRd64(addon + off + 16u);
        off += 24u;
        uint64_t namePad = (static_cast<uint64_t>(plen) + 7u) & ~7ULL;
        uint64_t packPad = (packedSize + 7u) & ~7ULL;
        if (!plen || plen > 256u || off + namePad > total || off + namePad + packPad > total) break;

        const char *entryName = reinterpret_cast<const char *>(addon + off);
        const uint8_t *packed = addon + off + namePad;
        off += namePad + packPad;
        if (entryName[plen - 1u] != '\0') continue;

        static constexpr const char kPrefix1[] = "firmware/wifi/QCA6390/hw2.0/";
        static constexpr const char kPrefix2[] = "ath11k/QCA6390/hw2.0/";
        static constexpr const char kPrefixBt[] = "firmware/bluetooth/";
        const char *base = nullptr;
        if (strncmp(entryName, kPrefixBt, sizeof(kPrefixBt) - 1u) == 0) {
            base = entryName + (sizeof(kPrefixBt) - 1u);
        } else if (strncmp(entryName, kPrefix1, sizeof(kPrefix1) - 1u) == 0) {
            base = entryName + (sizeof(kPrefix1) - 1u);
        } else if (strncmp(entryName, kPrefix2, sizeof(kPrefix2) - 1u) == 0) {
            base = entryName + (sizeof(kPrefix2) - 1u);
        } else {
            continue;
        }

        for (unsigned s = 0; s < sizeof(gAddonFwCache) / sizeof(gAddonFwCache[0]); ++s) {
            if (gAddonFwCache[s].buf || strcmp(base, gAddonFwCache[s].fname) != 0) continue;
            if (rawSize == 0u || rawSize > (8ULL * 1024ULL * 1024ULL) || packedSize > (8ULL * 1024ULL * 1024ULL)) break;
            uint8_t *buf = static_cast<uint8_t *>(IOMalloc(static_cast<size_t>(rawSize)));
            if (!buf) {
                IOLog("PipaWifiPcie: addon fw %s alloc %llu failed\n", base, static_cast<unsigned long long>(rawSize));
                break;
            }
            if (!inflateAddonBlob(packed, static_cast<size_t>(packedSize), buf, static_cast<size_t>(rawSize))) {
                IOFree(buf, static_cast<size_t>(rawSize));
                IOLog("PipaWifiPcie: addon fw %s inflate failed\n", base);
                break;
            }
            gAddonFwCache[s].buf = buf;
            gAddonFwCache[s].size = static_cast<size_t>(rawSize);
            ++loaded;
            IOLog("PipaWifiPcie: preloaded addon fw %s -> %zu bytes\n", base, gAddonFwCache[s].size);
            break;
        }
    }
    if (loaded) {
        IOLog("PipaWifiPcie: cached %u QCA6390 firmware blobs from NGPUADD2 GpuAddon\n", loaded);
    }
}

void wifiDerivePersistentMac(uint8_t out[WPB_WLAN_MAC_LEN]) {
    static bool cached = false;
    static uint8_t persistent[WPB_WLAN_MAC_LEN] = {};
    if (!cached) {
        const uint8_t *raw = nullptr;
        size_t len = 0;
        if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
            if (OSData *chip = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"))) {
                raw = static_cast<const uint8_t *>(chip->getBytesNoCopy());
                len = chip->getLength();
            }
            wpb_wlan_derive_persistent_mac(raw, len, persistent);
            chosen->release();
        } else {
            wpb_wlan_derive_persistent_mac(nullptr, 0u, persistent);
        }
        cached = true;
    }
    memcpy(out, persistent, WPB_WLAN_MAC_LEN);
}

int platFwGet(const char *name, const uint8_t **data, size_t *size) {
    if (!name || !data || !size) return -22;
    if (gFwLoader && gFwLoader(name, data, size) == 0) return 0;

    // Match by basename so both "amss.bin" and "ath11k/QCA6390/hw2.0/amss.bin" resolve cleanly.
    const char *slash = strrchr(name, '/');
    const char *base = slash ? (slash + 1) : name;

    struct EmbeddedFw {
        const char *fname;
        const uint8_t *ptr;
        const uint32_t *lenPtr;
        uint32_t bit;
    };
    const EmbeddedFw table[] = {
        { WPB_QCA6390_FW_AMSS,   &pipa_wifi_fw_amss   ? pipa_wifi_fw_amss   : nullptr, &pipa_wifi_fw_amss_size,   1u << 0 },
        { WPB_QCA6390_FW_M3,     &pipa_wifi_fw_m3     ? pipa_wifi_fw_m3     : nullptr, &pipa_wifi_fw_m3_size,     1u << 1 },
        { WPB_QCA6390_FW_BOARD2, &pipa_wifi_fw_board2 ? pipa_wifi_fw_board2 : nullptr, &pipa_wifi_fw_board2_size, 1u << 2 },
        { WPB_QCA6390_FW_BOARD,  &pipa_wifi_fw_board  ? pipa_wifi_fw_board  : nullptr, &pipa_wifi_fw_board_size,  1u << 3 },
        { "wlan_mac.bin",        &pipa_wifi_fw_mac    ? pipa_wifi_fw_mac    : nullptr, &pipa_wifi_fw_mac_size,    1u << 4 },
    };
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (strcmp(base, table[i].fname) == 0) {
            uint32_t sz = (table[i].ptr && table[i].lenPtr) ? *table[i].lenPtr : 0u;
            if (sz > 0u) {
                *data = table[i].ptr;
                *size = sz;
                if ((__atomic_fetch_or(&gWifi.fwServedMask, table[i].bit, __ATOMIC_RELAXED) & table[i].bit) == 0u) {
                    IOLog("PipaWifiPcie: fw %s -> %u bytes (embedded __DATA)\n", base, sz);
                }
                return 0;
            }
            break;
        }
    }

    // Fall back to NGPUADD2 GpuAddon inflated cache (primary path on macOS 27.3).
    if (!gAddonFwPreloaded) preloadWifiFwFromAddon();
    for (unsigned i = 0; i < sizeof(gAddonFwCache) / sizeof(gAddonFwCache[0]); ++i) {
        if (strcmp(base, gAddonFwCache[i].fname) == 0 && gAddonFwCache[i].buf && gAddonFwCache[i].size > 0u) {
            *data = gAddonFwCache[i].buf;
            *size = gAddonFwCache[i].size;
            if ((__atomic_fetch_or(&gWifi.fwServedMask, gAddonFwCache[i].bit, __ATOMIC_RELAXED) & gAddonFwCache[i].bit) == 0u) {
                IOLog("PipaWifiPcie: fw %s -> %zu bytes (GpuAddon)\n", base, gAddonFwCache[i].size);
            }
            return 0;
        }
    }
    if (strcmp(base, "wlan_mac.bin") == 0) {
        static char synthMacBin[32];
        static size_t synthMacLen = 0;
        if (!synthMacLen) {
            uint8_t mac[WPB_WLAN_MAC_LEN];
            wifiDerivePersistentMac(mac);
            synthMacLen = wpb_wlan_format_mac_bin(mac, synthMacBin, sizeof synthMacBin);
        }
        if (synthMacLen > 0u) {
            *data = reinterpret_cast<const uint8_t *>(synthMacBin);
            *size = synthMacLen;
            if ((__atomic_fetch_or(&gWifi.fwServedMask, 1u << 4, __ATOMIC_RELAXED) & (1u << 4)) == 0u) {
                IOLog("PipaWifiPcie: fw wlan_mac.bin -> %zu bytes (persistent board MAC)\n", synthMacLen);
            }
            return 0;
        }
    }
    return -2; // -ENOENT (e.g. optional firmware-2.bin -> ath11k falls back to amss.bin + m3.bin)
}

void platPreemptDisable(void) {}
#pragma clang attribute pop
void platPreemptEnable(void) {}

// PCIe config space accessors matching nw_abi.h:31-32: bit 31 selects offsets relative to the PCIe capability.
int boardCfgRead(int off, int size, uint32_t *v) {
    if (!gWifi.cfg.va || !v) return -19;
    uint32_t reg = static_cast<uint32_t>(off);
    if (reg & 0x80000000u) {
        if (!gWifi.ep.pcie_cap) return -2;
        reg = gWifi.ep.pcie_cap + (reg & 0xfffu);
    }
    if (reg + static_cast<uint32_t>(size) > WPB_PCIE0_CONFIG_SIZE) return -22;
    uint32_t word = rd32(gWifi.cfg.va, reg & ~3u);
    unsigned shift = (reg & 3u) * 8u;
    if (size == 1) *v = (word >> shift) & 0xffu;
    else if (size == 2) *v = (word >> shift) & 0xffffu;
    else if (size == 4) *v = word;
    else return -22;
    return 0;
}

int boardCfgWrite(int off, int size, uint32_t v) {
    if (!gWifi.cfg.va) return -19;
    uint32_t reg = static_cast<uint32_t>(off);
    if (reg & 0x80000000u) {
        if (!gWifi.ep.pcie_cap) return -2;
        reg = gWifi.ep.pcie_cap + (reg & 0xfffu);
    }
    if (reg + static_cast<uint32_t>(size) > WPB_PCIE0_CONFIG_SIZE) return -22;
    uint32_t aligned = reg & ~3u;
    unsigned shift = (reg & 3u) * 8u;
    if (size == 4 && (reg & 3u) == 0) {
        wr32(gWifi.cfg.va, aligned, v);
        return 0;
    }
    uint32_t cur = rd32(gWifi.cfg.va, aligned);
    uint32_t mask = (size == 1) ? (0xffu << shift) : (size == 2) ? (0xffffu << shift) : 0xffffffffu;
    wr32(gWifi.cfg.va, aligned, (cur & ~mask) | ((v << shift) & mask));
    return 0;
}

int boardMsiTarget(uint32_t *lo, uint32_t *hi, uint32_t *data) {
    if (!lo || !hi || !data || !gWifi.msiBus) return -19;
    *lo = static_cast<uint32_t>(gWifi.msiBus & 0xffffffffULL);
    *hi = static_cast<uint32_t>(gWifi.msiBus >> 32);
    *data = gWifi.barMsi.msi_data_base;
    return 0;
}

void *boardMapPhys(uint64_t pa, size_t n) {
    uint64_t va = ml_io_map(pa, n ? n : 4096u);
    return va ? reinterpret_cast<void *>(static_cast<uintptr_t>(va)) : nullptr;
}

const lx_platform gPlat = {
    platNowMs,
    platSleepMs,
    platPoll,
    platLog,
    platHalt,
    platAlloc,
    platFree,
    platDmaAlloc,
    platDmaFree,
    platDmaMap,
    platDmaSync,
    platFwGet,
    platNowNs,
    platBootTimeNs,
    platBusyDelayUs,
    platPreemptDisable,
    platPreemptEnable,
};

nw_board gBoard = {
    nullptr,
    0,
    WPB_QCA6390_DEVICE_ID,
    0,
    static_cast<int>(WPB_PCIE0_IRQ_MSI0_SPI + WPB_GIC_SPI_BASE),
    boardCfgRead,
    boardCfgWrite,
    boardMsiTarget,
    boardMapPhys,
    0,
    0,  // pci_mrrs: 0 = default 512
};

__attribute__((noinline, minsize)) void formatRows(unsigned phyPolls, const char *status) {
    snprintf(native_wifi_rows[0], sizeof native_wifi_rows[0],
             "wifi req=%u done=%u err=%d %s | gdsc=%08x vote=%08x vregs=%u/%u",
             native_wifi_stage_req, native_wifi_stage_done, native_wifi_error, status ? status : "",
             gWifi.snap.gdscr, gWifi.snap.gcc_vote, gWifi.vregsVoted, static_cast<unsigned>(WPB_WIFI_VREG_COUNT));
    snprintf(native_wifi_rows[1], sizeof native_wifi_rows[1],
             "clks slv=%08x mstr=%08x ahb=%08x aux=%08x pipe=%08x phy=%08x ref=%08x",
             gWifi.snap.cbcr_slv_axi, gWifi.snap.cbcr_mstr_axi, gWifi.snap.cbcr_cfg_ahb,
             gWifi.snap.cbcr_aux, gWifi.snap.cbcr_pipe, gWifi.snap.cbcr_phy_aux, gWifi.snap.cbcr_refgen);
    snprintf(native_wifi_rows[2], sizeof native_wifi_rows[2],
             "pins wlan=%04x/%u perst=%04x/%u clkreq=%04x wake=%04x/%u phy_polls=%u",
             gWifi.snap.pin_wlan_en, gWifi.snap.io_wlan_en & 3u, gWifi.snap.pin_perst, gWifi.snap.io_perst & 3u,
             gWifi.snap.pin_clkreq, gWifi.snap.pin_wake, gWifi.snap.io_wake & 3u, phyPolls);
    snprintf(native_wifi_rows[3], sizeof native_wifi_rows[3],
             "pcie0 id=%04x:%04x sub=%04x:%04x msi_cap=%02x pcie_cap=%02x dbg1=%08x polls=%u",
             gWifi.ep.vendor_id, gWifi.ep.device_id, gWifi.ep.subsys_vendor_id, gWifi.ep.subsys_device_id,
             gWifi.ep.msi_cap, gWifi.ep.pcie_cap, gWifi.ep.debug1, gWifi.ep.link_polls);
    snprintf(native_wifi_rows[4], sizeof native_wifi_rows[4],
             "bar0=%llx+%llx(64=%d) dma=%llx+%zx smmu=rc:%d/ep:%d/cb:%d msi=%llx",
             static_cast<unsigned long long>(gWifi.barMsi.bar0_phys),
             static_cast<unsigned long long>(gWifi.barMsi.bar0_size), gWifi.barMsi.bar0_is_64bit,
             static_cast<unsigned long long>(gWifi.dmaPhys), gWifi.dmaTotal,
             gWifi.smmuSlotRc, gWifi.smmuSlotEp, gWifi.smmuBank,
             static_cast<unsigned long long>(gWifi.msiTargetPhys));
    snprintf(native_wifi_rows[5], sizeof native_wifi_rows[5],
             "ath11k rdy=%d run=%d lnk=%d msi=%u fw=%02x ctl=%u tx=%u/%u rx=%u",
             gWifi.ready ? 1 : 0, gWifi.running ? 1 : 0, gWifi.linkUp ? 1 : 0,
             native_wifi_msi_count, gWifi.fwServedMask, gWifi.ctlConnects,
             gWifi.txQueued, gWifi.txDropped, gWifi.rxFrames);
}

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
void wifiThread(void *, wait_result_t) {
    unsigned phyPolls = 0;
    const unsigned req = native_wifi_stage_req;
    unsigned diag = 0;
    if (PE_parse_boot_argn("log-wifi", &diag, sizeof diag) && diag) gWifi.diagnostics = true;
    unsigned evinv = 1;
    if (PE_parse_boot_argn("pipa-wifi-evinv", &evinv, sizeof evinv)) gWifiEvInv = evinv ? 1 : 0;
    (void)PE_parse_boot_argn("pipa-ath11k-dbg", &gAth11kDbg, sizeof gAth11kDbg);
    IOLog("PipaWifiPcie: wifiThread starting req=%u diag=%d\n", req, gWifi.diagnostics ? 1 : 0);
    // Preload QCA6390 firmware from NGPUADD2 GpuAddon right away before boot-payload-release=1 frees it.
    if (req >= WPB_STAGE_ATH11K_HANDOFF) preloadWifiFwFromAddon();

    // Map all required MMIO regions (log exact region on failure).
    const char *failedWin = nullptr;
    if (!mapRegion(WPB_GCC_BASE, WPB_GCC_SIZE, gWifi.gcc)) failedWin = "gcc";
    else if (!mapRegion(WPB_TLMM_BASE, 0x00c00000ULL, gWifi.tlmm)) failedWin = "tlmm";
    else if (!mapRegion(WPB_PCIE0_PARF_BASE, WPB_PCIE0_PARF_SIZE, gWifi.parf)) failedWin = "parf";
    else if (!mapRegion(WPB_PCIE0_PHY_BASE, WPB_PCIE0_PHY_SIZE, gWifi.phy)) failedWin = "phy";
    else if (!mapRegion(WPB_PCIE0_DBI_BASE, WPB_PCIE0_DBI_PAGE_SIZE, gWifi.dbi)) failedWin = "dbi";
    else if (!mapRegion(WPB_PCIE0_ATU_BASE, WPB_PCIE0_ATU_SIZE, gWifi.atu)) failedWin = "atu";
    else if (!mapRegion(WPB_PCIE0_CONFIG_BASE, WPB_PCIE0_CONFIG_SIZE, gWifi.cfg)) failedWin = "cfg";
    else if (!mapRegion(WPB_APPS_SMMU_BASE, WPB_APPS_SMMU_SIZE, gWifi.smmu)) failedWin = "smmu";
    if (failedWin) {
        native_wifi_error = -1;
        formatRows(0, "mmio-map-failed");
        IOLog("PipaWifiPcie: MMIO map failed for %s\n", failedWin);
        return;
    }

    wpb_io io = { &gWifi, wpbRd, wpbWr, wpbDelayUs };

    // Stage 1: strictly read-only snapshot.
    wpb_stage1_snapshot(&io, &gWifi.snap);
    native_wifi_stage_done = WPB_STAGE_SNAPSHOT;
    formatRows(0, "stage1-snapshot");
    IOLog("PipaWifiPcie: %s | %s | %s\n", native_wifi_rows[0], native_wifi_rows[1], native_wifi_rows[2]);
    if (req < WPB_STAGE_POWER_PHY) return;

    // Stage 2: RPMh regulators + ensure GPLL0 voted + GCC clocks/GDSC/resets + TLMM pins + SM8250 QMP Gen3x1 PHY.
    gWifi.vregsVoted = enableWifiRegulators();
    uint32_t gpll0Vote = rd32(gWifi.gcc.va, WPB_GCC_GPLL0_VOTE_REG);
    if ((gpll0Vote & 1u) == 0u) {
        wr32(gWifi.gcc.va, WPB_GCC_GPLL0_VOTE_REG, gpll0Vote | 1u);
        IODelay(100u);
    }
    int rc = wpb_stage2_clocks_phy(&io, &phyPolls);
    if (rc != 0) {
        native_wifi_error = rc - 10;
        formatRows(phyPolls, "stage2-phy-failed");
        IOLog("PipaWifiPcie: stage2 failed rc=%d err=%d vregs=%u/%u gdsc=%08x aux=%08x ref=%08x phy_st=%08x polls=%u "
              "vote=%08x pipe=%08x\n",
              rc, native_wifi_error, gWifi.vregsVoted, static_cast<unsigned>(WPB_WIFI_VREG_COUNT),
              rd32(gWifi.gcc.va, WPB_GCC_PCIE0_GDSCR),
              rd32(gWifi.gcc.va, WPB_GCC_PCIE0_AUX_RCGR),
              rd32(gWifi.gcc.va, WPB_GCC_PCIE_REFGEN_RCGR),
              rd32(gWifi.phy.va, WPB_QMP_PHY_STATUS_OFF), phyPolls,
              rd32(gWifi.gcc.va, WPB_GCC_VOTE_REG), rd32(gWifi.gcc.va, WPB_GCC_PCIE0_PIPE_CBCR));
        return;
    }
    native_wifi_stage_done = WPB_STAGE_POWER_PHY;
    formatRows(phyPolls, "stage2-phy-ready");
    IOLog("PipaWifiPcie: stage2 OK vregs=%u/%u phy_polls=%u gdsc=%08x vote=%08x\n",
          gWifi.vregsVoted, static_cast<unsigned>(WPB_WIFI_VREG_COUNT), phyPolls,
          rd32(gWifi.gcc.va, WPB_GCC_PCIE0_GDSCR), rd32(gWifi.gcc.va, WPB_GCC_VOTE_REG));
    if (req < WPB_STAGE_LINK_ENUM) return;

    // Stage 3: PERST# deassert, DWC LTSSM training, QCA6390 (0x17cb:0x1101) enumeration.
    rc = wpb_stage3_link_enum(&io, 200u, &gWifi.ep);
    if (rc != 0) {
        native_wifi_error = rc - 20;
        formatRows(phyPolls, "stage3-link-failed");
        IOLog("PipaWifiPcie: stage3 failed rc=%d err=%d ltssm=%08x dbg0=%08x dbg1=%08x id=%04x:%04x polls=%u\n",
              rc, native_wifi_error, rd32(gWifi.parf.va, WPB_PARF_LTSSM),
              rd32(gWifi.dbi.va, WPB_DBI_PORT_DEBUG0), gWifi.ep.debug1,
              gWifi.ep.vendor_id, gWifi.ep.device_id, gWifi.ep.link_polls);
        return;
    }
    native_wifi_stage_done = WPB_STAGE_LINK_ENUM;
    formatRows(phyPolls, "stage3-qca6390-enum");
    IOLog("PipaWifiPcie: stage3 OK %s\n", native_wifi_rows[3]);
    if (req < WPB_STAGE_BAR_MSI_SMMU) return;

    // Stage 4: allocate separate 4 KiB MSI target page + tiered contiguous DMA pool (32/24/16/8 MiB).
    // XNU on SM8250 pipa holds virtually all usable DRAM at 0x10866C000..0x27866C000 (above 4 GiB, inside 36-bit
    // < 64 GiB); QCA6390 supports 36-bit DMA (ATH11K_PCI_DMA_MASK = 36) and 64-bit MSI LO/HI, so try <4 GiB first
    // and fall back to page-aligned 36-bit mask 0xffffff000ULL.
    auto allocContig = [](size_t bytes) -> IOBufferMemoryDescriptor * {
        // 2 MiB-aligned first, so the 32-bit bus window starts at WPB_PCIE0_DMA_BUS_WINDOW exactly (see platDmaAlloc).
        static const mach_vm_address_t kMasks[] = { 0xfffff000ULL, 0xfffe00000ULL, 0xffffff000ULL };
        for (unsigned m = 0; m < sizeof(kMasks) / sizeof(kMasks[0]); ++m) {
            IOBufferMemoryDescriptor *cand = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
                kernel_task,
                static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
                bytes, kMasks[m]);
            if (cand && cand->prepare() == kIOReturnSuccess) return cand;
            if (cand) cand->release();
        }
        return nullptr;
    };
    auto releaseDmaAlloc = [&]() {
        if (gWifi.dmaMap) { gWifi.dmaMap->release(); gWifi.dmaMap = nullptr; }
        if (gWifi.dmaDesc) { gWifi.dmaDesc->complete(); gWifi.dmaDesc->release(); gWifi.dmaDesc = nullptr; }
        if (gWifi.msiDesc) { gWifi.msiDesc->complete(); gWifi.msiDesc->release(); gWifi.msiDesc = nullptr; }
        if (gWifi.dmaLock) { IOLockFree(gWifi.dmaLock); gWifi.dmaLock = nullptr; }
        gWifi.dmaVirt = nullptr;
        gWifi.dmaPhys = 0;
        gWifi.dmaTotal = 0;
        gWifi.msiTargetPhys = 0;
    };

    gWifi.dmaLock = IOLockAlloc();
    gWifi.msiDesc = allocContig(4096ULL);
    if (gWifi.msiDesc) {
        gWifi.msiTargetPhys = gWifi.msiDesc->getPhysicalAddress();
    }
    // 96/64 MiB first (2026-12-09): with 4 KiB-rounded skb data the 4096-entry RX refill ring alone takes 16 MiB, and the
    // firmware's host-memory segments, M3 and the rings come on top; 32 MiB ran out at DP pdev attach (-ENOMEM).
    static const size_t kDmaTiers[] = {
        96u * 1024u * 1024u,
        64u * 1024u * 1024u,
        32u * 1024u * 1024u,
        24u * 1024u * 1024u,
        16u * 1024u * 1024u,
        8u  * 1024u * 1024u,
    };
    for (unsigned t = 0; t < sizeof(kDmaTiers) / sizeof(kDmaTiers[0]); ++t) {
        gWifi.dmaDesc = allocContig(kDmaTiers[t]);
        if (gWifi.dmaDesc) {
            gWifi.dmaTotal = kDmaTiers[t];
            break;
        }
    }
    if (!gWifi.dmaLock || !gWifi.dmaDesc || !gWifi.msiTargetPhys) {
        native_wifi_error = -31;
        IOLog("PipaWifiPcie: stage4 DMA alloc failed (lock=%p dmaDesc=%p msiPhys=%llx)\n",
              gWifi.dmaLock, gWifi.dmaDesc, static_cast<unsigned long long>(gWifi.msiTargetPhys));
        releaseDmaAlloc();
        formatRows(phyPolls, "stage4-dma-alloc-failed");
        return;
    }
    // One cacheable CPU view of the pool, as Linux uses for dma-coherent pcie0 (v6.6 sm8250.dtsi). 2026-12-08: a second,
    // non-cacheable mapping of the same pages left the kernel's cacheable alias able to hold stale lines that a snooped device
    // read returns. The BHI image then failed with changing PBL error codes and a clean link. Clean+invalidate the pool
    // once, and again before each BHI/BHIe doorbell (pipa_wifi_dma_clean_all), so the image is in DRAM whether or not the
    // path snoops.
    cacheRange(gWifi.dmaDesc->getBytesNoCopy(), gWifi.dmaTotal, 1);
    gWifi.dmaVirt = static_cast<uint8_t *>(gWifi.dmaDesc->getBytesNoCopy());
    gWifi.dmaPhys = gWifi.dmaDesc->getPhysicalAddress();
    gWifi.dmaBus = wpb_dma_bus_base(gWifi.dmaPhys);
    // Reserve the top 4 KiB page for the DWC integrated MSI receiver target strictly OUTSIDE inbound iATU 0,
    // so QCA6390's 32-bit MSI writes hit DWC PCIE_MSI_ADDR directly instead of being translated into DRAM by iATU 0.
    gWifi.dmaTotal -= 4096u;
    gWifi.msiBus = gWifi.dmaBus + gWifi.dmaTotal;
    if (wpb_atu_program_ib(&io, 0, gWifi.dmaPhys, gWifi.dmaBus, gWifi.dmaTotal) != 0) {
        native_wifi_error = -35;
        IOLog("PipaWifiPcie: stage4 inbound iATU failed\n");
        releaseDmaAlloc();
        formatRows(phyPolls, "stage4-inbound-atu-failed");
        return;
    }
    IOLog("PipaWifiPcie: inbound iATU 0: bus %llx+%zx -> phys %llx (32-bit DMA window), MSI target bus %llx\n",
          static_cast<unsigned long long>(gWifi.dmaBus), gWifi.dmaTotal, static_cast<unsigned long long>(gWifi.dmaPhys),
          static_cast<unsigned long long>(gWifi.msiBus));
    IOLog("PipaWifiPcie: DMA pool %zu bytes at %llx cacheable (single view)\n", gWifi.dmaTotal,
          static_cast<unsigned long long>(gWifi.dmaPhys));

    // Map apps_smmu bypass for both PCIe0 RC (0x1c00) and QCA6390 EP (0x1c01) using shared SmmuBypass.h,
    // verifying both the DMA pool and MSI target page sit within the SMMU 36-bit physical window.
    smmu_io sio = { reinterpret_cast<void *>(gWifi.smmu.va), smmuRd, smmuWr };
    smmu_plan planRc = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_RC, gWifi.dmaPhys, gWifi.dmaTotal);
    if (!planRc.error) {
        smmu_plan msiChk = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_RC, gWifi.msiTargetPhys, 4096ULL);
        if (msiChk.error) planRc.error = msiChk.error;
    }
    const char *smmuErrRc = planRc.error ? planRc.error : smmu_configure_bypass(&sio, &planRc, WPB_PCIE0_SMMU_SID_RC);
    if (smmuErrRc != nullptr) {
        native_wifi_error = -32;
        formatRows(phyPolls, "stage4-smmu-rc-failed");
        IOLog("PipaWifiPcie: stage4 SMMU RC (0x%x) failed: %s\n", WPB_PCIE0_SMMU_SID_RC, smmuErrRc);
        return;
    }
    smmu_plan planEp = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_EP, gWifi.dmaPhys, gWifi.dmaTotal);
    if (!planEp.error) {
        smmu_plan msiChk = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_EP, gWifi.msiTargetPhys, 4096ULL);
        if (msiChk.error) planEp.error = msiChk.error;
    }
    const char *smmuErrEp = planEp.error ? planEp.error : smmu_configure_bypass(&sio, &planEp, WPB_PCIE0_SMMU_SID_EP);
    if (smmuErrEp != nullptr) {
        native_wifi_error = -33;
        formatRows(phyPolls, "stage4-smmu-ep-failed");
        IOLog("PipaWifiPcie: stage4 SMMU EP (0x%x) failed: %s\n", WPB_PCIE0_SMMU_SID_EP, smmuErrEp);
        return;
    }
    gWifi.smmuSlotRc = static_cast<int>(planRc.slot);
    gWifi.smmuSlotEp = static_cast<int>(planEp.slot);
    gWifi.smmuBank = static_cast<int>(planEp.bank);
    // pipa-wifi-coherent=1: SMMUv2 S2CR input attribute override for the two PCIe0 streams (MTCFG=1, MemAttr=0xF normal
    // inner/outer write-back, SHCFG=inner shareable, RACFG/WACFG=allocate), so DMA through the S1-bypass bank is cacheable and
    // snooped like Linux's dma-coherent pcie0. Measured 2026-12-09: without it the endpoint reads DRAM past dirty CPU lines and
    // its writes do not update the CPU's view. The hypervisor may filter S2CR attribute bits; the readback is logged.
    {
        unsigned coherent = 1; // the measured working setting; =0 for a comparison
        PE_parse_boot_argn("pipa-wifi-coherent", &coherent, sizeof coherent);
        if (coherent) {
            const uint32_t attrs = (2u << 8) | (1u << 11) | (0xfu << 12) | (2u << 20) | (2u << 22);
            const unsigned slots[2] = { planRc.slot, planEp.slot };
            uint32_t before[2], after[2];
            for (unsigned i = 0; i < 2; ++i) {
                before[i] = sio.rd(sio.ctx, 0xc00 + 4 * slots[i]);
                sio.wr(sio.ctx, 0xc00 + 4 * slots[i], (before[i] & 0x000300ffu) | attrs);
                after[i] = sio.rd(sio.ctx, 0xc00 + 4 * slots[i]);
            }
            IOLog("PipaWifiPcie: coherent S2CR rc[%u] %08x->%08x ep[%u] %08x->%08x\n", slots[0], before[0], after[0], slots[1],
                  before[1], after[1]);
        }
    }

    rc = wpb_stage4_bar_msi_sid(&io, gWifi.msiBus, &gWifi.barMsi);
    if (rc != 0 || !mapRegion(gWifi.barMsi.bar0_phys, gWifi.barMsi.bar0_size, gWifi.bar0)) {
        native_wifi_error = rc ? (rc - 40) : -49;
        formatRows(phyPolls, "stage4-bar-msi-failed");
        IOLog("PipaWifiPcie: stage4 BAR/MSI failed rc=%d err=%d bar0=%llx+%llx\n",
              rc, native_wifi_error,
              static_cast<unsigned long long>(gWifi.barMsi.bar0_phys),
              static_cast<unsigned long long>(gWifi.barMsi.bar0_size));
        return;
    }

    gBoard.bar = reinterpret_cast<void *>(gWifi.bar0.va);
    gBoard.bar_len = gWifi.bar0.len;
    gBoard.device_id = gWifi.ep.device_id;
    gBoard.msi_cap = gWifi.ep.msi_cap;
    gBoard.diagnostics = gWifi.diagnostics ? 1u : 0u;
    gWifi.ready = true;
    native_wifi_stage_done = WPB_STAGE_BAR_MSI_SMMU;
    formatRows(phyPolls, "stage4-bar-msi-smmu-ok");
    IOLog("PipaWifiPcie: stage4 OK %s\n", native_wifi_rows[4]);
    if (req < WPB_STAGE_ATH11K_HANDOFF) return;

    // Stage 5: hand off to PipaAth11kWifi core (MHI + QRTR + QMI + ath11k + mac80211/cfg80211 + org.unixnu.wifi.control).
    if (!&nw_wifi_start || !&nw_wifi_step) {
        native_wifi_error = -50;
        formatRows(phyPolls, "stage5-ath11k-not-linked");
        IOLog("PipaWifiPcie: stage5 failed: nw_wifi_start/step not linked\n");
        return;
    }
    if (&nw_wifi_set_platform) nw_wifi_set_platform(&gPlat);
    if (&nw_wifi_set_events) nw_wifi_set_events(&kWifiEvents);
    (void)registerWifiControlSocket();
    // Attach PCIe0 MSI summary SPI (SPI 141 -> INTID 173) matching UniXNU porting guide Step 2:
    // keep polling enabled (nw_wifi_irq_mode(0)) until actual SPI delivery is confirmed.
    {
        unsigned useIrq = 1u;
        PE_parse_boot_argn("pipa-wifi-irq", &useIrq, sizeof useIrq);
        const uint32_t msiIntid = static_cast<uint32_t>(WPB_PCIE0_IRQ_MSI0_SPI + WPB_GIC_SPI_BASE);
        if (useIrq && &armcpu_spi_attach != nullptr) {
            uint32_t rb = 0;
            uint64_t router = 0;
            IOReturn irqRc = armcpu_spi_attach(msiIntid, false, wifiMsiSpiHandler, nullptr, &rb, &router);
            if (irqRc == kIOReturnSuccess || irqRc == kIOReturnExclusiveAccess) {
                gWifi.irqAttached = true;
                if (&armcpu_spi_mask != nullptr) (void)armcpu_spi_mask(msiIntid, false);
                IOLog("PipaWifiPcie: attached MSI SPI %u (intid=%u rb=%08x router=%llx)\n",
                      WPB_PCIE0_IRQ_MSI0_SPI, msiIntid, rb, static_cast<unsigned long long>(router));
            } else {
                IOLog("PipaWifiPcie: MSI SPI %u attach failed rc=0x%x; staying in polled mode\n",
                      WPB_PCIE0_IRQ_MSI0_SPI, static_cast<unsigned>(irqRc));
            }
        }
    }
    if (&nw_wifi_irq_mode) nw_wifi_irq_mode(0); // switched to 1 once SPI delivery is confirmed
    rc = nw_wifi_start(&gPlat, &gBoard);
    if (&ath11k_debug_mask) ath11k_debug_mask = gAth11kDbg; // nw_wifi_start zeroes it; firmware-ready runs later
    if (rc != 0) {
        native_wifi_error = rc;
        formatRows(phyPolls, "stage5-nw-start-failed");
        IOLog("PipaWifiPcie: stage5 nw_wifi_start failed rc=%d\n", rc);
        return;
    }
    gWifi.running = true;
    native_wifi_stage_done = WPB_STAGE_ATH11K_HANDOFF;
    // Publish IONetworkStack + IO80211Controller/IONetworkInterface registry entries so configd InterfaceNamer,
    // wifid, SystemConfiguration, and MobileGestalt find en0 without 5-minute / 5-second timeouts.
    pipa_wifi_publish_netstack();
    uint8_t activeMac[WPB_WLAN_MAC_LEN];
    if (&nw_wifi_status_get) {
        nw_wifi_status st = {};
        nw_wifi_status_get(&st);
        if (wpb_wlan_mac_valid(st.mac)) {
            memcpy(gWifi.mac, st.mac, WPB_WLAN_MAC_LEN);
            gWifi.hasMac = true;
        }
    }
    if (gWifi.hasMac) {
        memcpy(activeMac, gWifi.mac, WPB_WLAN_MAC_LEN);
    } else if (&nw_board_mac) {
        // QCA6390 reports a placeholder address and ath11k replaces it with this one (made once per boot), so en0 carries the
        // radio's real address from the start: macOS's DHCP client may keep the address en0 had when it first saw it.
        nw_board_mac(activeMac);
    } else {
        wpb_wlan_derive_fallback_mac(gWifi.dmaPhys ^ (static_cast<uint64_t>(gWifi.ep.device_id) << 16), activeMac);
    }
    if (&pipa_eth_set_mac) pipa_eth_set_mac(activeMac);
    // The real interface (PipaEthernet.cpp) is the Wi-Fi interface now; the stand-in registry entries are for builds without it.
    if (&pipa_airport_start) {
        uint32_t aj = 0;
        PE_parse_boot_argn("pipa-wifi-aj", &aj, sizeof aj);
        pipa_airport_start(aj);
        if (&pipa_eth_set_link && !gWifi.linkUp) pipa_eth_set_link(0, 0ULL); // the radio reports the link from here on
    } else (void)pipa_wifi_publish_wlan_registry("en0", activeMac);
    formatRows(phyPolls, "stage5-ath11k-running");
    IOLog("PipaWifiPcie: stage5 RUNNING %s\n", native_wifi_rows[5]);

    {
        unsigned aj = 0;
        thread_t t = nullptr;
        if (PE_parse_boot_argn("pipa-wifi-aj", &aj, sizeof aj) && aj &&
            kernel_thread_start(wifiAutoJoin, nullptr, &t) == KERN_SUCCESS) {
            thread_deallocate(t);
        }
    }

    // Wireless worker loop (matches UniXNU porting guide: confirm MSI delivery, then sleep interrupt-driven
    // between SPI 141 interrupts and TX/control wakeups; exit cleanly on pipa_wifi_stop()).
    uint32_t rowTicks = 0;
    bool macApplied = false;
    bool msiDiagLogged = false;
    const uint64_t loopStartMs = platNowMs();
    while (!__atomic_load_n(&gWifi.stopRequested, __ATOMIC_ACQUIRE)) {
        if (!msiDiagLogged && (platNowMs() - loopStartMs) >= 10000ULL) {
            msiDiagLogged = true;
            uint32_t en = gWifi.dbi.va ? rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_ENABLE) : 0u;
            uint32_t msk = gWifi.dbi.va ? rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_MASK) : 0u;
            uint32_t st = gWifi.dbi.va ? rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS) : 0u;
            uint32_t lo = gWifi.dbi.va ? rd32(gWifi.dbi.va, WPB_DBI_MSI_ADDR_LO) : 0u;
            IOLog("PipaWifiPcie: msi-diag t+10s msi_count=%u irq_delivered=%u irq_mode=%u intr0_en=%08x intr0_msk=%08x intr0_st=%08x msi_lo=%08x\n",
                  native_wifi_msi_count, native_wifi_irq_delivered, gWifi.irqModeEnabled ? 1u : 0u, en, msk, st, lo);
        }
        platPoll();
        if (gWifi.irqAttached && !gWifi.irqModeEnabled &&
            __atomic_load_n(&native_wifi_irq_delivered, __ATOMIC_ACQUIRE) != 0u) {
            gWifi.irqModeEnabled = true;
            if (&nw_wifi_irq_mode) nw_wifi_irq_mode(1);
            IOLog("PipaWifiPcie: MSI SPI %u confirmed; switched to interrupt-driven sleep\n",
                  WPB_PCIE0_IRQ_MSI0_SPI);
        }
        int active = nw_wifi_step();
        if (!macApplied && &pipa_eth_ifname && &pipa_eth_apply_mac) {
            char ifn[16] = {};
            if (pipa_eth_ifname(ifn) && pipa_eth_apply_mac() == 0) {
                macApplied = true;
            }
        }
        if (&pipa_airport_tick) pipa_airport_tick();
        if ((++rowTicks & 0xffu) == 0u) formatRows(phyPolls, "stage5-ath11k-running");
        if (active || __atomic_exchange_n(&gWifi.wakePending, 0u, __ATOMIC_ACQ_REL) != 0u) continue;
        if (gWifi.irqModeEnabled) {
            unsigned waitMs = (&nw_wifi_wait_ms) ? nw_wifi_wait_ms(100u) : 50u;
            if (waitMs > 100u) waitMs = 100u;
            if (waitMs > 0u) {
                assert_wait_timeout(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gWifi.wakePending)), THREAD_UNINT,
                                    waitMs, kMillisecondScale);
                if (__atomic_load_n(&gWifi.wakePending, __ATOMIC_ACQUIRE) != 0u ||
                    __atomic_load_n(&gWifi.stopRequested, __ATOMIC_ACQUIRE) != 0u) {
                    clear_wait(current_thread(), THREAD_AWAKENED);
                } else {
                    thread_block(THREAD_CONTINUE_NULL);
                }
            }
        } else {
            unsigned waitMs = (&nw_wifi_wait_ms) ? nw_wifi_wait_ms(10u) : 5u;
            if (waitMs > 10u) waitMs = 10u;
            if (waitMs > 0u) IOSleep(waitMs);
        }
    }

    // Clean teardown sequence per UniXNU porting guide Step 3:
    // 1) stop new submissions, 2) stop worker/component, 3) release MSI, BAR, and DMA resources.
    gWifi.running = false;
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
    if (&nw_wifi_stop) nw_wifi_stop();
    if (gWifi.irqAttached && &armcpu_spi_mask != nullptr) {
        const uint32_t msiIntid = static_cast<uint32_t>(WPB_PCIE0_IRQ_MSI0_SPI + WPB_GIC_SPI_BASE);
        (void)armcpu_spi_mask(msiIntid, true);
        gWifi.irqAttached = false;
        gWifi.irqModeEnabled = false;
    }
    gBoard.bar = nullptr;
    gBoard.bar_len = 0;
    gWifi.ready = false;
    unmapRegion(gWifi.bar0);
    unmapRegion(gWifi.cfg);
    unmapRegion(gWifi.atu);
    unmapRegion(gWifi.dbi);
    unmapRegion(gWifi.phy);
    unmapRegion(gWifi.parf);
    unmapRegion(gWifi.smmu);
    unmapRegion(gWifi.tlmm);
    unmapRegion(gWifi.gcc);
    if (gWifi.msiDesc) {
        gWifi.msiDesc->complete();
        gWifi.msiDesc->release();
        gWifi.msiDesc = nullptr;
        gWifi.msiTargetPhys = 0;
        gWifi.msiBus = 0;
    }
    if (gWifi.dmaDesc) {
        gWifi.dmaDesc->complete();
        gWifi.dmaDesc->release();
        gWifi.dmaDesc = nullptr;
        gWifi.dmaVirt = nullptr;
        gWifi.dmaPhys = 0;
        gWifi.dmaTotal = 0;
    }
    formatRows(phyPolls, "stage5-stopped");
    IOLog("PipaWifiPcie: clean shutdown complete\n");
    thread_terminate(current_thread());
}

} // namespace

extern "C" void pipa_wifi_publish_netstack(void) {
    if (native_wifi_netstack_ready) return;
#ifndef PIPA_WIFI_PROVIDE_MINI_IONET_CLASSES
    // If Apple's IONetworkingFamily already registered IONetworkStack, avoid attaching a duplicate resource node.
    if (serviceMetaClassPresent(WPB_REG_NETSTACK_CLASS)) {
        OSDictionary *match = IOService::nameMatching(WPB_REG_NETSTACK_CLASS);
        IOService *existing = match ? IOService::copyMatchingService(match) : nullptr;
        OSSafeReleaseNULL(match);
        if (existing) {
            existing->release();
            (void)wpb_netstack_register(&gNetStack);
            native_wifi_netstack_ready = 1u;
            return;
        }
    }
#endif
    IOService *resources = IOService::getResourceService();
    PipaNetStackBase *stack = OSTypeAlloc(PipaNetStackBase);
    if (!resources || !stack || !stack->init() || !stack->attach(resources)) {
        OSSafeReleaseNULL(stack);
        IOLog("PipaWifiPcie: failed to create %s stand-in\n", WPB_REG_NETSTACK_CLASS);
        return;
    }
    if (!stack->start(resources)) {
        stack->detach(resources);
        stack->release();
        return;
    }
    stack->release();
    (void)wpb_netstack_register(&gNetStack);
    native_wifi_netstack_ready = 1u;
    IOLog("PipaWifiPcie: published IOService:/IOResources/%s stand-in for configd InterfaceNamer\n",
          WPB_REG_NETSTACK_CLASS);
}

extern "C" int pipa_wifi_publish_wlan_registry(const char *ifname, const uint8_t mac[6]) {
    if (!ifname || !mac) return -1;
    if (native_wifi_wlan_published) {
        (void)wpb_netstack_publish_wlan(&gNetStack, ifname, mac, 0);
        return 0;
    }

    wpb_wlan_iface_desc desc;
    int rc = wpb_wlan_build_iface_desc(ifname, mac, 1, &desc);
    if (rc != 0) return rc;

    IOService *platform = IOService::getPlatform();
    OSDictionary *match = IOService::nameMatching(WPB_REG_DT_WLAN_NODE);
    IOService *dtWlan = match ? IOService::copyMatchingService(match) : nullptr;
    OSSafeReleaseNULL(match);

    PipaWlanCtrlClass *ctrl = OSTypeAlloc(PipaWlanCtrlClass);
    PipaWLANInterface *iface = OSTypeAlloc(PipaWLANInterface);
    if (!platform || !ctrl || !iface || !ctrl->init() || !iface->init()) {
        OSSafeReleaseNULL(ctrl);
        OSSafeReleaseNULL(iface);
        OSSafeReleaseNULL(dtWlan);
        return -10;
    }

    if (OSData *macData = OSData::withBytes(desc.mac, WPB_WLAN_MAC_LEN)) {
        ctrl->setProperty(WPB_REG_KEY_IO_MAC_ADDR, macData);
        if (dtWlan) {
            // Publish local-mac-address on DT "wlan" node so MobileGestalt/lsd avoids 5 s per-bundle stalls.
            dtWlan->setProperty(WPB_REG_KEY_DT_LOCAL_MAC, macData);
        }
        macData->release();
    }
    ctrl->setProperty(WPB_REG_KEY_IO_BUILTIN, true);

    IOService *parent = dtWlan ? dtWlan : platform;
    PipaWlanCtrlClass *publishedCtrl = static_cast<PipaWlanCtrlClass *>(
        publishChildService(ctrl, parent, "PipaWLANController"));
    bool hasDtWlan = (dtWlan != nullptr);
    OSSafeReleaseNULL(dtWlan);
    if (!publishedCtrl) {
        iface->release();
        return -11;
    }

    iface->setProperty(WPB_REG_KEY_IO_IF_NAME, desc.ifname);
    iface->setProperty(WPB_REG_KEY_BSD_NAME, desc.ifname);
    iface->setProperty(WPB_REG_KEY_IO_IF_PREFIX, desc.prefix);
    if (OSNumber *ifType = OSNumber::withNumber(static_cast<unsigned long long>(desc.if_type), 32)) {
        iface->setProperty(WPB_REG_KEY_IO_IF_TYPE, ifType);
        ifType->release();
    }
    if (OSNumber *ifUnit = OSNumber::withNumber(static_cast<unsigned long long>(desc.unit), 32)) {
        iface->setProperty(WPB_REG_KEY_IO_IF_UNIT, ifUnit);
        ifUnit->release();
    }
    iface->setProperty(WPB_REG_KEY_IO_BUILTIN, desc.builtin != 0);
    iface->setProperty(WPB_REG_KEY_IO_PRIMARY_IF, desc.primary != 0);
    iface->setProperty(WPB_REG_KEY_IO80211_ROLE, desc.role);

    if (!publishChildService(iface, publishedCtrl, "PipaWLAN")) {
        publishedCtrl->release();
        return -12;
    }
    iface->release();
    publishedCtrl->release();

    (void)wpb_netstack_publish_wlan(&gNetStack, desc.ifname, desc.mac, hasDtWlan ? 1 : 0);
    native_wifi_wlan_published = 1u;
    IOLog("PipaWifiPcie: published WLAN registry for %s (unit=%u dt_wlan=%u)\n",
          desc.ifname, desc.unit, hasDtWlan ? 1u : 0u);
    return 1;
}

extern "C" void native_wifi_probe(void) {
    unsigned netstack = 0;
    if (PE_parse_boot_argn("pipa-netstack", &netstack, sizeof netstack) && netstack == 1u) {
        pipa_wifi_publish_netstack();
    }
#if defined(XNU_TARGET_OS_OSX) || (defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS)
    unsigned stage = WPB_STAGE_ATH11K_HANDOFF;
#else
    unsigned stage = 0u;
#endif
    PE_parse_boot_argn("pipa-wifi", &stage, sizeof stage);
    if (stage < WPB_STAGE_SNAPSHOT || native_wifi_stage_req)
        return;
    if (stage > WPB_STAGE_ATH11K_HANDOFF) stage = WPB_STAGE_ATH11K_HANDOFF;
    native_wifi_stage_req = stage;
    thread_t thread = nullptr;
    if (kernel_thread_start(wifiThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else native_wifi_error = -12;
}
#ifdef __clang__
#pragma clang attribute pop
#endif

extern "C" const struct nw_board *pipa_wifi_board(void) {
    return gWifi.ready ? &gBoard : nullptr;
}

extern "C" const struct lx_platform *pipa_wifi_platform(void) {
    return &gPlat;
}

extern "C" void pipa_wifi_set_fw_loader(pipa_wifi_fw_loader_fn loader) {
    gFwLoader = loader;
}

extern "C" int pipa_wifi_tx_active(void) {
    return (gWifi.running && gWifi.linkUp && &nw_wifi_tx_packet) ? 1 : 0;
}

extern "C" int pipa_wifi_tx_mbuf(struct __mbuf *m) {
    if (!m || !gWifi.running || !gWifi.linkUp || !&nw_wifi_tx_packet) return -ENETDOWN;
    size_t len = mbuf_pkthdr_len(m);
    if (len < 14u || len > 2048u) {
        __atomic_fetch_add(&gWifi.txDropped, 1u, __ATOMIC_RELAXED);
        return -EINVAL;
    }
    int rc = nw_wifi_tx_packet(m, len, txMbufRead, txMbufRelease);
    if (rc == 0) {
        __atomic_fetch_add(&gWifi.txQueued, 1u, __ATOMIC_RELAXED);
        signalWorkerWake();
    } else {
        __atomic_fetch_add(&gWifi.txDropped, 1u, __ATOMIC_RELAXED);
    }
    return rc;
}

extern "C" int pipa_wifi_get_mac(uint8_t mac_out[6]) {
    if (!mac_out) return -EINVAL;
    if (gWifi.hasMac && wpb_wlan_mac_valid(gWifi.mac)) {
        memcpy(mac_out, gWifi.mac, 6u);
    } else {
        wifiDerivePersistentMac(mac_out);
    }
    return 0;
}

// A file of the addon's firmware directories, once the Wi-Fi probe has read them (before the addon's memory is released).
extern "C" const uint8_t *pipa_addon_firmware(const char *name, size_t *size) { return addonFile(name, size); }
extern "C" void pipa_wifi_wake(void) { signalWorkerWake(); }
extern "C" void pipa_wifi_airport_link_down(void) {
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
}

extern "C" void pipa_wifi_stop(void) {
    gWifi.running = false;
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
    __atomic_store_n(&gWifi.stopRequested, 1u, __ATOMIC_RELEASE);
    signalWorkerWake();
}

namespace {
struct wpb_pm_state gWifiPm;
} // namespace

#ifdef __clang__
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
extern "C" int pipa_wifi_ep_d3cold_enabled(void) {
    unsigned enabled = 1u;
    PE_parse_boot_argn("pipa-wifi-ep-d3cold", &enabled, sizeof enabled);
    return enabled ? 1 : 0;
}

extern "C" int pipa_wifi_suspend(void) {
    if (!gWifi.ready) return 0;
    const int epOnly = pipa_wifi_ep_d3cold_enabled();
    const uint32_t rcCaps = (WPB_PCI_EXP_TYPE_RC_PORT << WPB_PCI_EXP_CAP_TYPE_SHIFT);
    const uint32_t epCaps = (WPB_PCI_EXP_TYPE_ENDPOINT << WPB_PCI_EXP_CAP_TYPE_SHIFT);
    const int veto = wpb_pci_can_veto_d3cold(epCaps, epOnly) && !wpb_pci_can_veto_d3cold(rcCaps, epOnly);
    gWifiPm.d3cold_vetoed = static_cast<uint32_t>(veto);
    gWifiPm.suspended = 1u;
    gWifiPm.suspend_count++;
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
    IOLog("PipaWifiPcie: suspend (ep_d3cold=%d veto=%d count=%u)\n",
          epOnly, veto, gWifiPm.suspend_count);
    return 0;
}

extern "C" int pipa_wifi_resume(void) {
    if (!gWifi.ready) return 0;
    gWifiPm.suspended = 0u;
    gWifiPm.resume_count++;
    if (gWifi.dbi.va) {
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS, 0xffffffffu);
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_MASK, 0u);
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_ENABLE, 0xffffffffu);
    }
    // Suspend reported the link down; report it again if the station is still joined.
    if (&nw_wifi_status_get) {
        nw_wifi_status st = {};
        nw_wifi_status_get(&st);
        if (st.state == NW_STA_UP) {
            __atomic_store_n(&gResumeRxBaseline, __atomic_load_n(&gWifi.rxFrames, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
            __atomic_store_n(&gResumeCheckPending, 1u, __ATOMIC_RELEASE);
            wifiEvLinkUpdate(&st);
        }
    }
    signalWorkerWake();
    IOLog("PipaWifiPcie: resume (count=%u)\n", gWifiPm.resume_count);
    return 0;
}

static void recSetLinkDown(void *) {
    gWifi.linkUp = false;
    if (&pipa_eth_set_link) pipa_eth_set_link(0, 0ULL);
}

static void recResetMsi(void *) {
    if (gWifi.dbi.va) {
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS, 0xffffffffu);
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_MASK, 0u);
        wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_ENABLE, 0xffffffffu);
    }
    __atomic_store_n(&gWifi.pendingMsiBits, 0u, __ATOMIC_RELEASE);
}

static int recResetMhiWait(void *) {
    if (!gWifi.bar0.va) return 0;
    // Clear any latched PARF link-down/MHI error status before waking MHI worker.
    if (gWifi.parf.va) {
        const uint32_t st = rd32(gWifi.parf.va, WPB_PARF_INT_ALL_STATUS);
        if (st) wr32(gWifi.parf.va, WPB_PARF_INT_ALL_CLEAR, st);
    }
    // Wait briefly for DBI link-up status if link is retraining.
    if (gWifi.dbi.va) {
        for (unsigned i = 0; i < 20u; ++i) {
            if (rd32(gWifi.dbi.va, WPB_DBI_PORT_DEBUG1) & WPB_DBI_DEBUG1_LINK_UP) return 0;
            wpbDelayUs(nullptr, 5000u);
        }
    }
    return 0;
}

static void recWakeWorker(void *) {
    signalWorkerWake();
}

extern "C" int pipa_wifi_recover(void) {
    if (!gWifi.ready || !gWifi.running) return -ENODEV;
    gWifiPm.recover_count++;
    struct wpb_recover_state rec;
    wpb_recover_init(&rec);
    const struct wpb_recover_ops ops = {
        nullptr,
        recSetLinkDown,
        recResetMsi,
        recResetMhiWait,
        recWakeWorker,
    };
    const int rc = wpb_recover_run(&rec, &ops);
    IOLog("PipaWifiPcie: ath11k recovery triggered (#%u step=%u steps=0x%x rc=%d)\n",
          gWifiPm.recover_count, static_cast<unsigned>(rec.step), rec.completed_steps, rc);
    return rc;
}
#ifdef __clang__
#pragma clang attribute pop
#endif
