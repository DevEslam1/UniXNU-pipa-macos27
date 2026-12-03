// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged SM8250 USB 3.0 Host (DWC3 / xHCI) driver for Xiaomi Pad 6 (pipa) under UniXNU (macOS 27 / iPadOS).
// Boot arguments:
//   pipa-usb=<0..5>        0 = disabled (default);
//                          1 = read-only snapshot of GCC clocks/GDSC, QSCRATCH, and PM8150B Type-C/OTG;
//                          2 = power USB30_PRIM_GDSC, configure 200 MHz master + 19.2 MHz UTMI/aux clocks,
//                              deassert BCR, and program Apps SMMU stream 0x0000 bypass;
//                          3 = initialize QUSB2 SNPS Femto v2 HS PHY (pipa tuning) + QMP USB3 combo PHY
//                              (with automatic QSCRATCH UTMI HS fallback if QMP PHYSTATUS times out);
//                          4 = DWC3 soft reset + Host mode (PRTCAP=1) + SM8250 quirks + optional 5V OTG VBUS
//                              + xHCI capability/operational register check;
//                          5 = publish PipaUsbHostNub (0x0a600000+0x8000, INTID 165) and bridge to AppleUSBXHCI /
//                              IOUSBHostFamily so macOS enumerates keyboards, mice, Ethernet dongles, and USB DACs.
//   pipa-usb-ss=<0|1>      1 = try QMP USB3 SuperSpeed PHY (default 1); 0 = force HS UTMI-only mode.
//   pipa-usb-vbus=<0|1>    1 = assert PM8150B SMB5 DCDC 5V OTG VBUS boost in host mode (default 1 if CC Sink detected,
//                              or forced when pipa-usb-vbus=1); 0 = never enable 5V VBUS boost.
//
// Hardware constants, register offsets, and pure staged bring-up logic live in UsbHostBoard.h (host-tested by UsbHostTests.c).
// Follows UniXNU/QcomDwc3.cpp for AppleUSBXHCI / IOUSBHostFamily handoff and TouchProbe.cpp / NativeBattery.cpp for MMIO/SPMI.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaUsbHost.h"
extern "C" {
#include "UsbHostBoard.h"
#include "SmmuBypass.h"
}

#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
#include "OriginalUsbXhciABI.h"
#endif

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
kern_return_t OSKextLoadKextWithIdentifier(const char *identifier);
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router) __attribute__((weak_import));
IOReturn armcpu_spi_mask(uint32_t intid, bool masked) __attribute__((weak_import));
uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_usb_host_static_init(void) __asm__("__GLOBAL__sub_I_PipaUsbHost.cpp");

char native_usb_row[160];
volatile uint32_t native_usb_stats[16];
volatile int native_usb_error;
volatile uint32_t native_usb_stage_done;
}

namespace {

// SPMI arbiter layout (sm8250.dtsi spmi@c440000; identical to NativeBattery.cpp).
constexpr uint64_t kSpmiCore = 0x0c440000ULL;
constexpr uint64_t kSpmiChnls = 0x0c600000ULL;
constexpr uint64_t kSpmiObsrvr = 0x0e600000ULL;
constexpr uint64_t kSpmiCnfg = 0x0c40a000ULL;
constexpr uint32_t kSpmiApidMap = 0x900u;
constexpr uint32_t kSpmiCnfgOwner = 0x700u;
constexpr uint32_t kSpmiMaxApids = 512u;
constexpr uint64_t kSpmiObsStride = 0x80ULL;
constexpr uint64_t kSpmiChnlStride = 0x10000ULL;
constexpr uint32_t kSpmiCmd = 0x00u;
constexpr uint32_t kSpmiStatus = 0x08u;
constexpr uint32_t kSpmiWdata0 = 0x10u;
constexpr uint32_t kSpmiRdata0 = 0x18u;
constexpr uint32_t kSpmiPolls = 100000u;

struct Region {
    OSSharedPtr<IOMemoryMap> map;
    uintptr_t va = 0;
};

static inline void dsbBarrier() {
    __asm__ volatile("dsb sy" ::: "memory");
}

bool mapRegion(uint64_t phys, uint64_t length, Region &out) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, length);
    if (!mem) return false;
    out.map = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    out.va = out.map ? static_cast<uintptr_t>(out.map->getVirtualAddress()) : 0;
    return out.va != 0;
}

volatile uint32_t *mapPage(uint64_t phys) {
    uint64_t page = ml_io_map(phys & ~0xFFFULL, 0x1000ULL);
    return page ? reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(page + (phys & 0xFFFULL))) : nullptr;
}

struct SpmiContext {
    volatile uint32_t *core = nullptr;
    volatile uint32_t *cnfg = nullptr;
    uint32_t numApids = 0;
    volatile uint32_t *obsDcdc = nullptr;
    volatile uint32_t *chDcdc = nullptr;
    volatile uint32_t *obsUsbin = nullptr;
    volatile uint32_t *obsTypec = nullptr;
    volatile uint32_t *chTypec = nullptr;
    bool ready = false;

    int findApid(uint16_t ppid, uint32_t *apid) const {
        int found = -1;
        for (uint32_t i = 0; i < numApids; ++i) {
            uint32_t entry = core[(kSpmiApidMap + 4u * i) / 4u];
            if (!entry || ((entry >> 8) & 0xFFFu) != ppid) continue;
            if (found < 0 || (cnfg[(kSpmiCnfgOwner + 4u * i) / 4u] & 7u) == 0u) found = static_cast<int>(i);
        }
        if (found < 0) return -1;
        *apid = static_cast<uint32_t>(found);
        return 0;
    }

    bool init() {
        core = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCore, 0x2000ULL)));
        if (!core) return false;
        numApids = core[1] & 0x7FFu;
        if (core[0] < 0x50000000u || core[0] >= 0x70000000u || !numApids || numApids > kSpmiMaxApids) return false;
        cnfg = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCnfg, 0x1000ULL)));
        if (!cnfg) return false;

        uint32_t apid = 0;
        if (findApid(USBH_SPMI_PPID_SMB_TYPEC, &apid) == 0) {
            obsTypec = mapPage(kSpmiObsrvr + kSpmiObsStride * apid);
            chTypec = mapPage(kSpmiChnls + kSpmiChnlStride * apid);
        }
        if (findApid(USBH_SPMI_PPID_SMB_DCDC, &apid) == 0) {
            obsDcdc = mapPage(kSpmiObsrvr + kSpmiObsStride * apid);
            chDcdc = mapPage(kSpmiChnls + kSpmiChnlStride * apid);
        }
        if (findApid(USBH_SPMI_PPID_SMB_USBIN, &apid) == 0) {
            obsUsbin = mapPage(kSpmiObsrvr + kSpmiObsStride * apid);
        }
        ready = (obsTypec != nullptr && obsDcdc != nullptr && obsUsbin != nullptr);
        return ready;
    }

    static int waitDone(volatile uint32_t *engine) {
        for (uint32_t i = 0; i < kSpmiPolls; ++i) {
            uint32_t st = engine[kSpmiStatus / 4u];
            if (st & 1u) return (st & 0xEu) ? 2 : 0;
        }
        return 1;
    }

    volatile uint32_t *observerFor(uint16_t ppid) const {
        if (ppid == USBH_SPMI_PPID_SMB_TYPEC) return obsTypec;
        if (ppid == USBH_SPMI_PPID_SMB_DCDC) return obsDcdc;
        if (ppid == USBH_SPMI_PPID_SMB_USBIN) return obsUsbin;
        return nullptr;
    }

    volatile uint32_t *channelFor(uint16_t ppid) const {
        if (ppid == USBH_SPMI_PPID_SMB_TYPEC) return chTypec;
        if (ppid == USBH_SPMI_PPID_SMB_DCDC) return chDcdc;
        return nullptr;
    }

    int read8(uint16_t ppid, uint8_t reg, uint8_t *out) const {
        volatile uint32_t *obs = observerFor(ppid);
        if (!obs) return -1;
        obs[kSpmiCmd / 4u] = (1u << 27) | (static_cast<uint32_t>(reg) << 4);
        dsbBarrier();
        int rc = waitDone(obs);
        if (rc == 0) *out = static_cast<uint8_t>(obs[kSpmiRdata0 / 4u]);
        return rc;
    }

    int write8(uint16_t ppid, uint8_t reg, uint8_t val) const {
        volatile uint32_t *ch = channelFor(ppid);
        if (!ch) return -1;
        ch[kSpmiWdata0 / 4u] = val;
        ch[kSpmiCmd / 4u] = static_cast<uint32_t>(reg) << 4;
        dsbBarrier();
        return waitDone(ch);
    }
};

struct UsbHostContext {
    Region wins[USBH_WIN_COUNT];
    Region smmu;
    Region tlmmVbusDis;
    SpmiContext spmi;
    unsigned stageReq = 0;
    int enableSs = 1;
    int vbusPolicy = -1;  // -1 = auto (from CC Sink detect), 0 = off, 1 = force on
    int smmuSlot = -1;
    int smmuBank = -1;
    struct usbh_bringup_result result = {};
};

UsbHostContext gCtx;
volatile int gExternalVbusHint = -1;

// MMIO & SPMI callback adapters for UsbHostBoard.h:
int cbRead32(void *cookie, unsigned window, uint32_t offset, uint32_t *out) {
    UsbHostContext *c = static_cast<UsbHostContext *>(cookie);
    if (window >= USBH_WIN_COUNT || !c->wins[window].va) return -1;
    *out = *reinterpret_cast<volatile uint32_t *>(c->wins[window].va + offset);
    return 0;
}

int cbWrite32(void *cookie, unsigned window, uint32_t offset, uint32_t value) {
    UsbHostContext *c = static_cast<UsbHostContext *>(cookie);
    if (window >= USBH_WIN_COUNT || !c->wins[window].va) return -1;
    *reinterpret_cast<volatile uint32_t *>(c->wins[window].va + offset) = value;
    dsbBarrier();
    return 0;
}

int cbSpmiRead8(void *cookie, uint16_t ppid, uint8_t reg, uint8_t *out) {
    UsbHostContext *c = static_cast<UsbHostContext *>(cookie);
    return c->spmi.ready ? c->spmi.read8(ppid, reg, out) : -1;
}

int cbSpmiWrite8(void *cookie, uint16_t ppid, uint8_t reg, uint8_t value) {
    UsbHostContext *c = static_cast<UsbHostContext *>(cookie);
    return c->spmi.ready ? c->spmi.write8(ppid, reg, value) : -1;
}

void cbDelayUs(void *, unsigned us) {
    if (us >= 1000u) IOSleep(us / 1000u);
    else IODelay(us);
}

uint32_t smmuRd(void *ctx, unsigned off) {
    return *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + off);
}

void smmuWr(void *ctx, unsigned off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + off) = val;
    dsbBarrier();
}

int configureUsbSmmuBypass() {
    if (!mapRegion(USBH_APPS_SMMU_BASE, USBH_APPS_SMMU_SIZE, gCtx.smmu)) return -250;
    struct smmu_io sio = { reinterpret_cast<void *>(gCtx.smmu.va), smmuRd, smmuWr };
    // Map SM8250 USB3 primary stream 0x0000 (sm8250.dtsi iommus = <&apps_smmu 0x0 0x0>) to shared bypass bank,
    // covering physical DRAM up to 0xA00000000 (40 GiB > pipa's 16 GiB top bank at 0x9FFFFFFFF).
    struct smmu_plan plan = smmu_plan_bypass(&sio, USBH_SMMU_SID, 0x80000000ULL, 0x980000000ULL);
    if (plan.error) {
        // UEFI (XhciDxe.efi) may leave an exact unmasked SMR for SID 0x0000 pointing to a firmware context bank
        // (e.g. slot 5: 0x0000+0 -> type 0 bank 5). Inspect the existing mapping: reuse it if it is already a
        // 64-bit stage-1 pass-through bank, otherwise reclaim the exact unmasked SMR slot and re-plan onto the
        // shared bypass bank.
        uint32_t idr0 = smmuRd(sio.ctx, 0x20u);
        uint32_t idr1 = smmuRd(sio.ctx, 0x24u);
        unsigned count = idr0 & 255u;
        if (count > 128u) count = 128u;
        unsigned banks = idr1 & 255u;
        unsigned pages = 1u << (((idr1 >> 28) & 7u) + 1u);
        if (plan.slot < count && banks >= 2u && banks <= 128u && pages <= 128u &&
            (pages + banks) * 4096u <= 0xd0000u) {
            uint32_t smr = smmuRd(sio.ctx, 0x800u + 4u * plan.slot);
            uint32_t s2cr = smmuRd(sio.ctx, 0xc00u + 4u * plan.slot);
            unsigned valid = (smr >> 31) & 1u;
            unsigned mask = (smr >> 16) & 0x7fffu;
            unsigned id = smr & 0xffffu;
            unsigned s2crType = (s2cr >> 16) & 3u;
            unsigned existingBank = s2cr & 0xffu;
            unsigned matches = 0u;
            for (unsigned i = 0; i < count; ++i) {
                uint32_t cur = smmuRd(sio.ctx, 0x800u + 4u * i);
                if (!(cur & 0x80000000u)) continue;
                uint32_t cmask = (cur >> 16) & 0x7fffu;
                if (((cur ^ USBH_SMMU_SID) & 0xffffu & ~cmask) == 0u) ++matches;
            }
            if (valid && mask == 0u && id == USBH_SMMU_SID && matches == 1u) {
                uint32_t sctlr = 0xffffffffu, cbar = 0u, cba2r = 0u;
                if (existingBank < banks) {
                    sctlr = smmuRd(sio.ctx, (pages + existingBank) * 4096u);
                    cbar = smmuRd(sio.ctx, 0x1000u + 4u * existingBank);
                    cba2r = smmuRd(sio.ctx, 0x1800u + 4u * existingBank);
                }
                IOLog("PipaUsbHost: existing SID 0x%04x slot %u smr=%08x s2cr=%08x bank=%u sctlr=%08x cbar=%08x cba2r=%08x\n",
                      USBH_SMMU_SID, plan.slot, smr, s2cr, existingBank, sctlr, cbar, cba2r);
                // Case A: firmware context bank is already 64-bit stage-1 pass-through (SCTLR.M=0, VA64=1, S1_TRANS_S2_BYPASS).
                if (s2crType == 0u && existingBank < banks &&
                    (sctlr & 1u) == 0u && (cba2r & 1u) == 1u && ((cbar >> 16) & 3u) == 1u) {
                    gCtx.smmuSlot = static_cast<int>(plan.slot);
                    gCtx.smmuBank = static_cast<int>(existingBank);
                    IOLog("PipaUsbHost: SMMU SID 0x%04x -> slot %d bank %d (reused firmware pass-through)\n",
                          USBH_SMMU_SID, gCtx.smmuSlot, gCtx.smmuBank);
                    return 0;
                }
                // Case B: reclaim this exact unmasked SMR slot and re-plan onto shared 64-bit bypass bank.
                smmuWr(sio.ctx, 0x800u + 4u * plan.slot, 0u);
                uint32_t cleared = smmuRd(sio.ctx, 0x800u + 4u * plan.slot);
                if ((cleared & 0x80000000u) == 0u) {
                    plan = smmu_plan_bypass(&sio, USBH_SMMU_SID, 0x80000000ULL, 0x980000000ULL);
                    if (!plan.error) {
                        const char *err = smmu_configure_bypass(&sio, &plan, USBH_SMMU_SID);
                        if (err) {
                            IOLog("PipaUsbHost: SMMU configure failed after reclaim for SID 0x%04x: %s\n",
                                  USBH_SMMU_SID, err);
                            return -252;
                        }
                        gCtx.smmuSlot = static_cast<int>(plan.slot);
                        gCtx.smmuBank = static_cast<int>(plan.bank);
                        IOLog("PipaUsbHost: SMMU SID 0x%04x -> slot %d bank %d (reclaimed firmware slot)\n",
                              USBH_SMMU_SID, gCtx.smmuSlot, gCtx.smmuBank);
                        return 0;
                    }
                } else {
                    IOLog("PipaUsbHost: SMMU SID 0x%04x slot %u is write-protected (readback=%08x)\n",
                          USBH_SMMU_SID, plan.slot, cleared);
                }
            }
        }
        IOLog("PipaUsbHost: SMMU plan failed for SID 0x%04x: %s\n", USBH_SMMU_SID, plan.error);
        return -251;
    }
    const char *err = smmu_configure_bypass(&sio, &plan, USBH_SMMU_SID);
    if (err) {
        IOLog("PipaUsbHost: SMMU configure failed for SID 0x%04x: %s\n", USBH_SMMU_SID, err);
        return -252;
    }
    gCtx.smmuSlot = static_cast<int>(plan.slot);
    gCtx.smmuBank = static_cast<int>(plan.bank);
    IOLog("PipaUsbHost: SMMU SID 0x%04x -> slot %d bank %d (%s)\n",
          USBH_SMMU_SID, gCtx.smmuSlot, gCtx.smmuBank, plan.reuse ? "reused" : "programmed");
    return 0;
}

// Check pipa.dts vbus-disable-gpio (TLMM SOUTH GPIO 74): returns true if VBUS output is not inhibited.
bool vbusOutputAllowed() {
    if (!mapRegion(USBH_TLMM_BASE + USBH_GPIO_VBUS_DISABLE_CTL, 0x1000ULL, gCtx.tlmmVbusDis)) {
        return true;
    }
    uint32_t ioVal = *reinterpret_cast<volatile uint32_t *>(gCtx.tlmmVbusDis.va + 4u);
    bool disabled = (ioVal & 1u) != 0u;
    if (disabled) {
        IOLog("PipaUsbHost: TLMM GPIO%u (vbus-disable) is asserted high; keeping 5V OTG VBUS off\n",
              USBH_GPIO_VBUS_DISABLE);
    }
    return !disabled;
}

void updateStatusRow(uint32_t portsc0, uint32_t portsc1, uint32_t usbDevCount) {
    const struct usbh_bringup_result &r = gCtx.result;
    native_usb_stage_done = r.stage_done;
    native_usb_error = r.error;
    native_usb_stats[0] = r.stage_done;
    native_usb_stats[1] = r.dwc3_id;
    native_usb_stats[2] = r.snap.gdscr;
    native_usb_stats[3] = r.snap.cbcr_master;
    native_usb_stats[4] = r.gctl_after;
    native_usb_stats[5] = r.gsts_after;
    native_usb_stats[6] = r.xhci_usbcmd;
    native_usb_stats[7] = r.xhci_usbsts;
    native_usb_stats[8] = portsc0;
    native_usb_stats[9] = portsc1;
    native_usb_stats[10] = static_cast<uint32_t>(r.superspeed_ready) | (static_cast<uint32_t>(r.utmi_fallback) << 1);
    native_usb_stats[11] = r.snap.typec.misc_sts | (static_cast<uint32_t>(r.snap.typec.src_sts) << 8) |
                           (static_cast<uint32_t>(r.snap.typec.otg_cmd) << 16);
    native_usb_stats[12] = usbDevCount;

    snprintf(native_usb_row, sizeof(native_usb_row),
             "stg%u/%u err%d id=%08x ss=%d utmi=%d cc=%02x role=%d hci=%04x p=%u cmd=%02x sts=%02x p0=%08x p1=%08x dev=%u",
             r.stage_done, r.stage_req, r.error, r.dwc3_id, r.superspeed_ready, r.utmi_fallback,
             r.snap.typec.misc_sts, static_cast<int>(r.snap.typec.role), r.xhci_caps.hci_version,
             r.xhci_caps.max_ports, r.xhci_usbcmd & 0xFFu, r.xhci_usbsts & 0xFFu,
             portsc0, portsc1, usbDevCount);
}

}  // namespace

// ============================================================================
// IOKit Nub & AppleUSBXHCI Bridge for macOS IOUSBHostFamily
// ============================================================================

// Provider nub exposing the SM8250 DWC3 xHCI register window (0x0a600000, 0x8000) and GIC SPI 133 (INTID 165).
// Supplies direct GIC SPI interrupt hooks via ArmCpu so AppleUSBXHCI can register its primary IOFilterInterruptEventSource.
class PipaUsbHostNub : public IOService {
    OSDeclareDefaultStructors(PipaUsbHostNub)
private:
    OSObject *fIrqTarget = nullptr;
    IOInterruptAction fIrqHandler = nullptr;
    void *fIrqRefCon = nullptr;
    bool fIrqAttached = false;

    static void dwc3SpiTrampoline(void *ctx) {
        PipaUsbHostNub *self = static_cast<PipaUsbHostNub *>(ctx);
        IOInterruptAction fn = self ? self->fIrqHandler : nullptr;
        if (fn) {
            fn(self->fIrqTarget, self->fIrqRefCon, self, 0);
        }
    }
public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn getInterruptType(int source, int *interruptType) override;
    IOReturn registerInterrupt(int source, OSObject *target, IOInterruptAction handler, void *refCon = nullptr) override;
    IOReturn unregisterInterrupt(int source) override;
    IOReturn enableInterrupt(int source) override;
    IOReturn disableInterrupt(int source) override;
};

OSDefineMetaClassAndStructors(PipaUsbHostNub, IOService)

bool PipaUsbHostNub::start(IOService *provider) {
    return IOService::start(provider);
}

void PipaUsbHostNub::stop(IOService *provider) {
    (void)unregisterInterrupt(0);
    IOService::stop(provider);
}

IOReturn PipaUsbHostNub::getInterruptType(int source, int *interruptType) {
    if (source != 0) return kIOReturnNoInterrupt;
    if (!interruptType) return kIOReturnBadArgument;
    *interruptType = kIOInterruptTypeLevel;
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::registerInterrupt(int source, OSObject *target, IOInterruptAction handler, void *refCon) {
    if (source != 0) return kIOReturnNoInterrupt;
    if (!handler) return kIOReturnBadArgument;
    if (&armcpu_spi_attach == nullptr) return kIOReturnNotReady;
    fIrqTarget = target;
    fIrqRefCon = refCon;
    __asm__ volatile("dmb ish" ::: "memory");
    fIrqHandler = handler;
    if (!fIrqAttached) {
        uint32_t readback = 0;
        uint64_t router = 0;
        IOReturn rc = armcpu_spi_attach(USBH_IRQ_DWC3_INTID, false, dwc3SpiTrampoline, this, &readback, &router);
        if (rc != kIOReturnSuccess && rc != kIOReturnExclusiveAccess) {
            fIrqHandler = nullptr;
            fIrqTarget = nullptr;
            fIrqRefCon = nullptr;
            return rc;
        }
        fIrqAttached = true;
    }
    if (&armcpu_spi_mask != nullptr) {
        (void)armcpu_spi_mask(USBH_IRQ_DWC3_INTID, true);
    }
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::unregisterInterrupt(int source) {
    if (source != 0) return kIOReturnNoInterrupt;
    if (fIrqAttached && &armcpu_spi_mask != nullptr) {
        (void)armcpu_spi_mask(USBH_IRQ_DWC3_INTID, true);
    }
    fIrqHandler = nullptr;
    __asm__ volatile("dmb ish" ::: "memory");
    fIrqTarget = nullptr;
    fIrqRefCon = nullptr;
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::enableInterrupt(int source) {
    if (source != 0 || !fIrqAttached) return kIOReturnNoInterrupt;
    return (&armcpu_spi_mask != nullptr) ? armcpu_spi_mask(USBH_IRQ_DWC3_INTID, false) : kIOReturnNotReady;
}

IOReturn PipaUsbHostNub::disableInterrupt(int source) {
    if (source != 0 || !fIrqAttached) return kIOReturnNoInterrupt;
    return (&armcpu_spi_mask != nullptr) ? armcpu_spi_mask(USBH_IRQ_DWC3_INTID, true) : kIOReturnNotReady;
}

#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
// Subclass of macOS 27.3 AppleUSBXHCI (ABI generated statically from kernelcache.decompressed).
// Implements the two DWC3-on-Qualcomm overrides:
//   1. defaultPowerState() = 3 (kPowerStateOn) so idle root ports do not halt the controller without IOPort.
//   2. regRead64 / regWrite64 write-64-hi-lo quirk (two 32-bit accesses, high word written first).
class PipaUsbXhci : public AppleUSBXHCI {
    OSDeclareDefaultStructors(PipaUsbXhci)
public:
    UInt32 defaultPowerState() const override { return 3u; }
    uint64_t regRead64(uint64_t base, uint32_t offset) override {
        volatile uint32_t *at = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(base) + offset);
        uint64_t lo = at[0];
        return lo | (static_cast<uint64_t>(at[1]) << 32);
    }
    void regWrite64(uint64_t base, uint32_t offset, uint64_t value) override {
        volatile uint32_t *at = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(base) + offset);
        at[1] = static_cast<uint32_t>(value >> 32);
        dsbBarrier();
        at[0] = static_cast<uint32_t>(value);
        dsbBarrier();
    }
};

OSDefineMetaClassAndStructors(PipaUsbXhci, AppleUSBXHCI)
#endif

namespace {

PipaUsbHostNub *gHostNub = nullptr;

int loadStaticClasses() {
    static int state = 0;
    if (state) return state > 0 ? 0 : state;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { state = -1; return state; }
    pipa_usb_host_static_init();
    state = OSMetaClass::postModLoad(handle) ? -2 : 1;
    return state > 0 ? 0 : state;
}

bool publishXhciHostNub() {
    kern_return_t kr = OSKextLoadKextWithIdentifier("com.apple.iokit.IOUSBHostFamily");
    kern_return_t xhciKr = OSKextLoadKextWithIdentifier("com.apple.driver.usb.AppleUSBXHCI");
    IOLog("PipaUsbHost: IOUSBHostFamily=0x%x AppleUSBXHCI=0x%x\n",
          static_cast<unsigned>(kr), static_cast<unsigned>(xhciKr));

    if (loadStaticClasses() != 0) {
        IOLog("PipaUsbHost: OSMetaClass registration failed\n");
        return false;
    }

    PipaUsbHostNub *nub = OSTypeAlloc(PipaUsbHostNub);
    IODeviceMemory *xhciMem = IODeviceMemory::withRange(USBH_XHCI_WINDOW_BASE, USBH_XHCI_WINDOW_SIZE);
    const OSObject *xhciObj = xhciMem;
    OSArray *ranges = xhciMem ? OSArray::withObjects(&xhciObj, 1) : nullptr;
    uint32_t busNum = 0;
    uint32_t intid = USBH_IRQ_DWC3_INTID;
    OSData *busProp = OSData::withBytes(&busNum, sizeof(busNum));
    OSData *irqProp = OSData::withBytes(&intid, sizeof(intid));
    static const char kCompat[] = "snps,dwc3-xhci\0generic-xhci";
    OSData *compatProp = OSData::withBytes(kCompat, sizeof(kCompat));

    bool ok = false;
    if (nub && nub->init() && ranges && busProp && irqProp && compatProp) {
        nub->setDeviceMemory(ranges);
        nub->setName("usb-host0");
        nub->setProperty("bus-number", busProp);
        nub->setProperty("compatible", compatProp);
        nub->setProperty("interrupts", irqProp);
        nub->setProperty("built-in", kOSBooleanTrue);
        IOService *platform = IOService::getPlatform();
        if (platform && nub->attach(platform) && nub->start(platform)) {
            nub->registerService(kIOServiceSynchronous);
            ok = true;
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
            PipaUsbXhci *xhci = OSTypeAlloc(PipaUsbXhci);
            if (xhci && xhci->init() && xhci->attach(nub)) {
                if (!xhci->start(nub)) {
                    IOLog("PipaUsbHost: PipaUsbXhci::start failed\n");
                    xhci->detach(nub);
                    ok = false;
                } else {
                    xhci->registerService(kIOServiceSynchronous);
                    IOLog("PipaUsbHost: PipaUsbXhci started on usb-host0\n");
                }
            }
            OSSafeReleaseNULL(xhci);
#else
            IOLog("PipaUsbHost: usb-host0 nub published (MMIO 0x%llx+0x%llx, INTID %u; AppleUSBXHCI ABI bridge ready)\n",
                  USBH_XHCI_WINDOW_BASE, USBH_XHCI_WINDOW_SIZE, USBH_IRQ_DWC3_INTID);
#endif
        }
    }

    OSSafeReleaseNULL(compatProp);
    OSSafeReleaseNULL(irqProp);
    OSSafeReleaseNULL(busProp);
    OSSafeReleaseNULL(ranges);
    OSSafeReleaseNULL(xhciMem);

    if (ok) {
        gHostNub = nub;
    } else if (nub) {
        nub->terminate(kIOServiceSynchronous);
        nub->release();
    }
    return ok;
}

uint32_t countEnumeratedUsbDevices() {
    OSDictionary *match = IOService::serviceMatching("IOUSBHostDevice");
    OSIterator *it = match ? IOService::getMatchingServices(match) : nullptr;
    uint32_t count = 0;
    while (OSObject *obj = it ? it->getNextObject() : nullptr) {
        ++count;
        IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, obj);
        OSNumber *vid = entry ? OSDynamicCast(OSNumber, entry->getProperty("idVendor")) : nullptr;
        OSNumber *pid = entry ? OSDynamicCast(OSNumber, entry->getProperty("idProduct")) : nullptr;
        if (vid && pid) {
            native_usb_stats[13] = (vid->unsigned32BitValue() << 16) | (pid->unsigned32BitValue() & 0xFFFFu);
        }
    }
    OSSafeReleaseNULL(it);
    OSSafeReleaseNULL(match);
    return count;
}

void usbHostThread(void *, wait_result_t) {
    // Map required SM8250 MMIO windows:
    if (!mapRegion(USBH_GCC_BASE, USBH_GCC_SIZE, gCtx.wins[USBH_WIN_GCC]) ||
        !mapRegion(USBH_QSCRATCH_BASE & ~0xFFFULL, 0x1000ULL, gCtx.wins[USBH_WIN_QSCRATCH])) {
        gCtx.result.error = -10;
        updateStatusRow(0, 0, 0);
        IOLog("PipaUsbHost: failed to map GCC/QSCRATCH\n");
        return;
    }
    gCtx.wins[USBH_WIN_QSCRATCH].va += (USBH_QSCRATCH_BASE & 0xFFFULL);

    if (gCtx.stageReq >= 3u) {
        if (!mapRegion(USBH_HSPHY_BASE, USBH_HSPHY_SIZE, gCtx.wins[USBH_WIN_HSPHY]) ||
            !mapRegion(USBH_QMPPHY_BASE, USBH_QMPPHY_SIZE, gCtx.wins[USBH_WIN_QMPPHY])) {
            gCtx.result.error = -11;
            updateStatusRow(0, 0, 0);
            IOLog("PipaUsbHost: failed to map HS/QMP PHYs\n");
            return;
        }
    }
    if (gCtx.stageReq >= 4u) {
        if (!mapRegion(USBH_DWC3_GLOBALS_BASE, USBH_DWC3_GLOBALS_SIZE, gCtx.wins[USBH_WIN_DWC3_GLOBALS]) ||
            !mapRegion(USBH_XHCI_WINDOW_BASE, USBH_XHCI_WINDOW_SIZE, gCtx.wins[USBH_WIN_XHCI])) {
            gCtx.result.error = -12;
            updateStatusRow(0, 0, 0);
            IOLog("PipaUsbHost: failed to map DWC3/xHCI windows\n");
            return;
        }
    }

    (void)gCtx.spmi.init();

    struct usbh_io io = {
        &gCtx, cbRead32, cbWrite32, cbSpmiRead8, cbSpmiWrite8, cbDelayUs
    };

    // Run Stage 1 first so we inspect CC role before deciding whether to assert 5V OTG VBUS in Stage 4.
    int rc = usbh_run_stages(&io, 1u, gCtx.enableSs, 0, &gCtx.result);
    if (rc != 0) {
        updateStatusRow(0, 0, 0);
        IOLog("PipaUsbHost: stage 1 snapshot failed (%d)\n", rc);
        return;
    }
    if (gCtx.stageReq == 1u) {
        updateStatusRow(0, 0, 0);
        IOLog("PipaUsbHost: stage 1 complete: %s\n", native_usb_row);
        return;
    }

    // Program Apps SMMU bypass for USB3 primary stream 0x0000 before releasing controller into DMA/xHCI.
    rc = configureUsbSmmuBypass();
    if (rc != 0) {
        gCtx.result.error = rc;
        updateStatusRow(0, 0, 0);
        return;
    }

    int wantOtgVbus = 0;
    if (gCtx.vbusPolicy == 1) {
        wantOtgVbus = vbusOutputAllowed() ? 1 : 0;
    } else if (gCtx.vbusPolicy < 0) {
        wantOtgVbus = (gCtx.result.snap.typec.role == USBH_ROLE_HOST && vbusOutputAllowed()) ? 1 : 0;
    }

    unsigned hwStages = gCtx.stageReq > 4u ? 4u : gCtx.stageReq;
    rc = usbh_run_stages(&io, hwStages, gCtx.enableSs, wantOtgVbus, &gCtx.result);
    if (rc != 0) {
        updateStatusRow(0, 0, 0);
        IOLog("PipaUsbHost: stage %u failed (%d): %s\n", gCtx.result.stage_done + 1u, rc, native_usb_row);
        return;
    }

    if (gCtx.stageReq >= 5u) {
        if (!publishXhciHostNub()) {
            gCtx.result.error = -501;
            updateStatusRow(0, 0, 0);
            return;
        }
        gCtx.result.stage_done = 5u;
    }

    // Periodic root-port, Type-C OTG VBUS hotplug, & IOUSBHostDevice telemetry loop:
    int otgActive = wantOtgVbus;
    for (;;) {
        if (gCtx.stageReq >= 4u && gCtx.spmi.ready && gCtx.vbusPolicy != 0) {
            uint8_t misc = 0, src = 0, snk = 0, otg = 0, usbin = 0;
            if (!cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MISC_STATUS, &misc)) {
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SRC_STATUS, &src);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SNK_STATUS, &snk);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &otg);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_USBIN, USBH_SMB_USBIN_RT_STS, &usbin);
                struct usbh_typec_state tc = usbh_decode_typec(misc, src, snk, otg, usbin);
                gCtx.result.snap.typec = tc;
                int needOtg = (gCtx.vbusPolicy == 1)
                                  ? (vbusOutputAllowed() ? 1 : 0)
                                  : ((tc.role == USBH_ROLE_HOST && vbusOutputAllowed()) ? 1 : 0);
                if (needOtg != otgActive) {
                    (void)cbSpmiWrite8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG,
                                       needOtg ? USBH_SMB_DCDC_OTG_EN : 0u);
                    otgActive = needOtg;
                    IOLog("PipaUsbHost: Type-C role=%d cc=%02x -> 5V OTG VBUS %s\n",
                          static_cast<int>(tc.role), tc.misc_sts, needOtg ? "ON" : "OFF");
                }
            }
        }
        uint32_t portsc0 = 0, portsc1 = 0;
        if (gCtx.result.stage_done >= 4u && gCtx.wins[USBH_WIN_XHCI].va && gCtx.result.xhci_caps.cap_length >= 0x20u) {
            uint32_t op = gCtx.result.xhci_caps.cap_length;
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_USBCMD, &gCtx.result.xhci_usbcmd);
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_USBSTS, &gCtx.result.xhci_usbsts);
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_PORTSC_BASE, &portsc0);
            if (gCtx.result.xhci_caps.max_ports > 1u) {
                (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_PORTSC_BASE + USBH_XHCI_OP_PORTSC_STRIDE, &portsc1);
            }
        }
        uint32_t devs = (gCtx.result.stage_done >= 5u) ? countEnumeratedUsbDevices() : 0u;
        updateStatusRow(portsc0, portsc1, devs);
        if (gCtx.stageReq < 4u) break;
        IOSleep(2000u);
    }
}

}  // namespace

extern "C" void pipa_usb_host_notify_vbus(int vbus_present) {
    gExternalVbusHint = vbus_present ? 1 : 0;
}

extern "C" void pipa_usb_host_probe(void) {
    static int started = 0;
    if (started) return;

    unsigned stage = 0;
    if (!PE_parse_boot_argn("pipa-usb", &stage, sizeof(stage)) || stage == 0u) return;
    if (stage > 5u) stage = 5u;
    started = 1;

    gCtx.stageReq = stage;
    unsigned ssArg = 1;
    if (PE_parse_boot_argn("pipa-usb-ss", &ssArg, sizeof(ssArg))) gCtx.enableSs = (ssArg != 0u) ? 1 : 0;
    unsigned vbusArg = 0;
    if (PE_parse_boot_argn("pipa-usb-vbus", &vbusArg, sizeof(vbusArg))) gCtx.vbusPolicy = (vbusArg != 0u) ? 1 : 0;

    IOLog("PipaUsbHost: starting stage=%u ss=%d vbus_policy=%d\n",
          gCtx.stageReq, gCtx.enableSs, gCtx.vbusPolicy);

    thread_t thread = nullptr;
    if (kernel_thread_start(usbHostThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        native_usb_error = -1;
        IOLog("PipaUsbHost: failed to spawn worker thread\n");
    }
}
