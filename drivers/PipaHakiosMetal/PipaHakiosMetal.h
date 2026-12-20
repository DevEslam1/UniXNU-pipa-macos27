// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Adreno 650 Direct Metal Runtime (`PipaHakiosMetal`) — C11 transport-agnostic device, BO,
// IOSurface (selector 0x7e), userptr (selector 0x7d), PM4 command buffer, GMEM/UBWC render pass,
// compute dispatch, and zero-copy scanout (selector 0x7f) runtime.
//
// Attribution:
//   - Ported from HakiOS `hakios-metal` (components/metal/plugin/, MIT, Copyright 2025-2026 HakiOS authors)
//     to Qualcomm Adreno 650 (a6xx_gen3, chip_id 0x06050002) for Xiaomi Pad 6 (pipa).
#ifndef PIPA_HAKIOS_METAL_H
#define PIPA_HAKIOS_METAL_H

#include <stddef.h>
#include <stdint.h>

#include "A650MetalBoard.h"

#ifdef __cplusplus
extern "C" {
#endif

// Wire selector constants (1:1 with package/HakiosMetalBridgeBoard.h):
#define PIPA_HM_SEL_GEM_CLOSE           0x09u
#define PIPA_HM_SEL_GET_PARAM           0x40u
#define PIPA_HM_SEL_GEM_NEW             0x42u
#define PIPA_HM_SEL_GEM_INFO            0x43u
#define PIPA_HM_SEL_GEM_CPU_PREP        0x44u
#define PIPA_HM_SEL_GEM_SUBMIT          0x46u
#define PIPA_HM_SEL_WAIT_FENCE          0x47u
#define PIPA_HM_SEL_SUBMITQUEUE_NEW     0x4au
#define PIPA_HM_SEL_SUBMITQUEUE_CLOSE   0x4bu
#define PIPA_HM_SEL_SHADER_CACHE_V3     0x79u
#define PIPA_HM_SEL_GMEM_PLAN           0x7au
#define PIPA_HM_SEL_USERPTR_IMPORT      0x7du
#define PIPA_HM_SEL_IOSURFACE_IMPORT    0x7eu
#define PIPA_HM_SEL_PRESENT_SCANOUT     0x7fu

#define PIPA_HM_MAX_CMD_WORDS           4096u
#define PIPA_HM_MAX_CMD_BOS             32u

typedef struct pipa_hm_transport {
    void *ctx;
    int (*call)(void *ctx, uint32_t selector, void *io_buf, size_t io_size);
} pipa_hm_transport_t;

typedef struct pipa_hm_device {
    pipa_hm_transport_t transport;
    uint32_t chip_id;
    uint32_t gpu_id;
    uint32_t gmem_size;
    uint32_t max_freq_hz;
    uint32_t highest_bank_bit;
    uint32_t ubwc_swizzle;
    uint32_t macrotile_mode;
    uint32_t queue_id;
    uint64_t baseline_faults;
    uint8_t  ready;
} pipa_hm_device_t;

typedef struct pipa_hm_bo {
    uint32_t handle;
    uint32_t flags;
    uint64_t size;
    uint64_t iova;
    uint32_t width;
    uint32_t height;
    uint32_t row_bytes;
    uint32_t pixel_format;
    uint8_t  is_iosurface;
    uint8_t  is_userptr;
} pipa_hm_bo_t;

typedef struct pipa_hm_cmdbuf {
    pipa_hm_device_t *dev;
    uint32_t words[PIPA_HM_MAX_CMD_WORDS];
    a650_pm4_buf_t pm4;
    uint32_t bo_handles[PIPA_HM_MAX_CMD_BOS];
    uint32_t bo_flags[PIPA_HM_MAX_CMD_BOS];
    uint32_t bo_count;
    uint32_t fence;
    int      gmem_mode;
    int      batch_started;
} pipa_hm_cmdbuf_t;

// Strict A650 PM4 stream validator (checks odd parity, packet boundaries, A650 gen3 constraints:
// forbids gen4-only SP_CS_CNTL_0/1 writes and TIMESTAMP bit 31 in CP_EVENT_WRITE).
typedef struct pipa_hm_pm4_stats {
    uint32_t packets_total;
    uint32_t type4_packets;
    uint32_t type7_packets;
    uint32_t magic_regs_written;
    uint32_t compute_dispatches;
    uint32_t memcpys;
    uint32_t mem_writes;
    uint32_t events_ts;
    uint32_t ccu_cntl_writes;
    uint32_t gen4_lpac_violations;
    uint32_t timestamp_bit_violations;
    uint32_t bad_header_offset;
} pipa_hm_pm4_stats_t;

int pipa_hm_validate_pm4(const uint32_t *words, uint32_t count, pipa_hm_pm4_stats_t *stats_out);

// Device & buffer lifecycle:
int  pipa_hm_device_open(pipa_hm_device_t *dev, const pipa_hm_transport_t *transport);
void pipa_hm_device_close(pipa_hm_device_t *dev);
int  pipa_hm_bo_alloc(pipa_hm_device_t *dev, uint64_t size, uint32_t flags, pipa_hm_bo_t *out);
int  pipa_hm_bo_import_iosurface(pipa_hm_device_t *dev, uint32_t surface_id, pipa_hm_bo_t *out);
int  pipa_hm_bo_import_userptr(pipa_hm_device_t *dev, uint64_t user_addr, uint64_t size,
                               uint32_t flags, pipa_hm_bo_t *out);
int  pipa_hm_bo_close(pipa_hm_device_t *dev, pipa_hm_bo_t *bo);

// Command buffer recording & submission:
void pipa_hm_cmd_begin(pipa_hm_cmdbuf_t *cb, pipa_hm_device_t *dev, int gmem_mode);
int  pipa_hm_cmd_use_bo(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *bo, int write);
int  pipa_hm_cmd_blit_copy(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *dst, uint64_t dst_off,
                           const pipa_hm_bo_t *src, uint64_t src_off, uint32_t bytes);
int  pipa_hm_cmd_blit_fill_u32(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *dst, uint64_t dst_off,
                               uint32_t value, uint32_t dwords);
int  pipa_hm_cmd_dispatch_compute(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *shader_bo,
                                  const a650_cs_dispatch_t *desc);
int  pipa_hm_cmd_render_pass_gmem(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *color_bo,
                                  uint32_t width, uint32_t height, uint32_t cpp,
                                  uint64_t ts_iova, uint32_t ts_seq, a650_gmem_grid_t *grid_out);
int  pipa_hm_cmd_commit(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *ib_bo, uint32_t *fence_out);
int  pipa_hm_wait_fence(pipa_hm_device_t *dev, uint32_t fence, uint64_t timeout_ns);
int  pipa_hm_present_iosurface(pipa_hm_device_t *dev, const pipa_hm_bo_t *surface_bo);
int  pipa_hm_validate_shader_cache_v3(pipa_hm_device_t *dev, const void *hdr_buf, size_t hdr_len);
int  pipa_hm_plan_gmem_tiles(pipa_hm_device_t *dev, uint32_t fb_w, uint32_t fb_h, uint32_t cpp,
                             uint32_t *tile_w_out, uint32_t *tile_h_out,
                             uint32_t *tiles_x_out, uint32_t *tiles_y_out,
                             uint32_t *gmem_bytes_out);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_HAKIOS_METAL_H
