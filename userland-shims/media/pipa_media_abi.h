// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared kernel <-> userspace IOUserClient ABI for Xiaomi Pad 6 (pipa) hardware media bridges:
//   - PipaVenus (SM8250 Venus Iris2 / HFI Gen1 decode/encode bridge -> macOS VideoToolbox VtHost shim)
//   - PipaCamera (SM8250 CAMSS OV13B10 13MP rear / Hi-846 8MP front -> macOS CoreMediaIO Extension)
//
// Unified ABI v2: linear NV12/P010 only (NO UBWC 4.0), 4 KiB page alignment, DMA < 0xe0000000,
// SM8250 secure CP layout size 0x25800000.
#ifndef PIPA_MEDIA_ABI_H
#define PIPA_MEDIA_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIPA_MEDIA_ABI_VERSION          2u

// Unified PipaVenusUserClient IOConnectCallMethod selectors (service name: "PipaVenus").
enum pipa_venus_uc_selector {
    PIPA_VENUS_UC_GET_CAPS          = 0,
    PIPA_VENUS_UC_CREATE_SESSION    = 1,
    PIPA_VENUS_UC_CONFIGURE_SESSION = 2,
    PIPA_VENUS_UC_SUBMIT_INPUT      = 3,
    PIPA_VENUS_UC_SUBMIT_OUTPUT     = 4,
    PIPA_VENUS_UC_POLL_COMPLETION   = 5,
    PIPA_VENUS_UC_FLUSH_SESSION     = 6,
    PIPA_VENUS_UC_DESTROY_SESSION   = 7,
    PIPA_VENUS_UC_SELECTOR_COUNT    = 8
};

// Session domains (mirrors HFI_SESSION_TYPE_*).
#define PIPA_VENUS_DOMAIN_ENC           1u
#define PIPA_VENUS_DOMAIN_DEC           2u

// Codec bitmask (mirrors Venus Iris2 HFI v6xx/v4 capabilities).
#define PIPA_VENUS_CODEC_H264           (1u << 0)
#define PIPA_VENUS_CODEC_HEVC           (1u << 1)
#define PIPA_VENUS_CODEC_VP9            (1u << 2)
#define PIPA_VENUS_CODEC_VP8            (1u << 3)

// Linear pixel formats ONLY (NO UBWC 4.0 / compressed surfaces).
#define PIPA_VENUS_PIXFMT_NV12          0x34323076u  // '420v' linear 8-bit NV12 (128B stride, 32L height)
#define PIPA_VENUS_PIXFMT_P010          0x78343230u  // 'x420' linear 10-bit P010 (256B stride, 32L height)

// Hardware limits & capability flags (SM8250 Venus Iris2 / Gen1).
#define PIPA_VENUS_PAGE_SIZE            4096u
#define PIPA_VENUS_MAX_WIDTH            4096u
#define PIPA_VENUS_MAX_HEIGHT           2304u
#define PIPA_VENUS_MIN_DIM              64u
#define PIPA_VENUS_MAX_FPS              240u
#define PIPA_VENUS_MAX_SESSIONS         16u
#define PIPA_VENUS_MAX_BITSTREAM_BYTES  (4u * 1024u * 1024u)
#define PIPA_VENUS_DMA_ADDR_LIMIT       0xe0000000ULL
#define PIPA_VENUS_CP_SIZE              0x25800000ULL
#define PIPA_VENUS_CAP_LINEAR_ONLY      (1u << 0)    // Linear NV12/P010 only; UBWC 4.0 disabled
#define PIPA_VENUS_CAP_P010_LINEAR      (1u << 1)    // 10-bit linear P010 supported

// Buffer & flush flags (mirrors HFI_BUFFERFLAG_* / HFI_FLUSH_*).
#define PIPA_VENUS_FLAG_EOS             0x00000001u
#define PIPA_VENUS_FLAG_ENDOFFRAME      0x00000010u
#define PIPA_VENUS_FLAG_SYNCFRAME       0x00000020u
#define PIPA_VENUS_FLAG_CODECCONFIG     0x00000080u

#define PIPA_VENUS_FLUSH_INPUT          0x01000001u
#define PIPA_VENUS_FLUSH_OUTPUT         0x01000002u
#define PIPA_VENUS_FLUSH_ALL            0x01000004u

// GET_CAPS output (selector 0, 64 B).
struct pipa_venus_caps {
    uint32_t abi_version;
    uint32_t hw_version;
    uint32_t hfi_ready;
    uint32_t codec_mask_dec;
    uint32_t codec_mask_enc;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t max_sessions;
    uint32_t max_load_mbps;
    uint32_t flags;
    uint64_t dma_limit;
    uint64_t cp_size;
    uint64_t reserved;
};

// CREATE_SESSION input/output (selector 1).
struct pipa_venus_create_req {
    uint32_t domain;
    uint32_t codec_bit;
};

struct pipa_venus_create_resp {
    uint32_t session_id;
    uint32_t reserved;
};

// CONFIGURE_SESSION input/output (selector 2).
struct pipa_venus_config_req {
    uint32_t session_id;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t pixel_format;
};

struct pipa_venus_config_resp {
    uint32_t y_stride;
    uint32_t y_scanlines;
    uint32_t uv_offset;
    uint32_t total_bytes;
    uint32_t opp_hz;
    uint32_t pixel_format;
};

// SUBMIT_INPUT input (selector 3).
struct pipa_venus_submit_req {
    uint32_t session_id;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t flags;
    uint32_t tag;
    uint32_t reserved;
    uint64_t dma_addr;
    uint64_t pts_us;
};

// SUBMIT_OUTPUT input (selector 4).
struct pipa_venus_output_req {
    uint32_t session_id;
    uint32_t alloc_len;
    uint32_t tag;
    uint32_t reserved;
    uint64_t dma_addr;
};

// POLL_COMPLETION output (selector 5).
struct pipa_venus_completion {
    uint32_t pkt_type;
    uint32_t session_id;
    uint32_t tag;
    uint32_t filled_len;
    uint32_t error_type;
    uint32_t flags;
    uint64_t pts_us;
};

// FLUSH_SESSION input (selector 6).
struct pipa_venus_flush_req {
    uint32_t session_id;
    uint32_t flush_type;
};

// DESTROY_SESSION input (selector 7).
struct pipa_venus_destroy_req {
    uint32_t session_id;
    uint32_t reserved;
};

// PipaCameraUserClient selectors (service name: "PipaCamera").
#define PIPA_CAM_SEL_ENUM_SENSORS       0x10u
#define PIPA_CAM_SEL_START_STREAM       0x11u
#define PIPA_CAM_SEL_DEQUEUE_FRAME      0x12u
#define PIPA_CAM_SEL_STOP_STREAM        0x13u

#define PIPA_CAM_SENSOR_REAR_OV13B10    0u  // 4208x3120 max (13 MP)
#define PIPA_CAM_SENSOR_FRONT_HI846     1u  // 3264x2448 max (8 MP)
#define PIPA_CAM_SENSOR_COUNT           2u

struct pipa_cam_sensor_info {
    uint32_t sensor_id;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t max_fps;
    uint32_t active;
};

struct pipa_cam_stream_req {
    uint32_t sensor_id;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t pixel_format;  // '420v' or 'BGRA'
};

// Shared ABI validation helpers (zero UBWC, 4 KiB pages, DMA < 0xe0000000, CP size == 0x25800000).
static inline int pipa_venus_dma_ok(uint64_t dma_addr, uint64_t bytes) {
    if (bytes == 0u || dma_addr >= PIPA_VENUS_DMA_ADDR_LIMIT) return 0;
    if (bytes > PIPA_VENUS_DMA_ADDR_LIMIT - dma_addr) return 0;
    return 1;
}

static inline int pipa_venus_pixfmt_is_linear(uint32_t fmt) {
    return fmt == PIPA_VENUS_PIXFMT_NV12 || fmt == PIPA_VENUS_PIXFMT_P010;
}

static inline int pipa_venus_validate_caps(const struct pipa_venus_caps *caps) {
    if (!caps) return -1;
    if (caps->abi_version != PIPA_MEDIA_ABI_VERSION || !caps->hfi_ready) return -2;
    if ((caps->flags & PIPA_VENUS_CAP_LINEAR_ONLY) == 0u) return -3;
    if (caps->dma_limit != PIPA_VENUS_DMA_ADDR_LIMIT || caps->cp_size != PIPA_VENUS_CP_SIZE) return -4;
    return 0;
}

static inline int pipa_venus_validate_create(const struct pipa_venus_create_req *req,
                                             const struct pipa_venus_caps *caps) {
    int rc = pipa_venus_validate_caps(caps);
    if (rc != 0) return rc;
    if (!req) return -1;
    uint32_t mask = (req->domain == PIPA_VENUS_DOMAIN_DEC) ? caps->codec_mask_dec :
                    (req->domain == PIPA_VENUS_DOMAIN_ENC) ? caps->codec_mask_enc : 0u;
    if (mask == 0u || req->codec_bit == 0u || (req->codec_bit & (req->codec_bit - 1u)) != 0u ||
        (req->codec_bit & mask) == 0u) {
        return -5;
    }
    return 0;
}

static inline int pipa_venus_validate_config(const struct pipa_venus_config_req *req,
                                             const struct pipa_venus_caps *caps) {
    int rc = pipa_venus_validate_caps(caps);
    if (rc != 0) return rc;
    if (!req || req->session_id == 0u) return -1;
    if (req->width < PIPA_VENUS_MIN_DIM || req->height < PIPA_VENUS_MIN_DIM ||
        req->width > caps->max_width || req->height > caps->max_height) {
        return -5;
    }
    if (req->fps == 0u || req->fps > PIPA_VENUS_MAX_FPS) return -6;
    if (!pipa_venus_pixfmt_is_linear(req->pixel_format)) return -7;
    if (req->pixel_format == PIPA_VENUS_PIXFMT_P010 && !(caps->flags & PIPA_VENUS_CAP_P010_LINEAR)) return -7;
    return 0;
}

static inline int pipa_venus_validate_submit(const struct pipa_venus_submit_req *req,
                                             const struct pipa_venus_caps *caps) {
    int rc = pipa_venus_validate_caps(caps);
    if (rc != 0) return rc;
    if (!req || req->session_id == 0u) return -1;
    if (req->alloc_len == 0u || req->alloc_len > PIPA_VENUS_MAX_BITSTREAM_BYTES ||
        req->filled_len > req->alloc_len) {
        return -5;
    }
    if (!pipa_venus_dma_ok(req->dma_addr, req->alloc_len)) return -6;
    return 0;
}

static inline int pipa_venus_validate_output(const struct pipa_venus_output_req *req,
                                             const struct pipa_venus_caps *caps) {
    int rc = pipa_venus_validate_caps(caps);
    if (rc != 0) return rc;
    if (!req || req->session_id == 0u) return -1;
    if (req->alloc_len == 0u || (req->alloc_len & (PIPA_VENUS_PAGE_SIZE - 1u)) != 0u) return -5;
    if (!pipa_venus_dma_ok(req->dma_addr, req->alloc_len)) return -6;
    return 0;
}

static inline int pipa_cam_validate_stream(const struct pipa_cam_stream_req *req,
                                           const struct pipa_cam_sensor_info *info) {
    if (!req || !info) return -1;
    if (req->sensor_id >= PIPA_CAM_SENSOR_COUNT || req->sensor_id != info->sensor_id) return -2;
    if (req->width == 0u || req->height == 0u ||
        req->width > info->max_width || req->height > info->max_height) return -3;
    if (req->fps == 0u || req->fps > info->max_fps) return -4;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_MEDIA_ABI_H
