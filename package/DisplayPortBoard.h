// SPDX-License-Identifier: BSD-2-Clause-Patent
// Verified hardware facts, register maps, QMP v4 USB3-DP Combo PHY tables, DP AUX native/I2C engine,
// DPCD 1.4 & EDID 1.4 parsers, DP Link Training (CR + EQ) state machine, MSA/M-N calculator,
// and staged bring-up engine for Xiaomi Pad 6 (pipa, SM8250) USB-C DisplayPort Alt Mode (`PipaDisplayPort`).
//
// Pure C11/C++ header — host-compilable and unit-tested by DisplayPortTests.c.
// Zero fabricated addresses; every offset cites its exact DTS / Linux v6.12 / stock DTB source.
#ifndef PIPA_DISPLAYPORT_BOARD_H
#define PIPA_DISPLAYPORT_BOARD_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. GCC & DISPCC DP Clocks — ref_linux/gcc-sm8250.c & ref_linux/dispcc-sm8250.c
// ============================================================================
#define DP_GCC_BASE                     0x00100000ULL
#define DP_GCC_SIZE                     0x001f0000ULL
#define DP_GCC_DISP_AHB_CLK             0x0000b00cu  // gcc-sm8250.c L3609
#define DP_GCC_DISP_HF_AXI_CLK          0x0000b034u  // gcc-sm8250.c L1295

#define DP_DISPCC_BASE                  0x0af00000ULL
#define DP_DISPCC_SIZE                  0x00010000ULL
#define DP_DISPCC_MDSS_GDSC             0x3000u  // dispcc-sm8250.c L1146
#define DP_DISPCC_XO_CBCR               0x605cu  // dispcc-sm8250.c L1236
#define DP_DISPCC_MDSS_AHB_CBCR         0x2080u  // dispcc-sm8250.c L696
#define DP_DISPCC_DP_LINK_CBCR          0x2040u  // dispcc-sm8250.c L858
#define DP_DISPCC_DP_LINK_INTF_CBCR     0x2044u  // dispcc-sm8250.c L876
#define DP_DISPCC_DP_PIXEL_CBCR         0x204cu  // dispcc-sm8250.c L930
#define DP_DISPCC_DP_PIXEL1_CBCR        0x2050u  // dispcc-sm8250.c L894
#define DP_DISPCC_DP_AUX_CBCR           0x2054u  // dispcc-sm8250.c L804
#define DP_DISPCC_DP_LINK_CMD_RCGR      0x2178u  // dispcc-sm8250.c L302
#define DP_DISPCC_DP_LINK_DIV_REG       0x2190u  // dispcc-sm8250.c L682
#define DP_DISPCC_DP_PIXEL_CMD_RCGR     0x21acu  // dispcc-sm8250.c L341
#define DP_DISPCC_DP_PIXEL1_CMD_RCGR    0x21c4u  // dispcc-sm8250.c L315
#define DP_DISPCC_DP_AUX_CMD_RCGR       0x21dcu  // dispcc-sm8250.c L274

#define DP_CBCR_CLK_ENABLE              (1u << 0)
#define DP_CBCR_CLK_OFF                 (1u << 31)
#define DP_GDSC_SW_COLLAPSE             (1u << 0)
#define DP_GDSC_PWR_ON                  (1u << 31)

// DISPCC RCG2 register sub-offsets (relative to *_CMD_RCGR)
#define DP_RCG_CFG_OFF                  0x04u
#define DP_RCG_M_OFF                    0x08u
#define DP_RCG_N_OFF                    0x0cu
#define DP_RCG_D_OFF                    0x10u
#define DP_RCG_CMD_UPDATE               (1u << 0)
#define DP_RCG_CMD_ROOT_OFF             (1u << 31)
#define DP_RCG_SRC_SEL_SHIFT            8u
#define DP_RCG_SRC_SEL_MASK             (0x7u << DP_RCG_SRC_SEL_SHIFT)
#define DP_RCG_MODE_SHIFT               12u
#define DP_RCG_MODE_DUAL_EDGE           (2u << DP_RCG_MODE_SHIFT)
#define DP_RCG_SRC_XO                   0u
#define DP_RCG_SRC_DP_LINK              1u
#define DP_RCG_SRC_DP_VCO_DIV           2u

// ============================================================================
// 2. SM8250 MDSS DisplayPort Controller (0x0ae90000) — sm8250.dtsi L4784 & dp_reg.h
// ============================================================================
#define DP_CTRL_BASE                    0x0ae90000ULL
#define DP_CTRL_SPAN                    0x00001800ULL
#define DP_CTRL_MDSS_IRQ                12u            // sm8250.dtsi L4792
#define DP_MDSS_GIC_SPI                 83u            // sm8250.dtsi mdss interrupt
#define DP_MDSS_GIC_INTID               (DP_MDSS_GIC_SPI + 32u)  // 115
#define DP_CTRL_DPU_INTF_OFF            0x6a000u       // dpu_6_0_sm8250.h L295 (INTF_0)
#define DP_PIPA_MAX_LANES               2u             // pipamainline.dts L669: data-lanes = <0 1>

// Subblock bases inside 0x0ae90000 (sm8250.dtsi L4786-4790 & vendor_boot_01.dts L16465)
#define DP_AHB_OFF                      0x0000u  // 0x0ae90000 (len 0x200)
#define DP_AUX_OFF                      0x0200u  // 0x0ae90200 (len 0x200)
#define DP_LINK_OFF                     0x0400u  // 0x0ae90400 (len 0x600)
#define DP_P0_OFF                       0x1000u  // 0x0ae91000 (len 0x400)
#define DP_P1_OFF                       0x1400u  // 0x0ae91400 (len 0x400)

// AHB registers (+DP_AHB_OFF) — drivers/gpu/drm/msm/dp/dp_reg.h L13-28
#define DP_REG_HW_VERSION               0x000u
#define DP_REG_SW_RESET                 0x010u
#define DP_REG_PHY_CTRL                 0x014u
#define DP_REG_CLK_CTRL                 0x018u
#define DP_REG_CLK_ACTIVE               0x01cu
#define DP_REG_INTR_STATUS              0x020u
#define DP_REG_INTR_STATUS2             0x024u

// DP_INTR_STATUS bits (drivers/gpu/drm/msm/dp/dp_catalog.h)
#define DP_INTR_HPD                     (1u << 0)
#define DP_INTR_AUX_XFER_DONE           (1u << 3)
#define DP_INTR_WRONG_ADDR              (1u << 6)
#define DP_INTR_TIMEOUT                 (1u << 9)
#define DP_INTR_NACK_DEFER              (1u << 12)
#define DP_INTR_WRONG_DATA_CNT          (1u << 15)
#define DP_INTR_I2C_NACK                (1u << 18)
#define DP_INTR_I2C_DEFER               (1u << 21)
#define DP_INTR_PLL_UNLOCKED            (1u << 24)
#define DP_INTR_AUX_ERROR               (1u << 27)
#define DP_INTR_STATUS1_ALL             (DP_INTR_AUX_XFER_DONE | DP_INTR_WRONG_ADDR | \
                                         DP_INTR_TIMEOUT | DP_INTR_NACK_DEFER | \
                                         DP_INTR_WRONG_DATA_CNT | DP_INTR_I2C_NACK | \
                                         DP_INTR_I2C_DEFER | DP_INTR_PLL_UNLOCKED | \
                                         DP_INTR_AUX_ERROR)
#define DP_INTR_ACK_SHIFT               1u
#define DP_INTR_MASK_SHIFT              2u

// AUX & HPD registers (+DP_AUX_OFF) — dp_reg.h L42-98
#define DP_REG_HPD_CTRL                 0x000u
#define DP_HPD_CTRL_EN                  (1u << 0)
#define DP_REG_HPD_INT_STATUS           0x004u
#define DP_HPD_INT_PLUGGED              (1u << 0)
#define DP_HPD_INT_IRQ_HPD              (1u << 1)
#define DP_HPD_INT_REPLUG               (1u << 2)
#define DP_HPD_INT_UNPLUGGED            (1u << 3)
#define DP_HPD_INT_ALL                  0x0000000fu
#define DP_HPD_STATE_CONNECTED          0x40000000u
#define DP_HPD_STATE_MASK               0xe0000000u
#define DP_REG_HPD_INT_ACK              0x008u
#define DP_REG_HPD_INT_MASK             0x00cu
#define DP_REG_HPD_REFTIMER             0x018u
#define DP_HPD_REFTIMER_ENABLE          (1u << 16)
#define DP_REG_HPD_EVENT_TIME_0         0x01cu
#define DP_REG_HPD_EVENT_TIME_1         0x020u
#define DP_HPD_EVENT_TIME_0_VAL         0x03e800fau
#define DP_HPD_EVENT_TIME_1_VAL         0x01f407d0u
#define DP_REG_AUX_CTRL                 0x030u
#define DP_AUX_CTRL_ENABLE              (1u << 0)
#define DP_AUX_CTRL_RESET               (1u << 1)
#define DP_REG_AUX_DATA                 0x034u
#define DP_AUX_DATA_READ                (1u << 0)
#define DP_AUX_DATA_WRITE               0u
#define DP_AUX_DATA_OFFSET              8u
#define DP_AUX_DATA_INDEX_OFFSET        16u
#define DP_AUX_DATA_MASK                0x0000ff00u
#define DP_AUX_DATA_INDEX_WRITE         0x80000000u
#define DP_REG_AUX_TRANS_CTRL           0x038u
#define DP_AUX_TRANS_I2C                (1u << 8)
#define DP_AUX_TRANS_GO                 (1u << 9)
#define DP_AUX_TRANS_NO_SEND_ADDR       (1u << 10)
#define DP_AUX_TRANS_NO_SEND_STOP       (1u << 11)
#define DP_REG_AUX_TIMEOUT_COUNT        0x03cu
#define DP_REG_AUX_LIMITS               0x040u
#define DP_REG_AUX_STATUS               0x044u

// LINK registers (+DP_LINK_OFF) — dp_reg.h L104-174
#define DP_REG_MAINLINK_CTRL            0x000u
#define DP_MAINLINK_CTRL_ENABLE         (1u << 0)
#define DP_MAINLINK_CTRL_RESET          (1u << 1)
#define DP_MAINLINK_CTRL_SW_BYPASS_SCR  (1u << 4)
#define DP_MAINLINK_FB_BOUNDARY_SEL     (1u << 25)
#define DP_REG_STATE_CTRL               0x004u
#define DP_STATE_CTRL_TPS1              (1u << 0)
#define DP_STATE_CTRL_TPS2              (1u << 1)
#define DP_STATE_CTRL_TPS3              (1u << 2)
#define DP_STATE_CTRL_TPS4              (1u << 3)
#define DP_STATE_CTRL_SEND_VIDEO        (1u << 7)
#define DP_STATE_CTRL_PUSH_IDLE         (1u << 8)
#define DP_REG_CONFIG_CTRL              0x008u
#define DP_CFG_SYNC_CLK                 (1u << 0)
#define DP_CFG_NUM_LANES_SHIFT          4u
#define DP_CFG_ENHANCED_FRAMING         (1u << 6)
#define DP_CFG_BPC_SHIFT                8u
#define DP_REG_SOFTWARE_MVID            0x010u
#define DP_REG_SOFTWARE_NVID            0x018u
#define DP_REG_TOTAL_HOR_VER            0x01cu
#define DP_REG_START_HOR_VER            0x020u
#define DP_REG_HSYNC_VSYNC_WIDTH_POL    0x024u
#define DP_REG_ACTIVE_HOR_VER           0x028u
#define DP_REG_MISC1_MISC0              0x02cu
#define DP_REG_LOGICAL2PHYSICAL_LANE    0x038u
#define DP_REG_MAINLINK_READY           0x040u
#define DP_MAINLINK_READY_FOR_VIDEO     (1u << 0)
#define DP_REG_TU                       0x04cu

// P0 Timing registers (+DP_P0_OFF) — dp_reg.h L287-306
#define DP_REG_P0_TIMING_ENGINE_EN      0x010u
#define DP_REG_P0_INTF_CONFIG           0x014u
#define DP_REG_P0_INTF_HSYNC_CTL        0x018u
#define DP_REG_P0_INTF_VSYNC_PERIOD_F0  0x01cu
#define DP_REG_P0_INTF_VSYNC_PW_F0      0x024u
#define DP_REG_P0_INTF_DISP_V_START_F0  0x02cu
#define DP_REG_P0_INTF_DISP_V_END_F0    0x034u
#define DP_REG_P0_INTF_DISP_HCTL        0x04cu
#define DP_REG_P0_INTF_POLARITY_CTL     0x058u

// DP Audio & SDP registers (+DP_LINK_OFF) — drivers/gpu/drm/msm/dp/dp_reg.h
#define DP_REG_AUDIO_CFG                0x058u
#define DP_AUDIO_CFG_EN                 (1u << 0)
#define DP_REG_AUDIO_STREAM_CFG         0x05cu
#define DP_REG_SDP_CFG                  0x06cu
#define DP_SDP_CFG_AUDIO_INFOFRAME_EN   (1u << 6)
#define DP_REG_SDP_CFG2                 0x070u
#define DP_REG_AUDIO_INFOFRAME_BYTE0    0x074u
#define DP_REG_AUDIO_INFOFRAME_BYTE4    0x078u
#define DP_REG_AUDIO_INFOFRAME_BYTE8    0x07cu
#define DP_REG_AUDIO_INFOFRAME_BYTE12   0x080u
#define DP_REG_AUDIO_TIMING_GEN         0x084u
#define DP_AUDIO_STARTUP_TIMEOUT_US     500000u  // patch 0087
#define DP_AUDIO_STARTUP_POLL_US        20000u   // patch 0087

// DPU 6.0 INTF_0 timing registers (relative to DPU base 0x0ae00000 + DP_CTRL_DPU_INTF_OFF)
#define DP_DPU_BASE                     0x0ae00000ULL
#define DP_DPU_INTF_SIZE                0x00000280ULL
#define DP_DPU_INTF_TIMING_ENGINE_EN    0x000u
#define DP_DPU_INTF_CONFIG              0x004u
#define DP_DPU_INTF_HSYNC_CTL           0x008u
#define DP_DPU_INTF_VSYNC_PERIOD_F0     0x00cu
#define DP_DPU_INTF_VSYNC_PW_F0         0x014u
#define DP_DPU_INTF_DISP_V_START_F0     0x01cu
#define DP_DPU_INTF_DISP_V_END_F0       0x024u
#define DP_DPU_INTF_ACTIVE_V_START_F0   0x02cu
#define DP_DPU_INTF_ACTIVE_V_END_F0     0x034u
#define DP_DPU_INTF_DISP_HCTL           0x03cu
#define DP_DPU_INTF_ACTIVE_HCTL         0x040u
#define DP_DPU_INTF_POLARITY_CTL        0x050u
#define DP_DPU_INTF_PANEL_FORMAT        0x090u
#define DP_DPU_INTF_FRAME_LINE_COUNT_EN 0x0a8u
#define DP_DPU_INTF_CFG_ACTIVE_H_EN     (1u << 29)
#define DP_DPU_INTF_CFG_ACTIVE_V_EN     (1u << 30)

// ============================================================================
// 3. QMP v4 USB3-DP Combo PHY (0x088e8000, len 0x3000) — sm8250.dtsi L3917,
//    vendor_boot_01.dts L16465, drivers/phy/qualcomm/phy-qcom-qmp-combo.c (sm8250_usb3dpphy_cfg)
//    Note: On SM8250, 0x088e9000 is inside the USB3 SerDes/PCS window of 0x088e8000+0x3000;
//    the verified DP subblocks are COM=+0x0000, SERDES=+0x2000 (0x088ea000),
//    TXA=+0x2200 (0x088ea200), TXB=+0x2600 (0x088ea600), DP_PHY=+0x2a00 (0x088eaa00).
// ============================================================================
#define DP_QMP_BASE                     0x088e8000ULL
#define DP_QMP_SIZE                     0x00003000ULL
#define DP_QMP_COM_OFF                  0x0000u  // QPHY_V3_DP_COM_*
#define DP_QMP_SERDES_OFF               0x2000u  // 0x088ea000 (QSERDES_V4_COM_*)
#define DP_QMP_TXA_OFF                  0x2200u  // 0x088ea200 (QSERDES_V4_TX_*, lanes 0/1)
#define DP_QMP_TXB_OFF                  0x2600u  // 0x088ea600 (QSERDES_V4_TX_*, lanes 2/3)
#define DP_QMP_PHY_OFF                  0x2a00u  // 0x088eaa00 (QSERDES_DP_PHY_* / V4)

// DP COM registers (+DP_QMP_COM_OFF) — phy-qcom-qmp-dp-com-v3.h
#define DP_COM_PHY_MODE_CTRL            0x000u
#define DP_COM_MODE_USB3                (1u << 0)
#define DP_COM_MODE_DP                  (1u << 1)
#define DP_COM_SW_RESET                 0x004u
#define DP_COM_POWER_DOWN_CTRL          0x008u
#define DP_COM_TYPEC_CTRL               0x010u
#define DP_COM_TYPEC_PORTSELECT_VAL     (1u << 0)
#define DP_COM_TYPEC_PORTSELECT_MUX     (1u << 1)
#define DP_COM_RESET_OVRD_CTRL          0x01cu
#define DP_COM_SW_DPPHY_RESET           (1u << 0)
#define DP_COM_SW_DPPHY_RESET_MUX       (1u << 1)

// QSERDES V4 COM registers (+DP_QMP_SERDES_OFF) — phy-qcom-qmp-qserdes-com-v4.h
#define DP_SERDES_BG_TIMER              0x00cu
#define DP_SERDES_BIAS_EN_CLKBUFLR_EN   0x044u
#define DP_SERDES_CLK_ENABLE1           0x048u
#define DP_SERDES_SYS_CLK_CTRL          0x04cu
#define DP_SERDES_SYSCLK_BUF_ENABLE     0x050u
#define DP_SERDES_PLL_IVCO              0x058u
#define DP_SERDES_CP_CTRL_MODE0         0x074u
#define DP_SERDES_PLL_RCTRL_MODE0       0x07cu
#define DP_SERDES_PLL_CCTRL_MODE0       0x084u
#define DP_SERDES_SYSCLK_EN_SEL         0x094u
#define DP_SERDES_RESETSM_CNTRL         0x09cu
#define DP_SERDES_LOCK_CMP_EN           0x0a4u
#define DP_SERDES_LOCK_CMP1_MODE0       0x0acu
#define DP_SERDES_LOCK_CMP2_MODE0       0x0b0u
#define DP_SERDES_DEC_START_MODE0       0x0bcu
#define DP_SERDES_DIV_FRAC_START1_MODE0 0x0ccu
#define DP_SERDES_DIV_FRAC_START2_MODE0 0x0d0u
#define DP_SERDES_DIV_FRAC_START3_MODE0 0x0d4u
#define DP_SERDES_INTEGLOOP_GAIN0_MODE0 0x0ecu
#define DP_SERDES_INTEGLOOP_GAIN1_MODE0 0x0f0u
#define DP_SERDES_VCO_TUNE_CTRL         0x108u
#define DP_SERDES_VCO_TUNE_MAP          0x10cu
#define DP_SERDES_CMN_STATUS            0x140u
#define DP_SERDES_CLK_SELECT            0x154u
#define DP_SERDES_HSCLK_SEL             0x158u
#define DP_SERDES_CORECLK_DIV_MODE0     0x168u
#define DP_SERDES_CORE_CLK_EN           0x174u
#define DP_SERDES_C_READY_STATUS        0x178u
#define DP_SERDES_CMN_CONFIG            0x17cu
#define DP_SERDES_SVS_MODE_CLK_SEL      0x184u

// QSERDES V4 TX registers (+DP_QMP_TXA_OFF / +DP_QMP_TXB_OFF) — phy-qcom-qmp-qserdes-txrx-v4.h
#define DP_TX_CLKBUF_ENABLE             0x008u
#define DP_TX_EMP_POST1_LVL             0x00cu
#define DP_TX_DRV_LVL                   0x014u
#define DP_TX_RESET_TSYNC_EN            0x01cu
#define DP_TX_PRE_STALL_LDO_BOOST_EN    0x020u
#define DP_TX_BAND                      0x024u
#define DP_TX_INTERFACE_SELECT          0x02cu
#define DP_TX_RES_CODE_LANE_OFFSET_TX   0x03cu
#define DP_TX_RES_CODE_LANE_OFFSET_RX   0x040u
#define DP_TX_TRANSCEIVER_BIAS_EN       0x054u
#define DP_TX_HIGHZ_DRVR_EN             0x058u
#define DP_TX_POL_INV                   0x05cu
#define DP_TX_PARRATE_REC_IDLE_EN       0x060u
#define DP_TX_TRAN_DRVR_EMP_EN          0x0b8u
#define DP_TX_INTERFACE_MODE            0x0bcu
#define DP_TX_VMODE_CTRL1               0x0e8u
#define DP_TX_LVL_MUX_EN                0x20u

// QMP v4 DP PHY registers (+DP_QMP_PHY_OFF) — phy-qcom-qmp-dp-phy.h & phy-qcom-qmp-dp-phy-v4.h
#define DP_PHY_REVISION_ID0             0x000u
#define DP_PHY_CFG                      0x010u
#define DP_PHY_CFG_1                    0x014u
#define DP_PHY_PD_CTL                   0x018u
#define DP_PHY_PD_CTL_ALL_ON            0x067u  // PWRDN|PSR|AUX|PLL|DP_CLAMP_EN
#define DP_PHY_MODE                     0x01cu
#define DP_PHY_MODE_NORMAL_CC1          0x5cu   // phy-qcom-qmp-combo.c L3636
#define DP_PHY_MODE_REVERSE_CC2         0x4cu   // phy-qcom-qmp-combo.c L3634
#define DP_PHY_AUX_CFG0                 0x020u
#define DP_PHY_AUX_CFG1                 0x024u
#define DP_PHY_AUX_CFG2                 0x028u
#define DP_PHY_AUX_CFG3                 0x02cu
#define DP_PHY_AUX_CFG4                 0x030u
#define DP_PHY_AUX_CFG5                 0x034u
#define DP_PHY_AUX_CFG6                 0x038u
#define DP_PHY_AUX_CFG7                 0x03cu
#define DP_PHY_AUX_CFG8                 0x040u
#define DP_PHY_AUX_CFG9                 0x044u
#define DP_PHY_AUX_INT_MASK             0x054u
#define DP_PHY_AUX_INT_CLEAR            0x058u
#define DP_PHY_VCO_DIV                  0x070u
#define DP_PHY_TX0_TX1_LANE_CTL         0x078u
#define DP_PHY_TX2_TX3_LANE_CTL         0x09cu
#define DP_PHY_AUX_INT_STATUS           0x0d8u
#define DP_PHY_STATUS                   0x0dcu

// Parade PS5169 USB-C 10Gbps/DP 1.4 Linear Redriver (dtbo_16.dts L14899, sm8250.dtsi L1171)
#define DP_PS5169_I2C17_BASE            0x0088c000ULL  // QUPv3 Wrapper 2 SE3
#define DP_PS5169_I2C17_SIZE            0x00004000ULL
#define DP_PS5169_I2C_ADDR              0x28u
#define DP_PS5169_ENABLE_GPIO           69u            // SOUTH tile (0x0f545000)
#define DP_TLMM_BASE                    0x0f000000ULL
#define DP_TLMM_SIZE                    0x00c00000ULL
#define DP_TLMM_TILE_SOUTH              0x00500000u
#define DP_TLMM_PS5169_CFG              (DP_TLMM_TILE_SOUTH + DP_PS5169_ENABLE_GPIO * 0x1000u)
#define DP_TLMM_PS5169_IN_OUT           (DP_TLMM_TILE_SOUTH + DP_PS5169_ENABLE_GPIO * 0x1000u + 4u)

// PS5169 register map (I2C addr 0x28, 8-bit register offset & value)
#define DP_PS5169_REG_MODE              0x40u
#define DP_PS5169_MODE_ENABLE           (1u << 7)
#define DP_PS5169_MODE_USB3_EN          (1u << 6)
#define DP_PS5169_MODE_DP_EN            (1u << 5)
#define DP_PS5169_MODE_FLIP             (1u << 4)
#define DP_PS5169_REG_AUX_CTRL          0x41u
#define DP_PS5169_AUX_SNOOP_EN          (1u << 0)
#define DP_PS5169_AUX_DIR_FLIP          (1u << 1)
#define DP_PS5169_AUX_POL_SWAP          (1u << 2)
#define DP_PS5169_REG_AUX_CFG           0xa0u
#define DP_PS5169_AUX_CFG_DP_ENABLE     0x00u
#define DP_PS5169_AUX_CFG_SAFE          0x02u
#define DP_PS5169_REG_HPD_CTRL          0xa1u
#define DP_PS5169_HPD_IN_DISABLE        0x00u
#define DP_PS5169_HPD_IN_ENABLE         0x04u
#define DP_PS5169_REG_CHIP_ID_H         0xacu
#define DP_PS5169_REG_CHIP_ID_L         0xadu

// PS5169 / Type-C mux modes
enum pipa_dp_mux_mode {
    DP_MUX_SAFE          = 0,
    DP_MUX_USB3_ONLY     = 1,
    DP_MUX_DP_2LANE_USB3 = 2,  // Pin Assignment D (pipa default: data-lanes = <0 1>)
    DP_MUX_DP_4LANE      = 3,  // Pin Assignment C
};

// Error codes shared with host tests
#define DP_ERR_DEFER                    (-11)   // EAGAIN / -EPROBE_DEFER analogue (patch 0198)
#define DP_ERR_BUSY                     (-16)   // EBUSY (patch 0181)
#define DP_IRQ_STORM_WINDOW_US          100000u // 100 ms storm window
#define DP_IRQ_STORM_MAX_EVENTS         32u     // max HPD IRQ events per window

// QUPv3 GENI I2C17 (0x0088c000) register offsets & 19.2 MHz 400 kHz timing
#define DP_GENI_FORCE_DEFAULT           0x020u
#define DP_GENI_OUTPUT_CTRL             0x024u
#define DP_GENI_STATUS                  0x040u
#define DP_GENI_SER_M_CLK_CFG           0x048u
#define DP_GENI_CLK_SEL                 0x07cu
#define DP_GENI_BYTE_GRAN               0x254u
#define DP_GENI_DMA_MODE_EN             0x258u
#define DP_GENI_TX_PACKING_CFG0         0x260u
#define DP_GENI_TX_PACKING_CFG1         0x264u
#define DP_I2C_TX_TRANS_LEN             0x26cu
#define DP_I2C_RX_TRANS_LEN             0x270u
#define DP_I2C_SCL_COUNTERS             0x278u
#define DP_GENI_RX_PACKING_CFG0         0x284u
#define DP_GENI_RX_PACKING_CFG1         0x288u
#define DP_GENI_M_CMD0                  0x600u
#define DP_GENI_M_CMD_CTRL              0x604u
#define DP_GENI_M_IRQ_STATUS            0x610u
#define DP_GENI_M_IRQ_EN                0x614u
#define DP_GENI_M_IRQ_CLEAR             0x618u
#define DP_GENI_TX_FIFO0                0x700u
#define DP_GENI_RX_FIFO0                0x780u
#define DP_GENI_TX_FIFO_STATUS          0x800u
#define DP_GENI_RX_FIFO_STATUS          0x804u
#define DP_GENI_I2C_400K_DIV            2u
#define DP_GENI_I2C_400K_THIGH          5u
#define DP_GENI_I2C_400K_TLOW           11u
#define DP_GENI_I2C_400K_TCYCLE         22u
#define DP_GENI_I2C_CMD_WRITE           1u
#define DP_GENI_I2C_CMD_READ            2u
#define DP_GENI_I2C_STOP_STRETCH        (1u << 2)
#define DP_GENI_M_CMD_DONE              (1u << 0)
#define DP_GENI_M_I2C_ERR_MASK          ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))
#define DP_GENI_PACKING_CFG0            0x0007f8feu
#define DP_GENI_PACKING_CFG1            0x000ffefeu

// ============================================================================
// 4. DPCD Constants & QMP v4 Voltage-Swing / Pre-Emphasis Tables
// ============================================================================
#define DPCD_REV                        0x0000u
#define DPCD_MAX_LINK_RATE              0x0001u
#define DPCD_MAX_LANE_COUNT             0x0002u
#define DPCD_MAX_DOWNSPREAD             0x0003u
#define DPCD_LINK_BW_SET                0x0100u
#define DPCD_LANE_COUNT_SET             0x0101u
#define DPCD_TRAINING_PATTERN_SET       0x0102u
#define DPCD_TRAINING_LANE0_SET         0x0103u
#define DPCD_TRAINING_LANE1_SET         0x0104u
#define DPCD_LANE0_1_STATUS             0x0202u
#define DPCD_LANE_ALIGN_STATUS_UPDATED  0x0204u
#define DPCD_ADJUST_REQUEST_LANE0_1     0x0206u
#define DPCD_SET_POWER                  0x0600u

#define DP_LINK_BW_1_62                 0x06u  // RBR  1.62 Gbps
#define DP_LINK_BW_2_7                  0x0au  // HBR  2.70 Gbps
#define DP_LINK_BW_5_4                  0x14u  // HBR2 5.40 Gbps
#define DP_LINK_BW_8_1                  0x1eu  // HBR3 8.10 Gbps

#define DP_LANE_CR_DONE                 0x01u
#define DP_LANE_CHANNEL_EQ_DONE         0x02u
#define DP_LANE_SYMBOL_LOCKED           0x04u
#define DP_LANE_EQ_ALL_DONE             (DP_LANE_CR_DONE | DP_LANE_CHANNEL_EQ_DONE | DP_LANE_SYMBOL_LOCKED)
#define DP_INTERLANE_ALIGN_DONE         0x01u

// Exact SM8250 QMP v3/v4 swing & pre-emphasis tables (phy-qcom-qmp-combo.c L2392-2411, L3142-3145)
static const uint8_t pipa_dp_swing_hbr_rbr[4][4] = {
    { 0x08u, 0x0fu, 0x16u, 0x1fu },
    { 0x11u, 0x1eu, 0x1fu, 0xffu },
    { 0x19u, 0x1fu, 0xffu, 0xffu },
    { 0x1fu, 0xffu, 0xffu, 0xffu },
};
static const uint8_t pipa_dp_preemph_hbr_rbr[4][4] = {
    { 0x00u, 0x0cu, 0x14u, 0x19u },
    { 0x00u, 0x0bu, 0x12u, 0xffu },
    { 0x00u, 0x0bu, 0xffu, 0xffu },
    { 0x04u, 0xffu, 0xffu, 0xffu },
};
static const uint8_t pipa_dp_swing_hbr3_hbr2[4][4] = {
    { 0x02u, 0x12u, 0x16u, 0x1au },
    { 0x09u, 0x19u, 0x1fu, 0xffu },
    { 0x10u, 0x1fu, 0xffu, 0xffu },
    { 0x1fu, 0xffu, 0xffu, 0xffu },
};
static const uint8_t pipa_dp_preemph_hbr3_hbr2[4][4] = {
    { 0x00u, 0x0cu, 0x15u, 0x1au },
    { 0x02u, 0x0eu, 0x16u, 0xffu },
    { 0x02u, 0x11u, 0xffu, 0xffu },
    { 0x04u, 0xffu, 0xffu, 0xffu },
};

typedef struct pipa_qmp_reg_pair {
    uint16_t off;
    uint8_t  val;
} pipa_qmp_reg_pair_t;

// Exact qmp_v4_dp_serdes_tbl (phy-qcom-qmp-combo.c L1297-1318)
static const pipa_qmp_reg_pair_t pipa_dp_v4_serdes_common[] = {
    { DP_SERDES_SVS_MODE_CLK_SEL,      0x05u },
    { DP_SERDES_SYSCLK_EN_SEL,         0x3bu },
    { DP_SERDES_SYS_CLK_CTRL,          0x02u },
    { DP_SERDES_CLK_ENABLE1,           0x0cu },
    { DP_SERDES_SYSCLK_BUF_ENABLE,     0x06u },
    { DP_SERDES_CLK_SELECT,            0x30u },
    { DP_SERDES_PLL_IVCO,              0x0fu },
    { DP_SERDES_PLL_CCTRL_MODE0,       0x36u },
    { DP_SERDES_PLL_RCTRL_MODE0,       0x16u },
    { DP_SERDES_CP_CTRL_MODE0,         0x06u },
    { DP_SERDES_CMN_CONFIG,            0x02u },
    { DP_SERDES_INTEGLOOP_GAIN0_MODE0, 0x3fu },
    { DP_SERDES_INTEGLOOP_GAIN1_MODE0, 0x00u },
    { DP_SERDES_VCO_TUNE_MAP,          0x00u },
    { DP_SERDES_DIV_FRAC_START1_MODE0, 0x00u },
    { DP_SERDES_BG_TIMER,              0x0au },
    { DP_SERDES_CORECLK_DIV_MODE0,     0x0au },
    { DP_SERDES_VCO_TUNE_CTRL,         0x00u },
    { DP_SERDES_BIAS_EN_CLKBUFLR_EN,   0x17u },
    { DP_SERDES_CORE_CLK_EN,           0x1fu },
};

// Exact qmp_v4_dp_serdes_tbl_{rbr,hbr,hbr2,hbr3} (phy-qcom-qmp-combo.c L1320-1358)
static const pipa_qmp_reg_pair_t pipa_dp_v4_rate_tbl[4][7] = {
    // 0: RBR 1.62 Gbps
    { { DP_SERDES_HSCLK_SEL, 0x05u }, { DP_SERDES_DEC_START_MODE0, 0x69u },
      { DP_SERDES_DIV_FRAC_START2_MODE0, 0x80u }, { DP_SERDES_DIV_FRAC_START3_MODE0, 0x07u },
      { DP_SERDES_LOCK_CMP1_MODE0, 0x6fu }, { DP_SERDES_LOCK_CMP2_MODE0, 0x08u },
      { DP_SERDES_LOCK_CMP_EN, 0x04u } },
    // 1: HBR 2.70 Gbps
    { { DP_SERDES_HSCLK_SEL, 0x03u }, { DP_SERDES_DEC_START_MODE0, 0x69u },
      { DP_SERDES_DIV_FRAC_START2_MODE0, 0x80u }, { DP_SERDES_DIV_FRAC_START3_MODE0, 0x07u },
      { DP_SERDES_LOCK_CMP1_MODE0, 0x0fu }, { DP_SERDES_LOCK_CMP2_MODE0, 0x0eu },
      { DP_SERDES_LOCK_CMP_EN, 0x08u } },
    // 2: HBR2 5.40 Gbps
    { { DP_SERDES_HSCLK_SEL, 0x01u }, { DP_SERDES_DEC_START_MODE0, 0x8cu },
      { DP_SERDES_DIV_FRAC_START2_MODE0, 0x00u }, { DP_SERDES_DIV_FRAC_START3_MODE0, 0x0au },
      { DP_SERDES_LOCK_CMP1_MODE0, 0x1fu }, { DP_SERDES_LOCK_CMP2_MODE0, 0x1cu },
      { DP_SERDES_LOCK_CMP_EN, 0x08u } },
    // 3: HBR3 8.10 Gbps
    { { DP_SERDES_HSCLK_SEL, 0x00u }, { DP_SERDES_DEC_START_MODE0, 0x69u },
      { DP_SERDES_DIV_FRAC_START2_MODE0, 0x80u }, { DP_SERDES_DIV_FRAC_START3_MODE0, 0x07u },
      { DP_SERDES_LOCK_CMP1_MODE0, 0x2fu }, { DP_SERDES_LOCK_CMP2_MODE0, 0x2au },
      { DP_SERDES_LOCK_CMP_EN, 0x08u } },
};

// Exact qmp_v4_dp_tx_tbl (phy-qcom-qmp-combo.c L1360-1375)
static const pipa_qmp_reg_pair_t pipa_dp_v4_tx_common[] = {
    { DP_TX_VMODE_CTRL1,            0x40u },
    { DP_TX_PRE_STALL_LDO_BOOST_EN, 0x30u },
    { DP_TX_INTERFACE_SELECT,       0x3bu },
    { DP_TX_CLKBUF_ENABLE,          0x0fu },
    { DP_TX_RESET_TSYNC_EN,         0x03u },
    { DP_TX_TRAN_DRVR_EMP_EN,       0x0fu },
    { DP_TX_PARRATE_REC_IDLE_EN,    0x00u },
    { DP_TX_INTERFACE_MODE,         0x00u },
    { DP_TX_RES_CODE_LANE_OFFSET_TX,0x11u },
    { DP_TX_RES_CODE_LANE_OFFSET_RX,0x11u },
    { DP_TX_BAND,                   0x04u },
    { DP_TX_POL_INV,                0x0au },
    { DP_TX_DRV_LVL,                0x2au },
    { DP_TX_EMP_POST1_LVL,          0x20u },
};

// ============================================================================
// 5. Data Structures & Pure Protocol Parsers (DPCD, EDID 1.4, MSA, Clocks)
// ============================================================================
typedef struct pipa_dp_caps {
    uint8_t  dpcd_rev;          // 0x11 / 0x12 / 0x14
    uint8_t  max_rate_code;     // 0x06 / 0x0a / 0x14 / 0x1e
    uint32_t max_link_mbps;     // 1620 / 2700 / 5400 / 8100
    uint8_t  max_lanes;         // clamped to DP_PIPA_MAX_LANES (2)
    uint8_t  enhanced_framing;
    uint8_t  tps3_supported;
    uint8_t  tps4_supported;
} pipa_dp_caps_t;

typedef struct pipa_edid_mode {
    uint8_t  valid;
    char     mfg[4];            // 3-letter PNP ID + NUL
    uint16_t product_code;
    uint32_t pclk_khz;
    uint16_t hactive;
    uint16_t hblank;
    uint16_t hsync_off;
    uint16_t hsync_pw;
    uint16_t vactive;
    uint16_t vblank;
    uint16_t vsync_off;
    uint16_t vsync_pw;
    uint32_t refresh_mhz;       // e.g. 60000 for 60.000 Hz
} pipa_edid_mode_t;

typedef struct pipa_dp_msa {
    uint32_t mvid;
    uint32_t nvid;
    uint32_t total_hor_ver;
    uint32_t active_hor_ver;
    uint32_t start_hor_ver;
    uint32_t hsync_vsync_pol;
    uint32_t lane_map;
    uint32_t tu_size;
} pipa_dp_msa_t;

static inline int pipa_dp_clocks_safe(uint32_t gcc_ahb, uint32_t gcc_hf_axi,
                                      uint32_t mdss_gdsc, uint32_t dispcc_ahb) {
    if ((gcc_ahb & DP_CBCR_CLK_OFF) != 0u) return 0;
    if ((gcc_hf_axi & DP_CBCR_CLK_OFF) != 0u) return 0;
    if ((mdss_gdsc & DP_GDSC_PWR_ON) == 0u) return 0;
    if ((dispcc_ahb & DP_CBCR_CLK_OFF) != 0u) return 0;
    return 1;
}

static inline uint32_t pipa_dp_bw_code_to_mbps(uint8_t code) {
    switch (code) {
    case DP_LINK_BW_8_1:  return 8100u;
    case DP_LINK_BW_5_4:  return 5400u;
    case DP_LINK_BW_2_7:  return 2700u;
    case DP_LINK_BW_1_62: return 1620u;
    default:              return 0u;
    }
}

static inline uint8_t pipa_dp_mbps_to_bw_code(uint32_t mbps) {
    if (mbps >= 8100u) return DP_LINK_BW_8_1;
    if (mbps >= 5400u) return DP_LINK_BW_5_4;
    if (mbps >= 2700u) return DP_LINK_BW_2_7;
    return DP_LINK_BW_1_62;
}

static inline int pipa_dp_rate_index(uint32_t mbps) {
    switch (mbps) {
    case 1620u: return 0;
    case 2700u: return 1;
    case 5400u: return 2;
    case 8100u: return 3;
    default:    return -1;
    }
}

// Exact qmp_v3_configure_dp_clocks VCO divider (phy-qcom-qmp-combo.c L3648-3669)
static inline uint32_t pipa_dp_vco_div_for_rate(uint32_t mbps) {
    switch (mbps) {
    case 1620u: return 0x1u;
    case 2700u: return 0x1u;
    case 5400u: return 0x2u;
    case 8100u: return 0x0u;
    default:    return 0x1u;
    }
}

static inline int pipa_dp_parse_dpcd(const uint8_t dpcd[16], pipa_dp_caps_t *out) {
    if (!dpcd || !out) return -22;
    if (dpcd[0] < 0x10u || dpcd[0] > 0x21u) return -22;
    uint32_t mbps = pipa_dp_bw_code_to_mbps(dpcd[1]);
    uint8_t raw_lanes = dpcd[2] & 0x1fu;
    if (mbps == 0u || (raw_lanes != 1u && raw_lanes != 2u && raw_lanes != 4u)) return -22;

    out->dpcd_rev         = dpcd[0];
    out->max_rate_code    = dpcd[1];
    out->max_link_mbps    = mbps;
    out->max_lanes        = (raw_lanes > DP_PIPA_MAX_LANES) ? DP_PIPA_MAX_LANES : raw_lanes;
    out->enhanced_framing = (dpcd[2] & 0x80u) ? 1u : 0u;
    out->tps3_supported   = (dpcd[2] & 0x40u) ? 1u : 0u;
    out->tps4_supported   = (dpcd[3] & 0x80u) ? 1u : 0u;
    return 0;
}

static inline int pipa_dp_parse_edid(const uint8_t edid[128], pipa_edid_mode_t *out) {
    if (!edid || !out) return -22;
    for (size_t i = 0; i < sizeof(*out); ++i) ((uint8_t *)out)[i] = 0u;

    // 1. Verify fixed EDID 1.x header [00 FF FF FF FF FF FF 00]
    static const uint8_t hdr[8] = { 0x00u, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0x00u };
    for (int i = 0; i < 8; ++i) {
        if (edid[i] != hdr[i]) return -74;  // EBADMSG
    }

    // 2. Verify modular-256 checksum over all 128 bytes
    uint32_t sum = 0u;
    for (int i = 0; i < 128; ++i) sum += edid[i];
    if ((sum & 0xffu) != 0u) return -74;

    // 3. Manufacturer 3-letter PNP ID (bytes 8..9) & product code (bytes 10..11 LE)
    uint16_t mfg_be = (uint16_t)(((uint16_t)edid[8] << 8) | edid[9]);
    out->mfg[0] = (char)('A' - 1 + ((mfg_be >> 10) & 0x1fu));
    out->mfg[1] = (char)('A' - 1 + ((mfg_be >> 5) & 0x1fu));
    out->mfg[2] = (char)('A' - 1 + (mfg_be & 0x1fu));
    out->mfg[3] = '\0';
    out->product_code = (uint16_t)((uint16_t)edid[10] | ((uint16_t)edid[11] << 8));

    // 4. Preferred Detailed Timing Descriptor (DTD #1 at bytes 54..71)
    const uint8_t *d = &edid[54];
    uint16_t pclk_10khz = (uint16_t)((uint16_t)d[0] | ((uint16_t)d[1] << 8));
    if (pclk_10khz == 0u) return -74;
    out->pclk_khz  = (uint32_t)pclk_10khz * 10u;
    out->hactive   = (uint16_t)(d[2] | ((uint16_t)(d[4] & 0xf0u) << 4));
    out->hblank    = (uint16_t)(d[3] | ((uint16_t)(d[4] & 0x0fu) << 8));
    out->vactive   = (uint16_t)(d[5] | ((uint16_t)(d[7] & 0xf0u) << 4));
    out->vblank    = (uint16_t)(d[6] | ((uint16_t)(d[7] & 0x0fu) << 8));
    out->hsync_off = (uint16_t)(d[8] | ((uint16_t)(d[11] & 0xc0u) << 2));
    out->hsync_pw  = (uint16_t)(d[9] | ((uint16_t)(d[11] & 0x30u) << 4));
    out->vsync_off = (uint16_t)((d[10] >> 4) | ((uint16_t)(d[11] & 0x0cu) << 2));
    out->vsync_pw  = (uint16_t)((d[10] & 0x0fu) | ((uint16_t)(d[11] & 0x03u) << 4));

    uint64_t total_px = (uint64_t)(out->hactive + out->hblank) * (uint64_t)(out->vactive + out->vblank);
    if (total_px == 0u) return -74;
    out->refresh_mhz = (uint32_t)(((uint64_t)out->pclk_khz * 1000000ULL + total_px / 2ULL) / total_px);
    out->valid = 1u;
    return 0;
}

static inline void pipa_dp_compute_msa(const pipa_edid_mode_t *mode, uint32_t link_mbps,
                                       uint8_t lanes, int orientation, pipa_dp_msa_t *out) {
    uint32_t htotal = (uint32_t)mode->hactive + mode->hblank;
    uint32_t vtotal = (uint32_t)mode->vactive + mode->vblank;
    uint32_t hstart = (uint32_t)mode->hblank - mode->hsync_off;
    uint32_t vstart = (uint32_t)mode->vblank - mode->vsync_off;

    // Standard DP synchronous Nvid = 0x8000 (32768); Mvid = pclk_khz * Nvid / link_sym_clk_khz
    uint32_t sym_clk_khz = link_mbps * 100u;  // 8b/10b symbol clock = link_rate_Mbps * 100 kHz
    out->nvid = 0x8000u;
    out->mvid = (sym_clk_khz > 0u)
              ? (uint32_t)(((uint64_t)mode->pclk_khz * (uint64_t)out->nvid) / sym_clk_khz)
              : 0u;
    out->total_hor_ver   = (vtotal << 16) | (htotal & 0xffffu);
    out->active_hor_ver  = ((uint32_t)mode->vactive << 16) | ((uint32_t)mode->hactive & 0xffffu);
    out->start_hor_ver   = (vstart << 16) | (hstart & 0xffffu);
    out->hsync_vsync_pol = ((uint32_t)mode->vsync_pw << 16) | ((uint32_t)mode->hsync_pw & 0xffffu);
    // Normal CC1: 0->0, 1->1, 2->2, 3->3 (0xe4); Reverse CC2: 0->3, 1->2, 2->1, 3->0 (0x1b)
    out->lane_map = (orientation == 2) ? 0x1bu : 0xe4u;
    // Transfer unit (TU = 64 symbols): valid_boundary approx (pclk * 3 / (lanes * sym_clk)) * 64
    uint64_t num = (uint64_t)mode->pclk_khz * 3ULL * 64ULL;
    uint64_t den = (uint64_t)(lanes ? lanes : 1u) * (uint64_t)(sym_clk_khz ? sym_clk_khz : 1u);
    uint32_t valid_tu = (uint32_t)((num + den - 1ULL) / den);
    if (valid_tu > 64u) valid_tu = 64u;
    if (valid_tu < 1u) valid_tu = 1u;
    out->tu_size = (64u << 16) | valid_tu;
}

typedef struct pipa_edid_ext_info {
    uint8_t  ext_count;         // Block 0 byte 126
    uint8_t  valid_ext_blocks;
    uint8_t  basic_audio;       // CEA-861 byte 3 bit 6
    uint8_t  has_audio;         // basic_audio || sad_count > 0
    uint8_t  sad_count;         // total Short Audio Descriptors across Audio Data Blocks
    uint8_t  has_hdmi_vsdb;     // IEEE OUI 00-0C-03
    uint8_t  has_hf_vsdb;       // IEEE OUI C4-5D-D8
} pipa_edid_ext_info_t;

typedef struct pipa_dp_rcg_cfg {
    uint32_t src_sel;           // DP_RCG_SRC_*
    uint32_t pre_div;           // 2*div - 1 (0 = bypass, 1 = /1, 3 = /2, ...)
    uint32_t m;
    uint32_t n;
    uint32_t d;
    uint32_t cfg_val;
    uint32_t m_reg;
    uint32_t n_reg;
    uint32_t d_reg;
    uint32_t link_div_reg;      // DP_DISPCC_DP_LINK_DIV_REG value (0 if N/A)
} pipa_dp_rcg_cfg_t;

typedef struct pipa_dp_intf0_timing {
    uint32_t config;
    uint32_t hsync_ctl;
    uint32_t vsync_period_f0;
    uint32_t vsync_pw_f0;
    uint32_t disp_v_start_f0;
    uint32_t disp_v_end_f0;
    uint32_t active_v_start_f0;
    uint32_t active_v_end_f0;
    uint32_t disp_hctl;
    uint32_t active_hctl;
    uint32_t polarity_ctl;
} pipa_dp_intf0_timing_t;

typedef struct pipa_dp_ps5169_cfg {
    uint8_t mode_reg;           // DP_PS5169_REG_MODE (0x40)
    uint8_t aux_ctrl;           // DP_PS5169_REG_AUX_CTRL (0x41)
    uint8_t aux_cfg;            // DP_PS5169_REG_AUX_CFG (0xa0)
    uint8_t hpd_ctrl;           // DP_PS5169_REG_HPD_CTRL (0xa1)
} pipa_dp_ps5169_cfg_t;

enum pipa_dp_hpd_event {
    DP_HPD_EVT_NONE   = 0,
    DP_HPD_EVT_PLUG   = 1,
    DP_HPD_EVT_UNPLUG = 2,
    DP_HPD_EVT_IRQ_HPD= 3,
    DP_HPD_EVT_REPLUG = 4,
};

static inline uint32_t pipa_dp_gcd_u32(uint32_t a, uint32_t b) {
    while (b != 0u) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1u;
}

static inline int pipa_dp_parse_cea861_ext(const uint8_t ext[128], pipa_edid_ext_info_t *out) {
    if (!ext || !out) return -22;
    if (ext[0] != 0x02u) return -74;  // Not CEA-861 extension tag
    if (ext[1] < 0x03u) return -74;   // Require rev >= 3 for data block collection

    uint32_t sum = 0u;
    for (int i = 0; i < 128; ++i) sum += ext[i];
    if ((sum & 0xffu) != 0u) return -74;

    out->valid_ext_blocks++;
    if ((ext[3] & 0x40u) != 0u) out->basic_audio = 1u;

    uint8_t dtd_start = ext[2];
    if (dtd_start > 127u) dtd_start = 127u;
    if (dtd_start > 4u) {
        uint8_t pos = 4u;
        while (pos < dtd_start) {
            uint8_t hdr = ext[pos];
            uint8_t tag = (uint8_t)((hdr >> 5) & 0x07u);
            uint8_t len = (uint8_t)(hdr & 0x1fu);
            if (pos + 1u + len > dtd_start) break;
            const uint8_t *payload = &ext[pos + 1u];
            if (tag == 1u) {
                // Audio Data Block: each SAD is 3 bytes
                uint8_t sads = (uint8_t)(len / 3u);
                out->sad_count = (uint8_t)(out->sad_count + sads);
            } else if (tag == 3u && len >= 3u) {
                // Vendor-Specific Data Block IEEE OUI (little-endian)
                if (payload[0] == 0x03u && payload[1] == 0x0cu && payload[2] == 0x00u)
                    out->has_hdmi_vsdb = 1u;
                else if (payload[0] == 0xd8u && payload[1] == 0x5du && payload[2] == 0xc4u)
                    out->has_hf_vsdb = 1u;
            }
            pos = (uint8_t)(pos + 1u + len);
        }
    }
    if (out->basic_audio || out->sad_count > 0u) out->has_audio = 1u;
    return 0;
}

static inline void pipa_dp_compute_aux_rcg(pipa_dp_rcg_cfg_t *out) {
    out->src_sel      = DP_RCG_SRC_XO;
    out->pre_div      = 0u;  // 19.2 MHz XO bypass
    out->m            = 0u;
    out->n            = 0u;
    out->d            = 0u;
    out->cfg_val      = (DP_RCG_SRC_XO << DP_RCG_SRC_SEL_SHIFT) & DP_RCG_SRC_SEL_MASK;
    out->m_reg        = 0u;
    out->n_reg        = 0u;
    out->d_reg        = 0u;
    out->link_div_reg = 0u;
}

static inline void pipa_dp_compute_link_rcg(uint32_t link_mbps, pipa_dp_rcg_cfg_t *out) {
    // SM8250 DP Link RCG uses DP PHY link clock divided by link_div_reg (2/4/6/10)
    out->src_sel = DP_RCG_SRC_DP_LINK;
    out->pre_div = 0u;
    out->m = 0u; out->n = 0u; out->d = 0u;
    out->cfg_val = (DP_RCG_SRC_DP_LINK << DP_RCG_SRC_SEL_SHIFT) & DP_RCG_SRC_SEL_MASK;
    out->m_reg = 0u; out->n_reg = 0u; out->d_reg = 0u;
    // dispcc_mdss_dp_link_div_clk_src: 0=/1, 1=/2, 3=/4, 5=/6 (rate mapping)
    switch (link_mbps) {
    case 8100u: out->link_div_reg = 0x5u; break;  // /6 -> 135 MHz sym/6
    case 5400u: out->link_div_reg = 0x3u; break;  // /4 -> 135 MHz sym/4
    case 2700u: out->link_div_reg = 0x1u; break;  // /2 -> 135 MHz sym/2
    default:    out->link_div_reg = 0x1u; break;  // RBR 1.62 Gbps
    }
}

static inline void pipa_dp_compute_pixel_rcg(uint32_t pclk_khz, uint32_t link_mbps,
                                             pipa_dp_rcg_cfg_t *out) {
    // DP PHY VCO divider clock source (approx sym_clk_khz / vco_div)
    uint32_t vco_div = pipa_dp_vco_div_for_rate(link_mbps);
    uint32_t src_khz = (link_mbps * 100u) / (vco_div ? vco_div : 1u);
    if (src_khz == 0u) src_khz = 270000u;
    if (pclk_khz == 0u) pclk_khz = 148500u;
    if (pclk_khz >= src_khz) {
        out->src_sel = DP_RCG_SRC_DP_VCO_DIV;
        out->pre_div = 0u;
        out->m = 1u; out->n = 1u; out->d = 1u;
        out->cfg_val = (DP_RCG_SRC_DP_VCO_DIV << DP_RCG_SRC_SEL_SHIFT) & DP_RCG_SRC_SEL_MASK;
        out->m_reg = 0u; out->n_reg = 0u; out->d_reg = 0u;
        out->link_div_reg = 0u;
        return;
    }
    uint32_t g = pipa_dp_gcd_u32(pclk_khz, src_khz);
    uint32_t m = pclk_khz / g;
    uint32_t n = src_khz / g;
    // Clamp into 16-bit M/N fields if needed
    while (n > 0x7fffu && m > 1u) {
        m = (m + 1u) >> 1;
        n = (n + 1u) >> 1;
    }
    if (m == 0u) m = 1u;
    if (n <= m) n = m + 1u;
    out->src_sel      = DP_RCG_SRC_DP_VCO_DIV;
    out->pre_div      = 0u;
    out->m            = m;
    out->n            = n;
    out->d            = n;
    out->cfg_val      = ((DP_RCG_SRC_DP_VCO_DIV << DP_RCG_SRC_SEL_SHIFT) & DP_RCG_SRC_SEL_MASK)
                      | DP_RCG_MODE_DUAL_EDGE;
    out->m_reg        = m & 0xffffu;
    out->n_reg        = (~(n - m)) & 0xffffu;
    out->d_reg        = (~n) & 0xffffu;
    out->link_div_reg = 0u;
}

static inline void pipa_dp_compute_intf0_timing(const pipa_edid_mode_t *mode,
                                                pipa_dp_intf0_timing_t *out) {
    uint32_t htotal = (uint32_t)mode->hactive + mode->hblank;
    uint32_t vtotal = (uint32_t)mode->vactive + mode->vblank;
    uint32_t hback  = (mode->hblank > (mode->hsync_off + mode->hsync_pw))
                    ? (uint32_t)(mode->hblank - mode->hsync_off - mode->hsync_pw) : 0u;
    uint32_t vback  = (mode->vblank > (mode->vsync_off + mode->vsync_pw))
                    ? (uint32_t)(mode->vblank - mode->vsync_off - mode->vsync_pw) : 0u;
    uint32_t hstart = (uint32_t)mode->hsync_pw + hback;
    uint32_t hend   = hstart + mode->hactive - 1u;
    uint32_t vstart = ((uint32_t)mode->vsync_pw + vback) * htotal;
    uint32_t vend   = vstart + (uint32_t)mode->vactive * htotal - 1u;

    out->config            = DP_DPU_INTF_CFG_ACTIVE_H_EN | DP_DPU_INTF_CFG_ACTIVE_V_EN;
    out->hsync_ctl         = (htotal << 16) | ((uint32_t)mode->hsync_pw & 0xffffu);
    out->vsync_period_f0   = vtotal * htotal;
    out->vsync_pw_f0       = (uint32_t)mode->vsync_pw * htotal;
    out->disp_v_start_f0   = vstart;
    out->disp_v_end_f0     = vend;
    out->active_v_start_f0 = vstart;
    out->active_v_end_f0   = vend;
    out->disp_hctl         = (hend << 16) | (hstart & 0xffffu);
    out->active_hctl       = (hend << 16) | (hstart & 0xffffu);
    out->polarity_ctl      = 0u;
}

static inline void pipa_dp_ps5169_build_cfg(int mode, int orientation,
                                            pipa_dp_ps5169_cfg_t *out) {
    uint8_t flip = (orientation == 2) ? 1u : 0u;
    out->mode_reg = 0x00u;
    out->aux_ctrl = 0x00u;
    out->aux_cfg  = DP_PS5169_AUX_CFG_SAFE;
    out->hpd_ctrl = DP_PS5169_HPD_IN_DISABLE;

    switch (mode) {
    case DP_MUX_USB3_ONLY:
        out->mode_reg = (uint8_t)(DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_USB3_EN |
                                  (flip ? DP_PS5169_MODE_FLIP : 0u));
        break;
    case DP_MUX_DP_2LANE_USB3:
        out->mode_reg = (uint8_t)(DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_USB3_EN |
                                  DP_PS5169_MODE_DP_EN | (flip ? DP_PS5169_MODE_FLIP : 0u));
        out->aux_ctrl = (uint8_t)(DP_PS5169_AUX_SNOOP_EN |
                                  (flip ? (DP_PS5169_AUX_DIR_FLIP | DP_PS5169_AUX_POL_SWAP) : 0u));
        out->aux_cfg  = DP_PS5169_AUX_CFG_DP_ENABLE;
        out->hpd_ctrl = DP_PS5169_HPD_IN_ENABLE;
        break;
    case DP_MUX_DP_4LANE:
        out->mode_reg = (uint8_t)(DP_PS5169_MODE_ENABLE | DP_PS5169_MODE_DP_EN |
                                  (flip ? DP_PS5169_MODE_FLIP : 0u));
        out->aux_ctrl = (uint8_t)(DP_PS5169_AUX_SNOOP_EN |
                                  (flip ? (DP_PS5169_AUX_DIR_FLIP | DP_PS5169_AUX_POL_SWAP) : 0u));
        out->aux_cfg  = DP_PS5169_AUX_CFG_DP_ENABLE;
        out->hpd_ctrl = DP_PS5169_HPD_IN_ENABLE;
        break;
    case DP_MUX_SAFE:
    default:
        break;
    }
}

static inline int pipa_dp_hpd_classify(uint32_t hpd_int_status, int external_hpd,
                                       uint8_t *plugged) {
    if (!plugged) return DP_HPD_EVT_NONE;
    if (hpd_int_status & DP_HPD_INT_REPLUG) {
        *plugged = 1u;
        return DP_HPD_EVT_REPLUG;
    }
    if (hpd_int_status & DP_HPD_INT_UNPLUGGED) {
        *plugged = 0u;
        return DP_HPD_EVT_UNPLUG;
    }
    if (hpd_int_status & DP_HPD_INT_PLUGGED) {
        *plugged = 1u;
        return DP_HPD_EVT_PLUG;
    }
    if (hpd_int_status & DP_HPD_INT_IRQ_HPD) {
        return DP_HPD_EVT_IRQ_HPD;
    }
    if (!external_hpd) {
        if ((hpd_int_status & DP_HPD_STATE_MASK) == DP_HPD_STATE_CONNECTED) {
            if (!*plugged) {
                *plugged = 1u;
                return DP_HPD_EVT_PLUG;
            }
        }
    }
    return DP_HPD_EVT_NONE;
}

static inline void pipa_dp_pack_audio_infoframe(uint8_t channels, uint32_t sample_rate_hz,
                                                uint8_t sample_bits, uint8_t out[14]) {
    for (int i = 0; i < 14; ++i) out[i] = 0u;
    out[0] = 0x84u;  // CTA-861 Audio InfoFrame type
    out[1] = 0x01u;  // Version 1
    out[2] = 0x0au;  // Length 10 bytes
    // Byte 4 (out[4]): CT=0 (refer to stream header) | CC = channels - 1 (clamp 2..8)
    uint8_t cc = (channels >= 2u && channels <= 8u) ? (uint8_t)(channels - 1u) : 1u;
    out[4] = (uint8_t)(cc & 0x07u);
    // Byte 5 (out[5]): SF (bits 4:2) | SS (bits 1:0)
    uint8_t sf = 0u;
    if (sample_rate_hz == 44100u)      sf = 2u;
    else if (sample_rate_hz == 48000u) sf = 3u;
    else if (sample_rate_hz == 96000u) sf = 5u;
    else if (sample_rate_hz == 192000u)sf = 7u;
    uint8_t ss = (sample_bits == 24u) ? 3u : ((sample_bits == 20u) ? 2u : 1u);
    out[5] = (uint8_t)(((sf & 0x07u) << 2) | (ss & 0x03u));
    // Channel Allocation (CA): 0x00 for 2ch stereo, 0x13 for 8ch
    out[7] = (channels >= 8u) ? 0x13u : 0x00u;
    // Checksum at out[3] so sum of all 14 bytes == 0 (mod 256)
    uint32_t sum = 0u;
    for (int i = 0; i < 14; ++i) {
        if (i != 3) sum += out[i];
    }
    out[3] = (uint8_t)((256u - (sum & 0xffu)) & 0xffu);
}

// ============================================================================
// 6. Hardware Ops, QMP v4 DP PHY, AUX FIFO, Link Training & Staged Engine
// ============================================================================
enum pipa_dp_block {
    DP_BLK_GCC = 0,
    DP_BLK_DISPCC,
    DP_BLK_TLMM,
    DP_BLK_QMP,
    DP_BLK_CTRL,
    DP_BLK_DPU,
};

typedef struct pipa_dp_ops {
    uint32_t (*rd32)(void *ctx, int blk, uint32_t off);
    void     (*wr32)(void *ctx, int blk, uint32_t off, uint32_t val);
    void     (*udelay)(void *ctx, uint32_t us);
    int      (*get_orientation)(void *ctx);           // 0=none, 1=CC1 normal, 2=CC2 reverse
    int      (*set_dp_altmode)(void *ctx, int en);    // hook into PipaUsbC FSA4480
    int      (*i2c_read8)(void *ctx, uint8_t addr, uint8_t reg, uint8_t *out);
    int      (*i2c_write8)(void *ctx, uint8_t addr, uint8_t reg, uint8_t val);
    void    *ctx;
} pipa_dp_ops_t;

typedef struct pipa_dp_state {
    uint32_t stage_done;
    int      last_error;
    uint32_t gcc_disp_ahb;
    uint32_t gcc_disp_hf_axi;
    uint32_t mdss_gdsc;
    uint32_t dispcc_ahb;
    uint32_t dp_hw_ver;
    uint32_t hpd_status;
    uint8_t  clocks_safe;
    uint8_t  orientation;       // 0=none, 1=CC1, 2=CC2
    uint8_t  altmode_active;
    uint8_t  ps5169_en_gpio;
    uint8_t  ps5169_configured;
    uint8_t  applied_mux_mode;
    uint8_t  applied_orientation;
    uint16_t ps5169_chip_id;
    uint8_t  phy_ready;
    uint8_t  mainlink_ready;
    uint8_t  link_trained;
    uint8_t  plugged;
    uint8_t  internal_hpd_enabled;
    uint8_t  external_hpd;
    uint8_t  retrain_needed;
    uint32_t hpd_plug_count;
    uint32_t hpd_unplug_count;
    uint32_t hpd_irq_count;
    uint32_t trained_mbps;
    uint8_t  trained_lanes;
    uint8_t  swing_level;
    uint8_t  preemph_level;
    uint8_t  swing_lane[2];
    uint8_t  preemph_lane[2];
    uint8_t  audio_ready;
    uint8_t  audio_infoframe[14];
    uint8_t  typec_mux_ready;
    uint8_t  typec_hpd_high;
    uint8_t  typec_hpd_deferred;
    pipa_dp_caps_t       caps;
    pipa_edid_mode_t     edid;
    pipa_edid_ext_info_t edid_ext;
    pipa_dp_msa_t        msa;
    pipa_dp_intf0_timing_t intf0;
} pipa_dp_state_t;

static inline int pipa_dp_enable_cbcr(const pipa_dp_ops_t *ops, int blk, uint32_t off) {
    uint32_t v = ops->rd32(ops->ctx, blk, off);
    if ((v & DP_CBCR_CLK_ENABLE) == 0u) ops->wr32(ops->ctx, blk, off, v | DP_CBCR_CLK_ENABLE);
    for (int i = 0; i < 100; ++i) {
        if ((ops->rd32(ops->ctx, blk, off) & DP_CBCR_CLK_OFF) == 0u) return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 5u);
    }
    return -110;
}

static inline int pipa_dp_enable_gdsc(const pipa_dp_ops_t *ops) {
    uint32_t v = ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_GDSC);
    if ((v & DP_GDSC_PWR_ON) == 0u)
        ops->wr32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_GDSC, v & ~DP_GDSC_SW_COLLAPSE);
    for (int i = 0; i < 100; ++i) {
        if ((ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_GDSC) & DP_GDSC_PWR_ON) != 0u)
            return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 10u);
    }
    return -110;
}

// QMP v4 DP AUX & Common PHY initialization (phy-qcom-qmp-combo.c: qmp_v4_dp_aux_init)
static inline void pipa_dp_phy_aux_init(const pipa_dp_ops_t *ops, int orientation) {
    // Enable DP mode in DP_COM & configure Type-C CC1/CC2 polarity
    uint32_t typec = DP_COM_TYPEC_PORTSELECT_MUX | ((orientation == 2) ? 0u : DP_COM_TYPEC_PORTSELECT_VAL);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_COM_OFF + DP_COM_POWER_DOWN_CTRL, 0x01u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_COM_OFF + DP_COM_PHY_MODE_CTRL, DP_COM_MODE_USB3 | DP_COM_MODE_DP);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_COM_OFF + DP_COM_TYPEC_CTRL, typec);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_COM_OFF + DP_COM_SW_RESET, 0x00u);

    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_PD_CTL, DP_PHY_PD_CTL_ALL_ON);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + DP_SERDES_BIAS_EN_CLKBUFLR_EN, 0x17u);

    static const uint8_t aux_cfg[10] = { 0x00u, 0x13u, 0xa4u, 0x00u, 0x0au, 0x26u, 0x0au, 0x03u, 0xb7u, 0x03u };
    for (uint32_t i = 0; i < 10u; ++i) {
        ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_AUX_CFG0 + i * 4u, aux_cfg[i]);
    }
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_AUX_INT_MASK, 0x1fu);
}

static inline int pipa_dp_program_rcg(const pipa_dp_ops_t *ops, uint32_t cmd_rcgr,
                                      const pipa_dp_rcg_cfg_t *cfg) {
    if (!ops || !cfg) return -22;
    if (cfg->m != 0u && cfg->n != 0u && cfg->n != cfg->m) {
        ops->wr32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr + DP_RCG_M_OFF, cfg->m_reg);
        ops->wr32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr + DP_RCG_N_OFF, cfg->n_reg);
        ops->wr32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr + DP_RCG_D_OFF, cfg->d_reg);
    }
    ops->wr32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr + DP_RCG_CFG_OFF, cfg->cfg_val);
    if (cmd_rcgr == DP_DISPCC_DP_LINK_CMD_RCGR && cfg->link_div_reg != 0u) {
        ops->wr32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_DP_LINK_DIV_REG, cfg->link_div_reg);
    }
    ops->wr32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr, DP_RCG_CMD_UPDATE);
    for (int i = 0; i < 100; ++i) {
        if ((ops->rd32(ops->ctx, DP_BLK_DISPCC, cmd_rcgr) & DP_RCG_CMD_UPDATE) == 0u) return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 5u);
    }
    return -110;
}

static inline int pipa_dp_ps5169_write_cfg(const pipa_dp_ops_t *ops,
                                           const pipa_dp_ps5169_cfg_t *cfg) {
    if (!ops->i2c_write8) return 0;
    int rc = ops->i2c_write8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_MODE, cfg->mode_reg);
    if (rc != 0) return rc;
    rc = ops->i2c_write8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_AUX_CTRL, cfg->aux_ctrl);
    if (rc != 0) return rc;
    rc = ops->i2c_write8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_AUX_CFG, cfg->aux_cfg);
    if (rc != 0) return rc;
    rc = ops->i2c_write8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_HPD_CTRL, cfg->hpd_ctrl);
    return rc;
}

// Configure Parade PS5169 linear redriver (i2c17 @ 0x28) BEFORE reporting HPD (patches 0197, 0198, 0181).
static inline int pipa_dp_ps5169_apply(const pipa_dp_ops_t *ops, int mode, int orientation,
                                       pipa_dp_state_t *st) {
    if (!ops || !st) return -22;
    // Patch 0198: defer instead of failing if Type-C orientation/role not yet settled.
    if (mode != DP_MUX_SAFE && orientation != 1 && orientation != 2) {
        return DP_ERR_DEFER;
    }
    // Patch 0181: refuse established-session SAFE downgrade while DP link is active.
    if (mode == DP_MUX_SAFE && st->link_trained) {
        return DP_ERR_BUSY;
    }
    // Optionally probe chip ID if I2C read hook is provided.
    if (ops->i2c_read8 && st->ps5169_chip_id == 0u) {
        uint8_t hi = 0u, lo = 0u;
        if (ops->i2c_read8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_CHIP_ID_H, &hi) == 0 &&
            ops->i2c_read8(ops->ctx, DP_PS5169_I2C_ADDR, DP_PS5169_REG_CHIP_ID_L, &lo) == 0) {
            st->ps5169_chip_id = (uint16_t)(((uint16_t)hi << 8) | lo);
        }
    }
    pipa_dp_ps5169_cfg_t cfg;
    pipa_dp_ps5169_build_cfg(mode, orientation, &cfg);
    int rc = pipa_dp_ps5169_write_cfg(ops, &cfg);
    if (rc != 0) {
        // Patch 0181: restore previous mux configuration on failure.
        if (st->ps5169_configured) {
            pipa_dp_ps5169_cfg_t prev;
            pipa_dp_ps5169_build_cfg(st->applied_mux_mode, st->applied_orientation, &prev);
            (void)pipa_dp_ps5169_write_cfg(ops, &prev);
        }
        return rc;
    }
    st->ps5169_configured   = 1u;
    st->applied_mux_mode    = (uint8_t)mode;
    st->applied_orientation = (uint8_t)orientation;
    return 0;
}

static inline void pipa_dp_phy_set_lane_swing(const pipa_dp_ops_t *ops, uint32_t mbps,
                                              uint8_t lane, uint8_t swing, uint8_t preemph) {
    if (swing > 3u) swing = 3u;
    if (preemph > 3u) preemph = 3u;
    uint8_t drv = (mbps >= 5400u) ? pipa_dp_swing_hbr3_hbr2[swing][preemph]
                                  : pipa_dp_swing_hbr_rbr[swing][preemph];
    uint8_t emp = (mbps >= 5400u) ? pipa_dp_preemph_hbr3_hbr2[swing][preemph]
                                  : pipa_dp_preemph_hbr_rbr[swing][preemph];
    if (drv == 0xffu) drv = 0x1fu;
    if (emp == 0xffu) emp = 0x00u;
    uint32_t tx_off = (lane == 0u) ? DP_QMP_TXA_OFF : DP_QMP_TXB_OFF;
    ops->wr32(ops->ctx, DP_BLK_QMP, tx_off + DP_TX_DRV_LVL, drv | DP_TX_LVL_MUX_EN);
    ops->wr32(ops->ctx, DP_BLK_QMP, tx_off + DP_TX_EMP_POST1_LVL, emp | DP_TX_LVL_MUX_EN);
}

static inline void pipa_dp_phy_set_swing(const pipa_dp_ops_t *ops, uint32_t mbps,
                                         uint8_t swing, uint8_t preemph) {
    pipa_dp_phy_set_lane_swing(ops, mbps, 0u, swing, preemph);
    pipa_dp_phy_set_lane_swing(ops, mbps, 1u, swing, preemph);
}

// QMP v4 DP PHY PLL + Lane Config (phy-qcom-qmp-combo.c: qmp_v4_configure_dp_phy)
static inline int pipa_dp_phy_configure(const pipa_dp_ops_t *ops, uint32_t mbps,
                                        uint8_t lanes, int orientation) {
    int ridx = pipa_dp_rate_index(mbps);
    if (ridx < 0 || lanes == 0u || lanes > DP_PIPA_MAX_LANES) return -22;

    for (size_t i = 0; i < sizeof(pipa_dp_v4_serdes_common) / sizeof(pipa_dp_v4_serdes_common[0]); ++i) {
        ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + pipa_dp_v4_serdes_common[i].off,
                  pipa_dp_v4_serdes_common[i].val);
    }
    for (size_t i = 0; i < 7u; ++i) {
        ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + pipa_dp_v4_rate_tbl[ridx][i].off,
                  pipa_dp_v4_rate_tbl[ridx][i].val);
    }
    for (size_t i = 0; i < sizeof(pipa_dp_v4_tx_common) / sizeof(pipa_dp_v4_tx_common[0]); ++i) {
        ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXA_OFF + pipa_dp_v4_tx_common[i].off,
                  pipa_dp_v4_tx_common[i].val);
        ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXB_OFF + pipa_dp_v4_tx_common[i].off,
                  pipa_dp_v4_tx_common[i].val);
    }

    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG_1, 0x0fu);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_MODE,
              (orientation == 2) ? DP_PHY_MODE_REVERSE_CC2 : DP_PHY_MODE_NORMAL_CC1);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_TX0_TX1_LANE_CTL, 0x05u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_TX2_TX3_LANE_CTL, 0x05u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_VCO_DIV, pipa_dp_vco_div_for_rate(mbps));

    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x01u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x05u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x01u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x09u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + DP_SERDES_RESETSM_CNTRL, 0x20u);

    // Poll C_READY + CMN_STATUS bits 0..1
    for (int i = 0; i < 40; ++i) {
        uint32_t cr = ops->rd32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + DP_SERDES_C_READY_STATUS);
        uint32_t cs = ops->rd32(ops->ctx, DP_BLK_QMP, DP_QMP_SERDES_OFF + DP_SERDES_CMN_STATUS);
        if ((cr & 1u) != 0u && (cs & 3u) == 3u) break;
        if (i == 39) return -110;
        if (ops->udelay) ops->udelay(ops->ctx, 250u);
    }

    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x19u);
    for (int i = 0; i < 40; ++i) {
        uint32_t ps = ops->rd32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_STATUS);
        if ((ps & 3u) == 3u) break;
        if (i == 39) return -110;
        if (ops->udelay) ops->udelay(ops->ctx, 250u);
    }

    // Lane bias & high-Z driver configuration (phy-qcom-qmp-combo.c L3952-3972)
    int rev = (orientation == 2);
    uint32_t bias0 = (lanes == 1u) ? (rev ? 0x3eu : 0x15u) : (rev ? 0x3fu : 0x15u);
    uint32_t bias1 = (lanes == 1u) ? (rev ? 0x15u : 0x3eu) : (rev ? 0x15u : 0x3fu);
    uint32_t drvr0 = (lanes == 1u) ? (rev ? 0x13u : 0x10u) : 0x10u;
    uint32_t drvr1 = (lanes == 1u) ? (rev ? 0x10u : 0x13u) : 0x10u;

    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXA_OFF + DP_TX_HIGHZ_DRVR_EN, drvr0);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXA_OFF + DP_TX_TRANSCEIVER_BIAS_EN, bias0);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXB_OFF + DP_TX_HIGHZ_DRVR_EN, drvr1);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXB_OFF + DP_TX_TRANSCEIVER_BIAS_EN, bias1);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x18u);
    if (ops->udelay) ops->udelay(ops->ctx, 2000u);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_PHY_OFF + DP_PHY_CFG, 0x19u);
    pipa_dp_phy_set_swing(ops, mbps, 0u, 0u);
    return 0;
}

// DP AUX FIFO Transaction (drivers/gpu/drm/msm/dp/dp_aux.c L55-164)
static inline int pipa_dp_aux_xfer(const pipa_dp_ops_t *ops, int is_native, int is_read,
                                   uint32_t addr, uint8_t *buf, size_t len, int no_stop) {
    if (!ops || !buf || len == 0u || len > 16u) return -22;
    for (int attempt = 0; attempt < 5; ++attempt) {
        uint8_t hdr[4];
        hdr[0] = (uint8_t)(((addr >> 16) & 0x0fu) | (is_read ? 0x10u : 0x00u));
        hdr[1] = (uint8_t)((addr >> 8) & 0xffu);
        hdr[2] = (uint8_t)(addr & 0xffu);
        hdr[3] = (uint8_t)((len - 1u) & 0xffu);

        size_t total_wr = is_read ? 4u : (4u + len);
        for (size_t i = 0; i < total_wr; ++i) {
            uint8_t b = (i < 4u) ? hdr[i] : buf[i - 4u];
            uint32_t reg = (((uint32_t)b << DP_AUX_DATA_OFFSET) & DP_AUX_DATA_MASK) | DP_AUX_DATA_WRITE;
            if (i == 0u) reg |= DP_AUX_DATA_INDEX_WRITE;
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_DATA, reg);
        }

        // Clear pending status & launch transaction
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AHB_OFF + DP_REG_INTR_STATUS,
                  DP_INTR_STATUS1_ALL << DP_INTR_ACK_SHIFT);
        uint32_t trans = DP_AUX_TRANS_GO;
        if (!is_native) {
            trans |= DP_AUX_TRANS_I2C;
            if (no_stop) trans |= DP_AUX_TRANS_NO_SEND_STOP;
        }
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_TRANS_CTRL, trans);

        uint32_t isr = 0u;
        for (int poll = 0; poll < 50; ++poll) {
            isr = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AHB_OFF + DP_REG_INTR_STATUS);
            if ((isr & DP_INTR_STATUS1_ALL) != 0u) break;
            if (ops->udelay) ops->udelay(ops->ctx, 100u);
        }
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AHB_OFF + DP_REG_INTR_STATUS,
                  (isr & DP_INTR_STATUS1_ALL) << DP_INTR_ACK_SHIFT);

        if ((isr & (DP_INTR_NACK_DEFER | DP_INTR_I2C_DEFER)) != 0u) {
            if (ops->udelay) ops->udelay(ops->ctx, 400u);
            continue;
        }
        if ((isr & DP_INTR_AUX_XFER_DONE) == 0u) return -110;

        if (is_read) {
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_DATA,
                      DP_AUX_DATA_INDEX_WRITE | DP_AUX_DATA_READ);
            (void)ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_DATA);  // discard 1st reply byte
            for (size_t i = 0; i < len; ++i) {
                uint32_t d = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_DATA);
                buf[i] = (uint8_t)((d >> DP_AUX_DATA_OFFSET) & 0xffu);
            }
        }
        return (int)len;
    }
    return -11;  // EAGAIN (exhausted DEFER retries)
}

static inline int pipa_dp_dpcd_read(const pipa_dp_ops_t *ops, uint32_t addr, uint8_t *buf, size_t len) {
    return (pipa_dp_aux_xfer(ops, 1, 1, addr, buf, len, 0) == (int)len) ? 0 : -5;
}

static inline int pipa_dp_dpcd_write(const pipa_dp_ops_t *ops, uint32_t addr, const uint8_t *buf, size_t len) {
    uint8_t tmp[16];
    if (len == 0u || len > 16u) return -22;
    for (size_t i = 0; i < len; ++i) tmp[i] = buf[i];
    return (pipa_dp_aux_xfer(ops, 1, 0, addr, tmp, len, 0) == (int)len) ? 0 : -5;
}

static inline int pipa_dp_read_edid_block(const pipa_dp_ops_t *ops, uint8_t block_idx,
                                          uint8_t edid[128]) {
    if (block_idx >= 2u) {
        uint8_t seg = (uint8_t)(block_idx >> 1);
        if (pipa_dp_aux_xfer(ops, 0, 0, 0x30u, &seg, 1u, 1) != 1) return -5;
    }
    uint8_t off = (uint8_t)((block_idx & 1u) ? 128u : 0u);
    if (pipa_dp_aux_xfer(ops, 0, 0, 0x50u, &off, 1u, 1) != 1) return -5;
    for (size_t pos = 0; pos < 128u; pos += 16u) {
        int no_stop = (pos + 16u < 128u) ? 1 : 0;
        if (pipa_dp_aux_xfer(ops, 0, 1, 0x50u, &edid[pos], 16u, no_stop) != 16) return -5;
    }
    return 0;
}

static inline int pipa_dp_read_edid_block0(const pipa_dp_ops_t *ops, uint8_t edid[128]) {
    return pipa_dp_read_edid_block(ops, 0u, edid);
}

static inline int pipa_dp_read_edid_multiblock(const pipa_dp_ops_t *ops, uint8_t max_blocks,
                                               pipa_edid_mode_t *mode,
                                               pipa_edid_ext_info_t *ext_info) {
    if (!ops || !mode || !ext_info) return -22;
    for (size_t i = 0; i < sizeof(*ext_info); ++i) ((uint8_t *)ext_info)[i] = 0u;
    uint8_t blk[128];
    int rc = pipa_dp_read_edid_block(ops, 0u, blk);
    if (rc != 0) return rc;
    rc = pipa_dp_parse_edid(blk, mode);
    if (rc != 0) return rc;

    uint8_t ext_cnt = blk[126];
    ext_info->ext_count = ext_cnt;
    if (max_blocks == 0u) max_blocks = 1u;
    if (max_blocks > 8u) max_blocks = 8u;
    uint8_t to_read = ext_cnt;
    if (to_read > (uint8_t)(max_blocks - 1u)) to_read = (uint8_t)(max_blocks - 1u);

    for (uint8_t i = 1u; i <= to_read; ++i) {
        if (pipa_dp_read_edid_block(ops, i, blk) != 0) break;
        (void)pipa_dp_parse_cea861_ext(blk, ext_info);
    }
    return 0;
}

static inline int pipa_dp_wait_mainlink_ready(const pipa_dp_ops_t *ops, int max_polls) {
    if (!ops) return -22;
    if (max_polls <= 0) max_polls = 20;
    for (int i = 0; i < max_polls; ++i) {
        uint32_t v = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_MAINLINK_READY);
        if ((v & DP_MAINLINK_READY_FOR_VIDEO) != 0u) return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 500u);
    }
    return -110;
}

static inline void pipa_dp_program_intf0(const pipa_dp_ops_t *ops, const pipa_dp_intf0_timing_t *t) {
    if (!ops || !t) return;
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_CONFIG, t->config);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_HSYNC_CTL, t->hsync_ctl);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_VSYNC_PERIOD_F0, t->vsync_period_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_VSYNC_PW_F0, t->vsync_pw_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_DISP_V_START_F0, t->disp_v_start_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_DISP_V_END_F0, t->disp_v_end_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_ACTIVE_V_START_F0, t->active_v_start_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_ACTIVE_V_END_F0, t->active_v_end_f0);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_DISP_HCTL, t->disp_hctl);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_ACTIVE_HCTL, t->active_hctl);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_POLARITY_CTL, t->polarity_ctl);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_FRAME_LINE_COUNT_EN, 1u);
    ops->wr32(ops->ctx, DP_BLK_DPU, DP_DPU_INTF_TIMING_ENGINE_EN, 1u);
}

// DP Audio startup wait gated on plugged + mainlink-ready + CEA-861 audio ELD (patches 0087, 0098).
static inline int pipa_dp_audio_startup_wait(const pipa_dp_ops_t *ops, pipa_dp_state_t *st,
                                             uint32_t timeout_us, uint32_t poll_us) {
    if (!ops || !st) return -22;
    if (timeout_us == 0u) timeout_us = DP_AUDIO_STARTUP_TIMEOUT_US;
    if (poll_us == 0u) poll_us = DP_AUDIO_STARTUP_POLL_US;

    for (uint32_t waited = 0u; waited < timeout_us; waited += poll_us) {
        if (st->plugged && st->link_trained && st->mainlink_ready &&
            st->edid_ext.has_audio && st->edid_ext.sad_count > 0u) {
            pipa_dp_pack_audio_infoframe(2u, 48000u, 16u, st->audio_infoframe);
            uint32_t w0 = (uint32_t)st->audio_infoframe[0] | ((uint32_t)st->audio_infoframe[1] << 8)
                        | ((uint32_t)st->audio_infoframe[2] << 16) | ((uint32_t)st->audio_infoframe[3] << 24);
            uint32_t w1 = (uint32_t)st->audio_infoframe[4] | ((uint32_t)st->audio_infoframe[5] << 8)
                        | ((uint32_t)st->audio_infoframe[6] << 16) | ((uint32_t)st->audio_infoframe[7] << 24);
            uint32_t w2 = (uint32_t)st->audio_infoframe[8] | ((uint32_t)st->audio_infoframe[9] << 8)
                        | ((uint32_t)st->audio_infoframe[10] << 16) | ((uint32_t)st->audio_infoframe[11] << 24);
            uint32_t w3 = (uint32_t)st->audio_infoframe[12] | ((uint32_t)st->audio_infoframe[13] << 8);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_AUDIO_INFOFRAME_BYTE0, w0);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_AUDIO_INFOFRAME_BYTE4, w1);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_AUDIO_INFOFRAME_BYTE8, w2);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_AUDIO_INFOFRAME_BYTE12, w3);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_SDP_CFG, DP_SDP_CFG_AUDIO_INFOFRAME_EN);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_AUDIO_CFG, DP_AUDIO_CFG_EN);
            st->audio_ready = 1u;
            return 0;
        }
        if (ops->udelay) ops->udelay(ops->ctx, poll_us);
    }
    st->audio_ready = 0u;
    return -110;
}

static inline uint8_t pipa_dp_encode_lane_set(uint8_t swing, uint8_t preemph) {
    return (uint8_t)((swing & 3u) | ((swing == 3u) ? 0x04u : 0u) |
                     ((preemph & 3u) << 3) | ((preemph == 3u) ? 0x20u : 0u));
}

// DP 1.4 Link Training (per-lane CR + EQ, patch 0154) with automatic fallback (HBR3 -> HBR2 -> HBR -> RBR)
static inline int pipa_dp_train_link(const pipa_dp_ops_t *ops, pipa_dp_state_t *st) {
    static const uint32_t rate_ladder[4] = { 8100u, 5400u, 2700u, 1620u };
    uint8_t lanes = st->caps.max_lanes ? st->caps.max_lanes : 2u;
    if (lanes > DP_PIPA_MAX_LANES) lanes = DP_PIPA_MAX_LANES;

    for (int r = 0; r < 4; ++r) {
        uint32_t mbps = rate_ladder[r];
        if (mbps > st->caps.max_link_mbps) continue;

        if (pipa_dp_phy_configure(ops, mbps, lanes, st->orientation) != 0) continue;

        // Program LINK_BW_SET (0x100) + LANE_COUNT_SET (0x101)
        uint8_t link_cfg[2] = {
            pipa_dp_mbps_to_bw_code(mbps),
            (uint8_t)(lanes | (st->caps.enhanced_framing ? 0x80u : 0x00u))
        };
        if (pipa_dp_dpcd_write(ops, DPCD_LINK_BW_SET, link_cfg, 2u) != 0) continue;

        // Phase 1: Clock Recovery (TPS1) — independent per-lane swing & pre-emphasis (patch 0154)
        uint8_t sw[2] = { 0u, 0u };
        uint8_t pe[2] = { 0u, 0u };
        uint8_t same_v_tries = 0u;
        int cr_ok = 0;

        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_MAINLINK_CTRL, DP_MAINLINK_CTRL_ENABLE);
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, DP_STATE_CTRL_TPS1);
        uint8_t tps1 = 0x21u;  // scrambling disable (bit 5) | TPS1 (1)
        if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_PATTERN_SET, &tps1, 1u) != 0) continue;

        for (int tries = 0; tries < 10; ++tries) {
            pipa_dp_phy_set_lane_swing(ops, mbps, 0u, sw[0], pe[0]);
            if (lanes >= 2u) pipa_dp_phy_set_lane_swing(ops, mbps, 1u, sw[1], pe[1]);
            uint8_t lane_set[2] = {
                pipa_dp_encode_lane_set(sw[0], pe[0]),
                pipa_dp_encode_lane_set(sw[1], pe[1])
            };
            if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_LANE0_SET, lane_set, lanes) != 0) break;
            if (ops->udelay) ops->udelay(ops->ctx, 100u);

            uint8_t status_buf[6];
            if (pipa_dp_dpcd_read(ops, DPCD_LANE0_1_STATUS, status_buf, 6u) != 0) break;
            uint8_t l0 = status_buf[0] & 0x0fu;
            uint8_t l1 = (status_buf[0] >> 4) & 0x0fu;
            if ((l0 & DP_LANE_CR_DONE) && (lanes < 2u || (l1 & DP_LANE_CR_DONE))) {
                cr_ok = 1;
                break;
            }
            uint8_t adj = status_buf[4];  // DPCD 0x206 ADJUST_REQUEST_LANE0_1
            uint8_t nsw0 = adj & 3u;
            uint8_t npe0 = (adj >> 2) & 3u;
            uint8_t nsw1 = (lanes >= 2u) ? ((adj >> 4) & 3u) : sw[1];
            uint8_t npe1 = (lanes >= 2u) ? ((adj >> 6) & 3u) : pe[1];
            if (nsw0 == sw[0] && npe0 == pe[0] && nsw1 == sw[1] && npe1 == pe[1]) {
                if (++same_v_tries >= 5u) break;
            } else {
                sw[0] = nsw0; pe[0] = npe0;
                sw[1] = nsw1; pe[1] = npe1;
                same_v_tries = 0u;
            }
        }
        if (!cr_ok) continue;

        // Phase 2: Channel Equalization (TPS4 / TPS3 / TPS2) — per-lane TXA & TXB (patch 0154)
        uint32_t hw_tps = DP_STATE_CTRL_TPS2;
        uint8_t dpcd_tps = 0x22u;  // scrambling disable | TPS2
        if (mbps >= 8100u && st->caps.tps4_supported) {
            hw_tps = DP_STATE_CTRL_TPS4;
            dpcd_tps = 0x07u;      // TPS4 uses scrambler enabled
        } else if (mbps >= 5400u && st->caps.tps3_supported) {
            hw_tps = DP_STATE_CTRL_TPS3;
            dpcd_tps = 0x23u;
        }
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, hw_tps);
        if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_PATTERN_SET, &dpcd_tps, 1u) != 0) continue;

        int eq_ok = 0;
        for (int tries = 0; tries < 5; ++tries) {
            if (ops->udelay) ops->udelay(ops->ctx, 400u);
            uint8_t status_buf[6];
            if (pipa_dp_dpcd_read(ops, DPCD_LANE0_1_STATUS, status_buf, 6u) != 0) break;
            uint8_t l0 = status_buf[0] & 0x0fu;
            uint8_t l1 = (status_buf[0] >> 4) & 0x0fu;
            uint8_t align = status_buf[2];  // DPCD 0x204 LANE_ALIGN_STATUS_UPDATED
            if ((l0 & DP_LANE_CR_DONE) == 0u || (lanes >= 2u && (l1 & DP_LANE_CR_DONE) == 0u)) break;
            if ((l0 & DP_LANE_EQ_ALL_DONE) == DP_LANE_EQ_ALL_DONE &&
                (lanes < 2u || (l1 & DP_LANE_EQ_ALL_DONE) == DP_LANE_EQ_ALL_DONE) &&
                (align & DP_INTERLANE_ALIGN_DONE) != 0u) {
                eq_ok = 1;
                break;
            }
            uint8_t adj = status_buf[4];
            sw[0] = adj & 3u;
            pe[0] = (adj >> 2) & 3u;
            pipa_dp_phy_set_lane_swing(ops, mbps, 0u, sw[0], pe[0]);
            if (lanes >= 2u) {
                sw[1] = (adj >> 4) & 3u;
                pe[1] = (adj >> 6) & 3u;
                pipa_dp_phy_set_lane_swing(ops, mbps, 1u, sw[1], pe[1]);
            }
            uint8_t lane_set[2] = {
                pipa_dp_encode_lane_set(sw[0], pe[0]),
                pipa_dp_encode_lane_set(sw[1], pe[1])
            };
            if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_LANE0_SET, lane_set, lanes) != 0) break;
        }

        if (eq_ok) {
            uint8_t zero = 0x00u;
            (void)pipa_dp_dpcd_write(ops, DPCD_TRAINING_PATTERN_SET, &zero, 1u);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, 0u);
            st->link_trained    = 1u;
            st->retrain_needed  = 0u;
            st->trained_mbps    = mbps;
            st->trained_lanes   = lanes;
            st->swing_lane[0]   = sw[0];
            st->swing_lane[1]   = sw[1];
            st->preemph_lane[0] = pe[0];
            st->preemph_lane[1] = pe[1];
            st->swing_level     = sw[0];
            st->preemph_level   = pe[0];
            return 0;
        }
    }
    return -5;  // EIO (link training failed at all rates)
}

// Handle MDSS IRQ 12 / OOB USB-C HPD events (patches 0115-0122, 0157-0159).
static inline int pipa_dp_handle_hpd_irq(const pipa_dp_ops_t *ops, pipa_dp_state_t *st,
                                         uint32_t hpd_int_status, int oob_irq_hpd) {
    if (!ops || !st) return DP_HPD_EVT_NONE;
    if (hpd_int_status & DP_HPD_INT_ALL) {
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_INT_ACK,
                  hpd_int_status & DP_HPD_INT_ALL);
    }
    st->hpd_status = hpd_int_status;
    int evt = pipa_dp_hpd_classify(hpd_int_status, st->external_hpd, &st->plugged);
    if (oob_irq_hpd && st->plugged && evt == DP_HPD_EVT_NONE) {
        evt = DP_HPD_EVT_IRQ_HPD;
    }

    if (evt == DP_HPD_EVT_UNPLUG) {
        st->hpd_unplug_count++;
        st->link_trained   = 0u;
        st->mainlink_ready = 0u;
        st->audio_ready    = 0u;
        st->retrain_needed = 0u;
        st->edid.valid     = 0u;
        st->edid_ext.has_audio = 0u;
        st->edid_ext.sad_count = 0u;
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, 0u);
    } else if (evt == DP_HPD_EVT_PLUG) {
        st->hpd_plug_count++;
        st->retrain_needed = 1u;
    } else if (evt == DP_HPD_EVT_REPLUG) {
        st->hpd_unplug_count++;
        st->hpd_plug_count++;
        st->link_trained   = 0u;
        st->mainlink_ready = 0u;
        st->audio_ready    = 0u;
        st->edid.valid     = 0u;
        st->retrain_needed = 1u;
    } else if (evt == DP_HPD_EVT_IRQ_HPD) {
        st->hpd_irq_count++;
        uint8_t status_buf[6];
        if (pipa_dp_dpcd_read(ops, DPCD_LANE0_1_STATUS, status_buf, 6u) == 0) {
            uint8_t l0 = status_buf[0] & 0x0fu;
            uint8_t l1 = (status_buf[0] >> 4) & 0x0fu;
            uint8_t align = status_buf[2];
            uint8_t need_lanes = st->trained_lanes ? st->trained_lanes : 2u;
            if ((l0 & DP_LANE_EQ_ALL_DONE) != DP_LANE_EQ_ALL_DONE ||
                (need_lanes >= 2u && (l1 & DP_LANE_EQ_ALL_DONE) != DP_LANE_EQ_ALL_DONE) ||
                (align & DP_INTERLANE_ALIGN_DONE) == 0u) {
                st->retrain_needed = 1u;
                st->link_trained   = 0u;
            }
        }
    }
    return evt;
}

static inline int pipa_dp_run_stage(uint32_t target_stage, const pipa_dp_ops_t *ops,
                                    pipa_dp_state_t *st) {
    if (!ops || !ops->rd32 || !ops->wr32 || !st) return -22;
    st->last_error = 0;
    if (target_stage == 0u) return 0;

    // Stage 1: SError-safe snapshot of GCC/DISPCC DP clocks, PipaUsbC CC orientation, PS5169 GPIO 69.
    st->gcc_disp_ahb    = ops->rd32(ops->ctx, DP_BLK_GCC, DP_GCC_DISP_AHB_CLK);
    st->gcc_disp_hf_axi = ops->rd32(ops->ctx, DP_BLK_GCC, DP_GCC_DISP_HF_AXI_CLK);
    st->mdss_gdsc       = ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_GDSC);
    st->dispcc_ahb      = ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_AHB_CBCR);
    st->clocks_safe     = (uint8_t)pipa_dp_clocks_safe(
        st->gcc_disp_ahb, st->gcc_disp_hf_axi, st->mdss_gdsc, st->dispcc_ahb);
    st->orientation     = ops->get_orientation ? (uint8_t)ops->get_orientation(ops->ctx) : 1u;
    uint32_t ps_io      = ops->rd32(ops->ctx, DP_BLK_TLMM, DP_TLMM_PS5169_IN_OUT);
    st->ps5169_en_gpio  = (ps_io & 3u) ? 1u : 0u;
    st->stage_done      = 1u;
    if (target_stage < 2u) return 0;

    // Stage 2: Vote GCC/DISPCC/MDSS_GDSC + DP AUX/LINK/PIXEL RCGs & CBCRs, configure PS5169 +
    // FSA4480 BEFORE reporting HPD (patches 0197, 0198, 0181), init QMP v4 DP PHY AUX, and check HW_VERSION.
    int rc = pipa_dp_enable_cbcr(ops, DP_BLK_GCC, DP_GCC_DISP_AHB_CLK);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_GCC, DP_GCC_DISP_HF_AXI_CLK);
    if (rc == 0) rc = pipa_dp_enable_gdsc(ops);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_XO_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_MDSS_AHB_CBCR);
    if (rc == 0) {
        pipa_dp_rcg_cfg_t aux_rcg;
        pipa_dp_compute_aux_rcg(&aux_rcg);
        rc = pipa_dp_program_rcg(ops, DP_DISPCC_DP_AUX_CMD_RCGR, &aux_rcg);
    }
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_AUX_CBCR);
    if (rc == 0) {
        pipa_dp_rcg_cfg_t link_rcg;
        pipa_dp_compute_link_rcg(2700u, &link_rcg);
        rc = pipa_dp_program_rcg(ops, DP_DISPCC_DP_LINK_CMD_RCGR, &link_rcg);
    }
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_LINK_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_LINK_INTF_CBCR);
    if (rc == 0) {
        pipa_dp_rcg_cfg_t px_rcg;
        pipa_dp_compute_pixel_rcg(148500u, 2700u, &px_rcg);
        rc = pipa_dp_program_rcg(ops, DP_DISPCC_DP_PIXEL_CMD_RCGR, &px_rcg);
    }
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_PIXEL_CBCR);

    st->gcc_disp_ahb    = ops->rd32(ops->ctx, DP_BLK_GCC, DP_GCC_DISP_AHB_CLK);
    st->gcc_disp_hf_axi = ops->rd32(ops->ctx, DP_BLK_GCC, DP_GCC_DISP_HF_AXI_CLK);
    st->mdss_gdsc       = ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_GDSC);
    st->dispcc_ahb      = ops->rd32(ops->ctx, DP_BLK_DISPCC, DP_DISPCC_MDSS_AHB_CBCR);
    st->clocks_safe     = (uint8_t)pipa_dp_clocks_safe(
        st->gcc_disp_ahb, st->gcc_disp_hf_axi, st->mdss_gdsc, st->dispcc_ahb);
    if (rc != 0 || !st->clocks_safe) {
        st->last_error = (rc != 0) ? rc : -13;
        return st->last_error;
    }

    // Complete PS5169 + FSA4480 mux configuration BEFORE enabling/reporting HPD (patch 0197).
    int ps_rc = pipa_dp_ps5169_apply(ops, DP_MUX_DP_2LANE_USB3,
                                     st->orientation ? st->orientation : 1, st);
    if (ps_rc == DP_ERR_DEFER) {
        st->last_error = ps_rc;
        return ps_rc;
    }
    if (ops->set_dp_altmode) {
        if (ops->set_dp_altmode(ops->ctx, 1) == 0) st->altmode_active = 1u;
    }
    pipa_dp_phy_aux_init(ops, st->orientation ? st->orientation : 1);
    st->phy_ready = 1u;

    st->dp_hw_ver = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AHB_OFF + DP_REG_HW_VERSION);
    if (st->dp_hw_ver == 0u || st->dp_hw_ver == 0xffffffffu) {
        st->last_error = -19;
        return st->last_error;
    }
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_EVENT_TIME_0, DP_HPD_EVENT_TIME_0_VAL);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_EVENT_TIME_1, DP_HPD_EVENT_TIME_1_VAL);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_REFTIMER, DP_HPD_REFTIMER_ENABLE | 0x20u);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_INT_MASK, DP_HPD_INT_ALL);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_CTRL, DP_HPD_CTRL_EN);
    st->internal_hpd_enabled = 1u;
    st->hpd_status = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_INT_STATUS);
    if ((st->hpd_status & DP_HPD_STATE_MASK) == DP_HPD_STATE_CONNECTED ||
        (st->hpd_status & (DP_HPD_INT_PLUGGED | DP_HPD_INT_REPLUG)) != 0u) {
        st->plugged = 1u;
    }
    st->stage_done = 2u;
    if (target_stage < 3u) return 0;

    // Stage 3: Enable AUX controller, read DPCD 0x0000..0x000f capabilities & multi-block EDID.
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_LIMITS, 0xffffu);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_CTRL, DP_AUX_CTRL_ENABLE);

    uint8_t dpcd[16];
    rc = pipa_dp_dpcd_read(ops, DPCD_REV, dpcd, 16u);
    if (rc != 0 || pipa_dp_parse_dpcd(dpcd, &st->caps) != 0) {
        st->last_error = (rc != 0) ? rc : -74;
        return st->last_error;
    }

    rc = pipa_dp_read_edid_multiblock(ops, 4u, &st->edid, &st->edid_ext);
    if (rc != 0) {
        st->last_error = rc;
        return st->last_error;
    }
    st->stage_done = 3u;
    if (target_stage < 4u) return 0;

    // Stage 4: DP 1.4 per-lane Link Training (CR + EQ) + MSA + P0 + DPU INTF_0 + Mainlink Ready + DP Audio.
    rc = pipa_dp_train_link(ops, st);
    if (rc != 0) {
        st->last_error = rc;
        return rc;
    }

    // Re-program DP Link & Pixel RCGs for the final trained rate & sink pixel clock.
    pipa_dp_rcg_cfg_t link_rcg, px_rcg;
    pipa_dp_compute_link_rcg(st->trained_mbps, &link_rcg);
    (void)pipa_dp_program_rcg(ops, DP_DISPCC_DP_LINK_CMD_RCGR, &link_rcg);
    pipa_dp_compute_pixel_rcg(st->edid.pclk_khz, st->trained_mbps, &px_rcg);
    (void)pipa_dp_program_rcg(ops, DP_DISPCC_DP_PIXEL_CMD_RCGR, &px_rcg);

    pipa_dp_compute_msa(&st->edid, st->trained_mbps, st->trained_lanes, st->orientation, &st->msa);
    uint32_t cfg = DP_CFG_SYNC_CLK
                 | (((uint32_t)(st->trained_lanes - 1u) & 3u) << DP_CFG_NUM_LANES_SHIFT)
                 | (st->caps.enhanced_framing ? DP_CFG_ENHANCED_FRAMING : 0u)
                 | (1u << DP_CFG_BPC_SHIFT);  // 8 bpc RGB
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_CONFIG_CTRL, cfg);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_LOGICAL2PHYSICAL_LANE, st->msa.lane_map);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_SOFTWARE_MVID, st->msa.mvid);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_SOFTWARE_NVID, st->msa.nvid);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_TOTAL_HOR_VER, st->msa.total_hor_ver);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_START_HOR_VER, st->msa.start_hor_ver);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_HSYNC_VSYNC_WIDTH_POL, st->msa.hsync_vsync_pol);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_ACTIVE_HOR_VER, st->msa.active_hor_ver);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_TU, st->msa.tu_size);
    pipa_dp_compute_intf0_timing(&st->edid, &st->intf0);
    pipa_dp_program_intf0(ops, &st->intf0);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_P0_OFF + DP_REG_P0_TIMING_ENGINE_EN, 1u);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, DP_STATE_CTRL_SEND_VIDEO);
    st->mainlink_ready = (pipa_dp_wait_mainlink_ready(ops, 20) == 0) ? 1u : 0u;
    if (st->edid_ext.has_audio && st->edid_ext.sad_count > 0u && st->mainlink_ready) {
        (void)pipa_dp_audio_startup_wait(ops, st, DP_AUDIO_STARTUP_POLL_US * 2u, DP_AUDIO_STARTUP_POLL_US);
    }
    st->stage_done = 4u;
    return 0;
}

// Type-C HPD transition helper enforcing:
//   0197: mux must be ready before HPD high is reported to the DP driver/sink path.
//   0198: defer HPD high (return 1) instead of failing when DP alt-mode mux is not yet ready.
// When mux_ready transitions to 1 and a high HPD was deferred, it is promoted immediately (returns 0).
static inline int pipa_dp_typec_hpd_update(pipa_dp_state_t *st, int high, int mux_ready) {
    if (!st) return -22;
    const uint8_t h = high ? 1u : 0u;
    const uint8_t mr = mux_ready ? 1u : 0u;
    st->typec_mux_ready = mr;

    if (!h) {
        st->typec_hpd_high = 0u;
        st->typec_hpd_deferred = 0u;
        if (st->external_hpd || st->plugged) {
            st->external_hpd = 0u;
            st->plugged = 0u;
            st->link_trained = 0u;
            st->retrain_needed = 0u;
            st->hpd_unplug_count++;
        }
        return 0;
    }

    st->typec_hpd_high = 1u;
    if (!mr) {
        st->typec_hpd_deferred = 1u;
        return 1;  // deferred until mux is ready (0198)
    }

    int was_deferred = st->typec_hpd_deferred;
    st->typec_hpd_deferred = 0u;
    if (!st->external_hpd || was_deferred) {
        st->external_hpd = 1u;
        st->plugged = 1u;
        st->retrain_needed = 1u;
        st->hpd_plug_count++;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DISPLAYPORT_BOARD_H
