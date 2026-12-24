// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C11/C++17 kernel user-client bridge ABI and state machine for Direct Adreno 650 Metal
// (`PipaHakiosMetal`) on Xiaomi Pad 6 (pipa, SM8250).
//
// Attribution:
//   - Wire selector conventions (msm DRM 0x09/0x40..0x4b, IOSurface 0x7e, userptr 0x7d / 0x7b,
//     scanout 0x7f) informed by HakiOS `drivers/iokit/BoardGPU.cpp` (APSL-2.0) and
//     `components/metal/plugin/include/hakios-metal/gpu.hpp` (MIT); implemented cleanly from
//     scratch for UniXNU-pipa.
//   - Adreno 650 hardware parameters verified against Mesa `freedreno_devices.py` (MIT),
//     `package/GpuProbe.cpp` L1031-1038, `package/A650Gmu.h`, and `package/GpuPowerBoard.h`.
//
// Opt-in gating:
//   - `pipa-metal=turnip` (default) keeps Mesa Turnip / AdrenoMetal active.
//   - `pipa-metal=hakios` enables the PipaHakiosMetalBridge IOUserClient service.
#ifndef PIPA_HAKIOS_METAL_BRIDGE_BOARD_H
#define PIPA_HAKIOS_METAL_BRIDGE_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Dedicated GPU VA carveout disjoint from NativeAdreno's [0x04000000, 0x78000000) aperture,
// inside the 31-bit (2 GiB) GPU SMMU CB0 aperture [0x00000000, 0x80000000).
#define HAKIOS_GPU_VA_BASE  0x78000000ULL
#define HAKIOS_GPU_VA_SIZE  0x08000000ULL  // 128 MiB ([0x78000000, 0x80000000))

// ============================================================================
// 1. Backend Selection (`pipa-metal=turnip` default; `pipa-metal=hakios` opt-in)
// ============================================================================
enum hmb_metal_backend {
    HMB_BACKEND_TURNIP = 0,  // default until real-hardware testing completes
    HMB_BACKEND_HAKIOS = 1,  // opt-in via `pipa-metal=hakios`
};

static inline int hmb_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static inline enum hmb_metal_backend hmb_resolve_backend(const char *boot_arg_val) {
    if (hmb_streq(boot_arg_val, "hakios")) return HMB_BACKEND_HAKIOS;
    return HMB_BACKEND_TURNIP;
}

// ============================================================================
// 2. Adreno 650 Verified Parameters & Bridge Limits
// ============================================================================
#define HMB_A650_CHIP_ID                0x06050002u  // DTS qcom,chipid & A650Gmu.h:21
#define HMB_A650_GPU_ID                 650u         // Mesa freedreno_devices.py:520
#define HMB_A650_GMEM_SIZE              0x00120000u  // 1152 KiB (freedreno_devices.py:524)
#define HMB_A650_GMEM_BASE              0x00000000ULL
#define HMB_A650_MAX_FREQ_HZ            670000000u   // A650Gmu.h:80,88
#define HMB_A650_HIGHEST_BANK_BIT       16u          // freedreno_devices.py:534 & GpuProbe.cpp:1038
#define HMB_A650_UBWC_SWIZZLE           6u           // GpuProbe.cpp:1038 (L2+L3)
#define HMB_A650_MACROTILE_MODE         1u           // GpuProbe.cpp:1038 (8-channel)
#define HMB_A650_VA_START               HAKIOS_GPU_VA_BASE
#define HMB_A650_VA_SIZE                HAKIOS_GPU_VA_SIZE

#define HMB_PAGE_SIZE                   4096ULL
#define HMB_MAX_BO_BYTES                (256ULL << 20)  // 256 MiB per BO
#define HMB_MAX_BOS                     256u            // per-client table slots
#define HMB_MAX_QUEUES                  16u
#define HMB_MAX_SUBMIT_BOS              128u
#define HMB_MAX_SUBMIT_CMDS             128u
#define HMB_MAX_IB_WORDS                0x000fffffu     // 20-bit CP_INDIRECT_BUFFER IB_SIZE

// ============================================================================
// 3. IOUserClient Selectors & Wire ABI Structures
// ============================================================================
enum hmb_selector {
    HMB_SEL_GEM_CLOSE           = 0x09u,  // DRM_IOCTL_GEM_CLOSE
    HMB_SEL_GET_PARAM           = 0x40u,  // DRM_MSM_GET_PARAM
    HMB_SEL_SET_PARAM           = 0x41u,  // DRM_MSM_SET_PARAM
    HMB_SEL_GEM_NEW             = 0x42u,  // DRM_MSM_GEM_NEW
    HMB_SEL_GEM_INFO            = 0x43u,  // DRM_MSM_GEM_INFO
    HMB_SEL_GEM_CPU_PREP        = 0x44u,  // DRM_MSM_GEM_CPU_PREP
    HMB_SEL_GEM_CPU_FINI        = 0x45u,  // DRM_MSM_GEM_CPU_FINI
    HMB_SEL_GEM_SUBMIT          = 0x46u,  // DRM_MSM_GEM_SUBMIT
    HMB_SEL_WAIT_FENCE          = 0x47u,  // DRM_MSM_WAIT_FENCE
    HMB_SEL_GEM_MADVISE         = 0x48u,  // DRM_MSM_GEM_MADVISE
    HMB_SEL_SUBMITQUEUE_NEW     = 0x4au,  // DRM_MSM_SUBMITQUEUE_NEW
    HMB_SEL_SUBMITQUEUE_CLOSE   = 0x4bu,  // DRM_MSM_SUBMITQUEUE_CLOSE
    HMB_SEL_SHADER_CACHE_V3     = 0x79u,  // Format-v3 disk shader cache header validator
    HMB_SEL_GMEM_PLAN           = 0x7au,  // Arcturus Adreno 650 GMEM tile planner
    HMB_SEL_USERPTR_COMPAT      = 0x7bu,  // BoardGPU.cpp kHakiosUserMemory compat alias -> userptr import
    HMB_SEL_USERPTR_IMPORT      = 0x7du,  // PipaHakiosMetal userptr import (pins caller pages as GPU BO)
    HMB_SEL_IOSURFACE_IMPORT    = 0x7eu,  // IOSurface import by ID (supports HMB_SURFACE_DESCRIBE)
    HMB_SEL_PRESENT_SCANOUT     = 0x7fu,  // Zero-copy PipaDisplay scanout hook (pipa_display_present_phys)
};

enum hmb_msm_param_id {
    HMB_PARAM_GPU_ID            = 1u,
    HMB_PARAM_GMEM_SIZE         = 2u,
    HMB_PARAM_CHIP_ID           = 3u,
    HMB_PARAM_MAX_FREQ          = 4u,
    HMB_PARAM_TIMESTAMP         = 5u,
    HMB_PARAM_GMEM_BASE         = 6u,
    HMB_PARAM_PRIORITIES        = 7u,
    HMB_PARAM_PP_PGTABLE        = 8u,
    HMB_PARAM_FAULTS            = 9u,
    HMB_PARAM_SUSPENDS          = 10u,
    HMB_PARAM_HIGHEST_BANK_BIT  = 0x10u,
    HMB_PARAM_RAYTRACING        = 0x11u,
    HMB_PARAM_UBWC_SWIZZLE      = 0x12u,
    HMB_PARAM_MACROTILE_MODE    = 0x13u,
};

#define HMB_INFO_GET_OFFSET             0u
#define HMB_INFO_GET_IOVA               1u
#define HMB_INFO_GET_FLAGS              5u

#define HMB_BO_GPU_READONLY             0x00000002u
#define HMB_BO_WC                       0x00020000u
#define HMB_BO_FLAG_IOSURFACE           0x10000000u
#define HMB_BO_FLAG_USERPTR             0x20000000u
#define HMB_BO_FLAG_CACHED              0x40000000u

#define HMB_PREP_NOSYNC                 0x04u
#define HMB_SUBMIT_CMD_BUF              1u
#define HMB_SUBMIT_BO_READ              0x0001u
#define HMB_SUBMIT_BO_WRITE             0x0002u
#define HMB_SURFACE_DESCRIBE            0xffffffffu

typedef struct hmb_timespec {
    int64_t seconds;
    int64_t nanoseconds;
} hmb_timespec_t;

typedef struct hmb_param_req {
    uint32_t pipe;
    uint32_t param;
    uint64_t value;
    uint32_t len;
    uint32_t pad;
} hmb_param_req_t;

typedef struct hmb_gem_new_req {
    uint64_t size;
    uint32_t flags;
    uint32_t handle;
} hmb_gem_new_req_t;

typedef struct hmb_gem_info_req {
    uint32_t handle;
    uint32_t info;
    uint64_t value;
    uint32_t len;
    uint32_t pad;
} hmb_gem_info_req_t;

typedef struct hmb_gem_cpu_prep_req {
    uint32_t handle;
    uint32_t op;
    hmb_timespec_t timeout;
} hmb_gem_cpu_prep_req_t;

typedef struct hmb_submit_bo {
    uint32_t flags;
    uint32_t handle;
    uint64_t presumed;
} hmb_submit_bo_t;

typedef struct hmb_submit_cmd {
    uint32_t type;
    uint32_t submit_idx;
    uint32_t submit_offset;
    uint32_t size;
    uint32_t pad;
    uint32_t nr_relocs;
    uint64_t relocs;
} hmb_submit_cmd_t;

typedef struct hmb_gem_submit_req {
    uint32_t flags;
    uint32_t fence;
    uint32_t nr_bos;
    uint32_t nr_cmds;
    uint64_t bos;
    uint64_t cmds;
    int32_t  fence_fd;
    uint32_t queueid;
    uint64_t in_syncobjs;
    uint64_t out_syncobjs;
    uint32_t nr_in_syncobjs;
    uint32_t nr_out_syncobjs;
    uint32_t syncobj_stride;
    uint32_t pad;
} hmb_gem_submit_req_t;

typedef struct hmb_wait_fence_req {
    uint32_t fence;
    uint32_t flags;
    hmb_timespec_t timeout;
    uint32_t queueid;
    uint32_t pad;
} hmb_wait_fence_req_t;

typedef struct hmb_submitqueue_req {
    uint32_t flags;
    uint32_t prio;
    uint32_t id;
} hmb_submitqueue_req_t;

typedef struct hmb_gem_close_req {
    uint32_t handle;
    uint32_t pad;
} hmb_gem_close_req_t;

// Selector 0x7e: IOSurface import (40 bytes, matches hakios_surface in BoardGPU.cpp & gpu.hpp)
typedef struct hmb_surface_req {
    uint32_t surface;       // in: IOSurface ID
    uint32_t handle;        // in: HMB_SURFACE_DESCRIBE (0xffffffff) or 0; out: BO handle
    uint64_t size;          // out: page-aligned bytes
    uint32_t offset;        // out: byte offset to first pixel
    uint32_t row_bytes;     // out: row stride (64-byte aligned)
    uint32_t width;         // out: pixels
    uint32_t height;        // out: pixels
    uint32_t pixel_format;  // out: FourCC ('BGRA', 'RGBA', etc.)
    uint32_t planes;        // out: plane count
} hmb_surface_req_t;

// Selector 0x7d (and 0x7b compat): userptr import (24 bytes, matches hakios_user_memory)
typedef struct hmb_userptr_req {
    uint64_t address;       // in: 4 KiB-aligned caller VA
    uint64_t size;          // in: 4 KiB-multiple bytes (<= 256 MiB)
    uint32_t handle;        // out: BO handle
    uint32_t flags;         // in: HMB_BO_GPU_READONLY or 0
} hmb_userptr_req_t;

// Selector 0x7f: Zero-copy PipaDisplay scanout present (32 bytes)
typedef struct hmb_present_req {
    uint32_t handle;        // in: imported IOSurface/BO handle (0 = use explicit fb_pa)
    uint32_t width;         // in: pixels (0 = inherit from imported IOSurface)
    uint32_t height;        // in: pixels (0 = inherit from imported IOSurface)
    uint32_t stride;        // in: row bytes (0 = inherit from imported IOSurface)
    uint64_t fb_pa;         // in/out: < 4 GiB physical address or 32-bit SMMU IOVA
    uint32_t flags;         // in: reserved (0)
    int32_t  status;        // out: 0 or negative errno from pipa_display_present_phys()
} hmb_present_req_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(hmb_param_req_t) == 24, "hmb_param_req_t size");
_Static_assert(sizeof(hmb_gem_new_req_t) == 16, "hmb_gem_new_req_t size");
_Static_assert(sizeof(hmb_gem_info_req_t) == 24, "hmb_gem_info_req_t size");
_Static_assert(sizeof(hmb_submit_bo_t) == 16, "hmb_submit_bo_t size");
_Static_assert(sizeof(hmb_submit_cmd_t) == 32, "hmb_submit_cmd_t size");
_Static_assert(sizeof(hmb_gem_submit_req_t) == 72, "hmb_gem_submit_req_t size");
_Static_assert(sizeof(hmb_wait_fence_req_t) == 32, "hmb_wait_fence_req_t size");
_Static_assert(sizeof(hmb_surface_req_t) == 40, "hmb_surface_req_t size");
_Static_assert(sizeof(hmb_userptr_req_t) == 24, "hmb_userptr_req_t size");
_Static_assert(sizeof(hmb_present_req_t) == 32, "hmb_present_req_t size");
#endif

// ============================================================================
// 4. Platform Callbacks & Host-Testable Client State Machine
// ============================================================================
typedef struct hmb_surface_desc {
    uint64_t size;
    uint64_t phys_addr;     // physical address or 32-bit SMMU scanout IOVA (0 if > 4 GiB / unpinned)
    uint32_t offset;
    uint32_t row_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint32_t planes;
    void    *backing_token; // opaque kernel IOMemoryDescriptor / IOSurface handle
} hmb_surface_desc_t;

typedef struct hmb_ops {
    void *ctx;
    int      (*alloc_bo)(void *ctx, uint64_t size, uint32_t flags, uint64_t *phys_out, void **backing_out);
    int      (*lookup_iosurface)(void *ctx, uint32_t surface_id, hmb_surface_desc_t *desc_out);
    int      (*pin_userptr)(void *ctx, uint64_t user_addr, uint64_t size, uint32_t flags,
                            uint64_t *phys_out, void **backing_out);
    void     (*release_bo)(void *ctx, void *backing, uint32_t flags);
    void     (*flush_cache)(void *ctx, void *backing, uint64_t phys_addr, uint64_t size);
    int      (*submit_ibs)(void *ctx, const uint64_t *iova_list, const uint32_t *word_counts,
                           uint32_t cmd_count, uint32_t *fence_out);
    int      (*wait_fence)(void *ctx, uint32_t fence, uint64_t timeout_ns);
    uint64_t (*read_timestamp)(void *ctx);
    uint64_t (*read_faults)(void *ctx);
    int      (*copy_from_user)(void *ctx, uint64_t user_ptr, void *dst, size_t len);
    // Optional zero-copy display hook (weak-imported `pipa_display_present_phys()` in kernel)
    int      (*present_phys)(void *ctx, uint64_t fb_pa, uint32_t width, uint32_t height, uint32_t stride);
} hmb_ops_t;

// ============================================================================
// 4b. Unified Format-v3 Disk Shader Cache (`0x79`), GMEM Tile Planner (`0x7a`),
//     Multi-Client Priority VA Quota (1.5 GiB A650 Aperture), & Safe BO Retire
// ============================================================================
#define HMB_SHADER_CACHE_V3_MAGIC   0x43334D50u  // 'PM3C'
#define HMB_SHADER_CACHE_V3_VERSION 3u
#define HMB_A650_GMEM_BYTES         (1152u * 1024u)
#define HMB_A650_TILE_ALIGN_W       96u
#define HMB_A650_TILE_ALIGN_H       16u

typedef struct hmb_shader_cache_v3_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t gpu_id;
    uint32_t payload_bytes;
    uint64_t pipeline_hash;
    uint32_t flags;
    uint32_t payload_checksum;  // Exact match with a650_scache_payload_checksum()
    uint32_t header_checksum;   // Exact match with a650_scache_header_checksum()
    uint32_t reserved;
} hmb_shader_cache_v3_hdr_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(hmb_shader_cache_v3_hdr_t) == 40u, "hmb_shader_cache_v3_hdr_t must be 40 bytes");
#endif

typedef struct hmb_a650_gmem_plan {
    uint32_t tile_w;
    uint32_t tile_h;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t gmem_bytes_used;
} hmb_a650_gmem_plan_t;

static inline uint64_t hmb_shader_hash64(const uint8_t *data, size_t len) {
    uint64_t h = 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

static inline uint32_t hmb_shader_payload_checksum(const uint8_t *payload, size_t len) {
    uint32_t c = 0x811C9DC5u;
    for (size_t i = 0; i < len; ++i) {
        c = ((c << 5) | (c >> 27)) ^ (uint32_t)payload[i];
        c *= 0x01000193u;
    }
    return c;
}

static inline uint32_t hmb_shader_hdr_checksum(const hmb_shader_cache_v3_hdr_t *hdr) {
    uint32_t c = hdr->magic ^ (hdr->version * 0x9E3779B1u) ^ hdr->gpu_id ^ hdr->payload_bytes;
    c ^= (uint32_t)(hdr->pipeline_hash & 0xFFFFFFFFu) ^ (uint32_t)(hdr->pipeline_hash >> 32);
    c ^= hdr->flags ^ (hdr->payload_checksum * 0x85EBCA6Bu);
    return c;
}

static inline int hmb_shader_cache_v3_validate(const hmb_shader_cache_v3_hdr_t *hdr) {
    if (!hdr) return -1;
    if (hdr->magic != HMB_SHADER_CACHE_V3_MAGIC || hdr->version != HMB_SHADER_CACHE_V3_VERSION) return -2;
    if (hdr->gpu_id != HMB_A650_CHIP_ID || hdr->payload_bytes == 0u) return -3;
    if (hdr->header_checksum != hmb_shader_hdr_checksum(hdr)) return -4;
    return 0;
}

static inline int hmb_shader_cache_v3_validate_full(const hmb_shader_cache_v3_hdr_t *hdr,
                                                    const uint8_t *payload, size_t payload_len) {
    int rc = hmb_shader_cache_v3_validate(hdr);
    if (rc != 0) return rc;
    if (payload) {
        if (payload_len < hdr->payload_bytes) return -5;
        if (hmb_shader_payload_checksum(payload, hdr->payload_bytes) != hdr->payload_checksum) return -6;
    }
    return 0;
}

// Plan Arcturus-aligned Adreno 650 GMEM tiles (96x16 alignment, <= 1152 KiB GMEM).
static inline int hmb_a650_plan_gmem_tiles(uint32_t fb_w, uint32_t fb_h, uint32_t cpp,
                                           hmb_a650_gmem_plan_t *out) {
    if (!out || fb_w == 0u || fb_h == 0u || cpp == 0u || cpp > 16u) return -1;
    uint32_t tw = HMB_A650_TILE_ALIGN_W * 4u;  // 384 px wide
    uint32_t th = HMB_A650_TILE_ALIGN_H * 16u; // 256 px high
    while ((uint64_t)tw * th * cpp > HMB_A650_GMEM_BYTES && th > HMB_A650_TILE_ALIGN_H) {
        th -= HMB_A650_TILE_ALIGN_H;
    }
    while ((uint64_t)tw * th * cpp > HMB_A650_GMEM_BYTES && tw > HMB_A650_TILE_ALIGN_W) {
        tw -= HMB_A650_TILE_ALIGN_W;
    }
    if ((uint64_t)tw * th * cpp > HMB_A650_GMEM_BYTES) return -2;
    out->tile_w = tw;
    out->tile_h = th;
    out->tiles_x = (fb_w + tw - 1u) / tw;
    out->tiles_y = (fb_h + th - 1u) / th;
    out->gmem_bytes_used = tw * th * cpp;
    return 0;
}

// Multi-Client Priority VA Quota Manager (disjoint 128 MiB carveout inside CB0 2 GiB aperture):
#define HMB_VA_APERTURE_BASE        HAKIOS_GPU_VA_BASE
#define HMB_VA_APERTURE_SIZE        HAKIOS_GPU_VA_SIZE
#define HMB_VA_QUOTA_WINDOWSERVER   (64ULL * 1024ULL * 1024ULL)
#define HMB_VA_QUOTA_FOREGROUND     (32ULL * 1024ULL * 1024ULL)
#define HMB_VA_QUOTA_BACKGROUND     (8ULL * 1024ULL * 1024ULL)
#define HMB_MAX_CONCURRENT_CLIENTS  32u

typedef enum {
    HMB_CLIENT_BACKGROUND   = 0,
    HMB_CLIENT_FOREGROUND   = 1,
    HMB_CLIENT_WINDOWSERVER = 2,
} hmb_client_tier_t;

typedef struct {
    uint64_t total_aperture;
    uint64_t allocated_bytes;
    uint32_t active_clients;
    uint64_t client_used[HMB_MAX_CONCURRENT_CLIENTS];
    uint64_t client_quota[HMB_MAX_CONCURRENT_CLIENTS];
    uint8_t  client_alive[HMB_MAX_CONCURRENT_CLIENTS];
} hmb_va_quota_mgr_t;

static inline void hmb_va_quota_init(hmb_va_quota_mgr_t *m) {
    if (!m) return;
    __builtin_memset(m, 0, sizeof(*m));
    m->total_aperture = HMB_VA_APERTURE_SIZE;
}

static inline int hmb_va_client_open(hmb_va_quota_mgr_t *m, hmb_client_tier_t tier) {
    if (!m) return -22;
    for (uint32_t i = 0; i < HMB_MAX_CONCURRENT_CLIENTS; ++i) {
        if (!m->client_alive[i]) {
            m->client_alive[i] = 1u;
            m->client_used[i] = 0ULL;
            m->client_quota[i] = (tier == HMB_CLIENT_WINDOWSERVER) ? HMB_VA_QUOTA_WINDOWSERVER
                               : (tier == HMB_CLIENT_FOREGROUND)   ? HMB_VA_QUOTA_FOREGROUND
                                                                   : HMB_VA_QUOTA_BACKGROUND;
            m->active_clients++;
            return (int)i;
        }
    }
    return -12;  // ENOMEM
}

static inline int hmb_va_client_reserve(hmb_va_quota_mgr_t *m, int cid, uint64_t bytes) {
    if (!m || cid < 0 || (uint32_t)cid >= HMB_MAX_CONCURRENT_CLIENTS || !m->client_alive[cid]) return -22;
    if (bytes > m->client_quota[cid] - m->client_used[cid]) return -12;
    if (bytes > m->total_aperture - m->allocated_bytes) return -12;
    m->client_used[cid] += bytes;
    m->allocated_bytes += bytes;
    return 0;
}

static inline void hmb_va_client_release(hmb_va_quota_mgr_t *m, int cid, uint64_t bytes) {
    if (!m || cid < 0 || (uint32_t)cid >= HMB_MAX_CONCURRENT_CLIENTS || !m->client_alive[cid]) return;
    if (m->client_used[cid] >= bytes) m->client_used[cid] -= bytes;
    else m->client_used[cid] = 0ULL;
    if (m->allocated_bytes >= bytes) m->allocated_bytes -= bytes;
    else m->allocated_bytes = 0ULL;
}

static inline void hmb_va_client_close(hmb_va_quota_mgr_t *m, int cid) {
    if (!m || cid < 0 || (uint32_t)cid >= HMB_MAX_CONCURRENT_CLIENTS || !m->client_alive[cid]) return;
    if (m->allocated_bytes >= m->client_used[cid]) m->allocated_bytes -= m->client_used[cid];
    m->client_used[cid] = 0ULL;
    m->client_quota[cid] = 0ULL;
    m->client_alive[cid] = 0u;
    if (m->active_clients > 0u) m->active_clients--;
}

// Safe BO retirement tracker (t970-bo-safe semantics): never free/reuse while in-flight or referenced.
typedef struct {
    uint32_t handle;
    uint32_t in_flight_fence;
    uint32_t pending_refs;
    uint8_t  retire_requested;
    uint8_t  freed;
} hmb_bo_retire_state_t;

static inline int hmb_bo_can_submit(const hmb_bo_retire_state_t *b) {
    return (b && !b->retire_requested && !b->freed) ? 1 : 0;
}

static inline int hmb_bo_request_close(hmb_bo_retire_state_t *b, uint32_t completed_fence) {
    if (!b || b->freed) return -2;
    b->retire_requested = 1u;
    if (b->pending_refs == 0u && completed_fence >= b->in_flight_fence) {
        b->freed = 1u;
        return 1;
    }
    return 0;
}

static inline int hmb_bo_poll_retire(hmb_bo_retire_state_t *b, uint32_t completed_fence) {
    if (!b || b->freed || !b->retire_requested) return 0;
    if (b->pending_refs == 0u && completed_fence >= b->in_flight_fence) {
        b->freed = 1u;
        return 1;
    }
    return 0;
}

typedef struct hmb_bo_entry {
    uint32_t handle;
    uint32_t flags;
    uint32_t surface_id;
    uint32_t import_refs;
    uint32_t last_fence;
    uint32_t width;
    uint32_t height;
    uint32_t row_bytes;
    uint32_t offset;
    uint32_t pixel_format;
    uint32_t planes;
    uint64_t size;
    uint64_t iova;
    uint64_t phys_addr;
    uint64_t user_addr;
    void    *backing;
    uint8_t  in_use;
    uint8_t  retire_requested;
} hmb_bo_entry_t;

typedef struct hmb_va_range {
    uint64_t start;
    uint64_t span;   // includes trailing 1-page guard
} hmb_va_range_t;

typedef struct hmb_client {
    hmb_bo_entry_t bos[HMB_MAX_BOS];
    hmb_va_range_t free_va[HMB_MAX_BOS];
    uint32_t free_va_count;
    uint32_t queue_ids[HMB_MAX_QUEUES];
    uint32_t next_handle;
    uint32_t next_queue;
    uint32_t last_fence;
    uint64_t next_va;
    uint32_t live_bos;
    uint32_t iosurface_imports;
    uint32_t userptr_imports;
    uint32_t submissions;
    uint32_t cache_flushes;
    uint32_t scanout_presents;
    hmb_va_quota_mgr_t *va_quota_mgr;
    int      va_quota_cid;
    uint32_t completed_fence;
    uint32_t deferred_retires;
    uint32_t reaped_retires;
    uint8_t  open;
} hmb_client_t;

static inline void hmb_client_init(hmb_client_t *c) {
    __builtin_memset(c, 0, sizeof(*c));
    c->next_handle = 1u;
    c->next_queue = 1u;
    c->next_va = HMB_A650_VA_START;
    c->va_quota_cid = -1;
    c->open = 1u;
}

static inline int hmb_client_attach_quota(hmb_client_t *c, hmb_va_quota_mgr_t *mgr, hmb_client_tier_t tier) {
    if (!c || !mgr) return -22;
    int cid = hmb_va_client_open(mgr, tier);
    if (cid < 0) return cid;
    c->va_quota_mgr = mgr;
    c->va_quota_cid = cid;
    return 0;
}

static inline void hmb_client_mark_fence_complete(hmb_client_t *c, uint32_t fence) {
    if (c && fence > c->completed_fence) c->completed_fence = fence;
}

static inline hmb_bo_entry_t *hmb_find_bo(hmb_client_t *c, uint32_t handle) {
    if (!c || handle == 0u) return NULL;
    for (uint32_t i = 0u; i < HMB_MAX_BOS; ++i) {
        if (c->bos[i].in_use && c->bos[i].handle == handle) return &c->bos[i];
    }
    return NULL;
}

static inline hmb_bo_entry_t *hmb_find_surface_bo(hmb_client_t *c, uint32_t surface_id) {
    if (!c || surface_id == 0u) return NULL;
    for (uint32_t i = 0u; i < HMB_MAX_BOS; ++i) {
        if (c->bos[i].in_use && (c->bos[i].flags & HMB_BO_FLAG_IOSURFACE) &&
            c->bos[i].surface_id == surface_id) {
            return &c->bos[i];
        }
    }
    return NULL;
}

static inline hmb_bo_entry_t *hmb_alloc_slot(hmb_client_t *c) {
    for (uint32_t i = 0u; i < HMB_MAX_BOS; ++i) {
        if (!c->bos[i].in_use) return &c->bos[i];
    }
    return NULL;
}

static inline void hmb_free_iova(hmb_client_t *c, uint64_t iova, uint64_t size) {
    if (!c || iova < HMB_A650_VA_START || size == 0ULL) return;
    uint64_t aligned = (size + HMB_PAGE_SIZE - 1ULL) & ~(HMB_PAGE_SIZE - 1ULL);
    uint64_t span = aligned + HMB_PAGE_SIZE;
    uint64_t start = iova;
    // Coalesce with any adjacent free_va ranges (both before and after).
    int merged = 1;
    while (merged) {
        merged = 0;
        for (uint32_t i = 0u; i < c->free_va_count; ++i) {
            uint64_t fs = c->free_va[i].start;
            uint64_t fp = c->free_va[i].span;
            if (fs + fp == start) {
                start = fs;
                span += fp;
                c->free_va[i] = c->free_va[--c->free_va_count];
                merged = 1;
                break;
            }
            if (start + span == fs) {
                span += fp;
                c->free_va[i] = c->free_va[--c->free_va_count];
                merged = 1;
                break;
            }
        }
    }
    if (start + span == c->next_va) {
        c->next_va = start;
        return;
    }
    if (c->free_va_count < HMB_MAX_BOS) {
        c->free_va[c->free_va_count].start = start;
        c->free_va[c->free_va_count].span = span;
        c->free_va_count++;
    }
}

static inline int hmb_alloc_iova(hmb_client_t *c, uint64_t size, uint64_t *iova_out) {
    uint64_t aligned = (size + HMB_PAGE_SIZE - 1ULL) & ~(HMB_PAGE_SIZE - 1ULL);
    if (aligned == 0ULL || aligned > HMB_MAX_BO_BYTES) return -22;
    uint64_t span = aligned + HMB_PAGE_SIZE;  // 1-page guard between allocations
    for (uint32_t i = 0u; i < c->free_va_count; ++i) {
        if (c->free_va[i].span >= span) {
            *iova_out = c->free_va[i].start;
            if (c->free_va[i].span == span) {
                c->free_va[i] = c->free_va[c->free_va_count - 1u];
                c->free_va_count--;
            } else {
                c->free_va[i].start += span;
                c->free_va[i].span -= span;
            }
            return 0;
        }
    }
    uint64_t va_end = HMB_A650_VA_START + HMB_A650_VA_SIZE;
    if (c->next_va + aligned > va_end || c->next_va + aligned < c->next_va) return -12;
    *iova_out = c->next_va;
    c->next_va += span;
    return 0;
}

static inline uint64_t hmb_timeout_ns(const hmb_timespec_t *ts) {
    if (!ts || ts->seconds < 0 || ts->nanoseconds < 0) return 0ULL;
    if (ts->seconds >= 60) return 60000000000ULL;
    uint64_t ns = (ts->nanoseconds >= 1000000000) ? 999999999ULL : (uint64_t)ts->nanoseconds;
    uint64_t total = (uint64_t)ts->seconds * 1000000000ULL + ns;
    return (total > 60000000000ULL) ? 60000000000ULL : total;
}

static inline void hmb_finalize_bo_slot(hmb_client_t *c, const hmb_ops_t *ops, hmb_bo_entry_t *bo) {
    if (!c || !bo || !bo->in_use) return;
    if (ops && ops->release_bo) ops->release_bo(ops->ctx, bo->backing, bo->flags);
    hmb_free_iova(c, bo->iova, bo->size);
    if (c->va_quota_mgr && c->va_quota_cid >= 0) {
        hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, bo->size);
    }
    __builtin_memset(bo, 0, sizeof(*bo));
    if (c->live_bos > 0u) c->live_bos--;
}

static inline uint32_t hmb_reap_retired_bos(hmb_client_t *c, const hmb_ops_t *ops) {
    if (!c) return 0u;
    uint32_t reaped = 0u;
    for (uint32_t i = 0u; i < HMB_MAX_BOS; ++i) {
        hmb_bo_entry_t *bo = &c->bos[i];
        if (!bo->in_use || !bo->retire_requested) continue;
        int done = (bo->last_fence == 0u || bo->last_fence <= c->completed_fence);
        if (!done && ops && ops->wait_fence) {
            if (ops->wait_fence(ops->ctx, bo->last_fence, 0ULL) == 0) {
                hmb_client_mark_fence_complete(c, bo->last_fence);
                done = 1;
            }
        }
        if (done) {
            hmb_finalize_bo_slot(c, ops, bo);
            c->reaped_retires++;
            reaped++;
        }
    }
    return reaped;
}

static inline void hmb_client_close(hmb_client_t *c, const hmb_ops_t *ops) {
    if (!c || !c->open) return;
    int gpu_idle = 1;
    if (c->last_fence != 0u && ops && ops->wait_fence) {
        if (ops->wait_fence(ops->ctx, c->last_fence, 2000000000ULL) == 0) {
            hmb_client_mark_fence_complete(c, c->last_fence);
        } else {
            gpu_idle = 0;  // GPU may still use the memory: leak it rather than free it
        }
    }
    for (uint32_t i = 0u; gpu_idle && i < HMB_MAX_BOS; ++i) {
        if (c->bos[i].in_use) {
            hmb_finalize_bo_slot(c, ops, &c->bos[i]);
        }
    }
    if (gpu_idle && c->va_quota_mgr && c->va_quota_cid >= 0) {
        hmb_va_client_close(c->va_quota_mgr, c->va_quota_cid);
        c->va_quota_mgr = NULL;
        c->va_quota_cid = -1;
    }
    c->live_bos = 0u;
    c->open = 0u;
}

// Handle selector 0x7e: IOSurface describe / import with per-client handle deduplication.
static inline int hmb_handle_iosurface_import(hmb_client_t *c, const hmb_ops_t *ops,
                                              hmb_surface_req_t *req) {
    if (!c || !ops || !ops->lookup_iosurface || !req || req->surface == 0u) return -22;
    int describe_only = (req->handle == HMB_SURFACE_DESCRIBE);

    if (!describe_only) {
        hmb_bo_entry_t *existing = hmb_find_surface_bo(c, req->surface);
        if (existing) {
            existing->import_refs++;
            req->handle       = existing->handle;
            req->size         = existing->size;
            req->offset       = existing->offset;
            req->row_bytes    = existing->row_bytes;
            req->width        = existing->width;
            req->height       = existing->height;
            req->pixel_format = existing->pixel_format;
            req->planes       = existing->planes;
            return 0;
        }
    }

    hmb_surface_desc_t desc;
    __builtin_memset(&desc, 0, sizeof(desc));
    int rc = ops->lookup_iosurface(ops->ctx, req->surface, &desc);
    if (rc != 0) return rc;

    if (desc.size == 0ULL || (desc.size & (HMB_PAGE_SIZE - 1ULL)) != 0ULL ||
        desc.size > HMB_MAX_BO_BYTES || desc.width == 0u || desc.height == 0u ||
        desc.row_bytes == 0u || (desc.row_bytes & 63u) != 0u ||
        (uint64_t)desc.offset + (uint64_t)desc.row_bytes * (uint64_t)desc.height > desc.size) {
        if (!describe_only && ops->release_bo && desc.backing_token) {
            ops->release_bo(ops->ctx, desc.backing_token, HMB_BO_FLAG_IOSURFACE);
        }
        return -22;
    }

    req->size         = desc.size;
    req->offset       = desc.offset;
    req->row_bytes    = desc.row_bytes;
    req->width        = desc.width;
    req->height       = desc.height;
    req->pixel_format = desc.pixel_format;
    req->planes       = desc.planes ? desc.planes : 1u;

    if (describe_only) {
        if (ops->release_bo && desc.backing_token) {
            ops->release_bo(ops->ctx, desc.backing_token, HMB_BO_FLAG_IOSURFACE);
        }
        req->handle = 0u;
        return 0;
    }

    hmb_reap_retired_bos(c, ops);
    hmb_bo_entry_t *slot = hmb_alloc_slot(c);
    uint64_t iova = 0ULL;
    if (c->va_quota_mgr && c->va_quota_cid >= 0 &&
        hmb_va_client_reserve(c->va_quota_mgr, c->va_quota_cid, desc.size) != 0) {
        if (ops->release_bo && desc.backing_token) {
            ops->release_bo(ops->ctx, desc.backing_token, HMB_BO_FLAG_IOSURFACE);
        }
        return -12;
    }
    if (!slot || hmb_alloc_iova(c, desc.size, &iova) != 0) {
        if (c->va_quota_mgr && c->va_quota_cid >= 0) {
            hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, desc.size);
        }
        if (ops->release_bo && desc.backing_token) {
            ops->release_bo(ops->ctx, desc.backing_token, HMB_BO_FLAG_IOSURFACE);
        }
        return -12;
    }

    __builtin_memset(slot, 0, sizeof(*slot));
    slot->in_use       = 1u;
    slot->handle       = c->next_handle++;
    slot->flags        = HMB_BO_FLAG_IOSURFACE | HMB_BO_FLAG_CACHED;
    slot->surface_id   = req->surface;
    slot->import_refs  = 1u;
    slot->width        = desc.width;
    slot->height       = desc.height;
    slot->row_bytes    = desc.row_bytes;
    slot->offset       = desc.offset;
    slot->pixel_format = desc.pixel_format;
    slot->planes       = req->planes;
    slot->size         = desc.size;
    slot->iova         = iova;
    slot->phys_addr    = desc.phys_addr;
    slot->backing      = desc.backing_token;
    c->live_bos++;
    c->iosurface_imports++;
    req->handle = slot->handle;
    return 0;
}

// Handle selector 0x7d (and 0x7b compat): userptr import pinning caller's page-aligned VA range.
static inline int hmb_handle_userptr_import(hmb_client_t *c, const hmb_ops_t *ops,
                                            hmb_userptr_req_t *req) {
    if (!c || !ops || !ops->pin_userptr || !req) return -22;
    if (req->address == 0ULL || req->size == 0ULL) return -22;
    if ((req->address & (HMB_PAGE_SIZE - 1ULL)) != 0ULL) return -22;
    if ((req->size & (HMB_PAGE_SIZE - 1ULL)) != 0ULL) return -22;
    if (req->size > HMB_MAX_BO_BYTES) return -22;
    if (req->address + req->size < req->address) return -22;  // wraparound guard
    if ((req->flags & ~HMB_BO_GPU_READONLY) != 0u) return -22;
    for (uint32_t i = 0u; i < HMB_MAX_BOS; ++i) {
        if (c->bos[i].in_use && (c->bos[i].flags & HMB_BO_FLAG_USERPTR)) {
            uint64_t a0 = c->bos[i].user_addr, a1 = a0 + c->bos[i].size;
            uint64_t b0 = req->address, b1 = b0 + req->size;
            if (a0 < b1 && b0 < a1) return -16;  // EBUSY: overlapping userptr range
        }
    }

    hmb_reap_retired_bos(c, ops);
    hmb_bo_entry_t *slot = hmb_alloc_slot(c);
    if (!slot) return -12;
    if (c->va_quota_mgr && c->va_quota_cid >= 0) {
        int qrc = hmb_va_client_reserve(c->va_quota_mgr, c->va_quota_cid, req->size);
        if (qrc != 0) return qrc;
    }
    uint64_t iova = 0ULL;
    int rc = hmb_alloc_iova(c, req->size, &iova);
    if (rc != 0) {
        if (c->va_quota_mgr && c->va_quota_cid >= 0) {
            hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, req->size);
        }
        return rc;
    }

    uint64_t phys = 0ULL;
    void *backing = NULL;
    rc = ops->pin_userptr(ops->ctx, req->address, req->size, req->flags, &phys, &backing);
    if (rc != 0) {
        hmb_free_iova(c, iova, req->size);
        if (c->va_quota_mgr && c->va_quota_cid >= 0) {
            hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, req->size);
        }
        return rc;
    }

    __builtin_memset(slot, 0, sizeof(*slot));
    slot->in_use    = 1u;
    slot->handle    = c->next_handle++;
    slot->flags     = (req->flags & HMB_BO_GPU_READONLY) | HMB_BO_FLAG_USERPTR | HMB_BO_FLAG_CACHED;
    slot->import_refs = 1u;
    slot->size      = req->size;
    slot->iova      = iova;
    slot->phys_addr = phys;
    slot->user_addr = req->address;
    slot->backing   = backing;
    c->live_bos++;
    c->userptr_imports++;
    req->handle = slot->handle;
    return 0;
}

// Handle selector 0x7f: zero-copy PipaDisplay scanout hook (`pipa_display_present_phys`).
static inline int hmb_handle_present_scanout(hmb_client_t *c, const hmb_ops_t *ops,
                                             hmb_present_req_t *req) {
    if (!c || !ops || !req || req->flags != 0u) return -22;
    if (!ops->present_phys) {
        req->status = -38;  // ENOSYS (PipaDisplay not linked/active)
        return -38;
    }

    // Never scan out a caller-supplied physical address: only a BO this client owns.
    if (req->handle == 0u) return -22;
    uint64_t pa = 0ULL;
    uint32_t w  = req->width;
    uint32_t h  = req->height;
    uint32_t st = req->stride;

    if (req->handle != 0u) {
        hmb_bo_entry_t *bo = hmb_find_bo(c, req->handle);
        if (!bo || bo->retire_requested) return -2;  // ENOENT
        // Ensure GPU finished rendering into this surface before DPU scanout flips to it:
        if (bo->last_fence != 0u && ops->wait_fence) {
            uint32_t wait_f = bo->last_fence;
            int wrc = ops->wait_fence(ops->ctx, wait_f, 1000000000ULL);
            if (wrc != 0) {
                req->status = wrc;
                return wrc;
            }
            bo = hmb_find_bo(c, req->handle);
            if (!bo || bo->retire_requested) return -2;
        }
        if ((bo->flags & HMB_BO_FLAG_CACHED) && ops->flush_cache) {
            ops->flush_cache(ops->ctx, bo->backing, bo->phys_addr, bo->size);
            c->cache_flushes++;
        }
        if (bo->phys_addr == 0ULL || bo->phys_addr > UINT64_MAX - bo->offset) return -22;
        pa = bo->phys_addr + bo->offset;
        if (w == 0u)    w  = bo->width;
        if (h == 0u)    h  = bo->height;
        if (st == 0u)   st = bo->row_bytes;
        if (bo->offset > bo->size || (uint64_t)st * (uint64_t)h > bo->size - bo->offset ||
            (uint64_t)w * 4ULL > (uint64_t)st) return -22;
    }

    if (pa == 0ULL || (pa & 15ULL) != 0ULL || w == 0u || h == 0u || st < w * 4u) return -22;
    if (pa > 0xffffffffULL) {
        req->status = -75;  // EOVERFLOW (> 32-bit DPU SSPP_SRC0_ADDR; needs SMMU CB4 IOVA)
        return -75;
    }

    int rc = ops->present_phys(ops->ctx, pa, w, h, st);
    req->fb_pa  = pa;
    req->width  = w;
    req->height = h;
    req->stride = st;
    req->status = rc;
    if (rc == 0) c->scanout_presents++;
    return rc;
}

// Unified IOUserClient externalMethod dispatcher (100% pure C11, host-testable).
static inline int hmb_client_dispatch(hmb_client_t *c, const hmb_ops_t *ops,
                                      uint32_t selector, void *io_buf, size_t io_size) {
    if (!c || !c->open || !ops || !io_buf) return -22;

    switch (selector) {
    case HMB_SEL_GET_PARAM: {
        if (io_size < sizeof(hmb_param_req_t)) return -22;
        hmb_param_req_t *r = (hmb_param_req_t *)io_buf;
        switch (r->param) {
        case HMB_PARAM_GPU_ID:           r->value = HMB_A650_GPU_ID; break;
        case HMB_PARAM_GMEM_SIZE:        r->value = HMB_A650_GMEM_SIZE; break;
        case HMB_PARAM_CHIP_ID:          r->value = HMB_A650_CHIP_ID; break;
        case HMB_PARAM_MAX_FREQ:         r->value = HMB_A650_MAX_FREQ_HZ; break;
        case HMB_PARAM_TIMESTAMP:        r->value = ops->read_timestamp ? ops->read_timestamp(ops->ctx) : 0ULL; break;
        case HMB_PARAM_GMEM_BASE:        r->value = HMB_A650_GMEM_BASE; break;
        case HMB_PARAM_PRIORITIES:       r->value = 1ULL; break;
        case HMB_PARAM_PP_PGTABLE:       r->value = 0ULL; break;
        case HMB_PARAM_FAULTS:           r->value = ops->read_faults ? ops->read_faults(ops->ctx) : 0ULL; break;
        case HMB_PARAM_SUSPENDS:         r->value = 0ULL; break;
        case HMB_PARAM_HIGHEST_BANK_BIT: r->value = HMB_A650_HIGHEST_BANK_BIT; break;
        case HMB_PARAM_RAYTRACING:       r->value = 0ULL; break;
        case HMB_PARAM_UBWC_SWIZZLE:     r->value = HMB_A650_UBWC_SWIZZLE; break;
        case HMB_PARAM_MACROTILE_MODE:   r->value = HMB_A650_MACROTILE_MODE; break;
        default: return -22;
        }
        return 0;
    }

    case HMB_SEL_SET_PARAM:
    case HMB_SEL_GEM_CPU_FINI:
    case HMB_SEL_GEM_MADVISE:
        return 0;

    case HMB_SEL_GEM_NEW: {
        if (io_size < sizeof(hmb_gem_new_req_t) || !ops->alloc_bo) return -22;
        hmb_reap_retired_bos(c, ops);
        hmb_gem_new_req_t *r = (hmb_gem_new_req_t *)io_buf;
        uint64_t sz = (r->size + HMB_PAGE_SIZE - 1ULL) & ~(HMB_PAGE_SIZE - 1ULL);
        if (sz == 0ULL || sz > HMB_MAX_BO_BYTES) return -22;
        hmb_bo_entry_t *slot = hmb_alloc_slot(c);
        if (!slot) return -12;
        if (c->va_quota_mgr && c->va_quota_cid >= 0) {
            int qrc = hmb_va_client_reserve(c->va_quota_mgr, c->va_quota_cid, sz);
            if (qrc != 0) return qrc;
        }
        uint64_t iova = 0ULL, phys = 0ULL;
        void *backing = NULL;
        int rc = hmb_alloc_iova(c, sz, &iova);
        if (rc != 0) {
            if (c->va_quota_mgr && c->va_quota_cid >= 0) {
                hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, sz);
            }
            return rc;
        }
        rc = ops->alloc_bo(ops->ctx, sz, r->flags, &phys, &backing);
        if (rc != 0) {
            hmb_free_iova(c, iova, sz);
            if (c->va_quota_mgr && c->va_quota_cid >= 0) {
                hmb_va_client_release(c->va_quota_mgr, c->va_quota_cid, sz);
            }
            return rc;
        }
        __builtin_memset(slot, 0, sizeof(*slot));
        slot->in_use      = 1u;
        slot->handle      = c->next_handle++;
        slot->flags       = r->flags | HMB_BO_WC;
        slot->import_refs = 1u;
        slot->size        = sz;
        slot->iova        = iova;
        slot->phys_addr   = phys;
        slot->backing     = backing;
        c->live_bos++;
        r->handle = slot->handle;
        return 0;
    }

    case HMB_SEL_GEM_INFO: {
        if (io_size < sizeof(hmb_gem_info_req_t)) return -22;
        hmb_gem_info_req_t *r = (hmb_gem_info_req_t *)io_buf;
        hmb_bo_entry_t *bo = hmb_find_bo(c, r->handle);
        if (!bo) return -2;
        if (r->info == HMB_INFO_GET_IOVA)        r->value = bo->iova;
        else if (r->info == HMB_INFO_GET_OFFSET) r->value = (uint64_t)bo->handle << 12;
        else if (r->info == HMB_INFO_GET_FLAGS)  r->value = bo->flags;
        else return -22;
        return 0;
    }

    case HMB_SEL_GEM_CPU_PREP: {
        if (io_size < sizeof(hmb_gem_cpu_prep_req_t)) return -22;
        hmb_gem_cpu_prep_req_t *r = (hmb_gem_cpu_prep_req_t *)io_buf;
        hmb_bo_entry_t *bo = hmb_find_bo(c, r->handle);
        if (!bo) return -2;
        uint32_t fence = bo->last_fence ? bo->last_fence : c->last_fence;
        if (fence == 0u || !ops->wait_fence) return 0;
        uint64_t ns = (r->op & HMB_PREP_NOSYNC) ? 0ULL : hmb_timeout_ns(&r->timeout);
        return ops->wait_fence(ops->ctx, fence, ns);
    }

    case HMB_SEL_GEM_SUBMIT: {
        if (io_size < sizeof(hmb_gem_submit_req_t) || !ops->submit_ibs || !ops->copy_from_user) return -22;
        hmb_gem_submit_req_t *r = (hmb_gem_submit_req_t *)io_buf;
        if (r->nr_bos == 0u || r->nr_bos > HMB_MAX_SUBMIT_BOS ||
            r->nr_cmds == 0u || r->nr_cmds > HMB_MAX_SUBMIT_CMDS) {
            return -22;
        }
        hmb_submit_bo_t bos[HMB_MAX_SUBMIT_BOS];
        hmb_submit_cmd_t cmds[HMB_MAX_SUBMIT_CMDS];
        if (ops->copy_from_user(ops->ctx, r->bos, bos, (size_t)r->nr_bos * sizeof(bos[0])) != 0 ||
            ops->copy_from_user(ops->ctx, r->cmds, cmds, (size_t)r->nr_cmds * sizeof(cmds[0])) != 0) {
            return -14;  // EFAULT
        }

        // Validate every referenced BO and clean caches for imported IOSurface / userptr BOs:
        hmb_bo_entry_t *resolved[HMB_MAX_SUBMIT_BOS];
        hmb_reap_retired_bos(c, ops);
        for (uint32_t i = 0u; i < r->nr_bos; ++i) {
            hmb_bo_entry_t *bo = hmb_find_bo(c, bos[i].handle);
            if (!bo || bo->retire_requested) return -2;
            if ((bos[i].flags & HMB_SUBMIT_BO_WRITE) && (bo->flags & HMB_BO_GPU_READONLY)) return -13;
            resolved[i] = bo;
            if ((bo->flags & HMB_BO_FLAG_CACHED) && ops->flush_cache) {
                ops->flush_cache(ops->ctx, bo->backing, bo->phys_addr, bo->size);
                c->cache_flushes++;
            }
        }

        uint64_t ib_iovas[HMB_MAX_SUBMIT_CMDS];
        uint32_t ib_words[HMB_MAX_SUBMIT_CMDS];
        uint32_t n_ibs = 0u;
        for (uint32_t i = 0u; i < r->nr_cmds; ++i) {
            if (cmds[i].type != HMB_SUBMIT_CMD_BUF) continue;
            if (cmds[i].submit_idx >= r->nr_bos || cmds[i].nr_relocs != 0u ||
                (cmds[i].submit_offset & 3u) != 0u || (cmds[i].size & 3u) != 0u || cmds[i].size == 0u) {
                return -22;
            }
            hmb_bo_entry_t *bo = resolved[cmds[i].submit_idx];
            if ((uint64_t)cmds[i].submit_offset + (uint64_t)cmds[i].size > bo->size) return -22;
            uint32_t words = cmds[i].size / 4u;
            if (words > HMB_MAX_IB_WORDS) return -22;
            ib_iovas[n_ibs] = bo->iova + cmds[i].submit_offset;
            ib_words[n_ibs] = words;
            n_ibs++;
        }
        if (n_ibs == 0u) return -22;

        uint32_t fence = 0u;
        int rc = ops->submit_ibs(ops->ctx, ib_iovas, ib_words, n_ibs, &fence);
        if (rc != 0 || fence == 0u) return (rc != 0) ? rc : -5;

        r->fence = fence;
        c->last_fence = fence;
        c->submissions++;
        for (uint32_t i = 0u; i < r->nr_bos; ++i) {
            resolved[i]->last_fence = fence;
        }
        return 0;
    }

    case HMB_SEL_WAIT_FENCE: {
        if (io_size < sizeof(hmb_wait_fence_req_t)) return -22;
        hmb_wait_fence_req_t *r = (hmb_wait_fence_req_t *)io_buf;
        // Refuse future unissued fences (matches BoardGPU.cpp:1887 safety check):
        if (r->fence == 0u || (int32_t)(r->fence - c->last_fence) > 0) return -22;
        if (!ops->wait_fence) {
            hmb_client_mark_fence_complete(c, r->fence);
            hmb_reap_retired_bos(c, ops);
            return 0;
        }
        int wrc = ops->wait_fence(ops->ctx, r->fence, hmb_timeout_ns(&r->timeout));
        if (wrc == 0) {
            hmb_client_mark_fence_complete(c, r->fence);
            hmb_reap_retired_bos(c, ops);
        }
        return wrc;
    }

    case HMB_SEL_SUBMITQUEUE_NEW: {
        if (io_size < sizeof(hmb_submitqueue_req_t)) return -22;
        hmb_submitqueue_req_t *r = (hmb_submitqueue_req_t *)io_buf;
        for (uint32_t i = 0u; i < HMB_MAX_QUEUES; ++i) {
            if (c->queue_ids[i] == 0u) {
                c->queue_ids[i] = c->next_queue++;
                r->id = c->queue_ids[i];
                return 0;
            }
        }
        return -12;
    }

    case HMB_SEL_SUBMITQUEUE_CLOSE: {
        if (io_size < sizeof(uint32_t)) return -22;
        uint32_t id = *(const uint32_t *)io_buf;
        for (uint32_t i = 0u; i < HMB_MAX_QUEUES; ++i) {
            if (c->queue_ids[i] == id && id != 0u) {
                c->queue_ids[i] = 0u;
                return 0;
            }
        }
        return -2;
    }

    case HMB_SEL_GEM_CLOSE: {
        if (io_size < sizeof(hmb_gem_close_req_t)) return -22;
        hmb_gem_close_req_t *r = (hmb_gem_close_req_t *)io_buf;
        hmb_bo_entry_t *bo = hmb_find_bo(c, r->handle);
        if (!bo || bo->retire_requested) return -2;
        if (bo->import_refs > 1u) {
            bo->import_refs--;
            return 0;
        }
        if (bo->last_fence != 0u && bo->last_fence > c->completed_fence) {
            int done = 0;
            if (ops->wait_fence && ops->wait_fence(ops->ctx, bo->last_fence, 0ULL) == 0) {
                hmb_client_mark_fence_complete(c, bo->last_fence);
                done = 1;
            }
            if (!done) {
                bo->retire_requested = 1u;
                c->deferred_retires++;
                return 0;  // t970-bo-safe: defer release until GPU fence retires
            }
        }
        hmb_finalize_bo_slot(c, ops, bo);
        hmb_reap_retired_bos(c, ops);
        return 0;
    }

    case HMB_SEL_IOSURFACE_IMPORT: {
        if (io_size < sizeof(hmb_surface_req_t)) return -22;
        return hmb_handle_iosurface_import(c, ops, (hmb_surface_req_t *)io_buf);
    }

    case HMB_SEL_USERPTR_IMPORT:
    case HMB_SEL_USERPTR_COMPAT: {
        if (io_size < sizeof(hmb_userptr_req_t)) return -22;
        return hmb_handle_userptr_import(c, ops, (hmb_userptr_req_t *)io_buf);
    }

    case HMB_SEL_SHADER_CACHE_V3: {
        if (io_size < sizeof(hmb_shader_cache_v3_hdr_t)) return -22;
        const hmb_shader_cache_v3_hdr_t *hdr = (const hmb_shader_cache_v3_hdr_t *)io_buf;
        const size_t avail = io_size - sizeof(hmb_shader_cache_v3_hdr_t);
        if (hdr->payload_bytes <= avail) {
            const uint8_t *payload = ((const uint8_t *)io_buf) + sizeof(hmb_shader_cache_v3_hdr_t);
            return hmb_shader_cache_v3_validate_full(hdr, payload, avail);
        }
        return hmb_shader_cache_v3_validate(hdr);
    }

    case HMB_SEL_GMEM_PLAN: {
        if (io_size < 12u + sizeof(hmb_a650_gmem_plan_t)) return -22;
        uint32_t in[3];
        __builtin_memcpy(in, io_buf, sizeof(in));
        hmb_a650_gmem_plan_t plan;
        int rc = hmb_a650_plan_gmem_tiles(in[0], in[1], in[2], &plan);
        if (rc != 0) return rc;
        __builtin_memcpy(((uint8_t *)io_buf) + 12u, &plan, sizeof(plan));
        return 0;
    }

    case HMB_SEL_PRESENT_SCANOUT: {
        if (io_size < sizeof(hmb_present_req_t)) return -22;
        return hmb_handle_present_scanout(c, ops, (hmb_present_req_t *)io_buf);
    }

    default:
        return -38;  // ENOSYS
    }
}




// ---- Adreno 650 Per-Process SMMU TTBR0 Manager & CP_SMMU_TABLE_UPDATE (0x53) ----
// Verified against Linux drivers/gpu/drm/msm/adreno/a6xx_gpu.c (a6xx_set_pagetable):
//   CP_SMMU_TABLE_UPDATE (Type-7 opcode 0x53, 4 payload words):
//     word0 = ttbr0_lo
//     word1 = ttbr0_hi | ((asid & 0xFFFF) << 16)
//     word2 = contextidr (pid/ctx tag)
//     word3 = 0
#define HMB_PT_MAX_CONTEXTS             32u
#define HMB_CP_SMMU_TABLE_UPDATE        0x53u
#define HMB_CP_WAIT_FOR_ME              0x13u
#define HMB_CP_WAIT_FOR_IDLE            0x26u

typedef struct hmb_pagetable_ctx {
    uint32_t asid;
    uint32_t pid;
    uint64_t ttbr0_phys;       // 4 KiB aligned ARMv8 L1 pagetable physical base
    uint8_t  in_use;
} hmb_pagetable_ctx_t;

typedef struct hmb_pt_manager {
    hmb_pagetable_ctx_t ctxs[HMB_PT_MAX_CONTEXTS];
    uint32_t            active_asid;
    uint32_t            switches_emitted;
    uint32_t            switches_skipped;
} hmb_pt_manager_t;

static inline uint32_t hmb_pm4_odd_parity(uint32_t v) {
    v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; v &= 0xFu;
    return ((0x6996u >> v) & 1u) ^ 1u;
}

static inline uint32_t hmb_pm4_pkt7_hdr(uint32_t opcode, uint32_t count) {
    uint32_t p_op  = hmb_pm4_odd_parity(opcode & 0x7Fu);
    uint32_t p_cnt = hmb_pm4_odd_parity(count & 0x3FFFu);
    return (7u << 28) | ((opcode & 0x7Fu) << 16) | (p_op << 23) | (count & 0x3FFFu) | (p_cnt << 15);
}

static inline void hmb_pt_mgr_init(hmb_pt_manager_t *m) {
    if (!m) return;
    __builtin_memset(m, 0, sizeof(*m));
}

// Allocate an isolated per-process ASID (1..HMB_PT_MAX_CONTEXTS) for a 4 KiB-aligned TTBR0.
static inline int hmb_pt_create(hmb_pt_manager_t *m, uint32_t pid, uint64_t ttbr0_phys,
                                uint32_t *asid_out) {
    if (!m || !asid_out || ttbr0_phys == 0ULL || (ttbr0_phys & 0xFFFULL) != 0ULL) return -22;
    for (uint32_t i = 0u; i < HMB_PT_MAX_CONTEXTS; ++i) {
        if (!m->ctxs[i].in_use) {
            m->ctxs[i].asid       = i + 1u;
            m->ctxs[i].pid        = pid;
            m->ctxs[i].ttbr0_phys = ttbr0_phys;
            m->ctxs[i].in_use     = 1u;
            *asid_out             = m->ctxs[i].asid;
            return 0;
        }
    }
    return -12;  // -ENOMEM
}

static inline int hmb_pt_destroy(hmb_pt_manager_t *m, uint32_t asid) {
    if (!m || asid == 0u || asid > HMB_PT_MAX_CONTEXTS) return -22;
    hmb_pagetable_ctx_t *c = &m->ctxs[asid - 1u];
    if (!c->in_use) return -2;
    if (m->active_asid == asid) m->active_asid = 0u;
    __builtin_memset(c, 0, sizeof(*c));
    return 0;
}

// Emit CP_SMMU_TABLE_UPDATE (0x53) + CP_WAIT_FOR_ME + CP_WAIT_FOR_IDLE into `out_words`
// ONLY when switching to a different ASID. Writes 0 words (returns 0) if already active.
static inline int hmb_pt_emit_switch_pm4(hmb_pt_manager_t *m, uint32_t asid,
                                         uint32_t *out_words, uint32_t cap_words,
                                         uint32_t *written_out) {
    if (!m || !out_words || !written_out || asid == 0u || asid > HMB_PT_MAX_CONTEXTS) return -22;
    hmb_pagetable_ctx_t *c = &m->ctxs[asid - 1u];
    if (!c->in_use) return -2;
    if (m->active_asid == asid) {
        m->switches_skipped++;
        *written_out = 0u;
        return 0;
    }
    if (cap_words < 7u) return -12;
    uint32_t ttbr0_lo = (uint32_t)(c->ttbr0_phys & 0xFFFFFFFFULL);
    uint32_t ttbr0_hi = (uint32_t)((c->ttbr0_phys >> 32) & 0xFFFFu) | ((c->asid & 0xFFFFu) << 16);
    out_words[0] = hmb_pm4_pkt7_hdr(HMB_CP_WAIT_FOR_IDLE, 0u);
    out_words[1] = hmb_pm4_pkt7_hdr(HMB_CP_WAIT_FOR_ME, 0u);
    out_words[2] = hmb_pm4_pkt7_hdr(HMB_CP_SMMU_TABLE_UPDATE, 4u);
    out_words[3] = ttbr0_lo;
    out_words[4] = ttbr0_hi;
    out_words[5] = c->pid;
    out_words[6] = 0u;
    m->active_asid = asid;
    m->switches_emitted++;
    *written_out = 7u;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_HAKIOS_METAL_BRIDGE_BOARD_H
