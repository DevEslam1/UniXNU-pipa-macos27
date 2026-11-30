// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged Native SM8250 MDSS / DPU (SDE 6.0) + Dual-DSI NT36532 (60/90/120/144 Hz, DSC v1.1)
// driver for Xiaomi Pad 6 (pipa) under UniXNU (macOS 27 / iPadOS).
//
// Safety design:
//   - Default-off unless `pipa-display=<1..4>` is passed in kernel_args.
//   - Stage 1 maps ONLY GCC + DISPCC + TLMM (zero MDSS/DPU/DSI MMIO accesses) so it can NEVER
//     trigger the asynchronous SError panic documented in package/MdssProbe.cpp.
//   - Stage 2+ verifies/enables GCC DISP AHB + HF AXI + DISPCC MDSS_GDSC + DISP_CC_MDSS_AHB_CLK
//     via `pipa_disp_clocks_safe_for_mdss()` BEFORE mapping or reading `0x0ae00000..0x0ae97000`.
//   - Pure register/timing/DSC/DSI packet logic lives in DisplayBoard.h (host-tested by DisplayTests.c).
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaDisplay.h"
extern "C" {
#include "DisplayBoard.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_display_static_init(void) __asm__("__GLOBAL__sub_I_PipaDisplay.cpp");

char native_display_row[160];
volatile uint32_t native_display_stats[16];
volatile int native_display_error;
volatile uint32_t native_display_stage_done;
}

class PipaDisplayService : public IOService {
    OSDeclareDefaultStructors(PipaDisplayService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    void publish(const pipa_disp_state_t &st);
private:
    void setU32(const char *key, uint32_t val);
};

OSDefineMetaClassAndStructors(PipaDisplayService, IOService)

void PipaDisplayService::setU32(const char *key, uint32_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaDisplayService::publish(const pipa_disp_state_t &st) {
    setU32("StageDone", st.stage_done);
    setU32("DpuHwVersion", st.dpu_hw_ver);
    setU32("MdssHwVersion", st.mdss_hw_ver);
    setU32("Dsi0Version", st.dsi0_ver);
    setU32("Dsi1Version", st.dsi1_ver);
    setU32("Width", DISP_PANEL_WIDTH);
    setU32("Height", DISP_PANEL_HEIGHT);
    setU32("RefreshHz", st.active_hz);
    setU32("ActiveVfp", st.active_vfp);
    setU32("DscEnabled", st.dsc_enabled);
    setU32("PanelMaker", st.panel_maker);
    setU32("GpioPowerMask", st.gpio_power_mask);
    setU32("Intf1FrameCount", st.intf1_frame_count);
    setU32("Intf2FrameCount", st.intf2_frame_count);
    setU32("PerfPreset120Hz", st.perf_preset_120hz);
    setU32("ScanoutFbPaLo", static_cast<uint32_t>(st.scanout_fb_pa & 0xffffffffULL));
    setU32("ScanoutStride", st.scanout_stride);
    setU32("ScanoutFlushes", st.scanout_flushes);
}

namespace {

struct Region {
    OSSharedPtr<IOMemoryMap> map;
    uintptr_t va;
    uint64_t len;
};

struct DisplayCtx {
    Region gcc;
    Region dispcc;
    Region tlmm;
    Region mdss;
    Region dpu;
    Region dsi0;
    Region dsi1;
    Region dsi0_phy;
    Region dsi1_phy;
    pipa_disp_state_t state;
    PipaDisplayService *service;
    bool mdss_mapped;
    bool started;
};

DisplayCtx gDisp = {};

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

Region *selectRegion(DisplayCtx *c, int blk) {
    switch (blk) {
    case DISP_BLK_GCC:      return &c->gcc;
    case DISP_BLK_DISPCC:   return &c->dispcc;
    case DISP_BLK_TLMM:     return &c->tlmm;
    case DISP_BLK_MDSS:     return c->mdss_mapped ? &c->mdss : nullptr;
    case DISP_BLK_DPU:      return c->mdss_mapped ? &c->dpu : nullptr;
    case DISP_BLK_DSI0:     return c->mdss_mapped ? &c->dsi0 : nullptr;
    case DISP_BLK_DSI1:     return c->mdss_mapped ? &c->dsi1 : nullptr;
    case DISP_BLK_DSI0_PHY: return c->mdss_mapped ? &c->dsi0_phy : nullptr;
    case DISP_BLK_DSI1_PHY: return c->mdss_mapped ? &c->dsi1_phy : nullptr;
    default:                return nullptr;
    }
}

uint32_t dispRd32(void *vctx, int blk, uint32_t off) {
    auto *c = static_cast<DisplayCtx *>(vctx);
    // Lazily map MDSS/DPU/DSI blocks ONLY after clock gate is verified live.
    if (blk >= DISP_BLK_MDSS && !c->mdss_mapped) {
        uint32_t g_ahb = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DISP_GCC_DISP_AHB_CLK);
        uint32_t g_axi = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DISP_GCC_DISP_HF_AXI_CLK);
        uint32_t gdsc  = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DISP_CC_MDSS_GDSC);
        uint32_t d_ahb = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DISP_CC_MDSS_AHB_CBCR);
        if (!pipa_disp_clocks_safe_for_mdss(g_ahb, g_axi, gdsc, d_ahb)) return 0xffffffffu;
        if (mapRegion(DISP_MDSS_BASE, DISP_MDSS_SIZE, c->mdss) &&
            mapRegion(DISP_DPU_BASE, DISP_DPU_SIZE, c->dpu) &&
            mapRegion(DISP_DSI0_BASE, DISP_DSI_CTRL_SIZE, c->dsi0) &&
            mapRegion(DISP_DSI1_BASE, DISP_DSI_CTRL_SIZE, c->dsi1) &&
            mapRegion(DISP_DSI0_PHY_BASE, DISP_DSI_PHY_SPAN, c->dsi0_phy) &&
            mapRegion(DISP_DSI1_PHY_BASE, DISP_DSI_PHY_SPAN, c->dsi1_phy)) {
            c->mdss_mapped = true;
        }
    }
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return 0xffffffffu;
    return *reinterpret_cast<volatile uint32_t *>(r->va + off);
}

void dispWr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    auto *c = static_cast<DisplayCtx *>(vctx);
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || (uint64_t)off + 4u > r->len) return;
    *reinterpret_cast<volatile uint32_t *>(r->va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void dispUdelay(void *, uint32_t us) {
    IODelay(us);
}

void publishStats(const pipa_disp_state_t &st) {
    native_display_stage_done = st.stage_done;
    native_display_error      = st.last_error;
    native_display_stats[0]   = st.stage_done;
    native_display_stats[1]   = st.clocks_safe;
    native_display_stats[2]   = st.gcc_disp_ahb;
    native_display_stats[3]   = st.mdss_gdsc;
    native_display_stats[4]   = st.dispcc_ahb;
    native_display_stats[5]   = st.dpu_hw_ver;
    native_display_stats[6]   = st.dsi0_ver;
    native_display_stats[7]   = st.dsi1_ver;
    native_display_stats[8]   = st.active_hz;
    native_display_stats[9]   = st.active_vfp;
    native_display_stats[10]  = st.dsc_enabled;
    native_display_stats[11]  = st.panel_maker;
    native_display_stats[12]  = st.gpio_power_mask;
    native_display_stats[13]  = st.intf1_timing_en;
    native_display_stats[14]  = st.intf1_frame_count;
    native_display_stats[15]  = st.intf2_frame_count;

    snprintf(native_display_row, sizeof(native_display_row),
             "disp: stg=%u err=%d safe=%u gdsc=%08x dpu=%08x %ux%u@%uHz vfp=%u dsc=%u gp=%02x fc=%u zc=%u@%08x",
             st.stage_done, st.last_error, st.clocks_safe, st.mdss_gdsc,
             st.dpu_hw_ver, DISP_PANEL_WIDTH, DISP_PANEL_HEIGHT, st.active_hz,
             st.active_vfp, st.dsc_enabled, st.gpio_power_mask, st.intf1_frame_count,
             st.scanout_flushes, static_cast<uint32_t>(st.scanout_fb_pa & 0xffffffffULL));
}

void displayWorker(void *, wait_result_t) {
    uint32_t stage = 0u;
    uint32_t hz_arg = DISP_PERF_PRESET_HZ;
    uint32_t perf = 0u;
    PE_parse_boot_argn("pipa-display", &stage, sizeof(stage));
    int has_hz = PE_parse_boot_argn("pipa-display-hz", &hz_arg, sizeof(hz_arg)) != 0;
    PE_parse_boot_argn("pipa-perf", &perf, sizeof(perf));
    uint32_t hz = pipa_disp_resolve_target_hz(hz_arg, has_hz, perf != 0u);
    if (stage == 0u) return;
    if (stage > 4u) stage = 4u;

    // Always map GCC + DISPCC + TLMM first (100% SError-safe).
    if (!mapRegion(DISP_GCC_BASE, DISP_GCC_SIZE, gDisp.gcc) ||
        !mapRegion(DISP_DISPCC_BASE, DISP_DISPCC_SIZE, gDisp.dispcc) ||
        !mapRegion(DISP_TLMM_BASE, DISP_TLMM_SIZE, gDisp.tlmm)) {
        gDisp.state.last_error = -12;
        publishStats(gDisp.state);
        return;
    }

    pipa_disp_ops_t ops = {};
    ops.rd32   = dispRd32;
    ops.wr32   = dispWr32;
    ops.udelay = dispUdelay;
    ops.ctx    = &gDisp;

    pipa_disp_run_stage(stage, hz, &ops, &gDisp.state);
    publishStats(gDisp.state);

    if (gDisp.state.stage_done >= 4u) {
        PipaDisplayService *svc = new PipaDisplayService;
        if (svc && svc->init()) {
            svc->setName("PipaDisplay");
            svc->publish(gDisp.state);
            svc->registerService();
            gDisp.service = svc;
        } else if (svc) {
            svc->release();
        }
    }
}

}  // namespace

extern "C" void pipa_display_probe(void) {
    if (gDisp.started) return;
    uint32_t stage = 0u;
    if (!PE_parse_boot_argn("pipa-display", &stage, sizeof(stage)) || stage == 0u) return;
    gDisp.started = true;
    pipa_display_static_init();
    thread_t th = THREAD_NULL;
    if (kernel_thread_start(displayWorker, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
        thread_deallocate(th);
    }
}

extern "C" int pipa_display_set_refresh_hz(uint32_t hz) {
    if (!gDisp.started || !gDisp.state.clocks_safe) return -19;
    pipa_disp_ops_t ops = {};
    ops.rd32   = dispRd32;
    ops.wr32   = dispWr32;
    ops.udelay = dispUdelay;
    ops.ctx    = &gDisp;
    int rc = pipa_disp_apply_mode(&ops, &gDisp.state, hz);
    publishStats(gDisp.state);
    if (gDisp.service) gDisp.service->publish(gDisp.state);
    return rc;
}

extern "C" uint32_t pipa_display_get_refresh_hz(void) {
    return gDisp.state.active_hz;
}

extern "C" int pipa_display_present_phys(uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride) {
    if (!gDisp.started) return -19;
    if (!gDisp.state.clocks_safe || !gDisp.mdss_mapped) return -13;
    __asm__ volatile("dsb sy" ::: "memory");
    pipa_disp_ops_t ops = {};
    ops.rd32   = dispRd32;
    ops.wr32   = dispWr32;
    ops.udelay = dispUdelay;
    ops.ctx    = &gDisp;
    int rc = pipa_disp_present_phys(&ops, &gDisp.state, fb_pa, width, height, stride);
    if (rc == 0) {
        publishStats(gDisp.state);
        if (gDisp.service) gDisp.service->publish(gDisp.state);
    }
    return rc;
}
