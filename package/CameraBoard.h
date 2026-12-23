// SPDX-License-Identifier: BSD-2-Clause-Patent
// Hardware constants and pure-C11 helpers for Xiaomi Pad 6 (pipa, SM8250) Cameras:
//   - Rear Wide (13 MP): OmniVision OV13B10 (`ovti,ov13b10`) on cci0_i2c0 @ 0x10, CSIPHY1 (4-lane D-PHY, 560 MHz)
//   - Front (8 MP):      SK Hynix Hi-846 / Hi-846W (`hynix,hi846`, vendor `pipa_aac_hi846w_front`) on cci1_i2c1
//                        @ 0x20/0x21, CSIPHY4 (D-PHY). Downstream DTBO (`dtbo_16.dts`) binds generic
//                        `compatible = "qcom,cam-sensor"` while vendor Chi-CDK loads `pipa_aac_hi846w_front.bin`;
//                        mainline `sm8250-xiaomi-pipa-pipamainline.dts` currently defines only the rear OV13B10 node.
//   - SM8250 CAMSS:      camcc@0x0ad00000, cci0@0x0ac4f000, cci1@0x0ac50000, csiphy0..5@0x0ac6a000..0x0ac74000,
//                        vfe0@0x0acb4000 (csid0@0x0acb5200), vfe1@0x0acc3000 (csid1@0x0acc4200),
//                        vfe_lite0@0x0acd9000 (csid2@0x0acd9200), vfe_lite1@0x0acdb200 (csid3@0x0acdb400).
//
// Verified sources (zero fabricated addresses):
//   - ref_linux/sm8250.dtsi:802-805 (camera_mem), 4401-4481 (cci0/cci1), 4483-4663 (camss), 4665-4678 (camcc),
//     5154-5264 (mclk/cci pinctrl)
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts:111-124 (camera_wide_vana GPIO 31), 372-396 (L5A/L9A),
//     494-539 (L1C/L3C/L7C), 579-633 (camcc/camss/cci0/ov13b10), 1347-1352 (mclk0_active)
//   - ref_linux/gcc-sm8250.c:1162-1199, 3608 (GCC_CAMERA_AHB/HF_AXI/SF_AXI/XO)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts:15351-15658 & uefi-pipa/Resources/DTBs/pipa.dts:6556-6678,
//     31641-32933, 39834-39858 (rear + front sensors, regulators, GPIOs, CSID/IFE bases & IRQs, CCI timings)
//   - Upstream Linux mainline: drivers/clk/qcom/camcc-sm8250.c, drivers/i2c/busses/i2c-qcom-cci.c,
//     drivers/pinctrl/qcom/pinctrl-sm8250.c, drivers/media/i2c/{ov13b10,hi846}.c,
//     drivers/media/platform/qcom/camss/{camss,camss-csiphy-3ph-1-0,camss-csid-gen2,camss-vfe-480}.c
#ifndef PIPA_CAMERA_BOARD_H
#define PIPA_CAMERA_BOARD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Base MMIO Regions & Sizes ----
#define CAM_GCC_PHYS                 0x00100000ULL
#define CAM_GCC_SIZE                 0x001F0000ULL

#define CAM_TLMM_PHYS                0x0F100000ULL
#define CAM_TLMM_WEST_OFF            0x00000000U   // 0x0F100000 (sm8250.dtsi:5134 "west")
#define CAM_TLMM_SOUTH_OFF           0x00400000U   // 0x0F500000 (sm8250.dtsi:5135 "south")
#define CAM_TLMM_NORTH_OFF           0x00800000U   // 0x0F900000 (sm8250.dtsi:5136 "north" — all 10 pipa camera GPIOs!)
#define CAM_TLMM_NORTH_PHYS          0x0F900000ULL
#define CAM_TLMM_TILE_SIZE           0x00300000ULL

#define CAM_CAMCC_PHYS               0x0AD00000ULL
#define CAM_CAMCC_SIZE               0x00010000ULL

#define CAM_CCI0_PHYS                0x0AC4F000ULL
#define CAM_CCI1_PHYS                0x0AC50000ULL
#define CAM_CCI_SIZE                 0x00001000ULL

#define CAM_CSIPHY0_PHYS             0x0AC6A000ULL
#define CAM_CSIPHY0_SIZE             0x00002000ULL
#define CAM_CSIPHY1_PHYS             0x0AC6C000ULL // Rear OV13B10 (csiphy-sd-index = 1)
#define CAM_CSIPHY1_SIZE             0x00002000ULL
#define CAM_CSIPHY2_PHYS             0x0AC6E000ULL
#define CAM_CSIPHY2_SIZE             0x00001000ULL
#define CAM_CSIPHY3_PHYS             0x0AC70000ULL
#define CAM_CSIPHY3_SIZE             0x00001000ULL
#define CAM_CSIPHY4_PHYS             0x0AC72000ULL // Front HI846 (csiphy-sd-index = 4)
#define CAM_CSIPHY4_SIZE             0x00001000ULL
#define CAM_CSIPHY5_PHYS             0x0AC74000ULL
#define CAM_CSIPHY5_SIZE             0x00001000ULL

// Titan 480 VFE / IFE + embedded CSID Gen2 (pipa.dts:32760-32932, sm8250.dtsi:4493-4496)
#define CAM_VFE0_PHYS                0x0ACB4000ULL
#define CAM_VFE0_SIZE                0x0000D000ULL
#define CAM_CSID0_PHYS               0x0ACB5200ULL // VFE0 + 0x1200
#define CAM_CSID_SIZE                0x00001000ULL

#define CAM_VFE1_PHYS                0x0ACC3000ULL
#define CAM_VFE1_SIZE                0x0000D000ULL
#define CAM_CSID1_PHYS               0x0ACC4200ULL // VFE1 + 0x1200

#define CAM_VFE_LITE0_PHYS           0x0ACD9000ULL
#define CAM_VFE_LITE_SIZE            0x00002200ULL
#define CAM_CSID2_PHYS               0x0ACD9200ULL // VFE_LITE0 + 0x0200

#define CAM_VFE_LITE1_PHYS           0x0ACDB200ULL
#define CAM_CSID3_PHYS               0x0ACDB400ULL // VFE_LITE1 + 0x0200

#define CAM_CAMNOC_PHYS              0x0AC42000ULL // pipa.dts:32785
#define CAM_CAMNOC_SIZE              0x00008000ULL

// Reserved Camera ICP firmware memory (sm8250.dtsi:802-805; not needed for direct CAMSS RDI capture)
#define CAM_ICP_MEM_PHYS             0x86200000ULL
#define CAM_ICP_MEM_SIZE             0x00500000ULL

// Apps SMMU base (for CAMSS IFE stream ID verification)
#define CAM_APPS_SMMU_PHYS           0x15000000ULL
#define CAM_APPS_SMMU_SIZE           0x000D0000ULL

// ---- GIC SPI Interrupt Numbers (sm8250.dtsi:4407, 4448, 4508-4535) ----
#define CAM_CCI0_SPI                 460U          // 0x1cc
#define CAM_CCI1_SPI                 271U          // 0x10f
#define CAM_CSIPHY0_SPI              477U
#define CAM_CSIPHY1_SPI              478U
#define CAM_CSIPHY2_SPI              479U
#define CAM_CSIPHY3_SPI              448U
#define CAM_CSIPHY4_SPI              86U
#define CAM_CSIPHY5_SPI              89U
#define CAM_CSID0_SPI                464U          // 0x1d0
#define CAM_CSID1_SPI                466U          // 0x1d2
#define CAM_CSID2_SPI                468U          // 0x1d4
#define CAM_CSID3_SPI                359U          // 0x167
#define CAM_VFE0_SPI                 465U          // 0x1d1
#define CAM_VFE1_SPI                 467U          // 0x1d3
#define CAM_VFE_LITE0_SPI            469U          // 0x1d5
#define CAM_VFE_LITE1_SPI            360U          // 0x168

// ---- Apps SMMU Stream IDs (sm8250.dtsi:4617-4624, pipa.dts:32079, 32098) ----
#define CAM_SMMU_IFE_SID_COUNT       8U
#define CAM_SMMU_SID_MASK            0x0400U
static const uint16_t cam_smmu_ife_sids[CAM_SMMU_IFE_SID_COUNT] = {
    0x0800U, 0x0801U, 0x0840U, 0x0841U,
    0x0C00U, 0x0C01U, 0x0C40U, 0x0C41U,
};

// ---- TLMM Camera Pins (ALL verified on NORTH tile in drivers/pinctrl/qcom/pinctrl-sm8250.c) ----
// Tile verification:
//   GPIO 31  (NORTH): rear AVDD LDO enable (`camera_wide_vana`, active-high, func 0 GPIO)
//   GPIO 84  (NORTH): front AVDD LDO enable (`camera_front_vana_ldo`, active-high, func 0 GPIO)
//   GPIO 93  (NORTH): rear OV13B10 XSHUTDN / reset (`CAM_RESET0`, active-low, func 0 GPIO)
//   GPIO 94  (NORTH): rear MCLK0 (`cam_mclk`, func 1)
//   GPIO 97  (NORTH): front MCLK3 (`cam_mclk`, func 1)
//   GPIO 101 (NORTH): cci0_i2c0 SDA (`cci_i2c`, func 1)
//   GPIO 102 (NORTH): cci0_i2c0 SCL (`cci_i2c`, func 1)
//   GPIO 107 (NORTH): cci1_i2c1 SDA (`cci_i2c`, func 1)
//   GPIO 108 (NORTH): cci1_i2c1 SCL (`cci_i2c`, func 1)
//   GPIO 109 (NORTH): front HI846 reset (`CAM_RESET3`, active-low, func 0 GPIO)
// RPMh VRM rails verified in pipa-mainline/linux commits ae7896ef & 7d1833f3:
//   ov13b10 dvdd = vreg_l3c_1p2 (ldoc3 @ 1.2V), dovdd = vreg_l1c_1p8 (ldoc1 @ 1.8V)
//   camss vdda-phy = vreg_l5a_0p88 (ldoa5 @ 0.88V), vdda-pll = vreg_l9a_1p2 (ldoa9 @ 1.2V)
#define CAM_CMD_DB_BASE                 0x80860000ULL
#define CAM_CMD_DB_SIZE                 0x00020000ULL
#define CAM_RPMH_RSC_DRV2_BASE          0x18220000ULL
#define CAM_RPMH_RSC_DRV2_SIZE          0x00010000ULL
#define CAM_VREG_REAR_DVDD_NAME         "ldoc3"
#define CAM_VREG_REAR_DVDD_MV           1200u
#define CAM_VREG_REAR_DOVDD_NAME        "ldoc1"
#define CAM_VREG_REAR_DOVDD_MV          1800u
#define CAM_VREG_CAMSS_PHY_NAME         "ldoa5"
#define CAM_VREG_CAMSS_PHY_MV           880u
#define CAM_VREG_CAMSS_PLL_NAME         "ldoa9"
#define CAM_VREG_CAMSS_PLL_MV           1200u

#define CAM_GPIO_REAR_VANA_EN        31U
#define CAM_GPIO_FRONT_VANA_EN       84U           // 0x54 (dtbo_16.dts:15530)
#define CAM_GPIO_REAR_RESET          93U           // 0x5d (active-low)
#define CAM_GPIO_REAR_MCLK0          94U           // 0x5e (func 1 cam_mclk)
#define CAM_GPIO_FRONT_MCLK3         97U           // 0x61 (func 1 cam_mclk)
#define CAM_GPIO_CCI0_I2C0_SDA       101U          // 0x65 (func 1 cci_i2c)
#define CAM_GPIO_CCI0_I2C0_SCL       102U          // 0x66 (func 1 cci_i2c)
#define CAM_GPIO_CCI1_I2C1_SDA       107U          // 0x6b (func 1 cci_i2c)
#define CAM_GPIO_CCI1_I2C1_SCL       108U          // 0x6c (func 1 cci_i2c)
#define CAM_GPIO_FRONT_RESET         109U          // 0x6d (active-low)

#define CAM_TLMM_FUNC_GPIO           0U
#define CAM_TLMM_FUNC_CAM_MCLK       1U
#define CAM_TLMM_FUNC_CCI_I2C        1U
#define CAM_TLMM_PULL_NONE           0U
#define CAM_TLMM_PULL_DOWN           1U
#define CAM_TLMM_PULL_UP             3U
#define CAM_TLMM_DRV_2MA             0U
#define CAM_TLMM_DRV_4MA             1U
#define CAM_TLMM_CFG_OE              (1U << 9)
#define CAM_TLMM_IO_IN_BIT           (1U << 0)
#define CAM_TLMM_IO_OUT_BIT          (1U << 1)

static inline uint32_t cam_tlmm_cfg_off(uint32_t gpio) {
    return gpio * 0x1000U;
}
static inline uint32_t cam_tlmm_io_off(uint32_t gpio) {
    return gpio * 0x1000U + 0x0004U;
}
static inline uint32_t cam_tlmm_pack_cfg(uint32_t pull, uint32_t func, uint32_t drv, int oe) {
    return (pull & 3U) | ((func & 0xFU) << 2) | ((drv & 7U) << 6) | (oe ? CAM_TLMM_CFG_OE : 0U);
}

// ---- GCC Camera Clock Offsets (ref_linux/gcc-sm8250.c:1162-1199, 3608) ----
#define GCC_CAMERA_AHB_CBCR          0x0B008U
#define GCC_CAMERA_HF_AXI_CBCR       0x0B02CU
#define GCC_CAMERA_SF_AXI_CBCR       0x0B030U
#define GCC_CAMERA_XO_CBCR           0x0B040U

// ---- CAMCC Offsets (drivers/clk/qcom/camcc-sm8250.c) ----
#define CAMCC_PLL0_OFF               0x0000U       // Lucid: 1200 MHz (EVEN 600, ODD 400)
#define CAMCC_PLL1_OFF               0x1000U       // Lucid
#define CAMCC_PLL2_OFF               0x2000U       // Zonda: 1440 MHz
#define CAMCC_PLL3_OFF               0x3000U       // Lucid: IFE0
#define CAMCC_PLL4_OFF               0x4000U       // Lucid: IFE1

// GDSCs (POLL_CFG_GDSCR: BIT(0) SW_COLLAPSE, BIT(31) PWR_ON)
#define CAMCC_IFE_0_GDSCR            0xA004U
#define CAMCC_IFE_1_GDSCR            0xB004U
#define CAMCC_TITAN_TOP_GDSCR        0xC144U
#define CAMCC_GDSCR_SW_COLLAPSE      (1U << 0)
#define CAMCC_GDSCR_PWR_ON           (1U << 31)

// Block Resets (BCR)
#define CAMCC_IFE_0_BCR              0xA000U
#define CAMCC_IFE_1_BCR              0xB000U
#define CAMCC_ICP_BCR                0xC070U

// RCG2 CMD_RCGR offsets (CFG=+0x4, M=+0x8, N=+0xc, D=+0x10)
#define CAMCC_MCLK0_RCG              0x5000U
#define CAMCC_MCLK3_RCG              0x5054U
#define CAMCC_CSI1PHYTIMER_RCG       0x6020U
#define CAMCC_CSI4PHYTIMER_RCG       0x6080U
#define CAMCC_FAST_AHB_RCG           0x703CU
#define CAMCC_SLOW_AHB_RCG           0x7058U
#define CAMCC_IFE_0_RCG              0xA010U
#define CAMCC_IFE_0_CSID_RCG         0xA040U
#define CAMCC_CPHY_RX_RCG            0xA068U
#define CAMCC_IFE_1_RCG              0xB010U
#define CAMCC_IFE_1_CSID_RCG         0xB040U
#define CAMCC_IFE_LITE_RCG           0xC000U
#define CAMCC_IFE_LITE_CSID_RCG      0xC01CU
#define CAMCC_CCI_0_RCG              0xC0BCU
#define CAMCC_CCI_1_RCG              0xC0D8U
#define CAMCC_CAMNOC_AXI_RCG         0xC0F8U

#define CAMCC_RCG_CMD_UPDATE         (1U << 0)
#define CAMCC_RCG_CMD_ROOT_EN        (1U << 1)
#define CAMCC_RCG_CMD_ROOT_OFF       (1U << 31)
#define CAMCC_RCG_CFG_OFF            0x04U
#define CAMCC_RCG_M_OFF              0x08U
#define CAMCC_RCG_N_OFF              0x0CU
#define CAMCC_RCG_D_OFF              0x10U

// Branch CBCR offsets (BIT(0) CLK_ENABLE, BIT(31) CLK_OFF)
#define CAMCC_MCLK0_CBCR             0x5018U
#define CAMCC_MCLK3_CBCR             0x506CU
#define CAMCC_CSI1PHYTIMER_CBCR      0x6038U
#define CAMCC_CSIPHY1_CBCR           0x603CU
#define CAMCC_CSI4PHYTIMER_CBCR      0x6098U
#define CAMCC_CSIPHY4_CBCR           0x609CU
#define CAMCC_IFE_0_CBCR             0xA028U
#define CAMCC_IFE_0_AREG_CBCR        0xA030U
#define CAMCC_IFE_0_CSID_CBCR        0xA058U
#define CAMCC_IFE_0_CPHY_RX_CBCR     0xA080U
#define CAMCC_IFE_0_AXI_CBCR         0xA084U
#define CAMCC_IFE_0_AHB_CBCR         0xA088U
#define CAMCC_IFE_1_CBCR             0xB028U
#define CAMCC_IFE_1_AREG_CBCR        0xB030U
#define CAMCC_IFE_1_CSID_CBCR        0xB058U
#define CAMCC_IFE_1_CPHY_RX_CBCR     0xB060U
#define CAMCC_IFE_1_AXI_CBCR         0xB064U
#define CAMCC_IFE_1_AHB_CBCR         0xB068U
#define CAMCC_IFE_LITE_CBCR          0xC018U
#define CAMCC_IFE_LITE_CSID_CBCR     0xC034U
#define CAMCC_IFE_LITE_CPHY_RX_CBCR  0xC03CU
#define CAMCC_IFE_LITE_AHB_CBCR      0xC040U
#define CAMCC_IFE_LITE_AXI_CBCR      0xC044U
#define CAMCC_CCI_0_CBCR             0xC0D4U
#define CAMCC_CCI_1_CBCR             0xC0F0U
#define CAMCC_CPAS_AHB_CBCR          0xC0F4U
#define CAMCC_CAMNOC_AXI_CBCR        0xC114U
#define CAMCC_CORE_AHB_CBCR          0xC150U

#define CAMCC_CBCR_ENABLE            (1U << 0)
#define CAMCC_CBCR_CLK_OFF           (1U << 31)

// Parent map source selectors (camcc-sm8250.c: cam_cc_parent_map_0..3)
#define CAMCC_SRC_BI_TCXO            0U
#define CAMCC_SRC_PLL0_OUT_MAIN      1U
#define CAMCC_SRC_PLL0_OUT_EVEN      2U
#define CAMCC_SRC_PLL0_OUT_ODD       3U
#define CAMCC_SRC_PLL2_OUT_MAIN      5U            // map_0
#define CAMCC_SRC_PLL2_OUT_EARLY     5U            // map_1 (MCLK)
#define CAMCC_SRC_PLL3_OUT_EVEN      6U            // map_2 (IFE_0)
#define CAMCC_SRC_PLL4_OUT_EVEN      6U            // map_3 (IFE_1)

// Pack RCG2 CFG register: hid_div2x = 2*div - 1 (e.g. div=1 -> 1, div=1.5 -> 2, div=7.5 -> 14, div=16 -> 31).
static inline uint32_t cam_rcg_cfg_val(uint32_t hid_div2x, uint32_t src_sel, uint32_t mode) {
    return (hid_div2x & 0x1FU) | ((src_sel & 0x7U) << 8) | ((mode & 0x3U) << 12);
}

// ---- CCI MMIO Registers & Opcodes (drivers/i2c/busses/i2c-qcom-cci.c:16-82) ----
#define CCI_HW_VERSION               0x0000U
#define CCI_RESET_CMD                0x0004U
#define CCI_RESET_CMD_MASK           0x0F73F3F7U
#define CCI_RESET_CMD_M0_MASK        0x000003F1U
#define CCI_RESET_CMD_M1_MASK        0x0003F001U
#define CCI_QUEUE_START              0x0008U
#define CCI_HALT_REQ                 0x0034U
#define CCI_HALT_REQ_M0_Q0Q1         (1U << 0)
#define CCI_HALT_REQ_M1_Q0Q1         (1U << 1)

#define CCI_I2C_Mm_SCL_CTL(m)        (0x0100U + 0x0100U * (m))
#define CCI_I2C_Mm_SDA_CTL_0(m)      (0x0104U + 0x0100U * (m))
#define CCI_I2C_Mm_SDA_CTL_1(m)      (0x0108U + 0x0100U * (m))
#define CCI_I2C_Mm_SDA_CTL_2(m)      (0x010CU + 0x0100U * (m))
#define CCI_I2C_Mm_MISC_CTL(m)       (0x0110U + 0x0100U * (m))
#define CCI_I2C_MISC_SCL_STRETCH_EN  (1U << 8)
#define CCI_I2C_Mm_READ_DATA(m)      (0x0118U + 0x0100U * (m))
#define CCI_I2C_Mm_READ_BUF_LEVEL(m) (0x011CU + 0x0100U * (m))

#define CCI_I2C_Mm_Qn_EXEC_WCNT(m,n) (0x0300U + 0x0200U * (m) + 0x0100U * (n))
#define CCI_I2C_Mm_Qn_CUR_WCNT(m,n)  (0x0304U + 0x0200U * (m) + 0x0100U * (n))
#define CCI_I2C_Mm_Qn_CUR_CMD(m,n)   (0x0308U + 0x0200U * (m) + 0x0100U * (n))
#define CCI_I2C_Mm_Qn_RPT_STAT(m,n)  (0x030CU + 0x0200U * (m) + 0x0100U * (n))
#define CCI_I2C_Mm_Qn_LOAD_DATA(m,n) (0x0310U + 0x0200U * (m) + 0x0100U * (n))

#define CCI_IRQ_GLOBAL_CLEAR_CMD     0x0C00U
#define CCI_IRQ_MASK_0               0x0C04U
#define CCI_IRQ_CLEAR_0              0x0C08U
#define CCI_IRQ_STATUS_0             0x0C0CU

#define CCI_IRQ_M0_RD_DONE           (1U << 0)
#define CCI_IRQ_M0_Q0_REPORT         (1U << 4)
#define CCI_IRQ_M0_Q1_REPORT         (1U << 8)
#define CCI_IRQ_M1_RD_DONE           (1U << 12)
#define CCI_IRQ_M1_Q0_REPORT         (1U << 16)
#define CCI_IRQ_M1_Q1_REPORT         (1U << 20)
#define CCI_IRQ_RST_DONE_ACK         (1U << 24)
#define CCI_IRQ_M0_HALT_ACK          (1U << 25)
#define CCI_IRQ_M1_HALT_ACK          (1U << 26)
#define CCI_IRQ_M0_Q0_NACK           (1U << 27)
#define CCI_IRQ_M0_Q1_NACK           (1U << 28)
#define CCI_IRQ_M1_Q0_NACK           (1U << 29)
#define CCI_IRQ_M1_Q1_NACK           (1U << 30)
#define CCI_IRQ_M0_ERROR             0x18000EE6U
#define CCI_IRQ_M1_ERROR             0x60EE6000U

#define CCI_OP_SET_PARAM             1U
#define CCI_OP_REPORT                8U
#define CCI_OP_WRITE                 9U
#define CCI_OP_READ                  10U
#define CCI_REPORT_IRQ_EN            (1U << 8)

#define CCI_QUEUE_WRITE              0U
#define CCI_QUEUE_READ               1U
#define CCI_V2_Q0_SIZE               64U
#define CCI_V2_Q1_SIZE               16U
#define CCI_MAX_WRITE_LEN            11U           // i2c-qcom-cci.c load[12] = 1 cmd byte + max 11 payload bytes

enum cam_cci_clk_idx {
    CAM_CCI_CLK_19_2MHZ = 0,
    CAM_CCI_CLK_37_5MHZ = 1,
};

enum cam_cci_i2c_mode {
    CAM_CCI_MODE_STANDARD  = 0,                    // 100 kHz
    CAM_CCI_MODE_FAST      = 1,                    // 400 kHz
    CAM_CCI_MODE_FAST_PLUS = 2,                    // 1000 kHz (37.5 MHz src only)
};

struct cam_cci_hw_params {
    uint16_t thigh, tlow;
    uint16_t tsu_sto, tsu_sta;
    uint16_t thd_dat, thd_sta;
    uint16_t tbuf;
    uint16_t trdhld, tsp;
};

// Exact verified timing parameters (i2c-qcom-cci.c:254-310; 37.5 MHz rows match pipa.dts:31798-31860 verbatim).
static const struct cam_cci_hw_params cam_cci_timings[2][3] = {
    /* CAM_CCI_CLK_19_2MHZ */
    {
        /* CAM_CCI_MODE_STANDARD  */ {  78, 114,  28,  28, 10,  77, 118, 6, 1 },
        /* CAM_CCI_MODE_FAST      */ {  20,  28,  21,  21, 13,  18,  32, 6, 3 },
        /* CAM_CCI_MODE_FAST_PLUS */ {   0,   0,   0,   0,  0,   0,   0, 0, 0 }, // unsupported at 19.2 MHz
    },
    /* CAM_CCI_CLK_37_5MHZ */
    {
        /* CAM_CCI_MODE_STANDARD  */ { 201, 174, 204, 231, 22, 162, 227, 6, 3 },
        /* CAM_CCI_MODE_FAST      */ {  38,  56,  40,  40, 22,  35,  62, 6, 3 },
        /* CAM_CCI_MODE_FAST_PLUS */ {  16,  22,  17,  18, 16,  15,  24, 3, 3 },
    },
};

static inline uint32_t cam_cci_pack_set_param(uint8_t addr7) {
    return CCI_OP_SET_PARAM | (((uint32_t)(addr7 & 0x7FU)) << 4);
}
static inline uint32_t cam_cci_pack_read_cmd(uint16_t len) {
    return CCI_OP_READ | (((uint32_t)len) << 4);
}
static inline uint32_t cam_cci_pack_report_cmd(void) {
    return CCI_OP_REPORT | CCI_REPORT_IRQ_EN;
}

// Pack CCI write command + data payload into 32-bit FIFO words (i2c-qcom-cci.c:502-513).
// Returns word count (1..3) or 0 on invalid length.
static inline unsigned cam_cci_pack_write_words(const uint8_t *buf, uint16_t len,
                                                uint32_t *out_words, unsigned max_words) {
    if (!buf || !out_words || len == 0U || len > CCI_MAX_WRITE_LEN) return 0U;
    uint8_t load[12] = {0};
    unsigned idx = 0U;
    load[idx++] = (uint8_t)(CCI_OP_WRITE | ((len & 0x0FU) << 4));
    for (uint16_t j = 0U; j < len; ++j) load[idx++] = buf[j];
    unsigned nwords = (idx + 3U) / 4U;
    if (nwords > max_words) return 0U;
    for (unsigned w = 0U; w < nwords; ++w) {
        unsigned base = w * 4U;
        out_words[w] = (uint32_t)load[base]
                     | ((uint32_t)load[base + 1U] << 8)
                     | ((uint32_t)load[base + 2U] << 16)
                     | ((uint32_t)load[base + 3U] << 24);
    }
    return nwords;
}

// Expected 32-bit word count in CCI_I2C_Mm_READ_BUF_LEVEL for a `len`-byte read (i2c-qcom-cci.c:457).
static inline uint32_t cam_cci_read_words_expected(uint16_t len) {
    return (uint32_t)(len / 4U) + 1U;
}

// Unpack CCI_I2C_Mm_READ_DATA FIFO words skipping the hardware's leading dummy byte (i2c-qcom-cci.c:464-478).
static inline unsigned cam_cci_unpack_read_words(const uint32_t *words, uint32_t word_cnt,
                                                 uint8_t *out_buf, uint16_t len) {
    if (!words || !out_buf || word_cnt == 0U || len == 0U) return 0U;
    unsigned index = 0U;
    int first = 1;
    for (uint32_t w = 0U; w < word_cnt && index < len; ++w) {
        uint32_t val = words[w];
        for (unsigned i = 0U; i < 4U && index < len; ++i) {
            if (first) {
                first = 0;
                continue;
            }
            out_buf[index++] = (uint8_t)((val >> (i * 8U)) & 0xFFU);
        }
    }
    return index;
}

// ---- CSIPHY 3PH v1.0 / SM8250 v1.2.1 Registers (camss-csiphy-3ph-1-0.c:45-59, 298-400, 924-1204) ----
#define CSIPHY_SM8250_CMN_OFF        0x0800U
#define CSIPHY_SM8250_STAT_OFF       0x00B0U       // CMN_STATUS(n) = 0x800 + 0xB0 + 4*n
#define CSIPHY_CMN_CTRL(n)           (CSIPHY_SM8250_CMN_OFF + 4U * (n))
#define CSIPHY_CMN_STATUS(n)         (CSIPHY_SM8250_CMN_OFF + CSIPHY_SM8250_STAT_OFF + 4U * (n))
#define CSIPHY_CMN_CTRL5_CLK_EN      (1U << 7)
#define CSIPHY_CMN_CTRL6_PWRDN_B     (1U << 0)
#define CSIPHY_CMN_CTRL6_SHOW_REV_ID (1U << 1)

enum cam_csiphy_param_type {
    CAM_CSIPHY_DEFAULT     = 0,
    CAM_CSIPHY_SETTLE_LOW  = 2,
    CAM_CSIPHY_DNP         = 4,
};

struct cam_csiphy_reg_entry {
    uint16_t offset;
    uint8_t  data;
    uint8_t  param_type;
};

// Exact SM8250 4-lane D-PHY programming table (camss-csiphy-3ph-1-0.c:299-400, 100 entries:
// data lane 0 @ 0x000/0x900, clock lane @ 0x700/0xC80, data lanes 1..3 @ 0x200/0x400/0x600).
#define CAM_CSIPHY_SM8250_REG_COUNT  100U
static const struct cam_csiphy_reg_entry cam_csiphy_sm8250_regs[CAM_CSIPHY_SM8250_REG_COUNT] = {
    // Lane 0 (0x000, 0x900)
    {0x0030, 0x00, CAM_CSIPHY_DEFAULT}, {0x0900, 0x05, CAM_CSIPHY_DEFAULT},
    {0x0908, 0x10, CAM_CSIPHY_DEFAULT}, {0x0904, 0x00, CAM_CSIPHY_DEFAULT},
    {0x0904, 0x07, CAM_CSIPHY_DEFAULT}, {0x0004, 0x0C, CAM_CSIPHY_DEFAULT},
    {0x002C, 0x01, CAM_CSIPHY_DEFAULT}, {0x0034, 0x07, CAM_CSIPHY_DEFAULT},
    {0x0010, 0x02, CAM_CSIPHY_DEFAULT}, {0x001C, 0x08, CAM_CSIPHY_DEFAULT},
    {0x003C, 0xB8, CAM_CSIPHY_DEFAULT}, {0x0008, 0x10, CAM_CSIPHY_SETTLE_LOW},
    {0x0000, 0x8D, CAM_CSIPHY_DEFAULT}, {0x000C, 0x00, CAM_CSIPHY_DNP},
    {0x0038, 0xFE, CAM_CSIPHY_DEFAULT}, {0x0014, 0x60, CAM_CSIPHY_DEFAULT},
    {0x0028, 0x00, CAM_CSIPHY_DNP},     {0x0024, 0x00, CAM_CSIPHY_DNP},
    {0x0800, 0x02, CAM_CSIPHY_DEFAULT}, {0x0884, 0x01, CAM_CSIPHY_DEFAULT},
    // Clock lane (0x700, 0xC80)
    {0x0730, 0x00, CAM_CSIPHY_DEFAULT}, {0x0C80, 0x05, CAM_CSIPHY_DEFAULT},
    {0x0C88, 0x10, CAM_CSIPHY_DEFAULT}, {0x0C84, 0x00, CAM_CSIPHY_DEFAULT},
    {0x0C84, 0x07, CAM_CSIPHY_DEFAULT}, {0x0704, 0x0C, CAM_CSIPHY_DEFAULT},
    {0x072C, 0x01, CAM_CSIPHY_DEFAULT}, {0x0734, 0x07, CAM_CSIPHY_DEFAULT},
    {0x0710, 0x02, CAM_CSIPHY_DEFAULT}, {0x071C, 0x08, CAM_CSIPHY_DEFAULT},
    {0x073C, 0xB8, CAM_CSIPHY_DEFAULT}, {0x0708, 0x10, CAM_CSIPHY_SETTLE_LOW},
    {0x0700, 0x80, CAM_CSIPHY_DEFAULT}, {0x070C, 0xA5, CAM_CSIPHY_DEFAULT},
    {0x0738, 0x1F, CAM_CSIPHY_DEFAULT}, {0x0714, 0x60, CAM_CSIPHY_DEFAULT},
    {0x0728, 0x04, CAM_CSIPHY_DEFAULT}, {0x0724, 0x00, CAM_CSIPHY_DNP},
    {0x0800, 0x02, CAM_CSIPHY_DEFAULT}, {0x0884, 0x01, CAM_CSIPHY_DEFAULT},
    // Lane 1 (0x200, 0xA00)
    {0x0230, 0x00, CAM_CSIPHY_DEFAULT}, {0x0A00, 0x05, CAM_CSIPHY_DEFAULT},
    {0x0A08, 0x10, CAM_CSIPHY_DEFAULT}, {0x0A04, 0x00, CAM_CSIPHY_DEFAULT},
    {0x0A04, 0x07, CAM_CSIPHY_DEFAULT}, {0x0204, 0x0C, CAM_CSIPHY_DEFAULT},
    {0x022C, 0x01, CAM_CSIPHY_DEFAULT}, {0x0234, 0x07, CAM_CSIPHY_DEFAULT},
    {0x0210, 0x02, CAM_CSIPHY_DEFAULT}, {0x021C, 0x08, CAM_CSIPHY_DEFAULT},
    {0x023C, 0xB8, CAM_CSIPHY_DEFAULT}, {0x0208, 0x10, CAM_CSIPHY_SETTLE_LOW},
    {0x0200, 0x8D, CAM_CSIPHY_DEFAULT}, {0x020C, 0x00, CAM_CSIPHY_DNP},
    {0x0238, 0xFE, CAM_CSIPHY_DEFAULT}, {0x0214, 0x60, CAM_CSIPHY_DEFAULT},
    {0x0228, 0x00, CAM_CSIPHY_DNP},     {0x0224, 0x00, CAM_CSIPHY_DNP},
    {0x0800, 0x02, CAM_CSIPHY_DEFAULT}, {0x0884, 0x01, CAM_CSIPHY_DEFAULT},
    // Lane 2 (0x400, 0xB00)
    {0x0430, 0x00, CAM_CSIPHY_DEFAULT}, {0x0B00, 0x05, CAM_CSIPHY_DEFAULT},
    {0x0B08, 0x10, CAM_CSIPHY_DEFAULT}, {0x0B04, 0x00, CAM_CSIPHY_DEFAULT},
    {0x0B04, 0x07, CAM_CSIPHY_DEFAULT}, {0x0404, 0x0C, CAM_CSIPHY_DEFAULT},
    {0x042C, 0x01, CAM_CSIPHY_DEFAULT}, {0x0434, 0x07, CAM_CSIPHY_DEFAULT},
    {0x0410, 0x02, CAM_CSIPHY_DEFAULT}, {0x041C, 0x08, CAM_CSIPHY_DEFAULT},
    {0x043C, 0xB8, CAM_CSIPHY_DEFAULT}, {0x0408, 0x10, CAM_CSIPHY_SETTLE_LOW},
    {0x0400, 0x8D, CAM_CSIPHY_DEFAULT}, {0x040C, 0x00, CAM_CSIPHY_DNP},
    {0x0438, 0xFE, CAM_CSIPHY_DEFAULT}, {0x0414, 0x60, CAM_CSIPHY_DEFAULT},
    {0x0428, 0x00, CAM_CSIPHY_DNP},     {0x0424, 0x00, CAM_CSIPHY_DNP},
    {0x0800, 0x02, CAM_CSIPHY_DEFAULT}, {0x0884, 0x01, CAM_CSIPHY_DEFAULT},
    // Lane 3 (0x600, 0xC00)
    {0x0630, 0x00, CAM_CSIPHY_DEFAULT}, {0x0C00, 0x05, CAM_CSIPHY_DEFAULT},
    {0x0C08, 0x10, CAM_CSIPHY_DEFAULT}, {0x0C04, 0x00, CAM_CSIPHY_DEFAULT},
    {0x0C04, 0x07, CAM_CSIPHY_DEFAULT}, {0x0604, 0x0C, CAM_CSIPHY_DEFAULT},
    {0x062C, 0x01, CAM_CSIPHY_DEFAULT}, {0x0634, 0x07, CAM_CSIPHY_DEFAULT},
    {0x0610, 0x02, CAM_CSIPHY_DEFAULT}, {0x061C, 0x08, CAM_CSIPHY_DEFAULT},
    {0x063C, 0xB8, CAM_CSIPHY_DEFAULT}, {0x0608, 0x10, CAM_CSIPHY_SETTLE_LOW},
    {0x0600, 0x8D, CAM_CSIPHY_DEFAULT}, {0x060C, 0x00, CAM_CSIPHY_DNP},
    {0x0638, 0xFE, CAM_CSIPHY_DEFAULT}, {0x0614, 0x60, CAM_CSIPHY_DEFAULT},
    {0x0628, 0x00, CAM_CSIPHY_DNP},     {0x0624, 0x00, CAM_CSIPHY_DNP},
    {0x0800, 0x02, CAM_CSIPHY_DEFAULT}, {0x0884, 0x01, CAM_CSIPHY_DEFAULT},
};

// Exact CSIPHY 3PH settle count formula (camss-csiphy-3ph-1-0.c:1003-1020) with underflow clamp.
static inline uint8_t cam_csiphy_settle_cnt_calc(uint64_t link_freq_hz, uint32_t timer_clk_hz) {
    if (link_freq_hz == 0ULL || timer_clk_hz == 0U) return 0U;
    uint64_t ui_ps = (1000000000000ULL / link_freq_hz) / 2ULL;
    uint64_t t_hs_settle_ps = 85000ULL + 6ULL * ui_ps;
    uint64_t timer_period_ps = 1000000000000ULL / (uint64_t)timer_clk_hz;
    if (timer_period_ps == 0ULL) return 0U;
    uint64_t cycles = t_hs_settle_ps / timer_period_ps;
    if (cycles <= 7ULL) return 1U;
    uint64_t settle = cycles - 6ULL;
    return (settle > 0xFFULL) ? 0xFFU : (uint8_t)settle;
}

// Compute CSIPHY_CMN_CTRL(5) lane enable mask (camss-csiphy-3ph-1-0.c:1163-1166).
static inline uint8_t cam_csiphy_ctrl5_mask(uint8_t num_data_lanes, const uint8_t *lane_pos) {
    uint8_t val = CSIPHY_CMN_CTRL5_CLK_EN;
    for (uint8_t i = 0U; i < num_data_lanes && i < 4U; ++i) {
        if (lane_pos[i] < 4U) val |= (uint8_t)(1U << (lane_pos[i] * 2U));
    }
    return val;
}

// ---- CSID Gen2 (`csid480` / `csid-lite480`) Registers (camss-csid-gen2.c:25-173) ----
#define CSID_HW_VERSION              0x0000U
#define CSID_RST_STROBES             0x0010U
#define CSID_RST_STROBES_PRESERVE    0x001EU
#define CSID_CSI2_RX_IRQ_STATUS      0x0020U
#define CSID_CSI2_RX_IRQ_MASK        0x0024U
#define CSID_CSI2_RX_IRQ_CLEAR       0x0028U
#define CSID_TOP_IRQ_STATUS          0x0070U
#define CSID_TOP_IRQ_MASK            0x0074U
#define CSID_TOP_IRQ_CLEAR           0x0078U
#define CSID_IRQ_CMD                 0x0080U
#define CSID_CSI2_RX_CFG0            0x0100U
#define CSID_CSI2_RX_CFG1            0x0104U
#define CSID_TPG_CTRL                0x0600U
#define CSID_TPG_VC_CFG0             0x0604U
#define CSID_TPG_VC_CFG1             0x0608U
#define CSID_TPG_LFSR_SEED           0x060CU

#define CSID_DECODE_FMT_PAYLOAD_ONLY 0x0FU
#define MIPI_CSI2_DT_RAW10           0x2BU

static inline uint32_t cam_csid_rdi_cfg0_off(int is_lite, uint8_t rdi) {
    return (is_lite ? 0x0200U : 0x0300U) + 0x0100U * (uint32_t)rdi;
}
static inline uint32_t cam_csid_rdi_cfg1_off(int is_lite, uint8_t rdi) {
    return cam_csid_rdi_cfg0_off(is_lite, rdi) + 0x04U;
}
static inline uint32_t cam_csid_rdi_ctrl_off(int is_lite, uint8_t rdi) {
    return cam_csid_rdi_cfg0_off(is_lite, rdi) + 0x08U;
}
static inline uint32_t cam_csid_rdi_irq_status_off(int is_lite, uint8_t rdi) {
    return (is_lite ? 0x0030U : 0x0040U) + 0x0010U * (uint32_t)rdi;
}
static inline uint32_t cam_csid_rx_cfg0_val(uint8_t lane_cnt, uint32_t lane_assign,
                                            uint8_t csiphy_id, int is_cphy) {
    uint32_t n = (lane_cnt == 0U ? 4U : lane_cnt) - 1U;
    return (n & 0x3U)
         | ((lane_assign & 0xFFFFU) << 4)
         | (((uint32_t)(csiphy_id & 0xFU)) << 20)
         | (is_cphy ? (1U << 24) : 0U);
}
static inline uint32_t cam_csid_rdi_cfg0_val(uint8_t port, uint8_t data_type, uint8_t vc, int enable) {
    uint32_t dt_id = (uint32_t)(port & 0x3U);
    return (1U << 0)                               // BYTE_CNTR_EN
         | (1U << 1)                               // FORMAT_MEASURE_EN
         | (1U << 2)                               // TIMESTAMP_EN
         | ((uint32_t)CSID_DECODE_FMT_PAYLOAD_ONLY << 12)
         | (((uint32_t)(data_type & 0x3FU)) << 16)
         | (((uint32_t)(vc & 0x1FU)) << 22)
         | (dt_id << 27)
         | (enable ? (1U << 31) : 0U);
}

// ---- VFE 480 (`vfe480` / `vfe-lite480`) Registers (camss-vfe-480.c:18-175) ----
#define VFE480_HW_VERSION            0x0000U
#define VFE480_FULL_BUS_BASE         0xAA00U
#define VFE480_LITE_BUS_BASE         0x1A00U
#define VFE480_WM_MODE_PLAIN         0U
#define VFE480_WM_MODE_MIPI_RAW      1U
#define VFE480_WM_DEFAULT_WIDTH      0xFFFFU

static inline uint32_t cam_vfe_bus_base(int is_lite) {
    return is_lite ? VFE480_LITE_BUS_BASE : VFE480_FULL_BUS_BASE;
}
static inline uint32_t cam_vfe_global_reset_off(int is_lite) {
    return is_lite ? 0x000CU : 0x001CU;
}
static inline uint32_t cam_vfe_global_reset_val(int is_lite) {
    return is_lite ? (1U << 1) : (1U << 0);
}
static inline uint32_t cam_vfe_reg_update_off(int is_lite) {
    return is_lite ? 0x0020U : 0x0034U;
}
static inline uint32_t cam_vfe_reg_update_rdi_bit(int is_lite, uint8_t rdi) {
    return is_lite ? (1U << rdi) : (1U << (1U + rdi));
}
static inline uint32_t cam_vfe_irq_cmd_off(int is_lite) {
    return is_lite ? 0x0024U : 0x0038U;
}
static inline uint32_t cam_vfe_irq_mask0_off(int is_lite) {
    return is_lite ? 0x0028U : 0x003CU;
}
static inline uint32_t cam_vfe_irq_clear0_off(int is_lite) {
    return is_lite ? 0x0034U : 0x0048U;
}
static inline uint32_t cam_vfe_irq_status0_off(int is_lite) {
    return is_lite ? 0x0040U : 0x0054U;
}
static inline uint32_t cam_vfe_irq0_reset_ack(int is_lite) {
    return is_lite ? (1U << 17) : (1U << 0);
}
static inline uint32_t cam_vfe_irq0_bus_top(int is_lite) {
    return is_lite ? (1U << 4) : (1U << 7);
}
static inline uint8_t cam_vfe_rdi_wm(int is_lite, uint8_t rdi) {
    return (uint8_t)((is_lite ? 0U : 23U) + rdi);
}
static inline uint8_t cam_vfe_rdi_comp_group(int is_lite, uint8_t rdi) {
    return (uint8_t)((is_lite ? 0U : 11U) + rdi);
}
static inline uint32_t cam_vfe_bus_irq0_rdi_rup(int is_lite, uint8_t rdi) {
    return is_lite ? (1U << rdi) : (1U << (3U + rdi));
}
static inline uint32_t cam_vfe_bus_irq0_comp_done(int is_lite, uint8_t comp_grp) {
    return is_lite ? (1U << (4U + comp_grp)) : (1U << (6U + comp_grp));
}
static inline uint32_t cam_vfe_bus_wm_off(int is_lite, uint8_t wm, uint32_t field_off) {
    return cam_vfe_bus_base(is_lite) + 0x0200U + 0x0100U * (uint32_t)wm + field_off;
}
#define VFE_WM_F_CFG                 0x00U
#define VFE_WM_F_IMAGE_ADDR          0x04U
#define VFE_WM_F_FRAME_INCR          0x08U
#define VFE_WM_F_IMAGE_CFG_0         0x0CU
#define VFE_WM_F_IMAGE_CFG_2         0x14U
#define VFE_WM_F_PACKER_CFG          0x18U
#define VFE_WM_F_IRQ_SUB_PERIOD      0x30U
#define VFE_WM_F_IRQ_SUB_PATTERN     0x34U
#define VFE_WM_F_FDROP_PERIOD        0x38U
#define VFE_WM_F_FDROP_PATTERN       0x3CU
#define VFE_WM_F_BURST_LIMIT         0x64U

// Packed MIPI RAW10 stride (10 bits/pixel = 5 bytes per 4 pixels), rounded up to 16-byte AXI alignment.
static inline uint32_t cam_vfe_raw10_stride(uint32_t width) {
    uint32_t raw = (width * 10U + 7U) / 8U;
    return (raw + 15U) & ~15U;
}

// ---- Camera Sensor Descriptors (Rear OV13B10 + Front HI846) ----
#define OV13B10_I2C_ADDR             0x10U         // sm8250-xiaomi-pipa-pipamainline.dts:608
#define OV13B10_I2C_ADDR_ALT         0x36U         // alternate SID strap
#define OV13B10_REG_MODE_SELECT      0x0100U
#define OV13B10_REG_SW_RESET         0x0103U
#define OV13B10_REG_CHIP_ID          0x300AU       // 24-bit big-endian -> 0x560D42
#define OV13B10_CHIP_ID              0x560D42U
#define OV13B10_REG_EXPOSURE         0x3500U
#define OV13B10_REG_ANALOG_GAIN      0x3508U
#define OV13B10_REG_VTS              0x380EU
#define OV13B10_MCLK_HZ              19200000U
#define OV13B10_LINK_FREQ_HZ         560000000ULL
#define OV13B10_FULL_WIDTH           4208U
#define OV13B10_FULL_HEIGHT          3120U
#define OV13B10_BIN_WIDTH            2104U
#define OV13B10_BIN_HEIGHT           1560U

#define HI846_I2C_ADDR               0x20U         // IDSEL=0 (7-bit; 0x40 8-bit)
#define HI846_I2C_ADDR_ALT           0x21U         // IDSEL=1 (7-bit; 0x42 8-bit)
#define HI846_REG_MODE_SELECT        0x0A00U
#define HI846_REG_CHIP_ID_L          0x0F16U       // 0x46
#define HI846_REG_CHIP_ID_H          0x0F17U       // 0x08
#define HI846_CHIP_ID                0x0846U
#define HI846_MCLK_HZ                19200000U     // dtbo_16.dts:15656 (0x124f800)
#define HI846_LINK_FREQ_HZ           200000000ULL  // hi846.c:1047 (FREQ_INDEX_1280)
#define HI846_FULL_WIDTH             3264U
#define HI846_FULL_HEIGHT            2448U
#define HI846_BIN_WIDTH              1632U
#define HI846_BIN_HEIGHT             1224U

enum cam_sensor_id {
    CAM_SENSOR_REAR_WIDE = 0,
    CAM_SENSOR_FRONT     = 1,
    CAM_SENSOR_COUNT     = 2,
};

struct cam_sensor_spec {
    uint8_t  id;
    const char *name;
    const char *compatible;
    uint8_t  cci_idx;                              // 0 = cci0@0x0ac4f000, 1 = cci1@0x0ac50000
    uint8_t  cci_master;                           // 0 or 1
    uint8_t  i2c_addr;
    uint8_t  i2c_addr_alt;
    uint8_t  csiphy_id;                            // 1 (rear), 4 (front)
    uint8_t  csid_id;                              // 0 (rear -> VFE0), 2 (front -> VFE_LITE0)
    uint8_t  vfe_is_lite;                          // 0 = VFE0 full, 1 = VFE_LITE0
    uint8_t  num_lanes;
    uint8_t  clk_lane;
    uint8_t  data_lanes[4];
    uint32_t lane_assign;                          // 0x3210 for 4-lane 0,1,2,3
    uint8_t  mclk_gpio;
    uint8_t  reset_gpio;
    uint8_t  vana_gpio;
    uint8_t  sda_gpio;
    uint8_t  scl_gpio;
    uint16_t roll_deg;
    uint16_t yaw_deg;
    uint32_t mclk_hz;
    uint64_t link_freq_hz;
    uint32_t full_width;
    uint32_t full_height;
    uint32_t chip_id_expected;
    const char *vdig_vrm;                          // RPMh VRM regulator name
    const char *vio_vrm;
};

static const struct cam_sensor_spec pipa_camera_sensors[CAM_SENSOR_COUNT] = {
    /* CAM_SENSOR_REAR_WIDE */
    {
        CAM_SENSOR_REAR_WIDE,                      // id
        "rear-wide-ov13b10",                       // name
        "ovti,ov13b10",                            // compatible
        0U,                                        // cci_idx (cci0@0x0ac4f000)
        0U,                                        // cci_master
        OV13B10_I2C_ADDR,                          // i2c_addr (0x10)
        OV13B10_I2C_ADDR_ALT,                      // i2c_addr_alt (0x36)
        1U,                                        // csiphy_id (CSIPHY1)
        0U,                                        // csid_id (CSID0)
        0U,                                        // vfe_is_lite (VFE0 full)
        4U,                                        // num_lanes
        7U,                                        // clk_lane
        { 0U, 1U, 2U, 3U },                        // data_lanes
        0x3210U,                                   // lane_assign
        CAM_GPIO_REAR_MCLK0,                       // mclk_gpio (94)
        CAM_GPIO_REAR_RESET,                       // reset_gpio (93)
        CAM_GPIO_REAR_VANA_EN,                     // vana_gpio (31)
        CAM_GPIO_CCI0_I2C0_SDA,                    // sda_gpio (101)
        CAM_GPIO_CCI0_I2C0_SCL,                    // scl_gpio (102)
        90U,                                       // roll_deg (dtbo_16.dts:15572)
        180U,                                      // yaw_deg (dtbo_16.dts:15574, rear facing)
        OV13B10_MCLK_HZ,                           // mclk_hz (19.2 MHz)
        OV13B10_LINK_FREQ_HZ,                      // link_freq_hz (560 MHz)
        OV13B10_FULL_WIDTH,                        // full_width (4208)
        OV13B10_FULL_HEIGHT,                       // full_height (3120)
        OV13B10_CHIP_ID,                           // chip_id_expected (0x560d42)
        "ldoc3",                                   // vdig_vrm (PM8150A L3 1.20 V)
        "ldoc1",                                   // vio_vrm (PM8150A L1 1.80 V)
    },
    /* CAM_SENSOR_FRONT */
    {
        CAM_SENSOR_FRONT,                          // id
        "front-hi846",                             // name
        "hynix,hi846",                             // compatible
        1U,                                        // cci_idx (cci1@0x0ac50000)
        1U,                                        // cci_master (cci1_i2c1)
        HI846_I2C_ADDR,                            // i2c_addr (0x20)
        HI846_I2C_ADDR_ALT,                        // i2c_addr_alt (0x21)
        4U,                                        // csiphy_id (CSIPHY4)
        2U,                                        // csid_id (CSID2 / csid-lite0)
        1U,                                        // vfe_is_lite (VFE_LITE0)
        4U,                                        // num_lanes
        7U,                                        // clk_lane
        { 0U, 1U, 2U, 3U },                        // data_lanes
        0x3210U,                                   // lane_assign
        CAM_GPIO_FRONT_MCLK3,                      // mclk_gpio (97)
        CAM_GPIO_FRONT_RESET,                      // reset_gpio (109)
        CAM_GPIO_FRONT_VANA_EN,                    // vana_gpio (84)
        CAM_GPIO_CCI1_I2C1_SDA,                    // sda_gpio (107)
        CAM_GPIO_CCI1_I2C1_SCL,                    // scl_gpio (108)
        270U,                                      // roll_deg (dtbo_16.dts:15628)
        0U,                                        // yaw_deg (dtbo_16.dts:15630, front facing)
        HI846_MCLK_HZ,                             // mclk_hz (19.2 MHz)
        HI846_LINK_FREQ_HZ,                        // link_freq_hz (200 MHz)
        HI846_FULL_WIDTH,                          // full_width (3264)
        HI846_FULL_HEIGHT,                         // full_height (2448)
        HI846_CHIP_ID,                             // chip_id_expected (0x0846)
        "ldoc2",                                   // vdig_vrm (PM8150A L2 1.20 V, dtbo_16.dts:16098)
        "ldoc1",                                   // vio_vrm (PM8150A L1 1.80 V)
    },
};

// ---- Stage 4 Frame-Ring Buffer (Zero-Copy DMA Descriptor Queue) ----
#define CAM_FRAME_RING_CAP           8U

struct cam_frame_desc {
    uint64_t phys_addr;
    uint64_t timestamp_ns;
    uint32_t size_bytes;
    uint32_t stride_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t seq;
    uint16_t sensor_id;
    uint16_t flags;
};

#define CAM_FRAME_FLAG_QUEUED        (1U << 0)
#define CAM_FRAME_FLAG_COMPLETE      (1U << 1)
#define CAM_FRAME_FLAG_ERROR         (1U << 2)

struct cam_frame_ring {
    struct cam_frame_desc slots[CAM_FRAME_RING_CAP];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t next_seq;
    uint32_t dropped;
};

static inline void cam_frame_ring_init(struct cam_frame_ring *r) {
    if (!r) return;
    r->head = 0U;
    r->tail = 0U;
    r->count = 0U;
    r->next_seq = 0U;
    r->dropped = 0U;
    for (unsigned i = 0U; i < CAM_FRAME_RING_CAP; ++i) {
        r->slots[i].phys_addr = 0ULL;
        r->slots[i].timestamp_ns = 0ULL;
        r->slots[i].size_bytes = 0U;
        r->slots[i].stride_bytes = 0U;
        r->slots[i].width = 0U;
        r->slots[i].height = 0U;
        r->slots[i].seq = 0U;
        r->slots[i].sensor_id = 0U;
        r->slots[i].flags = 0U;
    }
}

static inline int cam_frame_ring_enqueue(struct cam_frame_ring *r, const struct cam_frame_desc *in) {
    if (!r || !in || in->phys_addr == 0ULL || in->size_bytes == 0U) return -1;
    if (r->count >= CAM_FRAME_RING_CAP) {
        r->dropped++;
        return -2;
    }
    struct cam_frame_desc *dst = &r->slots[r->tail];
    *dst = *in;
    dst->seq = r->next_seq++;
    dst->flags |= CAM_FRAME_FLAG_QUEUED;
    r->tail = (r->tail + 1U) % CAM_FRAME_RING_CAP;
    r->count++;
    return 0;
}

static inline int cam_frame_ring_dequeue(struct cam_frame_ring *r, struct cam_frame_desc *out) {
    if (!r || !out || r->count == 0U) return -1;
    *out = r->slots[r->head];
    r->head = (r->head + 1U) % CAM_FRAME_RING_CAP;
    r->count--;
    return 0;
}

// ---- Ping-Pong RAW10 DMA Helper (VFE0 / VFE_LITE0 BUF_DONE Swap) ----
#define CAM_DMA_ALIGN_BYTES          16384ULL
#define CAM_DMA_PHYS_MASK_40BIT      0xFFFFFFC000ULL

struct cam_pingpong_dma {
    uint64_t phys[2];
    uint32_t size_bytes;
    uint32_t active_idx;   // buffer index currently armed in VFE_WM_F_IMAGE_ADDR
    uint32_t done_idx;     // most recently completed buffer index
    uint32_t frame_seq;    // incremented on every BUF_DONE / polled completion
    uint64_t last_ts_ns;   // timestamp of most recent completed frame
    uint32_t irq_count;
    uint32_t poll_count;
};

static inline int cam_pingpong_init(struct cam_pingpong_dma *pp, uint64_t phys0,
                                    uint64_t phys1, uint32_t size_bytes) {
    if (!pp || phys0 == 0ULL || phys1 == 0ULL || size_bytes == 0U) return -1;
    if ((phys0 & (CAM_DMA_ALIGN_BYTES - 1ULL)) != 0ULL ||
        (phys1 & (CAM_DMA_ALIGN_BYTES - 1ULL)) != 0ULL) {
        return -2;
    }
    pp->phys[0] = phys0;
    pp->phys[1] = phys1;
    pp->size_bytes = size_bytes;
    pp->active_idx = 0U;
    pp->done_idx = 1U;
    pp->frame_seq = 0U;
    pp->last_ts_ns = 0ULL;
    pp->irq_count = 0U;
    pp->poll_count = 0U;
    return 0;
}

/* Record frame completion, flip ping-pong buffers, and return new active_idx to arm. */
static inline uint32_t cam_pingpong_complete(struct cam_pingpong_dma *pp,
                                             uint64_t timestamp_ns, int from_irq) {
    if (!pp) return 0U;
    pp->done_idx = pp->active_idx & 1U;
    pp->active_idx = pp->done_idx ^ 1U;
    pp->frame_seq++;
    pp->last_ts_ns = timestamp_ns;
    if (from_irq) {
        pp->irq_count++;
    } else {
        pp->poll_count++;
    }
    return pp->active_idx;
}

#ifdef __cplusplus
}
#endif

#endif
