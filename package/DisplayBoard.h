// SPDX-License-Identifier: BSD-2-Clause-Patent
// Verified hardware facts, register maps, NT36532 Dual-DSI 60/90/120/144 Hz timing/DFPS tables,
// VESA DSC v1.1 PPS packer, MIPI DSI packet builder (ECC + CRC-16), SError-safe clock gating,
// and staged bring-up engine for Xiaomi Pad 6 (pipa, SM8250) native display (`PipaDisplay`).
//
// Pure C11/C++ header — host-compilable and unit-tested by DisplayTests.c.
// Zero fabricated addresses; every offset cites its exact DTS / Linux v6.12 / stock DTB source.
#ifndef PIPA_DISPLAY_BOARD_H
#define PIPA_DISPLAY_BOARD_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. GCC Display Clocks — ref_linux/gcc-sm8250.c L1294-1330, L3609
// ============================================================================
#define DISP_GCC_BASE                   0x00100000ULL
#define DISP_GCC_SIZE                   0x001f0000ULL
#define DISP_GCC_DISP_AHB_CLK           0x0000b00cu  // gcc-sm8250.c L3609 (critical CBCR)
#define DISP_GCC_DISP_HF_AXI_CLK        0x0000b034u  // gcc-sm8250.c L1295 (BRANCH_HALT_VOTED)
#define DISP_GCC_DISP_SF_AXI_CLK        0x0000b038u  // gcc-sm8250.c L1308 (BRANCH_HALT_VOTED)
#define DISP_GCC_DISP_XO_CLK            0x0000b044u  // gcc-sm8250.c L1321 (BRANCH_HALT)

#define DISP_CBCR_CLK_ENABLE            (1u << 0)
#define DISP_CBCR_HW_CTL                (1u << 1)
#define DISP_CBCR_CLK_OFF               (1u << 31)

// ============================================================================
// 2. DISPCC (0x0af00000) — ref_linux/sm8250.dtsi L5041 & ref_linux/dispcc-sm8250.c
// ============================================================================
#define DISP_DISPCC_BASE                0x0af00000ULL
#define DISP_DISPCC_SIZE                0x00010000ULL

#define DISP_CC_PLL0_OFF                0x0000u  // Lucid PLL0 (L=0x47, alpha=0xe000 -> ~1380 MHz)
#define DISP_CC_PLL1_OFF                0x1000u  // Lucid PLL1 (L=0x1f, alpha=0x4000 -> ~600 MHz)
#define DISP_CC_MDSS_CORE_BCR           0x2000u  // dispcc-sm8250.c L1219
#define DISP_CC_MDSS_PCLK0_CBCR         0x2004u  // dispcc-sm8250.c L1038
#define DISP_CC_MDSS_PCLK1_CBCR         0x2008u  // dispcc-sm8250.c L1056
#define DISP_CC_MDSS_MDP_CBCR           0x200cu  // dispcc-sm8250.c L984
#define DISP_CC_MDSS_ROT_CBCR           0x2014u  // dispcc-sm8250.c L1074
#define DISP_CC_MDSS_MDP_LUT_CBCR       0x201cu  // dispcc-sm8250.c L1002
#define DISP_CC_MDSS_VSYNC_CBCR         0x2024u  // dispcc-sm8250.c L1128
#define DISP_CC_MDSS_BYTE0_CBCR         0x2028u  // dispcc-sm8250.c L714
#define DISP_CC_MDSS_BYTE0_INTF_CBCR    0x202cu  // dispcc-sm8250.c L732
#define DISP_CC_MDSS_BYTE1_CBCR         0x2030u  // dispcc-sm8250.c L750
#define DISP_CC_MDSS_BYTE1_INTF_CBCR    0x2034u  // dispcc-sm8250.c L768
#define DISP_CC_MDSS_ESC0_CBCR          0x2038u  // dispcc-sm8250.c L948
#define DISP_CC_MDSS_ESC1_CBCR          0x203cu  // dispcc-sm8250.c L966
#define DISP_CC_MDSS_AHB_CBCR           0x2080u  // dispcc-sm8250.c L696

// DISPCC RCG2 CMD_RCGR offsets (CFG_RCGR is +4) — dispcc-sm8250.c
#define DISP_CC_MDSS_PCLK0_CMD_RCGR     0x2098u  // L572 (mnd_width=8)
#define DISP_CC_MDSS_PCLK1_CMD_RCGR     0x20b0u  // L586 (mnd_width=8)
#define DISP_CC_MDSS_MDP_CMD_RCGR       0x20c8u  // L557
#define DISP_CC_MDSS_ROT_CMD_RCGR       0x20e0u  // L609
#define DISP_CC_MDSS_VSYNC_CMD_RCGR     0x20f8u  // L624
#define DISP_CC_MDSS_BYTE0_CMD_RCGR     0x2110u  // L231
#define DISP_CC_MDSS_BYTE0_DIV_REG      0x2128u  // L639 (2-bit div)
#define DISP_CC_MDSS_BYTE1_CMD_RCGR     0x212cu  // L245
#define DISP_CC_MDSS_BYTE1_DIV_REG      0x2144u  // L654 (2-bit div)
#define DISP_CC_MDSS_ESC0_CMD_RCGR      0x2148u  // L515
#define DISP_CC_MDSS_ESC1_CMD_RCGR      0x2160u  // L530
#define DISP_CC_MDSS_AHB_CMD_RCGR       0x22bcu  // L211

#define DISP_CC_MDSS_GDSC               0x3000u  // dispcc-sm8250.c L1146 (HW_CTRL | RETAIN_FF_ENABLE)
#define DISP_CC_MDSS_RSCC_BCR           0x4000u  // dispcc-sm8250.c L1220
#define DISP_CC_MDSS_NON_GDSC_AHB_CBCR  0x4004u  // dispcc-sm8250.c L1020
#define DISP_CC_MDSS_RSCC_VSYNC_CBCR    0x4008u  // dispcc-sm8250.c L1110
#define DISP_CC_MDSS_RSCC_AHB_CBCR      0x400cu  // dispcc-sm8250.c L1092
#define DISP_CC_XO_CBCR                 0x605cu  // dispcc-sm8250.c L1236 (critical)
#define DISP_CC_MDP_CLK_GATING          0x8000u  // dispcc-sm8250.c L1381 (bit 4)

#define DISP_GDSC_SW_COLLAPSE           (1u << 0)
#define DISP_GDSC_HW_CONTROL            (1u << 1)
#define DISP_GDSC_PWR_ON                (1u << 31)

// ============================================================================
// 3. MDSS, DPU (SDE 6.0), and VBIF — sm8250.dtsi L4680-4782 & dpu_6_0_sm8250.h
// ============================================================================
#define DISP_MDSS_BASE                  0x0ae00000ULL
#define DISP_MDSS_SIZE                  0x00001000ULL
#define DISP_MDSS_GIC_SPI               83u
#define DISP_MDSS_GIC_INTID             (DISP_MDSS_GIC_SPI + 32u)  // 115
#define DISP_MDSS_SMMU_SID_UNSEC        0x0820u  // sm8250.dtsi L4701: iommus = <&apps_smmu 0x820 0x402>
#define DISP_MDSS_SMMU_SID_MASK         0x0402u
#define DISP_MDSS_SMMU_SID_SEC          0x0840u  // MdssProbe.cpp L77

#define DISP_MDSS_HW_VERSION            0x0000u
#define DISP_MDSS_INTR_STATUS           0x0010u

#define DISP_DPU_BASE                   0x0ae01000ULL
#define DISP_DPU_SIZE                   0x0008f000ULL
#define DISP_VBIF_RT_BASE               0x0aeb0000ULL
#define DISP_VBIF_RT_SIZE               0x00003000ULL

#define DISP_DPU_HW_VERSION             0x00000u  // SDE 6.0 = 0x60000000 (MdssProbe.cpp L20)
#define DISP_DPU_SDE_6_0_MAJOR          0x06u
// DPU 6.0 top-level MDP_SSPP_TOP0 interrupt registers (Linux v6.6 dpu_hwio.h L14-16 & dpu_6_0_sm8250.h L317-318)
#define DISP_DPU_INTR_EN                0x00010u
#define DISP_DPU_INTR_STATUS            0x00014u
#define DISP_DPU_INTR_CLEAR             0x00018u
#define DISP_DPU_INTR_INTF1_UNDERRUN    (1u << 26)
#define DISP_DPU_INTR_INTF1_VSYNC       (1u << 27)

// DPU subblocks (dpu_6_0_sm8250.h; SSPP/CTL offsets verified on Pad 6 in MdssProbe.cpp L21-24 & FlipProbe.cpp L35-37,83-88)
#define DISP_DPU_CTL0_OFF               0x01000u  // L42
#define DISP_DPU_CTL1_OFF               0x01200u  // L47
#define DISP_DPU_CTL_LAYER0             0x000u
#define DISP_DPU_CTL_LAYER1             0x004u
#define DISP_DPU_CTL_FLUSH              0x018u
#define DISP_DPU_CTL_INTF_ACTIVE        0x0f4u

#define DISP_CTL_FLUSH_VIG0             (1u << 0)  // dpu_hw_ctl_update_pending_flush_sspp (FlipProbe.cpp L88)
#define DISP_CTL_FLUSH_VIG1             (1u << 1)
#define DISP_CTL_FLUSH_DUAL_VIG         (DISP_CTL_FLUSH_VIG0 | DISP_CTL_FLUSH_VIG1)

#define DISP_DPU_VIG0_OFF               0x04000u  // L76 (left 900-px half, x=0)
#define DISP_DPU_VIG1_OFF               0x06000u  // L82 (right 900-px half, x=900; FlipProbe.cpp L84)
#define DISP_DPU_DMA0_OFF               0x24000u  // L108

// DPU SSPP source-surface registers (upstream dpu_hw_sspp.c; verified on Pad 6 in MdssProbe.cpp L22 & FlipProbe.cpp L35)
#define DISP_SSPP_SRC_SIZE              0x000u  // (height - 1) << 16 | (width - 1)
#define DISP_SSPP_SRC_XY                0x008u  // y << 16 | x
#define DISP_SSPP_SRC0_ADDR             0x014u  // 32-bit physical / SMMU-translated IOVA base address
#define DISP_SSPP_SRC_YSTRIDE0          0x024u  // plane-0 byte stride in bits [15:0] (e.g. 7200 or 7424)
#define DISP_SSPP_ADDR_ALIGN            16u     // 16-byte DMA alignment for BGRA8888 scanout surfaces
#define DISP_SSPP_MAX_STRIDE            0xffffu
#define DISP_PERF_PRESET_HZ             120u    // 120 Hz performance preset (`pipa-display-hz=120`)
#define DISP_DPU_LM0_OFF                0x44000u  // L144
#define DISP_DPU_LM1_OFF                0x45000u  // L152
#define DISP_DPU_INTF0_OFF              0x6a000u  // L295 (DP0)
#define DISP_DPU_INTF1_OFF              0x6a800u  // L304 (DSI0)
#define DISP_DPU_INTF2_OFF              0x6b000u  // L314 (DSI1)
#define DISP_DPU_PP0_OFF                0x70000u  // L216
#define DISP_DPU_PP1_OFF                0x70800u  // L223
#define DISP_DPU_DSC0_OFF               0x80000u  // L275
#define DISP_DPU_DSC1_OFF               0x80400u  // L279
#define DISP_DPU_MERGE_3D_0_OFF         0x83000u  // L262

// DPU INTF registers (drivers/gpu/drm/msm/disp/dpu1/dpu_hw_intf.c L17-65)
#define DISP_INTF_TIMING_ENGINE_EN      0x000u
#define DISP_INTF_CONFIG                0x004u
#define DISP_INTF_HSYNC_CTL             0x008u
#define DISP_INTF_VSYNC_PERIOD_F0       0x00cu
#define DISP_INTF_VSYNC_PULSE_WIDTH_F0  0x014u
#define DISP_INTF_DISPLAY_V_START_F0    0x01cu
#define DISP_INTF_DISPLAY_V_END_F0      0x024u
#define DISP_INTF_ACTIVE_V_START_F0     0x02cu
#define DISP_INTF_ACTIVE_V_END_F0       0x034u
#define DISP_INTF_DISPLAY_HCTL          0x03cu
#define DISP_INTF_ACTIVE_HCTL           0x040u
#define DISP_INTF_POLARITY_CTL          0x050u
#define DISP_INTF_CONFIG2               0x060u
#define DISP_INTF_DISPLAY_DATA_HCTL     0x064u
#define DISP_INTF_PANEL_FORMAT          0x090u
#define DISP_INTF_FRAME_LINE_COUNT_EN   0x0a8u
#define DISP_INTF_FRAME_COUNT           0x0acu
#define DISP_INTF_LINE_COUNT            0x0b0u
#define DISP_INTF_PROG_FETCH_START      0x170u

// ============================================================================
// 4. Dual-DSI Controllers & 7nm PHYs — sm8250.dtsi L4867-5038, dsi.xml, dsi_phy_7nm.xml
// ============================================================================
#define DISP_DSI0_BASE                  0x0ae94000ULL  // MDSS IRQ 4 (master)
#define DISP_DSI1_BASE                  0x0ae96000ULL  // MDSS IRQ 5 (slave)
#define DISP_DSI_CTRL_SIZE              0x00000400ULL
#define DISP_DSI0_MDSS_IRQ              4u
#define DISP_DSI1_MDSS_IRQ              5u

// DSI Controller register offsets (drivers/gpu/drm/msm/registers/display/dsi.xml)
// SM8250 uses DSI 6G v2.4.1 (0x20040001): 6G_HW_VERSION sits at 0x000 and all other
// controller registers are shifted down by +4 bytes (dsi_host.c L47-81, L1912: io_offset = 4).
#define DISP_DSI_6G_HW_VERSION          0x000u
#define DISP_DSI_6G_REG_SHIFT           0x004u

#define DISP_DSI_CTRL                   (0x000u + DISP_DSI_6G_REG_SHIFT)  // 0x004
#define DISP_DSI_STATUS0                (0x004u + DISP_DSI_6G_REG_SHIFT)  // 0x008
#define DISP_DSI_FIFO_STATUS            (0x008u + DISP_DSI_6G_REG_SHIFT)  // 0x00c
#define DISP_DSI_VID_CFG0               (0x00cu + DISP_DSI_6G_REG_SHIFT)  // 0x010
#define DISP_DSI_VID_CFG1               (0x01cu + DISP_DSI_6G_REG_SHIFT)  // 0x020
#define DISP_DSI_ACTIVE_H               (0x020u + DISP_DSI_6G_REG_SHIFT)  // 0x024
#define DISP_DSI_ACTIVE_V               (0x024u + DISP_DSI_6G_REG_SHIFT)  // 0x028
#define DISP_DSI_TOTAL                  (0x028u + DISP_DSI_6G_REG_SHIFT)  // 0x02c
#define DISP_DSI_ACTIVE_HSYNC           (0x02cu + DISP_DSI_6G_REG_SHIFT)  // 0x030
#define DISP_DSI_ACTIVE_VSYNC_HPOS      (0x030u + DISP_DSI_6G_REG_SHIFT)  // 0x034
#define DISP_DSI_ACTIVE_VSYNC_VPOS      (0x034u + DISP_DSI_6G_REG_SHIFT)  // 0x038
#define DISP_DSI_CMD_DMA_CTRL           (0x038u + DISP_DSI_6G_REG_SHIFT)  // 0x03c
#define DISP_DSI_DMA_BASE               (0x044u + DISP_DSI_6G_REG_SHIFT)  // 0x048
#define DISP_DSI_DMA_LEN                (0x048u + DISP_DSI_6G_REG_SHIFT)  // 0x04c
#define DISP_DSI_ACK_ERR_STATUS         (0x064u + DISP_DSI_6G_REG_SHIFT)  // 0x068
#define DISP_DSI_RDBK_DATA0             (0x068u + DISP_DSI_6G_REG_SHIFT)  // 0x06c
#define DISP_DSI_TRIG_CTRL              (0x080u + DISP_DSI_6G_REG_SHIFT)  // 0x084
#define DISP_DSI_TRIG_DMA               (0x08cu + DISP_DSI_6G_REG_SHIFT)  // 0x090
#define DISP_DSI_LANE_STATUS            (0x0a4u + DISP_DSI_6G_REG_SHIFT)  // 0x0a8
#define DISP_DSI_LANE_CTRL              (0x0a8u + DISP_DSI_6G_REG_SHIFT)  // 0x0ac
#define DISP_DSI_LANE_SWAP_CTRL         (0x0acu + DISP_DSI_6G_REG_SHIFT)  // 0x0b0
#define DISP_DSI_CLKOUT_TIMING_CTRL     (0x0c0u + DISP_DSI_6G_REG_SHIFT)  // 0x0c4
#define DISP_DSI_EOT_PACKET_CTRL        (0x0c8u + DISP_DSI_6G_REG_SHIFT)  // 0x0cc
#define DISP_DSI_INTR_CTRL              (0x10cu + DISP_DSI_6G_REG_SHIFT)  // 0x110
#define DISP_DSI_RESET                  (0x114u + DISP_DSI_6G_REG_SHIFT)  // 0x118
#define DISP_DSI_CLK_CTRL               (0x118u + DISP_DSI_6G_REG_SHIFT)  // 0x11c
#define DISP_DSI_CLK_STATUS             (0x11cu + DISP_DSI_6G_REG_SHIFT)  // 0x120
#define DISP_DSI_PHY_RESET              (0x128u + DISP_DSI_6G_REG_SHIFT)  // 0x12c
#define DISP_DSI_RDBK_DATA_CTRL         (0x1d0u + DISP_DSI_6G_REG_SHIFT)  // 0x1d4
#define DISP_DSI_VERSION                (0x1f0u + DISP_DSI_6G_REG_SHIFT)  // 0x1f4
#define DISP_DSI_VID_COMP_MODE_CTRL     (0x29cu + DISP_DSI_6G_REG_SHIFT)  // 0x2a0 (VIDEO_COMPRESSION_MODE_CTRL)

#define DISP_DSI_CTRL_ENABLE            (1u << 0)
#define DISP_DSI_CTRL_VID_MODE_EN       (1u << 1)
#define DISP_DSI_CTRL_CMD_MODE_EN       (1u << 2)
#define DISP_DSI_CTRL_ALL_4_LANES       (0xfu << 4)
#define DISP_DSI_CTRL_CLK_EN            (1u << 8)
#define DISP_DSI_CTRL_ECC_CRC           ((1u << 20) | (1u << 24))

#define DISP_DSI_VID_CFG0_RGB888        (3u << 4)   // VID_DST_FORMAT_RGB888
#define DISP_DSI_VID_CFG0_SYNC_EVENTS   (1u << 8)   // non_burst_sync_event (dtbo_16.dts L10739)
#define DISP_DSI_VID_CFG0_BLLP_STOP     ((1u << 12) | (1u << 15))
#define DISP_DSI_VID_CFG0_DATABUS_WIDEN (1u << 25)  // CMD mode only on SM8250 (dsi_host.c L981)

#define DISP_DSI_CMD_DMA_BROADCAST      (1u << 31)
#define DISP_DSI_CMD_DMA_LOW_POWER      (1u << 26)
#define DISP_DSI_INTR_CMD_DMA_DONE      (1u << 0)
#define DISP_DSI_INTR_MASK_CMD_DMA_DONE (1u << 1)
#define DISP_DSI_INTR_ERROR             (1u << 24)
#define DISP_DSI_TRIG_DMA_SW            (4u << 0)   // TRIGGER_SW (dsi.xml L31)

#define DISP_DSI_CLK_CTRL_ENABLE_ALL    0x0000023fu  // AHBS/AHBM/PCLK/DSICLK/BYTECLK/ESCCLK/DYN_AHBM

// 7nm DSI PHYs (sm8250.dtsi L4944-4961, L5021-5038; dsi_phy_7nm.xml, dsi_phy_7nm.c)
#define DISP_DSI0_PHY_BASE              0x0ae94400ULL
#define DISP_DSI1_PHY_BASE              0x0ae96400ULL
#define DISP_DSI_PHY_CMN_OFF            0x000u  // 0x200
#define DISP_DSI_PHY_LANE_OFF           0x200u  // 0x280 (5 lanes x 0x80)
#define DISP_DSI_PHY_PLL_OFF            0x500u  // 0x260
#define DISP_DSI_PHY_SPAN               0x800ULL

#define DISP_PHY_CMN_REVISION_ID0       0x000u
#define DISP_PHY_CMN_CLK_CFG0           0x010u
#define DISP_PHY_CMN_CLK_CFG1           0x014u
#define DISP_PHY_CMN_GLBL_CTRL          0x018u
#define DISP_PHY_CMN_RBUF_CTRL          0x01cu
#define DISP_PHY_CMN_VREG_CTRL_0        0x020u
#define DISP_PHY_CMN_CTRL_0             0x024u
#define DISP_PHY_CMN_CTRL_2             0x02cu
#define DISP_PHY_CMN_CTRL_3             0x030u
#define DISP_PHY_CMN_LANE_CFG0          0x034u
#define DISP_PHY_CMN_LANE_CFG1          0x038u
#define DISP_PHY_CMN_PLL_CNTRL          0x03cu
#define DISP_PHY_CMN_LANE_CTRL0         0x0a0u
#define DISP_PHY_CMN_LANE_CTRL1         0x0a4u
#define DISP_PHY_CMN_TIMING_CTRL_0      0x0b4u  // 14 consecutive 32-bit regs (0xb4..0xe8)
#define DISP_PHY_CMN_GLBL_HSTX_STR0     0x0ecu
#define DISP_PHY_CMN_GLBL_RESCODE_TOP   0x0f4u
#define DISP_PHY_CMN_GLBL_RESCODE_BOT   0x0f8u
#define DISP_PHY_CMN_GLBL_LPTX_STR      0x100u
#define DISP_PHY_CMN_GLBL_PEMPH0        0x104u
#define DISP_PHY_CMN_GLBL_STR_SWI_CAL   0x10cu
#define DISP_PHY_CMN_VREG_CTRL_1        0x110u
#define DISP_PHY_CMN_CTRL_4             0x114u
#define DISP_PHY_CMN_PHY_STATUS         0x140u
#define DISP_PHY_CMN_LANE_STATUS0       0x148u
#define DISP_PHY_CMN_LANE_STATUS1       0x14cu

// CMN_CTRL_0 bits (dsi_phy_7nm.xml; patches 0100/0185)
#define DISP_PHY_CMN_CTRL_0_PLL_SHUTDOWNB   (1u << 5)
#define DISP_PHY_CMN_CTRL_0_DIGTOP_PWRDN_B  (1u << 6)

// 7nm DSI PHY PLL register offsets relative to DISP_DSI_PHY_PLL_OFF (0x500; dsi_phy_7nm.xml)
#define DISP_PHY_PLL_DEC_START          0x008u
#define DISP_PHY_PLL_DIV_FRAC_START1    0x00cu
#define DISP_PHY_PLL_DIV_FRAC_START2    0x010u
#define DISP_PHY_PLL_DIV_FRAC_START3    0x014u
#define DISP_PHY_PLL_SYSTEM_MUXES       0x028u
#define DISP_PHY_PLL_LOCK_CFG           0x038u
#define DISP_PHY_PLL_MUX_ENABLE         0xc0u  // patch 0185
#define DISP_PHY_PLL_REF_HZ             19200000ULL
#define DISP_PHY_PLL_VCO_DIV_DEFAULT    4u     // keeps 839/1007 MHz bitclk in 3.35..4.03 GHz VCO range

// SM8250 DISP_CC_PLL1 (Lucid PLL) nominal rate & truncated div-by-7 MDP rate (patch 0199)
#define DISP_CC_PLL1_NOMINAL_HZ         600000000u
#define DISP_CC_MDP_DIV7_RATE_HZ        85714285u  // truncated from 85714286 to avoid spurious PLL1 retuning
#define DISP_CC_PLL1_RETUNE_TOL_HZ      512u

// Dual-DSI bonded command-sync trigger controller index (patch 0001: sync on DSI0, not DSI1)
#define DISP_DSI_SYNC_TRIGGER_IDX       0u

// Per-lane offsets relative to DISP_DSI_PHY_LANE_OFF (5 lanes x 0x80; dsi_phy_7nm.xml L63-71)
#define DISP_PHY_LN_STRIDE              0x080u
#define DISP_PHY_LN_CFG0                0x000u
#define DISP_PHY_LN_CFG1                0x004u
#define DISP_PHY_LN_CFG2                0x008u
#define DISP_PHY_LN_PIN_SWAP            0x010u
#define DISP_PHY_LN_LPRX_CTRL           0x014u
#define DISP_PHY_LN_TX_DCTRL            0x018u

// ============================================================================
// 5. Panel Power, Reset, TE & KTZ8866 Backlight — pipamainline.dts, dtbo_16.dts, pinctrl-sm8250.c
// ============================================================================
#define DISP_TLMM_BASE                  0x0f000000ULL
#define DISP_TLMM_SIZE                  0x00c00000ULL
#define DISP_TLMM_TILE_WEST             0x00100000u  // sm8250.dtsi L5134: 0x0f100000
#define DISP_TLMM_TILE_SOUTH            0x00500000u  // sm8250.dtsi L5135: 0x0f500000
#define DISP_TLMM_TILE_NORTH            0x00900000u  // sm8250.dtsi L5136: 0x0f900000
#define DISP_TLMM_GPIO_STRIDE           0x00001000u
#define DISP_TLMM_GPIO_CFG              0x0000u
#define DISP_TLMM_GPIO_IN_OUT           0x0004u
#define DISP_TLMM_OUT_BIT               (1u << 1)
#define DISP_TLMM_IN_BIT                (1u << 0)

// Exact Xiaomi Pad 6 display GPIOs (pipamainline.dts L69-110, L681-695, L856-866, L1309-1330):
#define DISP_GPIO_DVDD_LDO              13u   // NORTH (pinctrl-sm8250.c L1144), 1.3 V
#define DISP_GPIO_PANEL_ID              30u   // NORTH (dtbo_16.dts L14731 ktz8866,panelid-gpio)
#define DISP_GPIO_DVDD_BUCK             36u   // SOUTH (pipamainline.dts L96), 1.3 V
#define DISP_GPIO_TE_VSYNC              66u   // NORTH (pipamainline.dts L1326, func=mdp_vsync)
#define DISP_GPIO_PANEL_RESET           75u   // SOUTH (pipamainline.dts L690/1310)
#define DISP_GPIO_BL_ENP_5P5            130u  // SOUTH (pipamainline.dts L75), +5.5 V LCD bias
#define DISP_GPIO_BL_ENN_5P5            131u  // SOUTH (pipamainline.dts L86), -5.5 V LCD bias
#define DISP_GPIO_KTZ8866_HWEN          139u  // WEST  (pipamainline.dts L861), backlight HWEN

// KTZ8866 Backlight & LCD Bias I2C controller (sm8250.dtsi L1938, pipamainline.dts L852-867)
#define DISP_KTZ8866_I2C11_BASE         0x00a8c000ULL  // QUPv3 Wrapper 1 SE3
#define DISP_KTZ8866_I2C_ADDR           0x11u
#define DISP_KTZ8866_LED_SINKS          5u
#define DISP_KTZ8866_MAX_BRIGHTNESS     0x0fffu  // 12-bit (dtbo_16.dts L10794)

// NT36532 Panel geometry & DSC v1.1 parameters (panel-novatek-nt36532.c & dtbo_16.dts L10802-10884)
#define DISP_PANEL_WIDTH                1800u
#define DISP_PANEL_HEIGHT               2880u
#define DISP_PANEL_HALF_WIDTH           900u   // per DSI link (0x384)
#define DISP_PANEL_WIDTH_MM             148u
#define DISP_PANEL_HEIGHT_MM            237u
#define DISP_PANEL_MAKER_CSOT_36        0x36u  // dtbo_16.dts L10779: mi,panel-id 0x4d383241 0x360200
#define DISP_PANEL_MAKER_TIANMA_42      0x42u  // dtbo_16.dts L10893: m82_42_02_0b

#define DISP_DSC_VERSION_MAJOR          1u
#define DISP_DSC_VERSION_MINOR          1u
#define DISP_DSC_BPC                    8u
#define DISP_DSC_BPP                    8u
#define DISP_DSC_LINE_BUF_DEPTH         9u
#define DISP_DSC_SLICE_WIDTH            450u   // 0x1c2
#define DISP_DSC_SLICE_HEIGHT           20u    // 0x14
#define DISP_DSC_SLICE_COUNT            2u     // 2 slices per DSI link (4 total across 1800 px)
#define DISP_DSC_SLICE_PER_PKT          2u
#define DISP_DSC_CHUNK_SIZE             450u   // (450 * 8) / 8 = 450 B
#define DISP_DSC_PPS_BYTES              128u
#define DISP_DSI_STOCK_BITCLK_HZ        1007032320u  // 0x3c061800 (dtbo_16.dts L10816)

// MIPI DSI Data Types (MIPI DSI Spec v1.2 Table 16)
#define DISP_MIPI_DSI_DCS_SHORT_WRITE       0x05u
#define DISP_MIPI_DSI_DCS_READ              0x06u
#define DISP_MIPI_DSI_COMPRESSION_MODE      0x07u
#define DISP_MIPI_DSI_PPS_TX                0x0au
#define DISP_MIPI_DSI_COMPRESSED_PIXEL      0x0bu
#define DISP_MIPI_DSI_DCS_SHORT_WRITE_PARAM 0x15u
#define DISP_MIPI_DSI_DCS_LONG_WRITE        0x39u

// Stock 14-byte 7nm DSI PHY timing table from Xiaomi Pad 6 dtbo_16.dts L10881:
static const uint8_t pipa_dsi_7nm_phy_timings[14] = {
    0x00u, 0x22u, 0x08u, 0x09u, 0x19u, 0x17u, 0x09u,
    0x09u, 0x09u, 0x02u, 0x04u, 0x00u, 0x1cu, 0x0eu
};

// ============================================================================
// 6. Data Structures & Pure Hardware Helpers
// ============================================================================
typedef struct pipa_disp_mode {
    uint16_t refresh_hz;
    uint16_t hactive;       // full panel (1800)
    uint16_t hfp;           // full panel (200)
    uint16_t hsw;           // full panel (4)
    uint16_t hbp;           // full panel (92)
    uint16_t vactive;       // 2880
    uint16_t vfp;           // VFP (porch DFPS varies this)
    uint16_t vsw;           // 2
    uint16_t vbp;           // 214
    uint32_t pclk_khz;      // total pixel clock kHz
    uint32_t dsi_bitclk_hz; // per-lane HS bitclock Hz
    uint8_t  dcs_b3;        // NT36532 page 0x10 reg 0xb3 (dtbo_16.dts L10835-10841)
    uint8_t  dcs_b2;        // NT36532 page 0x10 reg 0xb2
} pipa_disp_mode_t;

// Verified Xiaomi Pad 6 NT36532 modes (panel-novatek-nt36532.c + dtbo_16.dts L10776-10841):
// 60 Hz & 90 Hz use VFP porch extension on the 120 Hz line clock (374.64 kHz, dfps_immediate_porch_mode_vfp);
// 144 Hz uses the stock 144 Hz-capable DSI bitclock (1,007,032,320 Hz = 0x3c061800).
static const pipa_disp_mode_t pipa_disp_modes[4] = {
    // 60 Hz (exact 60.000 Hz via VFP porch extension from 120 Hz line clock: Vtotal = 6244)
    { 60u,  1800u, 200u, 4u, 92u, 2880u, 3148u, 2u, 214u, 785245u,  839193600u, 0x40u, 0x91u },
    // 90 Hz (89.993 Hz via VFP porch extension from 120 Hz line clock: Vtotal = 4163)
    { 90u,  1800u, 200u, 4u, 92u, 2880u, 1067u, 2u, 214u, 785245u,  839193600u, 0x80u, 0x00u },
    // 120 Hz (exact 120.000 Hz — mainline panel-novatek-nt36532.c L477 & dtbo_16.dts timing@0)
    { 120u, 1800u, 200u, 4u, 92u, 2880u,   26u, 2u, 214u, 785245u,  839193600u, 0x40u, 0x91u },
    // 144 Hz (exact 144.000 Hz — dtbo_16.dts L10778/10816/10835, bitclk = 0x3c061800)
    { 144u, 1800u, 200u, 4u, 92u, 2880u,   26u, 2u, 214u, 942295u, 1007032320u, 0x00u, 0x00u },
};

static inline uint32_t pipa_disp_tlmm_tile(uint32_t gpio) {
    switch (gpio) {
    case DISP_GPIO_KTZ8866_HWEN:
        return DISP_TLMM_TILE_WEST;
    case DISP_GPIO_DVDD_LDO:
    case DISP_GPIO_PANEL_ID:
    case DISP_GPIO_TE_VSYNC:
        return DISP_TLMM_TILE_NORTH;
    case DISP_GPIO_DVDD_BUCK:
    case DISP_GPIO_PANEL_RESET:
    case DISP_GPIO_BL_ENP_5P5:
    case DISP_GPIO_BL_ENN_5P5:
    default:
        return DISP_TLMM_TILE_SOUTH;
    }
}

static inline uint32_t pipa_disp_tlmm_off(uint32_t gpio) {
    return pipa_disp_tlmm_tile(gpio) + gpio * DISP_TLMM_GPIO_STRIDE;
}

// Two-phase SError guard:
//   Phase A: NEVER read or write DISPCC (0x0af00000) unless GCC_DISP_AHB_CLK is live (CLK_OFF == 0).
//   Phase B: NEVER touch MDSS/DPU/DSI/DSI_PHY (0x0ae00000..0x0ae97000) unless GCC DISP AHB +
//            HF AXI + DISPCC MDSS_GDSC (PWR_ON) + DISP_CC_MDSS_AHB_CLK are all verified live.
// Prevents the asynchronous SError panic documented in package/MdssProbe.cpp (2026-10-25).
static inline int pipa_disp_gcc_safe_for_dispcc(uint32_t gcc_ahb) {
    return (gcc_ahb & DISP_CBCR_CLK_OFF) == 0u ? 1 : 0;
}

static inline int pipa_disp_clocks_safe_for_mdss(uint32_t gcc_ahb, uint32_t gcc_hf_axi,
                                                 uint32_t mdss_gdsc, uint32_t dispcc_ahb) {
    if (!pipa_disp_gcc_safe_for_dispcc(gcc_ahb)) return 0;
    if ((gcc_hf_axi & DISP_CBCR_CLK_OFF) != 0u) return 0;
    if ((mdss_gdsc & DISP_GDSC_PWR_ON) == 0u) return 0;
    if ((dispcc_ahb & DISP_CBCR_CLK_OFF) != 0u) return 0;
    return 1;
}

static inline const pipa_disp_mode_t *pipa_disp_select_mode(uint32_t hz) {
    for (size_t i = 0; i < sizeof(pipa_disp_modes) / sizeof(pipa_disp_modes[0]); ++i) {
        if (pipa_disp_modes[i].refresh_hz == hz) return &pipa_disp_modes[i];
    }
    return &pipa_disp_modes[2];  // default 120 Hz
}

// Resolve boot refresh rate from optional `pipa-display-hz=<hz>` and opt-in `pipa-perf=1` preset.
// Explicit `pipa-display-hz` always wins (validated to 60/90/120/144 Hz); `pipa-perf=1` selects the
// 120 Hz performance preset (`DISP_PERF_PRESET_HZ`) when no explicit rate was requested.
static inline uint32_t pipa_disp_resolve_target_hz(uint32_t boot_hz_arg, int has_hz_arg, int perf_preset) {
    if (has_hz_arg) {
        return pipa_disp_select_mode(boot_hz_arg)->refresh_hz;
    }
    if (perf_preset) {
        return DISP_PERF_PRESET_HZ;
    }
    return DISP_PERF_PRESET_HZ;
}

static inline uint32_t pipa_disp_mode_htotal(const pipa_disp_mode_t *m) {
    return (uint32_t)m->hactive + m->hfp + m->hsw + m->hbp;
}

static inline uint32_t pipa_disp_mode_vtotal(const pipa_disp_mode_t *m) {
    return (uint32_t)m->vactive + m->vfp + m->vsw + m->vbp;
}

// Compute DFPS VFP porch extension for a target fps at a fixed base line clock.
// Returns 0 on invalid arguments or if target_fps > base_fps.
static inline uint32_t pipa_disp_calc_dfps_vfp(uint32_t base_fps, uint32_t base_vtotal,
                                               uint32_t base_vfp, uint32_t target_fps) {
    if (base_fps == 0u || target_fps == 0u || target_fps > base_fps) return 0u;
    uint32_t target_vtotal = (base_vtotal * base_fps + target_fps / 2u) / target_fps;
    if (target_vtotal < base_vtotal) return base_vfp;
    return base_vfp + (target_vtotal - base_vtotal);
}

// Compute DPU INTF timing registers for a single DSI link (half horizontal geometry).
typedef struct pipa_intf_timing_regs {
    uint32_t hsync_ctl;
    uint32_t vsync_period_f0;
    uint32_t vsync_pulse_width_f0;
    uint32_t display_hctl;
    uint32_t display_v_start_f0;
    uint32_t display_v_end_f0;
    uint32_t intf_panel_format;
    uint32_t dsi_active_h;
    uint32_t dsi_active_v;
    uint32_t dsi_total;
    uint32_t dsi_active_hsync;
    uint32_t dsi_active_vsync_vpos;
    uint32_t dsi_vid_comp_ctrl;
} pipa_intf_timing_regs_t;

static inline void pipa_disp_compute_link_regs(const pipa_disp_mode_t *m,
                                               pipa_intf_timing_regs_t *out) {
    uint32_t hact = (uint32_t)m->hactive / 2u;     // 900 px per DSI link
    uint32_t hfp  = (uint32_t)m->hfp / 2u;         // 100
    uint32_t hsw  = (uint32_t)m->hsw / 2u;         // 2
    uint32_t hbp  = (uint32_t)m->hbp / 2u;         // 46
    uint32_t vtot = pipa_disp_mode_vtotal(m);      // 3122 @ 120/144 Hz, 6244 @ 60 Hz

    // Compressed horizontal active pixels per link: 900 * 8bpp / 24bpp = 300 pclk cycles
    // (dsi_host.c L980-989: h_total is adjusted using compressed hdisplay in DSC video mode).
    uint32_t dsc_hact = (hact * DISP_DSC_BPP) / 24u;
    uint32_t dsc_htot = dsc_hact + hfp + hsw + hbp;

    uint32_t hstart = hsw + hbp;
    uint32_t hend   = hstart + dsc_hact - 1u;
    uint32_t vstart = (uint32_t)m->vsw + m->vbp;
    uint32_t vend   = vstart + m->vactive - 1u;

    out->hsync_ctl            = (dsc_htot << 16) | (hsw & 0xffffu);
    out->vsync_period_f0      = vtot * dsc_htot;
    out->vsync_pulse_width_f0 = (uint32_t)m->vsw * dsc_htot;
    out->display_hctl         = (hend << 16) | (hstart & 0xffffu);
    out->display_v_start_f0   = vstart * dsc_htot;
    out->display_v_end_f0     = (vend + 1u) * dsc_htot - 1u;
    // RGB888 8bpc panel format: BPC8(3) | (BPC8<<2) | (BPC8<<4) | (0x21<<8) (dpu_hw_intf.c L219)
    out->intf_panel_format    = 0x0000213fu;

    // DSI controller timing registers (dsi.xml L161-184, dsi_host.c L996-1012)
    out->dsi_active_h          = ((hstart + dsc_hact) << 16) | (hstart & 0xfffu);
    out->dsi_active_v          = ((vstart + m->vactive) << 16) | (vstart & 0xfffu);
    out->dsi_total             = ((vtot - 1u) << 16) | ((dsc_htot - 1u) & 0xfffu);
    out->dsi_active_hsync      = (hsw << 16) | 0u;
    out->dsi_active_vsync_vpos = ((uint32_t)m->vsw << 16) | 0u;

    // VIDEO_COMPRESSION_MODE_CTRL (dsi.xml L366-372):
    // 2 slices/pkt * 450 B/slice = 900 B word count, datatype = 0x0b, pkt_per_line = 1, en = 1.
    uint32_t wc = DISP_DSC_SLICE_PER_PKT * DISP_DSC_CHUNK_SIZE;
    out->dsi_vid_comp_ctrl = (wc << 16)
                           | ((DISP_MIPI_DSI_COMPRESSED_PIXEL & 0x3fu) << 8)
                           | (1u << 6)
                           | 1u;
}

// ============================================================================
// 7. VESA DSC v1.1 128-Byte PPS Packer (panel-novatek-nt36532.c L495-530)
// ============================================================================
static inline void pipa_disp_pack_nt36532_pps(uint8_t pps[DISP_DSC_PPS_BYTES]) {
    for (size_t i = 0; i < DISP_DSC_PPS_BYTES; ++i) pps[i] = 0u;

    // Exact VESA DSC v1.1 PPS header for 1800x2880, slice 450x20, 8bpc, 8bpp, block_pred=1:
    pps[0]  = (uint8_t)((DISP_DSC_VERSION_MAJOR << 4) | DISP_DSC_VERSION_MINOR);  // 0x11
    pps[1]  = 0x00u;                                                              // pps_identifier
    pps[2]  = 0x00u;                                                              // reserved
    pps[3]  = (uint8_t)((DISP_DSC_BPC << 4) | DISP_DSC_LINE_BUF_DEPTH);           // 0x89
    // byte 4: block_pred_enable(bit 5)=1, convert_rgb(bit 4)=1, simple_422=0, vbr=0, bpp[9:8]=0
    pps[4]  = 0x30u;
    pps[5]  = (uint8_t)(DISP_DSC_BPP << 4);                                       // 0x80 (8.0 bpp)
    pps[6]  = (uint8_t)(DISP_PANEL_HEIGHT >> 8);                                  // 0x0b
    pps[7]  = (uint8_t)(DISP_PANEL_HEIGHT & 0xffu);                               // 0x40 (2880)
    pps[8]  = (uint8_t)(DISP_PANEL_WIDTH >> 8);                                   // 0x07
    pps[9]  = (uint8_t)(DISP_PANEL_WIDTH & 0xffu);                                // 0x08 (1800)
    pps[10] = (uint8_t)(DISP_DSC_SLICE_HEIGHT >> 8);                              // 0x00
    pps[11] = (uint8_t)(DISP_DSC_SLICE_HEIGHT & 0xffu);                           // 0x14 (20)
    pps[12] = (uint8_t)(DISP_DSC_SLICE_WIDTH >> 8);                               // 0x01
    pps[13] = (uint8_t)(DISP_DSC_SLICE_WIDTH & 0xffu);                            // 0xc2 (450)
    pps[14] = (uint8_t)(DISP_DSC_CHUNK_SIZE >> 8);                                // 0x01
    pps[15] = (uint8_t)(DISP_DSC_CHUNK_SIZE & 0xffu);                             // 0xc2 (450)
    pps[16] = 0x02u;  // initial_xmit_delay = 512 (0x0200)
    pps[17] = 0x00u;
    pps[18] = 0x01u;  // initial_dec_delay = 478 (standard 8bpc/8bpp slice_width=450)
    pps[19] = 0xdeu;
    pps[21] = 0x20u;  // initial_scale_value = 32
    pps[22] = 0x01u;  // scale_increment_interval = 439
    pps[23] = 0xb7u;
    pps[25] = 0x06u;  // scale_decrement_interval = 6
    pps[27] = 0x0cu;  // first_line_bpg_offset = 12
    pps[28] = 0x05u;  // nfl_bpg_offset = 1365
    pps[29] = 0x55u;
    pps[30] = 0x0bu;  // slice_bpg_offset = 2855
    pps[31] = 0x27u;
    pps[32] = 0x18u;  // initial_offset = 6144
    pps[33] = 0x00u;
    pps[34] = 0x10u;  // final_offset = 4336
    pps[35] = 0xf0u;
    pps[36] = 0x03u;  // flatness_min_qp = 3
    pps[37] = 0x0cu;  // flatness_max_qp = 12
    pps[38] = 0x20u;  // rc_model_size = 8192
    pps[39] = 0x00u;
    pps[40] = 0x06u;  // rc_edge_factor = 6
    pps[41] = 0x0bu;  // rc_quant_incr_limit0 = 11
    pps[42] = 0x0bu;  // rc_quant_incr_limit1 = 11
    pps[43] = 0x33u;  // rc_tgt_offset_hi=3, lo=3

    // Standard VESA DSC v1.1 14-entry rc_buf_thresh (bytes 44..57)
    static const uint8_t rc_buf_thresh[14] = {
        0x0eu, 0x1cu, 0x2au, 0x38u, 0x46u, 0x54u, 0x62u,
        0x69u, 0x70u, 0x77u, 0x79u, 0x7bu, 0x7du, 0x7eu
    };
    for (size_t i = 0; i < 14u; ++i) pps[44u + i] = rc_buf_thresh[i];

    // Standard VESA DSC v1.1 Table E-5 15-entry rc_range_parameters for 8bpc / 8bpp (bytes 58..87).
    // Packed big-endian 16-bit: [15:11]=min_qp, [10:6]=max_qp, [5:0]=bpg_offset (6-bit signed).
    static const uint16_t rc_range_params[15] = {
        0x0102u, 0x0100u, 0x0940u, 0x09beu, 0x19fcu,
        0x19fau, 0x19f8u, 0x1a38u, 0x1a78u, 0x1ab6u,
        0x2af6u, 0x2b34u, 0x2b74u, 0x3b74u, 0x6bf4u
    };
    for (size_t i = 0; i < 15u; ++i) {
        pps[58u + i * 2u]      = (uint8_t)(rc_range_params[i] >> 8);
        pps[58u + i * 2u + 1u] = (uint8_t)(rc_range_params[i] & 0xffu);
    }
}

// Opt-in VESA DSC v1.1 10-bpc / 8-bpp PPS packer for 10-bit Display P3 experiments on NT36532.
// Keeps identical 1800x2880 geometry, 450x20 slice, and 8.0 bpp link rate; adjusts bpc/linebuf/QP tables per VESA DSC 1.1.
static inline void pipa_disp_pack_nt36532_pps_10bpc(uint8_t pps[DISP_DSC_PPS_BYTES]) {
    pipa_disp_pack_nt36532_pps(pps);
    pps[3]  = 0xabu;  // bits_per_component = 10 (0xa), linebuf_depth = 11 (0xb)
    pps[36] = 0x07u;  // flatness_min_qp = 7 (10bpc)
    pps[37] = 0x10u;  // flatness_max_qp = 16 (10bpc)
    pps[41] = 0x0fu;  // rc_quant_incr_limit0 = 15 (10bpc)
    pps[42] = 0x0fu;  // rc_quant_incr_limit1 = 15 (10bpc)
    // Standard VESA DSC v1.1 15-entry rc_range_parameters for 10bpc / 8bpp (bytes 58..87):
    static const uint16_t rc_range_10bpc[15] = {
        0x01c2u, 0x11c0u, 0x19c0u, 0x1a3eu, 0x2a7cu,
        0x2a7au, 0x2a78u, 0x2ab8u, 0x2af8u, 0x2b36u,
        0x3b76u, 0x3bb4u, 0x3bf4u, 0x4bf4u, 0x7c74u
    };
    for (size_t i = 0; i < 15u; ++i) {
        pps[58u + i * 2u]      = (uint8_t)(rc_range_10bpc[i] >> 8);
        pps[58u + i * 2u + 1u] = (uint8_t)(rc_range_10bpc[i] & 0xffu);
    }
}

// ============================================================================
// 8. MIPI DSI Packet Builder (6-bit ECC + CRC-16-CCITT, MIPI DSI Spec Section 9)
// ============================================================================
static inline uint8_t pipa_dsi_calc_ecc(uint8_t b0, uint8_t b1, uint8_t b2) {
    uint32_t d = (uint32_t)b0 | ((uint32_t)b1 << 8) | ((uint32_t)b2 << 16);
    static const uint32_t masks[6] = {
        0xf12cb7u,  // P0
        0xf2555bu,  // P1
        0x749a6du,  // P2
        0xb8e38eu,  // P3
        0xdf03f0u,  // P4
        0xeffc00u,  // P5
    };
    uint8_t ecc = 0u;
    for (int bit = 0; bit < 6; ++bit) {
        uint32_t v = d & masks[bit];
        uint8_t p = 0u;
        while (v != 0u) {
            p ^= (uint8_t)(v & 1u);
            v >>= 1;
        }
        ecc |= (uint8_t)(p << bit);
    }
    return ecc;
}

static inline uint16_t pipa_dsi_calc_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xffffu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i];
        for (int b = 0; b < 8; ++b) {
            if ((crc & 1u) != 0u) crc = (uint16_t)((crc >> 1) ^ 0x8408u);
            else crc >>= 1;
        }
    }
    return crc;
}

static inline size_t pipa_dsi_build_short_pkt(uint8_t vc, uint8_t dtype,
                                              uint8_t d0, uint8_t d1, uint8_t out[4]) {
    uint8_t di = (uint8_t)(((vc & 3u) << 6) | (dtype & 0x3fu));
    out[0] = di;
    out[1] = d0;
    out[2] = d1;
    out[3] = pipa_dsi_calc_ecc(out[0], out[1], out[2]);
    return 4u;
}

static inline size_t pipa_dsi_build_long_pkt(uint8_t vc, uint8_t dtype,
                                             const uint8_t *payload, size_t len,
                                             uint8_t *out, size_t out_cap) {
    if (len > 0xffffu || out_cap < len + 6u) return 0u;
    out[0] = (uint8_t)(((vc & 3u) << 6) | (dtype & 0x3fu));
    out[1] = (uint8_t)(len & 0xffu);
    out[2] = (uint8_t)((len >> 8) & 0xffu);
    out[3] = pipa_dsi_calc_ecc(out[0], out[1], out[2]);
    for (size_t i = 0; i < len; ++i) out[4u + i] = payload[i];
    uint16_t crc = pipa_dsi_calc_crc16(payload, len);
    out[4u + len] = (uint8_t)(crc & 0xffu);
    out[5u + len] = (uint8_t)((crc >> 8) & 0xffu);
    return len + 6u;
}

// ============================================================================
// 9. Staged Bring-Up Engine (`pipa-display=1..4`) — Host-Testable with Mock Ops
// ============================================================================
enum pipa_disp_block {
    DISP_BLK_GCC = 0,
    DISP_BLK_DISPCC,
    DISP_BLK_TLMM,
    DISP_BLK_MDSS,
    DISP_BLK_DPU,
    DISP_BLK_DSI0,
    DISP_BLK_DSI1,
    DISP_BLK_DSI0_PHY,
    DISP_BLK_DSI1_PHY,
};

typedef struct pipa_disp_ops {
    uint32_t (*rd32)(void *ctx, int blk, uint32_t off);
    void     (*wr32)(void *ctx, int blk, uint32_t off, uint32_t val);
    void     (*udelay)(void *ctx, uint32_t us);
    int      (*send_dcs)(void *ctx, uint8_t dtype, const uint8_t *buf, size_t len);
    int      (*read_maker)(void *ctx, uint8_t *maker_out);
    void    *ctx;
} pipa_disp_ops_t;

typedef struct pipa_disp_state {
    uint32_t stage_done;
    int      last_error;
    uint32_t gcc_disp_ahb;
    uint32_t gcc_disp_hf_axi;
    uint32_t mdss_gdsc;
    uint32_t dispcc_ahb;
    uint32_t dispcc_mdp;
    uint32_t mdss_hw_ver;
    uint32_t dpu_hw_ver;
    uint32_t dsi0_ver;
    uint32_t dsi1_ver;
    uint32_t dsi0_ctrl;
    uint32_t dsi1_ctrl;
    uint32_t phy0_status;
    uint32_t phy1_status;
    uint32_t intf1_frame_count;
    uint32_t intf2_frame_count;
    uint32_t intf1_timing_en;
    uint32_t intf2_timing_en;
    uint32_t live_hsync_ctl;
    uint32_t live_vsync_period;
    uint32_t te_gpio_cfg;
    uint32_t active_hz;
    uint32_t measured_hz;
    uint32_t active_vfp;
    uint32_t active_bitclk_hz;
    uint64_t scanout_fb_pa;
    uint32_t scanout_width;
    uint32_t scanout_height;
    uint32_t scanout_stride;
    uint32_t scanout_flushes;
    uint8_t  panel_maker;
    uint8_t  clocks_safe;
    uint8_t  handoff_active;   // 1 when UEFI continuous splash (INTF1/2 + DSI0/1 video) is already live
    uint8_t  dsc_enabled;
    uint8_t  perf_preset_120hz;
    uint8_t  panel_blanked;    // 1 when panel is in DCS 0x28 Display Off + 0x10 Sleep In state
    uint8_t  pll_bias_refcnt;  // bonded-mode PLL bias refcount (patches 0100/0184/0185)
    uint8_t  gpio_power_mask;  // bit0=dvdd_ldo, bit1=dvdd_buck, bit2=enp, bit3=enn, bit4=rst, bit5=hwen
} pipa_disp_state_t;

static inline uint8_t pipa_disp_sample_gpios(const pipa_disp_ops_t *ops) {
    static const uint32_t pins[6] = {
        DISP_GPIO_DVDD_LDO, DISP_GPIO_DVDD_BUCK, DISP_GPIO_BL_ENP_5P5,
        DISP_GPIO_BL_ENN_5P5, DISP_GPIO_PANEL_RESET, DISP_GPIO_KTZ8866_HWEN
    };
    uint8_t mask = 0u;
    for (uint32_t i = 0; i < 6u; ++i) {
        uint32_t v = ops->rd32(ops->ctx, DISP_BLK_TLMM, pipa_disp_tlmm_off(pins[i]) + DISP_TLMM_GPIO_IN_OUT);
        if ((v & (DISP_TLMM_OUT_BIT | DISP_TLMM_IN_BIT)) != 0u) mask |= (uint8_t)(1u << i);
    }
    return mask;
}

// Read panel vendor strapping pin (GPIO 30 NORTH, dtbo_16.dts ktz8866,panelid-gpio):
// LOW -> CSOT (0x36), HIGH -> Tianma (0x42). 100% SError-safe (TLMM only, zero DSI traffic).
static inline uint8_t pipa_disp_read_panel_id_gpio(const pipa_disp_ops_t *ops) {
    if (!ops || !ops->rd32) return DISP_PANEL_MAKER_CSOT_36;
    uint32_t v = ops->rd32(ops->ctx, DISP_BLK_TLMM,
                           pipa_disp_tlmm_off(DISP_GPIO_PANEL_ID) + DISP_TLMM_GPIO_IN_OUT);
    return (v & DISP_TLMM_IN_BIT) ? DISP_PANEL_MAKER_TIANMA_42 : DISP_PANEL_MAKER_CSOT_36;
}

// Infer active refresh rate from live DPU INTF timing registers during continuous-splash handoff.
// Vtotal = vsync_period_f0 / (hsync_ctl >> 16): ~6244 -> 60 Hz, ~4163 -> 90 Hz, ~3122 -> 120 Hz.
static inline uint32_t pipa_disp_infer_hz_from_intf(uint32_t hsync_ctl, uint32_t vsync_period_f0,
                                                    uint32_t fallback_hz) {
    uint32_t htot = hsync_ctl >> 16;
    if (htot == 0u || vsync_period_f0 == 0u) return fallback_hz;
    uint32_t vtot = vsync_period_f0 / htot;
    if (vtot >= 5200u) return 60u;
    if (vtot >= 3600u) return 90u;
    if (vtot >= 2900u) return (fallback_hz == 144u) ? 144u : 120u;
    return fallback_hz;
}

static inline int pipa_disp_enable_cbcr(const pipa_disp_ops_t *ops, int blk, uint32_t off) {
    uint32_t v = ops->rd32(ops->ctx, blk, off);
    if ((v & DISP_CBCR_CLK_ENABLE) == 0u) {
        ops->wr32(ops->ctx, blk, off, v | DISP_CBCR_CLK_ENABLE);
    }
    for (int i = 0; i < 100; ++i) {
        if ((ops->rd32(ops->ctx, blk, off) & DISP_CBCR_CLK_OFF) == 0u) return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 5u);
    }
    return -110;  // ETIMEDOUT
}

static inline int pipa_disp_enable_gdsc(const pipa_disp_ops_t *ops) {
    uint32_t v = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_GDSC);
    if ((v & DISP_GDSC_PWR_ON) == 0u) {
        ops->wr32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_GDSC, v & ~DISP_GDSC_SW_COLLAPSE);
    }
    for (int i = 0; i < 100; ++i) {
        if ((ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_GDSC) & DISP_GDSC_PWR_ON) != 0u)
            return 0;
        if (ops->udelay) ops->udelay(ops->ctx, 10u);
    }
    return -110;
}

// SM8250 DPU 6.0 DSC/PINGPONG pairing rule (patch 0190):
// Pair DSC n only with PINGPONG n to avoid DSC_CTL mux kickoff timeouts.
static inline int pipa_disp_dsc_pp_pair_valid(int dsc_idx, int pp_idx) {
    return (dsc_idx >= 0 && pp_idx >= 0 && dsc_idx == pp_idx) ? 1 : 0;
}

// DISP_CC_PLL1 (Lucid PLL) spurious retune guard (patch 0199):
// Truncating 600 MHz / 7 to 85,714,285 Hz avoids rounding up to 600,000,002 -> 600,000,292 Hz.
static inline uint32_t pipa_disp_pll1_reconstruct_hz(uint32_t mdp_rate_hz, uint32_t div) {
    if (div == 0u) return 0u;
    return mdp_rate_hz * div;
}

static inline int pipa_disp_pll1_should_retune(uint32_t current_hz, uint32_t requested_hz) {
    if (requested_hz == 0u) return 0;
    uint32_t diff = (current_hz > requested_hz) ? (current_hz - requested_hz)
                                                : (requested_hz - current_hz);
    return (diff > DISP_CC_PLL1_RETUNE_TOL_HZ) ? 1 : 0;
}

// 7nm DSI PHY PLL fractional-N divider calculation (TCXO 19.2 MHz, 20-bit fraction).
typedef struct pipa_disp_dsi_pll_cfg {
    uint32_t bitclk_hz;
    uint32_t vco_hz;
    uint32_t vco_div;
    uint32_t dec_start;
    uint32_t frac_start;       // 20-bit fractional numerator (bits [19:0])
    uint32_t byteclk_hz;
    uint32_t actual_bitclk_hz;
    uint8_t  div_frac_start1;  // frac[7:0]
    uint8_t  div_frac_start2;  // frac[15:8]
    uint8_t  div_frac_start3;  // frac[19:16]
    uint8_t  pll_system_muxes; // 0xc0 when enabled (patch 0185)
} pipa_disp_dsi_pll_cfg_t;

static inline int pipa_disp_calc_dsi_pll_7nm(uint32_t bitclk_hz, pipa_disp_dsi_pll_cfg_t *out) {
    if (!out || bitclk_hz == 0u) return -22;
    uint32_t vco_div = DISP_PHY_PLL_VCO_DIV_DEFAULT;
    uint64_t vco_hz = (uint64_t)bitclk_hz * (uint64_t)vco_div;
    uint32_t dec_start = (uint32_t)(vco_hz / DISP_PHY_PLL_REF_HZ);
    uint64_t rem = vco_hz % DISP_PHY_PLL_REF_HZ;
    uint32_t frac_start = (uint32_t)((rem * (1ULL << 20) + (DISP_PHY_PLL_REF_HZ / 2ULL)) /
                                     DISP_PHY_PLL_REF_HZ);
    if (frac_start >= (1u << 20)) {
        frac_start -= (1u << 20);
        dec_start++;
    }
    uint64_t actual_vco = (uint64_t)dec_start * DISP_PHY_PLL_REF_HZ +
                          ((uint64_t)frac_start * DISP_PHY_PLL_REF_HZ + (1ULL << 19)) / (1ULL << 20);

    out->bitclk_hz        = bitclk_hz;
    out->vco_hz           = (uint32_t)vco_hz;
    out->vco_div          = vco_div;
    out->dec_start        = dec_start;
    out->frac_start       = frac_start;
    out->byteclk_hz       = bitclk_hz / 8u;
    out->actual_bitclk_hz = (uint32_t)(actual_vco / vco_div);
    out->div_frac_start1  = (uint8_t)(frac_start & 0xffu);
    out->div_frac_start2  = (uint8_t)((frac_start >> 8) & 0xffu);
    out->div_frac_start3  = (uint8_t)((frac_start >> 16) & 0x0fu);
    out->pll_system_muxes = DISP_PHY_PLL_MUX_ENABLE;
    return 0;
}

// Keep digital top powered and PLL_SYSTEM_MUXES set while PLL/PHY users are active (patches 0100/0185).
static inline void pipa_disp_pll_enable_bias(const pipa_disp_ops_t *ops, int phy_blk,
                                             pipa_disp_state_t *st) {
    if (st) st->pll_bias_refcnt++;
    uint32_t ctrl0 = ops->rd32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0);
    ctrl0 |= (DISP_PHY_CMN_CTRL_0_DIGTOP_PWRDN_B | DISP_PHY_CMN_CTRL_0_PLL_SHUTDOWNB);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0, ctrl0);
    ops->wr32(ops->ctx, phy_blk, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_SYSTEM_MUXES,
              DISP_PHY_PLL_MUX_ENABLE);
}

// Release PLL bias reference (patch 0184: called on lock timeout so retries never leak refs).
static inline void pipa_disp_pll_disable_bias(const pipa_disp_ops_t *ops, int phy_blk,
                                              pipa_disp_state_t *st) {
    if (st && st->pll_bias_refcnt > 0u) st->pll_bias_refcnt--;
    uint32_t ctrl0 = ops->rd32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0);
    ctrl0 &= ~(DISP_PHY_CMN_CTRL_0_DIGTOP_PWRDN_B | DISP_PHY_CMN_CTRL_0_PLL_SHUTDOWNB);
    ops->wr32(ops->ctx, phy_blk, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_SYSTEM_MUXES, 0u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0, ctrl0);
}

// Program 7nm DSI PHY PLL dividers and wait for lock; on timeout release bias on slave then master (patch 0184).
static inline int pipa_disp_program_dsi_pll_7nm(const pipa_disp_ops_t *ops, pipa_disp_state_t *st,
                                                uint32_t bitclk_hz) {
    pipa_disp_dsi_pll_cfg_t cfg;
    int rc = pipa_disp_calc_dsi_pll_7nm(bitclk_hz, &cfg);
    if (rc != 0) return rc;

    pipa_disp_pll_enable_bias(ops, DISP_BLK_DSI0_PHY, st);
    pipa_disp_pll_enable_bias(ops, DISP_BLK_DSI1_PHY, st);

    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_PLL_CNTRL, 0x00u);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_DEC_START, cfg.dec_start);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_DIV_FRAC_START1, cfg.div_frac_start1);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_DIV_FRAC_START2, cfg.div_frac_start2);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_DIV_FRAC_START3, cfg.div_frac_start3);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_SYSTEM_MUXES, cfg.pll_system_muxes);
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_PLL_CNTRL, 0x01u);

    uint32_t status = 0u;
    for (int i = 0; i < 100; ++i) {
        status = ops->rd32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_PHY_STATUS);
        if ((status & 1u) != 0u) break;
        if (ops->udelay) ops->udelay(ops->ctx, 5u);
    }
    if ((status & 1u) == 0u) {
        // Patch 0184: stop failed PLL and release slave then master bias refs.
        ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_PLL_CNTRL, 0x00u);
        pipa_disp_pll_disable_bias(ops, DISP_BLK_DSI1_PHY, st);
        pipa_disp_pll_disable_bias(ops, DISP_BLK_DSI0_PHY, st);
        return -110;  // ETIMEDOUT
    }

    // Re-enable resync FIFO on master and bonded slave after lock (patch 0184).
    ops->wr32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_RBUF_CTRL, 0x01u);
    ops->wr32(ops->ctx, DISP_BLK_DSI1_PHY, DISP_PHY_CMN_RBUF_CTRL, 0x01u);
    if (st) st->active_bitclk_hz = cfg.bitclk_hz;
    return 0;
}

// Cold-init SM8250 7nm v4.1 D-PHY (dsi_phy_7nm.c L824-1065; patches 0100/0185).
// MUST ONLY be called when handoff_active == 0 (never clobber a live UEFI continuous-splash PHY/PLL!).
static inline uint32_t pipa_disp_init_phy_7nm(const pipa_disp_ops_t *ops, int phy_blk, int is_slave) {
    uint32_t status = 0u;
    for (int i = 0; i < 100; ++i) {
        status = ops->rd32(ops->ctx, phy_blk, DISP_PHY_CMN_PHY_STATUS);
        if ((status & 1u) != 0u) break;
        if (ops->udelay) ops->udelay(ops->ctx, 5u);
    }

    // De-assert digital + PLL power-down, hold PLL core reset, disable resync FIFO (dsi_phy_7nm.c L975-983)
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0,
              DISP_PHY_CMN_CTRL_0_DIGTOP_PWRDN_B | DISP_PHY_CMN_CTRL_0_PLL_SHUTDOWNB);
    ops->wr32(ops->ctx, phy_blk, DISP_DSI_PHY_PLL_OFF + DISP_PHY_PLL_SYSTEM_MUXES,
              DISP_PHY_PLL_MUX_ENABLE);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_PLL_CNTRL, 0x00u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_RBUF_CTRL, 0x00u);

    // Physical lane swap map (0,1,2,3 + clk) and SM8250 v4.1 <1.5 GHz D-PHY LDO/strength settings
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_LANE_CFG0, 0x21u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_LANE_CFG1, 0x84u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_VREG_CTRL_0, 0x53u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_VREG_CTRL_1, 0x5cu);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_3, 0x00u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_STR_SWI_CAL, 0x00u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_HSTX_STR0, 0x88u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_PEMPH0, 0x00u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_RESCODE_TOP, 0x3du);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_RESCODE_BOT, 0x39u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_GLBL_LPTX_STR, 0x55u);

    // Power up all PHY blocks, enable all 5 lanes (4 data + 1 clk), select full-rate D-PHY
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_0, 0x7fu);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_LANE_CTRL0, 0x1fu);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CTRL_2, 0x40u);

    // Dual-DSI clock source mux: master uses internal PLL0 (0<<2), slave uses external PLL0 (1<<2)
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_CLK_CFG1, is_slave ? (1u << 2) : 0u);

    // Stock Xiaomi Pad 6 14-byte 7nm D-PHY timing table (dtbo_16.dts L10881)
    for (uint32_t t = 0; t < 14u; ++t) {
        ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_TIMING_CTRL_0 + t * 4u,
                  pipa_dsi_7nm_phy_timings[t]);
    }

    // Per-lane settings (dsi_phy_7nm.c L824-855, SM8250 v4.1 tx_dctrl_1)
    static const uint8_t tx_dctrl[5] = { 0x40u, 0x40u, 0x40u, 0x46u, 0x41u };
    for (uint32_t ln = 0; ln < 5u; ++ln) {
        uint32_t lb = DISP_DSI_PHY_LANE_OFF + ln * DISP_PHY_LN_STRIDE;
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_LPRX_CTRL, (ln == 0u) ? 0x03u : 0x00u);
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_PIN_SWAP, 0x00u);
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_CFG0, 0x00u);
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_CFG1, 0x00u);
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_CFG2, (ln == 4u) ? 0x8au : 0x0au);
        ops->wr32(ops->ctx, phy_blk, lb + DISP_PHY_LN_TX_DCTRL, tx_dctrl[ln]);
    }

    // Re-enable resync FIFO and release PLL control
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_RBUF_CTRL, 0x01u);
    ops->wr32(ops->ctx, phy_blk, DISP_PHY_CMN_PLL_CNTRL, 0x01u);
    return status;
}

// Poll DPU INTF1_FRAME_COUNT until the next VSync boundary (bounded; zero SError risk if clocks_safe).
static inline int pipa_disp_wait_vsync(const pipa_disp_ops_t *ops, const pipa_disp_state_t *st,
                                       uint32_t timeout_us) {
    if (!ops || !ops->rd32 || !st || !st->clocks_safe) return -13;
    uint32_t start_fc = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    uint32_t step_us = 100u;
    uint32_t iters = (timeout_us > 0u) ? ((timeout_us + step_us - 1u) / step_us) : 1u;
    for (uint32_t i = 0; i < iters; ++i) {
        if (ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT) != start_fc)
            return 0;
        if (ops->udelay) ops->udelay(ops->ctx, step_us);
    }
    return -110;  // ETIMEDOUT
}

// Program NT36532 refresh rate (60/90/120/144 Hz) into DPU INTF1/2 + DSI0/1 + panel DCS.
static inline int pipa_disp_apply_mode(const pipa_disp_ops_t *ops, pipa_disp_state_t *st, uint32_t hz) {
    if (!ops || !st || !st->clocks_safe) return -13;  // EACCES (clock gate closed)
    const pipa_disp_mode_t *m = pipa_disp_select_mode(hz);
    pipa_intf_timing_regs_t regs;
    pipa_disp_compute_link_regs(m, &regs);

    // Program both DPU INTF_1 (DSI0) and INTF_2 (DSI1)
    const uint32_t intf_bases[2] = { DISP_DPU_INTF1_OFF, DISP_DPU_INTF2_OFF };
    for (int i = 0; i < 2; ++i) {
        uint32_t b = intf_bases[i];
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_HSYNC_CTL, regs.hsync_ctl);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_VSYNC_PERIOD_F0, regs.vsync_period_f0);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_VSYNC_PULSE_WIDTH_F0, regs.vsync_pulse_width_f0);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_DISPLAY_HCTL, regs.display_hctl);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_DISPLAY_V_START_F0, regs.display_v_start_f0);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_DISPLAY_V_END_F0, regs.display_v_end_f0);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_POLARITY_CTL, 0u);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_PANEL_FORMAT, regs.intf_panel_format);
        ops->wr32(ops->ctx, DISP_BLK_DPU, b + DISP_INTF_FRAME_LINE_COUNT_EN, 0x3u);
    }

    // Program both DSI0 (master) and DSI1 (slave) video timing + DSC compression control
    // Note: DATABUS_WIDEN is CMD-mode only on SM8250 (dsi_host.c L981), omitted in video mode.
    const int dsi_blks[2] = { DISP_BLK_DSI0, DISP_BLK_DSI1 };
    for (int i = 0; i < 2; ++i) {
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_VID_CFG0,
                  DISP_DSI_VID_CFG0_RGB888 | DISP_DSI_VID_CFG0_SYNC_EVENTS |
                  DISP_DSI_VID_CFG0_BLLP_STOP);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_VID_CFG1, 0u);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_ACTIVE_H, regs.dsi_active_h);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_ACTIVE_V, regs.dsi_active_v);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_TOTAL, regs.dsi_total);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_ACTIVE_HSYNC, regs.dsi_active_hsync);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_ACTIVE_VSYNC_HPOS, 0u);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_ACTIVE_VSYNC_VPOS, regs.dsi_active_vsync_vpos);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_VID_COMP_MODE_CTRL, regs.dsi_vid_comp_ctrl);
    }

    // Send VESA DSC v1.1 PPS + compression enable + NT36532 refresh-rate DCS commands if wired
    if (ops->send_dcs) {
        uint8_t pps[DISP_DSC_PPS_BYTES];
        pipa_disp_pack_nt36532_pps(pps);
        int rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_PPS_TX, pps, sizeof(pps));
        if (rc != 0) return rc;
        uint8_t comp_on[2] = { 0x01u, 0x00u };
        rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_COMPRESSION_MODE, comp_on, 2u);
        if (rc != 0) return rc;

        // Cold-init panel wake sequence (Sleep Out 0x11 + Display On 0x29) when panel was not live
        if (!st->handoff_active && st->stage_done < 4u) {
            uint8_t sleep_out[1] = { 0x11u };
            rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, sleep_out, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 120000u);
            uint8_t disp_on[1] = { 0x29u };
            rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, disp_on, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 20000u);
        }

        // Stock Xiaomi M82 DFPS pen/refresh DCS sequence (dtbo_16.dts L10835-10841)
        const uint8_t cmds[4][2] = {
            { 0xffu, 0x10u },
            { 0xfbu, 0x01u },
            { 0xb3u, m->dcs_b3 },
            { 0xb2u, m->dcs_b2 },
        };
        for (int c = 0; c < 4; ++c) {
            rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_LONG_WRITE, cmds[c], 2u);
            if (rc != 0) return rc;
        }
    }

    st->active_hz         = m->refresh_hz;
    st->active_vfp        = m->vfp;
    st->dsc_enabled       = 1u;
    st->perf_preset_120hz = (m->refresh_hz == DISP_PERF_PRESET_HZ) ? 1u : 0u;
    return 0;
}

// Glitch-free DFPS refresh-rate switch during live UEFI continuous-splash handoff.
// Transitions between 60 / 90 / 120 Hz share the identical 120 Hz line clock (374.64 kHz)
// and 839.1936 MHz DSI bitclock, varying only VFP porch length (no PHY/PLL re-lock or
// video-engine reset). Transitions involving 144 Hz (1007.03232 MHz DSI bitclock) check
// pipa_disp_pll1_should_retune() (patch 0199) and reprogram the 7nm DSI PHY PLL (patches
// 0100/0184/0185) before updating VFP-dependent period/total registers and panel DCS commands.
static inline int pipa_disp_apply_dfps_handoff(const pipa_disp_ops_t *ops, pipa_disp_state_t *st,
                                               uint32_t target_hz) {
    if (!ops || !ops->wr32 || !st) return -22;
    if (!st->clocks_safe) return -13;
    if (!st->handoff_active) return pipa_disp_apply_mode(ops, st, target_hz);
    if (target_hz != 60u && target_hz != 90u && target_hz != 120u && target_hz != 144u) return -22;
    if (st->active_hz == target_hz) return 0;

    const pipa_disp_mode_t *m = pipa_disp_select_mode(target_hz);
    const pipa_disp_mode_t *cur = pipa_disp_select_mode(st->active_hz ? st->active_hz : 120u);
    const uint32_t cur_bitclk = st->active_bitclk_hz ? st->active_bitclk_hz : cur->dsi_bitclk_hz;
    if (pipa_disp_pll1_should_retune(cur_bitclk, m->dsi_bitclk_hz)) {
        if (!ops->rd32) return -22;
        int prc = pipa_disp_program_dsi_pll_7nm(ops, st, m->dsi_bitclk_hz);
        if (prc != 0) return prc;
    }

    pipa_intf_timing_regs_t regs;
    pipa_disp_compute_link_regs(m, &regs);

    // Update VFP-dependent period/total registers on both links; leave PHYs/PLLs/DSC untouched
    // for 60/90/120 Hz switches.
    const uint32_t intf_bases[2] = { DISP_DPU_INTF1_OFF, DISP_DPU_INTF2_OFF };
    for (int i = 0; i < 2; ++i) {
        ops->wr32(ops->ctx, DISP_BLK_DPU, intf_bases[i] + DISP_INTF_VSYNC_PERIOD_F0,
                  regs.vsync_period_f0);
    }
    const int dsi_blks[2] = { DISP_BLK_DSI0, DISP_BLK_DSI1 };
    for (int i = 0; i < 2; ++i) {
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_TOTAL, regs.dsi_total);
    }
    if (ops->send_dcs) {
        const uint8_t cmds[4][2] = {
            { 0xffu, 0x10u },
            { 0xfbu, 0x01u },
            { 0xb3u, m->dcs_b3 },
            { 0xb2u, m->dcs_b2 },
        };
        for (int c = 0; c < 4; ++c) {
            int rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_LONG_WRITE, cmds[c], 2u);
            if (rc != 0) return rc;
        }
    }

    st->active_hz         = m->refresh_hz;
    st->active_vfp        = m->vfp;
    st->active_bitclk_hz  = m->dsi_bitclk_hz;
    st->live_vsync_period = regs.vsync_period_f0;
    st->perf_preset_120hz = (m->refresh_hz == DISP_PERF_PRESET_HZ) ? 1u : 0u;
    return 0;
}

// True NT36532 panel DCS sleep/blank sequence (Linux patches 0004 & 0005).
// Blank: DCS 0x28 (Display Off) -> 20ms -> DCS 0x10 (Sleep In) -> 120ms.
// Unblank: DCS 0x11 (Sleep Out) -> 70ms -> DCS 0x29 (Display On) -> 10ms.
// Backlight is strictly controlled via external KTZ8866 (I2C11); NEVER sends DCS 0x51/0x53.
static inline int pipa_disp_panel_blank(const pipa_disp_ops_t *ops, pipa_disp_state_t *st,
                                        int blank) {
    if (!ops || !st) return -22;
    if (!st->clocks_safe) return -13;
    const uint8_t want = blank ? 1u : 0u;
    if (st->panel_blanked == want) return 0;

    if (ops->send_dcs) {
        if (blank) {
            uint8_t disp_off[1] = { 0x28u };
            int rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, disp_off, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 20000u);
            uint8_t sleep_in[1] = { 0x10u };
            rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, sleep_in, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 120000u);
        } else {
            uint8_t sleep_out[1] = { 0x11u };
            int rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, sleep_out, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 70000u);
            uint8_t disp_on[1] = { 0x29u };
            rc = ops->send_dcs(ops->ctx, DISP_MIPI_DSI_DCS_SHORT_WRITE, disp_on, 1u);
            if (rc != 0) return rc;
            if (ops->udelay) ops->udelay(ops->ctx, 10000u);
        }
    }
    st->panel_blanked = want;
    return 0;
}

// Apply the 120 Hz performance preset (`pipa-display-hz=120`) directly.
static inline int pipa_disp_apply_perf_preset(const pipa_disp_ops_t *ops, pipa_disp_state_t *st) {
    return pipa_disp_apply_mode(ops, st, DISP_PERF_PRESET_HZ);
}

// Zero-copy scanout present: directly programs DPU SDE 6.0 dual-pipe SSPP (VIG0 + VIG1)
// source address & stride and triggers a video-mode CTL0 flush (bits 0..1) without any CPU
// copy-blit. Matches real-hardware-verified write sequence in package/FlipProbe.cpp L35-37:
//   VIG0+0x24 SRC_YSTRIDE0, VIG0+0x14 SRC0_ADDR, VIG1+0x24, VIG1+0x14, CTL0+0x18 CTL_FLUSH=0x3.
// For native 1800x2880 full-panel buffers, SRC_SIZE/SRC_XY are left untouched (safe on Pad 6);
// for smaller even-width surfaces, each half-pipe SRC_SIZE and SRC_XY are also programmed.
// Note: SSPP_SRC0_ADDR is a 32-bit hardware register, so `fb_pa` must be < 4 GiB (either a
// low physical address or a 32-bit SMMU CB4 translated IOVA); returns -75 (-EOVERFLOW) otherwise.
static inline int pipa_disp_present_phys(const pipa_disp_ops_t *ops, pipa_disp_state_t *st,
                                         uint64_t fb_pa, uint32_t width, uint32_t height,
                                         uint32_t stride) {
    if (!ops || !ops->wr32 || !st) return -22;       // EINVAL
    if (!st->clocks_safe) return -13;                // EACCES (SError clock gate closed)
    if (fb_pa == 0ULL || (fb_pa & (DISP_SSPP_ADDR_ALIGN - 1u)) != 0ULL) return -22;
    if (fb_pa > 0xffffffffULL) return -75;           // EOVERFLOW (> 32-bit SRC0_ADDR; needs SMMU IOVA)
    if (width == 0u || width > DISP_PANEL_WIDTH || (width & 1u) != 0u) return -22;
    if (height == 0u || height > DISP_PANEL_HEIGHT) return -22;
    if (stride < width * 4u || (stride & (DISP_SSPP_ADDR_ALIGN - 1u)) != 0u ||
        stride > DISP_SSPP_MAX_STRIDE) return -22;

    if (width != DISP_PANEL_WIDTH || height != DISP_PANEL_HEIGHT) {
        uint32_t half_w = width / 2u;
        uint32_t src_size = ((height - 1u) << 16) | (half_w - 1u);
        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_SIZE, src_size);
        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_XY, 0u);
        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_SIZE, src_size);
        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_XY, half_w);
    }

    uint32_t addr32 = (uint32_t)fb_pa;
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_YSTRIDE0, stride);
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC0_ADDR, addr32);
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG1_OFF + DISP_SSPP_SRC_YSTRIDE0, stride);
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG1_OFF + DISP_SSPP_SRC0_ADDR, addr32);
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_CTL0_OFF + DISP_DPU_CTL_FLUSH, DISP_CTL_FLUSH_DUAL_VIG);

    st->scanout_fb_pa   = fb_pa;
    st->scanout_width   = width;
    st->scanout_height  = height;
    st->scanout_stride  = stride;
    st->scanout_flushes++;
    return 0;
}

static inline int pipa_disp_run_stage(uint32_t target_stage, uint32_t target_hz,
                                      const pipa_disp_ops_t *ops, pipa_disp_state_t *st) {
    if (!ops || !ops->rd32 || !ops->wr32 || !st) return -22;
    st->last_error = 0;
    if (target_stage == 0u) return 0;

    // Stage 1: Safe read-only snapshot of GCC DISP clocks, TLMM panel/TE GPIOs, and (ONLY if
    // GCC_DISP_AHB_CLK is already live!) DISPCC GDSC/AHB/MDP. Zero MDSS/DPU/DSI MMIO accesses.
    st->gcc_disp_ahb    = ops->rd32(ops->ctx, DISP_BLK_GCC, DISP_GCC_DISP_AHB_CLK);
    st->gcc_disp_hf_axi = ops->rd32(ops->ctx, DISP_BLK_GCC, DISP_GCC_DISP_HF_AXI_CLK);
    if (pipa_disp_gcc_safe_for_dispcc(st->gcc_disp_ahb)) {
        st->mdss_gdsc  = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_GDSC);
        st->dispcc_ahb = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_AHB_CBCR);
        st->dispcc_mdp = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_MDP_CBCR);
    } else {
        st->mdss_gdsc  = 0u;
        st->dispcc_ahb = DISP_CBCR_CLK_OFF;
        st->dispcc_mdp = DISP_CBCR_CLK_OFF;
    }
    st->gpio_power_mask = pipa_disp_sample_gpios(ops);
    st->te_gpio_cfg     = ops->rd32(ops->ctx, DISP_BLK_TLMM,
                                    pipa_disp_tlmm_off(DISP_GPIO_TE_VSYNC) + DISP_TLMM_GPIO_CFG);
    st->clocks_safe     = (uint8_t)pipa_disp_clocks_safe_for_mdss(
        st->gcc_disp_ahb, st->gcc_disp_hf_axi, st->mdss_gdsc, st->dispcc_ahb);
    st->stage_done = 1u;
    if (target_stage < 2u) return 0;

    // Stage 2: Phase-A vote GCC DISP clocks FIRST, verify DISPCC bus clock is live, then
    // Phase-B vote DISPCC MDSS_GDSC + core/DSI CBCRs before reading MDSS/DPU/DSI hardware IDs.
    int rc = pipa_disp_enable_cbcr(ops, DISP_BLK_GCC, DISP_GCC_DISP_AHB_CLK);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_GCC, DISP_GCC_DISP_XO_CLK);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_GCC, DISP_GCC_DISP_HF_AXI_CLK);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_GCC, DISP_GCC_DISP_SF_AXI_CLK);
    st->gcc_disp_ahb    = ops->rd32(ops->ctx, DISP_BLK_GCC, DISP_GCC_DISP_AHB_CLK);
    st->gcc_disp_hf_axi = ops->rd32(ops->ctx, DISP_BLK_GCC, DISP_GCC_DISP_HF_AXI_CLK);
    if (rc != 0 || !pipa_disp_gcc_safe_for_dispcc(st->gcc_disp_ahb)) {
        st->clocks_safe = 0u;
        st->last_error  = (rc != 0) ? rc : -13;
        return st->last_error;
    }

    rc = pipa_disp_enable_gdsc(ops);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_XO_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_NON_GDSC_AHB_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_AHB_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_MDP_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_VSYNC_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_ESC0_CBCR);
    if (rc == 0) rc = pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_ESC1_CBCR);

    st->mdss_gdsc   = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_GDSC);
    st->dispcc_ahb  = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_AHB_CBCR);
    st->dispcc_mdp  = ops->rd32(ops->ctx, DISP_BLK_DISPCC, DISP_CC_MDSS_MDP_CBCR);
    st->clocks_safe = (uint8_t)pipa_disp_clocks_safe_for_mdss(
        st->gcc_disp_ahb, st->gcc_disp_hf_axi, st->mdss_gdsc, st->dispcc_ahb);
    if (rc != 0 || !st->clocks_safe) {
        st->last_error = (rc != 0) ? rc : -13;
        return st->last_error;
    }

    // Safe to read MDSS / DPU / DSI0 / DSI1 now!
    st->mdss_hw_ver = ops->rd32(ops->ctx, DISP_BLK_MDSS, DISP_MDSS_HW_VERSION);
    st->dpu_hw_ver  = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_HW_VERSION);
    if (((st->dpu_hw_ver >> 28) & 0xfu) != DISP_DPU_SDE_6_0_MAJOR) {
        st->last_error = -19;  // ENODEV (not SDE 6.0)
        return st->last_error;
    }
    st->dsi0_ver        = ops->rd32(ops->ctx, DISP_BLK_DSI0, DISP_DSI_6G_HW_VERSION);
    if (st->dsi0_ver == 0u) st->dsi0_ver = ops->rd32(ops->ctx, DISP_BLK_DSI0, DISP_DSI_VERSION);
    st->dsi1_ver        = ops->rd32(ops->ctx, DISP_BLK_DSI1, DISP_DSI_6G_HW_VERSION);
    if (st->dsi1_ver == 0u) st->dsi1_ver = ops->rd32(ops->ctx, DISP_BLK_DSI1, DISP_DSI_VERSION);
    st->dsi0_ctrl       = ops->rd32(ops->ctx, DISP_BLK_DSI0, DISP_DSI_CTRL);
    st->dsi1_ctrl       = ops->rd32(ops->ctx, DISP_BLK_DSI1, DISP_DSI_CTRL);
    st->intf1_timing_en = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN);
    st->intf2_timing_en = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN);
    st->phy0_status     = ops->rd32(ops->ctx, DISP_BLK_DSI0_PHY, DISP_PHY_CMN_PHY_STATUS);
    st->phy1_status     = ops->rd32(ops->ctx, DISP_BLK_DSI1_PHY, DISP_PHY_CMN_PHY_STATUS);

    // Detect live UEFI continuous-splash handoff (DPU INTF timing engine + DSI controller enabled;
    // reject 0xffffffff sentinel reads so unmapped blocks never spoof handoff).
    const int intf1_on = (st->intf1_timing_en != 0xffffffffu) && ((st->intf1_timing_en & 1u) != 0u);
    const int intf2_on = (st->intf2_timing_en != 0xffffffffu) && ((st->intf2_timing_en & 1u) != 0u);
    const int dsi0_on  = (st->dsi0_ctrl != 0xffffffffu) && ((st->dsi0_ctrl & DISP_DSI_CTRL_ENABLE) != 0u);
    const int dsi1_on  = (st->dsi1_ctrl != 0xffffffffu) && ((st->dsi1_ctrl & DISP_DSI_CTRL_ENABLE) != 0u);
    st->handoff_active = ((intf1_on || intf2_on) && (dsi0_on || dsi1_on)) ? 1u : 0u;
    st->stage_done = 2u;
    if (target_stage < 3u) return 0;

    // Stage 3: Probe panel maker ID, then either preserve UEFI continuous-splash handoff
    // (ZERO disruption to live GOP/GPU scanout!) OR execute cold-init of Dual-DSI PHYs + NT36532.
    if (ops->read_maker) {
        uint8_t maker = 0u;
        if (ops->read_maker(ops->ctx, &maker) == 0) st->panel_maker = maker;
    } else {
        st->panel_maker = pipa_disp_read_panel_id_gpio(ops);
    }

    const int dsi_blks[2] = { DISP_BLK_DSI0, DISP_BLK_DSI1 };
    if (st->handoff_active) {
        // Continuous-splash handoff path: keep live 7nm PHYs, PLLs, DSI video engines, and panel
        // completely undisturbed; hold DSI PCLK/BYTE CBCRs, enable non-disruptive INTF frame/line
        // counters, and capture live DPU/DSI/VIG0 scanout state.
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_PCLK0_CBCR);
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_PCLK1_CBCR);
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_BYTE0_CBCR);
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_BYTE0_INTF_CBCR);
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_BYTE1_CBCR);
        (void)pipa_disp_enable_cbcr(ops, DISP_BLK_DISPCC, DISP_CC_MDSS_BYTE1_INTF_CBCR);

        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_LINE_COUNT_EN, 0x3u);
        ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_FRAME_LINE_COUNT_EN, 0x3u);

        st->live_hsync_ctl    = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_HSYNC_CTL);
        st->live_vsync_period = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_VSYNC_PERIOD_F0);
        uint32_t vid_comp     = ops->rd32(ops->ctx, DISP_BLK_DSI0, DISP_DSI_VID_COMP_MODE_CTRL);
        uint32_t vig0_addr    = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC0_ADDR);
        uint32_t vig0_stride  = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_VIG0_OFF + DISP_SSPP_SRC_YSTRIDE0);

        uint32_t live_hz      = pipa_disp_infer_hz_from_intf(st->live_hsync_ctl, st->live_vsync_period, target_hz);
        const pipa_disp_mode_t *lm = pipa_disp_select_mode(live_hz);
        st->active_hz         = lm->refresh_hz;
        st->active_vfp        = lm->vfp;
        st->dsc_enabled       = (vid_comp & 1u) ? 1u : 0u;
        st->perf_preset_120hz = (st->active_hz == DISP_PERF_PRESET_HZ) ? 1u : 0u;
        if (vig0_addr != 0u && vig0_addr != 0xffffffffu) {
            st->scanout_fb_pa  = (uint64_t)vig0_addr;
            st->scanout_width  = DISP_PANEL_WIDTH;
            st->scanout_height = DISP_PANEL_HEIGHT;
            st->scanout_stride = vig0_stride & 0xffffu;
        }
        st->stage_done = 3u;
        if (target_stage < 4u) return 0;

        // Stage 4 (handoff): sample live dual-INTF frame counters without toggling DSI_CTRL/TIMING_EN.
        st->intf1_timing_en   = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN);
        st->intf2_timing_en   = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN);
        st->intf1_frame_count = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
        st->intf2_frame_count = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_FRAME_COUNT);
        st->stage_done = 4u;
        return 0;
    }

    // Cold-init path (handoff_active == 0): initialize 7nm Dual-DSI PHYs, DSI0/1 controllers,
    // NT36532 DCS/PPS/mode registers, and enable video + INTF1/2 timing engines.
    st->phy0_status = pipa_disp_init_phy_7nm(ops, DISP_BLK_DSI0_PHY, 0);
    st->phy1_status = pipa_disp_init_phy_7nm(ops, DISP_BLK_DSI1_PHY, 1);

    for (int i = 0; i < 2; ++i) {
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_CLK_CTRL, DISP_DSI_CLK_CTRL_ENABLE_ALL);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_EOT_PACKET_CTRL, 0x11u);  // tx_eot_append | rx_eot_ignore
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_LANE_SWAP_CTRL, 0u);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_TRIG_CTRL, DISP_DSI_TRIG_DMA_SW);
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_CMD_DMA_CTRL,
                  DISP_DSI_CMD_DMA_BROADCAST | DISP_DSI_CMD_DMA_LOW_POWER);
    }

    rc = pipa_disp_apply_mode(ops, st, target_hz);
    if (rc != 0) {
        st->last_error = rc;
        return rc;
    }
    st->stage_done = 3u;
    if (target_stage < 4u) return 0;

    // Stage 4 (cold-init): Enable Dual-DSI video engine & DPU INTF1/INTF2 timing engine, sample counters.
    for (int i = 0; i < 2; ++i) {
        ops->wr32(ops->ctx, dsi_blks[i], DISP_DSI_CTRL,
                  DISP_DSI_CTRL_ENABLE | DISP_DSI_CTRL_VID_MODE_EN |
                  DISP_DSI_CTRL_ALL_4_LANES | DISP_DSI_CTRL_CLK_EN | DISP_DSI_CTRL_ECC_CRC);
    }
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN, 1u);
    ops->wr32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN, 1u);

    st->dsi0_ctrl         = ops->rd32(ops->ctx, DISP_BLK_DSI0, DISP_DSI_CTRL);
    st->dsi1_ctrl         = ops->rd32(ops->ctx, DISP_BLK_DSI1, DISP_DSI_CTRL);
    st->intf1_timing_en   = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_TIMING_ENGINE_EN);
    st->intf2_timing_en   = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_TIMING_ENGINE_EN);
    st->intf1_frame_count = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF1_OFF + DISP_INTF_FRAME_COUNT);
    st->intf2_frame_count = ops->rd32(ops->ctx, DISP_BLK_DPU, DISP_DPU_INTF2_OFF + DISP_INTF_FRAME_COUNT);
    st->stage_done = 4u;
    return 0;
}

// Pure-C power sequence helper for platform sleep/wake orchestrator:
// on == 0 -> DCS 0x28/0x10 (blank); on != 0 -> DCS 0x11/0x29 (unblank).
static inline int pipa_disp_set_power_seq(const pipa_disp_ops_t *ops, pipa_disp_state_t *st, int on) {
    return pipa_disp_panel_blank(ops, st, on ? 0 : 1);
}

#ifdef __cplusplus
}
#endif

#endif  // PIPA_DISPLAY_BOARD_H
