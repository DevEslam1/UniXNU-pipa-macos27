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
#include "GpuPowerBoard.h"
#include "PipaWifiPcie.h"
#include "SmmuBypass.h"
#include "WifiPcieBoard.h"
#include "pipa_ath11k_abi.h"

extern uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);

// Weak imports for PipaAth11kWifi / Ath12kWifi core symbols so stages 1-4 link even without the Wi-Fi archive.
int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b) __attribute__((weak_import));
void nw_wifi_set_platform(const struct lx_platform *p) __attribute__((weak_import));
int nw_wifi_step(void) __attribute__((weak_import));
void nw_wifi_irq_mode(int delivered) __attribute__((weak_import));
void nw_wifi_irq_pending(uint32_t vectors) __attribute__((weak_import));
void nw_wifi_poll(void) __attribute__((weak_import));
unsigned nw_wifi_wait_ms(unsigned maximum) __attribute__((weak_import));
void nw_wifi_stop(void) __attribute__((weak_import));

char native_wifi_rows[6][120];
volatile uint32_t native_wifi_stage_req;
volatile uint32_t native_wifi_stage_done;
volatile int native_wifi_error;
volatile uint32_t native_wifi_msi_count;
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

constexpr unsigned kMaxDmaBlocks = 2048;

struct WifiSession {
    Region gcc, tlmm, parf, phy, dbi, atu, cfg, smmu, bar0;
    IOBufferMemoryDescriptor *dmaDesc = nullptr;
    uint8_t *dmaVirt = nullptr;
    uint64_t dmaPhys = 0;
    size_t dmaTotal = 0;
    uint64_t msiTargetPhys = 0;
    uint32_t vregsVoted = 0;
    int smmuSlotRc = -1, smmuSlotEp = -1, smmuBank = -1;
    wpb_snapshot snap = {};
    wpb_enum_info ep = {};
    wpb_bar_msi_info barMsi = {};
    DmaBlock blocks[kMaxDmaBlocks];
    unsigned blockCount = 0;
    IOLock *dmaLock = nullptr;
    bool ready = false;
    bool diagnostics = false;
};

WifiSession gWifi;
pipa_wifi_fw_loader_fn gFwLoader = nullptr;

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

uint32_t smmuRd(void *ctx, unsigned off) {
    return rd32(reinterpret_cast<uintptr_t>(ctx), off);
}

void smmuWr(void *ctx, unsigned off, uint32_t val) {
    wr32(reinterpret_cast<uintptr_t>(ctx), off, val);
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

    unsigned id = 0;
    for (; id < 2u; ++id) {
        if (r(tcs(id, 0x18u))) break;
    }
    if (id == 2u || tcsCount < 2u || perTcs < 3u) return -1;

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

// Vote all 7 SM8250 PCIe0 PHY + QCA6390 PMU power rails using CMD-DB (0x80860000) and apps_rsc DRV2 (0x18220000).
unsigned enableWifiRegulators() {
    uint64_t dbVa = ml_io_map(WPB_CMD_DB_BASE, WPB_CMD_DB_SIZE);
    uint64_t rscVa = ml_io_map(WPB_RPMH_RSC_DRV2_BASE, WPB_RPMH_RSC_DRV2_SIZE);
    if (!dbVa || !rscVa) return 0u;
    const uint8_t *db = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(dbVa));
    volatile uint32_t *drv = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(rscVa));

    unsigned ok = 0;
    for (unsigned i = 0; i < WPB_WIFI_VREG_COUNT; ++i) {
        gpb_cmd_db_entry entry = {};
        if (gpb_cmd_db_find(db, WPB_CMD_DB_SIZE, wpb_wifi_vregs[i].cmd_db_name, &entry) == 0 && entry.address) {
            if (rpmhVoteVreg(drv, entry.address, wpb_wifi_vregs[i].mv, wpb_wifi_vregs[i].mode) == 0) ++ok;
        }
    }
    IODelay(2000u);
    return ok;
}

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

void platPoll(void) {
    if (!gWifi.dbi.va) return;
    uint32_t status = rd32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS);
    if (!status) return;
    wr32(gWifi.dbi.va, WPB_DBI_MSI_INTR0_STATUS, status);
    native_wifi_msi_count = native_wifi_msi_count + 1u;
    if (&nw_wifi_irq_pending) nw_wifi_irq_pending(status);
}

void platLog(int level, const char *line) {
    if (!line) return;
    if (level <= 4 || gWifi.diagnostics) IOLog("pipa-wifi[%d]: %s\n", level, line);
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

    IOLockLock(gWifi.dmaLock);
    // Reuse a free block of sufficient size first.
    for (unsigned i = 0; i < gWifi.blockCount; ++i) {
        if (!gWifi.blocks[i].used && gWifi.blocks[i].size >= aligned) {
            gWifi.blocks[i].used = true;
            uint32_t off = gWifi.blocks[i].offset;
            IOLockUnlock(gWifi.dmaLock);
            void *va = gWifi.dmaVirt + off;
            memset(va, 0, aligned);
            cacheRange(va, aligned, 1);
            *bus = gWifi.dmaPhys + off;
            return va;
        }
    }
    uint32_t top = 0;
    if (gWifi.blockCount > 0) {
        const DmaBlock &last = gWifi.blocks[gWifi.blockCount - 1u];
        top = last.offset + last.size;
    }
    if (gWifi.blockCount >= kMaxDmaBlocks || (uint64_t)top + aligned > gWifi.dmaTotal) {
        IOLockUnlock(gWifi.dmaLock);
        return nullptr;
    }
    gWifi.blocks[gWifi.blockCount++] = { top, static_cast<uint32_t>(aligned), true };
    IOLockUnlock(gWifi.dmaLock);

    void *va = gWifi.dmaVirt + top;
    memset(va, 0, aligned);
    cacheRange(va, aligned, 1);
    *bus = gWifi.dmaPhys + top;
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
    return gWifi.dmaPhys + static_cast<uint64_t>(ptr - base);
}

void platDmaSync(uint64_t bus, size_t n, int dir) {
    if (!gWifi.dmaVirt || bus < gWifi.dmaPhys || bus + n > gWifi.dmaPhys + gWifi.dmaTotal) return;
    void *va = gWifi.dmaVirt + static_cast<size_t>(bus - gWifi.dmaPhys);
    cacheRange(va, n, dir == 2 ? 2 : (dir == 1 ? 0 : 1));
}

int platFwGet(const char *name, const uint8_t **data, size_t *size) {
    if (!name || !data || !size) return -22;
    if (gFwLoader) return gFwLoader(name, data, size);
    return -2; // -ENOENT until VFS or embedded firmware loader is registered
}

void platPreemptDisable(void) {}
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
    if (!lo || !hi || !data || !gWifi.msiTargetPhys) return -19;
    *lo = static_cast<uint32_t>(gWifi.msiTargetPhys & 0xffffffffULL);
    *hi = static_cast<uint32_t>(gWifi.msiTargetPhys >> 32);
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
};

void formatRows(unsigned phyPolls, const char *status) {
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
             "ath11k ready=%d msi_irqs=%u netstack=%u wlan=%u diag=%d",
             gWifi.ready ? 1 : 0, native_wifi_msi_count,
             native_wifi_netstack_ready, native_wifi_wlan_published, gWifi.diagnostics ? 1 : 0);
}

void wifiThread(void *, wait_result_t) {
    unsigned phyPolls = 0;
    const unsigned req = native_wifi_stage_req;
    unsigned diag = 0;
    if (PE_parse_boot_argn("log-wifi", &diag, sizeof diag) && diag) gWifi.diagnostics = true;

    // Map all required MMIO regions.
    if (!mapRegion(WPB_GCC_BASE, WPB_GCC_SIZE, gWifi.gcc) ||
        !mapRegion(WPB_TLMM_BASE, 0x00c00000ULL, gWifi.tlmm) ||
        !mapRegion(WPB_PCIE0_PARF_BASE, WPB_PCIE0_PARF_SIZE, gWifi.parf) ||
        !mapRegion(WPB_PCIE0_PHY_BASE, WPB_PCIE0_PHY_SIZE, gWifi.phy) ||
        !mapRegion(WPB_PCIE0_DBI_BASE, WPB_PCIE0_DBI_PAGE_SIZE, gWifi.dbi) ||
        !mapRegion(WPB_PCIE0_ATU_BASE, WPB_PCIE0_ATU_SIZE, gWifi.atu) ||
        !mapRegion(WPB_PCIE0_CONFIG_BASE, WPB_PCIE0_CONFIG_SIZE, gWifi.cfg) ||
        !mapRegion(WPB_APPS_SMMU_BASE, WPB_APPS_SMMU_SIZE, gWifi.smmu)) {
        native_wifi_error = -1;
        formatRows(0, "mmio-map-failed");
        return;
    }

    wpb_io io = { &gWifi, wpbRd, wpbWr, wpbDelayUs };

    // Stage 1: strictly read-only snapshot.
    wpb_stage1_snapshot(&io, &gWifi.snap);
    native_wifi_stage_done = WPB_STAGE_SNAPSHOT;
    formatRows(0, "stage1-snapshot");
    if (req < WPB_STAGE_POWER_PHY) return;

    // Stage 2: RPMh regulators + GCC clocks/GDSC/resets + TLMM pins + SM8250 QMP Gen3x1 PHY.
    gWifi.vregsVoted = enableWifiRegulators();
    int rc = wpb_stage2_clocks_phy(&io, &phyPolls);
    if (rc != 0) {
        native_wifi_error = rc - 10;
        formatRows(phyPolls, "stage2-phy-failed");
        return;
    }
    native_wifi_stage_done = WPB_STAGE_POWER_PHY;
    formatRows(phyPolls, "stage2-phy-ready");
    if (req < WPB_STAGE_LINK_ENUM) return;

    // Stage 3: PERST# deassert, DWC LTSSM training, QCA6390 (0x17cb:0x1101) enumeration.
    rc = wpb_stage3_link_enum(&io, 200u, &gWifi.ep);
    if (rc != 0) {
        native_wifi_error = rc - 20;
        formatRows(phyPolls, "stage3-link-failed");
        return;
    }
    native_wifi_stage_done = WPB_STAGE_LINK_ENUM;
    formatRows(phyPolls, "stage3-qca6390-enum");
    if (req < WPB_STAGE_BAR_MSI_SMMU) return;

    // Stage 4: allocate 64 MiB contiguous DMA pool + 4 KiB MSI target page, configure SMMU pass-through, BAR0, MSI.
    gWifi.dmaLock = IOLockAlloc();
    gWifi.dmaDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        WPB_WIFI_DMA_WINDOW_BYTES + 4096ULL, 0xffffffffULL);
    if (!gWifi.dmaLock || !gWifi.dmaDesc || gWifi.dmaDesc->prepare() != kIOReturnSuccess) {
        native_wifi_error = -31;
        formatRows(phyPolls, "stage4-dma-alloc-failed");
        return;
    }
    gWifi.dmaVirt = static_cast<uint8_t *>(gWifi.dmaDesc->getBytesNoCopy());
    gWifi.dmaPhys = gWifi.dmaDesc->getPhysicalAddress();
    gWifi.dmaTotal = WPB_WIFI_DMA_WINDOW_BYTES;
    gWifi.msiTargetPhys = gWifi.dmaPhys + WPB_WIFI_DMA_WINDOW_BYTES;

    // Map apps_smmu bypass for both PCIe0 RC (0x1c00) and QCA6390 EP (0x1c01) using shared SmmuBypass.h.
    smmu_io sio = { reinterpret_cast<void *>(gWifi.smmu.va), smmuRd, smmuWr };
    smmu_plan planRc = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_RC, gWifi.dmaPhys, WPB_WIFI_DMA_WINDOW_BYTES + 4096ULL);
    if (planRc.error || smmu_configure_bypass(&sio, &planRc, WPB_PCIE0_SMMU_SID_RC) != nullptr) {
        native_wifi_error = -32;
        formatRows(phyPolls, "stage4-smmu-rc-failed");
        return;
    }
    smmu_plan planEp = smmu_plan_bypass(&sio, WPB_PCIE0_SMMU_SID_EP, gWifi.dmaPhys, WPB_WIFI_DMA_WINDOW_BYTES + 4096ULL);
    if (planEp.error || smmu_configure_bypass(&sio, &planEp, WPB_PCIE0_SMMU_SID_EP) != nullptr) {
        native_wifi_error = -33;
        formatRows(phyPolls, "stage4-smmu-ep-failed");
        return;
    }
    gWifi.smmuSlotRc = static_cast<int>(planRc.slot);
    gWifi.smmuSlotEp = static_cast<int>(planEp.slot);
    gWifi.smmuBank = static_cast<int>(planEp.bank);

    rc = wpb_stage4_bar_msi_sid(&io, gWifi.msiTargetPhys, &gWifi.barMsi);
    if (rc != 0 || !mapRegion(gWifi.barMsi.bar0_phys, gWifi.barMsi.bar0_size, gWifi.bar0)) {
        native_wifi_error = rc ? (rc - 40) : -49;
        formatRows(phyPolls, "stage4-bar-msi-failed");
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
    if (req < WPB_STAGE_ATH11K_HANDOFF) return;

    // Stage 5: hand off to PipaAth11kWifi core (MHI + QRTR + QMI + ath11k + mac80211/cfg80211 + org.unixnu.wifi.control).
    if (!&nw_wifi_start || !&nw_wifi_step) {
        native_wifi_error = -50;
        formatRows(phyPolls, "stage5-ath11k-not-linked");
        return;
    }
    if (&nw_wifi_set_platform) nw_wifi_set_platform(&gPlat);
    if (&nw_wifi_irq_mode) nw_wifi_irq_mode(0); // board poll delivers observed DWC MSI bits
    rc = nw_wifi_start(&gPlat, &gBoard);
    if (rc != 0) {
        native_wifi_error = rc;
        formatRows(phyPolls, "stage5-nw-start-failed");
        return;
    }
    native_wifi_stage_done = WPB_STAGE_ATH11K_HANDOFF;
    // Publish IONetworkStack + IO80211Controller/IONetworkInterface registry entries so configd InterfaceNamer,
    // wifid, SystemConfiguration, and MobileGestalt find en0 without 5-minute / 5-second timeouts.
    pipa_wifi_publish_netstack();
    uint8_t fallbackMac[WPB_WLAN_MAC_LEN];
    wpb_wlan_derive_fallback_mac(gWifi.dmaPhys ^ (static_cast<uint64_t>(gWifi.ep.device_id) << 16), fallbackMac);
    (void)pipa_wifi_publish_wlan_registry("en0", fallbackMac);
    formatRows(phyPolls, "stage5-ath11k-running");

    // Wireless worker loop (matches Ath12kWifi README: poll MSI, step, sleep bounded by nw_wifi_wait_ms).
    for (;;) {
        platPoll();
        int active = nw_wifi_step();
        if (active) continue;
        unsigned waitMs = (&nw_wifi_wait_ms) ? nw_wifi_wait_ms(20u) : 5u;
        if (waitMs > 0u) IOSleep(waitMs);
    }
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
    unsigned stage = 0;
    if (!PE_parse_boot_argn("pipa-wifi", &stage, sizeof stage) || stage < WPB_STAGE_SNAPSHOT || native_wifi_stage_req)
        return;
    if (stage > WPB_STAGE_ATH11K_HANDOFF) stage = WPB_STAGE_ATH11K_HANDOFF;
    native_wifi_stage_req = stage;
    thread_t thread = nullptr;
    if (kernel_thread_start(wifiThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else native_wifi_error = -12;
}

extern "C" const struct nw_board *pipa_wifi_board(void) {
    return gWifi.ready ? &gBoard : nullptr;
}

extern "C" const struct lx_platform *pipa_wifi_platform(void) {
    return &gPlat;
}

extern "C" void pipa_wifi_set_fw_loader(pipa_wifi_fw_loader_fn loader) {
    gFwLoader = loader;
}
