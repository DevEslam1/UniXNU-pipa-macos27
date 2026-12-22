// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged Native SM8250 MDSS / DPU (SDE 6.0) + Dual-DSI NT36532 (60/90/120/144 Hz, DSC v1.1)
// driver for Xiaomi Pad 6 (pipa) under UniXNU (macOS 27 / iPadOS).
//
// Safety design:
//   - Default-off unless `pipa-display=<1..4>` is passed in kernel_args.
//   - Two-phase SError guard:
//       * Phase A: NEVER reads or writes DISPCC (0x0af00000) unless GCC_DISP_AHB_CLK is live.
//       * Phase B: NEVER maps or touches MDSS/DPU/DSI/DSI_PHY (0x0ae00000..0x0ae97000) unless
//         GCC DISP AHB + HF AXI + DISPCC MDSS_GDSC + DISP_CC_MDSS_AHB_CLK are all verified live.
//   - Continuous-splash handoff: when UEFI GOP + Dual-DSI video mode + INTF1/2 are already live,
//     preserves active 7nm PHYs/PLLs, panel DCS state, and GOP/GPU framebuffer scanout with zero
//     visual glitch while holding clocks, measuring live hardware refresh rate, reading panel ID,
//     and publishing the attached `PipaDisplay` IOService (with weak-linked `PipaBacklight` sync).
//   - Cold-init path: initializes 7nm Dual-DSI PHYs, DSI0/1 DMA DCS TX (guarded < 4 GiB), VESA
//     DSC v1.1 PPS, NT36532 timing, and DPU INTF1/2 when UEFI did not leave the panel active.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaDisplay.h"
extern "C" {
#include "DisplayBoard.h"
#include "Dpu6BackendBoard.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_display_static_init(void) __asm__("__GLOBAL__sub_I_PipaDisplay.cpp");

// Decoupled backlight coordination with PipaBacklight.cpp (always linked into libNativeLegacyDisplay.late.a; never touches LCD bias rails).
extern int pipa_backlight_set_power(int on);
extern IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                  uint32_t *readback, uint64_t *router) __attribute__((weak_import));

char native_display_row[160];
volatile uint32_t native_display_stats[16];
volatile int native_display_error;
volatile uint32_t native_display_stage_done;
}

class PipaDisplayService : public IOService {
    OSDeclareDefaultStructors(PipaDisplayService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    IOReturn setProperties(OSObject *properties) override;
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
    setU32("HandoffActive", st.handoff_active);
    setU32("DpuHwVersion", st.dpu_hw_ver);
    setU32("MdssHwVersion", st.mdss_hw_ver);
    setU32("Dsi0Version", st.dsi0_ver);
    setU32("Dsi1Version", st.dsi1_ver);
    setU32("Dsi0Ctrl", st.dsi0_ctrl);
    setU32("Dsi1Ctrl", st.dsi1_ctrl);
    setU32("Phy0Status", st.phy0_status);
    setU32("Phy1Status", st.phy1_status);
    setU32("Width", DISP_PANEL_WIDTH);
    setU32("Height", DISP_PANEL_HEIGHT);
    setU32("RefreshHz", st.active_hz);
    setU32("MeasuredHz", st.measured_hz);
    setU32("ActiveVfp", st.active_vfp);
    setU32("DscEnabled", st.dsc_enabled);
    setU32("PanelMaker", st.panel_maker);
    setU32("GpioPowerMask", st.gpio_power_mask);
    setU32("TeGpioCfg", st.te_gpio_cfg);
    setU32("Intf1TimingEn", st.intf1_timing_en);
    setU32("Intf2TimingEn", st.intf2_timing_en);
    setU32("Intf1FrameCount", st.intf1_frame_count);
    setU32("Intf2FrameCount", st.intf2_frame_count);
    setU32("PerfPreset120Hz", st.perf_preset_120hz);
    setU32("ScanoutFbPaLo", static_cast<uint32_t>(st.scanout_fb_pa & 0xffffffffULL));
    setU32("ScanoutStride", st.scanout_stride);
    setU32("ScanoutFlushes", st.scanout_flushes);
}

namespace {

// Plain POD region struct (no global C++ constructors in gDisp -> clean late-init staging).
struct Region {
    IOMemoryMap *map;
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
    IOBufferMemoryDescriptor *dcs_dma_desc;
    uint8_t *dcs_dma_va;
    uint64_t dcs_dma_pa;
    IOLock *lock;
    pipa_disp_state_t state;
    PipaDisplayService *service;
    bool mdss_mapped;
    bool started;
};

DisplayCtx gDisp = {};
volatile bool gVsyncIrqAttached = false;
volatile uint32_t gVsyncIrqCount = 0u;
volatile uint32_t gVsyncIrqStorm = 0u;
volatile uint32_t gVblankWanted = 0u;
volatile uint32_t gVblankFaulted = 0u;
volatile uint64_t gLastVblankAbs = 0ull;
void (*volatile gVblankCb)(void *) = nullptr;
void *volatile gVblankCtx = nullptr;

void vblankApplyHw(bool enable) {
    if (!gDisp.dpu.va || !gDisp.state.clocks_safe || !gDisp.mdss_mapped) return;
    uint32_t en = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN);
    if (enable) {
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_VSYNC;
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN) = en | DISP_DPU_INTR_INTF1_VSYNC;
    } else {
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN) = en & ~DISP_DPU_INTR_INTF1_VSYNC;
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_VSYNC;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

// Hardware MDSS/DPU VSync IRQ handler (GIC SPI 83 / INTID 115, SM8250 DPU 6.0 INTF1_VSYNC bit 27).
void dispVsyncIrq(void *) {
    if (!gDisp.dpu.va) return;
    const uint32_t st = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_STATUS);
    if (st & DISP_DPU_INTR_INTF1_VSYNC) {
        const uint64_t now = mach_absolute_time();
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_VSYNC;
        __asm__ volatile("dsb sy" ::: "memory");
        __atomic_store_n(&gLastVblankAbs, now, __ATOMIC_RELEASE);
        __atomic_add_fetch(&gVsyncIrqCount, 1u, __ATOMIC_RELAXED);
        gVsyncIrqStorm = 0u;
        thread_wakeup(event_t(&gVsyncIrqCount));
        void (*cb)(void *) = __atomic_load_n(&gVblankCb, __ATOMIC_ACQUIRE);
        if (cb) cb(__atomic_load_n(&gVblankCtx, __ATOMIC_ACQUIRE));
    } else if (++gVsyncIrqStorm > 100000u) {
        // Storm guard: mask INTF1 VSync if an unexpected level interrupt repeats without clearing.
        uint32_t en = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN);
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN) = en & ~DISP_DPU_INTR_INTF1_VSYNC;
        __asm__ volatile("dsb sy" ::: "memory");
        __atomic_store_n(&gVblankFaulted, 1u, __ATOMIC_RELEASE);
        gVsyncIrqAttached = false;
    }
}

bool mapRegion(uint64_t phys, uint64_t len, Region &out) {
    if (out.va) return true;
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    IOMemoryMap *m = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
    mem->release();
    if (!m) return false;
    uintptr_t va = static_cast<uintptr_t>(m->getVirtualAddress());
    if (!va) {
        m->release();
        return false;
    }
    out.map = m;
    out.va = va;
    out.len = len;
    return true;
}

bool gccAllowsDispcc(const DisplayCtx *c) {
    if (!c || !c->gcc.va) return false;
    uint32_t g_ahb = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DISP_GCC_DISP_AHB_CLK);
    return pipa_disp_gcc_safe_for_dispcc(g_ahb) != 0;
}

bool ensureMdssMapped(DisplayCtx *c) {
    if (!c || !c->gcc.va || !c->dispcc.va) return false;
    if (c->mdss_mapped) return true;
    if (!gccAllowsDispcc(c)) return false;
    uint32_t g_ahb = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DISP_GCC_DISP_AHB_CLK);
    uint32_t g_axi = *reinterpret_cast<volatile uint32_t *>(c->gcc.va + DISP_GCC_DISP_HF_AXI_CLK);
    uint32_t gdsc  = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DISP_CC_MDSS_GDSC);
    uint32_t d_ahb = *reinterpret_cast<volatile uint32_t *>(c->dispcc.va + DISP_CC_MDSS_AHB_CBCR);
    if (!pipa_disp_clocks_safe_for_mdss(g_ahb, g_axi, gdsc, d_ahb)) return false;
    if (mapRegion(DISP_MDSS_BASE, DISP_MDSS_SIZE, c->mdss) &&
        mapRegion(DISP_DPU_BASE, DISP_DPU_SIZE, c->dpu) &&
        mapRegion(DISP_DSI0_BASE, DISP_DSI_CTRL_SIZE, c->dsi0) &&
        mapRegion(DISP_DSI1_BASE, DISP_DSI_CTRL_SIZE, c->dsi1) &&
        mapRegion(DISP_DSI0_PHY_BASE, DISP_DSI_PHY_SPAN, c->dsi0_phy) &&
        mapRegion(DISP_DSI1_PHY_BASE, DISP_DSI_PHY_SPAN, c->dsi1_phy)) {
        c->mdss_mapped = true;
    }
    return c->mdss_mapped;
}

Region *selectRegion(DisplayCtx *c, int blk) {
    switch (blk) {
    case DISP_BLK_GCC:      return &c->gcc;
    case DISP_BLK_DISPCC:   return gccAllowsDispcc(c) ? &c->dispcc : nullptr;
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
    if (blk >= DISP_BLK_MDSS && !ensureMdssMapped(c)) return 0xffffffffu;
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || static_cast<uint64_t>(off) + 4u > r->len) return 0xffffffffu;
    return *reinterpret_cast<volatile uint32_t *>(r->va + off);
}

void dispWr32(void *vctx, int blk, uint32_t off, uint32_t val) {
    auto *c = static_cast<DisplayCtx *>(vctx);
    if (blk >= DISP_BLK_MDSS && !ensureMdssMapped(c)) return;
    Region *r = selectRegion(c, blk);
    if (!r || !r->va || static_cast<uint64_t>(off) + 4u > r->len) return;
    *reinterpret_cast<volatile uint32_t *>(r->va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void dispUdelay(void *, uint32_t us) {
    IODelay(us);
}

void cleanDcacheToPoc(const void *base, size_t bytes) {
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = static_cast<uintptr_t>(4u << ((ctr >> 16) & 15u));
    const uintptr_t end = reinterpret_cast<uintptr_t>(base) + bytes;
    for (uintptr_t at = reinterpret_cast<uintptr_t>(base) & ~(line - 1u); at < end; at += line) {
        __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

// Allocate a single < 4 GiB physically contiguous 4 KiB page for 32-bit DSI_DMA_BASE.
// Returns false cleanly when no physical memory below 4 GiB is available (never truncates a >4 GiB PA).
bool ensureDcsDmaBuffer(DisplayCtx *c) {
    if (c->dcs_dma_va && c->dcs_dma_pa && c->dcs_dma_pa <= 0xfffff000ULL) return true;
    if (c->dcs_dma_desc) return false;
    IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        4096u,
        0xfffff000ULL);
    if (!desc) return false;
    if (desc->prepare() != kIOReturnSuccess) {
        desc->release();
        return false;
    }
    IOByteCount segLen = 0;
    addr64_t pa = desc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
    uint8_t *va = static_cast<uint8_t *>(desc->getBytesNoCopy());
    if (!pa || !va || segLen < 4096u || (pa & 0xfffULL) != 0ULL || pa > 0xfffff000ULL) {
        desc->complete();
        desc->release();
        return false;
    }
    c->dcs_dma_desc = desc;
    c->dcs_dma_va = va;
    c->dcs_dma_pa = pa;
    return true;
}

// SM8250 Dual-DSI broadcast DCS command TX via DSI0 CMD DMA engine (dsi_host.c L2067-2085, L2241-2252).
int dispSendDcs(void *vctx, uint8_t dtype, const uint8_t *buf, size_t len) {
    auto *c = static_cast<DisplayCtx *>(vctx);
    if (!c || !ensureMdssMapped(c)) return -13;
    if (!buf || len == 0u || len > 512u) return -22;
    if (!ensureDcsDmaBuffer(c)) return -75;  // EOVERFLOW: no < 4 GiB DMA page available

    size_t pkt_len = 0u;
    if (dtype == DISP_MIPI_DSI_DCS_SHORT_WRITE ||
        dtype == DISP_MIPI_DSI_DCS_SHORT_WRITE_PARAM ||
        dtype == DISP_MIPI_DSI_COMPRESSION_MODE) {
        uint8_t d0 = buf[0];
        uint8_t d1 = (len > 1u) ? buf[1] : 0u;
        pkt_len = pipa_dsi_build_short_pkt(0u, dtype, d0, d1, c->dcs_dma_va);
    } else {
        pkt_len = pipa_dsi_build_long_pkt(0u, dtype, buf, len, c->dcs_dma_va, 4096u);
    }
    if (pkt_len == 0u) return -22;

    // 4-byte align DMA length and clean D-cache to PoC before hardware fetch.
    size_t dma_len = (pkt_len + 3u) & ~static_cast<size_t>(3u);
    for (size_t i = pkt_len; i < dma_len; ++i) c->dcs_dma_va[i] = 0u;
    cleanDcacheToPoc(c->dcs_dma_va, dma_len);

    uint32_t saved_ctrl0 = dispRd32(c, DISP_BLK_DSI0, DISP_DSI_CTRL);
    uint32_t saved_ctrl1 = dispRd32(c, DISP_BLK_DSI1, DISP_DSI_CTRL);
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_CTRL, saved_ctrl0 | DISP_DSI_CTRL_CMD_MODE_EN | DISP_DSI_CTRL_ENABLE);
    dispWr32(c, DISP_BLK_DSI1, DISP_DSI_CTRL, saved_ctrl1 | DISP_DSI_CTRL_CMD_MODE_EN | DISP_DSI_CTRL_ENABLE);
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_INTR_CTRL, DISP_DSI_INTR_CMD_DMA_DONE | DISP_DSI_INTR_ERROR);

    // Program both DSI0 (master) and DSI1 (slave) in broadcast mode, then trigger DSI0 DMA.
    uint32_t pa32 = static_cast<uint32_t>(c->dcs_dma_pa);
    dispWr32(c, DISP_BLK_DSI1, DISP_DSI_DMA_BASE, pa32);
    dispWr32(c, DISP_BLK_DSI1, DISP_DSI_DMA_LEN, static_cast<uint32_t>(dma_len));
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_DMA_BASE, pa32);
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_DMA_LEN, static_cast<uint32_t>(dma_len));
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_TRIG_DMA, 1u);

    int rc = -110;  // ETIMEDOUT
    for (int i = 0; i < 2000; ++i) {
        uint32_t isr = dispRd32(c, DISP_BLK_DSI0, DISP_DSI_INTR_CTRL);
        if ((isr & DISP_DSI_INTR_CMD_DMA_DONE) != 0u) {
            dispWr32(c, DISP_BLK_DSI0, DISP_DSI_INTR_CTRL, isr);
            rc = 0;
            break;
        }
        if ((isr & DISP_DSI_INTR_ERROR) != 0u) {
            dispWr32(c, DISP_BLK_DSI0, DISP_DSI_INTR_CTRL, isr);
            rc = -5;  // EIO
            break;
        }
        IODelay(10u);
    }

    dispWr32(c, DISP_BLK_DSI1, DISP_DSI_CTRL, saved_ctrl1);
    dispWr32(c, DISP_BLK_DSI0, DISP_DSI_CTRL, saved_ctrl0);
    return rc;
}

int dispReadMaker(void *vctx, uint8_t *maker_out) {
    if (!vctx || !maker_out) return -22;
    pipa_disp_ops_t ops = {};
    ops.rd32 = dispRd32;
    ops.ctx  = vctx;
    *maker_out = pipa_disp_read_panel_id_gpio(&ops);
    return 0;
}

pipa_disp_ops_t makeOps(DisplayCtx *c) {
    pipa_disp_ops_t ops = {};
    ops.rd32       = dispRd32;
    ops.wr32       = dispWr32;
    ops.udelay     = dispUdelay;
    ops.send_dcs   = dispSendDcs;
    ops.read_maker = dispReadMaker;
    ops.ctx        = c;
    return ops;
}

uint32_t measureLiveRefreshHz(DisplayCtx *c) {
    if (!c || !c->state.clocks_safe || !c->mdss_mapped) return 0u;
    uint32_t fc0 = dispRd32(c, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    uint64_t t0_ns = 0, t1_ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &t0_ns);
    IOSleep(200);
    uint32_t fc1 = dispRd32(c, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    absolutetime_to_nanoseconds(mach_absolute_time(), &t1_ns);
    c->state.intf1_frame_count = fc1;
    c->state.intf2_frame_count = dispRd32(c, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_FRAME_COUNT);
    if (t1_ns <= t0_ns || fc1 <= fc0) return 0u;
    uint64_t dt_ns = t1_ns - t0_ns;
    uint64_t df = static_cast<uint64_t>(fc1 - fc0);
    return static_cast<uint32_t>((df * 1000000000ULL + dt_ns / 2ULL) / dt_ns);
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
             "disp: stg=%u err=%d safe=%u ho=%u dpu=%08x %ux%u@%u(%u)Hz dsc=%u mk=%02x gp=%02x fc=%u/%u fb=%08x",
             st.stage_done, st.last_error, st.clocks_safe, st.handoff_active,
             st.dpu_hw_ver, DISP_PANEL_WIDTH, DISP_PANEL_HEIGHT, st.active_hz, st.measured_hz,
             st.dsc_enabled, st.panel_maker, st.gpio_power_mask,
             st.intf1_frame_count, st.intf2_frame_count,
             static_cast<uint32_t>(st.scanout_fb_pa & 0xffffffffULL));
}

int loadDisplayClass() {
    static int state = 0;
    if (state) return state > 0 ? 0 : state;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        state = -1;
        return state;
    }
    pipa_display_static_init();
    state = (OSMetaClass::postModLoad(handle) == kIOReturnSuccess) ? 1 : -2;
    return state > 0 ? 0 : state;
}

void displayWorker(void *, wait_result_t) {
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    uint32_t stage = 4u;
#else
    uint32_t stage = 0u;
#endif
    uint32_t hz_arg = DISP_PERF_PRESET_HZ;
    uint32_t perf = 0u;
    uint32_t dpu_vblank_arg = 0u;
    PE_parse_boot_argn("pipa-display", &stage, sizeof(stage));
    PE_parse_boot_argn("dpu-vblank", &dpu_vblank_arg, sizeof(dpu_vblank_arg));
    if (stage == 0u && dpu_vblank_arg != 0u) stage = 4u;
    int has_hz = PE_parse_boot_argn("pipa-display-hz", &hz_arg, sizeof(hz_arg)) != 0;
    PE_parse_boot_argn("pipa-perf", &perf, sizeof(perf));
    uint32_t hz = pipa_disp_resolve_target_hz(hz_arg, has_hz, perf != 0u);
    if (stage == 0u) return;
    if (stage > 4u) stage = 4u;

    gDisp.lock = IOLockAlloc();

    // Always map GCC + DISPCC + TLMM first (Phase-A guard prevents touching DISPCC unless GCC AHB is live).
    if (!mapRegion(DISP_GCC_BASE, DISP_GCC_SIZE, gDisp.gcc) ||
        !mapRegion(DISP_DISPCC_BASE, DISP_DISPCC_SIZE, gDisp.dispcc) ||
        !mapRegion(DISP_TLMM_BASE, DISP_TLMM_SIZE, gDisp.tlmm)) {
        gDisp.state.last_error = -12;
        publishStats(gDisp.state);
        return;
    }

    pipa_disp_ops_t ops = makeOps(&gDisp);
    if (gDisp.lock) IOLockLock(gDisp.lock);
    pipa_disp_run_stage(stage, hz, &ops, &gDisp.state);
    // If UEFI continuous-splash booted at 60/90 Hz and target is 60/90/120 Hz, upgrade via glitch-free DFPS.
    if (gDisp.state.stage_done >= 4u && gDisp.state.handoff_active &&
        gDisp.state.active_hz != hz && (hz == 60u || hz == 90u || hz == 120u)) {
        (void)pipa_disp_apply_dfps_handoff(&ops, &gDisp.state, hz);
    }
    if (gDisp.lock) IOLockUnlock(gDisp.lock);

    // On stage 4 with live hardware, sample actual INTF1 frame rate over 200 ms without disturbing scanout.
    if (gDisp.state.stage_done >= 4u && gDisp.state.clocks_safe && gDisp.mdss_mapped) {
        uint32_t meas = measureLiveRefreshHz(&gDisp);
        if (meas > 0u) gDisp.state.measured_hz = meas;

        // Hardware DPU VSync IRQ (`dpu-vblank=1` or legacy `pipa-display-irq=1`): phase-locked VSync pacing via GIC SPI 83 (INTID 115).
        uint32_t irq_arg = 0u;
        PE_parse_boot_argn("pipa-display-irq", &irq_arg, sizeof(irq_arg));
        if ((dpu_vblank_arg != 0u || irq_arg != 0u) && &armcpu_spi_attach != nullptr && gDisp.dpu.va) {
            // Mask and clear INTF1_VSYNC before attaching GIC SPI 83 so no stale level IRQ fires.
            vblankApplyHw(false);
            uint32_t readback = 0u;
            uint64_t router = ~0ULL;
            if (armcpu_spi_attach(DISP_MDSS_GIC_INTID, false, dispVsyncIrq, nullptr, &readback, &router) == kIOReturnSuccess) {
                gVsyncIrqAttached = true;
                // Arm immediately if legacy pipa-display-irq=1 or if GopFramebuffer already requested arming.
                if (irq_arg != 0u || __atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u) {
                    vblankApplyHw(true);
                }
                IOLog("PipaDisplay: hardware DPU VBlank IRQ attached (INTID %u, dpu-vblank=%u, readback=%x)\n",
                      DISP_MDSS_GIC_INTID, dpu_vblank_arg, readback);
            }
        }
    }

    publishStats(gDisp.state);
    IOLog("PipaDisplay: %s\n", native_display_row);
    IOLog("PipaDisplay: hw dsi0=%08x/%08x dsi1=%08x/%08x intf=%x/%x phy=%x/%x hsync=%08x vsync=%08x\n",
          gDisp.state.dsi0_ver, gDisp.state.dsi0_ctrl,
          gDisp.state.dsi1_ver, gDisp.state.dsi1_ctrl,
          gDisp.state.intf1_timing_en, gDisp.state.intf2_timing_en,
          gDisp.state.phy0_status, gDisp.state.phy1_status,
          gDisp.state.live_hsync_ctl, gDisp.state.live_vsync_period);

    if (gDisp.state.stage_done >= 4u) {
        int clsRc = loadDisplayClass();
        if (clsRc != 0) {
            IOLog("PipaDisplay: metaClass load failed (%d)\n", clsRc);
            return;
        }
        PipaDisplayService *svc = OSTypeAlloc(PipaDisplayService);
        IOService *parent = IOService::getPlatform();
        if (!parent) parent = IOService::getResourceService();
        if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
            svc->setName("PipaDisplay");
            svc->publish(gDisp.state);
            svc->registerService();
            gDisp.service = svc;
        } else {
            if (svc) svc->release();
        }
    }
}

}  // namespace

IOReturn PipaDisplayService::setProperties(OSObject *properties) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict) return kIOReturnBadArgument;

    if (OSBoolean *pwrObj = OSDynamicCast(OSBoolean, dict->getObject("power"))) {
        (void)pipa_backlight_set_power(pwrObj->isTrue() ? 1 : 0);
    }
    if (OSNumber *hzObj = OSDynamicCast(OSNumber, dict->getObject("refresh-hz"))) {
        int rc = pipa_display_set_refresh_hz(hzObj->unsigned32BitValue());
        return (rc == 0) ? kIOReturnSuccess : kIOReturnIOError;
    }
    return kIOReturnSuccess;
}

extern "C" void pipa_display_probe(void) {
    if (gDisp.started) return;
#if defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS
    uint32_t stage = 4u;
#else
    uint32_t stage = 0u;
#endif
    PE_parse_boot_argn("pipa-display", &stage, sizeof(stage));
    if (stage == 0u) return;
    gDisp.started = true;
    thread_t th = THREAD_NULL;
    if (kernel_thread_start(displayWorker, nullptr, &th) == KERN_SUCCESS && th != THREAD_NULL) {
        thread_deallocate(th);
    }
}

extern "C" int pipa_display_set_refresh_hz(uint32_t hz) {
    if (!gDisp.started || !gDisp.state.clocks_safe) return -19;
    if (gDisp.lock) IOLockLock(gDisp.lock);
    pipa_disp_ops_t ops = makeOps(&gDisp);
    int rc = (gDisp.state.handoff_active && (hz == 60u || hz == 90u || hz == 120u))
        ? pipa_disp_apply_dfps_handoff(&ops, &gDisp.state, hz)
        : pipa_disp_apply_mode(&ops, &gDisp.state, hz);
    publishStats(gDisp.state);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    if (gDisp.service) gDisp.service->publish(gDisp.state);
    return rc;
}

extern "C" uint32_t pipa_display_get_refresh_hz(void) {
    return gDisp.state.active_hz;
}

extern "C" int pipa_display_wait_vsync(uint32_t timeout_us) {
    if (!gDisp.started) return -19;
    if (!gDisp.state.clocks_safe || !gDisp.mdss_mapped) return -13;
    const uint32_t budget_us = timeout_us ? timeout_us : 20000u;
    if (gVsyncIrqAttached) {
        const uint32_t start_irq = gVsyncIrqCount;
        uint64_t deadline = 0ULL;
        clock_interval_to_deadline(budget_us, NSEC_PER_USEC, &deadline);
        while (gVsyncIrqCount == start_irq) {
            assert_wait_deadline(event_t(&gVsyncIrqCount), THREAD_UNINT, deadline);
            if (gVsyncIrqCount != start_irq) {
                clear_wait(current_thread(), THREAD_AWAKENED);
                return 0;
            }
            if (thread_block(THREAD_CONTINUE_NULL) == THREAD_TIMED_OUT) {
                return (gVsyncIrqCount != start_irq) ? 0 : -110;
            }
        }
        return 0;
    }
    pipa_disp_ops_t ops = makeOps(&gDisp);
    return pipa_disp_wait_vsync(&ops, &gDisp.state, budget_us);
}

extern "C" int pipa_display_present_phys(uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride) {
    if (!gDisp.started) return -19;
    if (!gDisp.state.clocks_safe || !gDisp.mdss_mapped) return -13;
    __asm__ volatile("dsb sy" ::: "memory");
    if (gDisp.lock) IOLockLock(gDisp.lock);
    const uint32_t prev_w = gDisp.state.scanout_width;
    const uint32_t prev_h = gDisp.state.scanout_height;
    const uint32_t prev_s = gDisp.state.scanout_stride;
    pipa_disp_ops_t ops = makeOps(&gDisp);
    int rc = pipa_disp_present_phys(&ops, &gDisp.state, fb_pa, width, height, stride);
    bool should_publish = false;
    if (rc == 0) {
        const uint32_t flushes = gDisp.state.scanout_flushes;
        // Avoid allocating 27 OSNumber IORegistry objects + snprintf on every 120 Hz swap:
        // publish only on first frame, geometry/stride change, or every 120 frames (~1 Hz).
        if (flushes == 1u || (flushes % 120u) == 0u ||
            width != prev_w || height != prev_h || stride != prev_s) {
            publishStats(gDisp.state);
            should_publish = true;
        }
    }
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    if (should_publish && gDisp.service) gDisp.service->publish(gDisp.state);
    return rc;
}

// Step 6: Clock-guarded SM8250 DPU v6.0 Direct Scanout, UBWC 4.0 & Native 10-bit XR10 backend
// Strictly opt-in (`dpu-scanout=2`, `dpu-ubwc=2`, `dpu-xr10=1`; default 0, zero extra board.toml bytes).
// Never touches 0x0ae01000 unless Phase A+B clocks are verified safe (`clocks_safe && mdss_mapped`).
static void dpu6_mmio_wr32(void *ctx, uint32_t off, uint32_t val) {
    Region *dpu = static_cast<Region *>(ctx);
    if (!dpu || !dpu->va || (uint64_t)off + 4ULL > dpu->len) return;
    volatile uint32_t *reg = reinterpret_cast<volatile uint32_t *>(dpu->va + off);
    *reg = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

// Preflight validator (does not touch MMIO; safe to call before programming SSPP/CTL).
extern "C" int pipa_display_dpu6_preflight_scanout(uint64_t fb_pa, uint32_t width, uint32_t height,
                                                   uint32_t stride, uint32_t fourcc,
                                                   int clocks_safe, int mdss_mapped) {
    unsigned scanout_arg = 0u, ubwc_arg = 0u, xr10_arg = 0u;
    PE_parse_boot_argn("dpu-scanout", &scanout_arg, sizeof(scanout_arg));
    PE_parse_boot_argn("dpu-ubwc", &ubwc_arg, sizeof(ubwc_arg));
    PE_parse_boot_argn("dpu-xr10", &xr10_arg, sizeof(xr10_arg));
    if (scanout_arg < 2u) return -1;
    if (!clocks_safe || !mdss_mapped) return -19;  // Refuse unguarded 0x0ae01000 access (zero SError)
    if (width == 0u || height == 0u || stride > DPU6_SSPP_MAX_STRIDE) return -22;
    if ((fb_pa & (DPU6_SSPP_ADDR_ALIGN - 1u)) != 0u || fb_pa > 0xffffffffULL) return -22;
    if (fourcc == DPU6_FMT_XR10 && !xr10_arg) return -22;
    if (ubwc_arg >= 2u && ((fb_pa & 0xFFFu) != 0u || (stride & 0xFFu) != 0u)) return -22;
    return 0;
}

// Clock-guarded SM8250 DPU v6.0 hardware scanout presenter:
// Programs INTF1/INTF2 panel format (8bpc vs 10bpc XR10), VIG0/VIG1 linear or UBWC 4.0 SSPP
// addresses/strides (SSPP_SRC0_ADDR=0x14, SRC2_ADDR=0x1c, YSTRIDE0=0x24, YSTRIDE1=0x28,
// UBWC_STATIC_CTRL=0x44=BIT(30) per Linux dpu_hw_sspp.c:329), and CTL0_FLUSH=0x3 at 0x01018.
extern "C" int pipa_display_dpu6_present_scanout(uint64_t fb_pa, uint32_t width, uint32_t height,
                                                 uint32_t stride, uint32_t fourcc,
                                                 const dpu6_ubwc_info_t *ubwc) {
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) {
        return -19;
    }
    int pre = pipa_display_dpu6_preflight_scanout(fb_pa, width, height, stride, fourcc,
                                                  gDisp.state.clocks_safe, gDisp.mdss_mapped);
    if (pre != 0) return pre;

    unsigned ubwc_arg = 0u, xr10_arg = 0u;
    PE_parse_boot_argn("dpu-ubwc", &ubwc_arg, sizeof(ubwc_arg));
    PE_parse_boot_argn("dpu-xr10", &xr10_arg, sizeof(xr10_arg));

    dpu6_guard_state_t guard = { 1u, 1u, 0u, 0u };
    dpu6_mmio_ops_t mmio = { dpu6_mmio_wr32, &gDisp.dpu };

    int ten_bit = (fourcc == DPU6_FMT_XR10 && xr10_arg != 0u) ? 1 : 0;
    if (ten_bit && !dpu6_validate_xr10_surface(fourcc, 1u, width, height, stride,
                                               (uint64_t)stride * (uint64_t)height)) {
        return -22;
    }

    if (gDisp.lock) IOLockLock(gDisp.lock);
    uint32_t intf_fmt = dpu6_select_intf_panel_format(ten_bit);
    int rc = dpu6_guarded_wr32(&guard, &mmio, DPU6_INTF1_OFF + DPU6_INTF_PANEL_FORMAT_REL, intf_fmt);
    if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, DPU6_INTF2_OFF + DPU6_INTF_PANEL_FORMAT_REL, intf_fmt);

    if (rc == 0 && ubwc && ubwc->active) {
        if (ubwc_arg < 2u || !dpu6_ubwc4_validate(ubwc, width, height)) {
            rc = -22;
        } else {
            uint64_t pixel_pa = fb_pa + ubwc->pixel_offset;
            if (pixel_pa > 0xffffffffULL) {
                rc = -75;
            } else {
                const uint32_t sspp_src2_addr = 0x01cu;
                const uint32_t sspp_ystride1  = 0x028u;
                const uint32_t sspp_ubwc_ctrl = 0x044u;
                const uint32_t ubwc4_rgb_ctrl = (1u << 30);  // Linux dpu_hw_sspp.c:329 (UBWC 4.0 RGB)
                const uint32_t pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
                for (int p = 0; p < 2 && rc == 0; ++p) {
                    rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + DPU6_SSPP_SRC_YSTRIDE0, ubwc->pixel_pitch);
                    if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + sspp_ystride1, ubwc->flag_pitch);
                    if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + DPU6_SSPP_SRC0_ADDR, (uint32_t)pixel_pa);
                    if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + sspp_src2_addr, (uint32_t)fb_pa);
                    if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + sspp_ubwc_ctrl, ubwc4_rgb_ctrl);
                }
                if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, DPU6_CTL0_FLUSH, DPU6_CTL_FLUSH_DUAL_VIG);
            }
        }
    } else if (rc == 0) {
        rc = dpu6_present_linear(&guard, &mmio, fb_pa, width, height, stride, 0);
    }
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    return rc;
}

// GopFramebuffer (NativeLegacyDisplay.cpp) hardware DPU VBlank IRQ hooks.
extern "C" int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
    uint32_t vblankEn = 0u, legacyIrq = 0u;
    PE_parse_boot_argn("dpu-vblank", &vblankEn, sizeof(vblankEn));
    PE_parse_boot_argn("pipa-display-irq", &legacyIrq, sizeof(legacyIrq));
    if (vblankEn == 0u && legacyIrq == 0u) return -19;
    __atomic_store_n(&gVblankCtx, ctx, __ATOMIC_RELEASE);
    __atomic_store_n(&gVblankCb, cb, __ATOMIC_RELEASE);
    return 0;
}

extern "C" void sheng_dpu_vblank_arm(bool enable) {
    const uint32_t want = enable ? 1u : 0u;
    const uint32_t prev = __atomic_exchange_n(&gVblankWanted, want, __ATOMIC_ACQ_REL);
    if (prev == want) return;
    if (gVsyncIrqAttached && __atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) == 0u) {
        vblankApplyHw(enable);
    }
}

extern "C" uint64_t sheng_dpu_vblank_last_abs(void) {
    return __atomic_load_n(&gLastVblankAbs, __ATOMIC_ACQUIRE);
}

// Display-standby wake fence and direct-scanout slot/UBWC hooks consumed by GopFramebuffer (NativeLegacyDisplay.cpp).
static volatile uint32_t gDisplayStandbyOff = 0u;
static volatile uint32_t gDisplayWaking = 0u;
static volatile uint64_t gScanoutSlotPa[4] = {};

extern "C" void sheng_display_standby_notify(bool off) {
    const uint32_t next = off ? 1u : 0u;
    const uint32_t prev = __atomic_exchange_n(&gDisplayStandbyOff, next, __ATOMIC_ACQ_REL);
    if (prev == next) return;
    if (off) {
        sheng_dpu_vblank_arm(false);
    } else {
        __atomic_store_n(&gDisplayWaking, 1u, __ATOMIC_RELEASE);
        if (gVsyncIrqAttached && __atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u &&
            __atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) == 0u) {
            vblankApplyHw(true);
        }
        __atomic_store_n(&gDisplayWaking, 0u, __ATOMIC_RELEASE);
    }
}

extern "C" void sheng_display_standby_wait_awake(void) {
    for (unsigned i = 0; i < 200u && __atomic_load_n(&gDisplayWaking, __ATOMIC_ACQUIRE) != 0u; ++i) {
        IODelay(50u);
    }
}

extern "C" void native_dpu_set_scanout_slot(unsigned slot, uint64_t pa) {
    if (slot < 4u) {
        __atomic_store_n(&gScanoutSlotPa[slot], pa, __ATOMIC_RELEASE);
    }
}

extern "C" bool native_dpu_ubwc_ready(void) {
    unsigned ubwc_arg = 0u;
    PE_parse_boot_argn("dpu-ubwc", &ubwc_arg, sizeof(ubwc_arg));
    return (ubwc_arg >= 2u) && gDisp.mdss_mapped && gDisp.state.clocks_safe &&
           (__atomic_load_n(&gDisplayStandbyOff, __ATOMIC_ACQUIRE) == 0u);
}
