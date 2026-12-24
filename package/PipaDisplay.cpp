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
#include "Dpu6MultiLayerBoard.h"
}

#if defined(__has_include)
#if __has_include("ArmSmmu4KProgram.h")
#include "ArmSmmu4K.h"
#include "ArmSmmu4KContext.h"
#include "ArmSmmu4KProgram.h"
#define PIPA_DPU6_HAS_SMMU_KIT 1
#else
#define PIPA_DPU6_HAS_SMMU_KIT 0
#endif
#if __has_include("NativeDpuBackend.h")
#include "NativeDpuBackend.h"
#define PIPA_DPU6_HAS_BACKEND_ABI 1
#else
#define PIPA_DPU6_HAS_BACKEND_ABI 0
#endif
#else
#define PIPA_DPU6_HAS_SMMU_KIT 0
#define PIPA_DPU6_HAS_BACKEND_ABI 0
#endif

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
extern uintptr_t native_mdss_smmu_window(void) __attribute__((weak_import));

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
    uint32_t last_intf_fmt;
    bool last_ten_bit;
    bool last_ten_bit_valid;
    uint32_t saved_linear_unpack[2];
    bool saved_linear_unpack_valid;
    bool last_was_ubwc;
    bool mdss_mapped;
    bool started;
};

DisplayCtx gDisp = {};
volatile bool gVsyncIrqAttached = false;
volatile uint32_t gVsyncIrqCount = 0u;
volatile uint32_t gLastFlipFrameCount = 0u;
volatile uint32_t gFlipPendingLatch = 0u;
volatile uint32_t gLastFlipFlushMask = DPU6_CTL_FLUSH_DUAL_VIG;
volatile uint32_t gFlipIrqArmed = 0u;
volatile uint32_t gLastFlipVsyncIrq = 0u;
volatile uint64_t gLastLatchConfirmAbs = 0ULL;
static uint32_t gCachedDpuScanout = 0u;
static uint32_t gCachedDpuUbwc = 0u;
static uint32_t gCachedDpuXr10 = 0u;
static uint32_t gCachedDpuLayers = DPU6_ML_MAX_LAYERS;
static volatile uint32_t gCachedDpuArgsLoaded = 0u;

static inline void loadCachedDpuBootArgs(bool forceReload = false) {
    if (!forceReload && __atomic_load_n(&gCachedDpuArgsLoaded, __ATOMIC_ACQUIRE) != 0u) return;
    unsigned scanout = 0u, ubwc = 0u, xr10 = 0u, caFb8bit = 0u;
    unsigned layers = DPU6_ML_MAX_LAYERS;
    PE_parse_boot_argn("dpu-scanout", &scanout, sizeof(scanout));
    PE_parse_boot_argn("dpu-ubwc", &ubwc, sizeof(ubwc));
    PE_parse_boot_argn("dpu-xr10", &xr10, sizeof(xr10));
    PE_parse_boot_argn("ca-fb-8bit", &caFb8bit, sizeof(caFb8bit));
    if (caFb8bit != 0u) xr10 = 0u;
    PE_parse_boot_argn("dpu-layers", &layers, sizeof(layers));
    if (layers < 1u) layers = 1u;
    if (layers > DPU6_ML_MAX_LAYERS) layers = DPU6_ML_MAX_LAYERS;
    gCachedDpuScanout = scanout;
    gCachedDpuUbwc = ubwc;
    gCachedDpuXr10 = xr10;
    gCachedDpuLayers = layers;
    __atomic_store_n(&gCachedDpuArgsLoaded, 1u, __ATOMIC_RELEASE);
}
volatile uint32_t gVsyncIrqStorm = 0u;
volatile uint32_t gVblankWanted = 0u;
volatile uint32_t gVblankFaulted = 0u;
volatile uint32_t gVblankRegCount = 0u;
volatile uint32_t gVblankArmCount = 0u;
volatile uint32_t gVblankLastUnexpSt = 0u;
volatile uint64_t gLastVblankAbs = 0ull;
void (*volatile gVblankCb)(void *) = nullptr;
void *volatile gVblankCtx = nullptr;
static IOSimpleLock *gVblankIntrLock = nullptr;

static inline void vblankIntrEnModify(uint32_t setBits, uint32_t clearBits) {
    IOInterruptState istate = 0;
    if (gVblankIntrLock) istate = IOSimpleLockLockDisableInterrupt(gVblankIntrLock);
    uint32_t en = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN);
    *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_EN) = (en & ~clearBits) | setBits;
    __asm__ volatile("dsb sy" ::: "memory");
    if (gVblankIntrLock) IOSimpleLockUnlockEnableInterrupt(gVblankIntrLock, istate);
}

void vblankApplyHw(bool enable) {
    if (!gDisp.dpu.va || !gDisp.state.clocks_safe || !gDisp.mdss_mapped) return;
    if (enable) {
        // Clear any stale INTF1_VSYNC edge unless a flip is pending AND fc already advanced.
        const uint32_t pending = __atomic_load_n(&gFlipPendingLatch, __ATOMIC_ACQUIRE);
        const uint32_t fc_now = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
        const uint32_t fc_flip = __atomic_load_n(&gLastFlipFrameCount, __ATOMIC_ACQUIRE);
        if (dpu6_vblank_should_clear_on_arm(pending, fc_now, fc_flip) != 0) {
            *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_VSYNC;
        }
        vblankIntrEnModify(DISP_DPU_INTR_INTF1_VSYNC, 0u);
    } else {
        vblankIntrEnModify(0u, DISP_DPU_INTR_INTF1_VSYNC);
        *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_VSYNC;
        __atomic_store_n(&gFlipIrqArmed, 0u, __ATOMIC_RELEASE);
        __asm__ volatile("dsb sy" ::: "memory");
    }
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
        __atomic_add_fetch(&gVsyncIrqCount, 1u, __ATOMIC_RELEASE);
        if (__atomic_load_n(&gFlipPendingLatch, __ATOMIC_ACQUIRE) != 0u) {
            const uint32_t flush = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_CTL0_FLUSH);
            if (dpu6_ctl_flush_latched_mask(flush, __atomic_load_n(&gLastFlipFlushMask, __ATOMIC_ACQUIRE)) != 0) {
                const uint32_t fc = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
                if (fc != __atomic_load_n(&gLastFlipFrameCount, __ATOMIC_ACQUIRE)) {
                    __atomic_store_n(&gLastLatchConfirmAbs, now, __ATOMIC_RELEASE);
                    __atomic_store_n(&gFlipPendingLatch, 0u, __ATOMIC_RELEASE);
                    if (dpu6_should_disarm_vsync_after_latch(
                            __atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE),
                            __atomic_load_n(&gFlipIrqArmed, __ATOMIC_ACQUIRE)) != 0) {
                        vblankIntrEnModify(0u, DISP_DPU_INTR_INTF1_VSYNC);
                        __atomic_store_n(&gFlipIrqArmed, 0u, __ATOMIC_RELEASE);
                    }
                }
            }
        }
        gVsyncIrqStorm = 0u;
        thread_wakeup(event_t(&gVsyncIrqCount));
        void (*cb)(void *) = __atomic_load_n(&gVblankCb, __ATOMIC_ACQUIRE);
        if (cb) cb(__atomic_load_n(&gVblankCtx, __ATOMIC_ACQUIRE));
    } else {
        __atomic_store_n(&gVblankLastUnexpSt, st, __ATOMIC_RELAXED);
        if (++gVsyncIrqStorm > 100000u) {
        // Storm guard: mask INTF1 VSync if an unexpected level interrupt repeats without clearing.
        vblankIntrEnModify(0u, DISP_DPU_INTR_INTF1_VSYNC);
            __atomic_store_n(&gVblankFaulted, 1u, __ATOMIC_RELEASE);
            gVsyncIrqAttached = false;
        }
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

volatile uint32_t gDpu6InitDone = 0u;
void dpu6DirectScanoutInit(void);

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
    if (!gVblankIntrLock) gVblankIntrLock = IOSimpleLockAlloc();

    // Always map GCC + DISPCC + TLMM first (Phase-A guard prevents touching DISPCC unless GCC AHB is live).
    if (!mapRegion(DISP_GCC_BASE, DISP_GCC_SIZE, gDisp.gcc) ||
        !mapRegion(DISP_DISPCC_BASE, DISP_DISPCC_SIZE, gDisp.dispcc) ||
        !mapRegion(DISP_TLMM_BASE, DISP_TLMM_SIZE, gDisp.tlmm)) {
        gDisp.state.last_error = -12;
        publishStats(gDisp.state);
        __atomic_store_n(&gDpu6InitDone, 1u, __ATOMIC_RELEASE);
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

    // Bring up SM8250 apps_smmu CB4 direct-scanout bridge + NativeDpuBackendOps BEFORE
    // the 200 ms refresh-rate sample so NativeLegacyDisplay::startDirect() never races.
    if (gDisp.state.stage_done >= 4u && gDisp.state.clocks_safe && gDisp.mdss_mapped) {
        dpu6DirectScanoutInit();
    }
    __atomic_store_n(&gDpu6InitDone, 1u, __ATOMIC_RELEASE);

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
    int rc = (gDisp.state.handoff_active && (hz == 60u || hz == 90u || hz == 120u || hz == 144u))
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

static uint32_t dpu6_mmio_rd32(void *ctx, uint32_t off) {
    Region *dpu = static_cast<Region *>(ctx);
    if (!dpu || !dpu->va || (uint64_t)off + 4ULL > dpu->len) return 0u;
    volatile uint32_t *reg = reinterpret_cast<volatile uint32_t *>(dpu->va + off);
    uint32_t val = *reg;
    __asm__ volatile("dsb sy" ::: "memory");
    return val;
}

// Preflight validator (does not touch MMIO; safe to call before programming SSPP/CTL).
extern "C" int pipa_display_dpu6_preflight_scanout(uint64_t fb_pa, uint32_t width, uint32_t height,
                                                   uint32_t stride, uint32_t fourcc,
                                                   int clocks_safe, int mdss_mapped) {
    loadCachedDpuBootArgs();
    const unsigned scanout_arg = gCachedDpuScanout;
    const unsigned ubwc_arg = gCachedDpuUbwc;
    const unsigned xr10_arg = gCachedDpuXr10;
    if (scanout_arg < 2u) return -1;
    if (!clocks_safe || !mdss_mapped) return -19;  // Refuse unguarded 0x0ae01000 access (zero SError)
    if (width == 0u || height == 0u || stride > DPU6_SSPP_MAX_STRIDE) return -22;
    if ((fb_pa & (DPU6_SSPP_ADDR_ALIGN - 1u)) != 0u || fb_pa > 0xffffffffULL) return -22;
    if (dpu6_is_xr10_format(fourcc) && !xr10_arg) return -22;
    (void)ubwc_arg;  // UBWC 4 KiB/256 B alignment is enforced on UBWC-active frames, not linear 7200B fallback
    return 0;
}

namespace {
volatile uint32_t gUbwcModeFlips = 0u;
}  // namespace

// Clock-guarded SM8250 DPU v6.0 hardware scanout presenter:
// Programs INTF1/INTF2 panel format (8bpc vs 10bpc XR10), VIG0/VIG1 linear or UBWC 4.0 SSPP
// addresses/strides (SSPP_SRC0_ADDR=0x14, SRC2_ADDR=0x1c, YSTRIDE0=0x24, YSTRIDE1=0x28,
// UBWC_STATIC_CTRL=0x44=BIT(30) per Linux dpu_hw_sspp.c:329), and CTL0_FLUSH=0x3 at 0x01018.
static int pipa_display_dpu6_present_scanout_locked(uint64_t fb_pa, uint32_t width, uint32_t height,
                                                    uint32_t stride, uint32_t fourcc,
                                                    const dpu6_ubwc_info_t *ubwc) {
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) {
        return -19;
    }
    int pre = pipa_display_dpu6_preflight_scanout(fb_pa, width, height, stride, fourcc,
                                                  gDisp.state.clocks_safe, gDisp.mdss_mapped);
    if (pre != 0) return pre;

    loadCachedDpuBootArgs();
    const unsigned ubwc_arg = gCachedDpuUbwc;
    const unsigned xr10_arg = gCachedDpuXr10;

    dpu6_guard_state_t guard = { 1u, 1u, 0u, 0u };
    dpu6_mmio_ops_t mmio = { dpu6_mmio_wr32, &gDisp.dpu, dpu6_mmio_rd32 };

    int ten_bit = (dpu6_is_xr10_format(fourcc) && xr10_arg != 0u) ? 1 : 0;
    if (ten_bit && !dpu6_validate_xr10_surface(fourcc, 1u, width, height, stride,
                                               (uint64_t)stride * (uint64_t)height)) {
        return -22;
    }
    int rc = 0;
    const bool want_ten_bit = (ten_bit != 0);
    if (want_ten_bit || (gDisp.last_ten_bit_valid && gDisp.last_ten_bit != want_ten_bit)) {
        uint32_t intf_fmt = dpu6_select_intf_panel_format(ten_bit);
        if (!gDisp.last_ten_bit_valid || gDisp.last_ten_bit != want_ten_bit || intf_fmt != gDisp.last_intf_fmt) {
            uint32_t sspp_fmt = dpu6_select_sspp_format(ten_bit);
            uint32_t sspp_unpack = dpu6_select_sspp_unpack(ten_bit);
            rc = dpu6_guarded_wr32(&guard, &mmio, DPU6_INTF1_OFF + DPU6_INTF_PANEL_FORMAT_REL, intf_fmt);
            if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, DPU6_INTF2_OFF + DPU6_INTF_PANEL_FORMAT_REL, intf_fmt);
            const uint32_t vig_pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
            for (int p = 0; p < 2 && rc == 0; ++p) {
                rc = dpu6_guarded_wr32(&guard, &mmio, vig_pipes[p] + DPU6_SSPP_SRC_FORMAT, sspp_fmt);
                if (rc == 0) rc = dpu6_guarded_wr32(&guard, &mmio, vig_pipes[p] + DPU6_SSPP_SRC_UNPACK_PATTERN, sspp_unpack);
            }
            if (rc == 0) {
                pipa_disp_ops_t dops = makeOps(&gDisp);
                if (dops.send_dcs) {
                    uint8_t pps[DISP_DSC_PPS_BYTES];
                    if (ten_bit) pipa_disp_pack_nt36532_pps_10bpc(pps);
                    else pipa_disp_pack_nt36532_pps(pps);
                    (void)dops.send_dcs(dops.ctx, DISP_MIPI_DSI_PPS_TX, pps, sizeof(pps));
                }
                gDisp.last_intf_fmt = intf_fmt;
                gDisp.last_ten_bit = want_ten_bit;
                gDisp.last_ten_bit_valid = true;
            }
        }
    }

    if (rc == 0 && ubwc && ubwc->active) {
        if (ubwc_arg < 2u) {
            rc = -22;
        } else {
            const uint32_t pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
            if (!gDisp.saved_linear_unpack_valid) {
                uint32_t u0 = 0u, u1 = 0u;
                if (dpu6_guarded_rd32(&guard, &mmio, pipes[0] + DPU6_SSPP_SRC_UNPACK_PATTERN, &u0) == 0 &&
                    dpu6_guarded_rd32(&guard, &mmio, pipes[1] + DPU6_SSPP_SRC_UNPACK_PATTERN, &u1) == 0) {
                    gDisp.saved_linear_unpack[0] = u0;
                    gDisp.saved_linear_unpack[1] = u1;
                    gDisp.saved_linear_unpack_valid = true;
                }
            }
            const uint32_t u0 = gDisp.saved_linear_unpack_valid ? dpu6_swap_rb_unpack(gDisp.saved_linear_unpack[0]) : 0u;
            const uint32_t u1 = gDisp.saved_linear_unpack_valid ? dpu6_swap_rb_unpack(gDisp.saved_linear_unpack[1]) : 0u;
            if (rc == 0) rc = dpu6_present_ubwc4_ex(&guard, &mmio, fb_pa, width, height, ubwc,
                                                    gDisp.last_was_ubwc ? 1 : 0,
                                                    gDisp.saved_linear_unpack_valid ? 1 : 0,
                                                    u0, u1);
            if (rc == 0) {
                if (!gDisp.last_was_ubwc) __atomic_fetch_add(&gUbwcModeFlips, 1u, __ATOMIC_RELAXED);
                gDisp.last_was_ubwc = true;
            }
        }
    } else if (rc == 0) {
        if (gDisp.last_was_ubwc) {
            const uint32_t pipes[2] = { DPU6_VIG0_OFF, DPU6_VIG1_OFF };
            if (gDisp.saved_linear_unpack_valid) {
                for (int p = 0; p < 2 && rc == 0; ++p) {
                    rc = dpu6_guarded_wr32(&guard, &mmio, pipes[p] + DPU6_SSPP_SRC_UNPACK_PATTERN,
                                           gDisp.saved_linear_unpack[p]);
                }
            }
            if (rc == 0) rc = dpu6_clear_ubwc_ctrl(&guard, &mmio);
            if (rc == 0) {
                __atomic_fetch_add(&gUbwcModeFlips, 1u, __ATOMIC_RELAXED);
                gDisp.last_was_ubwc = false;
            }
        }
        if (rc == 0) rc = dpu6_present_linear(&guard, &mmio, fb_pa, width, height, stride, 0);
    }
    return rc;
}

extern "C" int pipa_display_dpu6_present_scanout(uint64_t fb_pa, uint32_t width, uint32_t height,
                                                 uint32_t stride, uint32_t fourcc,
                                                 const dpu6_ubwc_info_t *ubwc) {
    if (gDisp.lock) IOLockLock(gDisp.lock);
    const int rc = pipa_display_dpu6_present_scanout_locked(fb_pa, width, height, stride, fourcc, ubwc);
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
    __atomic_add_fetch(&gVblankRegCount, 1u, __ATOMIC_RELAXED);
    return 0;
}

extern "C" void sheng_dpu_vblank_arm(bool enable) {
    const uint32_t want = enable ? 1u : 0u;
    if (want) __atomic_add_fetch(&gVblankArmCount, 1u, __ATOMIC_RELAXED);
    const uint32_t prev = __atomic_exchange_n(&gVblankWanted, want, __ATOMIC_ACQ_REL);
    if (prev == want) return;
    if (gVsyncIrqAttached && __atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) == 0u) {
        vblankApplyHw(enable);
    }
}

extern "C" uint64_t sheng_dpu_vblank_last_abs(void) {
    return __atomic_load_n(&gLastVblankAbs, __ATOMIC_ACQUIRE);
}

extern "C" void pipa_dpu_vblank_telemetry(uint32_t *irqs, uint32_t *arms, uint32_t *wanted,
                                          uint32_t *reg, uint32_t *faulted,
                                          uint32_t *last_unexp_st, uint64_t *last_abs) {
    if (irqs)          *irqs          = __atomic_load_n(&gVsyncIrqCount, __ATOMIC_RELAXED);
    if (arms)          *arms          = __atomic_load_n(&gVblankArmCount, __ATOMIC_RELAXED);
    if (wanted)        *wanted        = __atomic_load_n(&gVblankWanted, __ATOMIC_RELAXED);
    if (reg)           *reg           = __atomic_load_n(&gVblankRegCount, __ATOMIC_RELAXED);
    if (faulted)       *faulted       = __atomic_load_n(&gVblankFaulted, __ATOMIC_RELAXED);
    if (last_unexp_st) *last_unexp_st = __atomic_load_n(&gVblankLastUnexpSt, __ATOMIC_RELAXED);
    if (last_abs)      *last_abs      = __atomic_load_n(&gLastVblankAbs, __ATOMIC_RELAXED);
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

// End-to-end UBWC 4.0 companion registry (NativeAdrenoUserClient <-> GopFramebuffer <-> SM8250 DPU v6.0).
namespace {
constexpr unsigned kUbwcCompSlots = 16u;
struct UbwcCompanionEntry {
    bool valid;
    uint64_t anchor_pa;
    IOMemoryDescriptor *comp_desc;
    uint32_t pixel_offset;
    uint32_t pixel_pitch;
    uint32_t flag_pitch;
    uint32_t total_bytes;
    uint64_t seq;
};
IOLock *gUbwcCompLock = nullptr;
UbwcCompanionEntry gUbwcComp[kUbwcCompSlots] = {};
uint64_t gUbwcCompSeq = 0u;
volatile uint32_t gUbwcCompActive = 0u;
volatile uint32_t gUbwcCompPairedLogged = 0u;
volatile uint32_t gUbwcPresentLogged = 0u;
volatile uint32_t gFlipSameFcBlocks = 0u;
volatile uint32_t gUbwcErrCount = 0u;
volatile uint32_t gUbwcErrLogged = 0u;
volatile uint32_t gDiagPresentTotal = 0u;
volatile uint32_t gDiagPresentUbwc = 0u;
volatile uint32_t gDiagPresentLin = 0u;
volatile uint32_t gDiagCompNotes = 0u;
volatile uint32_t gDiagCompClears = 0u;
volatile uint32_t gDiagClearsFree = 0u;
volatile uint32_t gDiagClearsDpuq = 0u;
volatile uint32_t gDiagClearsByDesc = 0u;
volatile uint32_t gDiagClearLogged = 0u;
volatile uint32_t gDiagPollCalls = 0u;
volatile uint32_t gDiagPollFlushBusy = 0u;
volatile uint32_t gDiagUnderruns = 0u;
volatile uint32_t gDiagIovaMask = 0u;
}  // namespace

extern "C" void pipa_dpu_note_ubwc_companion(uint64_t anchor_pa, IOMemoryDescriptor *comp_desc,
                                             uint32_t pixel_offset, uint32_t pixel_pitch,
                                             uint32_t flag_pitch, uint32_t total_bytes) {
    anchor_pa &= ~UINT64_C(0xFFF);
    if (!anchor_pa || !comp_desc || !total_bytes || !gUbwcCompLock) return;

    IOMemoryDescriptor *old_desc = nullptr;
    IOLockLock(gUbwcCompLock);
    int slot = -1;
    int free_slot = -1;
    int oldest_slot = 0;
    uint64_t oldest_seq = UINT64_MAX;
    for (unsigned i = 0; i < kUbwcCompSlots; ++i) {
        if (gUbwcComp[i].valid && gUbwcComp[i].anchor_pa == anchor_pa) {
            slot = static_cast<int>(i);
            break;
        }
        if (!gUbwcComp[i].valid && free_slot < 0) free_slot = static_cast<int>(i);
        if (gUbwcComp[i].valid && gUbwcComp[i].seq < oldest_seq) {
            oldest_seq = gUbwcComp[i].seq;
            oldest_slot = static_cast<int>(i);
        }
    }
    if (slot < 0) slot = (free_slot >= 0) ? free_slot : oldest_slot;
    if (gUbwcComp[slot].valid) {
        old_desc = gUbwcComp[slot].comp_desc;
    } else {
        __atomic_fetch_add(&gUbwcCompActive, 1u, __ATOMIC_RELEASE);
    }
    comp_desc->retain();
    gUbwcComp[slot].valid = true;
    gUbwcComp[slot].anchor_pa = anchor_pa;
    gUbwcComp[slot].comp_desc = comp_desc;
    gUbwcComp[slot].pixel_offset = pixel_offset;
    gUbwcComp[slot].pixel_pitch = pixel_pitch;
    gUbwcComp[slot].flag_pitch = flag_pitch;
    gUbwcComp[slot].total_bytes = total_bytes;
    gUbwcComp[slot].seq = ++gUbwcCompSeq;
    IOLockUnlock(gUbwcCompLock);

    if (old_desc) old_desc->release();
    __atomic_fetch_add(&gDiagCompNotes, 1u, __ATOMIC_RELAXED);
    if (__atomic_exchange_n(&gUbwcCompPairedLogged, 1u, __ATOMIC_RELAXED) == 0u) {
        IOLog("PipaDisplay: UBWC4 companion paired anchor=0x%llx off=%u pitch=%u fpitch=%u bytes=%u\n",
              (unsigned long long)anchor_pa, pixel_offset, pixel_pitch, flag_pitch, total_bytes);
    }
}

extern "C" void pipa_dpu_clear_ubwc_companion_reason(uint64_t anchor_pa, uint32_t reason) {
    anchor_pa &= ~UINT64_C(0xFFF);
    if (!anchor_pa || !gUbwcCompLock) return;
    if (__atomic_load_n(&gUbwcCompActive, __ATOMIC_ACQUIRE) == 0u) return;

    IOMemoryDescriptor *old_desc = nullptr;
    IOLockLock(gUbwcCompLock);
    for (unsigned i = 0; i < kUbwcCompSlots; ++i) {
        if (gUbwcComp[i].valid && gUbwcComp[i].anchor_pa == anchor_pa) {
            old_desc = gUbwcComp[i].comp_desc;
            gUbwcComp[i] = {};
            __atomic_fetch_sub(&gUbwcCompActive, 1u, __ATOMIC_RELEASE);
            break;
        }
    }
    IOLockUnlock(gUbwcCompLock);
    if (old_desc) {
        __atomic_fetch_add(&gDiagCompClears, 1u, __ATOMIC_RELAXED);
        if (reason == 1u) __atomic_fetch_add(&gDiagClearsFree, 1u, __ATOMIC_RELAXED);
        else if (reason == 2u) __atomic_fetch_add(&gDiagClearsDpuq, 1u, __ATOMIC_RELAXED);
        if (__atomic_fetch_add(&gDiagClearLogged, 1u, __ATOMIC_RELAXED) < 4u) {
            IOLog("PipaDisplay: UBWC4 companion cleared anchor=0x%llx reason=%u\n",
                  (unsigned long long)anchor_pa, reason);
        }
        old_desc->release();
    }
}

extern "C" void pipa_dpu_clear_ubwc_companion(uint64_t anchor_pa) {
    pipa_dpu_clear_ubwc_companion_reason(anchor_pa, 0u);
}

extern "C" void pipa_dpu_clear_ubwc_companion_by_desc(const IOMemoryDescriptor *comp_desc) {
    if (!comp_desc || !gUbwcCompLock) return;
    if (__atomic_load_n(&gUbwcCompActive, __ATOMIC_ACQUIRE) == 0u) return;

    IOMemoryDescriptor *to_release[kUbwcCompSlots] = {};
    unsigned release_count = 0u;
    IOLockLock(gUbwcCompLock);
    for (unsigned i = 0; i < kUbwcCompSlots; ++i) {
        if (gUbwcComp[i].valid && gUbwcComp[i].comp_desc == comp_desc) {
            to_release[release_count++] = gUbwcComp[i].comp_desc;
            gUbwcComp[i] = {};
            __atomic_fetch_sub(&gUbwcCompActive, 1u, __ATOMIC_RELEASE);
        }
    }
    IOLockUnlock(gUbwcCompLock);
    if (release_count) {
        __atomic_fetch_add(&gDiagClearsByDesc, release_count, __ATOMIC_RELAXED);
        if (__atomic_fetch_add(&gDiagClearLogged, 1u, __ATOMIC_RELAXED) < 4u) {
            IOLog("PipaDisplay: UBWC4 companion cleared by_desc count=%u\n", release_count);
        }
    }
    for (unsigned i = 0; i < release_count; ++i) {
        if (to_release[i]) to_release[i]->release();
    }
}

extern "C" bool native_dpu_retain_ubwc_companion(uint64_t anchor_pa,
                                                 IOMemoryDescriptor **out_comp,
                                                 uint32_t *out_total_bytes,
                                                 uint32_t *out_pixel_offset,
                                                 uint32_t *out_pixel_pitch,
                                                 uint32_t *out_flag_pitch) {
    anchor_pa &= ~UINT64_C(0xFFF);
    if (!anchor_pa || !out_comp || !gUbwcCompLock) return false;
    if (__atomic_load_n(&gUbwcCompActive, __ATOMIC_ACQUIRE) == 0u) return false;

    IOMemoryDescriptor *desc = nullptr;
    uint32_t total_bytes = 0u, pixel_offset = 0u, pixel_pitch = 0u, flag_pitch = 0u;
    IOLockLock(gUbwcCompLock);
    for (unsigned i = 0; i < kUbwcCompSlots; ++i) {
        if (gUbwcComp[i].valid && gUbwcComp[i].anchor_pa == anchor_pa && gUbwcComp[i].comp_desc) {
            desc = gUbwcComp[i].comp_desc;
            desc->retain();
            total_bytes = gUbwcComp[i].total_bytes;
            pixel_offset = gUbwcComp[i].pixel_offset;
            pixel_pitch = gUbwcComp[i].pixel_pitch;
            flag_pitch = gUbwcComp[i].flag_pitch;
            break;
        }
    }
    IOLockUnlock(gUbwcCompLock);
    if (!desc) return false;

    // GopFramebuffer (NativeLegacyDisplay.cpp) calls compMem->complete() and compMem->release()
    // without calling prepare() itself, so prepare(kIODirectionOut) here.
    if (desc->prepare(kIODirectionOut) != kIOReturnSuccess) {
        desc->release();
        return false;
    }
    *out_comp = desc;
    if (out_total_bytes) *out_total_bytes = total_bytes;
    if (out_pixel_offset) *out_pixel_offset = pixel_offset;
    if (out_pixel_pitch) *out_pixel_pitch = pixel_pitch;
    if (out_flag_pitch) *out_flag_pitch = flag_pitch;
    return true;
}

extern "C" bool native_dpu_ubwc_companion_matches(uint64_t anchor_pa,
                                                  const IOMemoryDescriptor *comp_desc,
                                                  bool cur_active) {
    anchor_pa &= ~UINT64_C(0xFFF);
    if (!anchor_pa || !gUbwcCompLock) return !cur_active && comp_desc == nullptr;
    if (__atomic_load_n(&gUbwcCompActive, __ATOMIC_ACQUIRE) == 0u) {
        return !cur_active && comp_desc == nullptr;
    }

    bool matched = (!cur_active && comp_desc == nullptr);
    IOLockLock(gUbwcCompLock);
    for (unsigned i = 0; i < kUbwcCompSlots; ++i) {
        if (gUbwcComp[i].valid && gUbwcComp[i].anchor_pa == anchor_pa) {
            matched = cur_active && (comp_desc == gUbwcComp[i].comp_desc);
            break;
        }
    }
    IOLockUnlock(gUbwcCompLock);
    return matched;
}

extern "C" bool native_dpu_ubwc_ready(void) {
    loadCachedDpuBootArgs();
    const unsigned ubwc_arg = gCachedDpuUbwc;
    const unsigned scanout_arg = gCachedDpuScanout;
    return (ubwc_arg >= 2u) && (scanout_arg >= 2u) &&
           gDisp.started && gDisp.mdss_mapped && gDisp.state.clocks_safe &&
           (__atomic_load_n(&gDisplayStandbyOff, __ATOMIC_ACQUIRE) == 0u);
}

// ============================================================================
// SM8250 apps_smmu CB4 Zero-Copy Direct Scanout (`native_ufs_dpu_map` /
// `native_ufs_dpu_state`) & `NativeDpuBackendOps` (SM8250 DPU v6.0)
// ============================================================================
extern "C" volatile uint32_t native_ufs_dpu_state = 0u;

namespace {

constexpr uint32_t kSmmuGfsr = 0x048u;
constexpr uint32_t kSmmuIrqCtrl = 0x060u;
constexpr uint32_t kSmmuSmr = 0x800u;
constexpr uint32_t kSmmuS2cr = 0xc00u;
constexpr uint32_t kSmmuTlbiAsid = 0x610u;
constexpr uint32_t kSmmuTlbSync = 0x7f0u;
constexpr uint32_t kSmmuTlbStatus = 0x7f4u;
constexpr uint32_t kFirmwareCbar = 0x0001f000u;
constexpr uint32_t kFirmwareCba2r = 1u;
constexpr uint32_t kFirmwareSctlr = 0xe0u;
constexpr uint32_t kSm8550BootIova = 0xb8000000u;

struct Dpu6Buffer {
    IOBufferMemoryDescriptor *desc = nullptr;
    uint8_t *virt = nullptr;
    uint64_t phys = 0;
    uint64_t bytes = 0;
};

struct Dpu6SmmuState {
    IOLock *lock = nullptr;
    IOMemoryMap *smmuMap = nullptr;
    uintptr_t smmuBase = 0;
    Dpu6Buffer tables;       // 133 x 4 KiB pages: 1 L1 + 4 L2 + (8 * 16) L3
    Dpu6Buffer black;        // 4 MiB allocation containing one 2 MiB-aligned zero buffer
    uint64_t blackPhys = 0;  // 2 MiB-aligned PA of zeroed black buffer
    uint64_t l3VirtOff[DPU6_SLOT_COUNT] = {};
    uint32_t mapCount = 0;
    bool ready = false;
    bool backendRegistered = false;
};

Dpu6SmmuState gDpu6Smmu;

inline uint32_t smmuLoad32(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline void smmuStore32(uintptr_t base, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void cleanToPoc(const void *virt, uint64_t bytes) {
    const uintptr_t start = reinterpret_cast<uintptr_t>(virt) & ~uintptr_t(63u);
    const uintptr_t end = reinterpret_cast<uintptr_t>(virt) + static_cast<uintptr_t>(bytes);
    for (uintptr_t addr = start; addr < end; addr += 64u) {
        __asm__ volatile("dc civac, %0" :: "r"(addr) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

bool allocContiguous(Dpu6Buffer &buf, uint64_t bytes, uint64_t limit) {
    const uint64_t mask = limit - 1ULL;
    buf.desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, bytes, mask);
    if (!buf.desc) return false;
    if (buf.desc->prepare() != kIOReturnSuccess) {
        buf.desc->release();
        buf.desc = nullptr;
        return false;
    }
    buf.virt = reinterpret_cast<uint8_t *>(buf.desc->getBytesNoCopy());
    IOByteCount segLen = 0;
    buf.phys = buf.desc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
    buf.bytes = bytes;
    if (!buf.virt || !buf.phys || segLen < bytes || (buf.phys & 0xfffULL) != 0ULL ||
        buf.phys >= limit || bytes > limit - buf.phys) {
        buf.desc->complete();
        buf.desc->release();
        buf.desc = nullptr;
        buf.virt = nullptr;
        buf.phys = 0;
        buf.bytes = 0;
        return false;
    }
    return true;
}

void releaseContiguous(Dpu6Buffer &buf) {
    if (!buf.desc) return;
    buf.desc->complete();
    buf.desc->release();
    buf.desc = nullptr;
    buf.virt = nullptr;
    buf.phys = 0;
    buf.bytes = 0;
}

void smmuTlbiAsid(uintptr_t base, unsigned asid) {
    smmuStore32(base, kSmmuTlbiAsid, asid);
    smmuStore32(base, kSmmuTlbSync, 0xffffffffu);
    for (unsigned poll = 0u; poll < 1000u; ++poll) {
        if ((smmuLoad32(base, kSmmuTlbStatus) & 1u) == 0u) break;
        IODelay(1u);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

#if PIPA_DPU6_HAS_SMMU_KIT
int dpu6SmmuRead32(void *, size_t off, uint32_t *val) {
    if (!val || (off & 3u) || off + 4u > DPU6_SMMU_SIZE || !gDpu6Smmu.smmuBase) return -1;
    *val = smmuLoad32(gDpu6Smmu.smmuBase, static_cast<uint32_t>(off));
    return 0;
}
int dpu6SmmuRead64(void *, size_t off, uint64_t *val) {
    if (!val || (off & 7u) || off + 8u > DPU6_SMMU_SIZE || !gDpu6Smmu.smmuBase) return -1;
    *val = *reinterpret_cast<volatile uint64_t *>(gDpu6Smmu.smmuBase + off);
    return 0;
}
int dpu6SmmuWrite32(void *, size_t off, uint32_t val) {
    if ((off & 3u) || off + 4u > DPU6_SMMU_SIZE || !gDpu6Smmu.smmuBase) return -1;
    smmuStore32(gDpu6Smmu.smmuBase, static_cast<uint32_t>(off), val);
    return 0;
}
int dpu6SmmuWrite64(void *, size_t off, uint64_t val) {
    if ((off & 7u) || off + 8u > DPU6_SMMU_SIZE || !gDpu6Smmu.smmuBase) return -1;
    *reinterpret_cast<volatile uint64_t *>(gDpu6Smmu.smmuBase + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}
int dpu6SmmuBarrier(void *) {
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}
const ArmSmmu4KIo kDpu6SmmuIo = {
    nullptr, DPU6_SMMU_SIZE, dpu6SmmuRead32, dpu6SmmuRead64, dpu6SmmuWrite32, dpu6SmmuWrite64, dpu6SmmuBarrier
};
#endif

#if PIPA_DPU6_HAS_BACKEND_ABI
extern "C" void native_adreno_scanout_released(void) __attribute__((weak_import));

dpu6_ml_state_t gDpu6Ml = {};
bool gDpu6MlUsed = false;

template <typename T>
static auto dpu6KeyAnchorPaImpl(const T &k, int) -> decltype(k.anchorPa) {
    return k.anchorPa;
}
template <typename T>
static uint64_t dpu6KeyAnchorPaImpl(const T &, ...) {
    return 0ULL;
}
template <typename T>
static auto dpu6SetKeyAnchorPaImpl(T &k, uint64_t v, int) -> decltype((void)(k.anchorPa = v), void()) {
    k.anchorPa = v;
}
template <typename T>
static void dpu6SetKeyAnchorPaImpl(T &, uint64_t, ...) {}

static inline dpu6_ml_surface_key_t dpu6ToMlKey(const native_dpu::SurfaceKey &k) {
    dpu6_ml_surface_key_t out = {};
    out.handle = k.first ? k.first : static_cast<uint64_t>(k.mappingSerial);
    out.anchor_pa = dpu6KeyAnchorPaImpl(k, 0);
    out.iova = k.iova;
    return out;
}

static inline native_dpu::SurfaceKey dpu6FromMlKey(const dpu6_ml_surface_key_t &k) {
    native_dpu::SurfaceKey out = {};
    out.first = k.handle;
    out.iova = k.iova;
    dpu6SetKeyAnchorPaImpl(out, k.anchor_pa, 0);
    return out;
}

static inline dpu6_ml_layer_t dpu6ToMlLayer(const native_dpu::LayerDesc &l, uint32_t stageIdx) {
    dpu6_ml_layer_t out = {};
    out.active = l.active ? 1u : 0u;
    out.blend_mode = (stageIdx == 0u) ? DPU6_ML_BLEND_OPAQUE : DPU6_ML_BLEND_PREMULT;
    uint64_t iova = l.iova;
    uint32_t stride = l.stride;
    if (iova == kSm8550BootIova && !l.ubwc.active) {
        iova = DPU6_BOOT_FB_PA;
        stride = DPU6_BOOT_FB_STRIDE;
    }
    out.iova = iova;
    out.stride = stride;
    out.format = l.format;
    out.sx = l.geom.sx;
    out.sy = l.geom.sy;
    out.sw = l.geom.sw;
    out.sh = l.geom.sh;
    out.dx = l.geom.dx;
    out.dy = l.geom.dy;
    out.dw = l.geom.dw;
    out.dh = l.geom.dh;
    if (l.ubwc.active) {
        out.ubwc.active = 1u;
        out.ubwc.ubwc_version = DPU6_UBWC_VERSION;
        out.ubwc.highest_bank_bit = DPU6_UBWC_HIGHEST_BANK_BIT;
        out.ubwc.ubwc_swizzle = DPU6_UBWC_SWIZZLE;
        out.ubwc.macrotile_mode = DPU6_UBWC_MACROTILE_MODE;
        out.ubwc.pixel_offset = l.ubwc.pixelOffset;
        out.ubwc.pixel_pitch = l.ubwc.pixelPitch;
        out.ubwc.flag_pitch = l.ubwc.flagPitch;
        out.ubwc.total_bytes = l.ubwc.totalBytes;
    }
    return out;
}

bool dpu6BackendStart(void *, uint32_t width, uint32_t height, uint32_t hz) {
    (void)hz;
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) return false;
    if (!gDpu6Smmu.ready) return false;
    if (width != DPU6_PANEL_WIDTH || height != DPU6_PANEL_HEIGHT) {
        IOLog("PipaDisplay: DPU6 backend start dimension mismatch (%ux%u vs %ux%u)\n",
              width, height, DPU6_PANEL_WIDTH, DPU6_PANEL_HEIGHT);
        return false;
    }
    dpu6_guard_state_t guard = { 1u, 1u, 0u, 0u };
    dpu6_mmio_ops_t mmio = { dpu6_mmio_wr32, &gDisp.dpu, dpu6_mmio_rd32 };
    if (gDisp.lock) IOLockLock(gDisp.lock);
    memset(&gDpu6Ml, 0, sizeof(gDpu6Ml));
    const int mlRc = dpu6_ml_init(&gDpu6Ml, &guard, &mmio, width, height);
    gDpu6MlUsed = false;
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    IOLog("PipaDisplay: SM8250 DPU v6.0 direct-scanout backend started (%ux%u @ %u Hz, ml=%d src_split=%u maxLayers=%u slots=%u)\n",
          width, height, gDisp.state.active_hz ? gDisp.state.active_hz : 120u,
          mlRc == 0 ? 1 : 0, (unsigned)gDpu6Ml.src_split, gCachedDpuLayers, DPU6_SLOT_COUNT);
    return true;
}

void dpu6BackendStop(void *) {
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) return;
    dpu6_guard_state_t guard = { 1u, 1u, 0u, 0u };
    dpu6_mmio_ops_t mmio = { dpu6_mmio_wr32, &gDisp.dpu, dpu6_mmio_rd32 };
    if (gDisp.lock) IOLockLock(gDisp.lock);
    if (gDpu6MlUsed && gDpu6Ml.initialized) {
        (void)dpu6_ml_restore_gop(&gDpu6Ml, &guard, &mmio);
        dpu6_ml_busy_reset(&gDpu6Ml.busy);
        gDpu6MlUsed = false;
        gDisp.last_was_ubwc = false;
    } else {
        if (gDisp.last_was_ubwc) {
            if (gDisp.saved_linear_unpack_valid) {
                (void)dpu6_guarded_wr32(&guard, &mmio, DPU6_VIG0_OFF + DPU6_SSPP_SRC_UNPACK_PATTERN, gDisp.saved_linear_unpack[0]);
                (void)dpu6_guarded_wr32(&guard, &mmio, DPU6_VIG1_OFF + DPU6_SSPP_SRC_UNPACK_PATTERN, gDisp.saved_linear_unpack[1]);
            }
            (void)dpu6_clear_ubwc_ctrl(&guard, &mmio);
            gDisp.last_was_ubwc = false;
        }
        (void)dpu6_present_linear(&guard, &mmio, DPU6_BOOT_FB_PA, DPU6_PANEL_WIDTH,
                                  DPU6_PANEL_HEIGHT, DPU6_BOOT_FB_STRIDE, 0);
    }
    __atomic_store_n(&gLastFlipFlushMask, DPU6_CTL_FLUSH_DUAL_VIG, __ATOMIC_RELEASE);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    IOLog("PipaDisplay: DPU6 backend stopped, restored home GOP FB 0x%x\n", DPU6_BOOT_FB_PA);
}

bool dpu6BackendCanScanout(void *, const native_dpu::LayerDesc *layers, uint32_t layerCount) {
    if (!layers || layerCount == 0u || layerCount > gCachedDpuLayers) return false;
    const int allowUbwc = native_dpu_ubwc_ready() ? 1 : 0;
    const int allowXr10 = (gCachedDpuXr10 != 0u) ? 1 : 0;
    if (layerCount == 1u) {
        const auto &l = layers[0];
        if (!l.active || l.geom.scaled()) return false;
        // Fullscreen single-layer fast validation (also supports sub-rect when ML is initialized)
        if (l.geom.dx == 0u && l.geom.dy == 0u &&
            l.geom.sw == DPU6_PANEL_WIDTH && l.geom.sh == DPU6_PANEL_HEIGHT) {
            const bool xr10_ok = (allowXr10 != 0) && (dpu6_is_xr10_format(l.format) != 0);
            if (l.format != native_dpu::kFmtBgra8 && !xr10_ok) return false;
            if (l.ubwc.active) {
                if (!allowUbwc) return false;
                dpu6_ml_layer_t ml = dpu6ToMlLayer(l, 0u);
                return dpu6_ubwc4_validate(&ml.ubwc, l.geom.sw, l.geom.sh) == 1;
            }
            return l.stride >= l.geom.sw * 4u && l.stride <= DPU6_SSPP_MAX_STRIDE &&
                   (l.stride & (DPU6_SSPP_ADDR_ALIGN - 1u)) == 0u;
        }
    }
    if (!gDpu6Ml.initialized) return false;
    dpu6_ml_layer_t mlLayers[DPU6_ML_MAX_LAYERS];
    for (uint32_t i = 0u; i < layerCount; ++i) {
        mlLayers[i] = dpu6ToMlLayer(layers[i], i);
    }
    dpu6_ml_plan_t plan;
    return dpu6_ml_plan(&gDpu6Ml, mlLayers, layerCount, allowUbwc, allowXr10, &plan) == 0;
}

bool dpu6BackendPresentWithBackground(void *, const native_dpu::LayerDesc *layers, uint32_t layerCount,
                                      uint32_t backgroundArgb, bool fastFlip, uint64_t *outLatchHint) {
    if (!layers || layerCount == 0u || layerCount > gCachedDpuLayers) return false;
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) return false;

    const bool singleFullscreen = (layerCount == 1u) && layers[0].active &&
                                  !layers[0].geom.scaled() &&
                                  layers[0].geom.dx == 0u && layers[0].geom.dy == 0u &&
                                  layers[0].geom.sw == DPU6_PANEL_WIDTH &&
                                  layers[0].geom.sh == DPU6_PANEL_HEIGHT;

    const uint32_t fc_before = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);

    // Multi-layer path (or transitioning back from multi-layer to 1-layer cleanly via Dpu6MultiLayerBoard)
    if (!singleFullscreen || gDpu6MlUsed) {
        if (!gDpu6Ml.initialized) return false;
        dpu6_ml_layer_t mlLayers[DPU6_ML_MAX_LAYERS];
        dpu6_ml_surface_key_t keys[DPU6_ML_MAX_LAYERS];
        for (uint32_t i = 0u; i < layerCount; ++i) {
            mlLayers[i] = dpu6ToMlLayer(layers[i], i);
            keys[i] = dpu6ToMlKey(layers[i].surface);
            if (keys[i].iova == 0u) keys[i].iova = static_cast<uint32_t>(mlLayers[i].iova);
        }
        const int allowUbwc = native_dpu_ubwc_ready() ? 1 : 0;
        const int allowXr10 = (gCachedDpuXr10 != 0u) ? 1 : 0;
        dpu6_guard_state_t guard = { 1u, 1u, 0u, 0u };
        dpu6_mmio_ops_t mmio = { dpu6_mmio_wr32, &gDisp.dpu, dpu6_mmio_rd32 };

        if (gDisp.lock) IOLockLock(gDisp.lock);
        const uint32_t ml_fc_before = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
        const uint32_t ml_vsync_before = __atomic_load_n(&gVsyncIrqCount, __ATOMIC_ACQUIRE);
        const int rc = dpu6_ml_present(&gDpu6Ml, &guard, &mmio, mlLayers, layerCount,
                                       backgroundArgb, allowUbwc, allowXr10, fastFlip ? 1 : 0);
        if (rc == 0) {
            gDpu6MlUsed = (layerCount > 1u) || !singleFullscreen;
            gDisp.last_was_ubwc = (gDpu6Ml.ubwc_pipe_mask != 0u);
            __atomic_store_n(&gLastFlipFlushMask, gDpu6Ml.last_flush_mask, __ATOMIC_RELEASE);
            dpu6_ml_busy_arm(&gDpu6Ml.busy, keys, layerCount);
            __atomic_store_n(&gLastFlipFrameCount, ml_fc_before, __ATOMIC_RELEASE);
            __atomic_store_n(&gLastFlipVsyncIrq, ml_vsync_before, __ATOMIC_RELEASE);
            __atomic_store_n(&gLastLatchConfirmAbs, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&gFlipPendingLatch, 1u, __ATOMIC_RELEASE);
        }
        if (gDisp.lock) IOLockUnlock(gDisp.lock);

        if (rc != 0) {
            return false;
        }
        if (outLatchHint) *outLatchHint = mach_absolute_time();
        __atomic_add_fetch(&gDiagPresentTotal, 1u, __ATOMIC_RELAXED);
        return true;
    }

    // Legacy 1-layer fullscreen path (zero regression vs verified single-layer hardware bring-up)
    const auto &l = layers[0];
    uint64_t iova = l.iova;
    uint32_t stride = l.stride;
    if (iova == kSm8550BootIova && !l.ubwc.active) {
        iova = DPU6_BOOT_FB_PA;
        stride = DPU6_BOOT_FB_STRIDE;
    }

    int rc = -22;
    dpu6_ubwc_info_t u = {};
    if (l.ubwc.active) {
        u.active = 1u;
        u.ubwc_version = DPU6_UBWC_VERSION;
        u.highest_bank_bit = DPU6_UBWC_HIGHEST_BANK_BIT;
        u.ubwc_swizzle = DPU6_UBWC_SWIZZLE;
        u.macrotile_mode = DPU6_UBWC_MACROTILE_MODE;
        u.pixel_offset = l.ubwc.pixelOffset;
        u.pixel_pitch = l.ubwc.pixelPitch;
        u.flag_pitch = l.ubwc.flagPitch;
        u.total_bytes = l.ubwc.totalBytes;
    }
    uint32_t ubwcErr0 = 0u, ubwcErr1 = 0u;
    bool logFirstUbwc = false;
    uint32_t lin_u = 0u, ubwc_u = 0u, s0 = 0u, s1 = 0u, x0 = 0u, x1 = 0u, f0 = 0u, o0 = 0u, fl = 0u;
    uint32_t sl_fc_before = fc_before;
    uint32_t intr_st = 0u;
    if (gDisp.lock) IOLockLock(gDisp.lock);
    if (l.ubwc.active && gDisp.last_was_ubwc) {
        const uint32_t e0 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_UBWC_ERR_STATUS);
        const uint32_t e1 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG1_OFF + DPU6_SSPP_UBWC_ERR_STATUS);
        if ((e0 | e1) != 0u) {
            *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_UBWC_ERR_STATUS) = DPU6_UBWC_ERR_CLEAR;
            *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG1_OFF + DPU6_SSPP_UBWC_ERR_STATUS) = DPU6_UBWC_ERR_CLEAR;
            __atomic_fetch_add(&gUbwcErrCount, 1u, __ATOMIC_RELAXED);
            ubwcErr0 = e0; ubwcErr1 = e1;
        }
    }
    sl_fc_before = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    const uint32_t sl_vsync_before = __atomic_load_n(&gVsyncIrqCount, __ATOMIC_ACQUIRE);
    rc = pipa_display_dpu6_present_scanout_locked(iova, l.geom.sw, l.geom.sh, stride, l.format,
                                                  l.ubwc.active ? &u : nullptr);
    if (rc == 0) {
        dpu6_ml_surface_key_t key = dpu6ToMlKey(l.surface);
        if (key.iova == 0u) key.iova = static_cast<uint32_t>(iova);
        dpu6_ml_busy_arm(&gDpu6Ml.busy, &key, 1u);
        __atomic_store_n(&gLastFlipFlushMask, DPU6_CTL_FLUSH_DUAL_VIG, __ATOMIC_RELEASE);
        __atomic_store_n(&gLastFlipFrameCount, sl_fc_before, __ATOMIC_RELEASE);
        __atomic_store_n(&gLastFlipVsyncIrq, sl_vsync_before, __ATOMIC_RELEASE);
        __atomic_store_n(&gLastLatchConfirmAbs, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&gFlipPendingLatch, 1u, __ATOMIC_RELEASE);
        if (l.ubwc.active && __atomic_exchange_n(&gUbwcPresentLogged, 1u, __ATOMIC_RELAXED) == 0u) {
            logFirstUbwc = true;
            lin_u = gDisp.saved_linear_unpack_valid ? gDisp.saved_linear_unpack[0] : 0u;
            ubwc_u = gDisp.saved_linear_unpack_valid ? dpu6_swap_rb_unpack(lin_u) : 0u;
            s0 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_SRC_SIZE);
            s1 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG1_OFF + DPU6_SSPP_SRC_SIZE);
            x0 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_SRC_XY);
            x1 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG1_OFF + DPU6_SSPP_SRC_XY);
            f0 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_SRC_FORMAT);
            o0 = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + DPU6_SSPP_SRC_OP_MODE);
            fl = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_CTL0_FLUSH);
        }
        intr_st = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_STATUS);
        if (intr_st & DISP_DPU_INTR_INTF1_UNDERRUN) {
            __atomic_fetch_add(&gDiagUnderruns, 1u, __ATOMIC_RELAXED);
            *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTR_CLEAR) = DISP_DPU_INTR_INTF1_UNDERRUN;
        }
    }
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    if ((ubwcErr0 | ubwcErr1) != 0u && __atomic_fetch_add(&gUbwcErrLogged, 1u, __ATOMIC_RELAXED) < 4u) {
        IOLog("PipaDisplay: UBWC_ERR_STATUS vig0=0x%08x vig1=0x%08x (cleared)\n", ubwcErr0, ubwcErr1);
    }
    if (logFirstUbwc) {
        IOLog("PipaDisplay: first UBWC4 scanout frame presented (iova=0x%llx off=%u pitch=%u fpitch=%u bytes=%u unpack=%08x->%08x)\n",
              (unsigned long long)iova, u.pixel_offset, u.pixel_pitch, u.flag_pitch, u.total_bytes, lin_u, ubwc_u);
        IOLog("PipaDisplay: UBWC4 pipe diag vig0(sz=%08x xy=%08x fmt=%08x op=%08x) vig1(sz=%08x xy=%08x) ctl_flush_post=0x%08x fc=%u\n",
              s0, x0, f0, o0, s1, x1, fl, sl_fc_before);
    }
    if (rc == 0) {
        if (outLatchHint) *outLatchHint = mach_absolute_time();

        const uint32_t n = __atomic_add_fetch(&gDiagPresentTotal, 1u, __ATOMIC_RELAXED);
        if (l.ubwc.active) __atomic_fetch_add(&gDiagPresentUbwc, 1u, __ATOMIC_RELAXED);
        else __atomic_fetch_add(&gDiagPresentLin, 1u, __ATOMIC_RELAXED);

        uint32_t slotBit = (1u << DPU6_SLOT_COUNT);
        if (iova >= DPU6_VA_SLOT_WINDOW_LO && iova < DPU6_VA_SLOT_WINDOW_HI) {
            const uint32_t slotIdx = static_cast<uint32_t>((iova - DPU6_VA_SLOT_WINDOW_LO) / DPU6_SLOT_STRIDE_BYTES);
            if (slotIdx < DPU6_SLOT_COUNT) slotBit = (1u << slotIdx);
        }
        __atomic_fetch_or(&gDiagIovaMask, slotBit, __ATOMIC_RELAXED);
        if (n == 10u || n == 60u || n == 200u || n == 400u || (n % 1000u) == 0u) {
            const uint32_t cdp = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + 0x134u);
            const uint32_t qos = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_VIG0_OFF + 0x74u);
            IOLog("PipaDisplay: UBWC4 runtime diag n=%u ubwc=%u lin=%u flips=%u maps=%u notes=%u clears=%u(%u/%u/%u) poll=%u/%u/%u underrun=%u intr=0x%08x cdp=0x%08x qos=0x%08x iovas=0x%x err=%u\n",
                  n,
                  __atomic_load_n(&gDiagPresentUbwc, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagPresentLin, __ATOMIC_RELAXED),
                  __atomic_load_n(&gUbwcModeFlips, __ATOMIC_RELAXED),
                  gDpu6Smmu.mapCount,
                  __atomic_load_n(&gDiagCompNotes, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagCompClears, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagClearsFree, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagClearsDpuq, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagClearsByDesc, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagPollCalls, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagPollFlushBusy, __ATOMIC_RELAXED),
                  __atomic_load_n(&gFlipSameFcBlocks, __ATOMIC_RELAXED),
                  __atomic_load_n(&gDiagUnderruns, __ATOMIC_RELAXED),
                  intr_st, cdp, qos,
                  __atomic_load_n(&gDiagIovaMask, __ATOMIC_RELAXED),
                  __atomic_load_n(&gUbwcErrCount, __ATOMIC_RELAXED));
        }
    }
    return rc == 0;
}

bool dpu6BackendPresent(void *ctx, const native_dpu::LayerDesc *layers, uint32_t layerCount,
                        bool fastFlip, uint64_t *outLatchHint) {
    return dpu6BackendPresentWithBackground(ctx, layers, layerCount, 0xff000000u, fastFlip, outLatchHint);
}

extern "C" __attribute__((minsize)) int pipa_display_suspend(void) {
    // Blank order (patches 0004/0005): KTZ8866 backlight off -> VBlank disarm -> DCS 0x28 + 0x10.
    int bl_rc = pipa_backlight_set_power(0);
    __atomic_store_n(&gDisplayStandbyOff, 1u, __ATOMIC_RELEASE);
    if (gDisp.started && gDisp.state.clocks_safe && gDisp.mdss_mapped) {
        if (gDisp.lock) IOLockLock(gDisp.lock);
        pipa_disp_ops_t ops = makeOps(&gDisp);
        int rc = pipa_disp_panel_blank(&ops, &gDisp.state, 1);
        if (gDisp.lock) IOLockUnlock(gDisp.lock);
        if (rc != 0) return rc;
    }
    return bl_rc;
}

extern "C" __attribute__((minsize)) int pipa_display_resume(void) {
    // Unblank order (patches 0004/0005): DCS 0x11 + 0x29 -> VBlank re-arm -> KTZ8866 backlight on.
    if (gDisp.started && gDisp.state.clocks_safe && gDisp.mdss_mapped) {
        if (gDisp.lock) IOLockLock(gDisp.lock);
        pipa_disp_ops_t ops = makeOps(&gDisp);
        int rc = pipa_disp_panel_blank(&ops, &gDisp.state, 0);
        if (gDisp.lock) IOLockUnlock(gDisp.lock);
        if (rc != 0) return rc;
    }
    __atomic_store_n(&gDisplayStandbyOff, 0u, __ATOMIC_RELEASE);
    return pipa_backlight_set_power(1);
}

extern "C" __attribute__((minsize)) void pipa_display_set_power(int on) {
    (void)(on ? pipa_display_resume() : pipa_display_suspend());
}

bool dpu6BackendBlank(void *, bool blankOn) {
    return (blankOn ? pipa_display_suspend() : pipa_display_resume()) == 0;
}

bool dpu6BackendPollLatched(void *, uint64_t *outConfirmAbs) {
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) {
        return true;  // Refuse unguarded 0x0ae01000 read (zero SError)
    }
    __atomic_fetch_add(&gDiagPollCalls, 1u, __ATOMIC_RELAXED);
    const bool pending = __atomic_load_n(&gFlipPendingLatch, __ATOMIC_ACQUIRE) != 0u;
    if (!pending) {
        int released = 0;
        if (gDisp.lock) IOLockLock(gDisp.lock);
        released = dpu6_ml_busy_latch(&gDpu6Ml.busy);
        if (gDisp.lock) IOLockUnlock(gDisp.lock);
        if (released && &native_adreno_scanout_released) native_adreno_scanout_released();
        if (outConfirmAbs) {
            const uint64_t confirm = __atomic_load_n(&gLastLatchConfirmAbs, __ATOMIC_ACQUIRE);
            *outConfirmAbs = confirm ? confirm : mach_absolute_time();
        }
        return true;
    }
    const bool irq_avail = gVsyncIrqAttached &&
                           (__atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) == 0u);
    unsigned irq_armed = (__atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u ||
                          __atomic_load_n(&gFlipIrqArmed, __ATOMIC_ACQUIRE) != 0u) ? 1u : 0u;
    if (irq_avail && irq_armed == 0u) {
        __atomic_store_n(&gFlipIrqArmed, 1u, __ATOMIC_RELEASE);
        vblankApplyHw(true);
        irq_armed = 1u;
    }
    const unsigned irq_ready = (irq_avail && irq_armed != 0u) ? 1u : 0u;
    const uint32_t irq_now = __atomic_load_n(&gVsyncIrqCount, __ATOMIC_ACQUIRE);
    const uint32_t irq_flip = __atomic_load_n(&gLastFlipVsyncIrq, __ATOMIC_ACQUIRE);
    if (dpu6_poll_defer_until_vsync_irq(1u, irq_ready, irq_now, irq_flip) != 0) {
        __atomic_fetch_add(&gDiagPollFlushBusy, 1u, __ATOMIC_RELAXED);
        return false;
    }
    const uint32_t flush = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DPU6_CTL0_FLUSH);
    __asm__ volatile("dsb sy" ::: "memory");
    const uint32_t wantFlush = __atomic_load_n(&gLastFlipFlushMask, __ATOMIC_ACQUIRE);
    if (dpu6_ctl_flush_latched_mask(flush, wantFlush) == 0) {
        __atomic_fetch_add(&gDiagPollFlushBusy, 1u, __ATOMIC_RELAXED);
        return false;
    }
    const uint32_t fc = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    __asm__ volatile("dsb sy" ::: "memory");
    const uint32_t start_fc = __atomic_load_n(&gLastFlipFrameCount, __ATOMIC_ACQUIRE);
    if (fc == start_fc) {
        __atomic_fetch_add(&gFlipSameFcBlocks, 1u, __ATOMIC_RELAXED);
        return false;
    }
    const uint64_t now = mach_absolute_time();
    __atomic_store_n(&gLastLatchConfirmAbs, now, __ATOMIC_RELEASE);
    __atomic_store_n(&gFlipPendingLatch, 0u, __ATOMIC_RELEASE);
    int released = 0;
    if (gDisp.lock) IOLockLock(gDisp.lock);
    released = dpu6_ml_busy_latch(&gDpu6Ml.busy);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    if (released && &native_adreno_scanout_released) native_adreno_scanout_released();
    if (outConfirmAbs) *outConfirmAbs = now;
    return true;
}

bool dpu6BackendSetRefreshRate(void *, uint32_t hz) {
    return pipa_display_set_refresh_hz(hz) == 0;
}

uint32_t dpu6BackendGetRefreshRate(void *) {
    return gDisp.state.active_hz ? gDisp.state.active_hz : 120u;
}

[[maybe_unused]] uint32_t dpu6BackendFrameCounter(void *) {
    if (!gDisp.started || !gDisp.state.clocks_safe || !gDisp.mdss_mapped || !gDisp.dpu.va) return 0u;
    const uint32_t fc = *reinterpret_cast<volatile uint32_t *>(gDisp.dpu.va + DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    __asm__ volatile("dsb sy" ::: "memory");
    return fc;
}

[[maybe_unused]] void dpu6BackendReserveScanout(void *, const native_dpu::SurfaceKey *keys, uint32_t count) {
    dpu6_ml_surface_key_t mlKeys[DPU6_ML_MAX_LAYERS];
    uint32_t n = (count > DPU6_ML_MAX_LAYERS) ? DPU6_ML_MAX_LAYERS : count;
    for (uint32_t i = 0u; i < n; ++i) {
        mlKeys[i] = dpu6ToMlKey(keys[i]);
    }
    if (gDisp.lock) IOLockLock(gDisp.lock);
    dpu6_ml_busy_reserve(&gDpu6Ml.busy, keys ? mlKeys : nullptr, keys ? n : 0u);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
}

bool dpu6BackendScanoutBusy(void *, uint64_t surfaceKey) {
    if (surfaceKey == 0ULL) return false;
    dpu6_ml_surface_key_t byHandle = {};
    byHandle.handle = surfaceKey;
    dpu6_ml_surface_key_t byPa = {};
    byPa.anchor_pa = surfaceKey;
    dpu6_ml_surface_key_t byIova = {};
    if (surfaceKey <= 0xffffffffULL) byIova.iova = static_cast<uint32_t>(surfaceKey);
    if (gDisp.lock) IOLockLock(gDisp.lock);
    const bool busy = (dpu6_ml_busy_contains(&gDpu6Ml.busy, &byHandle) != 0) ||
                      (dpu6_ml_busy_contains(&gDpu6Ml.busy, &byPa) != 0) ||
                      (byIova.iova != 0u && dpu6_ml_busy_contains(&gDpu6Ml.busy, &byIova) != 0);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    return busy;
}

uint32_t dpu6BackendActiveScanoutKeys(void *, native_dpu::SurfaceKey *outKeys, uint32_t maxKeys) {
    if (!outKeys || maxKeys == 0u) return 0u;
    dpu6_ml_surface_key_t mlKeys[DPU6_ML_BUSY_MAX_KEYS];
    const uint32_t cap = (maxKeys > DPU6_ML_BUSY_MAX_KEYS) ? DPU6_ML_BUSY_MAX_KEYS : maxKeys;
    if (gDisp.lock) IOLockLock(gDisp.lock);
    const uint32_t n = dpu6_ml_busy_active_keys(&gDpu6Ml.busy, mlKeys, cap);
    if (gDisp.lock) IOLockUnlock(gDisp.lock);
    for (uint32_t i = 0u; i < n; ++i) {
        outKeys[i] = dpu6FromMlKey(mlKeys[i]);
    }
    return n;
}

extern "C" bool pipa_adreno_fences(uint32_t *outSubmitted, uint32_t *outRetired) __attribute__((weak_import));

bool dpu6BackendQuerySurfaceFences(void *, const native_dpu::SurfaceKey *, uint32_t,
                                   uint32_t *outSubmitted, uint32_t *outRetired, uint32_t *outStatus) {
    if (!outSubmitted || !outRetired || !outStatus) return false;
    uint32_t sub = 0u, ret = 0u;
    if (&pipa_adreno_fences && pipa_adreno_fences(&sub, &ret)) {
        *outSubmitted = sub;
        *outRetired = ret;
        *outStatus = native_dpu::kFenceReadyGlobal;
        return true;
    }
    return false;
}

template <typename T>
static auto dpu6FillAbiV2Impl(T *ops, uint32_t maxLayers, int)
    -> decltype((void)ops->presentWithBackground, void()) {
    ops->abiVersion = 2u;
    ops->presentWithBackground = dpu6BackendPresentWithBackground;
    ops->frameCounter = dpu6BackendFrameCounter;
    ops->reserveScanout = dpu6BackendReserveScanout;
    ops->internalSlotMask = DPU6_INTERNAL_SLOT_MASK;
    ops->defaultMaxLayers = maxLayers;
}
template <typename T>
static void dpu6FillAbiV2Impl(T *, uint32_t, ...) {}

NativeDpuBackendOps gPipaDpu6Ops = {
    native_dpu::kBackendAbiVersion,
    static_cast<uint32_t>(sizeof(NativeDpuBackendOps)),
    DPU6_CAP_FAST_FLIP | DPU6_CAP_DYNAMIC_REFRESH,
    "sm8250-dpu6",
    nullptr,
    dpu6BackendStart,
    dpu6BackendStop,
    dpu6BackendCanScanout,
    dpu6BackendPresent,
    dpu6BackendBlank,
    dpu6BackendPollLatched,
    dpu6BackendQuerySurfaceFences,
    dpu6BackendScanoutBusy,
    nullptr,
    dpu6BackendActiveScanoutKeys,
    dpu6BackendSetRefreshRate,
    dpu6BackendGetRefreshRate,
    nullptr,
};
#endif

void dpu6DirectScanoutInit(void) {
    loadCachedDpuBootArgs(true);
    const unsigned scanout = gCachedDpuScanout;
    if (scanout < 2u) return;

#if !PIPA_DPU6_HAS_SMMU_KIT || !PIPA_DPU6_HAS_BACKEND_ABI
    IOLog("PipaDisplay: dpu-scanout=%u requested but SMMU kit or NativeDpuBackend ABI unavailable\n", scanout);
    return;
#else
    if (!&native_dpu_register_backend) {
        IOLog("PipaDisplay: dpu-scanout=%u skipped (native_dpu_register_backend not linked)\n", scanout);
        return;
    }

    const dpu6_smmu_cb_cfg_t cbCfg = dpu6_default_cb4_cfg();
    if (!dpu6_smmu_cb_cfg_safe(&cbCfg)) return;

    if (!gDpu6Smmu.lock) gDpu6Smmu.lock = IOLockAlloc();
    if (!gUbwcCompLock) gUbwcCompLock = IOLockAlloc();
    if (!gDpu6Smmu.lock) return;

    // 1. Obtain SM8250 apps_smmu (0x15000000, 1 MiB) MMIO window: prefer MdssProbe's mapping if live.
    uintptr_t smmu = 0;
    if (&native_mdss_smmu_window) smmu = native_mdss_smmu_window();
    if (!smmu) {
        IODeviceMemory *mem = IODeviceMemory::withRange(DPU6_SMMU_BASE, DPU6_SMMU_SIZE);
        if (mem) {
            gDpu6Smmu.smmuMap = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
            mem->release();
        }
        if (gDpu6Smmu.smmuMap) smmu = gDpu6Smmu.smmuMap->getVirtualAddress();
    }
    if (!smmu) {
        IOLog("PipaDisplay: apps_smmu 0x%llx map failed\n", (unsigned long long)DPU6_SMMU_BASE);
        return;
    }
    gDpu6Smmu.smmuBase = smmu;

    // 2. Verify SMMU geometry and read-only SMR/S2CR routing for SID 0x820 -> CB4 (NEVER write SMR/S2CR).
    const uint32_t id0 = smmuLoad32(smmu, 0x20u);
    const uint32_t id1 = smmuLoad32(smmu, 0x24u);
    unsigned groups = id0 & 0xffu;
    const unsigned banks = id1 & 0xffu;
    const unsigned pages = 1u << (((id1 >> 28) & 7u) + 1u);
    const unsigned stride = (id1 >> 31) ? 0x10000u : 0x1000u;
    const uint64_t context0 = static_cast<uint64_t>(pages) * stride;
    if (groups > 128u) groups = 128u;
    if (!groups || banks <= DPU6_SMMU_CB_INDEX || !pages ||
        context0 + static_cast<uint64_t>(banks) * stride > DPU6_SMMU_SIZE) {
        IOLog("PipaDisplay: unsupported apps_smmu geometry (groups=%u banks=%u pages=%u)\n",
              groups, banks, pages);
        return;
    }

    unsigned matches = 0u, smrSlot = 0u;
    for (unsigned i = 0u; i < groups; ++i) {
        const uint32_t smr = smmuLoad32(smmu, kSmmuSmr + 4u * i);
        if ((smr & 0x80000000u) == 0u) continue;
        const uint32_t mask = (smr >> 16) & 0x7fffu;
        if (((smr ^ DPU6_SMMU_SID_UNSEC) & 0xffffu) & ~mask) continue;
        ++matches;
        smrSlot = i;
    }
    const uint32_t s2cr = (matches == 1u) ? smmuLoad32(smmu, kSmmuS2cr + 4u * smrSlot) : 0u;
    const unsigned s2crType = (s2cr >> 16) & 3u;
    const unsigned s2crBank = s2cr & 0xffu;
    if (matches != 1u || s2crType != 0u || s2crBank != DPU6_SMMU_CB_INDEX) {
        IOLog("PipaDisplay: apps_smmu SID 0x%x routing unexpected (matches=%u type=%u bank=%u)\n",
              DPU6_SMMU_SID_UNSEC, matches, s2crType, s2crBank);
        return;
    }

    // Mask global fault IRQ and clear stale GFSR. If CB4 was left translating, reset to M=0 first.
    const uint32_t cbOff = static_cast<uint32_t>(context0 + static_cast<uint64_t>(DPU6_SMMU_CB_INDEX) * stride);
    if (smmuLoad32(smmu, kSmmuIrqCtrl)) smmuStore32(smmu, kSmmuIrqCtrl, 0u);
    const uint32_t gfsr = smmuLoad32(smmu, kSmmuGfsr);
    if (gfsr) smmuStore32(smmu, kSmmuGfsr, gfsr);
    if (smmuLoad32(smmu, cbOff) & 1u) {
        smmuStore32(smmu, cbOff, 0u);
        smmuTlbiAsid(smmu, DPU6_SMMU_ASID);
        smmuStore32(smmu, stride + 0x800u + 4u * DPU6_SMMU_CB_INDEX, kFirmwareCba2r);
        smmuStore32(smmu, stride + 4u * DPU6_SMMU_CB_INDEX, kFirmwareCbar);
        smmuStore32(smmu, cbOff, kFirmwareSctlr);
        smmuTlbiAsid(smmu, DPU6_SMMU_ASID);
    }

    // 3. Allocate 133-page (532 KiB) page-table pool (1 L1 + 4 L2 + 128 L3) and 2 MiB-aligned black buffer.
    const uint64_t poolBytes = static_cast<uint64_t>(dpu6_smmu_pool_pages()) * DPU6_SMMU_PAGE_BYTES;
    if (!allocContiguous(gDpu6Smmu.tables, poolBytes, DPU6_SMMU_OA_LIMIT)) {
        IOLog("PipaDisplay: failed to allocate %llu-byte SMMU table pool\n", (unsigned long long)poolBytes);
        return;
    }
    if (!allocContiguous(gDpu6Smmu.black, 2ULL * DPU6_SMMU_BLOCK_BYTES, DPU6_SMMU_OA_LIMIT)) {
        releaseContiguous(gDpu6Smmu.tables);
        IOLog("PipaDisplay: failed to allocate 4 MiB SMMU black buffer\n");
        return;
    }
    gDpu6Smmu.blackPhys = (gDpu6Smmu.black.phys + DPU6_SMMU_BLOCK_BYTES - 1ULL) & ~(DPU6_SMMU_BLOCK_BYTES - 1ULL);
    if (gDpu6Smmu.blackPhys + DPU6_SMMU_BLOCK_BYTES > gDpu6Smmu.black.phys + gDpu6Smmu.black.bytes) {
        releaseContiguous(gDpu6Smmu.black);
        releaseContiguous(gDpu6Smmu.tables);
        return;
    }
    uint8_t *blackVirt = gDpu6Smmu.black.virt + (gDpu6Smmu.blackPhys - gDpu6Smmu.black.phys);
    memset(blackVirt, 0, DPU6_SMMU_BLOCK_BYTES);
    cleanToPoc(blackVirt, DPU6_SMMU_BLOCK_BYTES);
    memset(gDpu6Smmu.tables.virt, 0, poolBytes);

    // 4. Build and independently verify the 32-bit 2 MiB block map, then wire 8 x 16 L3 slot tables.
    uint64_t *l1 = reinterpret_cast<uint64_t *>(gDpu6Smmu.tables.virt);
    uint64_t (*l2)[DPU6_SMMU_BLOCKS_PER_L2] =
        reinterpret_cast<uint64_t (*)[DPU6_SMMU_BLOCKS_PER_L2]>(gDpu6Smmu.tables.virt + DPU6_SMMU_PAGE_BYTES);
    uint64_t l2Phys[DPU6_SMMU_L2_TABLES];
    for (unsigned g = 0u; g < DPU6_SMMU_L2_TABLES; ++g) {
        l2Phys[g] = gDpu6Smmu.tables.phys + static_cast<uint64_t>(1u + g) * DPU6_SMMU_PAGE_BYTES;
    }
    if (dpu6_smmu_build_32bit_map(l1, l2, l2Phys, gDpu6Smmu.blackPhys, gDpu6Smmu.blackPhys) != 0 ||
        dpu6_smmu_validate_32bit_map(l1, l2, l2Phys, gDpu6Smmu.blackPhys, gDpu6Smmu.blackPhys) != 0u) {
        IOLog("PipaDisplay: apps_smmu 32-bit block map validation failed\n");
        releaseContiguous(gDpu6Smmu.black);
        releaseContiguous(gDpu6Smmu.tables);
        return;
    }

    const uint64_t blackLeaf = (gDpu6Smmu.blackPhys & DPU6_SMMU_OA_MASK_4K) |
                               DPU6_SMMU_PAGE_ATTRS | DPU6_SMMU_DESC_PAGE;
    for (unsigned s = 0u; s < DPU6_SLOT_COUNT; ++s) {
        const uint64_t slotPageBase = 1u + DPU6_SMMU_L2_TABLES + s * DPU6_SLOT_L3_TABLES;
        gDpu6Smmu.l3VirtOff[s] = slotPageBase * DPU6_SMMU_PAGE_BYTES;
        uint64_t *slotL3 = reinterpret_cast<uint64_t *>(gDpu6Smmu.tables.virt + gDpu6Smmu.l3VirtOff[s]);
        for (unsigned e = 0u; e < DPU6_SLOT_MAX_PAGES; ++e) slotL3[e] = blackLeaf;
        uint64_t l3Phys[DPU6_SLOT_L3_TABLES];
        for (unsigned b = 0u; b < DPU6_SLOT_L3_TABLES; ++b) {
            l3Phys[b] = gDpu6Smmu.tables.phys + (slotPageBase + b) * DPU6_SMMU_PAGE_BYTES;
        }
        if (dpu6_smmu_wire_slot_l2(l2, s, l3Phys) != 0) {
            IOLog("PipaDisplay: failed to wire L3 tables for slot %u\n", s);
            releaseContiguous(gDpu6Smmu.black);
            releaseContiguous(gDpu6Smmu.tables);
            return;
        }
    }
    cleanToPoc(gDpu6Smmu.tables.virt, poolBytes);

    // 5. Program apps_smmu CB4 via ArmSmmu4KProgramDisabledContext (M=1, ASID 0x3f, coherent walk, no stall).
    ArmSmmu4KConfig cfg = { 32u, 36u, gDpu6Smmu.tables.phys, DPU6_SMMU_TOTAL_BLOCKS };
    ArmSmmu4KResult built = {};
    built.root_physical = gDpu6Smmu.tables.phys;
    built.mair = 0xff44ULL;
    built.table_pages = dpu6_smmu_pool_pages();
    built.leaf_pages = DPU6_SMMU_TOTAL_BLOCKS;
    built.start_level = 1u;
    built.upper_region = 0u;

    ArmSmmu4KContextConfig ctx = {};
    ctx.lower = &cfg;
    ctx.lower_tables = &built;
    ctx.asid = DPU6_SMMU_ASID;
    ctx.coherent_walk = DPU6_SMMU_COHERENT_WALK;
    ctx.stall_on_fault = DPU6_SMMU_STALL_ON_FAULT;
    ctx.continue_after_fault = DPU6_SMMU_CONTINUE_AFTER_FAULT;

    ArmSmmu4KProgramResult prog = {};
    const ArmSmmu4KStatus st = ArmSmmu4KProgramDisabledContext(&kDpu6SmmuIo, DPU6_SMMU_CB_INDEX, &ctx, 1000u, &prog);
    if (st != ArmSmmu4KSuccess) {
        IOLog("PipaDisplay: apps_smmu CB4 program failed (status=%u phase=%u)\n", (unsigned)st, prog.phase);
        releaseContiguous(gDpu6Smmu.black);
        releaseContiguous(gDpu6Smmu.tables);
        return;
    }
    smmuTlbiAsid(smmu, DPU6_SMMU_ASID);
    const uint32_t sctlr = smmuLoad32(smmu, cbOff);
    if ((sctlr & 1u) == 0u) {
        IOLog("PipaDisplay: apps_smmu CB4 SCTLR M=0 after enable (0x%08x)\n", sctlr);
        releaseContiguous(gDpu6Smmu.black);
        releaseContiguous(gDpu6Smmu.tables);
        return;
    }

    // 6. Register SM8250 DPU v6.0 NativeDpuBackendOps BEFORE publishing native_ufs_dpu_state bit 31
    //    so NativeLegacyDisplay::startDirect() never falls back to SM8550 kCtlFlush (0x15018).
    if (native_dpu_ubwc_ready()) {
        if (gDisp.mdss.va && gDisp.mdss_mapped && gDisp.state.clocks_safe) {
            volatile uint32_t *m_stat = reinterpret_cast<volatile uint32_t *>(gDisp.mdss.va + DPU6_MDSS_UBWC_STATIC_OFF);
            volatile uint32_t *m_ctrl = reinterpret_cast<volatile uint32_t *>(gDisp.mdss.va + DPU6_MDSS_UBWC_CTRL_2_OFF);
            volatile uint32_t *m_pred = reinterpret_cast<volatile uint32_t *>(gDisp.mdss.va + DPU6_MDSS_UBWC_PRED_OFF);
            const uint32_t prev_stat = *m_stat, prev_ctrl = *m_ctrl, prev_pred = *m_pred;
            *m_stat = DPU6_MDSS_UBWC4_STATIC_SM8250;
            *m_ctrl = DPU6_MDSS_UBWC4_CTRL_2_SM8250;
            *m_pred = DPU6_MDSS_UBWC4_PRED_SM8250;
            __asm__ volatile("dsb sy" ::: "memory");
            IOLog("PipaDisplay: MDSS UBWC4 decoder configured (static=0x%x->0x%x ctrl2=%u->%u pred=%u->%u)\n",
                  prev_stat, *m_stat, prev_ctrl, *m_ctrl, prev_pred, *m_pred);
        }
        gPipaDpu6Ops.capabilities |= (DPU6_CAP_UBWC_DIRECT | DPU6_CAP_UBWC_COMPANION);
    }
    if (gCachedDpuXr10 != 0u) {
        gPipaDpu6Ops.capabilities |= DPU6_CAP_10BIT_L10R;
    }
    if (gCachedDpuLayers > 1u) {
        gPipaDpu6Ops.capabilities |= DPU6_BACKEND_CAPS_MULTI_LAYER;
    }
    dpu6FillAbiV2Impl(&gPipaDpu6Ops, gCachedDpuLayers, 0);
    gDpu6Smmu.ready = true;
    const int regRc = native_dpu_register_backend(&gPipaDpu6Ops);
    if (regRc != 0) {
        IOLog("PipaDisplay: native_dpu_register_backend failed (%d)\n", regRc);
        gDpu6Smmu.ready = false;
        smmuStore32(smmu, cbOff, sctlr & ~1u);
        releaseContiguous(gDpu6Smmu.black);
        releaseContiguous(gDpu6Smmu.tables);
        return;
    }
    gDpu6Smmu.backendRegistered = true;
    __atomic_store_n(&native_ufs_dpu_state, (1u << 31) | 1u, __ATOMIC_RELEASE);
    IOLog("PipaDisplay: apps_smmu CB4 live (sctlr=0x%08x asid=0x%x slots=%u window=0x%08llx..0x%08llx) + sm8250-dpu6 backend registered\n",
          sctlr, DPU6_SMMU_ASID, DPU6_SLOT_COUNT,
          (unsigned long long)DPU6_VA_SLOT_WINDOW_LO, (unsigned long long)DPU6_VA_SLOT_WINDOW_HI);
#endif
}

}  // namespace

extern "C" uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count) {
    if (!gDpu6Smmu.ready || !gDpu6Smmu.lock || !gDpu6Smmu.smmuBase || !gDpu6Smmu.tables.virt) return 0u;
    const uint32_t iova = dpu6_smmu_slot_iova(slot);
    if (!iova || !pages || count == 0u || count > DPU6_SLOT_MAX_PAGES) return 0u;

    IOLockLock(gDpu6Smmu.lock);
    uint64_t *slotL3 = reinterpret_cast<uint64_t *>(gDpu6Smmu.tables.virt + gDpu6Smmu.l3VirtOff[slot]);
    const int rc = dpu6_smmu_map_slot_l3(slotL3, pages, count, gDpu6Smmu.blackPhys);
    if (rc == 0) {
        cleanToPoc(slotL3, static_cast<uint64_t>(DPU6_SLOT_L3_TABLES) * DPU6_SMMU_PAGE_BYTES);
        smmuTlbiAsid(gDpu6Smmu.smmuBase, DPU6_SMMU_ASID);
        gDpu6Smmu.mapCount = (gDpu6Smmu.mapCount + 1u) & 0x7fffffffu;
        __atomic_store_n(&native_ufs_dpu_state, (1u << 31) | (gDpu6Smmu.mapCount ? gDpu6Smmu.mapCount : 1u),
                         __ATOMIC_RELEASE);
    }
    IOLockUnlock(gDpu6Smmu.lock);
    return (rc == 0) ? iova : 0u;
}

extern "C" void pipa_display_wait_dpu6_ready(uint32_t timeout_ms) {
    if (!gDisp.started) return;
    for (uint32_t waited = 0u; waited < timeout_ms; waited += 10u) {
        if (__atomic_load_n(&gDpu6InitDone, __ATOMIC_ACQUIRE) != 0u) return;
        IOSleep(10u);
    }
}

