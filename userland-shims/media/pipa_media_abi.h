// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared kernel <-> userspace IOUserClient ABI for Xiaomi Pad 6 (pipa) hardware media bridges:
//   - PipaVenus (SM8250 Venus Iris2 H.264/HEVC/VP9 decode bridge -> macOS VideoToolbox shim)
//   - PipaCamera (SM8250 CAMSS OV13B10 13MP rear / Hi-846 8MP front -> macOS CoreMediaIO Extension)
#ifndef PIPA_MEDIA_ABI_H
#define PIPA_MEDIA_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIPA_MEDIA_ABI_VERSION          1u

// PipaVenusUserClient selectors (service name: "PipaVenus").
#define PIPA_VENUS_SEL_QUERY_CAPS       0x01u
#define PIPA_VENUS_SEL_OPEN_SESSION     0x02u
#define PIPA_VENUS_SEL_SUBMIT_BITSTREAM 0x03u
#define PIPA_VENUS_SEL_DEQUEUE_FRAME    0x04u
#define PIPA_VENUS_SEL_CLOSE_SESSION    0x05u

// Codec bitmask (mirrors Venus Iris2 HFI v6xx/v4 capabilities).
#define PIPA_VENUS_CODEC_H264           (1u << 0)
#define PIPA_VENUS_CODEC_HEVC           (1u << 1)
#define PIPA_VENUS_CODEC_VP9            (1u << 2)
#define PIPA_VENUS_MAX_WIDTH            3840u
#define PIPA_VENUS_MAX_HEIGHT           2160u
#define PIPA_VENUS_MAX_BITSTREAM_BYTES  (4u * 1024u * 1024u)

struct pipa_venus_caps {
    uint32_t abi_version;
    uint32_t hfi_ready;
    uint32_t codec_mask;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t max_sessions;
};

struct pipa_venus_submit_req {
    uint32_t session_id;
    uint32_t codec_bit;
    uint32_t width;
    uint32_t height;
    uint32_t payload_bytes;
    uint32_t flags;
    uint64_t pts_us;
};

struct pipa_venus_frame_desc {
    uint32_t session_id;
    uint32_t iosurface_id;
    uint32_t width;
    uint32_t height;
    uint32_t stride_bytes;
    uint32_t pixel_format;  // '420v' = 0x34323076 (NV12)
    uint64_t pts_us;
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

static inline int pipa_venus_validate_submit(const struct pipa_venus_submit_req *req,
                                             const struct pipa_venus_caps *caps) {
    if (!req || !caps) return -1;
    if (caps->abi_version != PIPA_MEDIA_ABI_VERSION || !caps->hfi_ready) return -2;
    if ((req->codec_bit & caps->codec_mask) == 0u) return -3;
    if (req->width == 0u || req->height == 0u ||
        req->width > caps->max_width || req->height > caps->max_height) return -4;
    if (req->payload_bytes == 0u || req->payload_bytes > PIPA_VENUS_MAX_BITSTREAM_BYTES) return -5;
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
