/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * PipaOv13b10Tables.h - OmniVision OV13B10 init/mode register tables extracted from
 * UniXNU/FuxiCamera (QcomCamFuxiTables.h) with pure-C11 helpers for STREAM_ON/OFF,
 * exposure (0x3500..0x3502), and analog gain (0x3508..0x3509).
 */
#ifndef PIPA_OV13B10_TABLES_H
#define PIPA_OV13B10_TABLES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__APPLE__)
#define PIPA_CAM_FW_SECTION __attribute__((section("__DATA,__firmware")))
#else
#define PIPA_CAM_FW_SECTION
#endif

struct pipa_cam_sensor_reg {
    uint16_t addr;
    uint16_t val;
    uint8_t  width; /* 1 = 8-bit value, 2 = 16-bit big-endian value */
};

#define PIPA_OV13B10_INIT_REG_COUNT 130U
#define PIPA_OV13B10_MODE_REG_COUNT 52U

#define PIPA_OV13B10_REG_STREAM_CTRL 0x0100U
#define PIPA_OV13B10_REG_EXP_H       0x3500U
#define PIPA_OV13B10_REG_EXP_M       0x3501U
#define PIPA_OV13B10_REG_EXP_L       0x3502U
#define PIPA_OV13B10_REG_GAIN_H      0x3508U
#define PIPA_OV13B10_REG_GAIN_L      0x3509U

#define PIPA_OV13B10_EXP_MAX_LINES   0x000FFFFFU
#define PIPA_OV13B10_GAIN_MAX_REG    0x1FFFU

#define PIPA_OV13B10_MODE_WIDTH      2000U
#define PIPA_OV13B10_MODE_HEIGHT     1500U

static const struct pipa_cam_sensor_reg kPipaOv13b10InitRegs[PIPA_OV13B10_INIT_REG_COUNT] PIPA_CAM_FW_SECTION = {
    { 0x0103U, 0x0001U, 1U }, { 0x0303U, 0x0004U, 1U }, { 0x0305U, 0x00AFU, 1U }, { 0x0321U, 0x0000U, 1U },
    { 0x0323U, 0x0002U, 1U }, { 0x0324U, 0x0001U, 1U }, { 0x0325U, 0x0018U, 1U }, { 0x0326U, 0x0081U, 1U },
    { 0x0327U, 0x0004U, 1U }, { 0x3011U, 0x007CU, 1U }, { 0x3012U, 0x0007U, 1U }, { 0x3013U, 0x0032U, 1U },
    { 0x3107U, 0x0023U, 1U }, { 0x3501U, 0x000CU, 1U }, { 0x3502U, 0x0010U, 1U }, { 0x3504U, 0x0008U, 1U },
    { 0x3508U, 0x0007U, 1U }, { 0x3509U, 0x00C0U, 1U }, { 0x3600U, 0x0016U, 1U }, { 0x3601U, 0x0054U, 1U },
    { 0x3612U, 0x004EU, 1U }, { 0x3620U, 0x0000U, 1U }, { 0x3621U, 0x0068U, 1U }, { 0x3622U, 0x0066U, 1U },
    { 0x3623U, 0x0003U, 1U }, { 0x3662U, 0x0092U, 1U }, { 0x3666U, 0x00BBU, 1U }, { 0x3667U, 0x0044U, 1U },
    { 0x366EU, 0x00FFU, 1U }, { 0x366FU, 0x00F3U, 1U }, { 0x3675U, 0x0044U, 1U }, { 0x3676U, 0x0000U, 1U },
    { 0x367FU, 0x00E9U, 1U }, { 0x3681U, 0x0032U, 1U }, { 0x3682U, 0x001FU, 1U }, { 0x3683U, 0x000BU, 1U },
    { 0x3684U, 0x000BU, 1U }, { 0x3704U, 0x000FU, 1U }, { 0x3706U, 0x0040U, 1U }, { 0x3708U, 0x003BU, 1U },
    { 0x3709U, 0x0072U, 1U }, { 0x370BU, 0x00A2U, 1U }, { 0x3714U, 0x0024U, 1U }, { 0x371AU, 0x003EU, 1U },
    { 0x3725U, 0x0042U, 1U }, { 0x3739U, 0x0012U, 1U }, { 0x3767U, 0x0000U, 1U }, { 0x377AU, 0x000DU, 1U },
    { 0x3789U, 0x0018U, 1U }, { 0x3790U, 0x0040U, 1U }, { 0x3791U, 0x00A2U, 1U }, { 0x37C2U, 0x0004U, 1U },
    { 0x37C3U, 0x00F1U, 1U }, { 0x37D9U, 0x000CU, 1U }, { 0x37DAU, 0x0002U, 1U }, { 0x37DCU, 0x0002U, 1U },
    { 0x37E1U, 0x0004U, 1U }, { 0x37E2U, 0x000AU, 1U }, { 0x3800U, 0x0000U, 1U }, { 0x3801U, 0x0000U, 1U },
    { 0x3802U, 0x0000U, 1U }, { 0x3803U, 0x0008U, 1U }, { 0x3804U, 0x0010U, 1U }, { 0x3805U, 0x008FU, 1U },
    { 0x3806U, 0x000CU, 1U }, { 0x3807U, 0x0047U, 1U }, { 0x3808U, 0x0010U, 1U }, { 0x3809U, 0x0040U, 1U },
    { 0x380AU, 0x000CU, 1U }, { 0x380BU, 0x0030U, 1U }, { 0x380CU, 0x0004U, 1U }, { 0x380DU, 0x0098U, 1U },
    { 0x380EU, 0x000DU, 1U }, { 0x380FU, 0x0048U, 1U }, { 0x3811U, 0x0027U, 1U }, { 0x3813U, 0x0008U, 1U },
    { 0x3814U, 0x0001U, 1U }, { 0x3815U, 0x0001U, 1U }, { 0x3816U, 0x0001U, 1U }, { 0x3817U, 0x0001U, 1U },
    { 0x381FU, 0x0008U, 1U }, { 0x3820U, 0x0088U, 1U }, { 0x3821U, 0x0000U, 1U }, { 0x3822U, 0x0014U, 1U },
    { 0x3823U, 0x0018U, 1U }, { 0x3827U, 0x0001U, 1U }, { 0x382EU, 0x00E6U, 1U }, { 0x3C80U, 0x0000U, 1U },
    { 0x3C87U, 0x0001U, 1U }, { 0x3C8CU, 0x0019U, 1U }, { 0x3C8DU, 0x001CU, 1U }, { 0x3CA0U, 0x0000U, 1U },
    { 0x3CA1U, 0x0000U, 1U }, { 0x3CA2U, 0x0000U, 1U }, { 0x3CA3U, 0x0000U, 1U }, { 0x3CA4U, 0x0050U, 1U },
    { 0x3CA5U, 0x0011U, 1U }, { 0x3CA6U, 0x0001U, 1U }, { 0x3CA7U, 0x0000U, 1U }, { 0x3CA8U, 0x0000U, 1U },
    { 0x4008U, 0x0002U, 1U }, { 0x4009U, 0x000FU, 1U }, { 0x400AU, 0x0001U, 1U }, { 0x400BU, 0x0019U, 1U },
    { 0x4011U, 0x0021U, 1U }, { 0x4017U, 0x0008U, 1U }, { 0x4019U, 0x0004U, 1U }, { 0x401AU, 0x0058U, 1U },
    { 0x4032U, 0x001EU, 1U }, { 0x4050U, 0x0002U, 1U }, { 0x4051U, 0x0009U, 1U }, { 0x405EU, 0x0000U, 1U },
    { 0x4066U, 0x0002U, 1U }, { 0x4501U, 0x0000U, 1U }, { 0x4502U, 0x0010U, 1U }, { 0x4505U, 0x0000U, 1U },
    { 0x4800U, 0x0064U, 1U }, { 0x481BU, 0x003EU, 1U }, { 0x481FU, 0x0030U, 1U }, { 0x4825U, 0x0034U, 1U },
    { 0x4837U, 0x000EU, 1U }, { 0x484BU, 0x0001U, 1U }, { 0x4883U, 0x0002U, 1U }, { 0x5000U, 0x00FFU, 1U },
    { 0x5001U, 0x000FU, 1U }, { 0x5045U, 0x0020U, 1U }, { 0x5046U, 0x0020U, 1U }, { 0x5047U, 0x00A4U, 1U },
    { 0x5048U, 0x0020U, 1U }, { 0x5049U, 0x00A4U, 1U },
};

static const struct pipa_cam_sensor_reg kPipaOv13b10ModeRegs[PIPA_OV13B10_MODE_REG_COUNT] PIPA_CAM_FW_SECTION = {
    { 0x0305U, 0x0058U, 1U }, { 0x3501U, 0x0006U, 1U }, { 0x3502U, 0x0010U, 1U }, { 0x3662U, 0x0088U, 1U },
    { 0x3714U, 0x0028U, 1U }, { 0x371AU, 0x003EU, 1U }, { 0x3739U, 0x0010U, 1U }, { 0x37C2U, 0x0014U, 1U },
    { 0x37D9U, 0x0006U, 1U }, { 0x37E2U, 0x000CU, 1U }, { 0x37E4U, 0x0000U, 1U }, { 0x3800U, 0x0000U, 1U },
    { 0x3801U, 0x0000U, 1U }, { 0x3802U, 0x0000U, 1U }, { 0x3803U, 0x0008U, 1U }, { 0x3804U, 0x0010U, 1U },
    { 0x3805U, 0x008FU, 1U }, { 0x3806U, 0x000CU, 1U }, { 0x3807U, 0x0047U, 1U }, { 0x3808U, 0x0007U, 1U },
    { 0x3809U, 0x00D0U, 1U }, { 0x380AU, 0x0005U, 1U }, { 0x380BU, 0x00DCU, 1U }, { 0x380CU, 0x0004U, 1U },
    { 0x380DU, 0x0098U, 1U }, { 0x380EU, 0x0006U, 1U }, { 0x380FU, 0x0033U, 1U }, { 0x3810U, 0x0000U, 1U },
    { 0x3811U, 0x003BU, 1U }, { 0x3812U, 0x0000U, 1U }, { 0x3813U, 0x0022U, 1U }, { 0x3814U, 0x0003U, 1U },
    { 0x3815U, 0x0001U, 1U }, { 0x3816U, 0x0003U, 1U }, { 0x3817U, 0x0001U, 1U }, { 0x3820U, 0x008BU, 1U },
    { 0x3C8CU, 0x0018U, 1U }, { 0x4008U, 0x0000U, 1U }, { 0x4009U, 0x0005U, 1U }, { 0x4050U, 0x0000U, 1U },
    { 0x4051U, 0x0005U, 1U }, { 0x4501U, 0x0008U, 1U }, { 0x4505U, 0x0004U, 1U }, { 0x4837U, 0x001DU, 1U },
    { 0x5000U, 0x00FDU, 1U }, { 0x5001U, 0x000DU, 1U }, { 0x0327U, 0x0004U, 1U }, { 0x3621U, 0x0068U, 1U },
    { 0x3622U, 0x0066U, 1U }, { 0x3623U, 0x0003U, 1U }, { 0x3F02U, 0x000FU, 1U }, { 0x3F03U, 0x0000U, 1U },
};

static inline struct pipa_cam_sensor_reg pipa_ov13b10_stream_on_reg(void)
{
    struct pipa_cam_sensor_reg r = { PIPA_OV13B10_REG_STREAM_CTRL, 0x0001U, 1U };
    return r;
}

static inline struct pipa_cam_sensor_reg pipa_ov13b10_stream_off_reg(void)
{
    struct pipa_cam_sensor_reg r = { PIPA_OV13B10_REG_STREAM_CTRL, 0x0000U, 1U };
    return r;
}

/* Encode OV13B10 20-bit exposure line count into 0x3500..0x3502 */
static inline void pipa_ov13b10_encode_exposure(uint32_t lines,
                                                struct pipa_cam_sensor_reg out[3])
{
    if (lines < 1U) lines = 1U;
    if (lines > PIPA_OV13B10_EXP_MAX_LINES) lines = PIPA_OV13B10_EXP_MAX_LINES;
    out[0].addr = PIPA_OV13B10_REG_EXP_H;
    out[0].val  = (uint16_t)((lines >> 16) & 0x0FU);
    out[0].width = 1U;
    out[1].addr = PIPA_OV13B10_REG_EXP_M;
    out[1].val  = (uint16_t)((lines >> 8) & 0xFFU);
    out[1].width = 1U;
    out[2].addr = PIPA_OV13B10_REG_EXP_L;
    out[2].val  = (uint16_t)(lines & 0xFFU);
    out[2].width = 1U;
}

/* Encode OV13B10 analog gain register (13-bit) into 0x3508..0x3509 */
static inline void pipa_ov13b10_encode_gain(uint16_t gain_reg,
                                            struct pipa_cam_sensor_reg out[2])
{
    if (gain_reg > PIPA_OV13B10_GAIN_MAX_REG) gain_reg = PIPA_OV13B10_GAIN_MAX_REG;
    out[0].addr = PIPA_OV13B10_REG_GAIN_H;
    out[0].val  = (uint16_t)((gain_reg >> 8) & 0x1FU);
    out[0].width = 1U;
    out[1].addr = PIPA_OV13B10_REG_GAIN_L;
    out[1].val  = (uint16_t)(gain_reg & 0xFFU);
    out[1].width = 1U;
}

#ifdef __cplusplus
}
#endif

#endif /* PIPA_OV13B10_TABLES_H */
