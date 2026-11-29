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

// ============================================================================
// 2. SM8250 MDSS DisplayPort Controller (0x0ae90000) — sm8250.dtsi L4784 & dp_reg.h
// ============================================================================
#define DP_CTRL_BASE                    0x0ae90000ULL
#define DP_CTRL_SPAN                    0x00001800ULL
#define DP_CTRL_MDSS_IRQ                12u            // sm8250.dtsi L4792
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
#define DP_PS5169_I2C_ADDR              0x28u
#define DP_PS5169_ENABLE_GPIO           69u            // SOUTH tile (0x0f545000)
#define DP_TLMM_BASE                    0x0f000000ULL
#define DP_TLMM_SIZE                    0x00c00000ULL
#define DP_TLMM_TILE_SOUTH              0x00500000u
#define DP_TLMM_PS5169_IN_OUT           (DP_TLMM_TILE_SOUTH + DP_PS5169_ENABLE_GPIO * 0x1000u + 4u)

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

// ============================================================================
// 6. Hardware Ops, QMP v4 DP PHY, AUX FIFO, Link Training & Staged Engine
// ============================================================================
enum pipa_dp_block {
    DP_BLK_GCC = 0,
    DP_BLK_DISPCC,
    DP_BLK_TLMM,
    DP_BLK_QMP,
    DP_BLK_CTRL,
};

typedef struct pipa_dp_ops {
    uint32_t (*rd32)(void *ctx, int blk, uint32_t off);
    void     (*wr32)(void *ctx, int blk, uint32_t off, uint32_t val);
    void     (*udelay)(void *ctx, uint32_t us);
    int      (*get_orientation)(void *ctx);           // 0=none, 1=CC1 normal, 2=CC2 reverse
    int      (*set_dp_altmode)(void *ctx, int en);    // hook into PipaUsbC FSA4480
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
    uint8_t  phy_ready;
    uint8_t  link_trained;
    uint32_t trained_mbps;
    uint8_t  trained_lanes;
    uint8_t  swing_level;
    uint8_t  preemph_level;
    pipa_dp_caps_t   caps;
    pipa_edid_mode_t edid;
    pipa_dp_msa_t    msa;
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

static inline void pipa_dp_phy_set_swing(const pipa_dp_ops_t *ops, uint32_t mbps,
                                         uint8_t swing, uint8_t preemph) {
    if (swing > 3u) swing = 3u;
    if (preemph > 3u) preemph = 3u;
    uint8_t drv = (mbps >= 5400u) ? pipa_dp_swing_hbr3_hbr2[swing][preemph]
                                  : pipa_dp_swing_hbr_rbr[swing][preemph];
    uint8_t emp = (mbps >= 5400u) ? pipa_dp_preemph_hbr3_hbr2[swing][preemph]
                                  : pipa_dp_preemph_hbr_rbr[swing][preemph];
    if (drv == 0xffu) drv = 0x1fu;
    if (emp == 0xffu) emp = 0x00u;
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXA_OFF + DP_TX_DRV_LVL, drv | DP_TX_LVL_MUX_EN);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXB_OFF + DP_TX_DRV_LVL, drv | DP_TX_LVL_MUX_EN);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXA_OFF + DP_TX_EMP_POST1_LVL, emp | DP_TX_LVL_MUX_EN);
    ops->wr32(ops->ctx, DP_BLK_QMP, DP_QMP_TXB_OFF + DP_TX_EMP_POST1_LVL, emp | DP_TX_LVL_MUX_EN);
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

static inline int pipa_dp_read_edid_block0(const pipa_dp_ops_t *ops, uint8_t edid[128]) {
    uint8_t off = 0x00u;
    if (pipa_dp_aux_xfer(ops, 0, 0, 0x50u, &off, 1u, 1) != 1) return -5;
    for (size_t pos = 0; pos < 128u; pos += 16u) {
        int no_stop = (pos + 16u < 128u) ? 1 : 0;
        if (pipa_dp_aux_xfer(ops, 0, 1, 0x50u, &edid[pos], 16u, no_stop) != 16) return -5;
    }
    return 0;
}

// DP 1.4 Link Training (CR + EQ) with automatic link-rate fallback (HBR3 -> HBR2 -> HBR -> RBR)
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

        // Phase 1: Clock Recovery (TPS1)
        uint8_t swing = 0u, preemph = 0u;
        uint8_t same_v_tries = 0u;
        int cr_ok = 0;

        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_MAINLINK_CTRL, DP_MAINLINK_CTRL_ENABLE);
        ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, DP_STATE_CTRL_TPS1);
        uint8_t tps1 = 0x21u;  // scrambling disable (bit 5) | TPS1 (1)
        if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_PATTERN_SET, &tps1, 1u) != 0) continue;

        for (int tries = 0; tries < 10; ++tries) {
            pipa_dp_phy_set_swing(ops, mbps, swing, preemph);
            uint8_t lane_set[2];
            uint8_t val = (uint8_t)((swing & 3u) | ((swing == 3u) ? 0x04u : 0u) |
                                    ((preemph & 3u) << 3) | ((preemph == 3u) ? 0x20u : 0u));
            lane_set[0] = val;
            lane_set[1] = val;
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
            uint8_t next_sw = adj & 3u;
            uint8_t next_pe = (adj >> 2) & 3u;
            if (lanes >= 2u) {
                uint8_t sw1 = (adj >> 4) & 3u;
                uint8_t pe1 = (adj >> 6) & 3u;
                if (sw1 > next_sw) next_sw = sw1;
                if (pe1 > next_pe) next_pe = pe1;
            }
            if (next_sw == swing && next_pe == preemph) {
                if (++same_v_tries >= 5u) break;
            } else {
                swing = next_sw;
                preemph = next_pe;
                same_v_tries = 0u;
            }
        }
        if (!cr_ok) continue;

        // Phase 2: Channel Equalization (TPS4 / TPS3 / TPS2)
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
            swing = adj & 3u;
            preemph = (adj >> 2) & 3u;
            pipa_dp_phy_set_swing(ops, mbps, swing, preemph);
            uint8_t lane_set[2];
            uint8_t val = (uint8_t)((swing & 3u) | ((preemph & 3u) << 3));
            lane_set[0] = val;
            lane_set[1] = val;
            if (pipa_dp_dpcd_write(ops, DPCD_TRAINING_LANE0_SET, lane_set, lanes) != 0) break;
        }

        if (eq_ok) {
            uint8_t zero = 0x00u;
            (void)pipa_dp_dpcd_write(ops, DPCD_TRAINING_PATTERN_SET, &zero, 1u);
            ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, 0u);
            st->link_trained  = 1u;
            st->trained_mbps  = mbps;
            st->trained_lanes = lanes;
            st->swing_level   = swing;
            st->preemph_level = preemph;
            return 0;
        }
    }
    return -5;  // EIO (link training failed at all rates)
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

    // Stage 2: Vote GCC/DISPCC/MDSS_GDSC + DP AUX/LINK/PIXEL clocks, switch FSA4480 to DP Alt Mode,
    // init QMP v4 DP PHY AUX, and verify DP HW_VERSION & HPD state.
    int rc = pipa_dp_enable_cbcr(ops, DP_BLK_GCC, DP_GCC_DISP_AHB_CLK);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_GCC, DP_GCC_DISP_HF_AXI_CLK);
    if (rc == 0) rc = pipa_dp_enable_gdsc(ops);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_XO_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_MDSS_AHB_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_AUX_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_LINK_CBCR);
    if (rc == 0) rc = pipa_dp_enable_cbcr(ops, DP_BLK_DISPCC, DP_DISPCC_DP_LINK_INTF_CBCR);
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
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_CTRL, DP_HPD_CTRL_EN);
    st->hpd_status = ops->rd32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_HPD_INT_STATUS);
    st->stage_done = 2u;
    if (target_stage < 3u) return 0;

    // Stage 3: Enable AUX controller, read DPCD 0x0000..0x000f capabilities & 128-byte EDID Block 0.
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_LIMITS, 0xffffu);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_AUX_OFF + DP_REG_AUX_CTRL, DP_AUX_CTRL_ENABLE);

    uint8_t dpcd[16];
    rc = pipa_dp_dpcd_read(ops, DPCD_REV, dpcd, 16u);
    if (rc != 0 || pipa_dp_parse_dpcd(dpcd, &st->caps) != 0) {
        st->last_error = (rc != 0) ? rc : -74;
        return st->last_error;
    }

    uint8_t edid_raw[128];
    rc = pipa_dp_read_edid_block0(ops, edid_raw);
    if (rc != 0 || pipa_dp_parse_edid(edid_raw, &st->edid) != 0) {
        st->last_error = (rc != 0) ? rc : -74;
        return st->last_error;
    }
    st->stage_done = 3u;
    if (target_stage < 4u) return 0;

    // Stage 4: DP 1.4 Link Training (CR + EQ) + Mainlink MSA & P0 Video Stream Enable.
    rc = pipa_dp_train_link(ops, st);
    if (rc != 0) {
        st->last_error = rc;
        return rc;
    }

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
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_P0_OFF + DP_REG_P0_TIMING_ENGINE_EN, 1u);
    ops->wr32(ops->ctx, DP_BLK_CTRL, DP_LINK_OFF + DP_REG_STATE_CTRL, DP_STATE_CTRL_SEND_VIDEO);
    st->stage_done = 4u;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DISPLAYPORT_BOARD_H
