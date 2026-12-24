// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// macOS 27.3 (MacOSX27.0.sdk) Direct Metal.framework Plugin for Adreno 650 (a6xx_gen3, chip_id 0x06050002).
// Connects to kernel IOService "HakiosGPU" (PipaHakiosMetalBridge.cpp) via IOConnectCallStructMethod.
// Wires Format-v3 disk shader cache (0x79), GMEM planner (0x7a), userptr (0x7d), IOSurface (0x7e),
// and zero-copy DPU scanout present (0x7f). Never submits mock IR3 binaries to real silicon.
#import "PipaHakiosMetalPlugin.h"
#import <objc/runtime.h>
#import <objc/message.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>

// Boot-arg scope gating modeled after HakiOS `metal=1|2|3`:
//   pipa-metal-scope=1 : only probe/Terminal processes get the Direct Metal device
//   pipa-metal-scope=2 : every process EXCEPT WindowServer
//   pipa-metal-scope=3 : every process (default)
static BOOL pipa_metal_scope_allows_current_process(void) {
    char bootargs[1024] = {0};
    size_t len = sizeof(bootargs) - 1;
    int scope = 3;
    if (sysctlbyname("kern.bootargs", bootargs, &len, NULL, 0) == 0 && len > 0) {
        const char *p = strstr(bootargs, "pipa-metal-scope=");
        if (p) {
            scope = atoi(p + 17);
        }
    }
    if (scope >= 3) return YES;
    const char *prog = getprogname();
    if (!prog) return (scope >= 2);
    if (scope == 2) {
        return (strcmp(prog, "WindowServer") != 0);
    }
    if (scope == 1) {
        return (strstr(prog, "Terminal") != NULL ||
                strstr(prog, "metal") != NULL ||
                strstr(prog, "probe") != NULL);
    }
    return NO;
}


// Shared label/setLabel + safe logging forwarder for every plugin object so WindowServer/SkyLight
// never throws NSInvalidArgumentException on optional private Metal/IOGPU selectors.
static NSMethodSignature *pipa_stub_sig(id self, SEL aSelector) {
    static pthread_mutex_t sStubLock = PTHREAD_MUTEX_INITIALIZER;
    static int sLogCount = 0;
    static char sSeen[32][96];
    const char *cls = self ? class_getName(object_getClass(self)) : "?";
    const char *name = sel_getName(aSelector);
    char key[96];
    snprintf(key, sizeof(key), "%s.%s", cls ? cls : "?", name ? name : "?");
    BOOL shouldLog = NO;
    pthread_mutex_lock(&sStubLock);
    BOOL seen = NO;
    for (int i = 0; i < sLogCount && i < 32; ++i) {
        if (strcmp(sSeen[i], key) == 0) { seen = YES; break; }
    }
    if (!seen && sLogCount < 32) {
        strlcpy(sSeen[sLogCount++], key, sizeof(sSeen[0]));
        shouldLog = YES;
    }
    pthread_mutex_unlock(&sStubLock);
    if (shouldLog) {
        fprintf(stderr, "PipaMTL: UNKNOWN %s\n", key);
        fflush(stderr);
    }
    size_t colons = 0;
    if (name) {
        for (const char *p = name; *p; ++p) {
            if (*p == ':') colons++;
        }
    }
    char types[64];
    size_t len = 0;
    types[len++] = 'Q';
    types[len++] = '@';
    types[len++] = ':';
    for (size_t i = 0; i < colons && len < sizeof(types) - 2; ++i) {
        types[len++] = 'Q';
    }
    types[len] = '\0';
    return [NSMethodSignature signatureWithObjCTypes:types];
}

static char kPipaLabelKey;
#define PIPA_LABEL_AND_FORWARD()                                                                 \
- (NSString *)label {                                                                            \
    return objc_getAssociatedObject(self, &kPipaLabelKey);                                       \
}                                                                                                \
- (void)setLabel:(NSString *)label {                                                             \
    objc_setAssociatedObject(self, &kPipaLabelKey, [label copy], OBJC_ASSOCIATION_COPY_NONATOMIC);\
}                                                                                                \
- (NSMethodSignature *)methodSignatureForSelector:(SEL)aSelector {                               \
    NSMethodSignature *sig = [super methodSignatureForSelector:aSelector];                       \
    return sig ? sig : pipa_stub_sig(self, aSelector);                                           \
}                                                                                                \
- (void)forwardInvocation:(NSInvocation *)invocation {                                           \
    uint64_t zero = 0;                                                                           \
    if (invocation.methodSignature.methodReturnLength >= sizeof(zero)) {                         \
        [invocation setReturnValue:&zero];                                                       \
    }                                                                                            \
}

static int iokit_hm_transport_call(void *ctx, uint32_t selector, void *io_buf, size_t io_size) {
    io_connect_t conn = (io_connect_t)(uintptr_t)ctx;
    if (!conn || !io_buf || io_size == 0) return -22;
    size_t out_size = io_size;
    kern_return_t kr = IOConnectCallStructMethod(conn, selector, io_buf, io_size, io_buf, &out_size);
    return (kr == KERN_SUCCESS) ? 0 : -5;
}

static uint32_t mtl_pixel_format_to_a6xx(MTLPixelFormat fmt) {
    switch (fmt) {
    case MTLPixelFormatBGRA8Unorm:
    case MTLPixelFormatBGRA8Unorm_sRGB:
    case MTLPixelFormatRGBA8Unorm:
    case MTLPixelFormatRGBA8Unorm_sRGB:
        return 0x36u;  // FMT6_8_8_8_8_UNORM
    case MTLPixelFormatRGBA16Float:
        return 0x62u;  // FMT6_16_16_16_16_FLOAT
    default:
        return 0x36u;
    }
}

static a650_pixel_fmt_t mtl_pixel_format_to_a650_pfmt(MTLPixelFormat fmt) {
    switch (fmt) {
    case MTLPixelFormatBGRA8Unorm_sRGB:
    case MTLPixelFormatRGBA8Unorm_sRGB:
        return A650_PFMT_BGRA8_UNORM_SRGB;
    case MTLPixelFormatRGBA16Float:
        return A650_PFMT_RGBA16_FLOAT;
    case MTLPixelFormatBGR10_XR:
    case MTLPixelFormatBGR10_XR_sRGB:
        return A650_PFMT_BGR10_XR;
    default:
        return A650_PFMT_BGRA8_UNORM;
    }
}

static uint32_t mtl_pixel_format_cpp(MTLPixelFormat fmt) {
    return (fmt == MTLPixelFormatRGBA16Float) ? 8u : 4u;
}

static uint32_t mtl_prim_to_a6xx(MTLPrimitiveType p) {
    switch (p) {
    case MTLPrimitiveTypePoint:         return 1u;  // DI_PT_POINTLIST
    case MTLPrimitiveTypeLine:          return 2u;  // DI_PT_LINELIST
    case MTLPrimitiveTypeLineStrip:     return 3u;  // DI_PT_LINESTRIP
    case MTLPrimitiveTypeTriangle:      return 4u;  // DI_PT_TRILIST
    case MTLPrimitiveTypeTriangleStrip: return 6u;  // DI_PT_TRISTRIP
    default:                            return 4u;
    }
}

// Compile or load a verified hardware IR3 program via compact Format-v3 cache + kernel selector 0x79.
// Returns heap pointer via `*cpuPtrOut` so the owning PSO frees it strictly after `pipa_hm_bo_close()`.
static BOOL compile_and_upload_ir3(PipaMTLDevice *dev, PipaMTLFunction *fn,
                                   const a650_air_compile_opts_t *opts,
                                   pipa_hm_bo_t *bo_out, void **cpuPtrOut,
                                   a650_ir3_program_t *prog_out,
                                   NSError **error) {
    if (!dev || !fn || !opts || !bo_out || !cpuPtrOut || !prog_out) return NO;
    *cpuPtrOut = NULL;
    memset(prog_out, 0, sizeof(*prog_out));

    // Compute cache key from AIR hash + options
    uint8_t opt_bytes[8] = {
        (uint8_t)fn.info.stage, (uint8_t)opts->color_format, opts->enable_ubwc,
        opts->enable_blend, opts->enable_fb_fetch, opts->tex_slot, opts->samp_slot, 0x65u
    };
    uint64_t key = fn.info.air_hash64;
    for (size_t i = 0; i < sizeof(opt_bytes); ++i) {
        key ^= (uint64_t)opt_bytes[i];
        key *= 0x100000001B3ULL;
    }

    // 1. Try Format-v3 on-disk shader cache (compact blob: 48B header + insn_count * 8B) + 0x79:
    size_t max_blob = sizeof(a650_ir3_blob_hdr_t) + A650_IR3_MAX_INSTRUCTIONS * sizeof(uint64_t);
    uint8_t *blob = (uint8_t *)malloc(max_blob);
    a650_scache_v3_hdr_t hdr;
    size_t cached_bytes = 0;
    BOOL loaded_from_cache = NO;
    int cacheHit = -1;
    if (blob) {
        @synchronized (dev.scacheLock) {
            cacheHit = a650_scache_get_hdr(dev.shaderCache, key, &hdr, blob, max_blob, &cached_bytes);
        }
    }
    if (blob &&
        cacheHit == 0 &&
        pipa_hm_validate_shader_cache_v3_full(dev.hmDevice, &hdr, blob, cached_bytes) == 0 &&
        a650_ir3_deserialize(blob, cached_bytes, prog_out) == 0 &&
        a650_ir3_validate_for_hw(prog_out) == 0) {
        loaded_from_cache = YES;
    }

    // 2. Cache miss -> invoke real AIR -> NIR -> libfreedreno_ir3 backend and store compact blob:
    if (!loaded_from_cache) {
        const uint8_t *mlBytes = fn.metallibData ? (const uint8_t *)fn.metallibData.bytes : NULL;
        size_t mlLen = fn.metallibData ? (size_t)fn.metallibData.length : 0u;
        int rc = (mlBytes && mlLen) ? a650_air_compile_to_ir3(mlBytes, mlLen, opts, prog_out) : -22;
        int vrc = (rc == 0) ? a650_ir3_validate_for_hw(prog_out) : -1;
        fprintf(stderr, "PipaMTL: ir3 compile fn=%s stage=%u len=%zu rc=%d vrc=%d insns=%u\n",
                fn.name.UTF8String ?: "?", (unsigned)opts->stage, mlLen, rc, vrc,
                (unsigned)prog_out->insn_count);
        fflush(stderr);
        if (rc != 0 || vrc != 0) {
            free(blob);
            if (error) {
                *error = [NSError errorWithDomain:@"PipaHakiosMetal"
                                             code:(rc != 0 ? rc : -95)
                                         userInfo:@{NSLocalizedDescriptionKey:
                                             @"No real AIR->NIR->libfreedreno_ir3 backend linked or shader rejected for A650 HW"}];
            }
            return NO;
        }
        size_t compact_len = 0;
        if (blob && a650_ir3_serialize(prog_out, blob, max_blob, &compact_len) == 0) {
            @synchronized (dev.scacheLock) {
                (void)a650_scache_put(dev.shaderCache, key, 0u, blob, compact_len);
            }
        }
    }
    free(blob);

    // 3. Upload verified IR3 binary to page-aligned userptr BO (selector 0x7d):
    size_t bin_bytes = (size_t)prog_out->insn_count * sizeof(uint64_t);
    size_t alloc_bytes = bin_bytes ? ((bin_bytes + 4095u) & ~(size_t)4095u) : 4096u;
    void *mem = NULL;
    if (posix_memalign(&mem, 4096u, alloc_bytes) != 0 || !mem) return NO;
    memset(mem, 0, alloc_bytes);
    if (bin_bytes) memcpy(mem, prog_out->insns, bin_bytes);
    int brc = pipa_hm_bo_import_userptr(dev.hmDevice, (uint64_t)(uintptr_t)mem, alloc_bytes, 1u, bo_out);
    if (brc != 0) {
        fprintf(stderr, "PipaMTL: ir3 bo_import failed rc=%d bytes=%zu\n", brc, alloc_bytes);
        fflush(stderr);
        free(mem);
        return NO;
    }
    *cpuPtrOut = mem;
    return YES;
}

// ============================================================================
// PipaMTLBuffer
// ============================================================================
@implementation PipaMTLBuffer {
    __weak PipaMTLDevice *_device;
    pipa_hm_bo_t _bo;
    void *_cpuPtr;
    NSUInteger _length;
}
@synthesize bo = _bo, length = _length;

- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device length:(NSUInteger)length bytes:(nullable const void *)bytes {
    if (!device || length == 0) return nil;
    if ((self = [super init])) {
        _device = device;
        _length = length;
        size_t aligned = (length + 4095u) & ~(size_t)4095u;
        if (posix_memalign(&_cpuPtr, 4096u, aligned) != 0 || !_cpuPtr) return nil;
        if (bytes) memcpy(_cpuPtr, bytes, length);
        else memset(_cpuPtr, 0, aligned);
        // Zero-copy pin via selector 0x7d (userptr)
        if (pipa_hm_bo_import_userptr(device.hmDevice, (uint64_t)(uintptr_t)_cpuPtr, aligned, 0u, &_bo) != 0) {
            free(_cpuPtr);
            _cpuPtr = NULL;
            return nil;
        }
    }
    return self;
}
- (void *)contents { return _cpuPtr; }
- (uint64_t)gpuAddress { return _bo.iova; }
- (id<MTLDevice>)device { return _device; }
- (void)setResponsibleProcess:(int)pid { (void)pid; }
- (void)makeAliasable {}
- (NSUInteger)protectionOptions { return 0; }
- (MTLStorageMode)storageMode { return MTLStorageModeShared; }
- (MTLCPUCacheMode)cpuCacheMode { return MTLCPUCacheModeDefaultCache; }
- (MTLHazardTrackingMode)hazardTrackingMode { return MTLHazardTrackingModeDefault; }
- (MTLResourceOptions)resourceOptions { return MTLResourceStorageModeShared; }
- (NSUInteger)allocatedSize { return _length; }
- (BOOL)isAliasable { return NO; }
- (id<MTLHeap>)heap { return nil; }
- (NSUInteger)heapOffset { return 0; }
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state { (void)state; return MTLPurgeableStateNonVolatile; }
PIPA_LABEL_AND_FORWARD()
- (void)dealloc {
    PipaMTLDevice *dev = _device;
    if (dev && _bo.handle) pipa_hm_bo_close(dev.hmDevice, &_bo);
    if (_cpuPtr) { free(_cpuPtr); _cpuPtr = NULL; }
}
@end

// ============================================================================
// PipaMTLTexture
// ============================================================================
@implementation PipaMTLTexture {
    __weak PipaMTLDevice *_device;
    pipa_hm_bo_t _bo;
    pipa_hm_bo_t _descBo;
    a650_tex_desc_t _texDesc;
    NSUInteger _width;
    NSUInteger _height;
    MTLPixelFormat _pixelFormat;
    IOSurfaceRef _iosurface;
    void *_cpuBacking;
    void *_descCpuPtr;
    uint64_t _descGpuAddress;
    BOOL _descSubAllocated;
}
@synthesize bo = _bo, descBo = _descBo, descGpuAddress = _descGpuAddress, texDesc = _texDesc,
            width = _width, height = _height, pixelFormat = _pixelFormat, iosurface = _iosurface;

- (BOOL)uploadDescriptorToGPU:(PipaMTLDevice *)device {
    a650_suballoc_slice_t sl;
    int saRc = -1;
    if (device.subAlloc) {
        @synchronized (device.subAllocLock) {
            saRc = a650_suballoc_alloc(device.subAlloc, sizeof(_texDesc), 64u, &sl);
        }
    }
    if (saRc == 0) {
        memcpy(sl.cpu_ptr, &_texDesc, sizeof(_texDesc));
        _descBo = sl.bo;
        _descGpuAddress = sl.gpu_iova;
        _descSubAllocated = YES;
        return YES;
    }
    if (posix_memalign(&_descCpuPtr, 4096u, 4096u) != 0 || !_descCpuPtr) return NO;
    memset(_descCpuPtr, 0, 4096u);
    memcpy(_descCpuPtr, &_texDesc, sizeof(_texDesc));
    if (pipa_hm_bo_import_userptr(device.hmDevice, (uint64_t)(uintptr_t)_descCpuPtr, 4096u, 1u, &_descBo) != 0) {
        free(_descCpuPtr);
        _descCpuPtr = NULL;
        return NO;
    }
    _descGpuAddress = _descBo.iova;
    _descSubAllocated = NO;
    return YES;
}

- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLTextureDescriptor *)desc {
    if (!device || !desc || desc.width == 0 || desc.height == 0) return nil;
    if ((self = [super init])) {
        _device = device;
        _width = desc.width;
        _height = desc.height;
        _pixelFormat = desc.pixelFormat;
        uint32_t cpp = mtl_pixel_format_cpp(_pixelFormat);
        a650_surface_layout_t lay;
        if (a650_layout_linear_2d((uint32_t)_width, (uint32_t)_height, cpp, 0u, &lay) != 0) return nil;
        if (posix_memalign(&_cpuBacking, 4096u, (size_t)lay.total_size) != 0 || !_cpuBacking) return nil;
        memset(_cpuBacking, 0, (size_t)lay.total_size);
        if (pipa_hm_bo_import_userptr(device.hmDevice, (uint64_t)(uintptr_t)_cpuBacking,
                                      lay.total_size, 0u, &_bo) != 0) {
            free(_cpuBacking); _cpuBacking = NULL; return nil;
        }
        _bo.width = (uint32_t)_width;
        _bo.height = (uint32_t)_height;
        _bo.row_bytes = lay.pitch;
        a650_encode_tex_const_ex(&_texDesc, _bo.iova, &lay, mtl_pixel_format_to_a6xx(_pixelFormat));
        if (![self uploadDescriptorToGPU:device]) return nil;
    }
    return self;
}

- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device
                             descriptor:(MTLTextureDescriptor *)desc
                              iosurface:(IOSurfaceRef)surface
                                  plane:(NSUInteger)plane {
    (void)plane;
    if (!device || !surface) return nil;
    if ((self = [super init])) {
        _device = device;
        _iosurface = surface;
        CFRetain(_iosurface);
        uint32_t sid = IOSurfaceGetID(surface);
        if (pipa_hm_bo_import_iosurface(device.hmDevice, sid, &_bo) != 0) {
            // Fallback: kernel kernLookupIoSurface is not yet wired to IOSurfaceRoot (returns -2).
            // Pin the userland IOSurface backing pages directly via verified userptr selector 0x7d.
            void *base = IOSurfaceGetBaseAddress(surface);
            size_t allocSz = IOSurfaceGetAllocSize(surface);
            size_t w = desc ? desc.width : IOSurfaceGetWidth(surface);
            size_t h = desc ? desc.height : IOSurfaceGetHeight(surface);
            size_t bpr = IOSurfaceGetBytesPerRow(surface);
            if (!bpr) bpr = w * 4u;
            if (!allocSz) allocSz = bpr * h;
            size_t alignedSz = (allocSz + 4095u) & ~(size_t)4095u;
            uintptr_t baseAddr = (uintptr_t)base;
            uintptr_t pageAddr = baseAddr & ~(uintptr_t)4095u;
            size_t pinSz = ((baseAddr - pageAddr) + alignedSz + 4095u) & ~(size_t)4095u;
            if (!base || pinSz == 0u ||
                pipa_hm_bo_import_userptr(device.hmDevice, (uint64_t)pageAddr, pinSz, 0u, &_bo) != 0) {
                fprintf(stderr, "PipaMTLTexture: IOSurface sid=%u fallback FAIL base=%p sz=%zu\n",
                        sid, base, pinSz);
                fflush(stderr);
                CFRelease(_iosurface); _iosurface = NULL; return nil;
            }
            _bo.iova += (uint64_t)(baseAddr - pageAddr);
            _bo.width = (uint32_t)w;
            _bo.height = (uint32_t)h;
            _bo.row_bytes = (uint32_t)bpr;
            fprintf(stderr, "PipaMTLTexture: IOSurface sid=%u userptr OK %zux%zu bpr=%zu iova=0x%llx\n",
                    sid, w, h, bpr, (unsigned long long)_bo.iova);
            fflush(stderr);
        }
        _width = desc ? desc.width : _bo.width;
        _height = desc ? desc.height : _bo.height;
        _pixelFormat = desc ? desc.pixelFormat : MTLPixelFormatBGRA8Unorm;
        a650_encode_tex_const(&_texDesc, _bo.iova, (uint32_t)_width, (uint32_t)_height,
                              _bo.row_bytes, mtl_pixel_format_to_a6xx(_pixelFormat), 0);
        if (![self uploadDescriptorToGPU:device]) return nil;
    }
    return self;
}

- (void)replaceRegion:(MTLRegion)region mipmapLevel:(NSUInteger)level
            withBytes:(const void *)pixelBytes bytesPerRow:(NSUInteger)bytesPerRow {
    (void)level;
    if (!pixelBytes || (!_iosurface && !_cpuBacking)) return;
    uint32_t cpp = mtl_pixel_format_cpp(_pixelFormat);
    if (cpp == 0u || region.size.width == 0u || region.size.height == 0u) return;
    if (region.size.width > SIZE_MAX / cpp || region.origin.x > SIZE_MAX / cpp) return;
    uint8_t *dstBase = NULL;
    size_t dstPitch = _bo.row_bytes;
    NSUInteger surfW = _width;
    NSUInteger surfH = _height;
    if (_iosurface) {
        IOSurfaceLock(_iosurface, 0, NULL);
        dstBase = (uint8_t *)IOSurfaceGetBaseAddress(_iosurface);
        dstPitch = IOSurfaceGetBytesPerRow(_iosurface);
        NSUInteger ioW = IOSurfaceGetWidth(_iosurface);
        NSUInteger ioH = IOSurfaceGetHeight(_iosurface);
        if (ioW < surfW) surfW = ioW;
        if (ioH < surfH) surfH = ioH;
    } else {
        dstBase = (uint8_t *)_cpuBacking;
    }
    size_t copyBytes = (size_t)region.size.width * cpp;
    size_t xOffBytes = (size_t)region.origin.x * cpp;
    if (dstBase &&
        region.origin.x < surfW && region.size.width <= surfW - region.origin.x &&
        region.origin.y < surfH && region.size.height <= surfH - region.origin.y &&
        copyBytes <= bytesPerRow && xOffBytes <= dstPitch && copyBytes <= dstPitch - xOffBytes) {
        for (NSUInteger y = 0; y < region.size.height; ++y) {
            memcpy(dstBase + (region.origin.y + y) * dstPitch + xOffBytes,
                   ((const uint8_t *)pixelBytes) + y * bytesPerRow,
                   copyBytes);
        }
    }
    if (_iosurface) IOSurfaceUnlock(_iosurface, 0, NULL);
}

- (id<MTLDevice>)device { return _device; }
- (void)setResponsibleProcess:(int)pid { (void)pid; }
- (void)makeAliasable {}
- (NSUInteger)protectionOptions { return 0; }
- (MTLStorageMode)storageMode { return MTLStorageModeShared; }
- (MTLCPUCacheMode)cpuCacheMode { return MTLCPUCacheModeDefaultCache; }
- (MTLHazardTrackingMode)hazardTrackingMode { return MTLHazardTrackingModeDefault; }
- (MTLResourceOptions)resourceOptions { return MTLResourceStorageModeShared; }
- (NSUInteger)allocatedSize { return (NSUInteger)_bo.size; }
- (BOOL)isAliasable { return NO; }
- (id<MTLHeap>)heap { return nil; }
- (NSUInteger)heapOffset { return 0; }
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state { (void)state; return MTLPurgeableStateNonVolatile; }
- (MTLTextureType)textureType { return MTLTextureType2D; }
- (NSUInteger)mipmapLevelCount { return 1; }
- (NSUInteger)sampleCount { return 1; }
- (NSUInteger)arrayLength { return 1; }
- (NSUInteger)depth { return 1; }
- (MTLTextureUsage)usage { return MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget; }
- (BOOL)isFramebufferOnly { return NO; }
- (BOOL)isShareable { return YES; }
- (id<MTLResource>)rootResource { return nil; }
- (id<MTLTexture>)parentTexture { return nil; }
- (id<MTLBuffer>)buffer { return nil; }
- (MTLTextureSwizzleChannels)swizzle { return MTLTextureSwizzleChannelsDefault; }
PIPA_LABEL_AND_FORWARD()
- (void)dealloc {
    PipaMTLDevice *dev = _device;
    if (!_descSubAllocated) {
        if (dev && _descBo.handle) pipa_hm_bo_close(dev.hmDevice, &_descBo);
        if (_descCpuPtr) { free(_descCpuPtr); _descCpuPtr = NULL; }
    }
    if (dev && _bo.handle) pipa_hm_bo_close(dev.hmDevice, &_bo);
    if (_iosurface) { CFRelease(_iosurface); _iosurface = NULL; }
    if (_cpuBacking) { free(_cpuBacking); _cpuBacking = NULL; }
}

// --- Direct Metal v6: Texture views, swizzle, IOSurface plane, slice replace/getBytes ---
- (NSUInteger)parentRelativeLevel { return 0; }
- (NSUInteger)parentRelativeSlice { return 0; }
- (NSUInteger)iosurfacePlane { return 0; }
- (nullable id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)pixelFormat {
    return [self newTextureViewWithPixelFormat:pixelFormat
                                   textureType:MTLTextureType2D
                                        levels:NSMakeRange(0, 1)
                                        slices:NSMakeRange(0, 1)];
}
- (nullable id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)pixelFormat
                                             textureType:(MTLTextureType)textureType
                                                  levels:(NSRange)levelRange
                                                  slices:(NSRange)sliceRange {
    return [self newTextureViewWithPixelFormat:pixelFormat
                                   textureType:textureType
                                        levels:levelRange
                                        slices:sliceRange
                                       swizzle:self.swizzle];
}
- (nullable id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)pixelFormat
                                             textureType:(MTLTextureType)textureType
                                                  levels:(NSRange)levelRange
                                                  slices:(NSRange)sliceRange
                                                 swizzle:(MTLTextureSwizzleChannels)swizzle {
    (void)textureType; (void)levelRange; (void)sliceRange; (void)swizzle;
    if (!_device) return nil;
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat
                                                                                 width:_width
                                                                                height:_height
                                                                             mipmapped:NO];
    if (_iosurface) {
        return [[PipaMTLTexture alloc] initWithDevice:_device descriptor:d iosurface:_iosurface plane:0];
    }
    PipaMTLTexture *view = [[PipaMTLTexture alloc] initWithDevice:_device descriptor:d];
    if (view && _cpuBacking && view->_cpuBacking) {
        size_t copyBytes = (size_t)_bo.row_bytes * (size_t)_height;
        size_t dstBytes = (size_t)view->_bo.row_bytes * (size_t)view->_height;
        memcpy(view->_cpuBacking, _cpuBacking, copyBytes < dstBytes ? copyBytes : dstBytes);
    }
    return view;
}
- (void)replaceRegion:(MTLRegion)region
          mipmapLevel:(NSUInteger)level
                slice:(NSUInteger)slice
            withBytes:(const void *)pixelBytes
          bytesPerRow:(NSUInteger)bytesPerRow
        bytesPerImage:(NSUInteger)bytesPerImage {
    (void)slice; (void)bytesPerImage;
    [self replaceRegion:region mipmapLevel:level withBytes:pixelBytes bytesPerRow:bytesPerRow];
}
- (void)getBytes:(void *)pixelBytes
     bytesPerRow:(NSUInteger)bytesPerRow
   bytesPerImage:(NSUInteger)bytesPerImage
      fromRegion:(MTLRegion)region
     mipmapLevel:(NSUInteger)level
           slice:(NSUInteger)slice {
    (void)bytesPerImage; (void)level; (void)slice;
    if (!pixelBytes || (!_iosurface && !_cpuBacking)) return;
    uint32_t cpp = mtl_pixel_format_cpp(_pixelFormat);
    if (cpp == 0u || region.size.width == 0u || region.size.height == 0u) return;
    if (region.size.width > SIZE_MAX / cpp || region.origin.x > SIZE_MAX / cpp) return;
    const uint8_t *src = NULL;
    size_t srcPitch = _bo.row_bytes;
    NSUInteger surfW = _width;
    NSUInteger surfH = _height;
    if (_iosurface) {
        IOSurfaceLock(_iosurface, kIOSurfaceLockReadOnly, NULL);
        src = (const uint8_t *)IOSurfaceGetBaseAddress(_iosurface);
        srcPitch = IOSurfaceGetBytesPerRow(_iosurface);
        NSUInteger ioW = IOSurfaceGetWidth(_iosurface);
        NSUInteger ioH = IOSurfaceGetHeight(_iosurface);
        if (ioW < surfW) surfW = ioW;
        if (ioH < surfH) surfH = ioH;
    } else {
        src = (const uint8_t *)_cpuBacking;
    }
    size_t rowBytesCopy = (size_t)region.size.width * cpp;
    size_t xOffBytes = (size_t)region.origin.x * cpp;
    if (src &&
        region.origin.x < surfW && region.size.width <= surfW - region.origin.x &&
        region.origin.y < surfH && region.size.height <= surfH - region.origin.y &&
        rowBytesCopy <= bytesPerRow && xOffBytes <= srcPitch && rowBytesCopy <= srcPitch - xOffBytes) {
        uint8_t *dst = (uint8_t *)pixelBytes;
        for (NSUInteger y = 0; y < region.size.height; ++y) {
            const uint8_t *srow = src + (region.origin.y + y) * srcPitch + xOffBytes;
            uint8_t *drow = dst + y * bytesPerRow;
            memcpy(drow, srow, rowBytesCopy);
        }
    }
    if (_iosurface) IOSurfaceUnlock(_iosurface, kIOSurfaceLockReadOnly, NULL);
}
@end

// ============================================================================
// PipaMTLSamplerState, PipaMTLFunction, PipaMTLLibrary, Pipelines
// ============================================================================
@implementation PipaMTLSamplerState {
    __weak PipaMTLDevice *_device;
    a650_samp_desc_t _sampDesc;
    pipa_hm_bo_t _bo;
    void *_cpuPtr;
    uint64_t _gpuAddress;
    BOOL _subAllocated;
}
@synthesize sampDesc = _sampDesc, bo = _bo, gpuAddress = _gpuAddress;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLSamplerDescriptor *)desc {
    if (!device) return nil;
    if ((self = [super init])) {
        _device = device;
        int lin = (!desc || desc.minFilter == MTLSamplerMinMagFilterLinear) ? 1 : 0;
        int clamp = (!desc || desc.sAddressMode == MTLSamplerAddressModeClampToEdge) ? 1 : 0;
        a650_encode_tex_samp(&_sampDesc, lin, clamp);
        a650_suballoc_slice_t sl;
        int saRc = -1;
        if (device.subAlloc) {
            @synchronized (device.subAllocLock) {
                saRc = a650_suballoc_alloc(device.subAlloc, sizeof(_sampDesc), 16u, &sl);
            }
        }
        if (saRc == 0) {
            memcpy(sl.cpu_ptr, &_sampDesc, sizeof(_sampDesc));
            _bo = sl.bo;
            _gpuAddress = sl.gpu_iova;
            _subAllocated = YES;
        } else {
            if (posix_memalign(&_cpuPtr, 4096u, 4096u) != 0 || !_cpuPtr) return nil;
            memset(_cpuPtr, 0, 4096u);
            memcpy(_cpuPtr, &_sampDesc, sizeof(_sampDesc));
            if (pipa_hm_bo_import_userptr(device.hmDevice, (uint64_t)(uintptr_t)_cpuPtr, 4096u, 1u, &_bo) != 0) {
                free(_cpuPtr); _cpuPtr = NULL; return nil;
            }
            _gpuAddress = _bo.iova;
            _subAllocated = NO;
        }
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
- (void)dealloc {
    PipaMTLDevice *dev = _device;
    if (!_subAllocated) {
        if (dev && _bo.handle) pipa_hm_bo_close(dev.hmDevice, &_bo);
        if (_cpuPtr) { free(_cpuPtr); _cpuPtr = NULL; }
    }
}
@end

@implementation PipaMTLFunction {
    __weak PipaMTLDevice *_device;
    NSData *_metallibData;
    a650_metallib_info_t _info;
    NSString *_name;
}
@synthesize metallibData = _metallibData, info = _info, name = _name;
- (instancetype)initWithDevice:(PipaMTLDevice *)device data:(NSData *)data info:(a650_metallib_info_t)info {
    if ((self = [super init])) {
        _device = device;
        _metallibData = data;
        _info = info;
        _name = [NSString stringWithUTF8String:info.entry_name];
    }
    return self;
}
- (MTLFunctionType)functionType {
    if (_info.stage == A650_STAGE_VERTEX) return MTLFunctionTypeVertex;
    if (_info.stage == A650_STAGE_COMPUTE) return MTLFunctionTypeKernel;
    return MTLFunctionTypeFragment;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLLibrary {
    __weak PipaMTLDevice *_device;
    NSData *_data;
    a650_metallib_info_t _info;
}
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device data:(NSData *)data error:(NSError **)error {
    if (!device || !data) return nil;
    a650_metallib_info_t info;
    int rc = a650_air_parse_metallib((const uint8_t *)data.bytes, data.length, &info);
    if (rc != 0) {
        if (error) *error = [NSError errorWithDomain:@"PipaHakiosMetal" code:rc userInfo:nil];
        return nil;
    }
    if ((self = [super init])) {
        _device = device;
        _data = data;
        _info = info;
    }
    return self;
}
- (NSArray<NSString *> *)functionNames {
    if (_info.entry_name[0]) {
        return @[[NSString stringWithUTF8String:_info.entry_name]];
    }
    return @[];
}
- (nullable id<MTLFunction>)newFunctionWithName:(NSString *)functionName {
    a650_metallib_info_t infoCopy = _info;
    if (functionName && functionName.length > 0) {
        strlcpy(infoCopy.entry_name, functionName.UTF8String, sizeof(infoCopy.entry_name));
    }
    return [[PipaMTLFunction alloc] initWithDevice:_device data:_data info:infoCopy];
}
- (nullable id<MTLFunction>)newFunctionWithName:(NSString *)functionName
                                 constantValues:(MTLFunctionConstantValues *)constantValues
                                          error:(NSError * _Nullable * _Nullable)error {
    (void)constantValues;
    if (error) *error = nil;
    return [self newFunctionWithName:functionName];
}
- (void)newFunctionWithName:(NSString *)functionName
             constantValues:(MTLFunctionConstantValues *)constantValues
          completionHandler:(void (^)(id<MTLFunction> _Nullable function, NSError * _Nullable error))completionHandler {
    NSError *err = nil;
    id<MTLFunction> fn = [self newFunctionWithName:functionName constantValues:constantValues error:&err];
    if (completionHandler) completionHandler(fn, err);
}
- (nullable id<MTLFunction>)newFunctionWithDescriptor:(MTLFunctionDescriptor *)descriptor
                                                error:(NSError * _Nullable * _Nullable)error {
    if (error) *error = nil;
    return [self newFunctionWithName:(descriptor ? descriptor.name : nil)];
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLRenderPipelineState {
    __weak PipaMTLDevice *_device;
    pipa_hm_bo_t _vsBo, _fsBo;
    void *_vsCpuPtr, *_fsCpuPtr;
    uint32_t _vsInstrlen, _fsInstrlen;
    BOOL _blendEnabled;
}
@synthesize vsBo = _vsBo, vsInstrlen = _vsInstrlen, fsBo = _fsBo,
            fsInstrlen = _fsInstrlen, blendEnabled = _blendEnabled;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device
                             descriptor:(MTLRenderPipelineDescriptor *)desc
                                  error:(NSError **)error {
    if (!device || !desc) return nil;
    if ((self = [super init])) {
        _device = device;
        MTLRenderPipelineColorAttachmentDescriptor *ca0 = desc.colorAttachments ? desc.colorAttachments[0] : nil;
        _blendEnabled = ca0 ? ca0.blendingEnabled : NO;
        MTLPixelFormat mtlFmt = ca0 ? ca0.pixelFormat : MTLPixelFormatBGRA8Unorm;
        a650_pixel_fmt_t pfmt = mtl_pixel_format_to_a650_pfmt(mtlFmt);
        fprintf(stderr, "PipaMTL: PSO enter vs=%s fs=%s fmt=%lu blend=%d\n",
                desc.vertexFunction ? (desc.vertexFunction.name.UTF8String ?: "?") : "nil",
                desc.fragmentFunction ? (desc.fragmentFunction.name.UTF8String ?: "?") : "nil",
                (unsigned long)mtlFmt, (int)_blendEnabled);
        fflush(stderr);
        if ([desc.vertexFunction isKindOfClass:[PipaMTLFunction class]]) {
            a650_air_compile_opts_t opts = { .stage = A650_STAGE_VERTEX, .color_format = pfmt };
            a650_ir3_program_t prog;
            if (!compile_and_upload_ir3(device, (PipaMTLFunction *)desc.vertexFunction,
                                        &opts, &_vsBo, &_vsCpuPtr, &prog, error)) {
                fprintf(stderr, "PipaMTL: PSO vs compile failed -> nil\n"); fflush(stderr);
                return nil;
            }
            _vsInstrlen = prog.instrlen_blocks;
        }
        if ([desc.fragmentFunction isKindOfClass:[PipaMTLFunction class]]) {
            a650_air_compile_opts_t opts = {
                .stage = A650_STAGE_FRAGMENT,
                .color_format = pfmt,
                .enable_blend = (uint8_t)(_blendEnabled ? 1u : 0u),
            };
            a650_ir3_program_t prog;
            if (!compile_and_upload_ir3(device, (PipaMTLFunction *)desc.fragmentFunction,
                                        &opts, &_fsBo, &_fsCpuPtr, &prog, error)) {
                fprintf(stderr, "PipaMTL: PSO fs compile failed -> nil\n"); fflush(stderr);
                return nil;
            }
            _fsInstrlen = prog.instrlen_blocks;
        }
        fprintf(stderr, "PipaMTL: PSO OK self=%p vsLen=%u fsLen=%u\n",
                (__bridge void *)self, (unsigned)_vsInstrlen, (unsigned)_fsInstrlen);
        fflush(stderr);
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
- (void)dealloc {
    PipaMTLDevice *dev = _device;
    if (dev && _vsBo.handle) pipa_hm_bo_close(dev.hmDevice, &_vsBo);
    if (_vsCpuPtr) { free(_vsCpuPtr); _vsCpuPtr = NULL; }
    if (dev && _fsBo.handle) pipa_hm_bo_close(dev.hmDevice, &_fsBo);
    if (_fsCpuPtr) { free(_fsCpuPtr); _fsCpuPtr = NULL; }
}
@end

@implementation PipaMTLComputePipelineState {
    __weak PipaMTLDevice *_device;
    pipa_hm_bo_t _csBo;
    void *_csCpuPtr;
    uint32_t _csInstrlen, _csConstlen, _csFullRegs, _csHalfRegs;
}
@synthesize csBo = _csBo, csInstrlen = _csInstrlen, csConstlen = _csConstlen,
            csFullRegs = _csFullRegs, csHalfRegs = _csHalfRegs;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device function:(PipaMTLFunction *)fn error:(NSError **)error {
    if (!device || !fn) return nil;
    if ((self = [super init])) {
        _device = device;
        a650_air_compile_opts_t opts = { .stage = A650_STAGE_COMPUTE };
        a650_ir3_program_t prog;
        if (!compile_and_upload_ir3(device, fn, &opts, &_csBo, &_csCpuPtr, &prog, error)) return nil;
        _csInstrlen = prog.instrlen_blocks;
        _csConstlen = prog.constlen;
        _csFullRegs = prog.full_regs;
        _csHalfRegs = prog.half_regs;
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
- (void)dealloc {
    PipaMTLDevice *dev = _device;
    if (dev && _csBo.handle) pipa_hm_bo_close(dev.hmDevice, &_csBo);
    if (_csCpuPtr) { free(_csCpuPtr); _csCpuPtr = NULL; }
}
@end

// ============================================================================
// Encoders & CommandBuffer / CommandQueue
// ============================================================================
typedef struct {
    BOOL is_indexed;
    uint32_t prim_type;
    uint32_t start_or_first;
    uint32_t count;
    uint32_t instances;
    uint64_t index_iova;
    BOOL index_is_u32;
} pipa_recorded_draw_t;

static int replay_recorded_draws(pipa_hm_cmdbuf_t *cb, uint32_t tx, uint32_t ty, void *ctx);

@implementation PipaMTLRenderCommandEncoder {
    PipaMTLCommandBuffer *_cmdBuf;
    PipaMTLTexture *_colorTex;
    PipaMTLRenderPipelineState *_pso;
    PipaMTLTexture *_fragTex0;
    PipaMTLSamplerState *_fragSamp0;
    BOOL _hasClear;
    BOOL _skipStoreColor;
    uint32_t _clearRgba[4];
    a650_state_cache_t _stateCache;
    MTLViewport _viewport;
    BOOL _hasViewport;
    MTLScissorRect _scissor;
    BOOL _hasScissor;
    pipa_recorded_draw_t _draws[32];
    uint32_t _drawCount;
}

- (nullable instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf descriptor:(MTLRenderPassDescriptor *)desc {
    if (!cmdBuf || !desc) return nil;
    if ((self = [super init])) {
        _cmdBuf = cmdBuf;
        id<MTLTexture> tex = desc.colorAttachments[0].texture;
        if ([tex isKindOfClass:[PipaMTLTexture class]]) {
            _colorTex = (PipaMTLTexture *)tex;
        }
        a650_state_cache_reset(&_stateCache);
        _skipStoreColor = (desc.colorAttachments[0].storeAction == MTLStoreActionDontCare);
        if (desc.colorAttachments[0].loadAction == MTLLoadActionClear) {
            _hasClear = YES;
            MTLClearColor cc = desc.colorAttachments[0].clearColor;
            _clearRgba[0] = (uint32_t)(cc.red   * 255.0);
            _clearRgba[1] = (uint32_t)(cc.green * 255.0);
            _clearRgba[2] = (uint32_t)(cc.blue  * 255.0);
            _clearRgba[3] = (uint32_t)(cc.alpha * 255.0);
        }
    }
    return self;
}
- (void)setViewport:(MTLViewport)viewport { _viewport = viewport; _hasViewport = YES; }
- (void)setScissorRect:(MTLScissorRect)rect { _scissor = rect; _hasScissor = YES; }
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)pipelineState {
    if ([pipelineState isKindOfClass:[PipaMTLRenderPipelineState class]]) {
        _pso = (PipaMTLRenderPipelineState *)pipelineState;
    }
}
- (void)setVertexBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    (void)offset; (void)index;
    if ([buffer isKindOfClass:[PipaMTLBuffer class]]) {
        pipa_hm_bo_t bo = ((PipaMTLBuffer *)buffer).bo;
        (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &bo, 0);
    }
}
- (void)setFragmentBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    (void)offset; (void)index;
    if ([buffer isKindOfClass:[PipaMTLBuffer class]]) {
        pipa_hm_bo_t bo = ((PipaMTLBuffer *)buffer).bo;
        (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &bo, 0);
    }
}
- (void)setFragmentTexture:(nullable id<MTLTexture>)texture atIndex:(NSUInteger)index {
    if (index == 0 && [texture isKindOfClass:[PipaMTLTexture class]]) {
        _fragTex0 = (PipaMTLTexture *)texture;
        pipa_hm_bo_t bo = _fragTex0.bo;
        pipa_hm_bo_t dbo = _fragTex0.descBo;
        (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &bo, 0);
        (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &dbo, 0);
    }
}
- (void)setFragmentSamplerState:(nullable id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
    if (index == 0 && [sampler isKindOfClass:[PipaMTLSamplerState class]]) {
        _fragSamp0 = (PipaMTLSamplerState *)sampler;
        pipa_hm_bo_t bo = _fragSamp0.bo;
        (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &bo, 0);
    }
}
- (void)drawPrimitives:(MTLPrimitiveType)primitiveType vertexStart:(NSUInteger)vertexStart vertexCount:(NSUInteger)vertexCount {
    if (_drawCount >= 32u) return;
    _draws[_drawCount++] = (pipa_recorded_draw_t){
        .is_indexed = NO, .prim_type = mtl_prim_to_a6xx(primitiveType),
        .start_or_first = (uint32_t)vertexStart, .count = (uint32_t)vertexCount, .instances = 1u
    };
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitiveType indexCount:(NSUInteger)indexCount
                    indexType:(MTLIndexType)indexType indexBuffer:(id<MTLBuffer>)indexBuffer
            indexBufferOffset:(NSUInteger)indexBufferOffset {
    if (_drawCount >= 32u || ![indexBuffer isKindOfClass:[PipaMTLBuffer class]]) return;
    pipa_hm_bo_t ibo = ((PipaMTLBuffer *)indexBuffer).bo;
    (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &ibo, 0);
    _draws[_drawCount++] = (pipa_recorded_draw_t){
        .is_indexed = YES, .prim_type = mtl_prim_to_a6xx(primitiveType),
        .start_or_first = 0u, .count = (uint32_t)indexCount, .instances = 1u,
        .index_iova = ibo.iova + indexBufferOffset,
        .index_is_u32 = (indexType == MTLIndexTypeUInt32)
    };
}
- (int)emitTileDraws:(pipa_hm_cmdbuf_t *)cb {
    if (_hasViewport) {
        (void)pipa_hm_cmd_set_viewport_cached(cb, &_stateCache, (float)_viewport.originX, (float)_viewport.originY,
                                              (float)_viewport.width, (float)_viewport.height,
                                              (float)_viewport.znear, (float)_viewport.zfar);
    }
    if (_hasScissor && _scissor.width > 0 && _scissor.height > 0) {
        (void)pipa_hm_cmd_set_scissor_cached(cb, &_stateCache, (uint32_t)_scissor.x, (uint32_t)_scissor.y,
                                             (uint32_t)(_scissor.x + _scissor.width - 1),
                                             (uint32_t)(_scissor.y + _scissor.height - 1));
    }
    (void)pipa_hm_cmd_set_blend_cached(cb, &_stateCache, 0u, _pso ? (_pso.blendEnabled ? 1 : 0) : 0);
    for (uint32_t i = 0; i < _drawCount; ++i) {
        pipa_recorded_draw_t *d = &_draws[i];
        int rc = d->is_indexed
            ? pipa_hm_cmd_draw_indexed_ex(cb, d->prim_type, d->index_iova, d->count, d->instances,
                                          d->index_is_u32 ? 1 : 0, d->start_or_first, 0u)
            : pipa_hm_cmd_draw_primitives(cb, d->prim_type, d->start_or_first, d->count, d->instances);
        if (rc != 0) return rc;
    }
    return 0;
}
- (void)endEncoding {
    if (!_colorTex) return;
    // Query kernel GMEM tile planner (selector 0x7a)
    uint32_t tw = 0, th = 0, tx = 0, ty = 0, gmem_b = 0;
    uint32_t cpp = mtl_pixel_format_cpp(_colorTex.pixelFormat);
    (void)pipa_hm_plan_gmem_tiles(_cmdBuf.pipaDevice.hmDevice,
                                  (uint32_t)_colorTex.width, (uint32_t)_colorTex.height, cpp,
                                  &tw, &th, &tx, &ty, &gmem_b);
    pipa_hm_bo_t cbo = _colorTex.bo;
    a650_gmem_pass_desc_t pdesc;
    memset(&pdesc, 0, sizeof(pdesc));
    pdesc.color_bo     = &cbo;
    pdesc.width        = (uint32_t)_colorTex.width;
    pdesc.height       = (uint32_t)_colorTex.height;
    pdesc.cpp          = cpp;
    pdesc.color_format = mtl_pixel_format_to_a6xx(_colorTex.pixelFormat);
    pdesc.clear_color      = _hasClear ? 1u : 0u;
    pdesc.skip_store_color = _skipStoreColor ? 1u : 0u;
    memcpy(pdesc.clear_rgba, _clearRgba, sizeof(_clearRgba));

    // Pre-record draw stream once into a sub-allocated IB2 when multi-tile (tx*ty > 1):
    if (_drawCount > 0u && (tx * ty) > 1u && _cmdBuf.pipaDevice.subAlloc) {
        pipa_hm_cmdbuf_t tmpIb2;
        pipa_hm_cmd_begin(&tmpIb2, _cmdBuf.pipaDevice.hmDevice, 1);
        a650_state_cache_reset(&_stateCache);
        if ([self emitTileDraws:&tmpIb2] == 0 && tmpIb2.pm4.count > 0u) {
            a650_suballoc_slice_t ib2Slice;
            size_t ib2Bytes = (size_t)tmpIb2.pm4.count * 4u;
            int ib2Rc = -1;
            @synchronized (_cmdBuf.pipaDevice.subAllocLock) {
                ib2Rc = a650_suballoc_alloc(_cmdBuf.pipaDevice.subAlloc, ib2Bytes, 16u, &ib2Slice);
            }
            if (ib2Rc == 0) {
                memcpy(ib2Slice.cpu_ptr, tmpIb2.words, ib2Bytes);
                (void)pipa_hm_cmd_use_bo(_cmdBuf.hmCmdBuf, &ib2Slice.bo, 0);
                pdesc.ib2_iova   = ib2Slice.gpu_iova;
                pdesc.ib2_dwords = tmpIb2.pm4.count;
            }
        }
    }
    if (_pso) {
        pdesc.vs_iova     = _pso.vsBo.iova;
        pdesc.vs_instrlen = _pso.vsInstrlen;
        pdesc.fs_iova     = _pso.fsBo.iova;
        pdesc.fs_instrlen = _pso.fsInstrlen;
    }
    if (_fragTex0)  pdesc.fs_tex_iova  = _fragTex0.descGpuAddress;
    if (_fragSamp0) pdesc.fs_samp_iova = _fragSamp0.gpuAddress;
    pdesc.tile_draw_fn  = replay_recorded_draws;
    pdesc.tile_draw_ctx = (__bridge void *)self;
    int blendOn = (_pso && _pso.blendEnabled) ? 1 : 0;
    (void)pipa_hm_cmd_render_pass_auto(_cmdBuf.hmCmdBuf, &pdesc,
                                       _drawCount, 0, blendOn,
                                       NULL, NULL, NULL, NULL);
}

// --- Direct Metal v6.1: Inline bytes, batch bindings, state setters, hazard/fence/barrier ---
- (NSMutableArray *)_pipaTransientBuffers {
    static char kTransientKey;
    NSMutableArray *arr = objc_getAssociatedObject(self, &kTransientKey);
    if (!arr) {
        arr = [NSMutableArray array];
        objc_setAssociatedObject(self, &kTransientKey, arr, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return arr;
}
- (void)setVertexBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index {
    if (!bytes || length == 0) return;
    id<MTLBuffer> buf = [_cmdBuf.pipaDevice newBufferWithBytes:bytes length:length options:MTLResourceStorageModeShared];
    if (buf) {
        [[self _pipaTransientBuffers] addObject:buf];
        [self setVertexBuffer:buf offset:0 atIndex:index];
    }
}
- (void)setFragmentBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index {
    if (!bytes || length == 0) return;
    id<MTLBuffer> buf = [_cmdBuf.pipaDevice newBufferWithBytes:bytes length:length options:MTLResourceStorageModeShared];
    if (buf) {
        [[self _pipaTransientBuffers] addObject:buf];
        [self setFragmentBuffer:buf offset:0 atIndex:index];
    }
}
- (void)setVertexBuffers:(const id<MTLBuffer> _Nullable * _Nonnull)buffers
                 offsets:(const NSUInteger *)offsets
               withRange:(NSRange)range {
    if (!buffers || !offsets) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setVertexBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
    }
}
- (void)setFragmentBuffers:(const id<MTLBuffer> _Nullable * _Nonnull)buffers
                   offsets:(const NSUInteger *)offsets
                 withRange:(NSRange)range {
    if (!buffers || !offsets) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setFragmentBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
    }
}
- (void)setVertexTexture:(nullable id<MTLTexture>)texture atIndex:(NSUInteger)index {
    (void)texture; (void)index;
}
- (void)setVertexTextures:(const id<MTLTexture> _Nullable * _Nonnull)textures withRange:(NSRange)range {
    if (!textures) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setVertexTexture:textures[i] atIndex:range.location + i];
    }
}
- (void)setFragmentTextures:(const id<MTLTexture> _Nullable * _Nonnull)textures withRange:(NSRange)range {
    if (!textures) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setFragmentTexture:textures[i] atIndex:range.location + i];
    }
}
- (void)setVertexSamplerState:(nullable id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
    (void)sampler; (void)index;
}
- (void)setVertexSamplerStates:(const id<MTLSamplerState> _Nullable * _Nonnull)samplers withRange:(NSRange)range {
    if (!samplers) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setVertexSamplerState:samplers[i] atIndex:range.location + i];
    }
}
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> _Nullable * _Nonnull)samplers withRange:(NSRange)range {
    if (!samplers) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setFragmentSamplerState:samplers[i] atIndex:range.location + i];
    }
}
- (void)setDepthStencilState:(nullable id<MTLDepthStencilState>)depthStencilState { (void)depthStencilState; }
- (void)setCullMode:(MTLCullMode)cullMode { (void)cullMode; }
- (void)setFrontFacingWinding:(MTLWinding)frontFacingWinding { (void)frontFacingWinding; }
- (void)setTriangleFillMode:(MTLTriangleFillMode)fillMode { (void)fillMode; }
- (void)setBlendColorRed:(float)red green:(float)green blue:(float)blue alpha:(float)alpha {
    (void)red; (void)green; (void)blue; (void)alpha;
}
- (void)setStencilReferenceValue:(uint32_t)referenceValue { (void)referenceValue; }
- (void)setDepthBias:(float)depthBias slopeScale:(float)slopeScale clamp:(float)clamp {
    (void)depthBias; (void)slopeScale; (void)clamp;
}
- (void)setViewports:(const MTLViewport *)viewports count:(NSUInteger)count {
    if (viewports && count > 0) [self setViewport:viewports[0]];
}
- (void)setScissorRects:(const MTLScissorRect *)scissorRects count:(NSUInteger)count {
    if (scissorRects && count > 0) [self setScissorRect:scissorRects[0]];
}
- (void)useResource:(id<MTLResource>)resource usage:(MTLResourceUsage)usage {
    a650_hazard_tracker_t *ht = _cmdBuf.pipaDevice.hazardTracker;
    if (!ht || !resource) return;
    uint32_t h = 0u;
    if ([resource isKindOfClass:[PipaMTLBuffer class]]) h = ((PipaMTLBuffer *)resource).bo.handle;
    else if ([resource isKindOfClass:[PipaMTLTexture class]]) h = ((PipaMTLTexture *)resource).bo.handle;
    if (h) {
        uint32_t access = ((usage & MTLResourceUsageWrite) ? A650_HAZARD_WRITE : 0u) |
                          ((usage & (MTLResourceUsageRead | MTLResourceUsageSample)) ? A650_HAZARD_READ : 0u);
        uint32_t wf = 0u;
        @synchronized (_cmdBuf.pipaDevice.hazardLock) {
            (void)a650_hazard_track_bo(ht, h, access ? access : A650_HAZARD_READ, 0u, &wf);
        }
    }
}
- (void)useResource:(id<MTLResource>)resource usage:(MTLResourceUsage)usage stages:(MTLRenderStages)stages {
    (void)stages;
    [self useResource:resource usage:usage];
}
- (void)useResources:(const id<MTLResource> _Nonnull * _Nonnull)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage {
    if (!resources) return;
    for (NSUInteger i = 0; i < count; ++i) [self useResource:resources[i] usage:usage];
}
- (void)useResources:(const id<MTLResource> _Nonnull * _Nonnull)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage stages:(MTLRenderStages)stages {
    (void)stages;
    [self useResources:resources count:count usage:usage];
}
- (void)useHeap:(id<MTLHeap>)heap { (void)heap; }
- (void)useHeap:(id<MTLHeap>)heap stages:(MTLRenderStages)stages { (void)heap; (void)stages; }
- (void)useHeaps:(const id<MTLHeap> _Nonnull * _Nonnull)heaps count:(NSUInteger)count { (void)heaps; (void)count; }
- (void)useHeaps:(const id<MTLHeap> _Nonnull * _Nonnull)heaps count:(NSUInteger)count stages:(MTLRenderStages)stages { (void)heaps; (void)count; (void)stages; }
- (void)updateFence:(id<MTLFence>)fence afterStages:(MTLRenderStages)stages { (void)fence; (void)stages; }
- (void)waitForFence:(id<MTLFence>)fence beforeStages:(MTLRenderStages)stages { (void)fence; (void)stages; }
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope afterStages:(MTLRenderStages)after beforeStages:(MTLRenderStages)before {
    (void)scope; (void)after; (void)before;
}
- (void)memoryBarrierWithResources:(const id<MTLResource> _Nonnull * _Nonnull)resources count:(NSUInteger)count afterStages:(MTLRenderStages)after beforeStages:(MTLRenderStages)before {
    (void)resources; (void)count; (void)after; (void)before;
}
PIPA_LABEL_AND_FORWARD()
@end

static int replay_recorded_draws(pipa_hm_cmdbuf_t *cb, uint32_t tx, uint32_t ty, void *ctx) {
    (void)tx; (void)ty;
    PipaMTLRenderCommandEncoder *enc = (__bridge PipaMTLRenderCommandEncoder *)ctx;
    return [enc emitTileDraws:cb];
}

@implementation PipaMTLBlitCommandEncoder {
    PipaMTLCommandBuffer *_cmdBuf;
}
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf {
    if ((self = [super init])) _cmdBuf = cmdBuf;
    return self;
}
- (void)copyFromBuffer:(id<MTLBuffer>)sourceBuffer sourceOffset:(NSUInteger)sourceOffset
              toBuffer:(id<MTLBuffer>)destinationBuffer destinationOffset:(NSUInteger)destinationOffset
                  size:(NSUInteger)size {
    if (![sourceBuffer isKindOfClass:[PipaMTLBuffer class]] ||
        ![destinationBuffer isKindOfClass:[PipaMTLBuffer class]]) return;
    pipa_hm_bo_t sbo = ((PipaMTLBuffer *)sourceBuffer).bo;
    pipa_hm_bo_t dbo = ((PipaMTLBuffer *)destinationBuffer).bo;
    (void)pipa_hm_cmd_blit_copy(_cmdBuf.hmCmdBuf, &dbo, destinationOffset, &sbo, sourceOffset, (uint32_t)size);
}
- (void)endEncoding {}

- (void)copyFromTexture:(id<MTLTexture>)sourceTexture
            sourceSlice:(NSUInteger)sourceSlice
            sourceLevel:(NSUInteger)sourceLevel
           sourceOrigin:(MTLOrigin)sourceOrigin
             sourceSize:(MTLSize)sourceSize
              toTexture:(id<MTLTexture>)destinationTexture
       destinationSlice:(NSUInteger)destinationSlice
       destinationLevel:(NSUInteger)destinationLevel
      destinationOrigin:(MTLOrigin)destinationOrigin {
    if (![sourceTexture isKindOfClass:[PipaMTLTexture class]] ||
        ![destinationTexture isKindOfClass:[PipaMTLTexture class]]) return;
    PipaMTLTexture *src = (PipaMTLTexture *)sourceTexture;
    PipaMTLTexture *dst = (PipaMTLTexture *)destinationTexture;
    uint32_t cpp = mtl_pixel_format_cpp(src.pixelFormat);
    if (cpp == 0u || sourceSize.width == 0 || sourceSize.height == 0) return;
    if (sourceSize.width > SIZE_MAX / cpp) return;
    NSUInteger rowBytes = sourceSize.width * cpp;
    if (sourceSize.height > SIZE_MAX / rowBytes) return;
    void *tmp = malloc(rowBytes * sourceSize.height);
    if (!tmp) return;
    [src getBytes:tmp bytesPerRow:rowBytes bytesPerImage:0
       fromRegion:MTLRegionMake2D(sourceOrigin.x, sourceOrigin.y, sourceSize.width, sourceSize.height)
      mipmapLevel:sourceLevel slice:sourceSlice];
    [dst replaceRegion:MTLRegionMake2D(destinationOrigin.x, destinationOrigin.y, sourceSize.width, sourceSize.height)
           mipmapLevel:destinationLevel slice:destinationSlice
             withBytes:tmp bytesPerRow:rowBytes bytesPerImage:0];
    free(tmp);
}
- (void)copyFromTexture:(id<MTLTexture>)sourceTexture toTexture:(id<MTLTexture>)destinationTexture {
    if (!sourceTexture || !destinationTexture) return;
    NSUInteger w = sourceTexture.width < destinationTexture.width ? sourceTexture.width : destinationTexture.width;
    NSUInteger h = sourceTexture.height < destinationTexture.height ? sourceTexture.height : destinationTexture.height;
    [self copyFromTexture:sourceTexture sourceSlice:0 sourceLevel:0
             sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
                toTexture:destinationTexture destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
}
- (void)copyFromBuffer:(id<MTLBuffer>)sourceBuffer
          sourceOffset:(NSUInteger)sourceOffset
     sourceBytesPerRow:(NSUInteger)sourceBytesPerRow
   sourceBytesPerImage:(NSUInteger)sourceBytesPerImage
            sourceSize:(MTLSize)sourceSize
             toTexture:(id<MTLTexture>)destinationTexture
      destinationSlice:(NSUInteger)destinationSlice
      destinationLevel:(NSUInteger)destinationLevel
     destinationOrigin:(MTLOrigin)destinationOrigin {
    if (![sourceBuffer isKindOfClass:[PipaMTLBuffer class]] ||
        ![destinationTexture isKindOfClass:[PipaMTLTexture class]]) return;
    PipaMTLBuffer *src = (PipaMTLBuffer *)sourceBuffer;
    if (!src.contents || sourceOffset >= src.length) return;
    [(PipaMTLTexture *)destinationTexture
        replaceRegion:MTLRegionMake2D(destinationOrigin.x, destinationOrigin.y, sourceSize.width, sourceSize.height)
          mipmapLevel:destinationLevel slice:destinationSlice
            withBytes:(const uint8_t *)src.contents + sourceOffset
          bytesPerRow:sourceBytesPerRow bytesPerImage:sourceBytesPerImage];
}
- (void)copyFromTexture:(id<MTLTexture>)sourceTexture
            sourceSlice:(NSUInteger)sourceSlice
            sourceLevel:(NSUInteger)sourceLevel
           sourceOrigin:(MTLOrigin)sourceOrigin
             sourceSize:(MTLSize)sourceSize
               toBuffer:(id<MTLBuffer>)destinationBuffer
      destinationOffset:(NSUInteger)destinationOffset
 destinationBytesPerRow:(NSUInteger)destinationBytesPerRow
destinationBytesPerImage:(NSUInteger)destinationBytesPerImage {
    if (![sourceTexture isKindOfClass:[PipaMTLTexture class]] ||
        ![destinationBuffer isKindOfClass:[PipaMTLBuffer class]]) return;
    PipaMTLBuffer *dst = (PipaMTLBuffer *)destinationBuffer;
    if (!dst.contents || destinationOffset >= dst.length) return;
    [(PipaMTLTexture *)sourceTexture
             getBytes:(uint8_t *)dst.contents + destinationOffset
          bytesPerRow:destinationBytesPerRow bytesPerImage:destinationBytesPerImage
           fromRegion:MTLRegionMake2D(sourceOrigin.x, sourceOrigin.y, sourceSize.width, sourceSize.height)
          mipmapLevel:sourceLevel slice:sourceSlice];
}
- (void)fillBuffer:(id<MTLBuffer>)buffer range:(NSRange)range value:(uint8_t)value {
    if (![buffer isKindOfClass:[PipaMTLBuffer class]]) return;
    PipaMTLBuffer *b = (PipaMTLBuffer *)buffer;
    if (!b.contents || range.location >= b.length) return;
    NSUInteger len = range.length;
    if (len > b.length - range.location) len = b.length - range.location;
    memset((uint8_t *)b.contents + range.location, value, len);
}
- (void)synchronizeResource:(id<MTLResource>)resource { (void)resource; }
- (void)synchronizeTexture:(id<MTLTexture>)texture slice:(NSUInteger)slice level:(NSUInteger)level {
    (void)texture; (void)slice; (void)level;
}
- (void)generateMipmapsForTexture:(id<MTLTexture>)texture { (void)texture; }
- (void)updateFence:(id<MTLFence>)fence { (void)fence; }
- (void)waitForFence:(id<MTLFence>)fence { (void)fence; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLComputeCommandEncoder {
    PipaMTLCommandBuffer *_cmdBuf;
    PipaMTLComputePipelineState *_pso;
}
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf {
    if ((self = [super init])) _cmdBuf = cmdBuf;
    return self;
}
- (void)setComputePipelineState:(id<MTLComputePipelineState>)state {
    if ([state isKindOfClass:[PipaMTLComputePipelineState class]]) _pso = (PipaMTLComputePipelineState *)state;
}
- (void)dispatchThreadgroups:(MTLSize)grid threadsPerThreadgroup:(MTLSize)tg {
    if (!_pso) return;
    pipa_hm_bo_t sbo = _pso.csBo;
    a650_cs_dispatch_t d;
    memset(&d, 0, sizeof(d));
    d.shader_iova = sbo.iova;
    d.instrlen = _pso.csInstrlen;
    d.constlen = _pso.csConstlen;
    d.full_regs = _pso.csFullRegs;
    d.half_regs = _pso.csHalfRegs;
    d.local_size[0] = (uint32_t)tg.width;  d.local_size[1] = (uint32_t)tg.height;  d.local_size[2] = (uint32_t)tg.depth;
    d.num_groups[0] = (uint32_t)grid.width; d.num_groups[1] = (uint32_t)grid.height; d.num_groups[2] = (uint32_t)grid.depth;
    d.local_id_regid = A650_REGID_NONE;
    d.wgid_regid = A650_REGID_NONE;
    (void)pipa_hm_cmd_dispatch_compute(_cmdBuf.hmCmdBuf, &sbo, &d);
}
- (void)endEncoding {}

- (NSMutableArray *)_pipaTransientBuffers {
    static char kCompTransientKey;
    NSMutableArray *arr = objc_getAssociatedObject(self, &kCompTransientKey);
    if (!arr) {
        arr = [NSMutableArray array];
        objc_setAssociatedObject(self, &kCompTransientKey, arr, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return arr;
}
- (void)setBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    (void)offset; (void)index;
    if ([buffer isKindOfClass:[PipaMTLBuffer class]] && _cmdBuf.pipaDevice.hazardTracker) {
        uint32_t wf = 0u;
        @synchronized (_cmdBuf.pipaDevice.hazardLock) {
            (void)a650_hazard_track_bo(_cmdBuf.pipaDevice.hazardTracker,
                                       ((PipaMTLBuffer *)buffer).bo.handle,
                                       A650_HAZARD_READ | A650_HAZARD_WRITE, 0u, &wf);
        }
    }
}
- (void)setBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index { (void)offset; (void)index; }
- (void)setBuffers:(const id<MTLBuffer> _Nullable * _Nonnull)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range {
    if (!buffers || !offsets) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setBuffer:buffers[i] offset:offsets[i] atIndex:range.location + i];
    }
}
- (void)setBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index {
    if (!bytes || length == 0) return;
    id<MTLBuffer> buf = [_cmdBuf.pipaDevice newBufferWithBytes:bytes length:length options:MTLResourceStorageModeShared];
    if (buf) {
        [[self _pipaTransientBuffers] addObject:buf];
        [self setBuffer:buf offset:0 atIndex:index];
    }
}
- (void)setTexture:(nullable id<MTLTexture>)texture atIndex:(NSUInteger)index {
    (void)index;
    if ([texture isKindOfClass:[PipaMTLTexture class]] && _cmdBuf.pipaDevice.hazardTracker) {
        uint32_t wf = 0u;
        @synchronized (_cmdBuf.pipaDevice.hazardLock) {
            (void)a650_hazard_track_bo(_cmdBuf.pipaDevice.hazardTracker,
                                       ((PipaMTLTexture *)texture).bo.handle,
                                       A650_HAZARD_READ | A650_HAZARD_WRITE, 0u, &wf);
        }
    }
}
- (void)setTextures:(const id<MTLTexture> _Nullable * _Nonnull)textures withRange:(NSRange)range {
    if (!textures) return;
    for (NSUInteger i = 0; i < range.length; ++i) {
        [self setTexture:textures[i] atIndex:range.location + i];
    }
}
- (void)setSamplerState:(nullable id<MTLSamplerState>)sampler atIndex:(NSUInteger)index { (void)sampler; (void)index; }
- (void)setSamplerStates:(const id<MTLSamplerState> _Nullable * _Nonnull)samplers withRange:(NSRange)range { (void)samplers; (void)range; }
- (void)setThreadgroupMemoryLength:(NSUInteger)length atIndex:(NSUInteger)index { (void)length; (void)index; }
- (void)dispatchThreads:(MTLSize)threadsPerGrid threadsPerThreadgroup:(MTLSize)tg {
    NSUInteger tw = tg.width ? tg.width : 1;
    NSUInteger th = tg.height ? tg.height : 1;
    NSUInteger td = tg.depth ? tg.depth : 1;
    MTLSize groups = MTLSizeMake((threadsPerGrid.width + tw - 1) / tw,
                                 (threadsPerGrid.height + th - 1) / th,
                                 (threadsPerGrid.depth + td - 1) / td);
    [self dispatchThreadgroups:groups threadsPerThreadgroup:MTLSizeMake(tw, th, td)];
}
- (void)useResource:(id<MTLResource>)resource usage:(MTLResourceUsage)usage {
    a650_hazard_tracker_t *ht = _cmdBuf.pipaDevice.hazardTracker;
    if (!ht || !resource) return;
    uint32_t h = 0u;
    if ([resource isKindOfClass:[PipaMTLBuffer class]]) h = ((PipaMTLBuffer *)resource).bo.handle;
    else if ([resource isKindOfClass:[PipaMTLTexture class]]) h = ((PipaMTLTexture *)resource).bo.handle;
    if (h) {
        uint32_t access = ((usage & MTLResourceUsageWrite) ? A650_HAZARD_WRITE : 0u) |
                          ((usage & (MTLResourceUsageRead | MTLResourceUsageSample)) ? A650_HAZARD_READ : 0u);
        uint32_t wf = 0u;
        @synchronized (_cmdBuf.pipaDevice.hazardLock) {
            (void)a650_hazard_track_bo(ht, h, access ? access : A650_HAZARD_READ, 0u, &wf);
        }
    }
}
- (void)useResources:(const id<MTLResource> _Nonnull * _Nonnull)resources count:(NSUInteger)count usage:(MTLResourceUsage)usage {
    if (!resources) return;
    for (NSUInteger i = 0; i < count; ++i) [self useResource:resources[i] usage:usage];
}
- (void)useHeap:(id<MTLHeap>)heap { (void)heap; }
- (void)useHeaps:(const id<MTLHeap> _Nonnull * _Nonnull)heaps count:(NSUInteger)count { (void)heaps; (void)count; }
- (void)updateFence:(id<MTLFence>)fence { (void)fence; }
- (void)waitForFence:(id<MTLFence>)fence { (void)fence; }
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope { (void)scope; }
- (void)memoryBarrierWithResources:(const id<MTLResource> _Nonnull * _Nonnull)resources count:(NSUInteger)count { (void)resources; (void)count; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLCommandBuffer {
    PipaMTLCommandQueue *_queue;
    PipaMTLDevice *_device;
    pipa_hm_cmdbuf_t _cb;
    uint32_t _fence;
    PipaMTLTexture *_presentTex;
    id<MTLDrawable> _presentDrawable;
    NSMutableArray<MTLCommandBufferHandler> *_handlers;
    NSMutableArray<MTLCommandBufferHandler> *_scheduledHandlers;
    NSMutableArray<void (^)(void)> *_signalBlocks;
    MTLCommandBufferStatus _status;
    NSError *_error;
    CFTimeInterval _kernelStartTime;
    CFTimeInterval _kernelEndTime;
    CFTimeInterval _gpuStartTime;
    CFTimeInterval _gpuEndTime;
}
@synthesize pipaDevice = _device;
- (pipa_hm_cmdbuf_t *)hmCmdBuf { return &_cb; }

- (instancetype)initWithQueue:(PipaMTLCommandQueue *)queue device:(PipaMTLDevice *)device {
    if ((self = [super init])) {
        _queue = queue;
        _device = device;
        _handlers = [NSMutableArray array];
        _scheduledHandlers = [NSMutableArray array];
        _signalBlocks = [NSMutableArray array];
        _status = MTLCommandBufferStatusNotEnqueued;
        pipa_hm_cmd_begin(&_cb, device.hmDevice, 1);
    }
    return self;
}
- (nullable id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)descriptor {
    return [[PipaMTLRenderCommandEncoder alloc] initWithCommandBuffer:self descriptor:descriptor];
}
- (nullable id<MTLBlitCommandEncoder>)blitCommandEncoder {
    return [[PipaMTLBlitCommandEncoder alloc] initWithCommandBuffer:self];
}
- (nullable id<MTLComputeCommandEncoder>)computeCommandEncoder {
    return [[PipaMTLComputeCommandEncoder alloc] initWithCommandBuffer:self];
}
- (void)presentIOSurfaceTexture:(PipaMTLTexture *)texture {
    _presentTex = texture;
}
- (MTLCommandBufferStatus)status { return __atomic_load_n(&_status, __ATOMIC_ACQUIRE); }
- (nullable NSError *)error { return _error; }
- (CFTimeInterval)kernelStartTime { return _kernelStartTime; }
- (CFTimeInterval)kernelEndTime { return _kernelEndTime; }
- (CFTimeInterval)GPUStartTime { return _gpuStartTime; }
- (CFTimeInterval)GPUEndTime { return _gpuEndTime; }
- (void)enqueue {
    if (_status == MTLCommandBufferStatusNotEnqueued) _status = MTLCommandBufferStatusEnqueued;
}
- (void)addScheduledHandler:(MTLCommandBufferHandler)block {
    if (block) [_scheduledHandlers addObject:[block copy]];
}
- (void)addCompletedHandler:(MTLCommandBufferHandler)block {
    if (block) [_handlers addObject:[block copy]];
}
- (void)encodeSignalEvent:(id<MTLEvent>)event value:(uint64_t)value {
    if ([event isKindOfClass:[PipaMTLSharedEvent class]]) {
        PipaMTLSharedEvent *se = (PipaMTLSharedEvent *)event;
        [_signalBlocks addObject:^{
            se.signaledValue = value;
        }];
    }
}
- (void)encodeWaitForEvent:(id<MTLEvent>)event value:(uint64_t)value {
    if ([event isKindOfClass:[PipaMTLSharedEvent class]]) {
        [(PipaMTLSharedEvent *)event waitUntilSignaledValue:value timeoutMS:500];
    }
}
- (void)presentDrawable:(id<MTLDrawable>)drawable {
    _presentDrawable = drawable;
}
- (void)presentDrawable:(id<MTLDrawable>)drawable atTime:(CFTimeInterval)presentationTime {
    (void)presentationTime;
    _presentDrawable = drawable;
}
- (void)presentDrawable:(id<MTLDrawable>)drawable afterMinimumDuration:(CFTimeInterval)duration {
    (void)duration;
    _presentDrawable = drawable;
}
- (nullable id<MTLComputeCommandEncoder>)computeCommandEncoderWithDispatchType:(MTLDispatchType)dispatchType {
    (void)dispatchType;
    return [self computeCommandEncoder];
}
- (nullable id<MTLParallelRenderCommandEncoder>)parallelRenderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)renderPassDescriptor {
    return [[PipaMTLParallelRenderCommandEncoder alloc] initWithCommandBuffer:self descriptor:renderPassDescriptor];
}
- (void)waitUntilScheduled {
    if (_status < MTLCommandBufferStatusScheduled) _status = MTLCommandBufferStatusScheduled;
}
- (void)commit {
    _status = MTLCommandBufferStatusCommitted;
    _kernelStartTime = CFAbsoluteTimeGetCurrent();
    NSArray<MTLCommandBufferHandler> *pendingScheduled = [_scheduledHandlers copy];
    [_scheduledHandlers removeAllObjects];
    NSArray<MTLCommandBufferHandler> *pendingHandlers = [_handlers copy];
    [_handlers removeAllObjects];
    NSArray<void (^)(void)> *pendingSignals = [_signalBlocks copy];
    [_signalBlocks removeAllObjects];
    PipaMTLTexture *presentTex = _presentTex;
    _presentTex = nil;
    id<MTLDrawable> presentDrawable = _presentDrawable;
    _presentDrawable = nil;
    BOOL needsImmediateFlush = (presentTex != nil || presentDrawable != nil ||
                                pendingHandlers.count > 0 || pendingSignals.count > 0);

    if (presentTex && _device.hazardTracker) {
        uint32_t wf = 0u;
        @synchronized (_device.hazardLock) {
            (void)a650_hazard_track_bo(_device.hazardTracker, presentTex.bo.handle,
                                       A650_HAZARD_SCANOUT, 0u, &wf);
        }
    }

    if (_cb.pm4.count > 0u) {
        (void)[_device submitAsyncPM4:&_cb immediate:needsImmediateFlush fenceOut:&_fence];
    } else if (needsImmediateFlush) {
        _fence = [_device flushPendingBatch];
    }

    if (_fence && _device.hazardTracker) {
        @synchronized (_device.hazardLock) {
            a650_hazard_submit_fence(_device.hazardTracker, _fence, _cb.bo_count,
                                     (uint64_t)(_kernelStartTime * 1e9), presentTex ? 1u : 0u);
        }
    }

    _kernelEndTime = CFAbsoluteTimeGetCurrent();
    __atomic_store_n(&_status, MTLCommandBufferStatusScheduled, __ATOMIC_RELEASE);
    for (MTLCommandBufferHandler sh in pendingScheduled) {
        sh(self);
    }

    uint32_t waitFence = _fence;
    PipaMTLDevice *dev = _device;
    if (needsImmediateFlush) {
        dispatch_async(dev.completionQueue, ^{
            self->_gpuStartTime = CFAbsoluteTimeGetCurrent();
            if (waitFence) {
                int wrc = pipa_hm_wait_fence(dev.hmDevice, waitFence, 2000000000ULL);
                if (dev.hazardTracker) {
                    @synchronized (dev.hazardLock) {
                        if (wrc != 0) {
                            (void)a650_hazard_note_timeout(dev.hazardTracker, waitFence);
                        } else {
                            (void)a650_hazard_retire_fence(dev.hazardTracker, waitFence);
                        }
                    }
                }
                if (dev.subAlloc) {
                    @synchronized (dev.subAllocLock) {
                        (void)a650_suballoc_retire_fence(dev.subAlloc, waitFence);
                    }
                }
            }
            if (presentTex) {
                pipa_hm_bo_t pbo = presentTex.bo;
                (void)pipa_hm_present_iosurface(dev.hmDevice, &pbo);  // Selector 0x7f
            }
            if (presentDrawable) {
                [presentDrawable present];
            }
            for (void (^sig)(void) in pendingSignals) {
                sig();
            }
            self->_gpuEndTime = CFAbsoluteTimeGetCurrent();
            __atomic_store_n(&self->_status, MTLCommandBufferStatusCompleted, __ATOMIC_RELEASE);
            for (MTLCommandBufferHandler h in pendingHandlers) {
                h(self);
            }
        });
    }
}
- (void)waitUntilCompleted {
    if (!_fence) _fence = [_device flushPendingBatch];
    if (_fence) {
        (void)pipa_hm_wait_fence(_device.hmDevice, _fence, 2000000000ULL);
        if (_device.subAlloc) {
            @synchronized (_device.subAllocLock) {
                (void)a650_suballoc_retire_fence(_device.subAlloc, _fence);
            }
        }
    }
    __atomic_store_n(&_status, MTLCommandBufferStatusCompleted, __ATOMIC_RELEASE);
}
- (id<MTLDevice>)device { return _device; }
- (id<MTLCommandQueue>)commandQueue { return _queue; }
- (void)setResponsibleTaskIDs:(const uint32_t *)ids count:(NSUInteger)count { (void)ids; (void)count; }
- (NSUInteger)protectionOptions { return 0; }
- (void)setProtectionOptions:(NSUInteger)options { (void)options; }
- (NSUInteger)errorOptions { return 0; }
- (void)setErrorOptions:(NSUInteger)options { (void)options; }
- (BOOL)retainedReferences { return YES; }
- (void)setRetainedReferences:(BOOL)retained { (void)retained; }
- (NSMutableDictionary *)userDictionary {
    static char kUserDictKey;
    @synchronized (self) {
        NSMutableDictionary *d = objc_getAssociatedObject(self, &kUserDictKey);
        if (!d) {
            d = [NSMutableDictionary dictionary];
            objc_setAssociatedObject(self, &kUserDictKey, d, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        return d;
    }
}
PIPA_LABEL_AND_FORWARD()
@end

static NSData *pipa_unwrap_fat_metallib(NSData *data) {
    if (!data || data.length < 28) return data;
    const uint8_t *b = (const uint8_t *)data.bytes;
    uint32_t magic = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
    if (magic == 0xCAFEBABEu) {
        uint32_t nfat = ((uint32_t)b[4] << 24) | ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8) | b[7];
        for (uint32_t i = 0; i < nfat && (8u + (i + 1u) * 20u) <= data.length; ++i) {
            const uint8_t *e = b + 8u + i * 20u;
            uint32_t cpu = ((uint32_t)e[0] << 24) | ((uint32_t)e[1] << 16) | ((uint32_t)e[2] << 8) | e[3];
            uint32_t off = ((uint32_t)e[8] << 24) | ((uint32_t)e[9] << 16) | ((uint32_t)e[10] << 8) | e[11];
            uint32_t sz  = ((uint32_t)e[12] << 24) | ((uint32_t)e[13] << 16) | ((uint32_t)e[14] << 8) | e[15];
            if (cpu == 0x01000017u && off <= data.length && sz <= data.length - off) {
                return [data subdataWithRange:NSMakeRange(off, sz)];
            }
        }
    }
    return data;
}

@interface PipaMTLDepthStencilState : NSObject <MTLDepthStencilState>
- (instancetype)initWithDevice:(PipaMTLDevice *)device;
@end

@implementation PipaMTLDepthStencilState {
    __weak PipaMTLDevice *_device;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device {
    if ((self = [super init])) _device = device;
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
@end


// --- Direct Metal v6: macOS 27.3 Synchronization & Resource Objects ---
@implementation PipaMTLEvent {
    __weak PipaMTLDevice *_device;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device {
    if ((self = [super init])) { _device = device; }
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLSharedEvent {
    uint64_t _signaledValue;
    NSCondition *_cond;
    NSMutableArray<NSDictionary *> *_listeners;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device {
    if ((self = [super initWithDevice:device])) {
        _cond = [[NSCondition alloc] init];
        _listeners = [NSMutableArray array];
    }
    return self;
}
- (uint64_t)signaledValue {
    [_cond lock];
    uint64_t v = _signaledValue;
    [_cond unlock];
    return v;
}
- (void)setSignaledValue:(uint64_t)signaledValue {
    NSMutableArray<NSDictionary *> *toFire = [NSMutableArray array];
    [_cond lock];
    if (signaledValue > _signaledValue) {
        _signaledValue = signaledValue;
    }
    NSMutableIndexSet *removeIdx = [NSMutableIndexSet indexSet];
    [_listeners enumerateObjectsUsingBlock:^(NSDictionary *entry, NSUInteger idx, BOOL *stop) {
        (void)stop;
        if ([entry[@"value"] unsignedLongLongValue] <= _signaledValue) {
            [toFire addObject:entry];
            [removeIdx addIndex:idx];
        }
    }];
    [_listeners removeObjectsAtIndexes:removeIdx];
    [_cond broadcast];
    [_cond unlock];
    for (NSDictionary *entry in toFire) {
        MTLSharedEventNotificationBlock blk = entry[@"block"];
        dispatch_queue_t q = entry[@"queue"];
        uint64_t v = [entry[@"value"] unsignedLongLongValue];
        if (blk) {
            dispatch_async(q ? q : dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
                blk(self, v);
            });
        }
    }
}
- (void)notifyListener:(MTLSharedEventListener *)listener
               atValue:(uint64_t)value
                 block:(MTLSharedEventNotificationBlock)block {
    if (!block) return;
    dispatch_queue_t q = listener ? listener.dispatchQueue : nil;
    [_cond lock];
    if (_signaledValue >= value) {
        uint64_t cur = _signaledValue;
        [_cond unlock];
        dispatch_async(q ? q : dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            block(self, cur);
        });
        return;
    }
    NSMutableDictionary *entry = [NSMutableDictionary dictionary];
    entry[@"value"] = @(value);
    entry[@"block"] = [block copy];
    if (q) entry[@"queue"] = q;
    [_listeners addObject:entry];
    [_cond unlock];
}
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)milliseconds {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:(double)milliseconds / 1000.0];
    [_cond lock];
    while (_signaledValue < value) {
        if (![_cond waitUntilDate:deadline]) break;
    }
    BOOL ok = (_signaledValue >= value);
    [_cond unlock];
    return ok;
}
- (nullable MTLSharedEventHandle *)newSharedEventHandle { return nil; }
@end

@implementation PipaMTLFence {
    __weak PipaMTLDevice *_device;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device {
    if ((self = [super init])) { _device = device; }
    return self;
}
- (id<MTLDevice>)device { return _device; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLHeap {
    __weak PipaMTLDevice *_device;
    NSUInteger _size;
    NSUInteger _usedSize;
    MTLStorageMode _storageMode;
    MTLCPUCacheMode _cpuCacheMode;
    MTLHazardTrackingMode _hazardTrackingMode;
    MTLHeapType _type;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLHeapDescriptor *)desc {
    if ((self = [super init])) {
        _device = device;
        _size = desc ? desc.size : (4u * 1024u * 1024u);
        _storageMode = desc ? desc.storageMode : MTLStorageModeShared;
        _cpuCacheMode = desc ? desc.cpuCacheMode : MTLCPUCacheModeDefaultCache;
        _hazardTrackingMode = desc ? desc.hazardTrackingMode : MTLHazardTrackingModeTracked;
        _type = desc ? desc.type : MTLHeapTypeAutomatic;
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
- (NSUInteger)size { return _size; }
- (NSUInteger)usedSize { return _usedSize; }
- (NSUInteger)currentAllocatedSize { return _size; }
- (MTLStorageMode)storageMode { return _storageMode; }
- (MTLCPUCacheMode)cpuCacheMode { return _cpuCacheMode; }
- (MTLHazardTrackingMode)hazardTrackingMode { return _hazardTrackingMode; }
- (MTLResourceOptions)resourceOptions { return MTLResourceStorageModeShared; }
- (MTLHeapType)type { return _type; }
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)alignment {
    if (alignment == 0) alignment = 64;
    NSUInteger rem = (_size > _usedSize) ? (_size - _usedSize) : 0;
    return rem & ~(alignment - 1u);
}
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)state {
    return (state == MTLPurgeableStateKeepCurrent) ? MTLPurgeableStateNonVolatile : state;
}
- (nullable id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    id<MTLBuffer> buf = [_device newBufferWithLength:length options:options];
    if (buf && length <= NSUIntegerMax - 63u) {
        NSUInteger aligned = (length + 63u) & ~(NSUInteger)63u;
        @synchronized (self) { _usedSize = (_usedSize <= NSUIntegerMax - aligned) ? (_usedSize + aligned) : NSUIntegerMax; }
    }
    return buf;
}
- (nullable id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options offset:(NSUInteger)offset {
    (void)offset;
    return [self newBufferWithLength:length options:options];
}
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)desc {
    id<MTLTexture> tex = [_device newTextureWithDescriptor:desc];
    if (tex && desc) {
        uint32_t cpp = mtl_pixel_format_cpp(desc.pixelFormat);
        if (cpp == 0u) cpp = 4u;
        if (desc.width <= SIZE_MAX / cpp) {
            NSUInteger row = desc.width * cpp;
            NSUInteger bytes = (desc.height <= SIZE_MAX / row) ? (row * desc.height) : NSUIntegerMax;
            @synchronized (self) { _usedSize = (_usedSize <= NSUIntegerMax - bytes) ? (_usedSize + bytes) : NSUIntegerMax; }
        }
    }
    return tex;
}
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)desc offset:(NSUInteger)offset {
    (void)offset;
    return [self newTextureWithDescriptor:desc];
}
- (NSUInteger)protectionOptions { return 0; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLBinaryArchive {
    __weak PipaMTLDevice *_device;
    NSURL *_url;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLBinaryArchiveDescriptor *)desc {
    if ((self = [super init])) {
        _device = device;
        _url = desc ? desc.url : nil;
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
- (BOOL)addComputePipelineFunctionsWithDescriptor:(MTLComputePipelineDescriptor *)descriptor error:(NSError **)error {
    (void)descriptor; if (error) *error = nil; return YES;
}
- (BOOL)addRenderPipelineFunctionsWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor error:(NSError **)error {
    (void)descriptor; if (error) *error = nil; return YES;
}
- (BOOL)addTileRenderPipelineFunctionsWithDescriptor:(MTLTileRenderPipelineDescriptor *)descriptor error:(NSError **)error {
    (void)descriptor; if (error) *error = nil; return YES;
}
- (BOOL)serializeToURL:(NSURL *)url error:(NSError **)error {
    (void)url; if (error) *error = nil; return YES;
}
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLResidencySet {
    __weak PipaMTLDevice *_device;
    NSMutableSet *_allocations;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(nullable id)desc {
    (void)desc;
    if ((self = [super init])) {
        _device = device;
        _allocations = [NSMutableSet set];
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
- (void)addAllocation:(id)allocation { if (allocation) { @synchronized (self) { [_allocations addObject:allocation]; } } }
- (void)addAllocations:(const id _Nonnull * _Nonnull)allocations count:(NSUInteger)count {
    if (!allocations) return;
    @synchronized (self) {
        for (NSUInteger i = 0; i < count; ++i) {
            if (allocations[i]) [_allocations addObject:allocations[i]];
        }
    }
}
- (void)removeAllocation:(id)allocation { if (allocation) { @synchronized (self) { [_allocations removeObject:allocation]; } } }
- (void)removeAllAllocations { @synchronized (self) { [_allocations removeAllObjects]; } }
- (void)commit {}
- (void)requestResidency {}
- (void)endResidency {}
- (NSUInteger)allocationCount { @synchronized (self) { return _allocations.count; } }
- (uint64_t)allocatedSize { return (uint64_t)self.allocationCount * 4096ULL; }
- (NSArray *)allAllocations { @synchronized (self) { return _allocations.allObjects; } }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLArgumentEncoder {
    __weak PipaMTLDevice *_device;
    PipaMTLBuffer *_argBuf;
    NSUInteger _argOffset;
    NSUInteger _encodedLength;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device arguments:(nullable NSArray *)arguments {
    if ((self = [super init])) {
        _device = device;
        NSUInteger count = arguments ? arguments.count : 16;
        _encodedLength = (count < 16 ? 16 : count) * 64u;
    }
    return self;
}
- (id<MTLDevice>)device { return _device; }
- (NSUInteger)encodedLength { return _encodedLength; }
- (NSUInteger)alignment { return 64; }
- (void)setArgumentBuffer:(nullable id<MTLBuffer>)argumentBuffer offset:(NSUInteger)offset {
    _argBuf = [argumentBuffer isKindOfClass:[PipaMTLBuffer class]] ? (PipaMTLBuffer *)argumentBuffer : nil;
    _argOffset = offset;
}
- (void)setBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
    if (!_argBuf || !_argBuf.contents) return;
    uint64_t addr = ([buffer isKindOfClass:[PipaMTLBuffer class]])
                        ? (((PipaMTLBuffer *)buffer).gpuAddress + offset)
                        : 0ULL;
    if (_argOffset <= _argBuf.length && index <= (SIZE_MAX - _argOffset) / 16u) {
        size_t pos = _argOffset + index * 16u;
        if (pos <= _argBuf.length && sizeof(uint64_t) <= _argBuf.length - pos) {
            memcpy((uint8_t *)_argBuf.contents + pos, &addr, sizeof(uint64_t));
        }
    }
}
- (void)setTexture:(nullable id<MTLTexture>)texture atIndex:(NSUInteger)index {
    if (!_argBuf || !_argBuf.contents) return;
    uint64_t addr = ([texture isKindOfClass:[PipaMTLTexture class]])
                        ? ((PipaMTLTexture *)texture).descGpuAddress
                        : 0ULL;
    if (_argOffset <= _argBuf.length && index <= (SIZE_MAX - _argOffset) / 16u) {
        size_t pos = _argOffset + index * 16u;
        if (pos <= _argBuf.length && sizeof(uint64_t) <= _argBuf.length - pos) {
            memcpy((uint8_t *)_argBuf.contents + pos, &addr, sizeof(uint64_t));
        }
    }
}
- (void)setSamplerState:(nullable id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
    if (!_argBuf || !_argBuf.contents) return;
    uint64_t addr = ([sampler isKindOfClass:[PipaMTLSamplerState class]])
                        ? ((PipaMTLSamplerState *)sampler).gpuAddress
                        : 0ULL;
    if (_argOffset <= _argBuf.length && index <= (SIZE_MAX - _argOffset) / 16u) {
        size_t pos = _argOffset + index * 16u;
        if (pos <= _argBuf.length && sizeof(uint64_t) <= _argBuf.length - pos) {
            memcpy((uint8_t *)_argBuf.contents + pos, &addr, sizeof(uint64_t));
        }
    }
}
- (void *)constantDataAtIndex:(NSUInteger)index {
    if (!_argBuf || !_argBuf.contents) return NULL;
    if (_argOffset > _argBuf.length || index > (SIZE_MAX - _argOffset) / 16u) return NULL;
    size_t pos = _argOffset + index * 16u;
    return (pos < _argBuf.length) ? ((uint8_t *)_argBuf.contents + pos) : NULL;
}
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLParallelRenderCommandEncoder {
    PipaMTLCommandBuffer *_cmdBuf;
    MTLRenderPassDescriptor *_desc;
}
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf
                           descriptor:(MTLRenderPassDescriptor *)desc {
    if ((self = [super init])) {
        _cmdBuf = cmdBuf;
        _desc = desc;
    }
    return self;
}
- (nullable id<MTLRenderCommandEncoder>)renderCommandEncoder {
    return [[PipaMTLRenderCommandEncoder alloc] initWithCommandBuffer:_cmdBuf descriptor:_desc];
}
- (void)setColorStoreAction:(MTLStoreAction)storeAction atIndex:(NSUInteger)colorAttachmentIndex {
    (void)storeAction; (void)colorAttachmentIndex;
}
- (void)setDepthStoreAction:(MTLStoreAction)storeAction { (void)storeAction; }
- (void)setStencilStoreAction:(MTLStoreAction)storeAction { (void)storeAction; }
- (void)endEncoding {}
- (id<MTLDevice>)device { return _cmdBuf.device; }
PIPA_LABEL_AND_FORWARD()
@end

@implementation PipaMTLCommandQueue {
    PipaMTLDevice *_device;
    NSUInteger _gpuPriority;
    NSUInteger _bgGpuPriority;
    dispatch_queue_t _completionQueue;
    dispatch_queue_t _submissionQueue;
}
- (instancetype)initWithDevice:(PipaMTLDevice *)device {
    if ((self = [super init])) {
        _device = device;
        _gpuPriority = 1;
        _bgGpuPriority = 2;
    }
    return self;
}
- (nullable id<MTLCommandBuffer>)commandBuffer {
    return [[PipaMTLCommandBuffer alloc] initWithQueue:self device:_device];
}
- (id<MTLDevice>)device { return _device; }
- (void)setCompletionQueue:(dispatch_queue_t)queue { _completionQueue = queue; }
- (void)setSubmissionQueue:(dispatch_queue_t)queue { _submissionQueue = queue; }
- (NSUInteger)getGPUPriority { return _gpuPriority; }
- (NSUInteger)getBackgroundGPUPriority { return _bgGpuPriority; }
- (BOOL)setGPUPriority:(NSUInteger)prio { _gpuPriority = prio; return YES; }
- (BOOL)setGPUPriority:(NSUInteger)prio offset:(NSUInteger)off { (void)off; _gpuPriority = prio; return YES; }
- (BOOL)_setGPUPriority:(NSUInteger)prio backgroundPriority:(NSUInteger)bg {
    _gpuPriority = prio; _bgGpuPriority = bg; return YES;
}
PIPA_LABEL_AND_FORWARD()
@end

// ============================================================================
// PipaMTLDevice (MetalPluginClassName)
// ============================================================================
#define PIPA_IB_RING_SLOTS 8u
typedef struct {
    void        *cpuPtr;
    size_t       capBytes;
    pipa_hm_bo_t bo;
    uint32_t     lastFence;
} pipa_ib_ring_slot_t;

@implementation PipaMTLDeviceLoader
+ (void)load {
    // MTLAddDevice asserts conformsToProtocol:@protocol(MTLDeviceSPI) (abort() if missing).
    // Match ArcturusEngineCA.m & IOGPUMetalDeviceShim.h by adopting private/public protocols at load time.
    static const char *const kConformances[][2] = {
        {"PipaMTLDevice", "MTLDevice"},
        {"PipaMTLDevice", "MTLDeviceSPI"},
        {"PipaMTLBuffer", "MTLBuffer"},
        {"PipaMTLTexture", "MTLTexture"},
        {"PipaMTLLibrary", "MTLLibrary"},
        {"PipaMTLFunction", "MTLFunction"},
        {"PipaMTLComputePipelineState", "MTLComputePipelineState"},
        {"PipaMTLRenderPipelineState", "MTLRenderPipelineState"},
        {"PipaMTLSamplerState", "MTLSamplerState"},
        {"PipaMTLCommandQueue", "MTLCommandQueue"},
        {"PipaMTLCommandBuffer", "MTLCommandBuffer"},
        {"PipaMTLRenderCommandEncoder", "MTLRenderCommandEncoder"},
        {"PipaMTLBlitCommandEncoder", "MTLBlitCommandEncoder"},
        {"PipaMTLComputeCommandEncoder", "MTLComputeCommandEncoder"},
        {"PipaMTLDepthStencilState", "MTLDepthStencilState"},
    };
    for (size_t i = 0; i < sizeof(kConformances) / sizeof(kConformances[0]); ++i) {
        Class cls = objc_getClass(kConformances[i][0]);
        Protocol *proto = objc_getProtocol(kConformances[i][1]);
        if (cls && proto && !class_conformsToProtocol(cls, proto)) {
            class_addProtocol(cls, proto);
        }
    }
    fprintf(stderr, "PipaMTLDeviceLoader: +load MTLDeviceSPI=%d\n",
            class_conformsToProtocol(objc_getClass("PipaMTLDevice"), objc_getProtocol("MTLDeviceSPI")) ? 1 : 0);
    fflush(stderr);
}
- (nullable instancetype)initWithAcceleratorPort:(io_service_t)acceleratorPort {
    // Keep loader instance alive so -[IOGPUMetalDevice dealloc] never tears down uninitialized state.
    static NSMutableArray *sKept;
    static dispatch_once_t sOnce;
    dispatch_once(&sOnce, ^{ sKept = [NSMutableArray array]; });
    @synchronized (sKept) { [sKept addObject:self]; }
    fprintf(stderr, "PipaMTLDeviceLoader: initWithAcceleratorPort(%u) -> PipaMTLDevice (_MTLDevice)\n",
            (unsigned)acceleratorPort);
    fflush(stderr);
    return (id)[[PipaMTLDevice alloc] initWithAcceleratorPort:acceleratorPort];
}
@end

@implementation PipaMTLDevice {
    io_connect_t _conn;
    pipa_hm_device_t _hmDev;
    a650_scache_t _scache;
    a650_suballoc_t _subAlloc;
    a650_hazard_tracker_t _hazardTracker;
    NSObject *_scacheLock;
    NSObject *_subAllocLock;
    NSObject *_hazardLock;
    BOOL _xr10Enabled;
    pipa_ib_ring_slot_t _ibRing[PIPA_IB_RING_SLOTS];
    uint32_t _ibRingCursor;
    pipa_hm_cmdbuf_t _batchCb;
    BOOL _batchHasWork;
    dispatch_queue_t _completionQueue;
    dispatch_queue_t _psoCompileQueue;
    io_service_t _acceleratorPort;
    id _deviceWrapper;
    id _acceleratorService;
    id _targetArch;
    unsigned long _gpuPriority;
    unsigned long _bgGpuPriority;
}

- (pipa_hm_device_t *)hmDevice { return &_hmDev; }
- (a650_scache_t *)shaderCache { return &_scache; }
- (a650_suballoc_t *)subAlloc { return &_subAlloc; }
- (a650_hazard_tracker_t *)hazardTracker { return &_hazardTracker; }
- (NSObject *)scacheLock { return _scacheLock; }
- (NSObject *)subAllocLock { return _subAllocLock; }
- (NSObject *)hazardLock { return _hazardLock; }
- (BOOL)xr10Enabled { return _xr10Enabled; }

- (nullable instancetype)initWithAcceleratorPort:(io_service_t)acceleratorPort {
    if ((self = [super init])) {
        _scacheLock = [NSObject new];
        _subAllocLock = [NSObject new];
        _hazardLock = [NSObject new];
        if (acceleratorPort) IOObjectRetain(acceleratorPort);
        _acceleratorPort = acceleratorPort;
        fprintf(stderr, "PipaMTLDevice: initWithAcceleratorPort(%u) enter\n", (unsigned)acceleratorPort);
        // Always prefer the dedicated HakiosGPU IOService (PipaHakiosMetalBridge.cpp) so
        // selector 0x09 / 0x40..0x4b / 0x79..0x7f never go to AGXAccelerator (0xe00002c7).
        io_service_t hakiosSvc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceNameMatching("HakiosGPU"));
        if (!hakiosSvc) {
            hakiosSvc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PipaHakiosMetalService"));
        }
        io_service_t targetPort = hakiosSvc ? hakiosSvc : acceleratorPort;
        kern_return_t kr = targetPort ? IOServiceOpen(targetPort, mach_task_self(), 0, &_conn) : kIOReturnNoDevice;
        fprintf(stderr, "PipaMTLDevice: hakiosSvc=%u target=%u kr=0x%x conn=%u\n",
                (unsigned)hakiosSvc, (unsigned)targetPort, (unsigned)kr, (unsigned)_conn);
        if (hakiosSvc) IOObjectRelease(hakiosSvc);
        if (kr != KERN_SUCCESS || !_conn) {
            if (acceleratorPort && acceleratorPort != targetPort) {
                kr = IOServiceOpen(acceleratorPort, mach_task_self(), 0, &_conn);
            }
            if (kr != KERN_SUCCESS || !_conn) return nil;
        }
        pipa_hm_transport_t tr = { (void *)(uintptr_t)_conn, iokit_hm_transport_call };
        int openRc = pipa_hm_device_open(&_hmDev, &tr);
        if (openRc != 0) {
            fprintf(stderr, "PipaMTLDevice: pipa_hm_device_open failed rc=%d\n", openRc);
            IOServiceClose(_conn); _conn = 0; return nil;
        }
        fprintf(stderr, "PipaMTLDevice: open OK\n");
        fflush(stderr);
        if (!pipa_metal_scope_allows_current_process()) {
            fprintf(stderr, "PipaMTLDevice: gated off by pipa-metal-scope for %s\n", getprogname() ?: "?");
            fflush(stderr);
            pipa_hm_device_close(&_hmDev);
            IOServiceClose(_conn); _conn = 0;
            return nil;
        }
        a650_hazard_init(&_hazardTracker);
        int scRc = a650_scache_init(&_scache, NULL);
        int saRc = a650_suballoc_init(&_subAlloc, &_hmDev, A650_SUBALLOC_DEFAULT_SLAB_SZ, A650_SUBALLOC_MAX_SLABS);
        pipa_hm_cmd_begin(&_batchCb, &_hmDev, 1);
        _batchHasWork = NO;
        const char *xr10Env = getenv("PIPA_METAL_XR10");
        _xr10Enabled = (xr10Env && xr10Env[0] == '1') ? YES : NO;
        _completionQueue = dispatch_queue_create("com.pipa.hakios.metal.completion", DISPATCH_QUEUE_SERIAL);
        dispatch_queue_attr_t psoAttr = dispatch_queue_attr_make_with_qos_class(
            DISPATCH_QUEUE_CONCURRENT, QOS_CLASS_USER_INITIATED, 0);
        _psoCompileQueue = dispatch_queue_create("com.pipa.hakios.metal.pso", psoAttr);
        // Retain only after open & scope checks succeed so failed init does not leak self.
        static NSMutableArray *sKept;
        static dispatch_once_t sOnce;
        dispatch_once(&sOnce, ^{ sKept = [NSMutableArray array]; });
        @synchronized (sKept) { [sKept addObject:self]; }
        fprintf(stderr, "PipaMTLDevice: init done sc=%d sa=%d self=%p\n", scRc, saRc, (__bridge void *)self);
        fflush(stderr);
    }
    return self;
}

- (nullable instancetype)initWithHakiosService {
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceNameMatching("HakiosGPU"));
    if (!svc) {
        svc = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("PipaHakiosMetalService"));
    }
    if (!svc) return nil;
    id obj = [self initWithAcceleratorPort:svc];
    IOObjectRelease(svc);
    return obj;
}

- (dispatch_queue_t)completionQueue { return _completionQueue; }

- (BOOL)_submitLockedPM4:(pipa_hm_cmdbuf_t *)cb fenceOut:(uint32_t *)fenceOut {
    if (!cb || cb->pm4.count == 0u) return NO;
    size_t need = ((size_t)cb->pm4.count * 4u + 4095u) & ~(size_t)4095u;
    pipa_ib_ring_slot_t *slot = &_ibRing[_ibRingCursor % PIPA_IB_RING_SLOTS];
    _ibRingCursor++;
    if (slot->lastFence != 0u) {
        (void)pipa_hm_wait_fence(&_hmDev, slot->lastFence, 2000000000ULL);
        @synchronized (_subAllocLock) {
            (void)a650_suballoc_retire_fence(&_subAlloc, slot->lastFence);
        }
        slot->lastFence = 0u;
    }
    if (slot->capBytes < need) {
        if (slot->bo.handle) pipa_hm_bo_close(&_hmDev, &slot->bo);
        if (slot->cpuPtr) { free(slot->cpuPtr); slot->cpuPtr = NULL; }
        slot->capBytes = 0;
        size_t allocSz = need < (64u * 1024u) ? (64u * 1024u) : need;
        if (posix_memalign(&slot->cpuPtr, 4096u, allocSz) != 0 || !slot->cpuPtr) return NO;
        if (pipa_hm_bo_import_userptr(&_hmDev, (uint64_t)(uintptr_t)slot->cpuPtr, allocSz, 1u, &slot->bo) != 0) {
            free(slot->cpuPtr); slot->cpuPtr = NULL; return NO;
        }
        slot->capBytes = allocSz;
    }
    memcpy(slot->cpuPtr, cb->words, (size_t)cb->pm4.count * 4u);
    uint32_t fence = 0u;
    if (pipa_hm_cmd_commit(cb, &slot->bo, &fence) != 0) return NO;
    slot->lastFence = fence;
    @synchronized (_subAllocLock) {
        a650_suballoc_mark_fence(&_subAlloc, fence);
    }
    if (fenceOut) *fenceOut = fence;
    return YES;
}

- (uint32_t)flushPendingBatch {
    @synchronized (self) {
        if (!_batchHasWork || _batchCb.pm4.count == 0u) return 0u;
        uint32_t fence = 0u;
        (void)[self _submitLockedPM4:&_batchCb fenceOut:&fence];
        pipa_hm_cmd_begin(&_batchCb, &_hmDev, 1);
        _batchHasWork = NO;
        return fence;
    }
}

- (BOOL)submitAsyncPM4:(pipa_hm_cmdbuf_t *)cb immediate:(BOOL)immediate fenceOut:(uint32_t *)fenceOut {
    if (!cb || cb->pm4.count == 0u) return NO;
    @synchronized (self) {
        // Coalesce back-to-back non-blocking commits into _batchCb to minimize SW-PAC IOKit hops.
        BOOL fitsBatch = (!immediate)
            && (_batchCb.pm4.count + cb->pm4.count <= (PIPA_HM_MAX_CMD_WORDS * 3u) / 4u)
            && (_batchCb.bo_count + cb->bo_count <= PIPA_HM_MAX_CMD_BOS);
        if (fitsBatch) {
            memcpy(_batchCb.words + _batchCb.pm4.count, cb->words, (size_t)cb->pm4.count * 4u);
            _batchCb.pm4.count += cb->pm4.count;
            for (uint32_t i = 0u; i < cb->bo_count; ++i) {
                pipa_hm_bo_t tmp = { .handle = cb->bo_handles[i] };
                (void)pipa_hm_cmd_use_bo(&_batchCb, &tmp, (cb->bo_flags[i] & 2u) ? 1 : 0);
            }
            _batchHasWork = YES;
            if (fenceOut) *fenceOut = 0u;
            return YES;
        }
        // Flush any queued batch first to preserve strict command ordering.
        if (_batchHasWork && _batchCb.pm4.count > 0u) {
            (void)[self _submitLockedPM4:&_batchCb fenceOut:NULL];
            pipa_hm_cmd_begin(&_batchCb, &_hmDev, 1);
            _batchHasWork = NO;
        }
        return [self _submitLockedPM4:cb fenceOut:fenceOut];
    }
}

- (BOOL)submitAsyncPM4:(pipa_hm_cmdbuf_t *)cb fenceOut:(uint32_t *)fenceOut {
    return [self submitAsyncPM4:cb immediate:YES fenceOut:fenceOut];
}

- (void)dealloc {
    (void)[self flushPendingBatch];
    for (uint32_t i = 0u; i < PIPA_IB_RING_SLOTS; ++i) {
        if (_ibRing[i].lastFence) {
            (void)pipa_hm_wait_fence(&_hmDev, _ibRing[i].lastFence, 2000000000ULL);
        }
        if (_ibRing[i].bo.handle) pipa_hm_bo_close(&_hmDev, &_ibRing[i].bo);
        if (_ibRing[i].cpuPtr) { free(_ibRing[i].cpuPtr); _ibRing[i].cpuPtr = NULL; }
    }
    a650_suballoc_destroy(&_subAlloc);
    pipa_hm_device_close(&_hmDev);
    if (_conn) { IOServiceClose(_conn); _conn = 0; }
    if (_acceleratorPort) { IOObjectRelease(_acceleratorPort); _acceleratorPort = 0; }
}

- (NSString *)name { return @"Qualcomm Adreno 650 (Direct Metal)"; }
- (NSUInteger)minConstantBufferAlignmentBytes { return 64; }
- (NSUInteger)deviceLinearReadOnlyTextureAlignmentBytes { return 64; }
- (BOOL)supportsExtendedXR10Formats { return _xr10Enabled; }

- (nullable id<MTLCommandQueue>)newCommandQueue {
    static int c = 0; if (++c <= 4) { fprintf(stderr, "PipaMTLDevice: newCommandQueue\n"); fflush(stderr); }
    return [[PipaMTLCommandQueue alloc] initWithDevice:self];
}
- (nullable id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    (void)options;
    static int c = 0; if (++c <= 4) { fprintf(stderr, "PipaMTLDevice: newBufferWithLength(%lu)\n", (unsigned long)length); fflush(stderr); }
    return [[PipaMTLBuffer alloc] initWithDevice:self length:length bytes:NULL];
}
- (nullable id<MTLBuffer>)newBufferWithBytes:(const void *)pointer length:(NSUInteger)length options:(MTLResourceOptions)options {
    (void)options;
    static int c = 0; if (++c <= 4) { fprintf(stderr, "PipaMTLDevice: newBufferWithBytes(%lu)\n", (unsigned long)length); fflush(stderr); }
    return [[PipaMTLBuffer alloc] initWithDevice:self length:length bytes:pointer];
}
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor {
    id<MTLTexture> tex = [[PipaMTLTexture alloc] initWithDevice:self descriptor:descriptor];
    static int c = 0;
    if (++c <= 4) {
        fprintf(stderr, "PipaMTLDevice: newTextureWithDescriptor %lux%lu fmt=%lu -> %p\n",
                (unsigned long)(descriptor ? descriptor.width : 0),
                (unsigned long)(descriptor ? descriptor.height : 0),
                (unsigned long)(descriptor ? descriptor.pixelFormat : 0),
                (__bridge void *)tex);
        fflush(stderr);
    }
    return tex;
}
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor
                                          iosurface:(IOSurfaceRef)iosurface
                                              plane:(NSUInteger)plane {
    static int c = 0; if (++c <= 4) { fprintf(stderr, "PipaMTLDevice: newTextureWithIOSurface\n"); fflush(stderr); }
    return [[PipaMTLTexture alloc] initWithDevice:self descriptor:descriptor iosurface:iosurface plane:plane];
}
- (nullable id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)descriptor {
    static int c = 0; if (++c <= 2) { fprintf(stderr, "PipaMTLDevice: newSamplerState\n"); fflush(stderr); }
    return [[PipaMTLSamplerState alloc] initWithDevice:self descriptor:descriptor];
}
- (nullable id<MTLLibrary>)newLibraryWithData:(dispatch_data_t)data error:(NSError **)error {
    static int c = 0; if (++c <= 2) { fprintf(stderr, "PipaMTLDevice: newLibraryWithData\n"); fflush(stderr); }
    NSData *nsData = (NSData *)data;
    return [[PipaMTLLibrary alloc] initWithDevice:self data:nsData error:error];
}
- (nullable id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                                                                      error:(NSError **)error {
    static int c = 0; if (++c <= 2) { fprintf(stderr, "PipaMTLDevice: newRenderPipelineState\n"); fflush(stderr); }
    return [[PipaMTLRenderPipelineState alloc] initWithDevice:self descriptor:descriptor error:error];
}
- (nullable id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                                                                      error:(NSError **)error {
    static int c = 0; if (++c <= 2) { fprintf(stderr, "PipaMTLDevice: newComputePipelineState\n"); fflush(stderr); }
    if (![computeFunction isKindOfClass:[PipaMTLFunction class]]) return nil;
    return [[PipaMTLComputePipelineState alloc] initWithDevice:self function:(PipaMTLFunction *)computeFunction error:error];
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                           completionHandler:(MTLNewRenderPipelineStateCompletionHandler)completionHandler {
    if (!completionHandler) return;
    dispatch_async(_psoCompileQueue, ^{
        NSError *err = nil;
        id<MTLRenderPipelineState> pso = [self newRenderPipelineStateWithDescriptor:descriptor error:&err];
        completionHandler(pso, err);
    });
}
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                          completionHandler:(MTLNewComputePipelineStateCompletionHandler)completionHandler {
    if (!completionHandler) return;
    dispatch_async(_psoCompileQueue, ^{
        NSError *err = nil;
        id<MTLComputePipelineState> pso = [self newComputePipelineStateWithFunction:computeFunction error:&err];
        completionHandler(pso, err);
    });
}
- (nullable id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                                                                    options:(MTLPipelineOption)options
                                                                 reflection:(MTLAutoreleasedRenderPipelineReflection * _Nullable)reflection
                                                                      error:(NSError * _Nullable * _Nullable)error {
    (void)options;
    if (reflection) *reflection = nil;
    return [self newRenderPipelineStateWithDescriptor:descriptor error:error];
}
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                                     options:(MTLPipelineOption)options
                           completionHandler:(MTLNewRenderPipelineStateWithReflectionCompletionHandler)completionHandler {
    if (!completionHandler) return;
    dispatch_async(_psoCompileQueue, ^{
        NSError *err = nil;
        MTLAutoreleasedRenderPipelineReflection refl = nil;
        id<MTLRenderPipelineState> pso = [self newRenderPipelineStateWithDescriptor:descriptor
                                                                            options:options
                                                                         reflection:&refl
                                                                              error:&err];
        completionHandler(pso, refl, err);
    });
}
- (nullable id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                                                                    options:(MTLPipelineOption)options
                                                                 reflection:(MTLAutoreleasedComputePipelineReflection * _Nullable)reflection
                                                                      error:(NSError * _Nullable * _Nullable)error {
    (void)options;
    if (reflection) *reflection = nil;
    return [self newComputePipelineStateWithFunction:computeFunction error:error];
}
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                                    options:(MTLPipelineOption)options
                          completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)completionHandler {
    if (!completionHandler) return;
    dispatch_async(_psoCompileQueue, ^{
        NSError *err = nil;
        MTLAutoreleasedComputePipelineReflection refl = nil;
        id<MTLComputePipelineState> pso = [self newComputePipelineStateWithFunction:computeFunction
                                                                            options:options
                                                                         reflection:&refl
                                                                              error:&err];
        completionHandler(pso, refl, err);
    });
}
- (nullable id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)descriptor
                                                                      options:(MTLPipelineOption)options
                                                                   reflection:(MTLAutoreleasedComputePipelineReflection * _Nullable)reflection
                                                                        error:(NSError * _Nullable * _Nullable)error {
    if (!descriptor || !descriptor.computeFunction) return nil;
    return [self newComputePipelineStateWithFunction:descriptor.computeFunction
                                             options:options
                                          reflection:reflection
                                               error:error];
}
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)descriptor
                                      options:(MTLPipelineOption)options
                            completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)completionHandler {
    if (!completionHandler) return;
    dispatch_async(_psoCompileQueue, ^{
        NSError *err = nil;
        MTLAutoreleasedComputePipelineReflection refl = nil;
        id<MTLComputePipelineState> pso = [self newComputePipelineStateWithDescriptor:descriptor
                                                                              options:options
                                                                           reflection:&refl
                                                                                error:&err];
        completionHandler(pso, refl, err);
    });
}
- (void)newLibraryWithSource:(NSString *)source
                     options:(nullable MTLCompileOptions *)options
           completionHandler:(MTLNewLibraryCompletionHandler)completionHandler {
    if (!completionHandler) return;
    NSError *err = nil;
    id<MTLLibrary> lib = [self newLibraryWithSource:source options:options error:&err];
    completionHandler(lib, err);
}

// ============================================================================
// Standard MTLDevice / MTLDeviceSPI Surface Required by SkyLight & QuartzCore
// ============================================================================
- (uint64_t)registryID { return 0x06050002ULL; }
- (BOOL)isLowPower { return YES; }
- (BOOL)isHeadless { return NO; }
- (BOOL)isRemovable { return NO; }
- (BOOL)hasUnifiedMemory { return YES; }
- (BOOL)isDepth24Stencil8PixelFormatSupported { return YES; }
- (MTLReadWriteTextureTier)readWriteTextureSupport { return MTLReadWriteTextureTier2; }
- (MTLArgumentBuffersTier)argumentBuffersSupport { return MTLArgumentBuffersTier2; }
- (uint64_t)recommendedMaxWorkingSetSize { return 3ULL << 30; }
- (NSUInteger)maxBufferLength { return 512ULL << 20; }
- (MTLSize)maxThreadsPerThreadgroup { return MTLSizeMake(1024, 1024, 64); }
- (NSUInteger)maxThreadgroupMemoryLength { return 32768; }
- (NSUInteger)maxArgumentBufferSamplerCount { return 16; }
- (NSUInteger)currentAllocatedSize { return 0; }
- (NSUInteger)maxTransferRate { return 44000; }
- (BOOL)areProgrammableSamplePositionsSupported { return NO; }
- (BOOL)areBarycentricCoordsSupported { return NO; }
- (BOOL)areRasterOrderGroupsSupported { return NO; }
- (BOOL)supportsRaytracing { return NO; }
- (BOOL)supportsRaytracingFromRender { return NO; }
- (BOOL)supportsDynamicLibraries { return NO; }
- (BOOL)supportsRenderDynamicLibraries { return NO; }
- (BOOL)supportsFunctionPointers { return NO; }
- (BOOL)supportsFunctionPointersFromRender { return NO; }
- (BOOL)supportsPullModelInterpolation { return NO; }
- (BOOL)supportsShaderBarycentricCoordinates { return NO; }
- (BOOL)supports32BitFloatFiltering { return YES; }
- (BOOL)supports32BitMSAA { return YES; }
- (BOOL)supportsQueryTextureLOD { return YES; }
- (BOOL)supportsBCTextureCompression { return NO; }
- (BOOL)supportsPrimitiveMotionBlur { return NO; }
- (BOOL)isAnisoSampleFixSupported { return YES; }
- (BOOL)isLargeMRTSupported { return YES; }
- (BOOL)supportsVertexAmplificationCount:(NSUInteger)count { return count <= 1; }
- (BOOL)supportsTextureSampleCount:(NSUInteger)sampleCount {
    return sampleCount == 1 || sampleCount == 2 || sampleCount == 4;
}
- (BOOL)supportsFamily:(MTLGPUFamily)gpuFamily {
    switch (gpuFamily) {
    case MTLGPUFamilyCommon1:
    case MTLGPUFamilyCommon2:
    case MTLGPUFamilyCommon3:
    case MTLGPUFamilyApple1:
    case MTLGPUFamilyApple2:
    case MTLGPUFamilyApple3:
    case MTLGPUFamilyMac2:
        return YES;
    default:
        return NO;
    }
}
- (BOOL)supportsFeatureSet:(MTLFeatureSet)featureSet {
    (void)featureSet;
    return YES;
}
- (BOOL)supportsCounterSampling:(MTLCounterSamplingPoint)samplingPoint {
    (void)samplingPoint;
    return NO;
}
- (NSUInteger)minimumLinearTextureAlignmentForPixelFormat:(MTLPixelFormat)format {
    (void)format;
    return 64;
}
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(MTLPixelFormat)format {
    (void)format;
    return 64;
}
- (nullable id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)maxCommandBufferCount {
    (void)maxCommandBufferCount;
    return [self newCommandQueue];
}
- (nullable id<MTLCommandQueue>)newCommandQueueWithDescriptor:(id)descriptor {
    (void)descriptor;
    return [self newCommandQueue];
}
- (nullable id<MTLBuffer>)newBufferWithBytesNoCopy:(void *)pointer
                                            length:(NSUInteger)length
                                           options:(MTLResourceOptions)options
                                       deallocator:(void (^)(void *pointer, NSUInteger length))deallocator {
    (void)options;
    PipaMTLBuffer *buf = [[PipaMTLBuffer alloc] initWithDevice:self length:length bytes:pointer];
    if (buf && deallocator) {
        deallocator(pointer, length);
    }
    return buf;
}
- (nullable id<MTLLibrary>)newDefaultLibrary {
    fprintf(stderr, "PipaMTLDevice: newDefaultLibrary -> nil\n"); fflush(stderr);
    return nil;
}
- (nullable id<MTLLibrary>)newDefaultLibraryWithBundle:(NSBundle *)bundle error:(NSError **)error {
    NSURL *url = bundle ? [bundle URLForResource:@"default" withExtension:@"metallib"] : nil;
    fprintf(stderr, "PipaMTLDevice: newDefaultLibraryWithBundle -> %s\n",
            url ? url.path.UTF8String : "<nil>");
    fflush(stderr);
    return url ? [self newLibraryWithURL:url error:error] : nil;
}
- (nullable id<MTLLibrary>)newLibraryWithURL:(NSURL *)url error:(NSError **)error {
    NSData *raw = url ? [NSData dataWithContentsOfURL:url options:0 error:error] : nil;
    NSData *data = pipa_unwrap_fat_metallib(raw);
    id<MTLLibrary> lib = data ? [[PipaMTLLibrary alloc] initWithDevice:self data:data error:error] : nil;
    fprintf(stderr, "PipaMTLDevice: newLibraryWithURL(%s) raw=%lu slice=%lu lib=%p\n",
            url ? url.path.UTF8String : "<nil>",
            (unsigned long)(raw ? raw.length : 0),
            (unsigned long)(data ? data.length : 0),
            (__bridge void *)lib);
    fflush(stderr);
    return lib;
}
- (nullable id<MTLLibrary>)newLibraryWithFile:(NSString *)filepath error:(NSError **)error {
    if (!filepath) return nil;
    return [self newLibraryWithURL:[NSURL fileURLWithPath:filepath] error:error];
}
- (nullable id<MTLLibrary>)newLibraryWithSource:(NSString *)source options:(id)options error:(NSError **)error {
    fprintf(stderr, "PipaMTLDevice: newLibraryWithSource -> nil\n"); fflush(stderr);
    (void)source; (void)options; if (error) *error = nil; return nil;
}
- (nullable id)newDepthStencilStateWithDescriptor:(id)descriptor {
    (void)descriptor;
    static int c = 0;
    if (++c <= 2) { fprintf(stderr, "PipaMTLDevice: newDepthStencilState -> OK\n"); fflush(stderr); }
    return [[PipaMTLDepthStencilState alloc] initWithDevice:self];
}
- (nullable id<MTLHeap>)newHeapWithDescriptor:(MTLHeapDescriptor *)descriptor {
    return [[PipaMTLHeap alloc] initWithDevice:self descriptor:descriptor];
}
- (nullable id<MTLEvent>)newEvent {
    return [[PipaMTLEvent alloc] initWithDevice:self];
}
- (nullable id<MTLSharedEvent>)newSharedEvent {
    return [[PipaMTLSharedEvent alloc] initWithDevice:self];
}
- (nullable id<MTLSharedEvent>)newSharedEventWithHandle:(MTLSharedEventHandle *)sharedEventHandle {
    (void)sharedEventHandle;
    return [[PipaMTLSharedEvent alloc] initWithDevice:self];
}
- (nullable id<MTLFence>)newFence {
    return [[PipaMTLFence alloc] initWithDevice:self];
}
- (nullable id<MTLBinaryArchive>)newBinaryArchiveWithDescriptor:(MTLBinaryArchiveDescriptor *)descriptor error:(NSError **)error {
    if (error) *error = nil;
    return [[PipaMTLBinaryArchive alloc] initWithDevice:self descriptor:descriptor];
}
- (nullable id)newResidencySetWithDescriptor:(id)descriptor error:(NSError **)error {
    if (error) *error = nil;
    return [[PipaMTLResidencySet alloc] initWithDevice:self descriptor:descriptor];
}
- (nullable id<MTLArgumentEncoder>)newArgumentEncoderWithArguments:(NSArray<MTLArgumentDescriptor *> *)arguments {
    return [[PipaMTLArgumentEncoder alloc] initWithDevice:self arguments:arguments];
}
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
    (void)options;
    MTLSizeAndAlign sa = { .size = (length + 63u) & ~(NSUInteger)63u, .align = 64 };
    return sa;
}
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)desc {
    NSUInteger sz = (desc ? desc.width * desc.height * 4u : 4096u);
    MTLSizeAndAlign sa = { .size = (sz + 4095u) & ~(NSUInteger)4095u, .align = 4096 };
    return sa;
}
- (void)sampleTimestamps:(MTLTimestamp *)cpuTimestamp gpuTimestamp:(MTLTimestamp *)gpuTimestamp {
    if (cpuTimestamp) *cpuTimestamp = 0;
    if (gpuTimestamp) *gpuTimestamp = 0;
}
- (NSString *)productName { return @"Qualcomm Adreno 650"; }
- (NSString *)familyName { return @"Adreno 6xx"; }
- (NSString *)vendorName { return @"Qualcomm"; }

// Darwin 26/27 MTLLoader asserts non-nil from -targetDeviceArchitecture (see hakios ArcturusEngineCA.m).
// Returning cpuType=0 ensures every precompiled slice misses and pipelines compile from AIR.
- (id)targetDeviceArchitecture {
    if (!_targetArch) {
        Class archCls = NSClassFromString(@"MTLTargetDeviceArchitecture");
        id a = archCls ? [[archCls alloc] init] : nil;
        if (a) {
            SEL setCpu = sel_getUid("setCpuType:");
            SEL setSub = sel_getUid("setSubType:");
            SEL setVer = sel_getUid("setDriverVersion:");
            if ([a respondsToSelector:setCpu]) ((void (*)(id, SEL, uint32_t))objc_msgSend)(a, setCpu, 0);
            if ([a respondsToSelector:setSub]) ((void (*)(id, SEL, uint32_t))objc_msgSend)(a, setSub, 0);
            if ([a respondsToSelector:setVer]) ((void (*)(id, SEL, uint64_t))objc_msgSend)(a, setVer, 0);
        }
        _targetArch = a;
        fprintf(stderr, "PipaMTLDevice: targetDeviceArchitecture -> %p\n", (__bridge void *)a);
        fflush(stderr);
    }
    return _targetArch;
}

// IOGPUMetalDevice ABI methods expected by Metal.framework / SkyLight on macOS 27.3
// (matched verbatim against UniXNU's drivers/AdrenoMetal/IOGPUMetalDeviceShim.h).
- (io_service_t)acceleratorPort { return _acceleratorPort; }
- (id)_deviceWrapper { return _deviceWrapper ? _deviceWrapper : self; }
- (void)_setDeviceWrapper:(id)wrapper { _deviceWrapper = wrapper; }
- (void)_setAcceleratorService:(id)svc { _acceleratorService = svc; }
- (id)deviceWrapper { return _deviceWrapper ? _deviceWrapper : self; }
- (void)setDeviceWrapper:(id)wrapper { _deviceWrapper = wrapper; }
- (void)setAcceleratorService:(id)svc { _acceleratorService = svc; }
- (BOOL)isBuiltIn { return YES; }
- (BOOL)supportPriorityBand { return NO; }
- (BOOL)isSlotted { return NO; }
- (BOOL)supportsResourceDetachBacking { return NO; }
- (BOOL)supportsVertexAmplification { return NO; }
- (NSUInteger)gpuCoreCount { return 8; }
- (uint64_t)workingSetSize { return 3ULL << 30; }
- (NSUInteger)amplificationCount:(NSUInteger)count { (void)count; return 1; }
- (NSUInteger)commandBufferArgumentsSize { return 48; }
- (NSUInteger)cmdBufArgsSize { return 48; }
- (unsigned long)getGPUPriority { return _gpuPriority; }
- (void)setGPUPriority:(unsigned long)prio { _gpuPriority = prio; }
- (unsigned long)getBackgroundGPUPriority { return _bgGpuPriority; }
- (void)setBothGPUPriorities:(unsigned long)prio backgroundPriority:(unsigned long)bg {
    _gpuPriority = prio;
    _bgGpuPriority = bg;
}
- (void)setGPUPriorityOffset:(unsigned long)prio backgroundOffset:(unsigned long)bg {
    (void)prio; (void)bg;
}
- (uint64_t)bitCodeHash { return 0x06050002ULL; }
- (NSDictionary *)userDictionary { return @{}; }
- (uint64_t)peerGroupID { return 0; }
- (uint32_t)peerIndex { return 0; }
- (uint32_t)peerCount { return 1; }
- (NSInteger)location { return 0; }
- (NSUInteger)locationNumber { return 0; }
- (uint64_t)dedicatedMemorySize { return 0; }
- (uint64_t)sharedMemorySize { return 3ULL << 30; }
- (uint32_t)hwResourcePoolCount { return 0; }
- (uint64_t)featureProfile { return 0; }
- (void)kickCleanupQueue {}
- (void)updateGPUSelectionProperties {}
- (void)updateResourcePoolPurgeability {}
- (void)periodicUpdateResourcePoolPurgeability {}
- (void)cancelPeriodicUpdateResourcePoolPurgeability {}
- (BOOL)supportsBackgroundAppRole { return NO; }
- (BOOL)supportsRasterizationRateMapWithLayerCount:(NSUInteger)layerCount { (void)layerCount; return NO; }

// Log & safely absorb unknown optional MTLDeviceSPI / IOGPUMetalDevice queries from SkyLight/QuartzCore.
- (NSMethodSignature *)methodSignatureForSelector:(SEL)aSelector {
    NSMethodSignature *sig = [super methodSignatureForSelector:aSelector];
    if (sig) return sig;
    return pipa_stub_sig(self, aSelector);
}

- (void)forwardInvocation:(NSInvocation *)invocation {
    uint64_t zero = 0;
    if (invocation.methodSignature.methodReturnLength >= sizeof(zero)) {
        [invocation setReturnValue:&zero];
    }
}

// macOS 27.3 MTL4* protocol entrypoints (single-CP-thread Adreno 650 compatible)
- (nullable id)newMTL4CommandQueue {
    fprintf(stderr, "PipaMTLDevice: newMTL4CommandQueue\n"); fflush(stderr);
    return [self newCommandQueue];
}
- (nullable id)newMTL4ArchiveWithURL:(NSURL *)url error:(NSError **)error {
    (void)url; if (error) *error = nil; return nil;
}
- (nullable id)newTensorWithDescriptor:(id)descriptor error:(NSError **)error {
    (void)descriptor; if (error) *error = nil; return nil;
}
- (nullable id)newTextureViewPoolWithDescriptor:(id)descriptor error:(NSError **)error {
    (void)descriptor; if (error) *error = nil; return nil;
}

@end
