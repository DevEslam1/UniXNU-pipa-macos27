// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of Xiaomi Pad 6 (pipa, SM8250) Hardware Video Codec
// (Qualcomm Venus Iris2 / VPU 1.0 @ 0x0aa00000, videocc @ 0x0abf0000, HFI v6xx / v4 wire protocol).
//
// Boot argument `pipa-venus=<stage>` (default 0 = disabled):
//   1  read-only snapshot of GCC video clocks (0x0010b000), videocc (0x0abf0000: PLL0/GDSCs/CBCRs),
//      and Venus Iris2 wrapper (0x0aa00000: HW_VERSION/INTR_STATUS/SCIACMDARG0, strictly prerequisite-gated)
//   2  enable GCC video branches, videocc Lucid Alpha PLL0 (720 MHz), video_cc_mvs0_clk_src,
//      MVS0C_GDSC/MVS0_GDSC, MVS0C/MVS0 clocks, and apps_smmu (0x15000000) bypass for SIDs 0x2100 & 0x2500
//   3  validate & load squashed ELF32 Xtensa `venus.mbn` into no-map `video_mem` (0x86e00000, 5 MiB),
//      authenticate via Qualcomm SIP SCM SMC64 PAS (VENUS_PAS_ID=9: INIT_IMAGE/MEM_SETUP/AUTH_AND_RESET
//      + SET_REMOTE_STATE), allocate contiguous HFI shared queue table + SFR (< 0xe0000000), run Iris2 boot,
//      and complete HFI_CMD_SYS_INIT + HFI_PROPERTY_SYS_IMAGE_VERSION handshake
//   4  publish `PipaVenus` IOService + `PipaVenusUserClient` bridge supporting H.264, HEVC, and VP9
//      decode/encode sessions, NV12 buffer geometry, ETB/FTB DMA submission, and SPI 174 (INTID 206) drain
//
// Hardware constants and pure helpers live in VenusBoard.h (host-tested by VenusTests.c).
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "PipaVenus.h"
#include "SmmuBypass.h"
#include "VenusBoard.h"
#include "ExtraDriversPolicy.h"

extern IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                  uint32_t *readback, uint64_t *router) __attribute__((weak_import));
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);
extern uint64_t vm_first_phys __attribute__((weak_import));
extern uint64_t vm_last_phys __attribute__((weak_import));
extern const uint8_t native_venus_firmware[] __attribute__((weak_import));
extern const uint32_t native_venus_firmware_size __attribute__((weak_import));

char native_venus_rows[4][120];
volatile uint32_t native_venus_stage_req;
volatile uint32_t native_venus_stage_done;
volatile int native_venus_error;
volatile uint32_t native_venus_hw_version;
volatile uint32_t native_venus_sessions_active;
volatile uint32_t native_venus_frames_submitted;
volatile uint32_t native_venus_frames_completed;
}

class PipaVenusService;
class PipaVenusUserClient;

namespace {

constexpr unsigned kMaxSessions = 16u;
constexpr unsigned kCompletionRingCap = 64u;
constexpr uint32_t kHfiPerQueueBytes = 4096u;
constexpr uint32_t kHfiPollLoops = 4000u;
constexpr uint32_t kVenusIrqStormLimit = 1024u;
constexpr uint64_t kVenusIrqStormWindowUs = 100000ULL; // 100 ms

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
    size_t len = 0;
};

struct VenusSessionSlot {
    bool active = false;
    bool configured = false;
    bool started = false;
    bool displayDelayClientSet = false;
    bool displayDelayEnable = false;
    uint32_t sessionId = 0;
    uint32_t domain = 0;   // HFI_SESSION_TYPE_DEC / HFI_SESSION_TYPE_ENC
    uint32_t codec = 0;    // HFI_VIDEO_CODEC_H264 / HEVC / VP9 / VP8
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t fps = 30;
    uint32_t colorFmt = HFI_COLOR_FORMAT_NV12;
    uint32_t bitDepth = HFI_BIT_DEPTH_8;
    uint32_t oppHz = VENUS_OPP_SVS_LOW_HZ;
    struct venus_nv12_layout nv12 = {};
    struct venus_enc_geometry encGeom = {};
};

struct VenusState {
    Region gcc, videocc, mmio, smmu;
    IOLock *lock = nullptr;
    const uint8_t *fwOverride = nullptr;
    size_t fwOverrideSize = 0;

    IOBufferMemoryDescriptor *pilMetaDesc = nullptr;
    IOBufferMemoryDescriptor *hfiQueueDesc = nullptr;
    IOBufferMemoryDescriptor *sfrDesc = nullptr;
    struct venus_hfi_ring_ctx ring = {};
    uint32_t sharedQSize = 0;
    uint32_t sfrDa = 0;

    struct venus_snapshot snap = {};
    struct venus_clock_report clkRep = {};
    struct venus_smmu_result smmuRes = {};
    struct venus_elf_info elfInfo = {};

    bool hfiReady = false;
    bool pilAuthed = false;
    bool irqAttached = false;
    volatile uint32_t irqPending = 0;
    uint32_t irqStormDrops = 0;
    uint32_t irqBurstCount = 0;
    uint64_t irqBurstStartAbs = 0;
    struct venus_irq_storm_state storm = {};
    bool stormWatchdogStarted = false;
    uint32_t hwVersion = 0;
    uint32_t nextSessionId = 0x100u;
    VenusSessionSlot sessions[kMaxSessions];

    struct venus_hfi_msg_info compRing[kCompletionRingCap];
    unsigned compHead = 0;
    unsigned compTail = 0;
    uint32_t irqCount = 0;
};

VenusState gVenus;
PipaVenusService *gVenusService = nullptr;

bool mapRegion(uint64_t phys, uint64_t len, Region &out, IOOptionBits cacheMode = kIOMapInhibitCache) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    out.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | cacheMode), OSNoRetain);
    mem->release();
    out.va = out.keep ? static_cast<uintptr_t>(out.keep->getVirtualAddress()) : 0;
    out.len = out.va ? static_cast<size_t>(len) : 0;
    return out.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void cleanToPoc(const void *p, size_t len) {
    if (!p || !len) return;
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const size_t line = 4u << ((ctr >> 16) & 15u);
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1u);
    const uintptr_t end = reinterpret_cast<uintptr_t>(p) + len;
    for (; a < end; a += line) {
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

uintptr_t venusWinBase(const VenusState &s, unsigned win) {
    switch (win) {
    case VENUS_WIN_GCC:     return s.gcc.va;
    case VENUS_WIN_VIDEOCC: return s.videocc.va;
    case VENUS_WIN_MMIO:    return s.mmio.va;
    default:                return 0;
    }
}

uint32_t venusIoRd(void *ctx, unsigned win, uint32_t off) {
    uintptr_t b = venusWinBase(*static_cast<VenusState *>(ctx), win);
    return b ? rd32(b, off) : 0xffffffffu;
}

void venusIoWr(void *ctx, unsigned win, uint32_t off, uint32_t val) {
    uintptr_t b = venusWinBase(*static_cast<VenusState *>(ctx), win);
    if (b) wr32(b, off, val);
}

void venusIoDelayUs(void *, unsigned us) {
    if (us >= 2000u) IOSleep(us / 1000u);
    else IODelay(us);
}

uint32_t smmuIoRd(void *ctx, unsigned off) {
    return rd32(reinterpret_cast<uintptr_t>(ctx), off);
}

void smmuIoWr(void *ctx, unsigned off, uint32_t val) {
    wr32(reinterpret_cast<uintptr_t>(ctx), off, val);
}

// Qualcomm SIP SCM SMC64 call (mirrors proven GpuProbe.cpp:844-861).
// Keeps local core IRQs masked across INTERRUPTED (1) resumes and retries V2_EBUSY (-12).
struct ScmRes {
    int64_t a0;
    uint64_t a1;
};

ScmRes scmCall(uint64_t fn, uint64_t arginfo, uint64_t p0, uint64_t p1, uint64_t p2) {
    const boolean_t was = ml_set_interrupts_enabled(FALSE);
    ScmRes out{-1000, 0};
    uint64_t first = fn;
    uint64_t a6 = 0;
    for (unsigned resume = 0, busy = 0; resume < 10000u;) {
        register uint64_t x0 asm("x0") = first;
        register uint64_t x1 asm("x1") = arginfo;
        register uint64_t x2 asm("x2") = p0;
        register uint64_t x3 asm("x3") = p1;
        register uint64_t x4 asm("x4") = p2;
        register uint64_t x5 asm("x5") = 0;
        register uint64_t x6 asm("x6") = a6;
        register uint64_t x7 asm("x7") = 0;
        asm volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                     :: "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
        if (x0 == 1u) {
            first = 1u;
            a6 = x6;
            ++resume;
            continue;
        }
        if (static_cast<int64_t>(x0) == -12 && busy++ < 20u) {
            first = fn;
            a6 = 0u;
            IODelay(30000);
            continue;
        }
        out = ScmRes{static_cast<int64_t>(x0), x1};
        break;
    }
    ml_set_interrupts_enabled(was);
    return out;
}

__attribute__((minsize, format(printf, 2, 3)))
void formatRow(unsigned row, const char *fmt, ...);
void formatRow(unsigned row, const char *fmt, ...) {
    if (row >= 4u) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(native_venus_rows[row], sizeof native_venus_rows[row], fmt, ap);
    va_end(ap);
}

static uint64_t venusNowUs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000ULL;
}

static bool venusStormTryUnmaskLocked(uint64_t nowUs) {
    if (!gVenus.mmio.va || !gVenus.irqAttached) return false;
    if (!venus_storm_try_unmask(&gVenus.storm, nowUs)) return false;
    uint32_t mask = rd32(gVenus.mmio.va, VENUS_REG_WRAPPER_INTR_MASK);
    if (mask & VENUS_WRAPPER_INTR_A2H) {
        wr32(gVenus.mmio.va, VENUS_REG_WRAPPER_INTR_MASK, mask & ~VENUS_WRAPPER_INTR_A2H);
    }
    return true;
}

extern "C" int pipa_venus_storm_watchdog_tick(void) {
    if (!gVenus.lock || !gVenus.hfiReady || !gVenus.irqAttached) return 0;
    uint64_t nowUs = venusNowUs();
    IOLockLock(gVenus.lock);
    bool unmasked = venusStormTryUnmaskLocked(nowUs);
    IOLockUnlock(gVenus.lock);
    return unmasked ? 1 : 0;
}

__attribute__((minsize))
static void venusStormWatchdogThread(void *, wait_result_t) {
    for (;;) {
        IOSleep(50);
        if (!gVenus.hfiReady || !gVenus.irqAttached) continue;
        if (__atomic_load_n(&gVenus.storm.masked, __ATOMIC_ACQUIRE)) {
            pipa_venus_storm_watchdog_tick();
        }
    }
}

// Hardware SPI 174 (INTID 206) ISR with storm guard.
// Clears A2H interrupt and marks pending work for lock-safe HFI queue drain;
// masks A2H and records masked_at_us if burst exceeds kVenusIrqStormLimit so
// venusStormTryUnmaskLocked() / watchdog re-enables A2H cleanly after cooldown.
void venusIrqHandler(void *) {
    if (!gVenus.mmio.va) return;
    uint64_t nowUs = venusNowUs();

    if (venus_storm_record_irq(&gVenus.storm, nowUs)) {
        uint32_t mask = rd32(gVenus.mmio.va, VENUS_REG_WRAPPER_INTR_MASK);
        wr32(gVenus.mmio.va, VENUS_REG_WRAPPER_INTR_MASK, mask | VENUS_WRAPPER_INTR_A2H);
        gVenus.irqStormDrops = gVenus.storm.drops;
        gVenus.irqBurstCount = gVenus.storm.burst_count;
        gVenus.irqBurstStartAbs = gVenus.storm.burst_start_us;
        __atomic_store_n(&gVenus.irqPending, 1u, __ATOMIC_RELEASE);
        return;
    }
    gVenus.irqBurstCount = gVenus.storm.burst_count;
    gVenus.irqBurstStartAbs = gVenus.storm.burst_start_us;

    struct venus_io io = { &gVenus, venusIoRd, venusIoWr, venusIoDelayUs };
    uint32_t st = venus_iris2_ack_irq(&io);
    if (st & (VENUS_WRAPPER_INTR_A2H | VENUS_WRAPPER_INTR_A2HWD_V6)) {
        gVenus.irqCount++;
        __atomic_store_n(&gVenus.irqPending, 1u, __ATOMIC_RELEASE);
    }
}

__attribute__((minsize))
bool attachVenusIrq() {
    if (gVenus.irqAttached) return true;
    if (&armcpu_spi_attach == nullptr || !gVenus.mmio.va) return false;
    venus_storm_init(&gVenus.storm, kVenusIrqStormLimit, kVenusIrqStormWindowUs,
                     VENUS_IRQ_STORM_COOLDOWN_US_DEFAULT);
    uint32_t readback = 0u;
    uint64_t router = ~0ULL;
    if (armcpu_spi_attach(VENUS_GIC_INTID, false, venusIrqHandler, nullptr, &readback, &router) == kIOReturnSuccess) {
        gVenus.irqAttached = true;
        if (!gVenus.stormWatchdogStarted) {
            thread_t th = THREAD_NULL;
            if (kernel_thread_start(venusStormWatchdogThread, nullptr, &th) == KERN_SUCCESS) {
                gVenus.stormWatchdogStarted = true;
                if (th) thread_deallocate(th);
            }
        }
        return true;
    }
    return false;
}

int pushCompletionLocked(const struct venus_hfi_msg_info &mi) {
    unsigned next = (gVenus.compHead + 1u) % kCompletionRingCap;
    if (next == gVenus.compTail) return -1;
    gVenus.compRing[gVenus.compHead] = mi;
    gVenus.compHead = next;
    return 0;
}

bool popCompletionLocked(struct venus_hfi_msg_info &out) {
    if (gVenus.compTail == gVenus.compHead) return false;
    out = gVenus.compRing[gVenus.compTail];
    gVenus.compTail = (gVenus.compTail + 1u) % kCompletionRingCap;
    return true;
}

int hfiSendCmdLocked(const struct venus_io &io, const void *pkt, bool sync) {
    if (!gVenus.hfiReady) return -19;
    uint32_t rxReq = 0;
    int rc = venus_hfi_queue_write(&gVenus.ring.q[VENUS_IFACEQ_CMD_IDX], pkt, &rxReq);
    if (rc != 0) return rc;
    if (sync) {
        gVenus.ring.q[VENUS_IFACEQ_MSG_IDX].qhdr->rx_req = 1u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (rxReq) {
        venus_iris2_ring_doorbell(&io);
    }
    return 0;
}

void hfiDrainMessagesLocked(const struct venus_io &io) {
    if (!gVenus.hfiReady) return;
    uint8_t pkt[512];
    for (unsigned n = 0; n < 32u; ++n) {
        uint32_t txReq = 0;
        int rc = venus_hfi_queue_read(&gVenus.ring.q[VENUS_IFACEQ_MSG_IDX], pkt, sizeof(pkt), &txReq);
        if (rc == -61) break; // ENODATA
        if (txReq) venus_iris2_ring_doorbell(&io);
        if (rc != 0) continue;

        // Determine if session is encoder to decode FBD compressed vs uncompressed
        uint32_t sid = (sizeof(pkt) >= 12u) ? venus_le32(pkt + 8) : 0u;
        int isEnc = 0;
        for (unsigned i = 0; i < kMaxSessions; ++i) {
            if (gVenus.sessions[i].active && gVenus.sessions[i].sessionId == sid) {
                isEnc = (gVenus.sessions[i].domain == HFI_SESSION_TYPE_ENC) ? 1 : 0;
                break;
            }
        }
        struct venus_hfi_msg_info mi;
        if (venus_hfi_parse_msg(pkt, sizeof(pkt), isEnc, &mi) == 0) {
            if (mi.pkt_type == HFI_MSG_SESSION_FILL_BUFFER || mi.pkt_type == HFI_MSG_SESSION_EMPTY_BUFFER) {
                native_venus_frames_completed = native_venus_frames_completed + 1u;
            }
            pushCompletionLocked(mi);
        }
    }
    // Drain debug queue silently without requesting IRQ
    for (unsigned n = 0; n < 16u; ++n) {
        uint32_t txReq = 0;
        if (venus_hfi_queue_read(&gVenus.ring.q[VENUS_IFACEQ_DBG_IDX], pkt, sizeof(pkt), &txReq) != 0) break;
    }
}

__attribute__((minsize))
int pilLoadAndAuthVenus(const uint8_t *fw, size_t fwSize) {
    // 1. Refuse to load if video_mem (0x86e00000+0x500000) overlaps XNU's managed RAM
    if (&vm_first_phys && &vm_last_phys &&
        VENUS_FW_MEM_PHYS + VENUS_FW_MEM_SIZE > vm_first_phys && VENUS_FW_MEM_PHYS < vm_last_phys) {
        return -30;
    }

    // 2. Validate ELF32 LE Tensilica Xtensa PIL image
    int vrc = venus_elf_validate_mbn(fw, fwSize, &gVenus.elfInfo);
    if (vrc != 0) return -31;

    // 3. Stage metadata (ELF header + phdrs + hash segment) in physically contiguous memory for PAS_INIT_IMAGE
    const size_t metaRaw = static_cast<size_t>(gVenus.elfInfo.ehdr_filesz) + gVenus.elfInfo.hash_filesz;
    const size_t metaBytes = (metaRaw + 0xfffu) & ~static_cast<size_t>(0xfffu);
    gVenus.pilMetaDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        metaBytes, 0xFFFFFFF000ULL);
    if (!gVenus.pilMetaDesc || gVenus.pilMetaDesc->prepare() != kIOReturnSuccess) return -32;

    uint8_t *meta = static_cast<uint8_t *>(gVenus.pilMetaDesc->getBytesNoCopy());
    const uint64_t metaPhys = gVenus.pilMetaDesc->getPhysicalSegment(0, nullptr);
    if (!meta || !metaPhys) return -33;
    memset(meta, 0, metaBytes);
    memcpy(meta, fw, gVenus.elfInfo.ehdr_filesz);
    memcpy(meta + gVenus.elfInfo.ehdr_filesz, fw + gVenus.elfInfo.hash_offset, gVenus.elfInfo.hash_filesz);
    cleanToPoc(meta, metaBytes);

    // 4. qcom_scm_pas_init_image(VENUS_PAS_ID=9, metaPhys): ARGS(2, VAL, RW)
    ScmRes r = scmCall(VENUS_SCM_FN_PAS_INIT_IMAGE, 2u | (2u << 6), VENUS_PAS_ID, metaPhys, 0u);
    if (r.a0 || r.a1) return -34;

    // 5. qcom_scm_pas_mem_setup(VENUS_PAS_ID=9, video_mem, span): ARGS(3)
    if (gVenus.elfInfo.relocatable) {
        r = scmCall(VENUS_SCM_FN_PAS_MEM_SETUP, 3u, VENUS_PAS_ID, VENUS_FW_MEM_PHYS, gVenus.elfInfo.load_span);
        if (r.a0 || r.a1) return -35;
    }

    // 6. Copy loadable PT_LOAD segments into no-map video_mem (0x86e00000) with write-combine mapping
    {
        Region fwMap;
        if (!mapRegion(VENUS_FW_MEM_PHYS, VENUS_FW_MEM_SIZE, fwMap, kIOMapWriteCombineCache)) return -36;
        volatile uint8_t *dst = reinterpret_cast<volatile uint8_t *>(fwMap.va);
        const uint64_t relBase = gVenus.elfInfo.relocatable ? gVenus.elfInfo.load_lo : VENUS_FW_MEM_PHYS;
        for (uint16_t i = 0; i < gVenus.elfInfo.phnum; ++i) {
            const uint8_t *ph = fw + gVenus.elfInfo.phoff + static_cast<size_t>(i) * 32u;
            const uint32_t p_type   = venus_le32(ph + 0);
            const uint32_t p_offset = venus_le32(ph + 4);
            const uint32_t p_paddr  = venus_le32(ph + 12);
            const uint32_t p_filesz = venus_le32(ph + 16);
            const uint32_t p_memsz  = venus_le32(ph + 20);
            const uint32_t p_flags  = venus_le32(ph + 24);
            if (p_type != VENUS_ELF_PT_LOAD || ((p_flags >> 24) & 7u) == VENUS_QCOM_SEG_HASH || !p_memsz) continue;
            const uint64_t at = static_cast<uint64_t>(p_paddr) - relBase;
            if (p_paddr < relBase || at + p_memsz > VENUS_FW_MEM_SIZE || p_filesz > p_memsz || p_offset + p_filesz > fwSize) {
                return -37;
            }
            for (uint64_t b = 0; b < p_filesz; ++b) dst[at + b] = fw[p_offset + b];
            for (uint64_t b = p_filesz; b < p_memsz; ++b) dst[at + b] = 0u;
        }
        __asm__ volatile("dsb sy" ::: "memory");
    } // drop CPU mapping before TrustZone locks video_mem

    // 7. qcom_scm_pas_auth_and_reset(VENUS_PAS_ID=9): ARGS(1)
    r = scmCall(VENUS_SCM_FN_PAS_AUTH_AND_RESET, 1u, VENUS_PAS_ID, 0u, 0u);
    if (r.a0 || r.a1) return -38;

    // 8. qcom_scm_set_remote_state(1, 0): ARGS(2) — resume Venus XTSS core (firmware.c:62)
    r = scmCall(VENUS_SCM_FN_SET_REMOTE_STATE, 2u, 1u, 0u, 0u);
    if (r.a0 && r.a0 != -22) return -39;

    gVenus.pilAuthed = true;
    return 0;
}

__attribute__((minsize))
int initHfiAndSysHandshake(const struct venus_io &io) {
    // Allocate HFI queue table + 3x4 KiB rings strictly below VENUS_DMA_ADDR_LIMIT (0xe0000000)
    const uint32_t qBytes = venus_align_up(venus_hfi_table_header_bytes() + kHfiPerQueueBytes * VENUS_IFACEQ_NUM, 4096u);
    gVenus.hfiQueueDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        qBytes, 0xDFFFF000ULL);
    if (!gVenus.hfiQueueDesc || gVenus.hfiQueueDesc->prepare() != kIOReturnSuccess) return -40;

    void *qKva = gVenus.hfiQueueDesc->getBytesNoCopy();
    const uint64_t qPhys = gVenus.hfiQueueDesc->getPhysicalSegment(0, nullptr);
    if (!qKva || !venus_dma_range_valid(qPhys, qBytes)) return -41;

    if (venus_hfi_ring_init(&gVenus.ring, qKva, static_cast<uint32_t>(qPhys), kHfiPerQueueBytes) != 0) return -42;

    // Optional SFR crash buffer below 0xe0000000
    gVenus.sfrDesc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        VENUS_SFR_SIZE, 0xDFFFF000ULL);
    if (gVenus.sfrDesc && gVenus.sfrDesc->prepare() == kIOReturnSuccess) {
        uint64_t sfrPhys = gVenus.sfrDesc->getPhysicalSegment(0, nullptr);
        uint32_t *sfrKva = static_cast<uint32_t *>(gVenus.sfrDesc->getBytesNoCopy());
        if (sfrKva && venus_dma_range_valid(sfrPhys, VENUS_SFR_SIZE)) {
            memset(sfrKva, 0, VENUS_SFR_SIZE);
            sfrKva[0] = VENUS_SFR_SIZE;
            cleanToPoc(sfrKva, VENUS_SFR_SIZE);
            gVenus.sfrDa = static_cast<uint32_t>(sfrPhys);
        }
    }

    cleanToPoc(qKva, qBytes);
    gVenus.sharedQSize = VENUS_SHARED_QSIZE_ALIGN;

    // Boot Iris2 core (preset 0xb0088=0, UC_REGION, SCIACMDARG1/2, INTR_MASK, VIDC_CTRL_INIT)
    int brc = venus_iris2_boot_core(&io, static_cast<uint32_t>(qPhys), gVenus.sharedQSize, gVenus.sfrDa, &gVenus.hwVersion);
    if (brc != 0) return -43;
    native_venus_hw_version = gVenus.hwVersion;
    gVenus.hfiReady = true;

    // Enqueue HFI_CMD_SYS_INIT + HFI_PROPERTY_SYS_IMAGE_VERSION and poll for HFI_MSG_SYS_INIT
    struct venus_hfi_sys_init_pkt initPkt;
    venus_pkt_sys_init(&initPkt);
    if (hfiSendCmdLocked(io, &initPkt, true) != 0) return -44;

    struct venus_hfi_sys_get_prop_pkt verPkt;
    venus_pkt_sys_image_version(&verPkt);
    (void)hfiSendCmdLocked(io, &verPkt, false);

    for (unsigned i = 0; i < kHfiPollLoops; ++i) {
        uint32_t st = venus_iris2_ack_irq(&io);
        if (st & VENUS_WRAPPER_INTR_A2H) {
            gVenus.irqCount++;
            hfiDrainMessagesLocked(io);
            struct venus_hfi_msg_info mi;
            while (popCompletionLocked(mi)) {
                if (mi.pkt_type == HFI_MSG_SYS_INIT) {
                    return (mi.error_type == HFI_ERR_NONE) ? 0 : -45;
                }
            }
        }
        IODelay(250);
    }
    return -46; // HFI_MSG_SYS_INIT timeout
}

VenusSessionSlot *findSessionLocked(uint32_t sid) {
    for (unsigned i = 0; i < kMaxSessions; ++i) {
        if (gVenus.sessions[i].active && gVenus.sessions[i].sessionId == sid) return &gVenus.sessions[i];
    }
    return nullptr;
}

} // namespace

// ============================================================================
// Stage 4: IOKit `PipaVenusService` & `PipaVenusUserClient`
// ============================================================================

class PipaVenusService : public IOService {
    OSDeclareDefaultStructors(PipaVenusService)
public:
    bool start(IOService *provider) override {
        if (!IOService::start(provider)) return false;
        setProperty("IOClass", "PipaVenusService");
        setProperty("IOUserClientClass", "PipaVenusUserClient");
        setProperty("Hardware", "Qualcomm SM8250 Venus Iris2 (VPU 1.0)");
        setProperty("FirmwareName", "qcom/sm8250/xiaomi/pipa/venus.mbn");
        setProperty("CodecsDecode", "H.264,HEVC,VP9,VP8");
        setProperty("CodecsEncode", "H.264,HEVC,VP8");
        setProperty("MaxResolution", "4096x2160@60");
        setProperty("HardwareVersion", static_cast<uint64_t>(gVenus.hwVersion), 32);
        setProperty("PasId", static_cast<uint64_t>(VENUS_PAS_ID), 32);
        setProperty("GicIntId", static_cast<uint64_t>(VENUS_GIC_INTID), 32);
        setProperty("HfiReady", gVenus.hfiReady);
        setProperty(smmu_dma_noncoherent_key(), kOSBooleanTrue);
        setProperty("DisplayDelaySupport", true);
        setProperty("DisplayDelayMax", static_cast<uint64_t>(0u), 32);
        setProperty("IrqAttached", gVenus.irqAttached);
        struct venus_vt_readiness vt = {};
        venus_vt_check_readiness(gVenus.hfiReady ? 1 : 0, gVenus.irqAttached ? 1 : 0,
                                 gVenus.storm.masked ? 1 : 0,
                                 HFI_SESSION_TYPE_DEC, HFI_VIDEO_CODEC_H264, HFI_BIT_DEPTH_8, &vt);
        setProperty("VideoToolboxReady", vt.vt_ready != 0u);
        setProperty("IrisGen1FixMask", static_cast<uint64_t>(vt.fix_mask), 32);
        setProperty("IrqStormCooldownUs", static_cast<uint64_t>(gVenus.storm.cooldown_us), 64);
        setProperty("IrqStormDrops", static_cast<uint64_t>(gVenus.storm.drops), 32);
        setProperty("IrqStormUnmasks", static_cast<uint64_t>(gVenus.storm.unmask_count), 32);
        registerService();
        return true;
    }
};

OSDefineMetaClassAndStructors(PipaVenusService, IOService)

static uint32_t abiCodecToHfi(uint32_t codecBit) {
    switch (codecBit) {
    case PIPA_VENUS_CODEC_H264: return HFI_VIDEO_CODEC_H264;
    case PIPA_VENUS_CODEC_HEVC: return HFI_VIDEO_CODEC_HEVC;
    case PIPA_VENUS_CODEC_VP9:  return HFI_VIDEO_CODEC_VP9;
    case PIPA_VENUS_CODEC_VP8:  return HFI_VIDEO_CODEC_VP8;
    default:                    return 0u;
    }
}

static uint32_t abiPixfmtToHfi(uint32_t pixfmt) {
    if (pixfmt == PIPA_VENUS_PIXFMT_NV12) return HFI_COLOR_FORMAT_NV12;
    if (pixfmt == PIPA_VENUS_PIXFMT_P010) return HFI_COLOR_FORMAT_P010;
    return 0u;
}

static void fillCapsLocked(struct pipa_venus_caps *out) {
    memset(out, 0, sizeof(*out));
    out->abi_version    = PIPA_MEDIA_ABI_VERSION;
    out->hw_version     = gVenus.hwVersion;
    out->hfi_ready      = gVenus.hfiReady ? 1u : 0u;
    out->codec_mask_dec = PIPA_VENUS_CODEC_H264 | PIPA_VENUS_CODEC_HEVC | PIPA_VENUS_CODEC_VP9 | PIPA_VENUS_CODEC_VP8;
    out->codec_mask_enc = PIPA_VENUS_CODEC_H264 | PIPA_VENUS_CODEC_HEVC | PIPA_VENUS_CODEC_VP8;
    out->max_width      = PIPA_VENUS_MAX_WIDTH;
    out->max_height     = PIPA_VENUS_MAX_HEIGHT;
    out->max_sessions   = kMaxSessions;
    out->max_load_mbps  = VENUS_MAX_LOAD_MBPS;
    out->flags          = PIPA_VENUS_CAP_LINEAR_ONLY | PIPA_VENUS_CAP_P010_LINEAR;
    out->dma_limit      = VENUS_DMA_ADDR_LIMIT;
    out->cp_size        = VENUS_CP_SIZE;
}

class PipaVenusUserClient : public IOUserClient {
    OSDeclareDefaultStructors(PipaVenusUserClient)
public:
    bool initWithTask(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties) override {
        return IOUserClient::initWithTask(owningTask, securityID, type, properties);
    }

    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *dispatch, OSObject *target, void *reference) override {
        (void)dispatch;
        (void)target;
        (void)reference;
        if (!args || selector >= PIPA_VENUS_UC_SELECTOR_COUNT) return kIOReturnBadArgument;

        struct venus_io io = { &gVenus, venusIoRd, venusIoWr, venusIoDelayUs };
        IOLockLock(gVenus.lock);
        IOReturn ret = kIOReturnSuccess;
        struct pipa_venus_caps caps;
        fillCapsLocked(&caps);

        switch (selector) {
        case PIPA_VENUS_UC_GET_CAPS:
            if (!args->structureOutput || args->structureOutputSize < sizeof(caps)) {
                ret = kIOReturnBadArgument;
                break;
            }
            memcpy(args->structureOutput, &caps, sizeof(caps));
            args->structureOutputSize = sizeof(caps);
            break;

        case PIPA_VENUS_UC_CREATE_SESSION: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_create_req) ||
                !args->structureOutput || args->structureOutputSize < sizeof(struct pipa_venus_create_resp)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_create_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            if (pipa_venus_validate_create(&req, &caps) != 0) { ret = kIOReturnUnsupported; break; }
            uint32_t codec = abiCodecToHfi(req.codec_bit);
            if (!venus_codec_supported(req.domain, codec)) { ret = kIOReturnUnsupported; break; }
            VenusSessionSlot *slot = nullptr;
            for (unsigned i = 0; i < kMaxSessions; ++i) {
                if (!gVenus.sessions[i].active) { slot = &gVenus.sessions[i]; break; }
            }
            if (!slot) { ret = kIOReturnNoResources; break; }
            *slot = VenusSessionSlot{};
            slot->active = true;
            slot->sessionId = ++gVenus.nextSessionId;
            slot->domain = req.domain;
            slot->codec = codec;
            native_venus_sessions_active = native_venus_sessions_active + 1u;

            if (gVenus.hfiReady) {
                struct venus_hfi_session_init_pkt pkt;
                if (venus_pkt_session_init(&pkt, slot->sessionId, req.domain, codec) == 0) {
                    (void)hfiSendCmdLocked(io, &pkt, true);
                }
            }
            struct pipa_venus_create_resp resp = { slot->sessionId, 0u };
            memcpy(args->structureOutput, &resp, sizeof(resp));
            args->structureOutputSize = sizeof(resp);
            break;
        }

        case PIPA_VENUS_UC_CONFIGURE_SESSION: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_config_req) ||
                !args->structureOutput || args->structureOutputSize < sizeof(struct pipa_venus_config_resp)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_config_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            if (pipa_venus_validate_config(&req, &caps) != 0) { ret = kIOReturnBadArgument; break; }
            uint32_t hfiFmt = abiPixfmtToHfi(req.pixel_format);
            if (!hfiFmt || !venus_color_fmt_is_linear(hfiFmt)) { ret = kIOReturnUnsupported; break; }
            VenusSessionSlot *slot = findSessionLocked(req.session_id);
            if (!slot) { ret = kIOReturnNotFound; break; }
            struct venus_nv12_layout layout;
            uint32_t opp = venus_select_opp_hz(req.width, req.height, req.fps);
            int lrc = (hfiFmt == HFI_COLOR_FORMAT_P010)
                          ? venus_p010_calc_layout(req.width, req.height, &layout)
                          : venus_nv12_calc_layout(req.width, req.height, &layout);
            if (lrc != 0 || opp == 0u) { ret = kIOReturnBadArgument; break; }
            slot->width = req.width;
            slot->height = req.height;
            slot->fps = req.fps;
            slot->colorFmt = hfiFmt;
            // iris-gen1 0201: publish decoded bit depth before selecting P010/NV12 capture format.
            slot->bitDepth = (hfiFmt == HFI_COLOR_FORMAT_P010) ? HFI_BIT_DEPTH_10 : HFI_BIT_DEPTH_8;
            slot->oppHz = opp;
            slot->nv12 = layout;
            if (slot->domain == HFI_SESSION_TYPE_ENC) {
                (void)venus_enc_calc_geometry(req.width, req.height, 0u, 0u, &slot->encGeom);
            }
            slot->configured = true;

            if (gVenus.hfiReady) {
                struct venus_hfi_session_prop_framesize_pkt fsz;
                struct venus_hfi_session_prop_format_pkt cf;
                struct venus_hfi_session_hdr cmd;
                uint32_t rawBuf = (slot->domain == HFI_SESSION_TYPE_DEC) ? HFI_BUFFER_OUTPUT : HFI_BUFFER_INPUT;
                // iris-gen1 0195: SM8250 VP9 decode requires explicit non-secure session before LOAD_RESOURCES.
                if (venus_vp9_needs_nonsecure_init(slot->domain, slot->codec)) {
                    struct venus_hfi_session_prop_u32_pkt sec;
                    venus_pkt_session_set_secure(&sec, req.session_id, 0u);
                    (void)hfiSendCmdLocked(io, &sec, false);
                }
                // iris-gen1 0194: preserve firmware default output order unless client explicitly sets control.
                if (slot->domain == HFI_SESSION_TYPE_DEC) {
                    uint32_t order = 0u;
                    if (venus_dec_display_delay_order(slot->displayDelayClientSet ? 1 : 0,
                                                      slot->displayDelayEnable ? 1 : 0,
                                                      0u, &order) == 1) {
                        struct venus_hfi_session_prop_u32_pkt oo;
                        if (venus_pkt_session_set_output_order(&oo, req.session_id, order) == 0) {
                            (void)hfiSendCmdLocked(io, &oo, false);
                        }
                    }
                }
                // iris-gen1 0191: on encoder send visible requested crop size, not aligned buffer size.
                uint32_t hfiW = req.width;
                uint32_t hfiH = req.height;
                if (slot->domain == HFI_SESSION_TYPE_ENC) {
                    venus_enc_frame_size_for_hfi(&slot->encGeom, &hfiW, &hfiH);
                }
                venus_pkt_session_set_framesize(&fsz, req.session_id, rawBuf, hfiW, hfiH);
                (void)hfiSendCmdLocked(io, &fsz, false);
                if (venus_pkt_session_set_format(&cf, req.session_id, rawBuf, hfiFmt) == 0) {
                    (void)hfiSendCmdLocked(io, &cf, false);
                }
                // iris-gen1 0173/0201: send requested 256B P010 / 128B NV12 plane stride constraints.
                if (slot->domain == HFI_SESSION_TYPE_DEC) {
                    struct venus_plane_constraints pc;
                    struct venus_hfi_session_prop_constraints_pkt pcp;
                    if (venus_capture_constraints_init(hfiFmt, &pc) == 0 &&
                        venus_pkt_session_set_plane_constraints(&pcp, req.session_id, &pc) == 0) {
                        (void)hfiSendCmdLocked(io, &pcp, false);
                    }
                }
                if (!slot->started) {
                    venus_pkt_session_cmd(&cmd, req.session_id, HFI_CMD_SESSION_LOAD_RESOURCES);
                    (void)hfiSendCmdLocked(io, &cmd, false);
                    venus_pkt_session_cmd(&cmd, req.session_id, HFI_CMD_SESSION_START);
                    (void)hfiSendCmdLocked(io, &cmd, true);
                    slot->started = true;
                }
            }
            struct pipa_venus_config_resp resp = {
                layout.y_stride, layout.y_scanlines, layout.uv_offset,
                layout.total_bytes, opp, req.pixel_format
            };
            memcpy(args->structureOutput, &resp, sizeof(resp));
            args->structureOutputSize = sizeof(resp);
            break;
        }

        case PIPA_VENUS_UC_SUBMIT_INPUT: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_submit_req)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_submit_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            if (pipa_venus_validate_submit(&req, &caps) != 0) { ret = kIOReturnBadArgument; break; }
            VenusSessionSlot *slot = findSessionLocked(req.session_id);
            if (!slot || !slot->configured) { ret = kIOReturnNotReady; break; }
            if (!gVenus.hfiReady) { ret = kIOReturnOffline; break; }

            int rc = 0;
            if (slot->domain == HFI_SESSION_TYPE_DEC) {
                struct venus_hfi_session_etb_dec_pkt etb;
                rc = venus_pkt_session_etb_dec(&etb, req.session_id, req.dma_addr, req.alloc_len,
                                               req.filled_len, 0u, req.pts_us, req.flags, req.tag);
                if (rc == 0) rc = hfiSendCmdLocked(io, &etb, false);
            } else {
                struct venus_hfi_session_etb_enc_pkt etb;
                rc = venus_pkt_session_etb_enc(&etb, req.session_id, req.dma_addr, req.alloc_len,
                                               req.filled_len, 0u, req.pts_us, req.flags, req.tag);
                if (rc == 0) rc = hfiSendCmdLocked(io, &etb, false);
            }
            if (rc != 0) ret = (rc == -28) ? kIOReturnNoSpace : kIOReturnBadArgument;
            else native_venus_frames_submitted = native_venus_frames_submitted + 1u;
            break;
        }

        case PIPA_VENUS_UC_SUBMIT_OUTPUT: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_output_req)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_output_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            if (pipa_venus_validate_output(&req, &caps) != 0) { ret = kIOReturnBadArgument; break; }
            VenusSessionSlot *slot = findSessionLocked(req.session_id);
            if (!slot || !slot->configured) { ret = kIOReturnNotReady; break; }
            if (!gVenus.hfiReady) { ret = kIOReturnOffline; break; }
            struct venus_hfi_session_ftb_pkt ftb;
            int rc = venus_pkt_session_ftb(&ftb, req.session_id, 0u, req.dma_addr, req.alloc_len, req.tag);
            if (rc == 0) rc = hfiSendCmdLocked(io, &ftb, false);
            if (rc != 0) ret = (rc == -28) ? kIOReturnNoSpace : kIOReturnBadArgument;
            break;
        }

        case PIPA_VENUS_UC_POLL_COMPLETION: {
            if (!args->structureOutput || args->structureOutputSize < sizeof(struct pipa_venus_completion)) {
                ret = kIOReturnBadArgument;
                break;
            }
            if (gVenus.hfiReady) {
                if (__atomic_exchange_n(&gVenus.irqPending, 0u, __ATOMIC_ACQUIRE) != 0u || !gVenus.irqAttached) {
                    uint32_t st = venus_iris2_ack_irq(&io);
                    if (st & VENUS_WRAPPER_INTR_A2H) gVenus.irqCount++;
                }
                hfiDrainMessagesLocked(io);
                if (gVenus.irqAttached && gVenus.storm.masked) {
                    venusStormTryUnmaskLocked(venusNowUs());
                }
            }
            struct venus_hfi_msg_info mi;
            if (!popCompletionLocked(mi)) { ret = kIOReturnNotFound; break; }
            // iris-gen1 0196: zero payload on error buffers while preserving pts_us.
            uint32_t filledLen = 0u;
            uint64_t ptsUs = 0ULL;
            venus_completion_preserve_pts(&mi, &filledLen, &ptsUs);
            struct pipa_venus_completion comp = {
                mi.pkt_type, mi.session_id, mi.tag, filledLen,
                mi.error_type, mi.flags, ptsUs
            };
            memcpy(args->structureOutput, &comp, sizeof(comp));
            args->structureOutputSize = sizeof(comp);
            break;
        }

        case PIPA_VENUS_UC_FLUSH_SESSION: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_flush_req)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_flush_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            VenusSessionSlot *slot = findSessionLocked(req.session_id);
            if (!slot) { ret = kIOReturnNotFound; break; }
            if (gVenus.hfiReady) {
                struct venus_hfi_session_flush_pkt fl;
                venus_pkt_session_flush(&fl, req.session_id, req.flush_type ? req.flush_type : HFI_FLUSH_ALL);
                (void)hfiSendCmdLocked(io, &fl, true);
            }
            break;
        }

        case PIPA_VENUS_UC_DESTROY_SESSION: {
            if (!args->structureInput || args->structureInputSize < sizeof(struct pipa_venus_destroy_req)) {
                ret = kIOReturnBadArgument;
                break;
            }
            struct pipa_venus_destroy_req req;
            memcpy(&req, args->structureInput, sizeof(req));
            VenusSessionSlot *slot = findSessionLocked(req.session_id);
            if (!slot) { ret = kIOReturnNotFound; break; }
            if (gVenus.hfiReady) {
                struct venus_hfi_session_hdr cmd;
                if (slot->started) {
                    venus_pkt_session_cmd(&cmd, req.session_id, HFI_CMD_SESSION_STOP);
                    (void)hfiSendCmdLocked(io, &cmd, false);
                    venus_pkt_session_cmd(&cmd, req.session_id, HFI_CMD_SESSION_RELEASE_RESOURCES);
                    (void)hfiSendCmdLocked(io, &cmd, false);
                }
                venus_pkt_session_cmd(&cmd, req.session_id, HFI_CMD_SYS_SESSION_END);
                (void)hfiSendCmdLocked(io, &cmd, true);
            }
            slot->active = false;
            if (native_venus_sessions_active > 0u) native_venus_sessions_active = native_venus_sessions_active - 1u;
            break;
        }
        }

        IOLockUnlock(gVenus.lock);
        return ret;
    }
};

OSDefineMetaClassAndStructors(PipaVenusUserClient, IOUserClient)

// ============================================================================
// Public Entry Points
// ============================================================================

extern "C" void pipa_venus_set_firmware(const uint8_t *data, size_t size) {
    gVenus.fwOverride = data;
    gVenus.fwOverrideSize = size;
}

extern "C" void pipa_venus_probe(void) {
    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-venus", &rawStage, sizeof(rawStage)) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof(extraArg));
    uint32_t stage = pipa_extra_resolve_stage(PIPA_EXTRA_VENUS, hasExplicit, rawStage, extraArg);
    if (stage == 0u) {
        return;
    }
    native_venus_stage_req = stage;
    native_venus_stage_done = 0u;
    native_venus_error = 0;

    if (!gVenus.lock) gVenus.lock = IOLockAlloc();
    if (!gVenus.lock) {
        native_venus_error = -1;
        formatRow(0, "venus err=-1 lock alloc failed");
        IOLog("PipaVenus: %s\n", native_venus_rows[0]);
        return;
    }

    // Map GCC video page, videocc, Venus Iris2 MMIO, and apps_smmu
    unsigned have = 0u;
    if (mapRegion(VENUS_GCC_VIDEO_PAGE, VENUS_GCC_VIDEO_PAGE_SIZE, gVenus.gcc)) have |= (1u << VENUS_WIN_GCC);
    if (mapRegion(VENUS_VIDEOCC_BASE, VENUS_VIDEOCC_SIZE, gVenus.videocc))      have |= (1u << VENUS_WIN_VIDEOCC);
    if (mapRegion(VENUS_MMIO_BASE, VENUS_MMIO_SIZE, gVenus.mmio))               have |= (1u << VENUS_WIN_MMIO);
    bool haveSmmu = mapRegion(VENUS_APPS_SMMU_BASE, VENUS_APPS_SMMU_SIZE, gVenus.smmu);

    struct venus_io io = { &gVenus, venusIoRd, venusIoWr, venusIoDelayUs };

    // ---- Stage 1: Read-only hardware snapshot ----
    venus_snapshot_read(&io, have, &gVenus.snap);
    if (gVenus.snap.venus_read) {
        gVenus.hwVersion = gVenus.snap.hw_version;
        native_venus_hw_version = gVenus.hwVersion;
    }
    formatRow(0, "venus s1 gcc=%x/%x cc=%d gdsc=%x/%x ver=%x",
              gVenus.snap.gcc_ahb, gVenus.snap.gcc_axi0, gVenus.snap.videocc_read,
              gVenus.snap.mvs0c_gdscr, gVenus.snap.mvs0_gdscr, gVenus.snap.hw_version);
    IOLog("PipaVenus: %s\n", native_venus_rows[0]);
    native_venus_stage_done = 1u;
    if (stage < 2u) return;

    // ---- Stage 2: Clocks, Lucid PLL0, GDSCs, and apps_smmu bypass (0x2100/0x2500) ----
    if (!(have & (1u << VENUS_WIN_GCC)) || !(have & (1u << VENUS_WIN_VIDEOCC))) {
        native_venus_error = -2;
        formatRow(1, "venus s2 err=-2 missing gcc/videocc map");
        return;
    }
    int clkRc = venus_power_clocks_enable(&io, &gVenus.clkRep);
    if (clkRc != 0) {
        native_venus_error = clkRc;
        formatRow(1, "venus s2 err=%d clk_step=%u pll0=%x", clkRc, gVenus.clkRep.step_failed, gVenus.clkRep.pll0_mode);
        return;
    }
    if (have & (1u << VENUS_WIN_MMIO)) {
        gVenus.hwVersion = rd32(gVenus.mmio.va, VENUS_REG_WRAPPER_HW_VERSION);
        native_venus_hw_version = gVenus.hwVersion;
    }

    int smmuRc = -1;
    if (haveSmmu) {
        struct smmu_io sio = { reinterpret_cast<void *>(gVenus.smmu.va), smmuIoRd, smmuIoWr };
        smmuRc = venus_smmu_configure_streams(&sio, 0x80000000ULL, 0x50000000ULL, &gVenus.smmuRes);
    }
    formatRow(1, "venus s2 pll0=%x gdsc=%x/%x smmu=%d slots=%u/%u b=%u ver=%x",
              gVenus.clkRep.pll0_mode, gVenus.clkRep.mvs0c_gdscr, gVenus.clkRep.mvs0_gdscr,
              smmuRc, gVenus.smmuRes.primary.slot, gVenus.smmuRes.secondary.slot,
              gVenus.smmuRes.primary.bank, gVenus.hwVersion);
    if (smmuRc != 0) {
        native_venus_error = -12;
        return;
    }
    native_venus_stage_done = 2u;
    if (stage < 3u) return;

    // ---- Stage 3: PIL Xtensa firmware auth (PAS ID 9) + Iris2 boot + HFI SYS_INIT ----
    const uint8_t *fwData = gVenus.fwOverride;
    size_t fwSize = gVenus.fwOverrideSize;
    if (!fwData && &native_venus_firmware && &native_venus_firmware_size) {
        fwData = native_venus_firmware;
        fwSize = native_venus_firmware_size;
    }

    if (!fwData || fwSize == 0u) {
        native_venus_error = -19; // ENODEV: venus.mbn not linked/registered (stage via extract-venus-firmware.py)
        formatRow(2, "venus s3 err=-19 no venus.mbn payload (pas=%u mem=%llx)",
                  VENUS_PAS_ID, static_cast<unsigned long long>(VENUS_FW_MEM_PHYS));
        IOLog("PipaVenus: %s\n", native_venus_rows[2]);
        return;
    }

    int pilRc = pilLoadAndAuthVenus(fwData, fwSize);
    if (pilRc != 0) {
        native_venus_error = pilRc;
        formatRow(2, "venus s3 err=%d pil pas=%u ph=%u span=%x",
                  pilRc, VENUS_PAS_ID, gVenus.elfInfo.phnum, gVenus.elfInfo.load_span);
        IOLog("PipaVenus: %s\n", native_venus_rows[2]);
        return;
    }

    int hfiRc = initHfiAndSysHandshake(io);
    if (hfiRc != 0) {
        native_venus_error = hfiRc;
        formatRow(2, "venus s3 err=%d pil=ok hfi_init failed da=%x", hfiRc, gVenus.ring.base_da);
        IOLog("PipaVenus: %s\n", native_venus_rows[2]);
        return;
    }

    // Attach hardware SPI 174 (INTID 206) IRQ; fall back cleanly to polling if attach fails.
    bool irqOk = attachVenusIrq();
    formatRow(2, "venus s3 ok pas=%u span=%x hfi_da=%x ver=%x irq=%s",
              VENUS_PAS_ID, gVenus.elfInfo.load_span, gVenus.ring.base_da, gVenus.hwVersion,
              irqOk ? "hw" : "poll");
    IOLog("PipaVenus: %s\n", native_venus_rows[2]);
    native_venus_stage_done = 3u;
    if (stage < 4u) return;

    // ---- Stage 4: Publish PipaVenusService + PipaVenusUserClient ----
    // PipaVenus.cpp is compiled in the first-pass archive with standard __mod_init_func;
    // verify OSMetaClass registration instead of re-invoking preModLoad/static_init.
    const OSSymbol *svcSym = OSSymbol::withCStringNoCopy("PipaVenusService");
    const OSMetaClass *svcMeta = svcSym ? OSMetaClass::getMetaClassWithName(svcSym) : nullptr;
    if (svcSym) svcSym->release();
    if (!svcMeta) {
        native_venus_error = -49;
        formatRow(3, "venus s4 err=-49 PipaVenusService OSMetaClass not registered");
        IOLog("PipaVenus: %s\n", native_venus_rows[3]);
        return;
    }

    if (!gVenusService) {
        PipaVenusService *svc = OSTypeAlloc(PipaVenusService);
        if (svc && svc->init()) {
            IOService *root = IOService::getPlatform();
            if (root && svc->attach(root) && svc->start(root)) {
                gVenusService = svc;
            } else {
                svc->release();
            }
        } else if (svc) {
            svc->release();
        }
    }
    if (!gVenusService) {
        native_venus_error = -50;
        formatRow(3, "venus s4 err=-50 IOService publish failed");
        IOLog("PipaVenus: %s\n", native_venus_rows[3]);
        return;
    }
    formatRow(3, "venus s4 ok svc=PipaVenusService codecs=H264,HEVC,VP9 irq=%u(%s)",
              VENUS_GIC_INTID, irqOk ? "hw" : "poll");
    IOLog("PipaVenus: %s\n", native_venus_rows[3]);
    native_venus_stage_done = 4u;
}
