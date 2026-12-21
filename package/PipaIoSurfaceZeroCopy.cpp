// SPDX-License-Identifier: BSD-2-Clause-Patent
// XNU Kernel IOSurface zero-copy resolver for Xiaomi Pad 6 (`pipa`, SM8250) Direct Metal.
// Exports `pipa_iosurface_lookup_by_id()` consumed via weak_import by `PipaHakiosMetalBridge.cpp`
// (selector 0x7e) so IOSurface textures resolve directly without falling back to userptr 0x7d.
// Strictly obeys SM8250 Safety Rule: explicit `flush_dcache64` + `dsb sy` gated by surface seed,
// never enabling broken SM8250 hardware IO-coherency.
#ifdef KERNEL

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include "PipaIoSurfaceTable.h"

extern "C" void flush_dcache64(addr64_t addr, unsigned count, int phys);

namespace {

IOLock *gIoSurfaceLock = nullptr;
pipa_iosurface_table_t gIoSurfaceTable;
bool gIoSurfaceInitDone = false;

void ensureInit() {
    if (gIoSurfaceInitDone) return;
    gIoSurfaceLock = IOLockAlloc();
    pipa_iosurface_table_init(&gIoSurfaceTable);
    gIoSurfaceInitDone = true;
}

} // namespace

extern "C" int pipa_iosurface_register_kernel(uint32_t surface_id,
                                              IOMemoryDescriptor *md,
                                              uint32_t width,
                                              uint32_t height,
                                              uint32_t pitch,
                                              uint32_t fourcc,
                                              uint32_t seed) {
    if (!md || surface_id == 0u || surface_id == 0xffffffffu) return -22;
    ensureInit();
    IOByteCount segLen = 0;
    addr64_t phys = md->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
    if (phys == 0) return -14;
    uint64_t totalSize = static_cast<uint64_t>(md->getLength());
    uint8_t isContig = (segLen >= totalSize) ? 1u : 0u;

    IOLockLock(gIoSurfaceLock);
    int rc = pipa_iosurface_table_register(&gIoSurfaceTable,
                                           surface_id,
                                           static_cast<uint64_t>(phys),
                                           totalSize,
                                           width,
                                           height,
                                           pitch,
                                           fourcc,
                                           seed,
                                           isContig,
                                           md);
    IOLockUnlock(gIoSurfaceLock);
    return rc;
}

extern "C" int pipa_iosurface_unregister_kernel(uint32_t surface_id) {
    if (!gIoSurfaceInitDone) return -2;
    IOLockLock(gIoSurfaceLock);
    int rc = pipa_iosurface_table_unregister(&gIoSurfaceTable, surface_id);
    IOLockUnlock(gIoSurfaceLock);
    return rc;
}

// Weak-imported by `package/PipaHakiosMetalBridge.cpp` for selector 0x7e (HMB_SEL_IOSURFACE_IMPORT).
extern "C" int pipa_iosurface_lookup_by_id(uint32_t surface_id,
                                           uint64_t *phys_out,
                                           uint64_t *size_out,
                                           uint32_t *width_out,
                                           uint32_t *height_out,
                                           uint32_t *pitch_out,
                                           uint32_t *fourcc_out,
                                           void **backing_out) {
    if (!phys_out || !size_out || !width_out || !height_out || !pitch_out || !fourcc_out || !backing_out) {
        return -22;
    }
    ensureInit();
    pipa_iosurface_entry_t e{};
    IOLockLock(gIoSurfaceLock);
    int rc = pipa_iosurface_table_lookup(&gIoSurfaceTable, surface_id, &e);
    IOLockUnlock(gIoSurfaceLock);
    if (rc != 0) return rc;

    *phys_out = e.phys_addr;
    *size_out = e.size;
    *width_out = e.width;
    *height_out = e.height;
    *pitch_out = e.pitch;
    *fourcc_out = e.fourcc;
    *backing_out = e.backing;
    return 0;
}

extern "C" void pipa_iosurface_flush_if_dirty(uint32_t surface_id, uint32_t current_seed) {
    if (!gIoSurfaceInitDone) return;
    pipa_iosurface_entry_t e{};
    IOLockLock(gIoSurfaceLock);
    int needs = pipa_iosurface_needs_cache_clean(&gIoSurfaceTable, surface_id, current_seed);
    int found = needs ? pipa_iosurface_table_lookup(&gIoSurfaceTable, surface_id, &e) : -2;
    IOLockUnlock(gIoSurfaceLock);
    if (!needs || found != 0) return;

    auto *md = static_cast<IOMemoryDescriptor *>(e.backing);
    if (md) {
        for (uint64_t off = 0; off < e.size;) {
            IOByteCount segLen = 0;
            addr64_t pa = md->getPhysicalSegment(static_cast<IOByteCount>(off), &segLen, kIOMemoryMapperNone);
            if (pa == 0 || segLen == 0) break;
            uint64_t chunk = (segLen < e.size - off) ? static_cast<uint64_t>(segLen) : (e.size - off);
            flush_dcache64(pa, static_cast<unsigned>(chunk), 1);
            off += chunk;
        }
    } else if (e.phys_addr != 0 && e.size != 0) {
        flush_dcache64(static_cast<addr64_t>(e.phys_addr), static_cast<unsigned>(e.size), 1);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    IOLockLock(gIoSurfaceLock);
    pipa_iosurface_mark_cleaned(&gIoSurfaceTable, surface_id, current_seed);
    IOLockUnlock(gIoSurfaceLock);
}

#endif // KERNEL
