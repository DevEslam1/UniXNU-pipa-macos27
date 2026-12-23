// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C11 host unit tests for Xiaomi Pad 6 (pipa, SM8250) Cameras (`CameraBoard.h`).
// Covers MMIO/IRQ/SMMU geometry, TLMM NORTH camera pins, CAMCC RCG/CBCR/GDSC offsets,
// CCI timing & FIFO command/read packing, CSIPHY 3PH v1.0/SM8250 settle-count & lane mask,
// CSID Gen2 full vs lite registers, VFE 480 full vs lite RDI DMA & RAW10 stride math,
// mocked sensor chip-ID reads (OV13B10 0x560d42 & HI846 0x0846), and Stage 4 frame-ring wrap/drop.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "CameraBoard.h"
#include "PipaOv13b10Tables.h"

static void test_mmio_irqs_and_smmu(void) {
    assert(CAM_CAMCC_PHYS == 0x0AD00000ULL && CAM_CAMCC_SIZE == 0x10000ULL);
    assert(CAM_CCI0_PHYS == 0x0AC4F000ULL && CAM_CCI0_SPI == 460U);
    assert(CAM_CCI1_PHYS == 0x0AC50000ULL && CAM_CCI1_SPI == 271U);

    // CSIPHY1 (rear OV13B10) & CSIPHY4 (front HI846)
    assert(CAM_CSIPHY1_PHYS == 0x0AC6C000ULL && CAM_CSIPHY1_SPI == 478U);
    assert(CAM_CSIPHY4_PHYS == 0x0AC72000ULL && CAM_CSIPHY4_SPI == 86U);

    // CSID Gen2 embedded offsets inside VFE0/1 and VFE_LITE0/1 (pipa.dts:32760-32932)
    assert(CAM_CSID0_PHYS == CAM_VFE0_PHYS + 0x1200ULL && CAM_CSID0_SPI == 464U && CAM_VFE0_SPI == 465U);
    assert(CAM_CSID1_PHYS == CAM_VFE1_PHYS + 0x1200ULL && CAM_CSID1_SPI == 466U && CAM_VFE1_SPI == 467U);
    assert(CAM_CSID2_PHYS == CAM_VFE_LITE0_PHYS + 0x0200ULL && CAM_CSID2_SPI == 468U && CAM_VFE_LITE0_SPI == 469U);
    assert(CAM_CSID3_PHYS == CAM_VFE_LITE1_PHYS + 0x0200ULL && CAM_CSID3_SPI == 359U && CAM_VFE_LITE1_SPI == 360U);

    // 8 IFE SMMU stream IDs (sm8250.dtsi:4617-4624)
    assert(CAM_SMMU_IFE_SID_COUNT == 8U);
    assert(CAM_SMMU_SID_MASK == 0x0400U);
    assert(cam_smmu_ife_sids[0] == 0x0800U && cam_smmu_ife_sids[7] == 0x0C41U);
    assert(CAM_ICP_MEM_PHYS == 0x86200000ULL && CAM_ICP_MEM_SIZE == 0x500000ULL);
}

static void test_tlmm_and_camcc(void) {
    // All 10 camera GPIOs live on TLMM NORTH tile (0x0f900000, sm8250.dtsi:5136)
    assert(CAM_TLMM_NORTH_PHYS == 0x0F900000ULL);
    assert(CAM_TLMM_NORTH_PHYS == CAM_TLMM_PHYS + CAM_TLMM_NORTH_OFF);
    assert(cam_tlmm_cfg_off(CAM_GPIO_REAR_VANA_EN) == 31U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_FRONT_VANA_EN) == 84U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_REAR_RESET) == 93U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_REAR_MCLK0) == 94U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_FRONT_MCLK3) == 97U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_CCI0_I2C0_SDA) == 101U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_CCI0_I2C0_SCL) == 102U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_CCI1_I2C1_SDA) == 107U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_CCI1_I2C1_SCL) == 108U * 0x1000U);
    assert(cam_tlmm_cfg_off(CAM_GPIO_FRONT_RESET) == 109U * 0x1000U);
    assert(cam_tlmm_io_off(CAM_GPIO_REAR_RESET) == 93U * 0x1000U + 4U);

    // CCI I2C pin config: pull-up (3), func 1, 4 mA (1), oe 0 -> 3 | (1<<2) | (1<<6) = 0x47
    assert(cam_tlmm_pack_cfg(CAM_TLMM_PULL_UP, CAM_TLMM_FUNC_CCI_I2C, CAM_TLMM_DRV_4MA, 0) == 0x47U);
    // Reset GPIO output: pull-none (0), func 0, 2 mA (0), oe 1 -> 0x200
    assert(cam_tlmm_pack_cfg(CAM_TLMM_PULL_NONE, CAM_TLMM_FUNC_GPIO, CAM_TLMM_DRV_2MA, 1) == 0x200U);

    // CAMCC verified offsets (camcc-sm8250.c)
    assert(CAMCC_TITAN_TOP_GDSCR == 0xC144U);
    assert(CAMCC_IFE_0_GDSCR == 0xA004U && CAMCC_IFE_1_GDSCR == 0xB004U);
    assert(CAMCC_MCLK0_RCG == 0x5000U && CAMCC_MCLK0_CBCR == 0x5018U);
    assert(CAMCC_MCLK3_RCG == 0x5054U && CAMCC_MCLK3_CBCR == 0x506CU);
    assert(CAMCC_CCI_0_RCG == 0xC0BCU && CAMCC_CCI_0_CBCR == 0xC0D4U);
    assert(CAMCC_CCI_1_RCG == 0xC0D8U && CAMCC_CCI_1_CBCR == 0xC0F0U);
    assert(CAMCC_CSIPHY1_CBCR == 0x603CU && CAMCC_CSIPHY4_CBCR == 0x609CU);

    // RCG CFG encoding: TCXO div=1 -> hid=1, src=0 -> 0x001; PLL0_EVEN div=7.5 (slow_ahb 80 MHz) -> hid=14, src=2 -> 0x20E
    assert(cam_rcg_cfg_val(1U, CAMCC_SRC_BI_TCXO, 0U) == 0x001U);
    assert(cam_rcg_cfg_val(14U, CAMCC_SRC_PLL0_OUT_EVEN, 0U) == 0x20EU);
    assert(cam_rcg_cfg_val(31U, CAMCC_SRC_PLL0_OUT_EVEN, 0U) == 0x21FU);
}

static void test_cci_timings_and_fifo_packing(void) {
    // Verify 37.5 MHz timings match pipa.dts:31798-31860 & i2c-qcom-cci.c:277-309
    assert(cam_cci_timings[CAM_CCI_CLK_37_5MHZ][CAM_CCI_MODE_STANDARD].thigh == 0xC9U);
    assert(cam_cci_timings[CAM_CCI_CLK_37_5MHZ][CAM_CCI_MODE_STANDARD].tlow  == 0xAEU);
    assert(cam_cci_timings[CAM_CCI_CLK_37_5MHZ][CAM_CCI_MODE_FAST].thigh     == 0x26U);
    assert(cam_cci_timings[CAM_CCI_CLK_37_5MHZ][CAM_CCI_MODE_FAST].tlow      == 0x38U);
    assert(cam_cci_timings[CAM_CCI_CLK_37_5MHZ][CAM_CCI_MODE_FAST_PLUS].thigh == 0x10U);
    assert(cam_cci_timings[CAM_CCI_CLK_19_2MHZ][CAM_CCI_MODE_FAST_PLUS].thigh == 0U); // unsupported

    // Queue/register stride verification
    assert(CCI_I2C_Mm_SCL_CTL(0) == 0x100U && CCI_I2C_Mm_SCL_CTL(1) == 0x200U);
    assert(CCI_I2C_Mm_Qn_LOAD_DATA(0, 0) == 0x310U && CCI_I2C_Mm_Qn_LOAD_DATA(0, 1) == 0x410U);
    assert(CCI_I2C_Mm_Qn_LOAD_DATA(1, 0) == 0x510U && CCI_I2C_Mm_Qn_LOAD_DATA(1, 1) == 0x610U);

    // SET_PARAM for OV13B10 (0x10) and HI846 (0x20)
    assert(cam_cci_pack_set_param(OV13B10_I2C_ADDR) == 0x101U);
    assert(cam_cci_pack_set_param(HI846_I2C_ADDR)   == 0x201U);
    assert(cam_cci_pack_read_cmd(3U)                == 0x03AU);
    assert(cam_cci_pack_report_cmd()                == 0x108U);

    // Write 2-byte register address 0x300A (OV13B10 CHIP_ID): byte0 = 0x29 (WRITE | 2<<4), byte1 = 0x30, byte2 = 0x0A
    const uint8_t regAddr[2] = { 0x30U, 0x0AU };
    uint32_t words[3] = {0};
    assert(cam_cci_pack_write_words(regAddr, 2U, words, 3U) == 1U);
    assert(words[0] == 0x000A3029U);

    // Write 5-byte payload -> 6 bytes total -> 2 words
    const uint8_t five[5] = { 0x11U, 0x22U, 0x33U, 0x44U, 0x55U };
    assert(cam_cci_pack_write_words(five, 5U, words, 3U) == 2U);
    assert(words[0] == 0x33221159U && words[1] == 0x00005544U);
    assert(cam_cci_pack_write_words(five, 0U, words, 3U) == 0U);
    assert(cam_cci_pack_write_words(five, 12U, words, 3U) == 0U);

    // Mocked OV13B10 3-byte chip ID read (0x56, 0x0D, 0x42):
    // Hardware prepends 1 dummy byte in LSB of word 0 -> word0 = 0x420D56DD (1 word total: 3/4 + 1 = 1)
    assert(cam_cci_read_words_expected(3U) == 1U);
    const uint32_t ovRaw[1] = { 0x420D56DDU };
    uint8_t ovId[3] = {0};
    assert(cam_cci_unpack_read_words(ovRaw, 1U, ovId, 3U) == 3U);
    uint32_t ovChip = ((uint32_t)ovId[0] << 16) | ((uint32_t)ovId[1] << 8) | ovId[2];
    assert(ovChip == OV13B10_CHIP_ID);

    // Mocked 4-byte read spans 2 words (4/4 + 1 = 2): word0 has dummy + 3 bytes, word1 has 4th byte in LSB
    assert(cam_cci_read_words_expected(4U) == 2U);
    const uint32_t fourRaw[2] = { 0x332211FFU, 0x00000044U };
    uint8_t fourOut[4] = {0};
    assert(cam_cci_unpack_read_words(fourRaw, 2U, fourOut, 4U) == 4U);
    assert(fourOut[0] == 0x11U && fourOut[1] == 0x22U && fourOut[2] == 0x33U && fourOut[3] == 0x44U);

    // Mocked HI846 1-byte reads: 0x0F16 -> 0x46, 0x0F17 -> 0x08 -> chip ID 0x0846
    const uint32_t hiLoRaw[1] = { 0x000046AAU };
    const uint32_t hiHiRaw[1] = { 0x000008BBU };
    uint8_t lo = 0, hi = 0;
    assert(cam_cci_unpack_read_words(hiLoRaw, 1U, &lo, 1U) == 1U);
    assert(cam_cci_unpack_read_words(hiHiRaw, 1U, &hi, 1U) == 1U);
    assert((((uint32_t)hi << 8) | lo) == HI846_CHIP_ID);
}

static void test_csiphy_csid_vfe_math(void) {
    // CSIPHY settle_cnt:
    // OV13B10 560 MHz @ 300 MHz timer: ui = (1e12/560e6)/2 = 892 ps; t_hs = 85000 + 6*892 = 90352 ps;
    // timer_period = 1e12/300e6 = 3333 ps; cycles = 90352/3333 = 27; settle = 27 - 6 = 21.
    assert(cam_csiphy_settle_cnt_calc(OV13B10_LINK_FREQ_HZ, 300000000U) == 21U);
    // HI846 200 MHz @ 300 MHz timer: ui = 2500 ps; t_hs = 100000 ps; cycles = 30; settle = 24.
    assert(cam_csiphy_settle_cnt_calc(HI846_LINK_FREQ_HZ, 300000000U) == 24U);
    // Safe clamp at 19.2 MHz TCXO bring-up timer (cycles = 1 <= 7 -> clamped to 1, never underflows)
    assert(cam_csiphy_settle_cnt_calc(OV13B10_LINK_FREQ_HZ, 19200000U) == 1U);
    assert(cam_csiphy_settle_cnt_calc(0ULL, 300000000U) == 0U);

    // CSIPHY CTRL5 lane mask for 4 lanes {0,1,2,3} + clk bit 7 = 0x80 | 0x01 | 0x04 | 0x10 | 0x40 = 0xD5
    assert(cam_csiphy_ctrl5_mask(4U, pipa_camera_sensors[CAM_SENSOR_REAR_WIDE].data_lanes) == 0xD5U);
    // SM8250 CSIPHY table has exactly 5 SETTLE_CNT_LOWER_BYTE entries (4 data lanes + 1 clock lane)
    unsigned settleSlots = 0U, dnpSlots = 0U;
    for (unsigned i = 0; i < CAM_CSIPHY_SM8250_REG_COUNT; ++i) {
        if (cam_csiphy_sm8250_regs[i].param_type == CAM_CSIPHY_SETTLE_LOW) ++settleSlots;
        if (cam_csiphy_sm8250_regs[i].param_type == CAM_CSIPHY_DNP) ++dnpSlots;
    }
    assert(settleSlots == 5U && dnpSlots == 13U);

    // CSID Gen2 full vs lite register layout (camss-csid-gen2.c:32-121)
    assert(cam_csid_rdi_cfg0_off(0, 0) == 0x300U && cam_csid_rdi_cfg0_off(0, 1) == 0x400U);
    assert(cam_csid_rdi_cfg0_off(1, 0) == 0x200U && cam_csid_rdi_cfg0_off(1, 1) == 0x300U);
    assert(cam_csid_rdi_irq_status_off(0, 0) == 0x40U && cam_csid_rdi_irq_status_off(1, 0) == 0x30U);

    // RX_CFG0: 4 lanes (3), assign 0x3210 (<<4), CSIPHY1 (1<<20), D-PHY (0<<24) -> 0x00132103
    assert(cam_csid_rx_cfg0_val(4U, 0x3210U, 1U, 0) == 0x00132103U);
    assert(cam_csid_rx_cfg0_val(4U, 0x3210U, 4U, 0) == 0x00432103U);

    // RDI_CFG0: port 0, RAW10 (0x2B), VC 0, enable=1
    uint32_t rdi0 = cam_csid_rdi_cfg0_val(0U, MIPI_CSI2_DT_RAW10, 0U, 1);
    assert((rdi0 & (1U << 31)) != 0U);
    assert(((rdi0 >> 12) & 0xFU) == CSID_DECODE_FMT_PAYLOAD_ONLY);
    assert(((rdi0 >> 16) & 0x3FU) == MIPI_CSI2_DT_RAW10);

    // VFE 480 full vs lite mapping (camss-vfe-480.c:18-90)
    assert(cam_vfe_bus_base(0) == 0xAA00U && cam_vfe_bus_base(1) == 0x1A00U);
    assert(cam_vfe_rdi_wm(0, 0) == 23U && cam_vfe_rdi_wm(1, 0) == 0U);
    assert(cam_vfe_rdi_comp_group(0, 0) == 11U && cam_vfe_rdi_comp_group(1, 0) == 0U);
    assert(cam_vfe_bus_wm_off(0, 23U, VFE_WM_F_CFG) == 0xAA00U + 0x200U + 23U * 0x100U);
    assert(cam_vfe_bus_wm_off(1, 0U,  VFE_WM_F_CFG) == 0x1A00U + 0x200U);
    assert(cam_vfe_reg_update_rdi_bit(0, 0) == (1U << 1) && cam_vfe_reg_update_rdi_bit(1, 0) == (1U << 0));
    assert(cam_vfe_bus_irq0_rdi_rup(0, 0) == (1U << 3) && cam_vfe_bus_irq0_rdi_rup(1, 0) == (1U << 0));
    assert(cam_vfe_bus_irq0_comp_done(0, 11U) == (1U << 17) && cam_vfe_bus_irq0_comp_done(1, 0U) == (1U << 4));

    // Packed RAW10 stride (16-byte aligned):
    // OV13B10 4208 px * 10 / 8 = 5260 B -> aligned 16 = 5264 B; frame = 16,423,680 B
    // HI846   3264 px * 10 / 8 = 4080 B -> aligned 16 = 4080 B; frame = 9,987,840 B
    assert(cam_vfe_raw10_stride(OV13B10_FULL_WIDTH) == 5264U);
    assert(cam_vfe_raw10_stride(HI846_FULL_WIDTH)   == 4080U);
}

static void test_sensors_and_frame_ring(void) {
    // Verify rear & front sensor board descriptors match DTS + DTBO
    const struct cam_sensor_spec *rear = &pipa_camera_sensors[CAM_SENSOR_REAR_WIDE];
    const struct cam_sensor_spec *front = &pipa_camera_sensors[CAM_SENSOR_FRONT];
    assert(strcmp(rear->compatible, "ovti,ov13b10") == 0);
    assert(rear->cci_idx == 0U && rear->cci_master == 0U && rear->i2c_addr == 0x10U);
    assert(rear->csiphy_id == 1U && rear->mclk_gpio == 94U && rear->reset_gpio == 93U && rear->vana_gpio == 31U);
    assert(rear->yaw_deg == 180U && rear->roll_deg == 90U);

    assert(strcmp(front->compatible, "hynix,hi846") == 0);
    assert(front->cci_idx == 1U && front->cci_master == 1U && front->i2c_addr == 0x20U);
    assert(front->csiphy_id == 4U && front->mclk_gpio == 97U && front->reset_gpio == 109U && front->vana_gpio == 84U);
    assert(front->yaw_deg == 0U && front->roll_deg == 270U);

    // Stage 4 frame ring enqueue/dequeue/wraparound/overflow tests
    struct cam_frame_ring ring;
    cam_frame_ring_init(&ring);
    struct cam_frame_desc out;
    assert(cam_frame_ring_dequeue(&ring, &out) == -1);

    // Invalid descriptor rejected
    struct cam_frame_desc bad = {0};
    assert(cam_frame_ring_enqueue(&ring, &bad) == -1);

    // Fill to capacity (8 slots), then verify 9th drops cleanly
    for (uint32_t i = 0; i < CAM_FRAME_RING_CAP; ++i) {
        struct cam_frame_desc d = {
            .phys_addr = 0x90000000ULL + (uint64_t)i * 0x01000000ULL,
            .timestamp_ns = 1000ULL * (i + 1U),
            .size_bytes = 5264U * 3120U,
            .stride_bytes = 5264U,
            .width = 4208U,
            .height = 3120U,
            .seq = 0U,
            .sensor_id = CAM_SENSOR_REAR_WIDE,
            .flags = 0U,
        };
        assert(cam_frame_ring_enqueue(&ring, &d) == 0);
    }
    assert(ring.count == CAM_FRAME_RING_CAP && ring.dropped == 0U);
    struct cam_frame_desc extra = {
        .phys_addr = 0x98000000ULL, .size_bytes = 5264U * 3120U
    };
    assert(cam_frame_ring_enqueue(&ring, &extra) == -2);
    assert(ring.dropped == 1U);

    // Dequeue 3 frames and enqueue 3 more to exercise wraparound
    for (uint32_t i = 0; i < 3U; ++i) {
        assert(cam_frame_ring_dequeue(&ring, &out) == 0);
        assert(out.seq == i && (out.flags & CAM_FRAME_FLAG_QUEUED) != 0U);
    }
    assert(ring.count == 5U);
    for (uint32_t i = 0; i < 3U; ++i) {
        extra.phys_addr = 0xA0000000ULL + (uint64_t)i * 0x01000000ULL;
        assert(cam_frame_ring_enqueue(&ring, &extra) == 0);
    }
    assert(ring.count == CAM_FRAME_RING_CAP);
    for (uint32_t i = 3U; i < 11U; ++i) {
        assert(cam_frame_ring_dequeue(&ring, &out) == 0);
        assert(out.seq == i);
    }
    assert(ring.count == 0U);
}

static void test_ov13b10_tables_and_controls(void) {
    assert(PIPA_OV13B10_INIT_REG_COUNT == 130U);
    assert(PIPA_OV13B10_MODE_REG_COUNT == 52U);
    /* Verify first & last entries match QcomCamFuxiTables.h */
    assert(kPipaOv13b10InitRegs[0].addr == 0x0103U && kPipaOv13b10InitRegs[0].val == 0x0001U);
    assert(kPipaOv13b10InitRegs[129].addr == 0x5049U && kPipaOv13b10InitRegs[129].val == 0x00A4U);
    assert(kPipaOv13b10ModeRegs[0].addr == 0x0305U && kPipaOv13b10ModeRegs[0].val == 0x0058U);
    assert(kPipaOv13b10ModeRegs[51].addr == 0x3F03U && kPipaOv13b10ModeRegs[51].val == 0x0000U);
    for (unsigned i = 0; i < PIPA_OV13B10_INIT_REG_COUNT; ++i) {
        assert(kPipaOv13b10InitRegs[i].width == 1U);
    }
    for (unsigned i = 0; i < PIPA_OV13B10_MODE_REG_COUNT; ++i) {
        assert(kPipaOv13b10ModeRegs[i].width == 1U);
    }

    struct pipa_cam_sensor_reg on = pipa_ov13b10_stream_on_reg();
    struct pipa_cam_sensor_reg off = pipa_ov13b10_stream_off_reg();
    assert(on.addr == 0x0100U && on.val == 0x0001U && on.width == 1U);
    assert(off.addr == 0x0100U && off.val == 0x0000U && off.width == 1U);

    struct pipa_cam_sensor_reg exp[3];
    pipa_ov13b10_encode_exposure(0U, exp);
    assert(exp[0].addr == 0x3500U && exp[0].val == 0x00U);
    assert(exp[1].addr == 0x3501U && exp[1].val == 0x00U);
    assert(exp[2].addr == 0x3502U && exp[2].val == 0x01U);

    pipa_ov13b10_encode_exposure(0x12345U, exp);
    assert(exp[0].val == 0x01U && exp[1].val == 0x23U && exp[2].val == 0x45U);

    pipa_ov13b10_encode_exposure(0xFFFFFFFFU, exp);
    assert(exp[0].val == 0x0FU && exp[1].val == 0xFFU && exp[2].val == 0xFFU);

    struct pipa_cam_sensor_reg gain[2];
    pipa_ov13b10_encode_gain(0x07C0U, gain);
    assert(gain[0].addr == 0x3508U && gain[0].val == 0x07U);
    assert(gain[1].addr == 0x3509U && gain[1].val == 0xC0U);

    pipa_ov13b10_encode_gain(0xFFFFU, gain);
    assert(gain[0].val == 0x1FU && gain[1].val == 0xFFU);
}

static void test_pingpong_dma(void) {
    struct cam_pingpong_dma pp;
    assert(cam_pingpong_init(NULL, 0x90000000ULL, 0x91000000ULL, 0x400000U) == -1);
    assert(cam_pingpong_init(&pp, 0x90001000ULL, 0x91000000ULL, 0x400000U) == -2); /* not 16 KiB aligned */
    assert(cam_pingpong_init(&pp, 0x90000000ULL, 0x90400000ULL, 0x3A0000U) == 0);
    assert(pp.active_idx == 0U && pp.done_idx == 1U && pp.frame_seq == 0U);

    /* First completion via IRQ: done=0, next active=1 */
    uint32_t next = cam_pingpong_complete(&pp, 1000ULL, 1);
    assert(next == 1U && pp.done_idx == 0U && pp.active_idx == 1U);
    assert(pp.frame_seq == 1U && pp.last_ts_ns == 1000ULL && pp.irq_count == 1U && pp.poll_count == 0U);

    /* Second completion via poll fallback: done=1, next active=0 */
    next = cam_pingpong_complete(&pp, 2000ULL, 0);
    assert(next == 0U && pp.done_idx == 1U && pp.active_idx == 0U);
    assert(pp.frame_seq == 2U && pp.last_ts_ns == 2000ULL && pp.irq_count == 1U && pp.poll_count == 1U);

    /* Verify 40-bit 16 KiB mask */
    assert((CAM_DMA_PHYS_MASK_40BIT & (CAM_DMA_ALIGN_BYTES - 1ULL)) == 0ULL);
    assert((CAM_DMA_PHYS_MASK_40BIT >> 40) == 0ULL);
}

int main(void) {
    test_mmio_irqs_and_smmu();
    test_tlmm_and_camcc();
    test_cci_timings_and_fifo_packing();
    test_csiphy_csid_vfe_math();
    test_sensors_and_frame_ring();
    test_ov13b10_tables_and_controls();
    test_pingpong_dma();
    printf("PASS: pipa camera board (OV13B10 rear + HI846 front, CAMCC/CCI/CSIPHY/CSID/VFE480, frame ring, tables, ping-pong DMA)\n");
    return 0;
}
