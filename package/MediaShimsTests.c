// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "../userland-shims/media/pipa_media_abi.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    struct pipa_venus_caps caps = {
        .abi_version = PIPA_MEDIA_ABI_VERSION,
        .hfi_ready = 1u,
        .codec_mask = PIPA_VENUS_CODEC_H264 | PIPA_VENUS_CODEC_HEVC | PIPA_VENUS_CODEC_VP9,
        .max_width = PIPA_VENUS_MAX_WIDTH,
        .max_height = PIPA_VENUS_MAX_HEIGHT,
        .max_sessions = 4u,
    };
    struct pipa_venus_submit_req vreq = {
        .session_id = 1u,
        .codec_bit = PIPA_VENUS_CODEC_HEVC,
        .width = 1920u,
        .height = 1080u,
        .payload_bytes = 65536u,
        .flags = 0u,
        .pts_us = 33333ULL,
    };
    assert(pipa_venus_validate_submit(&vreq, &caps) == 0);

    vreq.width = 8192u;
    assert(pipa_venus_validate_submit(&vreq, &caps) == -4);
    vreq.width = 1920u;
    caps.hfi_ready = 0u;
    assert(pipa_venus_validate_submit(&vreq, &caps) == -2);

    struct pipa_cam_sensor_info rear = {
        .sensor_id = PIPA_CAM_SENSOR_REAR_OV13B10,
        .max_width = 4208u,
        .max_height = 3120u,
        .max_fps = 30u,
        .active = 1u,
    };
    struct pipa_cam_stream_req creq = {
        .sensor_id = PIPA_CAM_SENSOR_REAR_OV13B10,
        .width = 1920u,
        .height = 1080u,
        .fps = 30u,
        .pixel_format = 0x34323076u,
    };
    assert(pipa_cam_validate_stream(&creq, &rear) == 0);
    creq.fps = 60u;
    assert(pipa_cam_validate_stream(&creq, &rear) == -4);

    puts("PASS: MediaShimsTests");
    return 0;
}
