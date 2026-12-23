// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged SM8250 USB-C DisplayPort Alt Mode driver (`PipaDisplayPort`) for Xiaomi Pad 6 (pipa)
// under UniXNU (macOS 27 / iPadOS):
//   - MDSS DisplayPort controller @ 0x0ae90000 (AHB/AUX/LINK/P0/P1, MDSS IRQ 12, DPU INTF_0 @ 0x0ae6a000)
//   - QMP v4 USB3-DP Combo PHY @ 0x088e8000 (COM +0x0, DP_SERDES +0x2000, TXA +0x2200, TXB +0x2600, DP_PHY +0x2a00)
//   - Parade PS5169 linear redriver on QUPv3 GENI I2C17 (0x0088c000 @ 0x28, GPIO 69 SOUTH)
//   - Decoupled weak-linked orientation & DP Alt Mode hook into PipaUsbC (`pipa_usbc_get_orientation`,
//     `pipa_usbc_set_dp_altmode`) so FSA4480 SBU1/SBU2 AUX routing & CC1/CC2 polarity stay synchronized.
//   - SError-proof clock gate prevents reading 0x0ae90000 / 0x0ae6a000 unless GCC/DISPCC/MDSS_GDSC are active.
//   - Safe OSMetaClass::preModLoad()/pipa_dp_static_init()/postModLoad() lifecycle guard so
//     PipaDisplayPortService never panics/hangs boot at any stage (1..4).
//   - Pure protocol/PHY/AUX/EDID/Link-Training logic lives in DisplayPortBoard.h (host-tested by DisplayPortTests.c).
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>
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

// Decoupled weak-linked hooks into PipaUsbC (FSA4480 + PM8150B CC orientation).
extern int pipa_usbc_get_orientation(void) __attribute__((weak_import));
extern int pipa_usbc_set_dp_altmode(int enable) __attribute__((weak_import));

// Optional weak-linked GIC SPI attach hook (falls back cleanly to polling if absent/fails).
extern IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                  uint32_t *readback, uint64_t *router) __attribute__((weak_import));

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

__attribute__((minsize))
void PipaDisplayPortService::setU32(const char *key, uint32_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

__attribute__((minsize))
void PipaDisplayPortService::setStr(const char *key, const char *val) {
    OSString *s = OSString::withCString(val);
    if (!s) return;
    setProperty(key, s);
    s->release();
}

__attribute__((minsize))
void PipaDisplayPortService::publish(const pipa_dp_state_t &st) {
    setU32("StageDone", st.stage_done);
    setU32("DpHwVersion", st.dp_hw_ver);
    setU32("Orientation", st.orientation);
    setU32("AltModeActive", st.altmode_active);
    setU32("Ps5169Configured", st.ps5169_configured);
    setU32("Ps5169ChipId", st.ps5169_chip_id);
    setU32("HpdStatus", st.hpd_status);
    setU32("Plugged", st.plugged);
    setU32("HpdPlugCount", st.hpd_plug_count);
    setU32("HpdUnplugCount", st.hpd_unplug_count);
    setU32("HpdIrqCount", st.hpd_irq_count);
    setU32("DpcdRev", st.caps.dpcd_rev);
    setU32("MaxLinkMbps", st.caps.max_link_mbps);
    setU32("TrainedMbps", st.trained_mbps);
    setU32("TrainedLanes", st.trained_lanes);
    setU32("LinkTrained", st.link_trained);
    setU32("MainlinkReady", st.mainlink_ready);
    setU32("SwingLane0", st.swing_lane[0]);
    setU32("SwingLane1", st.swing_lane[1]);
    setU32("PreemphLane0", st.preemph_lane[0]);
    setU32("PreemphLane1", st.preemph_lane[1]);
    setU32("EdidValid", st.edid.valid);
    setU32("EdidWidth", st.edid.hactive);
    setU32("EdidHeight", st.edid.vactive);
    setU32("EdidRefreshMHz", st.edid.refresh_mhz);
    setU32("EdidExtCount", st.edid_ext.ext_count);
    setU32("EdidBasicAudio", st.edid_ext.basic_audio);
    setU32("EdidHasAudio", st.edid_ext.has_audio);
    setU32("EdidSadCount", st.edid_ext.sad_count);
    setU32("EdidHasHdmiVsdb", st.edid_ext.has_hdmi_vsdb);
    setU32("AudioReady", st.audio_ready);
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
    Region dpuIntf0;
    Region i2c17;
    pipa_dp_state_t state;
    PipaDisplayPortService *service;
    uint32_t orient_override;
    bool dp_mapped;
    bool dpu_mapped;
    bool i2c_inited;
    bool irq_attached;
    bool irq_storm_tripped;
    volatile uint32_t hpd_pending_status;
    uint64_t storm_window_ns;
    uint32_t storm_count;
    bool started;
};

DpCtx gDp = {};

// 0 = uninit, 1 = loading, 2 = ready, -1 = failed
volatile int gMetaState = 0;

__attribute__((minsize))
bool dpClassRegistered() {
    const OSSymbol *sym = OSSymbol::withCStringNoCopy("PipaDisplayPortService");
    if (!sym) return false;
    const OSMetaClass *mc = OSMetaClass::getMetaClassWithName(sym);
    sym->release();
    return mc != nullptr;
}

// Guard OSMetaClass::preModLoad()/pipa_dp_static_init()/postModLoad() against concurrent
// callers and duplicate registration across stages 1..4.
__attribute__((minsize))
int loadDpClass() {
    int cur = __atomic_load_n(&gMetaState, __ATOMIC_ACQUIRE);
    if (cur == 2) return 0;
    if (cur == -1) return -49;

    if (dpClassRegistered()) {
        __atomic_store_n(&gMetaState, 2, __ATOMIC_RELEASE);
        return 0;
    }

    int expected = 0;
    if (!__atomic_compare_exchange_n(&gMetaState, &expected, 1, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        for (int i = 0; i < 40; ++i) {
            cur = __atomic_load_n(&gMetaState, __ATOMIC_ACQUIRE);
            if (cur == 2) return 0;
            if (cur == -1) return -49;
            IOSleep(5);
        }
        return -11;
    }

    if (!g_kernel_kmod_info.name[0]) {
        __atomic_store_n(&gMetaState, -1, __ATOMIC_RELEASE);
        return -22;
    }

    void *h = nullptr;
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (dpClassRegistered()) {
            __atomic_store_n(&gMetaState, 2, __ATOMIC_RELEASE);
            return 0;
        }
        h = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (h) break;
        IOSleep(10);
    }
    if (!h) {
        IOLog("PipaDisplayPort: OSMetaClass::preModLoad failed after retries\n");
        __atomic_store_n(&gMetaState, -1, __ATOMIC_RELEASE);
        return -49;
    }

    pipa_dp_static_init();
    IOReturn pmr = OSMetaClass::postModLoad(h);
    if (pmr != kIOReturnSuccess || !dpClassRegistered()) {
        IOLog("PipaDisplayPort: OSMetaClass::postModLoad rc=0x%x reg=%d\n",
              static_cast<unsigned>(pmr), dpClassRegistered() ? 1 : 0);
        __atomic_store_n(&gMetaState, -1, __ATOMIC_RELEASE);
        return -49;
    }
    __atomic_store_n(&gMetaState, 2, __ATOMIC_RELEASE);
    return 0;
}

__attribute__((minsize))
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

inline uint32_t mmioRd(const Region &r, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(r.va + off);
}

inline void mmioWr(const Region &r, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(r.va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

bool dpClocksCurrentlySafe(DpCtx *c) {
    if (!c->gcc.va || !c->dispcc.va) return false;
    uint32_t g_ahb = mmioRd(c->gcc, DP_GCC_DISP_AHB_CLK);
    uint32_t g_axi = mmioRd(c->gcc, DP_GCC_DISP_HF_AXI_CLK);
    uint32_t gdsc  = mmioRd(c->dispcc, DP_DISPCC_MDSS_GDSC);
    uint32_t d_ahb = mmioRd(c->dispcc, DP_DISPCC_MDSS_AHB_CBCR);
    return pipa_dp_clocks_safe(g_ahb, g_axi, gdsc, d_ahb) != 0;
}

Region *selectRegion(DpCtx *c, int blk) {
    switch (blk) {
    case DP_BLK_GCC:    return &c->gcc;
    case DP_BLK_DISPCC: return &c->dispcc;
    case DP_BLK_TLMM:   return &c->tlmm;
    case DP_BLK_QMP:    return &c->qmp;
    case DP_BLK_CTRL:   return c->dp_mapped ? &c->ctrl : nullptr;
    case DP_BLK_DPU:    return c->dpu_mapped ? &c->dpuIntf0 : nullptr;
    default:            return nullptr;
    }
}

uint32_t dpRd32(void *vctx, int blk, uint32_t off) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (blk == DP_BLK_CTRL && !c->dp_mapped) {
        if (!dpClocksCurrentlySafe(c)) return 0xffffffffu;
        if (mapRegion(DP_CTRL_BASE, DP_CTRL_SPAN, c->ctrl)) c->dp_mapped = true;
    } else if (blk == DP_BLK_DPU && !c->dpu_mapped) {
        if (!dpClocksCurrentlySafe(c)) return 0xffffffffu;
        if (mapRegion(DP_DPU_BASE + DP_CTRL_DPU_INTF_OFF, 0x1000ULL, c->dpuIntf0)) c->dpu_mapped = true;
    }
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return 0xffffffffu;
    return mmioRd(*r, off);
}

void dpWr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (blk == DP_BLK_CTRL && !c->dp_mapped) (void)dpRd32(vctx, DP_BLK_CTRL, 0u);
    else if (blk == DP_BLK_DPU && !c->dpu_mapped) (void)dpRd32(vctx, DP_BLK_DPU, 0u);
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return;
    mmioWr(*r, off, val);
}

void dpUdelay(void *, uint32_t us) {
    IODelay(us);
}

// GENI I2C17 (0x0088c000) helpers for Parade PS5169 @ 0x28
__attribute__((minsize))
bool dpGeniInit(DpCtx *c) {
    if (c->i2c_inited) return true;
    if (!c->i2c17.va) return false;
    mmioWr(c->i2c17, DP_GENI_FORCE_DEFAULT, 1u);
    mmioWr(c->i2c17, DP_GENI_OUTPUT_CTRL, 0u);
    mmioWr(c->i2c17, DP_GENI_DMA_MODE_EN, 0u);
    mmioWr(c->i2c17, DP_GENI_BYTE_GRAN, 0u);
    mmioWr(c->i2c17, DP_GENI_TX_PACKING_CFG0, DP_GENI_PACKING_CFG0);
    mmioWr(c->i2c17, DP_GENI_TX_PACKING_CFG1, DP_GENI_PACKING_CFG1);
    mmioWr(c->i2c17, DP_GENI_RX_PACKING_CFG0, DP_GENI_PACKING_CFG0);
    mmioWr(c->i2c17, DP_GENI_RX_PACKING_CFG1, DP_GENI_PACKING_CFG1);
    mmioWr(c->i2c17, DP_GENI_SER_M_CLK_CFG, (DP_GENI_I2C_400K_DIV << 4) | 1u);
    mmioWr(c->i2c17, DP_GENI_CLK_SEL, 0u);
    uint32_t scl = (DP_GENI_I2C_400K_THIGH << 20) | (DP_GENI_I2C_400K_TLOW << 10) | DP_GENI_I2C_400K_TCYCLE;
    mmioWr(c->i2c17, DP_I2C_SCL_COUNTERS, scl);
    mmioWr(c->i2c17, DP_GENI_M_IRQ_CLEAR, 0xffffffffu);
    c->i2c_inited = true;
    return true;
}

__attribute__((minsize))
int dpGeniWaitDone(const Region &se) {
    for (int i = 0; i < 200; ++i) {
        uint32_t st = mmioRd(se, DP_GENI_M_IRQ_STATUS);
        if (st & (DP_GENI_M_CMD_DONE | DP_GENI_M_I2C_ERR_MASK)) {
            mmioWr(se, DP_GENI_M_IRQ_CLEAR, st);
            return (st & DP_GENI_M_I2C_ERR_MASK) ? -5 : 0;
        }
        IODelay(25u);
    }
    mmioWr(se, DP_GENI_M_CMD_CTRL, 1u << 1);  // M_GENI_CMD_ABORT
    return -110;
}

__attribute__((minsize))
int dpI2cWrite8(void *vctx, uint8_t addr, uint8_t reg, uint8_t val) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (!dpGeniInit(c)) return -19;
    mmioWr(c->i2c17, DP_GENI_M_IRQ_CLEAR, 0xffffffffu);
    mmioWr(c->i2c17, DP_I2C_TX_TRANS_LEN, 2u);
    uint32_t cmd = (DP_GENI_I2C_CMD_WRITE << 27) | ((uint32_t)(addr & 0x7fu) << 9);
    mmioWr(c->i2c17, DP_GENI_M_CMD0, cmd);
    mmioWr(c->i2c17, DP_GENI_TX_FIFO0, (uint32_t)reg | ((uint32_t)val << 8));
    return dpGeniWaitDone(c->i2c17);
}

__attribute__((minsize))
int dpI2cRead8(void *vctx, uint8_t addr, uint8_t reg, uint8_t *out) {
    auto *c = static_cast<DpCtx *>(vctx);
    if (!out || !dpGeniInit(c)) return -19;
    mmioWr(c->i2c17, DP_GENI_M_IRQ_CLEAR, 0xffffffffu);
    mmioWr(c->i2c17, DP_I2C_TX_TRANS_LEN, 1u);
    uint32_t wcmd = (DP_GENI_I2C_CMD_WRITE << 27) | ((uint32_t)(addr & 0x7fu) << 9) | DP_GENI_I2C_STOP_STRETCH;
    mmioWr(c->i2c17, DP_GENI_M_CMD0, wcmd);
    mmioWr(c->i2c17, DP_GENI_TX_FIFO0, reg);
    int rc = dpGeniWaitDone(c->i2c17);
    if (rc != 0) return rc;

    mmioWr(c->i2c17, DP_GENI_M_IRQ_CLEAR, 0xffffffffu);
    mmioWr(c->i2c17, DP_I2C_RX_TRANS_LEN, 1u);
    uint32_t rcmd = (DP_GENI_I2C_CMD_READ << 27) | ((uint32_t)(addr & 0x7fu) << 9);
    mmioWr(c->i2c17, DP_GENI_M_CMD0, rcmd);
    rc = dpGeniWaitDone(c->i2c17);
    if (rc != 0) return rc;
    *out = static_cast<uint8_t>(mmioRd(c->i2c17, DP_GENI_RX_FIFO0) & 0xffu);
    return 0;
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

__attribute__((minsize))
void publishStats(const pipa_dp_state_t &st) {
    native_dp_stage_done = st.stage_done;
    native_dp_error      = st.last_error;
    native_dp_stats[0]   = st.stage_done;
    native_dp_stats[1]   = st.clocks_safe;
    native_dp_stats[2]   = st.orientation;
    native_dp_stats[3]   = st.altmode_active;
    native_dp_stats[4]   = st.ps5169_en_gpio | (static_cast<uint32_t>(st.ps5169_configured) << 8);
    native_dp_stats[5]   = st.dp_hw_ver;
    native_dp_stats[6]   = st.hpd_status;
    native_dp_stats[7]   = st.caps.dpcd_rev;
    native_dp_stats[8]   = st.caps.max_link_mbps;
    native_dp_stats[9]   = st.trained_mbps;
    native_dp_stats[10]  = st.trained_lanes;
    native_dp_stats[11]  = st.link_trained | (static_cast<uint32_t>(st.mainlink_ready) << 8)
                         | (static_cast<uint32_t>(st.audio_ready) << 16);
    native_dp_stats[12]  = st.edid.valid | (static_cast<uint32_t>(st.edid_ext.has_audio) << 8);
    native_dp_stats[13]  = st.edid.hactive;
    native_dp_stats[14]  = st.edid.vactive;
    native_dp_stats[15]  = st.edid.refresh_mhz;

    snprintf(native_dp_row, sizeof(native_dp_row),
             "dp: stg=%u err=%d cc=%u ps=%u hw=%08x link=%ux%u edid=%ux%u@%u.%03u trn=%u ml=%u aud=%u",
             st.stage_done, st.last_error, st.orientation, st.ps5169_configured,
             st.dp_hw_ver, st.trained_lanes, st.trained_mbps,
             st.edid.hactive, st.edid.vactive,
             st.edid.refresh_mhz / 1000u, st.edid.refresh_mhz % 1000u,
             st.link_trained, st.mainlink_ready, st.audio_ready);
    IOLog("PipaDisplayPort: %s\n", native_dp_row);
}

// Hard-IRQ handler for MDSS IRQ 12 (HPD plug/unplug/IRQ_HPD).
// Ack hardware status immediately and defer AUX/EDID/training to worker thread (patch 0157).
void dpHpdIrqHandler(void *) {
    if (!gDp.dp_mapped || !gDp.ctrl.va) return;
    uint32_t isr = mmioRd(gDp.ctrl, DP_AUX_OFF + DP_REG_HPD_INT_STATUS);
    uint32_t bits = isr & DP_HPD_INT_ALL;
    if (bits == 0u) return;

    mmioWr(gDp.ctrl, DP_AUX_OFF + DP_REG_HPD_INT_ACK, bits);

    uint64_t now_abs = 0, now_ns = 0;
    clock_get_uptime(&now_abs);
    absolutetime_to_nanoseconds(now_abs, &now_ns);
    uint64_t window_ns = static_cast<uint64_t>(DP_IRQ_STORM_WINDOW_US) * 1000ULL;
    if (now_ns - gDp.storm_window_ns > window_ns) {
        gDp.storm_window_ns = now_ns;
        gDp.storm_count = 0u;
    }
    if (++gDp.storm_count > DP_IRQ_STORM_MAX_EVENTS) {
        // Mask HPD IRQ to prevent storm; worker will fall back to polling.
        mmioWr(gDp.ctrl, DP_AUX_OFF + DP_REG_HPD_INT_MASK, 0u);
        gDp.irq_storm_tripped = true;
        return;
    }

    __atomic_fetch_or(&gDp.hpd_pending_status, isr, __ATOMIC_RELEASE);
}

__attribute__((minsize))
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
    // PS5169 I2C17 map is best-effort so stages 1..4 still run cleanly if absent.
    (void)mapRegion(DP_PS5169_I2C17_BASE, DP_PS5169_I2C17_SIZE, gDp.i2c17);

    pipa_dp_ops_t ops = {};
    ops.rd32            = dpRd32;
    ops.wr32            = dpWr32;
    ops.udelay          = dpUdelay;
    ops.get_orientation = dpGetOrientation;
    ops.set_dp_altmode  = dpSetAltMode;
    ops.i2c_read8       = gDp.i2c17.va ? dpI2cRead8 : nullptr;
    ops.i2c_write8      = gDp.i2c17.va ? dpI2cWrite8 : nullptr;
    ops.ctx             = &gDp;

    pipa_dp_run_stage(stage, &ops, &gDp.state);
    publishStats(gDp.state);

    // Attach MDSS GIC SPI for HPD IRQ when stage >= 2 and controller mapped.
    if (gDp.state.stage_done >= 2u && gDp.dp_mapped && &armcpu_spi_attach != nullptr && !gDp.irq_attached) {
        uint32_t readback = 0;
        uint64_t router = 0;
        if (armcpu_spi_attach(DP_MDSS_GIC_INTID, false, dpHpdIrqHandler, nullptr, &readback, &router) == kIOReturnSuccess) {
            gDp.irq_attached = true;
            IOLog("PipaDisplayPort: HPD IRQ %u attached\n", DP_MDSS_GIC_INTID);
        }
    }

    // Publish IOService ONLY after safe OSMetaClass registration succeeds.
    if (gDp.state.stage_done >= 4u) {
        if (loadDpClass() == 0) {
            PipaDisplayPortService *svc = OSTypeAlloc(PipaDisplayPortService);
            IOService *platform = IOService::getPlatform();
            if (svc && platform && svc->init() && svc->attach(platform) && svc->start(platform)) {
                svc->setName("PipaDisplayPort");
                svc->publish(gDp.state);
                svc->registerService();
                gDp.service = svc;
            } else if (svc) {
                svc->release();
            }
        }
    }

    // Process pending HPD events (IRQ-driven or polling fallback if IRQ attach failed / storm tripped).
    if (gDp.state.stage_done >= 2u && gDp.dp_mapped) {
        for (;;) {
            IOSleep((gDp.irq_attached && !gDp.irq_storm_tripped) ? 250u : 500u);
            uint32_t pending = __atomic_exchange_n(&gDp.hpd_pending_status, 0u, __ATOMIC_ACQ_REL);
            if (!pending && (!gDp.irq_attached || gDp.irq_storm_tripped)) {
                uint32_t polled = mmioRd(gDp.ctrl, DP_AUX_OFF + DP_REG_HPD_INT_STATUS);
                if (polled & DP_HPD_INT_ALL) pending = polled;
            }
            if (!pending) continue;

            int evt = pipa_dp_handle_hpd_irq(&ops, &gDp.state, pending, 0);
            if (evt == DP_HPD_EVT_PLUG || evt == DP_HPD_EVT_REPLUG ||
                (evt == DP_HPD_EVT_IRQ_HPD && gDp.state.retrain_needed)) {
                if (stage >= 3u) (void)pipa_dp_run_stage(stage, &ops, &gDp.state);
            }
            publishStats(gDp.state);
            if (gDp.service) gDp.service->publish(gDp.state);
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

extern "C" __attribute__((minsize)) int pipa_dp_on_typec_hpd(int high, int mux_ready) {
    int rc = pipa_dp_typec_hpd_update(&gDp.state, high, mux_ready);
    if (rc == 0 && high && mux_ready && gDp.dp_mapped) {
        __atomic_fetch_or(&gDp.hpd_pending_status, DP_HPD_INT_PLUGGED, __ATOMIC_RELEASE);
    } else if (rc == 0 && !high && gDp.dp_mapped) {
        __atomic_fetch_or(&gDp.hpd_pending_status, DP_HPD_INT_UNPLUGGED, __ATOMIC_RELEASE);
    }
    publishStats(gDp.state);
    if (gDp.service) gDp.service->publish(gDp.state);
    return rc;
}
