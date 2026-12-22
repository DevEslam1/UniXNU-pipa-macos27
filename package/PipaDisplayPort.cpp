// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged SM8250 USB-C DisplayPort Alt Mode driver (`PipaDisplayPort`) for Xiaomi Pad 6 (pipa)
// under UniXNU (macOS 27 / iPadOS):
//   - MDSS DisplayPort controller @ 0x0ae90000 (AHB/AUX/LINK/P0/P1, MDSS IRQ 12, DPU INTF_0)
//   - QMP v4 USB3-DP Combo PHY @ 0x088e8000 (COM +0x0, DP_SERDES +0x2000, TXA +0x2200, TXB +0x2600, DP_PHY +0x2a00)
//   - Decoupled weak-linked orientation & DP Alt Mode hook into PipaUsbC (`pipa_usbc_get_orientation`,
//     `pipa_usbc_set_dp_altmode`) so FSA4480 SBU1/SBU2 AUX routing & CC1/CC2 polarity stay synchronized.
//   - SError-proof clock gate prevents reading 0x0ae90000 unless GCC/DISPCC/MDSS_GDSC are verified active.
//   - Pure protocol/PHY/AUX/EDID/Link-Training logic lives in DisplayPortBoard.h (host-tested by DisplayPortTests.c).
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaDisplayPort.h"
extern "C" {
#include "DisplayPortBoard.h"
#include "ExtraDriversPolicy.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_dp_static_init(void) __asm__("__GLOBAL__sub_I_PipaDisplayPort.cpp");

// Decoupled weak-linked hooks into Batch 2 PipaUsbC (FSA4480 + PM8150B CC orientation).
extern int pipa_usbc_get_orientation(void) __attribute__((weak_import));
extern int pipa_usbc_set_dp_altmode(int enable) __attribute__((weak_import));

char native_dp_row[160];
volatile uint32_t native_dp_stats[16];
volatile int native_dp_error;
volatile uint32_t native_dp_stage_done;
}

class PipaDisplayPortService : public IOService {
    OSDeclareDefaultStructors(PipaDisplayPortService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    void publish(const pipa_dp_state_t &st);
private:
    void setU32(const char *key, uint32_t val);
    void setStr(const char *key, const char *val);
};

OSDefineMetaClassAndStructors(PipaDisplayPortService, IOService)

void PipaDisplayPortService::setU32(const char *key, uint32_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaDisplayPortService::setStr(const char *key, const char *val) {
    OSString *s = OSString::withCString(val);
    if (!s) return;
    setProperty(key, s);
    s->release();
}

void PipaDisplayPortService::publish(const pipa_dp_state_t &st) {
    setU32("StageDone", st.stage_done);
    setU32("DpHwVersion", st.dp_hw_ver);
    setU32("Orientation", st.orientation);
    setU32("AltModeActive", st.altmode_active);
    setU32("HpdStatus", st.hpd_status);
    setU32("DpcdRev", st.caps.dpcd_rev);
    setU32("MaxLinkMbps", st.caps.max_link_mbps);
    setU32("TrainedMbps", st.trained_mbps);
    setU32("TrainedLanes", st.trained_lanes);
    setU32("LinkTrained", st.link_trained);
    setU32("EdidValid", st.edid.valid);
    setU32("EdidWidth", st.edid.hactive);
    setU32("EdidHeight", st.edid.vactive);
    setU32("EdidRefreshMHz", st.edid.refresh_mhz);
    if (st.edid.valid) setStr("EdidManufacturer", st.edid.mfg);
}

namespace {

struct Region {
    OSSharedPtr<IOMemoryMap> map;
    uintptr_t va;
    uint64_t len;
};

struct DpCtx {
    Region gcc;
    Region dispcc;
    Region tlmm;
    Region qmp;
    Region ctrl;
    pipa_dp_state_t state;
    PipaDisplayPortService *service;
    uint32_t orient_override;
    bool dp_mapped;
    bool started;
};

DpCtx gDp = {};

bool mapRegion(uint64_t phys, uint64_t len, Region &out) {
    if (out.va) return true;
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    out.map = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    if (!out.map) return false;
    out.va = static_cast<uintptr_t>(out.map->getVirtualAddress());
    out.len = len;
    return out.va != 0;
}

Region *selectRegion(DpCtx *c, int blk) {
    switch (blk) {
    case DP_BLK_GCC:    return &c->gcc;
    case DP_BLK_DISPCC: return &c->dispcc;
    case DP_BLK_TLMM:   return &c->tlmm;
    case DP_BLK_QMP:    return &c->qmp;
    case DP_BLK_CTRL:   return c->dp_mapped ? &c->ctrl : nullptr;
    default:            return nullptr;
    }
}

uint32_t dpRd32(void *vctx, int blk, uint32_t off) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (blk == DP_BLK_CTRL && !c->dp_mapped) {
        uint32_t g_ahb = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DP_GCC_DISP_AHB_CLK);
        uint32_t g_axi = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DP_GCC_DISP_HF_AXI_CLK);
        uint32_t gdsc  = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DP_DISPCC_MDSS_GDSC);
        uint32_t d_ahb = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DP_DISPCC_MDSS_AHB_CBCR);
        if (!pipa_dp_clocks_safe(g_ahb, g_axi, gdsc, d_ahb)) return 0xffffffffu;
        if (mapRegion(DP_CTRL_BASE, DP_CTRL_SPAN, c->ctrl)) c->dp_mapped = true;
    }
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return 0xffffffffu;
    return *reinterpret_cast<volatile uint32_t *>(r->va + off);
}

void dpWr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (blk == DP_BLK_CTRL && !c->dp_mapped) (void)dpRd32(vctx, DP_BLK_CTRL, 0u);
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return;
    *reinterpret_cast<volatile uint32_t *>(r->va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void dpUdelay(void *, uint32_t us) {
    IODelay(us);
}

int dpGetOrientation(void *vctx) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (c->orient_override == 1u || c->orient_override == 2u) return static_cast<int>(c->orient_override);
    if (pipa_usbc_get_orientation) {
        int o = pipa_usbc_get_orientation();
        if (o == 1 || o == 2) return o;
    }
    return 1;  // default CC1 normal
}

int dpSetAltMode(void *, int en) {
    if (pipa_usbc_set_dp_altmode) return pipa_usbc_set_dp_altmode(en);
    return 0;
}

void publishStats(const pipa_dp_state_t &st) {
    native_dp_stage_done = st.stage_done;
    native_dp_error      = st.last_error;
    native_dp_stats[0]   = st.stage_done;
    native_dp_stats[1]   = st.clocks_safe;
    native_dp_stats[2]   = st.orientation;
    native_dp_stats[3]   = st.altmode_active;
    native_dp_stats[4]   = st.ps5169_en_gpio;
    native_dp_stats[5]   = st.dp_hw_ver;
    native_dp_stats[6]   = st.hpd_status;
    native_dp_stats[7]   = st.caps.dpcd_rev;
    native_dp_stats[8]   = st.caps.max_link_mbps;
    native_dp_stats[9]   = st.trained_mbps;
    native_dp_stats[10]  = st.trained_lanes;
    native_dp_stats[11]  = st.link_trained;
    native_dp_stats[12]  = st.edid.valid;
    native_dp_stats[13]  = st.edid.hactive;
    native_dp_stats[14]  = st.edid.vactive;
    native_dp_stats[15]  = st.edid.refresh_mhz;

    snprintf(native_dp_row, sizeof(native_dp_row),
             "dp: stg=%u err=%d cc=%u alt=%u hw=%08x dpcd=%02x link=%ux%uMbps edid=%ux%u@%u.%03uHz trn=%u",
             st.stage_done, st.last_error, st.orientation, st.altmode_active,
             st.dp_hw_ver, st.caps.dpcd_rev, st.trained_lanes, st.trained_mbps,
             st.edid.hactive, st.edid.vactive,
             st.edid.refresh_mhz / 1000u, st.edid.refresh_mhz % 1000u,
             st.link_trained);
    IOLog("PipaDisplayPort: %s\n", native_dp_row);
}

void dpWorker(void *, wait_result_t) {
    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-dp", &rawStage, sizeof(rawStage)) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof(extraArg));
    PE_parse_boot_argn("pipa-dp-orient", &gDp.orient_override, sizeof(gDp.orient_override));
    uint32_t stage = pipa_extra_resolve_stage(PIPA_EXTRA_DISPLAYPORT, hasExplicit, rawStage, extraArg);
    if (stage == 0u) return;

    if (!mapRegion(DP_GCC_BASE, DP_GCC_SIZE, gDp.gcc) ||
        !mapRegion(DP_DISPCC_BASE, DP_DISPCC_SIZE, gDp.dispcc) ||
        !mapRegion(DP_TLMM_BASE, DP_TLMM_SIZE, gDp.tlmm) ||
        !mapRegion(DP_QMP_BASE, DP_QMP_SIZE, gDp.qmp)) {
        gDp.state.last_error = -12;
        publishStats(gDp.state);
        return;
    }

    pipa_dp_ops_t ops = {};
    ops.rd32            = dpRd32;
    ops.wr32            = dpWr32;
    ops.udelay          = dpUdelay;
    ops.get_orientation = dpGetOrientation;
    ops.set_dp_altmode  = dpSetAltMode;
    ops.ctx             = &gDp;

    pipa_dp_run_stage(stage, &ops, &gDp.state);
    publishStats(gDp.state);

    if (gDp.state.stage_done >= 4u) {
        static int metaReady = 0;
        if (!metaReady) {
            void *h = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
            if (!h) return;
            pipa_dp_static_init();
            if (OSMetaClass::postModLoad(h) != kIOReturnSuccess) return;
            metaReady = 1;
        }
        PipaDisplayPortService *svc = new PipaDisplayPortService;
        if (svc && svc->init()) {
            svc->setName("PipaDisplayPort");
            svc->publish(gDp.state);
            svc->registerService();
            gDp.service = svc;
        } else if (svc) {
            svc->release();
        }
    }
}

}  // namespace

extern "C" void pipa_dp_probe(void) {
    if (gDp.started) return;
    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-dp", &rawStage, sizeof(rawStage)) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof(extraArg));
    uint32_t stage = pipa_extra_resolve_stage(PIPA_EXTRA_DISPLAYPORT, hasExplicit, rawStage, extraArg);
    if (stage == 0u) return;
    gDp.started = true;
    thread_t th = THREAD_NULL;
    if (kernel_thread_start(dpWorker, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
        thread_deallocate(th);
    }
}

extern "C" int pipa_dp_is_link_trained(void) {
    return gDp.state.link_trained ? 1 : 0;
}
