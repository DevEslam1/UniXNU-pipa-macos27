// SPDX-License-Identifier: BSD-2-Clause-Patent
// Kernel IOService & IOUserClient bridge for Direct Adreno 650 Metal (`PipaHakiosMetal`) on
// Xiaomi Pad 6 (pipa, SM8250) under UniXNU (macOS 27 / iPadOS).
//
// Attribution:
//   - Selector ABI (0x09, 0x40..0x4b, 0x7b/0x7d userptr, 0x7e IOSurface, 0x7f scanout) informed
//     by HakiOS `drivers/iokit/BoardGPU.cpp` (APSL-2.0) and `hakios-metal` (MIT); written cleanly
//     for UniXNU-pipa.
//   - Zero-copy display scanout weak-imports `pipa_display_present_phys()` from `PipaDisplay.cpp`.
//   - Strictly gated behind opt-in boot arg `pipa-metal=hakios` (default remains `pipa-metal=turnip`).
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <string.h>

#include "PipaHakiosMetalBridge.h"
extern "C" {
#include "HakiosMetalBridgeBoard.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_arg_str(const char *arg_string, char *arg_ptr, int strlen);
void IOSleep(unsigned milliseconds);
#ifndef copyin
int copyin(const user_addr_t uaddr, void *kaddr, size_t len);
#endif
void flush_dcache64(addr64_t addr, unsigned count, int phys);
void pipa_hakios_metal_static_init(void) __asm__("__GLOBAL__sub_I_PipaHakiosMetalBridge.cpp");

// Weak-imported zero-copy display scanout & VSync hooks from package/PipaDisplay.cpp:
extern int pipa_display_present_phys(uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride)
    __attribute__((weak_import));
extern int pipa_display_wait_vsync(uint32_t timeout_us) __attribute__((weak_import));
// Weak-imported Adreno 650 ring-0 submission & fence hooks from package/GpuProbe.cpp:
extern int pipa_gpu_submit_ibs(const uint64_t *ib_addrs, const uint32_t *ib_dwords,
                               uint32_t cmd_count, uint32_t *fence_out) __attribute__((weak_import));
extern int pipa_gpu_wait_fence(uint32_t fence, uint64_t timeout_us) __attribute__((weak_import));

char native_hakios_metal_row[160];
volatile uint32_t native_hakios_metal_stats[16];
volatile int native_hakios_metal_error;
}

class PipaHakiosMetalUserClient;

class PipaHakiosMetalService : public IOService {
    OSDeclareDefaultStructors(PipaHakiosMetalService)
public:
    bool start(IOService *provider) override;
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
                           OSDictionary *properties, IOUserClient **handler) override;
    void publishProperties();
private:
    void setU32(const char *key, uint32_t val);
};

class PipaHakiosMetalUserClient : public IOUserClient {
    OSDeclareDefaultStructors(PipaHakiosMetalUserClient)
public:
    bool initWithTask(task_t owningTask, void *securityToken, UInt32 type,
                      OSDictionary *properties) override;
    bool start(IOService *provider) override;
    IOReturn clientClose(void) override;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
                                 IOMemoryDescriptor **memory) override;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                            IOExternalMethodDispatch *dispatch, OSObject *target,
                            void *reference) override;
    void free(void) override;
private:
    task_t fTask;
    IOLock *fLock;
    hmb_client_t *fState;
    hmb_ops_t fOps;
    uint32_t fNextFence;
    uint64_t fFaults;
    bool fClosing;
    void publishTelemetry();
};

OSDefineMetaClassAndStructors(PipaHakiosMetalService, IOService)
OSDefineMetaClassAndStructors(PipaHakiosMetalUserClient, IOUserClient)

namespace {

volatile int gHakiosMetalActive = 0;
PipaHakiosMetalService *gService = nullptr;

int errToIOReturn(int rc) {
    switch (rc) {
    case 0:    return kIOReturnSuccess;
    case -2:   return kIOReturnNotFound;
    case -12:  return kIOReturnNoMemory;
    case -13:  return kIOReturnNotPrivileged;
    case -14:  return kIOReturnVMError;
    case -16:  return kIOReturnBusy;
    case -22:  return kIOReturnBadArgument;
    case -38:  return kIOReturnUnsupported;
    case -75:  return kIOReturnOverrun;
    case -110: return kIOReturnTimeout;
    default:   return kIOReturnError;
    }
}

struct KernelOpsCtx {
    task_t task;
    uint32_t *next_fence;
    uint64_t *faults;
    IOLock *lock;
};

int kernAllocBo(void *, uint64_t size, uint32_t, uint64_t *phys_out, void **backing_out) {
    IOBufferMemoryDescriptor *md = nullptr;
    // Prefer < 4 GiB physically contiguous RAM for scanout-sized BOs (<= 32 MiB) so 0x7f zero-copy
    // DPU scanout avoids -EOVERFLOW without enabling the apps SMMU P1c translation gate.
    if (size <= (32ULL << 20)) {
        md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            kIODirectionInOut | kIOMemoryKernelUserShared | kIOMemoryPhysicallyContiguous | kIOMapWriteCombineCache,
            static_cast<vm_size_t>(size), 0xfffff000ULL);
    }
    if (!md) {
        md = IOBufferMemoryDescriptor::inTaskWithOptions(
            kernel_task, kIODirectionInOut | kIOMemoryKernelUserShared | kIOMapWriteCombineCache,
            static_cast<vm_size_t>(size), page_size);
    }
    if (!md) return -12;
    if (md->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        md->release();
        return -12;
    }
    IOByteCount segLen = 0;
    *phys_out = static_cast<uint64_t>(md->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone));
    if (static_cast<uint64_t>(segLen) < size) {  // callers treat phys as one contiguous run
        md->complete();
        md->release();
        return -12;
    }
    *backing_out = md;
    return 0;
}

int kernPinUserptr(void *vctx, uint64_t user_addr, uint64_t size, uint32_t flags,
                   uint64_t *phys_out, void **backing_out) {
    auto *ctx = static_cast<KernelOpsCtx *>(vctx);
    if (!ctx || !ctx->task) return -22;
    IOOptionBits dir = (flags & HMB_BO_GPU_READONLY) ? kIODirectionOut : kIODirectionInOut;
    IOMemoryDescriptor *md = IOMemoryDescriptor::withAddressRange(
        static_cast<mach_vm_address_t>(user_addr), static_cast<mach_vm_size_t>(size),
        dir, ctx->task);
    if (!md) return -12;
    if (md->prepare(dir) != kIOReturnSuccess) {
        md->release();
        return -14;
    }
    IOByteCount segLen = 0;
    *phys_out = static_cast<uint64_t>(md->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone));
    if (static_cast<uint64_t>(segLen) < size) {  // callers treat phys as one contiguous run
        md->complete();
        md->release();
        return -22;
    }
    *backing_out = md;
    return 0;
}

// Weak-imported hook allowing a board/display module (e.g. LegacyDisplayProbe / IOSurfaceRoot bridge)
// to resolve an IOSurfaceID into physical backing + geometry without hard-linking private IOSurface headers.
extern "C" __attribute__((weak)) int pipa_iosurface_lookup_by_id(uint32_t,
                                                                   uint64_t *,
                                                                   uint64_t *,
                                                                   uint32_t *,
                                                                   uint32_t *,
                                                                   uint32_t *,
                                                                   uint32_t *,
                                                                   void **) {
    return -2;
}

int kernLookupIoSurface(void *, uint32_t surface_id, hmb_surface_desc_t *desc_out) {
    if (!desc_out || surface_id == 0u || surface_id == 0xffffffffu) return -22;
    if (&pipa_iosurface_lookup_by_id != nullptr) {
        uint64_t phys = 0u, sz = 0u;
        uint32_t w = 0u, h = 0u, pitch = 0u, fourcc = 0u;
        void *backing = nullptr;
        const int rc = pipa_iosurface_lookup_by_id(
            surface_id, &phys, &sz, &w, &h, &pitch, &fourcc, &backing);
        if (rc == 0 && phys != 0u && sz != 0u && w != 0u && h != 0u && pitch >= w * 4u) {
            desc_out->phys_addr = phys;
            desc_out->size = sz;
            desc_out->width = w;
            desc_out->height = h;
            desc_out->offset = 0u;
            desc_out->row_bytes = pitch;
            desc_out->pixel_format = fourcc ? fourcc : 0x42475241u; /* 'BGRA' */
            desc_out->planes = 1u;
            desc_out->backing_token = backing;
            return 0;
        }
        return (rc != 0) ? rc : -2;
    }
    // Check whether IOSurfaceRoot is published; if not yet attached, return -ENOENT so userland
    // cleanly falls back to userptr (selector 0x7d) on the IOSurface base address.
    OSDictionary *matching = IOService::nameMatching("IOSurfaceRoot");
    IOService *root = matching ? IOService::waitForMatchingService(matching, 0) : nullptr;
    if (matching) matching->release();
    if (root) root->release();
    return -2;
}

void kernReleaseBo(void *, void *backing, uint32_t) {
    auto *md = static_cast<IOMemoryDescriptor *>(backing);
    if (!md) return;
    md->complete();
    md->release();
}

void kernFlushCache(void *, void *backing, uint64_t phys_addr, uint64_t size) {
    auto *md = static_cast<IOMemoryDescriptor *>(backing);
    if (md) {
        for (uint64_t off = 0; off < size;) {
            IOByteCount segLen = 0;
            addr64_t pa = md->getPhysicalSegment(static_cast<IOByteCount>(off), &segLen, kIOMemoryMapperNone);
            if (pa == 0 || segLen == 0) break;
            uint64_t chunk = (segLen < size - off) ? static_cast<uint64_t>(segLen) : (size - off);
            flush_dcache64(pa, static_cast<unsigned>(chunk), 1);
            off += chunk;
        }
    } else if (phys_addr != 0 && size != 0) {
        flush_dcache64(static_cast<addr64_t>(phys_addr), static_cast<unsigned>(size), 1);
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

int kernSubmitIbs(void *vctx, const uint64_t *ib_addrs, const uint32_t *ib_dwords,
                  uint32_t cmd_count, uint32_t *fence_out) {
    auto *ctx = static_cast<KernelOpsCtx *>(vctx);
    if (!ctx || !ctx->next_fence || cmd_count == 0u || !fence_out) return -22;
    if (&pipa_gpu_submit_ibs != nullptr && ib_addrs && ib_dwords) {
        uint32_t hw_fence = 0u;
        const int rc = pipa_gpu_submit_ibs(ib_addrs, ib_dwords, cmd_count, &hw_fence);
        if (rc == 0) {
            *ctx->next_fence = hw_fence;
            *fence_out = hw_fence;
            return 0;
        }
        if (rc != -19) return rc;  // -19 (-ENODEV): GPU ring not up yet, fall back to local fence
    }
    uint32_t f = ++(*ctx->next_fence);
    if (f == 0u) f = ++(*ctx->next_fence);
    *fence_out = f;
    return 0;
}

int kernWaitFence(void *opaque, uint32_t fence, uint64_t timeout_us /* nanoseconds */) {
    if (&pipa_gpu_wait_fence != nullptr) {
        auto *ctx = static_cast<KernelOpsCtx *>(opaque);
        if (ctx && ctx->lock) IOLockUnlock(ctx->lock);
        // The bridge passes nanoseconds; the ring takes microseconds.
        const int rc = pipa_gpu_wait_fence(fence, (timeout_us + 999ULL) / 1000ULL);
        if (ctx && ctx->lock) IOLockLock(ctx->lock);
        if (rc != -19) return rc;
    }
    return 0;
}

uint64_t kernReadTimestamp(void *) {
    return mach_continuous_time();
}

uint64_t kernReadFaults(void *vctx) {
    auto *ctx = static_cast<KernelOpsCtx *>(vctx);
    return (ctx && ctx->faults) ? *ctx->faults : 0ULL;
}

int kernCopyFromUser(void *, uint64_t user_ptr, void *dst, size_t len) {
    return copyin(static_cast<user_addr_t>(user_ptr), dst, len);
}

int kernPresentPhys(void *, uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride) {
    if (&pipa_display_present_phys == nullptr) return -38;
    return pipa_display_present_phys(fb_pa, width, height, stride);
}

int loadBridgeClasses() {
    static int state = 0;
    if (state) return state > 0 ? 0 : state;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { state = -1; return state; }
    pipa_hakios_metal_static_init();
    state = OSMetaClass::postModLoad(handle) ? -2 : 1;
    return state > 0 ? 0 : state;
}

}  // namespace

void PipaHakiosMetalService::setU32(const char *key, uint32_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaHakiosMetalService::publishProperties() {
    setU32("AdrenoChipId", HMB_A650_CHIP_ID);
    setU32("AdrenoGpuId", HMB_A650_GPU_ID);
    setU32("GmemSize", HMB_A650_GMEM_SIZE);
    setU32("HighestBankBit", HMB_A650_HIGHEST_BANK_BIT);
    setU32("UbwcSwizzle", HMB_A650_UBWC_SWIZZLE);
    setU32("MacrotileMode", HMB_A650_MACROTILE_MODE);
    setU32("DisplayPresentHook", (&pipa_display_present_phys != nullptr) ? 1u : 0u);
    OSString *backend = OSString::withCString("hakios");
    if (backend) { setProperty("PipaMetalBackend", backend); backend->release(); }
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    setProperty("NativeSandboxGrantProcess",
        "WindowServer,loginwindow,Dock,Finder,ControlCenter,NotificationCenter,Setup Assistant,"
        "SystemUIServer,SystemSettings,WallpaperAgent,Spotlight,Terminal,Safari,TextEdit,"
        "SecurityAgent,iconservicesagent,corebrightnessd,talagent,MTLCompilerService");
#else
    setProperty("NativeSandboxGrantProcess", "backboardd,iconservicesagent,Preferences");
#endif
}

bool PipaHakiosMetalService::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    publishProperties();
    return true;
}

IOReturn PipaHakiosMetalService::newUserClient(task_t owningTask, void *securityID, UInt32 type,
                                               OSDictionary *properties, IOUserClient **handler) {
    IOLog("PipaHakiosMetalBridge: newUserClient type=%u\n", (unsigned)type);
    PipaHakiosMetalUserClient *uc = OSTypeAlloc(PipaHakiosMetalUserClient);
    if (!uc) return kIOReturnNoMemory;
    if (!uc->initWithTask(owningTask, securityID, type, properties) ||
        !uc->attach(this) || !uc->start(this)) {
        IOLog("PipaHakiosMetalBridge: newUserClient init/attach/start failed\n");
        uc->release();
        return kIOReturnError;
    }
    *handler = uc;
    IOLog("PipaHakiosMetalBridge: newUserClient OK\n");
    return kIOReturnSuccess;
}

bool PipaHakiosMetalUserClient::initWithTask(task_t owningTask, void *securityToken, UInt32 type,
                                             OSDictionary *properties) {
    if (!IOUserClient::initWithTask(owningTask, securityToken, type, properties)) return false;
    fTask = owningTask;
    fLock = IOLockAlloc();
    fState = static_cast<hmb_client_t *>(IOMalloc(sizeof(hmb_client_t)));
    fNextFence = 0u;
    fFaults = 0ULL;
    fClosing = false;
    if (!fLock || !fState) {
        if (fLock) { IOLockFree(fLock); fLock = nullptr; }
        if (fState) { IOFree(fState, sizeof(hmb_client_t)); fState = nullptr; }
        return false;
    }
    hmb_client_init(fState);
    memset(&fOps, 0, sizeof(fOps));
    return true;
}

bool PipaHakiosMetalUserClient::start(IOService *provider) {
    if (!IOUserClient::start(provider)) return false;
    auto *ctx = static_cast<KernelOpsCtx *>(IOMalloc(sizeof(KernelOpsCtx)));
    if (!ctx) return false;
    ctx->task = fTask;
    ctx->next_fence = &fNextFence;
    ctx->faults = &fFaults;
    ctx->lock = fLock;
    fOps.ctx              = ctx;
    fOps.alloc_bo         = kernAllocBo;
    fOps.lookup_iosurface = kernLookupIoSurface;
    fOps.pin_userptr      = kernPinUserptr;
    fOps.release_bo       = kernReleaseBo;
    fOps.flush_cache      = kernFlushCache;
    fOps.submit_ibs       = kernSubmitIbs;
    fOps.wait_fence       = kernWaitFence;
    fOps.read_timestamp   = kernReadTimestamp;
    fOps.read_faults      = kernReadFaults;
    fOps.copy_from_user   = kernCopyFromUser;
    fOps.present_phys     = kernPresentPhys;
    return true;
}

void PipaHakiosMetalUserClient::publishTelemetry() {
    if (!fState) return;
    native_hakios_metal_stats[0] = 1u;
    native_hakios_metal_stats[1] = fState->live_bos;
    native_hakios_metal_stats[2] = fState->iosurface_imports;
    native_hakios_metal_stats[3] = fState->userptr_imports;
    native_hakios_metal_stats[4] = fState->submissions;
    native_hakios_metal_stats[5] = fState->cache_flushes;
    native_hakios_metal_stats[6] = fState->scanout_presents;
    native_hakios_metal_stats[7] = fState->last_fence;
    // Rate-limit snprintf off the per-submission hot path (format on first call or every 64 calls).
    const uint32_t ops_total = fState->submissions + fState->scanout_presents + fState->cache_flushes;
    if (ops_total <= 1u || (ops_total & 63u) == 0u) {
        snprintf(native_hakios_metal_row, sizeof(native_hakios_metal_row),
                 "hakios-metal: a650 bo=%u iosurf=%u uptr=%u sub=%u flush=%u zc=%u fence=%u disp=%u",
                 fState->live_bos, fState->iosurface_imports, fState->userptr_imports,
                 fState->submissions, fState->cache_flushes, fState->scanout_presents,
                 fState->last_fence, (&pipa_display_present_phys != nullptr) ? 1u : 0u);
    }
}

IOReturn PipaHakiosMetalUserClient::clientClose(void) {
    if (fLock) IOLockLock(fLock);
    fClosing = true;
    if (fState) {
        hmb_client_close(fState, &fOps);
        IOFree(fState, sizeof(hmb_client_t));
        fState = nullptr;
    }
    if (fOps.ctx) {
        IOFree(fOps.ctx, sizeof(KernelOpsCtx));
        fOps.ctx = nullptr;
    }
    if (fLock) IOLockUnlock(fLock);
    terminate();
    return kIOReturnSuccess;
}

void PipaHakiosMetalUserClient::free(void) {
    if (fLock) {
        IOLockFree(fLock);
        fLock = nullptr;
    }
    IOUserClient::free();
}

IOReturn PipaHakiosMetalUserClient::clientMemoryForType(UInt32 type, IOOptionBits *options,
                                                        IOMemoryDescriptor **memory) {
    if (!fLock || !options || !memory) return kIOReturnBadArgument;
    IOReturn ret = kIOReturnNotFound;
    IOLockLock(fLock);
    if (!fClosing && fState) {
        hmb_bo_entry_t *bo = hmb_find_bo(fState, type);
        if (bo && bo->backing) {
            auto *md = static_cast<IOMemoryDescriptor *>(bo->backing);
            md->retain();
            *memory = md;
            *options = (bo->flags & HMB_BO_FLAG_CACHED) ? 0 : kIOMapWriteCombineCache;
            ret = kIOReturnSuccess;
        }
    }
    IOLockUnlock(fLock);
    return ret;
}

IOReturn PipaHakiosMetalUserClient::externalMethod(uint32_t selector,
                                                   IOExternalMethodArguments *args,
                                                   IOExternalMethodDispatch *, OSObject *, void *) {
    if (!args || !args->structureInput || !fLock) return kIOReturnBadArgument;
    size_t sz = args->structureInputSize;
    if (selector == HMB_SEL_SHADER_CACHE_V3) {
        const size_t maxScSz = sizeof(hmb_shader_cache_v3_hdr_t) + 4096u;
        if (sz < sizeof(hmb_shader_cache_v3_hdr_t) || sz > maxScSz) return kIOReturnBadArgument;
        const auto *inBytes = static_cast<const uint8_t *>(args->structureInput);
        hmb_shader_cache_v3_hdr_t hdrCopy;
        memcpy(&hdrCopy, inBytes, sizeof(hdrCopy));
        const size_t avail = sz - sizeof(hmb_shader_cache_v3_hdr_t);
        int rc = -19;
        IOLockLock(fLock);
        if (!fClosing && fState) {
            if (avail == 0u) {
                rc = hmb_shader_cache_v3_validate(&hdrCopy);
            } else if (hdrCopy.payload_bytes > avail) {
                rc = -22;
            } else {
                rc = hmb_shader_cache_v3_validate_full(
                    &hdrCopy, inBytes + sizeof(hmb_shader_cache_v3_hdr_t), avail);
            }
            native_hakios_metal_stats[rc == 0 ? 8u : 9u]++;
            publishTelemetry();
        }
        IOLockUnlock(fLock);
        if (rc == 0 && args->structureOutput && args->structureOutputSize >= sizeof(hdrCopy)) {
            memcpy(args->structureOutput, &hdrCopy, sizeof(hdrCopy));
            args->structureOutputSize = sizeof(hdrCopy);
        }
        return (rc == 0) ? kIOReturnSuccess : kIOReturnBadArgument;
    }
    uint8_t buf[96];
    if (sz == 0 || sz > sizeof(buf)) return kIOReturnBadArgument;
    memset(buf, 0, sizeof(buf));
    memcpy(buf, args->structureInput, sz);

    IOLockLock(fLock);
    int rc = -19;
    if (!fClosing && fState) {
        if (selector == HMB_SEL_GMEM_PLAN) {
            if (sz >= 12u + sizeof(hmb_a650_gmem_plan_t)) {
                const uint32_t *in = reinterpret_cast<const uint32_t *>(buf);
                rc = hmb_a650_plan_gmem_tiles(in[0], in[1], in[2],
                    reinterpret_cast<hmb_a650_gmem_plan_t *>(buf + 12u));
                if (rc == 0) native_hakios_metal_stats[10u]++;
            } else {
                rc = -22;
            }
        } else {
            rc = hmb_client_dispatch(fState, &fOps, selector, buf, sz);
        }
    }
    if (!fClosing && fState) publishTelemetry();
    IOLockUnlock(fLock);

    static volatile uint32_t extLogCount = 0u;
    uint32_t idx = __atomic_fetch_add(&extLogCount, 1u, __ATOMIC_RELAXED);
    if (idx < 16u || rc != 0) {
        IOLog("PipaHakiosMetalBridge: ext[%u] sel=0x%x sz=%zu rc=%d\n", idx, selector, sz, rc);
    }

    if (rc == 0 && args->structureOutput) {
        size_t outSz = args->structureOutputSize;
        if (outSz > sz) outSz = sz;
        memcpy(args->structureOutput, buf, outSz);
        args->structureOutputSize = static_cast<uint32_t>(outSz);
    }
    return errToIOReturn(rc);
}

static void hakiosMetalStartThread(void *, wait_result_t) {
    // Wait until LegacyDisplayProbe finishes all synchronous OSMetaClass::preModLoad() calls
    // (PipaEthernet, PipaDisplay, PipaBacklight, PipaBluetooth, PipaWifiPcie) to avoid racing
    // on the non-reentrant global kmod load lock.
    IOSleep(2000u);
    IOLog("PipaHakiosMetalBridge: startThread enter\n");
    int rc = loadBridgeClasses();
    IOLog("PipaHakiosMetalBridge: loadBridgeClasses rc=%d\n", rc);
    if (rc != 0) {
        native_hakios_metal_error = rc;
        return;
    }
    PipaHakiosMetalService *svc = OSTypeAlloc(PipaHakiosMetalService);
    IOService *platform = IOService::getPlatform();
    if (!svc || !platform || !svc->init() || !svc->attach(platform) || !svc->start(platform)) {
        if (svc) svc->release();
        native_hakios_metal_error = -2;
        IOLog("PipaHakiosMetalBridge: service init/attach/start failed\n");
        return;
    }
    svc->setName("HakiosGPU");
    svc->registerService();
    gService = svc;
    gHakiosMetalActive = 1;
    native_hakios_metal_stats[0] = 1u;
    snprintf(native_hakios_metal_row, sizeof(native_hakios_metal_row),
             "hakios-metal: active (pipa-metal=hakios a650 0x%08x disp=%u)",
             HMB_A650_CHIP_ID, (&pipa_display_present_phys != nullptr) ? 1u : 0u);
    IOLog("PipaHakiosMetalBridge: registered HakiosGPU service (pipa-metal=hakios)\n");
}

extern "C" void pipa_hakios_metal_probe(void) {
    static int probed = 0;
    if (probed) return;
    probed = 1;

    char metalArg[32];
    memset(metalArg, 0, sizeof(metalArg));
    int hasArg = PE_parse_boot_arg_str("pipa-metal", metalArg, sizeof(metalArg)) != 0;
    enum hmb_metal_backend backend = hmb_resolve_backend(hasArg ? metalArg : nullptr);
    if (backend != HMB_BACKEND_HAKIOS) {
        snprintf(native_hakios_metal_row, sizeof(native_hakios_metal_row),
                 "hakios-metal: off (default pipa-metal=turnip)");
        return;
    }

    IOLog("PipaHakiosMetalBridge: scheduling async start thread (pipa-metal=hakios)\n");
    thread_t thread = nullptr;
    if (kernel_thread_start(hakiosMetalStartThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        native_hakios_metal_error = -3;
        IOLog("PipaHakiosMetalBridge: failed to start async thread\n");
    }
}

extern "C" int pipa_hakios_metal_active(void) {
    return gHakiosMetalActive;
}
