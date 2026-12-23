/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * PipaCamIspTests.c - Host C11 unit tests for PipaCamIsp.h.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "PipaCamIsp.h"

static void fill_raw10_bayer(uint8_t *buf, uint32_t w, uint32_t h, uint32_t stride,
                             uint16_t p00, uint16_t p01, uint16_t p10, uint16_t p11)
{
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = buf + (size_t)y * stride;
        uint16_t even_v = (y & 1U) ? p10 : p00;
        uint16_t odd_v  = (y & 1U) ? p11 : p01;
        for (uint32_t x = 0; x < w; x += 4U) {
            pipa_cam_raw10_pack4(row + (x >> 2) * 5U, even_v, odd_v, even_v, odd_v);
        }
    }
}

static void test_sizes_and_gamma(void)
{
    assert(pipa_cam_nv12_bytes(0, 100) == 0U);
    assert(pipa_cam_nv12_bytes(100, 0) == 0U);
    assert(pipa_cam_nv12_bytes(101, 100) == 0U);
    assert(pipa_cam_nv12_bytes(100, 101) == 0U);
    assert(pipa_cam_nv12_bytes(640, 480) == 640U * 480U * 3U / 2U);

    assert(pipa_cam_yuy2_bytes(0, 100) == 0U);
    assert(pipa_cam_yuy2_bytes(100, 0) == 0U);
    assert(pipa_cam_yuy2_bytes(101, 100) == 0U);
    assert(pipa_cam_yuy2_bytes(100, 101) == 100U * 101U * 2U);
    assert(pipa_cam_yuy2_bytes(640, 480) == 640U * 480U * 2U);

    const uint8_t *lut = pipa_cam_gamma_lut();
    assert(lut != NULL);
    assert(lut[0] == 0U);
    assert(lut[255] == 255U);
    assert(lut[64] > 64U); /* gamma 2.2 lifts mid-shadows */
    for (int i = 1; i < 256; i++) {
        assert(lut[i] >= lut[i - 1]);
    }
}

static void test_raw10_pack_unpack(void)
{
    const uint16_t vals[8] = { 0U, 1U, 2U, 3U, 511U, 512U, 1020U, 1023U };
    uint8_t row[10] = {0};
    pipa_cam_raw10_pack4(row + 0, vals[0], vals[1], vals[2], vals[3]);
    pipa_cam_raw10_pack4(row + 5, vals[4], vals[5], vals[6], vals[7]);
    for (uint32_t x = 0; x < 8U; x++) {
        assert(pipa_cam_raw10_px10(row, x) == vals[x]);
        assert(pipa_cam_raw10_px8(row, x) == (uint8_t)(vals[x] >> 2));
    }
}

static void test_debayer_errors(void)
{
    uint8_t raw[64] = {0};
    uint8_t dst[256] = {0};
    assert(pipa_cam_debayer_raw10_to_nv12(NULL, 8, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, 8, 8, 10, PIPA_CAM_BAYER_RGGB, NULL, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, 2, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, 8, 8, 9,  PIPA_CAM_BAYER_RGGB, dst, 4, 4) == -2);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, 8, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 3, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, 8, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 4, 3) < 0);

    assert(pipa_cam_debayer_raw10_to_yuy2(NULL, 8, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, 8, 8, 10, PIPA_CAM_BAYER_RGGB, NULL, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, 8, 2, 10, PIPA_CAM_BAYER_RGGB, dst, 4, 4) < 0);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, 8, 8, 9,  PIPA_CAM_BAYER_RGGB, dst, 4, 4) == -2);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, 8, 8, 10, PIPA_CAM_BAYER_RGGB, dst, 3, 4) < 0);
}

static void test_debayer_black_and_gray(void)
{
    const uint32_t rw = 16U, rh = 16U, stride = 20U;
    const uint32_t dw = 8U, dh = 8U;
    uint8_t raw[16U * 20U];
    uint8_t nv12[8U * 8U * 3U / 2U];
    uint8_t yuy2[8U * 8U * 2U];

    /* Below black level (10-bit 40 -> 8-bit 10 < 16) */
    fill_raw10_bayer(raw, rw, rh, stride, 40U, 40U, 40U, 40U);
    assert(pipa_cam_debayer_raw10_to_nv12(raw, rw, rh, stride, PIPA_CAM_BAYER_BGGR, nv12, dw, dh) == 0);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, rw, rh, stride, PIPA_CAM_BAYER_BGGR, yuy2, dw, dh) == 0);
    for (uint32_t i = 0; i < dw * dh; i++) {
        assert(nv12[i] == 16U);
    }
    for (uint32_t i = 0; i < (dw * dh) / 2U; i++) {
        assert(nv12[dw * dh + i] == 128U);
    }
    for (uint32_t i = 0; i < dw * dh * 2U; i += 4U) {
        assert(yuy2[i + 0] == 16U && yuy2[i + 1] == 128U &&
               yuy2[i + 2] == 16U && yuy2[i + 3] == 128U);
    }

    /* Uniform gray above black level across all 4 Bayer patterns */
    fill_raw10_bayer(raw, rw, rh, stride, 320U, 320U, 320U, 320U);
    const PipaCamBayerFmt fmts[4] = {
        PIPA_CAM_BAYER_RGGB, PIPA_CAM_BAYER_BGGR, PIPA_CAM_BAYER_GRBG, PIPA_CAM_BAYER_GBRG
    };
    for (int f = 0; f < 4; f++) {
        memset(nv12, 0, sizeof(nv12));
        memset(yuy2, 0, sizeof(yuy2));
        assert(pipa_cam_debayer_raw10_to_nv12(raw, rw, rh, stride, fmts[f], nv12, dw, dh) == 0);
        assert(pipa_cam_debayer_raw10_to_yuy2(raw, rw, rh, stride, fmts[f], yuy2, dw, dh) == 0);
        assert(nv12[0] > 16U && nv12[0] <= 235U);
        assert(nv12[dw * dh + 0] >= 127U && nv12[dw * dh + 0] <= 129U);
        assert(nv12[dw * dh + 1] >= 127U && nv12[dw * dh + 1] <= 129U);
        /* NV12 and YUY2 luma & chroma match on uniform gray */
        assert(yuy2[0] == nv12[0]);
        assert(yuy2[2] == nv12[0]);
        assert(yuy2[1] == nv12[dw * dh + 0]);
        assert(yuy2[3] == nv12[dw * dh + 1]);
    }
}

static void test_debayer_color_channels(void)
{
    const uint32_t rw = 16U, rh = 16U, stride = 20U;
    const uint32_t dw = 6U, dh = 4U;
    uint8_t raw[16U * 20U];
    uint8_t yuy2[6U * 4U * 2U];

    /* BGGR: p00=B, p01=G, p10=G, p11=R. Strong red -> V > 128, U < 128. */
    fill_raw10_bayer(raw, rw, rh, stride, 80U, 100U, 100U, 600U);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, rw, rh, stride, PIPA_CAM_BAYER_BGGR, yuy2, dw, dh) == 0);
    assert(yuy2[3] > 128U); /* V (Cr) positive for red */
    assert(yuy2[1] < 128U); /* U (Cb) negative for red */

    /* BGGR strong blue -> U > 128, V < 128. */
    fill_raw10_bayer(raw, rw, rh, stride, 600U, 100U, 100U, 80U);
    assert(pipa_cam_debayer_raw10_to_yuy2(raw, rw, rh, stride, PIPA_CAM_BAYER_BGGR, yuy2, dw, dh) == 0);
    assert(yuy2[1] > 128U); /* U (Cb) positive for blue */
    assert(yuy2[3] < 128U); /* V (Cr) negative for blue */
}

int main(void)
{
    test_sizes_and_gamma();
    test_raw10_pack_unpack();
    test_debayer_errors();
    test_debayer_black_and_gray();
    test_debayer_color_channels();
    printf("PASS: PipaCamIsp (sizes, gamma LUT, RAW10 pack/unpack, error checks, NV12/YUY2 debayer)\n");
    return 0;
}
