/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host-side C11 tests for pipa's full-duplex UniXNU audio stack:
 *   - ShengAudioAbi.h v2 control/trace/fault page bounds
 *   - ShengAudioClient.h multi-client output/input direction refcounting
 *   - hal/ShengAudioVolume.h 16-step perceptual speaker curve & TPDF dither
 *   - hal/ShengAudioMic.h decoupled capture latency, gain curve, ring wrap & miss detection
 *   - AprWindow.h RX/TX dual-slice buffer bounds within the 64 KiB APR SMMU window */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ShengAudioAbi.h"
#include "ShengAudioClient.h"
#include "AprWindow.h"
#include "../hal/ShengAudioMic.h"
#include "../hal/ShengAudioVolume.h"

static uint32_t g_req_calls[4];
static int mock_request(uint32_t selector) {
    if (selector > ShengAudioStopInput) return -1;
    g_req_calls[selector]++;
    return 0;
}

static void test_abi_v2(void) {
    assert(SHENG_AUDIO_VERSION == 2u);
    assert(SHENG_AUDIO_RATE == 48000u);
    assert(SHENG_AUDIO_OUT_CHANNELS == 2u);
    assert(SHENG_AUDIO_IN_CHANNELS == 1u);
    assert(SHENG_AUDIO_PERIOD_FRAMES == 480u);
    assert(SHENG_AUDIO_FAULT_OFFSET == 3648u);
    assert(SHENG_AUDIO_TRACE_OFFSET + sizeof(ShengAudioTrace) <= SHENG_AUDIO_FAULT_OFFSET);
    assert(SHENG_AUDIO_FAULT_OFFSET + sizeof(ShengAudioFault) <= 4096u);
}

static void test_client_refcount(void) {
    memset(g_req_calls, 0, sizeof g_req_calls);
    ShengAudioUsers users = {{0, 0}};
    ShengAudioClient c1 = {0, 0}, c2 = {0, 0};

    /* Two clients start output -> hardware starts once */
    assert(sheng_audio_client_request(&users, &c1, ShengAudioStartOutput, mock_request) == 0);
    assert(sheng_audio_client_request(&users, &c2, ShengAudioStartOutput, mock_request) == 0);
    assert(g_req_calls[ShengAudioStartOutput] == 1u);
    assert(users.users[0] == 2u);

    /* Client 1 also starts input -> input hardware starts once */
    assert(sheng_audio_client_request(&users, &c1, ShengAudioStartInput, mock_request) == 0);
    assert(g_req_calls[ShengAudioStartInput] == 1u);
    assert(users.users[1] == 1u);

    /* Closing client 1 stops input (last input user), keeps output running (c2 active) */
    sheng_audio_client_close(&users, &c1, mock_request);
    assert(g_req_calls[ShengAudioStopInput] == 1u);
    assert(g_req_calls[ShengAudioStopOutput] == 0u);
    assert(users.users[0] == 1u && users.users[1] == 0u);

    /* Closing client 2 stops output */
    sheng_audio_client_close(&users, &c2, mock_request);
    assert(g_req_calls[ShengAudioStopOutput] == 1u);
    assert(users.users[0] == 0u);
}

static void test_volume_curve_and_dither(void) {
    assert(fabsf(sheng_volume_to_db(0.0f) - SHENG_VOLUME_MIN_DB) < 1e-4f);
    assert(fabsf(sheng_volume_to_db(1.0f) - 0.0f) < 1e-4f);
    float prev = sheng_volume_to_db(0.0f);
    for (int i = 1; i <= 16; ++i) {
        float db = sheng_volume_to_db((float)i / 16.0f);
        assert(db > prev);
        assert(db <= 0.0f);
        float rt = sheng_volume_to_scalar(db);
        assert(fabsf(rt - (float)i / 16.0f) < 1e-4f);
        prev = db;
    }
    /* Exact zero silence stays zero even with dither disabled; saturation clamps cleanly */
    assert(sheng_audio_quantize(0.0f, 1u, 0) == 0);
    assert(sheng_audio_quantize(2.0f, 1u, 1) == 32767);
    assert(sheng_audio_quantize(-2.0f, 1u, 1) == -32768);
}

static void test_mic_helpers(void) {
    assert(SHENG_AUDIO_MIC_LATENCY_FRAMES == 960u);   /* 20 ms @ 48 kHz */
    assert(SHENG_AUDIO_MIC_SAFETY_FRAMES == 1920u);   /* 40 ms @ 48 kHz */
    assert(fabsf(sheng_mic_volume_to_db(SHENG_AUDIO_MIC_DEFAULT_SCALAR)) < 1e-4f);
    assert(fabsf(sheng_mic_linear_gain(SHENG_AUDIO_MIC_DEFAULT_SCALAR) - 1.0f) < 1e-4f);
    assert(sheng_mic_linear_gain(0.0f) == 0.0f);

    int16_t ring[8] = {1000, 2000, 3000, 4000, -1000, -2000, -3000, -4000};
    float out[4] = {0};
    /* Wrap-around read starting at sample_time 6 with in_written 10 (no miss) */
    uint32_t miss = sheng_mic_read_frames(ring, 8u, 10u, 1u, 6u, 4u, 1.0f, out);
    assert(miss == 0u);
    assert(fabsf(out[0] - (-3000.0f / 32768.0f)) < 1e-5f);
    assert(fabsf(out[1] - (-4000.0f / 32768.0f)) < 1e-5f);
    assert(fabsf(out[2] - (1000.0f / 32768.0f)) < 1e-5f);
    assert(fabsf(out[3] - (2000.0f / 32768.0f)) < 1e-5f);

    /* Read past in_written reports miss and zero-fills tail */
    miss = sheng_mic_read_frames(ring, 8u, 8u, 1u, 6u, 4u, 1.0f, out);
    assert(miss == 1u);
    assert(out[2] == 0.0f && out[3] == 0.0f);
}

static void test_apr_dual_buffer_layout(void) {
    const uint32_t rx_bytes = 8u * SHENG_AUDIO_PERIOD_FRAMES * SHENG_AUDIO_OUT_CHANNELS * 2u;
    const uint32_t tx_bytes = 8u * SHENG_AUDIO_PERIOD_FRAMES * SHENG_AUDIO_IN_CHANNELS * 2u;
    const uint32_t tx_off = 32768u;
    assert(rx_bytes == 15360u && rx_bytes <= tx_off);
    assert(tx_bytes == 7680u && tx_off + tx_bytes <= 65536u);

    uint64_t tables[APR_WINDOW_TABLES / 8u];
    assert(apr_window_fill(tables, 0x80000000ull, 0x180000000ull, 65536u) == 0);
    assert(tables[APR_WINDOW_BASE >> 30] == ((0x80000000ull + 4096u) | 3u));
}

int main(void) {
    test_abi_v2();
    test_client_refcount();
    test_volume_curve_and_dither();
    test_mic_helpers();
    test_apr_dual_buffer_layout();
    puts("PASS: pipa full-duplex audio (ABI v2, refcount, 16-step volume, WCD9380 mic ring, APR dual-slice)");
    return 0;
}
