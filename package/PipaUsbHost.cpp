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
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODMACommand.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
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
uintptr_t phystokv(uint64_t pa);
boolean_t ml_get_interrupts_enabled(void);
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
    uint32_t apidDcdc = 0xFFFFFFFFu;
    uint32_t apidUsbin = 0xFFFFFFFFu;
    uint32_t apidTypec = 0xFFFFFFFFu;
    uint8_t ownerDcdc = 0xFFu;
    uint8_t ownerUsbin = 0xFFu;
    uint8_t ownerTypec = 0xFFu;
    volatile uint32_t *obsDcdc = nullptr;
    volatile uint32_t *chDcdc = nullptr;
    volatile uint32_t *obsUsbin = nullptr;
    volatile uint32_t *obsTypec = nullptr;
    volatile uint32_t *chTypec = nullptr;
    bool ready = false;

    int findApid(uint16_t ppid, uint32_t *apid, uint8_t *ownerOut) const {
        int found = -1;
        uint8_t foundOwner = 0xFFu;
        for (uint32_t i = 0; i < numApids; ++i) {
            uint32_t entry = core[(kSpmiApidMap + 4u * i) / 4u];
            if (!entry || ((entry >> 8) & 0xFFFu) != ppid) continue;
            uint8_t own = static_cast<uint8_t>(cnfg[(kSpmiCnfgOwner + 4u * i) / 4u] & 7u);
            if (found < 0 || own == 0u) {
                found = static_cast<int>(i);
                foundOwner = own;
            }
        }
        if (found < 0) return -1;
        *apid = static_cast<uint32_t>(found);
        if (ownerOut) *ownerOut = foundOwner;
        return 0;
    }

    bool init() {
        core = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCore, 0x2000ULL)));
        if (!core) return false;
        numApids = core[1] & 0x7FFu;
        if (core[0] < 0x50000000u || core[0] >= 0x70000000u || !numApids || numApids > kSpmiMaxApids) return false;
        cnfg = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCnfg, 0x1000ULL)));
        if (!cnfg) return false;

        if (findApid(USBH_SPMI_PPID_SMB_TYPEC, &apidTypec, &ownerTypec) == 0) {
            obsTypec = mapPage(kSpmiObsrvr + kSpmiObsStride * apidTypec);
            chTypec = mapPage(kSpmiChnls + kSpmiChnlStride * apidTypec);
        }
        if (findApid(USBH_SPMI_PPID_SMB_DCDC, &apidDcdc, &ownerDcdc) == 0) {
            obsDcdc = mapPage(kSpmiObsrvr + kSpmiObsStride * apidDcdc);
            chDcdc = mapPage(kSpmiChnls + kSpmiChnlStride * apidDcdc);
        }
        if (findApid(USBH_SPMI_PPID_SMB_USBIN, &apidUsbin, &ownerUsbin) == 0) {
            obsUsbin = mapPage(kSpmiObsrvr + kSpmiObsStride * apidUsbin);
        }
        ready = (obsTypec != nullptr && obsDcdc != nullptr && obsUsbin != nullptr);
        IOLog("PipaUsbHost: spmi typec=%u(ee%u) dcdc=%u(ee%u) usbin=%u(ee%u) ready=%d\n",
              apidTypec, ownerTypec, apidDcdc, ownerDcdc, apidUsbin, ownerUsbin, ready ? 1 : 0);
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

    volatile uint32_t *channelFor(uint16_t ppid, uint8_t *ownerOut) const {
        if (ppid == USBH_SPMI_PPID_SMB_TYPEC) {
            if (ownerOut) *ownerOut = ownerTypec;
            return chTypec;
        }
        if (ppid == USBH_SPMI_PPID_SMB_DCDC) {
            if (ownerOut) *ownerOut = ownerDcdc;
            return chDcdc;
        }
        return nullptr;
    }

    int read8(uint16_t ppid, uint8_t reg, uint8_t *out) const {
        volatile uint32_t *obs = observerFor(ppid);
        if (!obs) return -1;
        int rc = -1;
        for (unsigned attempt = 0; attempt < 4u; ++attempt) {
            obs[kSpmiCmd / 4u] = (1u << 27) | (static_cast<uint32_t>(reg) << 4);
            dsbBarrier();
            rc = waitDone(obs);
            if (rc == 0) {
                *out = static_cast<uint8_t>(obs[kSpmiRdata0 / 4u]);
                return 0;
            }
            IODelay(100);
        }
        return rc;
    }

    int write8(uint16_t ppid, uint8_t reg, uint8_t val) const {
        uint8_t own = 0xFFu;
        volatile uint32_t *ch = channelFor(ppid, &own);
        if (!ch) return -1;
        if (own != 0u) return -2;
        int rc = -1;
        for (unsigned attempt = 0; attempt < 4u; ++attempt) {
            ch[kSpmiWdata0 / 4u] = val;
            ch[kSpmiCmd / 4u] = static_cast<uint32_t>(reg) << 4;
            dsbBarrier();
            rc = waitDone(ch);
            if (rc == 0) return 0;
            IODelay(100);
        }
        return rc;
    }
};

struct UsbHostContext {
    Region wins[USBH_WIN_COUNT];
    Region smmu;
    Region gicDist;
    Region tlmmVbusDis;
    SpmiContext spmi;
    OSSharedPtr<IOBufferMemoryDescriptor> smmuTable;
    unsigned stageReq = 0;
    int enableSs = 1;
    int vbusPolicy = -1;  // -1 = auto (from CC Sink detect), 0 = off, 1 = force on
    int smmuSlot = -1;
    int smmuBank = -1;
    unsigned smmuPages = 0;
    bool smmuNc = false;
    bool tlmmVbusInited = false;
    bool vbusDisWarned = false;
    int lastQmpOrient = -1;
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

void smmuDelayUs(void *, unsigned us) {
    IODelay(us);
}

int configureUsbSmmuBypass() {
    if (!mapRegion(USBH_APPS_SMMU_BASE, USBH_APPS_SMMU_SIZE, gCtx.smmu)) return -250;

    // SM8250 usb_1_dwc3 (aggre1_noc MASTER_USB3) is non-dma-coherent in sm8250.dtsi and cannot snoop CPU D-cache.
    // Allocate a 4 KiB L1 identity page table (2..64 GiB, MAIR0=0x44 Normal Non-Cacheable) and bind SID 0x0000 to a
    // dedicated Stage-1 NC context bank, paired with kIOMapWriteCombineCache on AppleUSBXHCI rings/contexts and
    // IODMACommand::kNonCoherent on caller transfer buffers.
    gCtx.smmuTable = OSSharedPtr<IOBufferMemoryDescriptor>(
        IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            4096u, 0xfffffff000ULL),
        OSNoRetain);
    if (gCtx.smmuTable && gCtx.smmuTable->prepare() == kIOReturnSuccess) {
        addr64_t segLen = 0;
        uint64_t tablePa = gCtx.smmuTable->getPhysicalSegment(0, &segLen);
        uint64_t *tableVa = static_cast<uint64_t *>(gCtx.smmuTable->getBytesNoCopy());
        if (tableVa && tablePa && segLen >= 4096u) {
            usbh_smmu_fill_identity_l1(tableVa);
            uintptr_t vaStart = reinterpret_cast<uintptr_t>(tableVa);
            for (uintptr_t at = vaStart; at < vaStart + 4096u; at += 64u) {
                __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
            }
            dsbBarrier();

            struct usbh_smmu_nc_io cio = {
                reinterpret_cast<void *>(gCtx.smmu.va), smmuRd, smmuWr, smmuDelayUs
            };
            struct usbh_smmu_nc_plan cplan = usbh_smmu_configure_nc(&cio, USBH_SMMU_SID, tablePa);
            if (!cplan.error) {
                gCtx.smmuSlot = static_cast<int>(cplan.slot);
                gCtx.smmuBank = static_cast<int>(cplan.bank);
                gCtx.smmuPages = cplan.pages;
                gCtx.smmuNc = true;
                if (cplan.reclaimed) {
                    IOLog("PipaUsbHost: reclaimed SID 0x%04x slot %u smr=%08x s2cr=%08x bank=%u sctlr=%08x cbar=%08x cba2r=%08x\n",
                          USBH_SMMU_SID, cplan.slot, cplan.old_smr, cplan.old_s2cr, cplan.old_s2cr & 0xffu,
                          cplan.old_sctlr, cplan.old_cbar, cplan.old_cba2r);
                }
                IOLog("PipaUsbHost: SMMU SID 0x%04x -> slot %d bank %d (Normal-NC mair0=0x%02x oas=%u table=0x%llx)\n",
                      USBH_SMMU_SID, gCtx.smmuSlot, gCtx.smmuBank, USBH_SMMU_MAIR0_NORMAL_NC, cplan.oas, tablePa);
                return 0;
            }
            IOLog("PipaUsbHost: Normal-NC SMMU setup failed (%s); falling back to bypass\n", cplan.error);
        }
        gCtx.smmuTable->complete();
    } else {
        IOLog("PipaUsbHost: Normal-NC SMMU table alloc failed; falling back to bypass\n");
    }
    gCtx.smmuTable.reset();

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

// Apply pipa.dts/dtbo_16.dts pinctrl-0 = usb_vbus_suspend (output-low, pull-down) on TLMM SOUTH GPIO 74
// unless firmware explicitly asserted vbus_disable_active (OE=1, OUT=1).
void initVbusDisableGpio() {
    if (gCtx.tlmmVbusInited) return;
    gCtx.tlmmVbusInited = true;
    if (!gCtx.tlmmVbusDis.va &&
        !mapRegion(USBH_TLMM_BASE + USBH_GPIO_VBUS_DISABLE_CTL, 0x1000ULL, gCtx.tlmmVbusDis)) {
        return;
    }
    volatile uint32_t *ctlReg = reinterpret_cast<volatile uint32_t *>(gCtx.tlmmVbusDis.va + USBH_TLMM_CFG_OFF);
    volatile uint32_t *ioReg = reinterpret_cast<volatile uint32_t *>(gCtx.tlmmVbusDis.va + USBH_TLMM_IN_OUT_OFF);
    uint32_t ctl0 = *ctlReg;
    uint32_t io0 = *ioReg;
    if (!usbh_vbus_gpio_explicitly_disabled(ctl0, io0) &&
        (ctl0 != USBH_TLMM_VBUS_SUSPEND_CFG || (io0 & (USBH_TLMM_IN_BIT | USBH_TLMM_OUT_BIT)) != 0u)) {
        *ioReg = 0u;
        *ctlReg = USBH_TLMM_VBUS_SUSPEND_CFG;
        dsbBarrier();
        IODelay(50);
    }
    uint32_t ctl1 = *ctlReg;
    uint32_t io1 = *ioReg;
    IOLog("PipaUsbHost: TLMM GPIO%u (vbus-disable) ctl=%03x->%03x io=%x->%x\n",
          USBH_GPIO_VBUS_DISABLE, ctl0, ctl1, io0, io1);
}

// Check pipa.dts vbus-disable-gpio (TLMM SOUTH GPIO 74): returns true if VBUS output is not inhibited.
bool vbusOutputAllowed() {
    if (!gCtx.tlmmVbusDis.va &&
        !mapRegion(USBH_TLMM_BASE + USBH_GPIO_VBUS_DISABLE_CTL, 0x1000ULL, gCtx.tlmmVbusDis)) {
        return true;
    }
    uint32_t ctl = *reinterpret_cast<volatile uint32_t *>(gCtx.tlmmVbusDis.va + USBH_TLMM_CFG_OFF);
    uint32_t ioVal = *reinterpret_cast<volatile uint32_t *>(gCtx.tlmmVbusDis.va + USBH_TLMM_IN_OUT_OFF);
    bool disabled = usbh_vbus_gpio_explicitly_disabled(ctl, ioVal) != 0 ||
                    (ioVal & USBH_TLMM_IN_BIT) != 0u;
    if (disabled && !gCtx.vbusDisWarned) {
        gCtx.vbusDisWarned = true;
        IOLog("PipaUsbHost: TLMM GPIO%u (vbus-disable) asserted high (ctl=%03x io=%x); keeping 5V OTG VBUS off\n",
              USBH_GPIO_VBUS_DISABLE, ctl, ioVal);
    } else if (!disabled) {
        gCtx.vbusDisWarned = false;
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
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
static void pipaUsbInvalidatePendingInBufs();
#endif

static constexpr unsigned kPipaXhciIrCount = 3u;
static constexpr uint32_t kPipaImanPendingEnabled = 3u;
static constexpr unsigned kPipaGicBank = USBH_IRQ_DWC3_INTID / 32u;
static constexpr uint32_t kPipaGicBit = 1u << (USBH_IRQ_DWC3_INTID % 32u);
static constexpr unsigned kPipaGicIspendr = 0x200u / 4u + kPipaGicBank;
static constexpr unsigned kPipaGicIcpendr = 0x280u / 4u + kPipaGicBank;
static constexpr unsigned kPipaGicIsactiver = 0x300u / 4u + kPipaGicBank;

static IOSimpleLock *gPipaIrqLock = nullptr;
static volatile uint32_t gPipaTotalIrqCount = 0;
static volatile uint32_t gPipaSecondaryKicks = 0;

class PipaUsbHostNub : public IOService {
    OSDeclareDefaultStructors(PipaUsbHostNub)
private:
    struct Source {
        IOInterruptAction handler;
        OSObject *target;
        void *refCon;
        uint32_t delivered;
        bool running;
    };

    static PipaUsbHostNub *gActive;
    static bool gSpiAttached;
    static bool gSpiMasked;

    Source fSources[kPipaXhciIrCount] = {};
    uint32_t fEnabledMask = 0;
    const volatile uint32_t *fRuntime = nullptr;
    const volatile uint32_t *fOpRegs = nullptr;
    volatile uint32_t *fGicDist = nullptr;
    bool fSoftPending = false;
    bool fEnableIrqLogged = false;
    bool fPmJoined = false;

    static void ensureLock() {
        if (!gPipaIrqLock) {
            gPipaIrqLock = IOSimpleLockAlloc();
        }
    }

    static void updateSpiMaskLocked() {
        const bool iman0Blocked = gActive && gActive->fRuntime &&
                                  !(gActive->fEnabledMask & 1u) &&
                                  (gActive->fRuntime[8u] & kPipaImanPendingEnabled) == kPipaImanPendingEnabled;
        const bool masked = !gActive || !gActive->fEnabledMask || iman0Blocked;
        if (gSpiAttached && masked != gSpiMasked && &armcpu_spi_mask != nullptr &&
            armcpu_spi_mask(USBH_IRQ_DWC3_INTID, masked) == kIOReturnSuccess) {
            gSpiMasked = masked;
        }
    }

    bool pendSecondaryLocked() {
        if (!fGicDist || !fRuntime || gSpiMasked) return false;
        for (unsigned i = 1u; i < kPipaXhciIrCount; ++i) {
            if ((fEnabledMask & (1u << i)) && !fSources[i].running &&
                (fRuntime[8u * (i + 1u)] & kPipaImanPendingEnabled) == kPipaImanPendingEnabled) {
                if (!((fGicDist[kPipaGicIspendr] | fGicDist[kPipaGicIsactiver]) & kPipaGicBit)) {
                    fSoftPending = true;
                    fGicDist[kPipaGicIspendr] = kPipaGicBit;
                    dsbBarrier();
                    __atomic_fetch_add(&gPipaSecondaryKicks, 1u, __ATOMIC_RELAXED);
                    return true;
                }
                break;
            }
        }
        return false;
    }

    static void dwc3SpiTrampoline(void *) {
        __atomic_fetch_add(&gPipaTotalIrqCount, 1u, __ATOMIC_RELAXED);
        if (!gPipaIrqLock) return;

        IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        PipaUsbHostNub *nub = gActive;
        if (nub && nub->fGicDist && nub->fSoftPending) {
            nub->fGicDist[kPipaGicIcpendr] = kPipaGicBit;
            dsbBarrier();
            nub->fSoftPending = false;
        }
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);

#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
        pipaUsbInvalidatePendingInBufs();
#endif

        bool dispatched = false;
        for (unsigned i = 0u; i < kPipaXhciIrCount; ++i) {
            state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
            nub = gActive;
            if (nub && nub->fRuntime && (nub->fEnabledMask & (1u << i)) &&
                (nub->fRuntime[8u * (i + 1u)] & kPipaImanPendingEnabled) == kPipaImanPendingEnabled) {
                Source &entry = nub->fSources[i];
                IOInterruptAction handler = entry.handler;
                OSObject *target = entry.target;
                void *refCon = entry.refCon;
                if (handler) {
                    entry.running = true;
                    ++entry.delivered;
                    dispatched = true;
                    IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
                    handler(target, refCon, nub, static_cast<int>(i));
                    state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
                    entry.running = false;
                }
            }
            IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
        }

        state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        if (!dispatched) updateSpiMaskLocked();
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
    }

    void drainSource(unsigned index) {
        if (!gPipaIrqLock || index >= kPipaXhciIrCount) return;
        for (;;) {
            IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
            bool running = fSources[index].running;
            IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
            if (!running) return;
            IOSleep(1);
        }
    }

    IOReturn setSourceEnabled(int source, bool enabled) {
        if (static_cast<unsigned>(source) >= kPipaXhciIrCount) return kIOReturnNoInterrupt;
        ensureLock();
        if (!gPipaIrqLock) return kIOReturnNoMemory;
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        if (enabled && fSources[source].handler) {
            fEnabledMask |= (1u << source);
        } else {
            fEnabledMask &= ~(1u << source);
        }
        updateSpiMaskLocked();
        if (enabled && this == gActive) {
            (void)pendSecondaryLocked();
        }
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
        if (enabled && source == 0 && !fEnableIrqLogged) {
            fEnableIrqLogged = true;
            IOLog("PipaUsbHost: enableInterrupt(0) multi-IR active (mask=0x%x)\n", fEnabledMask);
        }
        return kIOReturnSuccess;
    }

public:
    static void route(PipaUsbHostNub *nub,
                      const volatile uint32_t *rtRegs = nullptr,
                      const volatile uint32_t *op = nullptr,
                      volatile uint32_t *gic = nullptr) {
        ensureLock();
        if (!gPipaIrqLock) return;
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        PipaUsbHostNub *old = gActive;
        if (old && !nub && old->fGicDist && old->fSoftPending) {
            old->fGicDist[kPipaGicIcpendr] = kPipaGicBit;
            dsbBarrier();
            old->fSoftPending = false;
        }
        if (nub) {
            nub->fRuntime = rtRegs;
            nub->fOpRegs = op;
            nub->fGicDist = gic;
            nub->fSoftPending = false;
        }
        gActive = nub;
        updateSpiMaskLocked();
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
        if (old && !nub) {
            for (unsigned i = 0u; i < kPipaXhciIrCount; ++i) old->drainSource(i);
            IOInterruptState st2 = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
            old->fEnabledMask = 0;
            for (unsigned i = 0u; i < kPipaXhciIrCount; ++i) old->fSources[i] = {};
            old->fRuntime = nullptr;
            old->fOpRegs = nullptr;
            old->fGicDist = nullptr;
            IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, st2);
        }
    }

    static bool pollSecondary() {
        if (!gPipaIrqLock) return false;
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        PipaUsbHostNub *nub = gActive;
        bool connected = false;
        if (nub && nub->fOpRegs) {
            connected = ((nub->fOpRegs[0x400u / 4u] | nub->fOpRegs[0x410u / 4u]) & 1u) != 0u;
            if (connected) {
                (void)nub->pendSecondaryLocked();
            }
        }
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
        return connected;
    }

    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;
    unsigned long maxCapabilityForDomainState(IOPMPowerFlags domainState) override;
    unsigned long initialPowerStateForDomainState(IOPMPowerFlags domainState) override;
    uint32_t irqCount() const { return __atomic_load_n(&gPipaTotalIrqCount, __ATOMIC_RELAXED); }
    uint32_t secondaryKicks() const { return __atomic_load_n(&gPipaSecondaryKicks, __ATOMIC_RELAXED); }
    IOReturn getInterruptType(int source, int *interruptType) override;
    IOReturn registerInterrupt(int source, OSObject *target, IOInterruptAction handler, void *refCon = nullptr) override;
    IOReturn unregisterInterrupt(int source) override;
    IOReturn enableInterrupt(int source) override;
    IOReturn disableInterrupt(int source) override;
};

OSDefineMetaClassAndStructors(PipaUsbHostNub, IOService)
PipaUsbHostNub *PipaUsbHostNub::gActive = nullptr;
bool PipaUsbHostNub::gSpiAttached = false;
bool PipaUsbHostNub::gSpiMasked = false;

bool PipaUsbHostNub::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    static IOPMPowerState kNubPmStates[2] = {};
    kNubPmStates[0].version = kIOPMPowerStateVersion1;
    kNubPmStates[1].version = kIOPMPowerStateVersion1;
    kNubPmStates[1].capabilityFlags = kIOPMDeviceUsable | kIOPMPreventIdleSleep;
    kNubPmStates[1].outputPowerCharacter = kIOPMPowerOn;
    kNubPmStates[1].inputPowerRequirement = kIOPMPowerOn;
    PMinit();
    if (provider) provider->joinPMtree(this);
    IOReturn pmRc = registerPowerDriver(this, kNubPmStates, 2);
    IOLog("PipaUsbHost: PipaUsbHostNub::registerPowerDriver -> 0x%x\n", static_cast<unsigned>(pmRc));
    if (pmRc == kIOReturnSuccess) {
        (void)changePowerStateToPriv(1);
        fPmJoined = true;
    } else {
        PMstop();
    }
    return true;
}

static volatile uint32_t gUsbPmSuspended = 0u;
static volatile uint32_t gUsbRuntimeSuspended = 0u;

IOReturn PipaUsbHostNub::setPowerState(unsigned long powerStateOrdinal, IOService *) {
    const bool wantOn = (powerStateOrdinal != 0ul);
    if (!wantOn) {
        __atomic_store_n(&gUsbPmSuspended, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&gUsbRuntimeSuspended, 1u, __ATOMIC_RELEASE);
        if (gCtx.wins[USBH_WIN_QMPPHY].va && !usbh_qmp_should_skip_usb3(USBH_QMP_MODE_SEL_USB)) {
            (void)cbWrite32(&gCtx, USBH_WIN_QMPPHY, USBH_QMP_PCS_POWER_DOWN_CTRL, 0u);
        }
        if (gCtx.wins[USBH_WIN_GCC].va) {
            uint32_t pipe = 0u;
            if (cbRead32(&gCtx, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_PIPE_CBCR, &pipe) == 0 && (pipe & USBH_CBCR_ENABLE)) {
                (void)cbWrite32(&gCtx, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_PIPE_CBCR, pipe & ~USBH_CBCR_ENABLE);
            }
        }
        IOLog("PipaUsbHost: PipaUsbHostNub::setPowerState(0) suspended\n");
        return kIOPMAckImplied;
    }
    // 0232-usb-dwc3-qcom-legacy-skip-resume-when-already-runtime-suspended.patch:
    // If already runtime-suspended, clear pm_suspended and skip redundant clock/DDR re-enable.
    if (__atomic_load_n(&gUsbRuntimeSuspended, __ATOMIC_ACQUIRE) != 0u) {
        __atomic_store_n(&gUsbPmSuspended, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&gUsbRuntimeSuspended, 0u, __ATOMIC_RELEASE);
        IOLog("PipaUsbHost: PipaUsbHostNub::setPowerState(1) fast-resume from runtime suspend\n");
        return kIOPMAckImplied;
    }
    __atomic_store_n(&gUsbPmSuspended, 0u, __ATOMIC_RELEASE);
    if (gCtx.wins[USBH_WIN_GCC].va) {
        uint32_t pipe = 0u;
        if (cbRead32(&gCtx, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_PIPE_CBCR, &pipe) == 0 && !(pipe & USBH_CBCR_ENABLE)) {
            (void)cbWrite32(&gCtx, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_PIPE_CBCR, pipe | USBH_CBCR_ENABLE);
        }
    }
    if (gCtx.wins[USBH_WIN_QMPPHY].va) {
        (void)cbWrite32(&gCtx, USBH_WIN_QMPPHY, USBH_QMP_PCS_POWER_DOWN_CTRL, USBH_QMP_PCS_PWRDN_BIT);
    }
    IOLog("PipaUsbHost: PipaUsbHostNub::setPowerState(%lu) resumed\n", powerStateOrdinal);
    return kIOPMAckImplied;
}

unsigned long PipaUsbHostNub::maxCapabilityForDomainState(IOPMPowerFlags domainState) {
    return (domainState & kIOPMPowerOn) ? 1ul : 0ul;
}

unsigned long PipaUsbHostNub::initialPowerStateForDomainState(IOPMPowerFlags domainState) {
    return (domainState & kIOPMPowerOn) ? 1ul : 0ul;
}

void PipaUsbHostNub::stop(IOService *provider) {
    for (unsigned i = 0u; i < kPipaXhciIrCount; ++i) {
        (void)unregisterInterrupt(static_cast<int>(i));
    }
    if (gActive == this) {
        route(nullptr);
    }
    if (fPmJoined) {
        PMstop();
        fPmJoined = false;
    }
    IOService::stop(provider);
}

IOReturn PipaUsbHostNub::getInterruptType(int source, int *interruptType) {
    if (static_cast<unsigned>(source) >= kPipaXhciIrCount) return kIOReturnNoInterrupt;
    if (!interruptType) return kIOReturnBadArgument;
    *interruptType = kIOInterruptTypeLevel;
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::registerInterrupt(int source, OSObject *target, IOInterruptAction handler, void *refCon) {
    if (static_cast<unsigned>(source) >= kPipaXhciIrCount) return kIOReturnNoInterrupt;
    if (!handler) return kIOReturnBadArgument;
    if (&armcpu_spi_attach == nullptr || &armcpu_spi_mask == nullptr) return kIOReturnNotReady;
    ensureLock();
    if (!gPipaIrqLock) return kIOReturnNoMemory;
    if (!gSpiAttached) {
        uint32_t readback = 0;
        uint64_t router = 0;
        IOReturn rc = armcpu_spi_attach(USBH_IRQ_DWC3_INTID, false, dwc3SpiTrampoline, nullptr, &readback, &router);
        if (rc != kIOReturnSuccess && rc != kIOReturnExclusiveAccess) {
            return rc;
        }
        IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
        gSpiAttached = true;
        updateSpiMaskLocked();
        IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
        IOLog("PipaUsbHost: attached INTID %u (3-IR mode) readback=0x%x router=0x%llx\n",
              USBH_IRQ_DWC3_INTID, readback, static_cast<unsigned long long>(router));
    }
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
    Source &entry = fSources[source];
    entry.target = target;
    entry.refCon = refCon;
    entry.handler = handler;
    IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
    IOLog("PipaUsbHost: registered xHCI interrupter source %d\n", source);
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::unregisterInterrupt(int source) {
    if (static_cast<unsigned>(source) >= kPipaXhciIrCount) return kIOReturnNoInterrupt;
    if (!gPipaIrqLock) return kIOReturnSuccess;
    IOInterruptState state = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
    fEnabledMask &= ~(1u << source);
    fSources[source].handler = nullptr;
    updateSpiMaskLocked();
    IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, state);
    drainSource(static_cast<unsigned>(source));
    IOInterruptState st2 = IOSimpleLockLockDisableInterrupt(gPipaIrqLock);
    fSources[source].target = nullptr;
    fSources[source].refCon = nullptr;
    IOSimpleLockUnlockEnableInterrupt(gPipaIrqLock, st2);
    return kIOReturnSuccess;
}

IOReturn PipaUsbHostNub::enableInterrupt(int source) {
    return setSourceEnabled(source, true);
}

IOReturn PipaUsbHostNub::disableInterrupt(int source) {
    return setSourceEnabled(source, false);
}

[[maybe_unused]] static bool gSecondaryWorkerStarted = false;

[[maybe_unused]] static void secondaryIrqWorker(void *, wait_result_t) {
    for (;;) {
        if (__atomic_load_n(&gUsbPmSuspended, __ATOMIC_ACQUIRE) != 0u) {
            IOSleep(250u);
            continue;
        }
        const bool connected = PipaUsbHostNub::pollSecondary();
        IOSleep(connected ? 1u : 100u);
    }
}

#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
struct PipaDmaCommandAccess : public IODMACommand {
    void forceNonCoherent() { fMappingOptions = kNonCoherent; }
};

// ---------------------------------------------------------------------------
// SM8250 DWC3 DMA cache maintenance at the xHCI command doorbell (slot 0).
//
// Controller rings/contexts/DCBAA are mapped Normal-NC via kIOMapWriteCombineCache
// ([+0x5ac]/[+0x5b0] patched in PipaUsbXhci::start), and Transfer TRB Interrupter
// Target=0 (IR[0]) is enforced natively by scripts/patch-xhci-single-ir.py.
// Keep dc cvac on the slot-0 command ring path so EnableSlot / AddressDevice /
// ConfigureEndpoint remain coherent regardless of allocation path; for endpoint
// doorbells (slot != 0), only resume a U3-suspended USB2 root port and rely on
// Normal-NC + the dsb sy barrier in regWrite32().
// Doorbell convention (verified from 26C5035r AppleUSBXHCI::ringDoorbell):
//   regWrite32(this+0x668 /* doorbell base VA */, slot*4, value)
// ---------------------------------------------------------------------------
static uint64_t gPipaUsbLastCrcr = 0;

// Resume a USB2 root port stuck in U3 (PLS=3) back to U0 (PLS=0) before ringing an endpoint doorbell.
static uint32_t pipaUsbResumePortIfU3(volatile uint32_t *portscReg, uint32_t slot, uint32_t p0) {
    // Only act on an enabled connected port in U3 (PLS=3).
    if ((p0 & 0x3u) != 0x3u || ((p0 >> 5) & 0xfu) != 3u) return p0;
    // Mask RW1C bits [23:17], PLS [8:5], AND PED (bit 1, RW1CS - writing 1 to PED disables the port!).
    uint32_t base = p0 & ~0x00fe01e2u;  // preserve PP/WCE/WDE/WOE
    *portscReg = base | 0x000101e0u;     // LWS=1, PLS=15 (Resume)
    __asm__ volatile("dsb sy" ::: "memory");
    IODelay(20000);                      // USB 2.0 20 ms resume signaling
    uint32_t mid = *portscReg;
    *portscReg = (mid & ~0x00fe01e2u) | 0x00010000u;  // LWS=1, PLS=0 (U0)
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t after = mid;
    for (unsigned i = 0; i < 20u; ++i) {
        after = *portscReg;
        if (((after >> 5) & 0xfu) == 0u) break;
        IODelay(1000);
    }
    if (ml_get_interrupts_enabled()) {
        IOLog("PipaUsbHost: U3 resume before db slot=%u: p0 %08x -> %08x\n", slot, p0, after);
    }
    return after;
}

// Resume a USB3 SuperSpeed root port stuck in U3 (PLS=3) back to U0 (PLS=0) before ringing an endpoint doorbell.
// Per xHCI 1.2 §4.15.1.2, SuperSpeed ports transition U3 -> U0 directly via LWS=1, PLS=0 (no 20 ms USB2 PLS=15 signaling).
static uint32_t pipaUsbResumePort3IfU3(volatile uint32_t *portscReg, uint32_t slot, uint32_t p1) {
    if ((p1 & 0x3u) != 0x3u || ((p1 >> 5) & 0xfu) != 3u) return p1;
    *portscReg = usbh_xhci_portsc_usb3_u3_resume(p1);
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t after = p1;
    for (unsigned i = 0; i < 50u; ++i) {
        after = *portscReg;
        if (((after >> 5) & 0xfu) == 0u) break;
        IODelay(1000);
    }
    if (ml_get_interrupts_enabled()) {
        IOLog("PipaUsbHost: U3 resume before db slot=%u: p1 %08x -> %08x\n", slot, p1, after);
    }
    return after;
}

// pipa DRAM window (README verified params): base 0x80000000, span 0x980000000.
static bool pipaUsbPhysInDram(uint64_t pa, uint64_t len) {
    const uint64_t kLo = 0x80000000ULL;
    const uint64_t kHi = kLo + 0x980000000ULL;
    return pa >= kLo && pa < kHi && len <= (kHi - pa);
}

// Clean (dc cvac, CPU->device) or clean+invalidate (dc civac, push dirty WB lines before device->CPU read)
// a physical DRAM range via the WB direct map. Never uses dc ivac, which can discard dirty WB writes.
static void pipaUsbCachePhys(uint64_t phys, size_t len, bool cleanOnly) {
    if (!phys || !len || !pipaUsbPhysInDram(phys, len)) return;
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr) :: "memory");
    size_t line = 4u << ((ctr >> 16) & 15u);
    if (!line) line = 64u;
    uint64_t cur = phys & ~(static_cast<uint64_t>(line) - 1ULL);
    uint64_t end = (phys + len + line - 1ULL) & ~(static_cast<uint64_t>(line) - 1ULL);
    while (cur < end) {
        uint64_t page = cur & ~0xfffULL;
        uint64_t pageEnd = page + 0x1000ULL;
        uint64_t chunkEnd = (end < pageEnd) ? end : pageEnd;
        uintptr_t pageVa = phystokv(page);
        if (pageVa) {
            for (uint64_t off = cur - page; off < chunkEnd - page; off += line) {
                uint64_t a = pageVa + off;
                if (cleanOnly) {
                    __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
                } else {
                    __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
                }
            }
        }
        cur = chunkEnd;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

struct PipaUsbInBuf {
    uint64_t phys;
    uint32_t len;
};
static constexpr unsigned kPipaUsbInBufSlots = 16u;
static PipaUsbInBuf gPipaUsbInBufs[kPipaUsbInBufSlots] = {};
static volatile uint32_t gPipaUsbInBufHead = 0;

static void pipaUsbRecordInBuf(uint64_t phys, uint32_t len) {
    if (!phys || !len) return;
    uint32_t idx = __atomic_fetch_add(&gPipaUsbInBufHead, 1u, __ATOMIC_RELAXED) & (kPipaUsbInBufSlots - 1u);
    __atomic_store_n(&gPipaUsbInBufs[idx].len, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gPipaUsbInBufs[idx].phys, phys, __ATOMIC_RELAXED);
    __atomic_store_n(&gPipaUsbInBufs[idx].len, len, __ATOMIC_RELEASE);
}

static void pipaUsbInvalidatePendingInBufs() {
    for (unsigned i = 0; i < kPipaUsbInBufSlots; ++i) {
        uint32_t len = __atomic_load_n(&gPipaUsbInBufs[i].len, __ATOMIC_ACQUIRE);
        if (!len) continue;
        uint64_t phys = __atomic_load_n(&gPipaUsbInBufs[i].phys, __ATOMIC_RELAXED);
        if (phys && pipaUsbPhysInDram(phys, len)) {
            pipaUsbCachePhys(phys, len, false);  // dc civac: defeats A77 speculative prefetch without discarding dirty writes
        }
        __atomic_store_n(&gPipaUsbInBufs[i].len, 0u, __ATOMIC_RELEASE);
    }
}

static uint32_t pipaUsbFlushEpRingTrbs(uint32_t slot, uint32_t dci, uint64_t ringPhys) {
    uint64_t segs[2] = { ringPhys & ~0xfffULL, 0ULL };
    unsigned segCount = 1u;
    unsigned trbFlushed = 0u;
    uint32_t totalBytes = 0u;
    for (unsigned s = 0; s < segCount; ++s) {
        uint64_t seg = segs[s];
        if (!seg || !pipaUsbPhysInDram(seg, 0x1000u)) continue;
        pipaUsbCachePhys(seg, 0x1000u, true);
        uintptr_t sva = phystokv(seg);
        if (!sva) continue;
        for (unsigned idx = 0; idx < 256u; ++idx) {
            const volatile uint32_t *tw = reinterpret_cast<const volatile uint32_t *>(sva + idx * 16u);
            uint32_t trbLen = 0u;
            int isIn = 0;
            int op = usbh_xhci_trb_cache_op(dci, tw[2], tw[3], &trbLen, &isIn);
            if (op == 0) continue;
            uint64_t ptr = static_cast<uint64_t>(tw[0]) | (static_cast<uint64_t>(tw[1]) << 32);
            if (op == 2) {
                uint64_t nextSeg = ptr & ~0xfffULL;
                if (segCount < 2u && nextSeg && nextSeg != segs[0] && pipaUsbPhysInDram(nextSeg, 0x1000u)) {
                    segs[segCount++] = nextSeg;
                }
                continue;
            }
            if (ptr && pipaUsbPhysInDram(ptr, trbLen)) {
                pipaUsbCachePhys(ptr, trbLen, !isIn);
                if (isIn) {
                    pipaUsbRecordInBuf(ptr, trbLen);
                }
                ++trbFlushed;
                totalBytes += trbLen;
            }
        }
    }
    static uint32_t sBulkDbLogs = 0;
    if (dci >= 2u && trbFlushed > 0u && sBulkDbLogs < 8u && ml_get_interrupts_enabled()) {
        ++sBulkDbLogs;
        IOLog("PipaUsbHost: ep db slot=%u dci=%u (%s) trbs=%u bytes=%u\n",
              slot, dci, (dci & 1u) ? "IN" : "OUT", trbFlushed, totalBytes);
    }
    return trbFlushed;
}

// Read a 64-bit xHCI operational register via our own mapped xHCI window.
static uint64_t pipaUsbXhciOpRead64(uint32_t opOff, uint32_t regOff) {
    uintptr_t xc = gCtx.wins[USBH_WIN_XHCI].va;
    if (!xc) return 0;
    volatile uint32_t *op32 = reinterpret_cast<volatile uint32_t *>(xc + opOff);
    uint32_t lo = op32[regOff / 4u];
    uint32_t hi = op32[regOff / 4u + 1u];
    return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
}

static void pipaUsbFlushDoorbell(uint32_t slot, uint32_t value) {
    uintptr_t xc = gCtx.wins[USBH_WIN_XHCI].va;
    if (!xc) return;
    uint32_t capLen = *reinterpret_cast<volatile uint32_t *>(xc) & 0xffu;
    if (capLen < 0x20u) return;
    volatile uint32_t *portsc0Reg = reinterpret_cast<volatile uint32_t *>(xc + capLen + 0x400u);
    uint32_t p0 = *portsc0Reg;
    uint64_t dcbaa = pipaUsbXhciOpRead64(capLen, 0x30u) & ~0xfffULL;  // DCBAAP
    if (slot == 0u) {
        // CRCR reads back 0 on bits [63:6] per xHCI 5.4.5; use the cached CRCR from regWrite64(off=0x18).
        uint64_t ring = gPipaUsbLastCrcr & 0xffffffffffffffc0ULL;
        pipaUsbCachePhys(ring, 0x8000u, true);
        pipaUsbCachePhys(dcbaa, 0x1000u, true);
        if (pipaUsbPhysInDram(ring, 0x400u)) {
            uintptr_t rva = phystokv(ring);
            if (rva) {
                for (unsigned idx = 0; idx < 32u; ++idx) {
                    const volatile uint32_t *tw = reinterpret_cast<const volatile uint32_t *>(rva + idx * 16u);
                    uint32_t c3 = tw[3];
                    uint32_t ctype = (c3 >> 10) & 0x3fu;
                    if (!ctype) continue;
                    uint64_t ptr = static_cast<uint64_t>(tw[0]) | (static_cast<uint64_t>(tw[1]) << 32);
                    // Log ConfigureEndpoint (12) and EvaluateContext (13) commands (first 8).
                    static uint32_t sCmdCtxLogs = 0;
                    if ((ctype == 12u || ctype == 13u) && sCmdCtxLogs < 8u && ml_get_interrupts_enabled()) {
                        ++sCmdCtxLogs;
                        IOLog("PipaUsbHost: cmd trb idx=%u type=%u slot_id=%u param=%016llx\n",
                              idx, ctype, (c3 >> 24) & 0xffu, static_cast<unsigned long long>(ptr));
                    }
                    // Clean referenced Input Context / TR Dequeue buffers when present.
                    if (ptr && pipaUsbPhysInDram(ptr & ~0xfffULL, 0x1000u)) {
                        pipaUsbCachePhys(ptr & ~0xfffULL, 0x1000u, true);
                    }
                }
            }
        }
        return;
    }
    p0 = pipaUsbResumePortIfU3(portsc0Reg, slot, p0);
    uint32_t maxPorts = (*reinterpret_cast<volatile uint32_t *>(xc + 0x04u) >> 24) & 0xffu;
    if (maxPorts > 1u) {
        volatile uint32_t *portsc1Reg = reinterpret_cast<volatile uint32_t *>(xc + capLen + 0x410u);
        uint32_t p1 = *portsc1Reg;
        (void)pipaUsbResumePort3IfU3(portsc1Reg, slot, p1);
    }
    if (!pipaUsbPhysInDram(dcbaa, 0x1000u)) return;
    pipaUsbCachePhys(dcbaa, 0x1000u, false);
    uintptr_t dcbaaVa = phystokv(dcbaa);
    if (!dcbaaVa) return;
    uint64_t slotOff = static_cast<uint64_t>(slot) * 8u;
    if (slotOff >= 0x1000u) return;
    uint64_t devCtx = *reinterpret_cast<volatile uint64_t *>(dcbaaVa + slotOff);
    if (!devCtx || !pipaUsbPhysInDram(devCtx, 0x1000u)) return;
    uint32_t hcc = *reinterpret_cast<volatile uint32_t *>(xc + 0x10u);
    uint32_t ctxSize = ((hcc >> 2) & 1u) ? 64u : 32u;
    uint32_t dci = value & 0xffu;
    if (dci == 0u || dci > 31u) dci = 1u;
    uint64_t epCtxOff = static_cast<uint64_t>(dci) * static_cast<uint64_t>(ctxSize);
    uintptr_t ctxVa = phystokv(devCtx & ~0xfffULL);
    if (!ctxVa) return;
    pipaUsbCachePhys(devCtx & ~0xfffULL, 0x1000u, false);
    const volatile uint32_t *epW = reinterpret_cast<const volatile uint32_t *>(
        ctxVa + (devCtx & 0xfffULL) + epCtxOff);
    uint64_t dq = static_cast<uint64_t>(epW[2]) | (static_cast<uint64_t>(epW[3]) << 32);
    uint64_t ring = dq & 0xfffffffffffffff0ULL;
    uint32_t trbFlushed = 0u;
    if (ring && pipaUsbPhysInDram(ring & ~0xfffULL, 0x1000u)) {
        pipaUsbCachePhys(ring & ~0xfffULL, 0x9000u, true);
        trbFlushed = pipaUsbFlushEpRingTrbs(slot, dci, ring);
    }
    if (slot >= 1u && ml_get_interrupts_enabled()) {
        if (dci >= 2u) {
            static uint32_t sEpDbLogs = 0;
            if (sEpDbLogs < 16u) {
                ++sEpDbLogs;
                IOLog("PipaUsbHost: ep db slot=%u dci=%u ep0=%08x ep1=%08x dq=%016llx trb=%u\n",
                      slot, dci, epW[0], epW[1], static_cast<unsigned long long>(dq), trbFlushed);
            }
        } else if (dci == 1u) {
            static uint32_t sEp0Calls = 0;
            ++sEp0Calls;
            if (sEp0Calls >= 13u && sEp0Calls <= 24u) {
                uint32_t p1 = (maxPorts > 1u) ? *reinterpret_cast<volatile uint32_t *>(xc + capLen + 0x410u) : 0u;
                IOLog("PipaUsbHost: ep0_post #%u slot=%u ep0=%08x dq=%016llx p1=%08x\n",
                      sEp0Calls, slot, epW[0], static_cast<unsigned long long>(dq), p1);
            }
        }
    }
    pipaUsbCachePhys(devCtx & ~0xfffULL, 0x1000u, true);
    pipaUsbCachePhys(dcbaa, 0x1000u, true);
}

// Subclass of macOS 27.3 AppleUSBXHCI (ABI generated statically from kernelcache.decompressed).
// Implements SM8250 DWC3 quirks:
//   1. Non-coherent DMA: mark controller rings/DCBAA/contexts ([0x5ac]/[0x5b0]) Normal-NC via
//      kIOMapWriteCombineCache (0x400 -> MAIR_WRITECOMB 0x44, matching SMMU MAIR0=0x44; avoids
//      kIOMapRealTimeCache 0x700 Device-GRE dc-zva alignment abort in bzero() on !HAS_UCNORMAL_MEM),
//      force kNonCoherent (2) via "dma-noncoherent" (XNU IODMACommand) & getDMACommand() for caller WB buffers,
//      and issue dsb sy around 32-bit MMIO writes.
//   2. defaultPowerState() = 3 (kPowerStateOn) so idle root ports do not halt the controller without IOPort.
//   3. regRead64 / regWrite64 write-64-hi-lo quirk (two 32-bit accesses, high word written first).
class PipaUsbXhci : public AppleUSBXHCI {
    OSDeclareDefaultStructors(PipaUsbXhci)
public:
    bool start(IOService *provider) override {
        uint8_t *raw = reinterpret_cast<uint8_t *>(this);
        uint32_t *ctrlOpts = reinterpret_cast<uint32_t *>(raw + 0x5ac);
        uint32_t *bufOpts = reinterpret_cast<uint32_t *>(raw + 0x5b0);
        uint32_t oldCtrl = *ctrlOpts, oldBuf = *bufOpts;
        *ctrlOpts = static_cast<uint32_t>(kIODirectionInOut) | kIOMapWriteCombineCache;
        *bufOpts = kIOMapWriteCombineCache;
        setProperty("dma-noncoherent", kOSBooleanTrue);
        setProperty("UsbHostControllerUSB2LPMPolicy", kOSBooleanFalse);
        setProperty("UsbHostControllerUSB3LPMPolicy", kOSBooleanFalse);
        IOLog("PipaUsbHost: PipaUsbXhci::start dmaOpts [0x5ac]=%03x->%03x [0x5b0]=%03x->%03x\n",
              oldCtrl, *ctrlOpts, oldBuf, *bufOpts);
        return AppleUSBXHCI::start(provider);
    }
    void registerService(IOOptionBits options = 0) override {
        AppleUSBXHCI::registerService(options);
    }
    IOReturn registerPowerDriver(IOService *controllingDriver, IOPMPowerState *powerStates, unsigned long numberOfStates) override {
        return AppleUSBXHCI::registerPowerDriver(controllingDriver, powerStates, numberOfStates);
    }
    UInt32 defaultPowerState() const override { return 3u; }
    IODMACommand *getDMACommand(UInt32 options = 0, UInt32 alignment = 0) override {
        IODMACommand *cmd = AppleUSBXHCI::getDMACommand(options, alignment);
        if (cmd) {
            reinterpret_cast<PipaDmaCommandAccess *>(cmd)->forceNonCoherent();
        }
        return cmd;
    }
    unsigned long maxCapabilityForDomainState(IOPMPowerFlags domainState) override {
        return AppleUSBXHCI::maxCapabilityForDomainState(domainState);
    }
    unsigned long initialPowerStateForDomainState(IOPMPowerFlags domainState) override {
        return AppleUSBXHCI::initialPowerStateForDomainState(domainState);
    }
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override {
        return AppleUSBXHCI::setPowerState(powerStateOrdinal, whatDevice);
    }
    uint64_t regRead64(uint64_t base, uint32_t offset) override {
        volatile uint32_t *at = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(base) + offset);
        uint64_t lo = at[0];
        return lo | (static_cast<uint64_t>(at[1]) << 32);
    }
    void regWrite32(uint64_t base, uint32_t offset, uint32_t value) override {
        // AppleUSBXHCI::ringDoorbell calls regWrite32(this+0x668 /* doorbell base VA */,
        // slot*4, value) after a `dmb ish`. Detect that exact
        // convention and clean the target ring/contexts to DRAM before the doorbell write
        // so the non-snooping DWC3 DMA master fetches fresh TRBs (see helpers above).
        uint64_t dbBase = *reinterpret_cast<uint64_t *>(reinterpret_cast<uint8_t *>(this) + 0x668);
        bool isDoorbell = (dbBase != 0 && base == dbBase && (offset & 3u) == 0u &&
                           (offset / 4u) <= 255u);
        if (isDoorbell) {
            pipaUsbFlushDoorbell(offset / 4u, value);
        }
        dsbBarrier();
        *reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(base) + offset) = value;
        dsbBarrier();
    }
    void regWrite64(uint64_t base, uint32_t offset, uint64_t value) override {
        if (offset == 0x018u) {
            gPipaUsbLastCrcr = value;
        }
        dsbBarrier();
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
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
PipaUsbXhci *gHostXhci = nullptr;
#endif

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
    kern_return_t scsiKr = OSKextLoadKextWithIdentifier("com.apple.iokit.IOSCSIArchitectureModelFamily");
    kern_return_t sbcKr = OSKextLoadKextWithIdentifier("com.apple.iokit.IOSCSIBlockCommandsDevice");
    kern_return_t msdKr = OSKextLoadKextWithIdentifier("com.apple.iokit.IOUSBMassStorageDriver");
    (void)OSKextLoadKextWithIdentifier("com.apple.driver.usb.AppleUSBHostCompositeDevice");
    (void)OSKextLoadKextWithIdentifier("com.apple.filesystems.msdosfs");
    (void)OSKextLoadKextWithIdentifier("com.apple.filesystems.exfat");
    IOLog("PipaUsbHost: IOUSBHostFamily=0x%x AppleUSBXHCI=0x%x SCSI=0x%x SBC=0x%x MassStorage=0x%x\n",
          static_cast<unsigned>(kr), static_cast<unsigned>(xhciKr),
          static_cast<unsigned>(scsiKr), static_cast<unsigned>(sbcKr), static_cast<unsigned>(msdKr));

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
        nub->setProperty("dma-noncoherent", kOSBooleanTrue);
        nub->setProperty("kUSBMuxEnabled", kOSBooleanFalse);
        nub->setProperty("kUSBCurrentAvailable", 2100u, 32);
        nub->setProperty("kUSBCurrentExtra", 2200u, 32);
        nub->setProperty("kUSBCurrentExtraInSleep", 2200ULL, 32);
        nub->setProperty("kUSBMaxPortCurrentInSleep", 2100ULL, 32);
        nub->setProperty("kUSBWakePowerSupply", 5100ULL, 32);
        nub->setProperty("kUSBWakePortCurrentLimit", 2100ULL, 32);
        nub->setProperty("kUSBSleepPowerSupply", 5100ULL, 32);
        nub->setProperty("kUSBSleepPortCurrentLimit", 2100ULL, 32);
        nub->setProperty("port-count", 2u, 32);
        nub->setProperty("u1-init-disable", kOSBooleanTrue);
        nub->setProperty("u2-init-disable", kOSBooleanTrue);
        if (OSDictionary *ports = OSDictionary::withCapacity(2)) {
            auto addPort = [&](const char *key, uint32_t num, uint32_t connector) {
                OSDictionary *p = OSDictionary::withCapacity(4);
                OSNumber *nPort = OSNumber::withNumber(num, 32);
                OSNumber *nConn = OSNumber::withNumber(connector, 32);
                if (p && nPort && nConn) {
                    p->setObject("port", nPort);
                    p->setObject("port-number", nPort);
                    p->setObject("port-type", nConn);
                    p->setObject("UsbConnector", nConn);
                    ports->setObject(key, p);
                }
                if (p) p->release();
                if (nPort) nPort->release();
                if (nConn) nConn->release();
            };
            addPort("HS01", 1u, 9u);  // Type-C USB 2.0
            addPort("SS01", 2u, 9u);  // Type-C USB 3.0
            nub->setProperty("ports", ports);
            ports->release();
        }
        IOService *platform = IOService::getPlatform();
        if (platform && nub->attach(platform)) {
            if (!nub->start(platform)) {
                IOLog("PipaUsbHost: PipaUsbHostNub::start failed\n");
                nub->detach(platform);
            } else {
                nub->registerService(kIOServiceSynchronous);
                ok = true;
                if (gCtx.wins[USBH_WIN_XHCI].va) {
                    volatile uint32_t *xhciBase = reinterpret_cast<volatile uint32_t *>(gCtx.wins[USBH_WIN_XHCI].va);
                    const uint32_t capLen = xhciBase[0] & 0xffu;
                    const uint32_t rtOff = xhciBase[0x18u / 4u] & ~0x1fu;
                    const volatile uint32_t *opRegs = (capLen >= 0x20u && capLen < USBH_XHCI_WINDOW_SIZE - 0x420u)
                                                          ? (xhciBase + capLen / 4u)
                                                          : nullptr;
                    const volatile uint32_t *rtRegs = (rtOff >= 0x20u && rtOff <= USBH_XHCI_WINDOW_SIZE - 0x20u * (kPipaXhciIrCount + 1u))
                                                          ? (xhciBase + rtOff / 4u)
                                                          : nullptr;
                    volatile uint32_t *gicDist = reinterpret_cast<volatile uint32_t *>(gCtx.gicDist.va);
                    PipaUsbHostNub::route(nub, rtRegs, opRegs, gicDist);
                    IOLog("PipaUsbHost: routed 3-IR nub (cap=0x%x rt=0x%x gicd=%s)\n",
                          capLen, rtOff, gicDist ? "mapped" : "unmapped");
                }
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
                PipaUsbXhci *xhci = OSTypeAlloc(PipaUsbXhci);
                if (xhci && xhci->init() && xhci->attach(nub)) {
                    if (!xhci->start(nub)) {
                        IOLog("PipaUsbHost: PipaUsbXhci::start failed\n");
                        xhci->detach(nub);
                        ok = false;
                    } else {
                        xhci->retain();
                        gHostXhci = xhci;
                        IOLog("PipaUsbHost: PipaUsbXhci started on usb-host0 (pm=%lu svc=%d pwr=%d)\n",
                              static_cast<unsigned long>(xhci->getPowerState()),
                              xhci->inPlane(gIOServicePlane) ? 1 : 0,
                              xhci->inPlane(gIOPowerPlane) ? 1 : 0);
                        if (!gSecondaryWorkerStarted) {
                            thread_t irqThr = nullptr;
                            if (kernel_thread_start(secondaryIrqWorker, nullptr, &irqThr) == KERN_SUCCESS) {
                                thread_deallocate(irqThr);
                                gSecondaryWorkerStarted = true;
                                IOLog("PipaUsbHost: secondaryIrqWorker started (3-IR GICD kick)\n");
                            }
                        }
                    }
                }
                OSSafeReleaseNULL(xhci);
#else
                IOLog("PipaUsbHost: usb-host0 nub published (MMIO 0x%llx+0x%llx, INTID %u; AppleUSBXHCI ABI bridge ready)\n",
                      USBH_XHCI_WINDOW_BASE, USBH_XHCI_WINDOW_SIZE, USBH_IRQ_DWC3_INTID);
#endif
            }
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
        if (!mapRegion(0x17a00000ULL, 0x10000ULL, gCtx.gicDist)) {
            IOLog("PipaUsbHost: warning: failed to map GICD (3-IR software kick disabled)\n");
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

    // Ensure TLMM GPIO74 (vbus-disable-gpio) is in default usb_vbus_suspend (output-low) and PM8150B Type-C
    // is in DRP Try.SNK (not SNK-only/disabled left over from fastboot) before evaluating OTG VBUS.
    if (gCtx.stageReq >= 4u) {
        initVbusDisableGpio();
        if (gCtx.spmi.ready) {
            int drpChanged = 0;
            uint8_t oldMode = 0, newMode = 0;
            int drc = usbh_ensure_typec_drp(&io, &drpChanged, &oldMode, &newMode);
            if (drpChanged || drc != 0) {
                IOLog("PipaUsbHost: Type-C DRP mode_cfg %02x->%02x (rc=%d)\n", oldMode, newMode, drc);
                if (drpChanged && drc == 0) {
                    (void)usbh_stage1_snapshot(&io, &gCtx.result.snap);
                }
            }
        }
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
    if (gCtx.result.superspeed_ready) {
        gCtx.lastQmpOrient = gCtx.result.snap.typec.attached ? static_cast<int>(gCtx.result.snap.typec.orientation) : -1;
    }
    uint8_t initOtgIcl = 0;
    if (gCtx.spmi.ready) (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_ICL_CFG, &initOtgIcl);
    if (gCtx.stageReq >= 4u) {
        const struct usbh_dwc3_regs &pre = gCtx.result.dwc3_pre;
        const struct usbh_dwc3_regs &post = gCtx.result.dwc3_post;
        IOLog("PipaUsbHost: dwc3 pre  gsbus0=%08x guctl=%08x gfladj=%08x u2phy=%08x gctl=%08x hwp3=%08x\n",
              pre.gsbuscfg0, pre.guctl, pre.gfladj, pre.gusb2phycfg0, pre.gctl, gCtx.result.ghwparams3);
        IOLog("PipaUsbHost: dwc3 post gsbus0=%08x gsbus1=%08x grx=%08x guctl=%08x guctl1=%08x gfladj=%08x u2phy=%08x u3pipe=%08x\n",
              post.gsbuscfg0, post.gsbuscfg1, post.grxthrcfg, post.guctl, post.guctl1, post.gfladj,
              post.gusb2phycfg0, post.gusb3pipectl0);
    }
    IOLog("PipaUsbHost: typec cc=%02x src=%02x snk=%02x usbin=%02x otg=%02x cfg=%02x icl=%02x mode=%02x role=%d\n",
          gCtx.result.snap.typec.misc_sts, gCtx.result.snap.typec.src_sts, gCtx.result.snap.typec.snk_sts,
          gCtx.result.snap.typec.usbin_sts, gCtx.result.snap.typec.otg_cmd, gCtx.result.snap.typec.otg_cfg,
          initOtgIcl, gCtx.result.snap.typec.mode_cfg, static_cast<int>(gCtx.result.snap.typec.role));

#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
    static IOLock *gHidIfLock = nullptr;
    static IOService *gHidIfQueue[16] = {};
    static unsigned gHidIfCount = 0u;
#endif
    if (gCtx.stageReq >= 5u) {
        if (!publishXhciHostNub()) {
            gCtx.result.error = -501;
            updateStatusRow(0, 0, 0);
            return;
        }
        // Without SEP, ACMTRM leaves HIDRM_PolicyEnabled=0 and LOCKED(1), so IOHIDEventService marks
        // external HID devices (USB mice/keyboards) HIDRMDeviceState="Unknown" and drops their events.
        // Supply port-type / port-number / bus-current allocation on root ports so AppleUSB30XHCIPort
        // does not cap USB 3.0 flash drives/hubs at low current due to missing ADT port metadata.
        static IONotifier *gPort20Notifier = nullptr;
        static IONotifier *gPort30Notifier = nullptr;
        auto attachPortProps = [](IONotifier *&slot, const char *clsName, uint32_t portNum,
                                  uint32_t portType, uint32_t busMa) {
            if (slot) return;
            OSDictionary *pm = IOService::serviceMatching(clsName);
            if (!pm) return;
            struct PortCfg { uint32_t num, type, ma; };
            static PortCfg cfgs[2];
            unsigned idx = (portNum == 1u) ? 0u : 1u;
            cfgs[idx] = {portNum, portType, busMa};
            slot = IOService::addMatchingNotification(
                gIOPublishNotification, pm,
                [](void *, void *refCon, IOService *svc, IONotifier *) -> bool {
                    auto *cfg = static_cast<const PortCfg *>(refCon);
                    if (!svc || !cfg) return true;
                    if (!svc->getProperty("port-number")) svc->setProperty("port-number", cfg->num, 32);
                    if (!svc->getProperty("port-type")) svc->setProperty("port-type", cfg->type, 32);
                    svc->setProperty("kUSBCurrentAvailable", cfg->ma, 32);
                    return true;
                },
                nullptr, &cfgs[idx], 0);
            OSSafeReleaseNULL(pm);
        };
        attachPortProps(gPort20Notifier, "AppleUSB20XHCIPort", 1u, 9u, 500u);   // Type-C USB 2.0 (500 mA)
        attachPortProps(gPort30Notifier, "AppleUSB30XHCIPort", 2u, 9u, 900u);   // Type-C USB 3.0 (900 mA)

        static IONotifier *gHidrmNotifier = nullptr;
        if (!gHidrmNotifier) {
            OSDictionary *hidMatch = IOService::serviceMatching("IOHIDEventService");
            if (hidMatch) {
                gHidrmNotifier = IOService::addMatchingNotification(
                    gIOMatchedNotification, hidMatch,
                    [](void *target, void *refCon, IOService *svc, IONotifier *notifier) -> bool {
                        (void)target; (void)refCon; (void)notifier;
                        if (!svc) return true;
                        OSString *st = OSDynamicCast(OSString, svc->getProperty("HIDRMDeviceState"));
                        if (st && !st->isEqualTo("Allowed")) {
                            svc->setProperty("HIDRMDeviceState", "Allowed");
                            if (IORegistryEntry *prov = svc->getProvider()) {
                                if (OSDynamicCast(OSString, prov->getProperty("HIDRMDeviceState"))) {
                                    prov->setProperty("HIDRMDeviceState", "Allowed");
                                }
                            }
                            IOLog("PipaUsbHost: HIDRMDeviceState %s -> Allowed on %s:0x%llx\n",
                                  st->getCStringNoCopy(), svc->getName(),
                                  static_cast<unsigned long long>(svc->getRegistryEntryID()));
                        }
                        return true;
                    },
                    nullptr, nullptr, 0);
                OSSafeReleaseNULL(hidMatch);
            }
        }
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
        // Ensure Apple's native in-kernel IOUSBHostHIDDevice attaches to every USB HID
        // interface (bInterfaceClass == 3), avoiding DriverKit AppleUserUSBHostHIDDevice.
        static IONotifier *gHidIfNotifier = nullptr;
        if (!gHidIfNotifier) {
            (void)OSKextLoadKextWithIdentifier("com.apple.driver.usb.IOUSBHostHIDDevice");
            gHidIfLock = IOLockAlloc();
            if (OSDictionary *m = IOService::serviceMatching("IOUSBHostInterface")) {
                gHidIfNotifier = IOService::addMatchingNotification(
                    gIOPublishNotification, m,
                    [](void *, void *, IOService *svc, IONotifier *) -> bool {
                        if (!svc || !gHidIfLock) return true;
                        OSNumber *cls = OSDynamicCast(OSNumber, svc->getProperty("bInterfaceClass"));
                        if (!cls || cls->unsigned32BitValue() != 3u) return true;
                        if (svc->getProperty("PipaHidQueued")) return true;
                        svc->setProperty("PipaHidQueued", kOSBooleanTrue);
                        IOLockLock(gHidIfLock);
                        if (gHidIfCount < 16u) {
                            svc->retain();
                            gHidIfQueue[gHidIfCount++] = svc;
                        }
                        IOLockUnlock(gHidIfLock);
                        return true;
                    },
                    nullptr, nullptr, 0);
                OSSafeReleaseNULL(m);
            }
        }
#endif
        gCtx.result.stage_done = 5u;
    }

    // Periodic root-port, Type-C OTG VBUS hotplug, & IOUSBHostDevice telemetry loop:
    int otgActive = -1;  // force reconciliation against actual hardware CMD_OTG + OTG_CFG
    int lastOtgErr = 0;
    unsigned otgDetachStreak = 0u;
    static constexpr unsigned kOtgDetachGlitchPolls = 3u;
    uint32_t lastLogPm = 0xffffffffu, lastLogCmd = 0xffffffffu, lastLogSts = 0xffffffffu;
    uint32_t lastLogP0 = 0xffffffffu, lastLogP1 = 0xffffffffu, lastLogDevs = 0xffffffffu;
    int lastLogPwr = -1;
    bool smmuFaultLogged = false;
    for (;;) {
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
        {
            static uint32_t gPrunedTicks = 0u;
            ++gPrunedTicks;
            if (gIOCatalogue && gPrunedTicks < 240u) {
                auto pruneKey = [](const char *key, const char *val) {
                    if (OSDictionary *d = OSDictionary::withCapacity(1)) {
                        if (OSString *s = OSString::withCString(val)) {
                            d->setObject(key, s);
                            s->release();
                            gIOCatalogue->removeDrivers(d, false);
                        }
                        d->release();
                    }
                };
                pruneKey("IOUserClass", "AppleUserUSBHostHIDDevice");
                pruneKey("IOClass", "IOUSBHostHIDDevice");
            }
            if (gHidIfLock) {
                for (;;) {
                    IOService *svc = nullptr;
                    IOLockLock(gHidIfLock);
                    if (gHidIfCount > 0u) {
                        svc = gHidIfQueue[0];
                        for (unsigned i = 1u; i < gHidIfCount; ++i) gHidIfQueue[i - 1u] = gHidIfQueue[i];
                        --gHidIfCount;
                    }
                    IOLockUnlock(gHidIfLock);
                    if (!svc) break;
                    if (!svc->isInactive()) {
                        auto uprop = [&](const char *k) -> unsigned {
                            OSNumber *n = OSDynamicCast(OSNumber, svc->getProperty(k));
                            return n ? n->unsigned32BitValue() : 0xffu;
                        };
                        IORegistryEntry *child = svc->getChildEntry(gIOServicePlane);
                        bool hasChild = (child != nullptr);
                        const char *childCls = child && child->getMetaClass()
                            ? child->getMetaClass()->getClassName()
                            : "-";
                        int started = -1;
                        if (!hasChild) {
                            OSObject *obj = OSMetaClass::allocClassWithName("IOUSBHostHIDDevice");
                            IOService *hid = OSDynamicCast(IOService, obj);
                            if (hid && hid->init(nullptr) && hid->attach(svc)) {
                                if (hid->start(svc)) {
                                    hid->registerService();
                                    started = 1;
                                } else {
                                    hid->detach(svc);
                                    started = 0;
                                }
                            }
                            OSSafeReleaseNULL(obj);
                        }
                        IOLog("PipaUsbHost: hid if=%u c=%u s=%u p=%u ch=%d(%s) st=%d\n",
                              uprop("bInterfaceNumber"), uprop("bInterfaceClass"),
                              uprop("bInterfaceSubClass"), uprop("bInterfaceProtocol"),
                              hasChild ? 1 : 0, childCls, started);
                    }
                    svc->release();
                }
            }
        }
#endif
        if (gCtx.stageReq >= 4u && gCtx.spmi.ready && gCtx.vbusPolicy != 0) {
            uint8_t misc = 0, src = 0, snk = 0, otg = 0, usbin = 0, otgCfg = 0, modeCfg = 0;
            if (!cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MISC_STATUS, &misc)) {
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SRC_STATUS, &src);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SNK_STATUS, &snk);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &otg);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_USBIN, USBH_SMB_USBIN_RT_STS, &usbin);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, &otgCfg);
                (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MODE_CFG, &modeCfg);
                if (usbh_typec_needs_drp_fix(modeCfg)) {
                    int drpChanged = 0;
                    uint8_t oldMode = modeCfg, newMode = modeCfg;
                    int drc = usbh_ensure_typec_drp(&io, &drpChanged, &oldMode, &newMode);
                    IOLog("PipaUsbHost: restored Type-C DRP mode_cfg %02x->%02x (rc=%d)\n", oldMode, newMode, drc);
                    modeCfg = newMode;
                }
                struct usbh_typec_state tc = usbh_decode_typec(misc, src, snk, otg, usbin);
                tc.otg_cfg = otgCfg;
                tc.mode_cfg = modeCfg;
                gCtx.result.snap.typec = tc;
                if (!tc.attached && otgActive != 1) {
                    gCtx.lastQmpOrient = -1;
                }
                if (gCtx.enableSs && tc.attached && tc.role == USBH_ROLE_HOST &&
                    static_cast<int>(tc.orientation) != gCtx.lastQmpOrient &&
                    gCtx.wins[USBH_WIN_QMPPHY].va && gCtx.wins[USBH_WIN_DWC3_GLOBALS].va) {
                    int qrc = usbh_reinit_qmp_orientation(&io, tc.orientation);
                    gCtx.lastQmpOrient = static_cast<int>(tc.orientation);
                    if (qrc == 0) gCtx.result.superspeed_ready = 1;
                    // Clear stale RW1C bits (CEC/PLC/CSC) on PORTSC[1] before VBUS turns on so xHCI 1.2 §4.19.2
                    // is armed to generate a fresh Port Status Change Event when the SuperSpeed link trains.
                    if (gCtx.result.stage_done >= 4u && gCtx.wins[USBH_WIN_XHCI].va &&
                        gCtx.result.xhci_caps.cap_length >= 0x20u && gCtx.result.xhci_caps.max_ports > 1u) {
                        uint32_t p1Off = gCtx.result.xhci_caps.cap_length + USBH_XHCI_OP_PORTSC_BASE + USBH_XHCI_OP_PORTSC_STRIDE;
                        uint32_t p1 = 0;
                        if (cbRead32(&gCtx, USBH_WIN_XHCI, p1Off, &p1) == 0 && (p1 & USBH_XHCI_PORTSC_W1C_MASK)) {
                            (void)cbWrite32(&gCtx, USBH_WIN_XHCI, p1Off,
                                            usbh_xhci_portsc_clear_w1c(p1, p1 & USBH_XHCI_PORTSC_W1C_MASK));
                        }
                    }
                    IOLog("PipaUsbHost: QMP USB3 re-init for CC orientation %d -> rc=%d\n",
                          static_cast<int>(tc.orientation), qrc);
                }
                int allowed = vbusOutputAllowed() ? 1 : 0;
                int needOtg = 0;
                if (gCtx.vbusPolicy == 1) {
                    needOtg = allowed;
                } else if (allowed) {
                    unsigned prevStreak = otgDetachStreak;
                    needOtg = usbh_otg_hold_on_glitch(otgActive == 1 ? 1 : 0, &tc, &otgDetachStreak, kOtgDetachGlitchPolls);
                    if (needOtg && tc.role != USBH_ROLE_HOST && otgDetachStreak == 1u) {
                        IOLog("PipaUsbHost: Type-C transient cc=%02x detach glitch; holding 5V OTG VBUS (%u/%u)\n",
                              tc.misc_sts, otgDetachStreak, kOtgDetachGlitchPolls);
                    } else if (prevStreak > 0u && tc.role == USBH_ROLE_HOST) {
                        IOLog("PipaUsbHost: Type-C recovered from transient glitch (cc=%02x)\n", tc.misc_sts);
                    }
                }
                int hwOtgOn = usbh_otg_vbus_hw_on(otg, otgCfg);
                if (needOtg != hwOtgOn || needOtg != otgActive) {
                    int vrc = usbh_set_otg_vbus(&io, needOtg);
                    uint8_t rbOtg = otg, rbCfg = otgCfg;
                    (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &rbOtg);
                    (void)cbSpmiRead8(&gCtx, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, &rbCfg);
                    if (vrc == 0) {
                        bool shouldLog = (needOtg != otgActive || lastOtgErr != 0);
                        otgActive = needOtg;
                        lastOtgErr = 0;
                        if (shouldLog) {
                            IOLog("PipaUsbHost: Type-C role=%d cc=%02x src=%02x usbin=%02x -> 5V OTG VBUS %s (otg=%02x cfg=%02x mode=%02x)\n",
                                  static_cast<int>(tc.role), tc.misc_sts, tc.src_sts, tc.usbin_sts,
                                  needOtg ? "ON" : "OFF", rbOtg, rbCfg, modeCfg);
                        }
                    } else if (vrc != lastOtgErr) {
                        lastOtgErr = vrc;
                        IOLog("PipaUsbHost: 5V OTG VBUS %s FAILED rc=%d (role=%d cc=%02x src=%02x otg=%02x cfg=%02x)\n",
                              needOtg ? "ON" : "OFF", vrc, static_cast<int>(tc.role), tc.misc_sts,
                              tc.src_sts, rbOtg, rbCfg);
                    }
                }
            }
        }
        uint32_t portsc0 = 0, portsc1 = 0;
        uint32_t p1Off = 0;
        if (gCtx.result.stage_done >= 4u && gCtx.wins[USBH_WIN_XHCI].va && gCtx.result.xhci_caps.cap_length >= 0x20u) {
            uint32_t op = gCtx.result.xhci_caps.cap_length;
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_USBCMD, &gCtx.result.xhci_usbcmd);
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_USBSTS, &gCtx.result.xhci_usbsts);
            (void)cbRead32(&gCtx, USBH_WIN_XHCI, op + USBH_XHCI_OP_PORTSC_BASE, &portsc0);
            if (gCtx.result.xhci_caps.max_ports > 1u) {
                p1Off = op + USBH_XHCI_OP_PORTSC_BASE + USBH_XHCI_OP_PORTSC_STRIDE;
                (void)cbRead32(&gCtx, USBH_WIN_XHCI, p1Off, &portsc1);
            }
        }
        uint32_t devs = (gCtx.result.stage_done >= 5u) ? countEnumeratedUsbDevices() : 0u;
        // xHCI 1.2 §4.19.2: If any RW1C change bit (e.g. CEC/PLC) stays latched at 1 on PORTSC[1],
        // the controller suppresses ALL subsequent Port Status Change Events for Port 2 (USB 3.0),
        // leaving AppleUSB30XHCIPort unaware of attached SuperSpeed devices.
        static unsigned p1StaleUnplugged = 0, p1StuckAttached = 0;
        static bool p1WarmResetIssued = false;
        if (p1Off != 0u && gCtx.result.stage_done >= 5u) {
            bool p1Ccs = (portsc1 & 1u) != 0u;
            bool p1Ped = (portsc1 & 2u) != 0u;
            unsigned p1Pls = (portsc1 >> USBH_XHCI_PORTSC_PLS_SHIFT) & USBH_XHCI_PORTSC_PLS_MASK;
            unsigned p1Spd = (portsc1 >> USBH_XHCI_PORTSC_SPEED_SHIFT) & USBH_XHCI_PORTSC_SPEED_MASK;
            uint32_t p1W1c = portsc1 & USBH_XHCI_PORTSC_W1C_MASK;
            if (!p1Ccs) {
                p1StuckAttached = 0;
                p1WarmResetIssued = false;
                if (p1W1c != 0u) {
                    if (++p1StaleUnplugged >= 2u) {
                        uint32_t before = portsc1;
                        (void)cbWrite32(&gCtx, USBH_WIN_XHCI, p1Off, usbh_xhci_portsc_clear_w1c(portsc1, p1W1c));
                        (void)cbRead32(&gCtx, USBH_WIN_XHCI, p1Off, &portsc1);
                        (void)before;
                        p1StaleUnplugged = 0;
                    }
                } else {
                    p1StaleUnplugged = 0;
                }
            } else {
                p1StaleUnplugged = 0;
                if (p1Ped && p1Pls == 0u && p1Spd >= 4u && devs == 0u && p1W1c != 0u && !p1WarmResetIssued) {
                    if (++p1StuckAttached >= 3u) {
                        uint32_t before = portsc1;
                        (void)cbWrite32(&gCtx, USBH_WIN_XHCI, p1Off, usbh_xhci_portsc_clear_w1c(portsc1, p1W1c));
                        IODelay(1000u);
                        (void)cbRead32(&gCtx, USBH_WIN_XHCI, p1Off, &portsc1);
                        (void)cbWrite32(&gCtx, USBH_WIN_XHCI, p1Off, usbh_xhci_portsc_warm_reset(portsc1));
                        p1WarmResetIssued = true;
                        p1StuckAttached = 0;
                        IOLog("PipaUsbHost: p1 SuperSpeed stuck with W1C (%08x, dev=0) -> cleared W1C + Warm Reset\n", before);
                    }
                } else if (devs > 0u) {
                    p1StuckAttached = 0;
                }
            }
        }
        uint32_t pmState = 0;
        int pwrPlane = 0;
#ifdef PIPA_USB_HAVE_APPLE_XHCI_ABI
        if (gHostXhci) {
            pmState = static_cast<uint32_t>(gHostXhci->getPowerState());
            pwrPlane = gHostXhci->inPlane(gIOPowerPlane) ? 1 : 0;
        }
#endif
        uint32_t irqs = gHostNub ? gHostNub->irqCount() : 0u;
        native_usb_stats[14] = irqs;
        native_usb_stats[15] = pmState;
        static bool firstIrqLogged = false;
        if (!firstIrqLogged && irqs > 0u) {
            firstIrqLogged = true;
            IOLog("PipaUsbHost: first DWC3 IRQ (INTID %u, count=%u)\n", USBH_IRQ_DWC3_INTID, irqs);
        }
        if (!smmuFaultLogged && gCtx.smmu.va && gCtx.smmuNc && gCtx.smmuBank >= 0) {
            uint32_t gfsr = smmuRd(reinterpret_cast<void *>(gCtx.smmu.va), USBH_SMMU_GFSR);
            uint32_t cbOff = (gCtx.smmuPages + static_cast<unsigned>(gCtx.smmuBank)) * 4096u;
            uint32_t fsr = smmuRd(reinterpret_cast<void *>(gCtx.smmu.va), cbOff + USBH_SMMU_CB_FSR);
            if (gfsr || (fsr & USBH_SMMU_CB_FSR_FAULT_MASK)) {
                smmuFaultLogged = true;
                uint64_t far = static_cast<uint64_t>(smmuRd(reinterpret_cast<void *>(gCtx.smmu.va), cbOff + USBH_SMMU_CB_FAR_LO)) |
                               (static_cast<uint64_t>(smmuRd(reinterpret_cast<void *>(gCtx.smmu.va), cbOff + USBH_SMMU_CB_FAR_HI)) << 32);
                IOLog("PipaUsbHost: SMMU fault gfsr=%08x bank%d_fsr=%08x far=0x%llx\n",
                      gfsr, gCtx.smmuBank, fsr, static_cast<unsigned long long>(far));
            }
        }
        if (pmState != lastLogPm || pwrPlane != lastLogPwr || gCtx.result.xhci_usbcmd != lastLogCmd ||
            gCtx.result.xhci_usbsts != lastLogSts || portsc0 != lastLogP0 ||
            portsc1 != lastLogP1 || devs != lastLogDevs) {
            lastLogPm = pmState;
            lastLogPwr = pwrPlane;
            lastLogCmd = gCtx.result.xhci_usbcmd;
            lastLogSts = gCtx.result.xhci_usbsts;
            lastLogP0 = portsc0;
            lastLogP1 = portsc1;
            lastLogDevs = devs;
            unsigned p0Spd = (portsc0 >> USBH_XHCI_PORTSC_SPEED_SHIFT) & USBH_XHCI_PORTSC_SPEED_MASK;
            unsigned p0Pls = (portsc0 >> USBH_XHCI_PORTSC_PLS_SHIFT) & USBH_XHCI_PORTSC_PLS_MASK;
            unsigned p1Spd = (portsc1 >> USBH_XHCI_PORTSC_SPEED_SHIFT) & USBH_XHCI_PORTSC_SPEED_MASK;
            unsigned p1Pls = (portsc1 >> USBH_XHCI_PORTSC_PLS_SHIFT) & USBH_XHCI_PORTSC_PLS_MASK;
            IOLog("PipaUsbHost: pm=%u pwr=%d cmd=%04x sts=%04x p0=%08x(ccs=%u,ped=%u,pls=%u,spd=%u) p1=%08x(ccs=%u,ped=%u,pls=%u,spd=%u) irq=%u dev=%u\n",
                  pmState, lastLogPwr, lastLogCmd, lastLogSts,
                  portsc0, portsc0 & 1u, (portsc0 >> 1) & 1u, p0Pls, p0Spd,
                  portsc1, portsc1 & 1u, (portsc1 >> 1) & 1u, p1Pls, p1Spd,
                  irqs, devs);
        }
        updateStatusRow(portsc0, portsc1, devs);
        if (gCtx.stageReq < 4u) break;
        IOSleep(500u);
    }
}

}  // namespace

extern "C" void pipa_usb_host_notify_vbus(int vbus_present) {
    gExternalVbusHint = vbus_present ? 1 : 0;
}

extern "C" void pipa_usb_host_probe(void) {
    static int started = 0;
    if (started) return;

#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    unsigned stage = 5u;
#else
    unsigned stage = 0u;
#endif
    PE_parse_boot_argn("pipa-usb", &stage, sizeof(stage));
    if (stage == 0u) return;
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
