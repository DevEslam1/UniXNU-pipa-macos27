// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") PCIe0 + QCA6390 Wi-Fi board facts and pure helpers, matching the style of TouchBoard.h
// and GpuPowerBoard.h. Every register address, clock, reset, GDSC, GPIO, regulator, interrupt, SMMU stream ID, and QMP PHY
// sequence cites its exact source:
//   - dtsi      = /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi (Linux mainline)
//   - pipa-dts  = /run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts
//   - stock-dts = /run/media/eslam/linux/woa/pipa_firmware/dtb/vendor_boot_dts/vendor_boot_00.dts
//   - gcc       = /run/media/eslam/linux/woa/ref_linux/gcc-sm8250.c
//   - pinctrl   = Linux v6.12 drivers/pinctrl/qcom/pinctrl-sm8250.c
//   - pcie-qcom = Linux v6.12 drivers/pci/controller/dwc/pcie-qcom.c & pcie-designware.h
//   - rpmh-vreg = Linux v6.12 drivers/regulator/qcom-rpmh-regulator.c
//   - ath11k    = Linux v6.12 drivers/net/wireless/ath/ath11k/{pci.c,pci.h,mhi.c,core.c,hw.h}
//
// Nothing in this header touches hardware directly; PipaWifiPcie.cpp owns MMIO and kernel integration.
// Host-tested by package/WifiPcieTests.c.
#ifndef PIPA_WIFI_PCIE_BOARD_H
#define PIPA_WIFI_PCIE_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================================================================
// 1. SoC Base Windows (dtsi:961-963, 2140-2258, 5132-5136, 5896-5898, 6202-6215, 786-788; stock-dts:7591-7661)
// ============================================================================================================================
#define WPB_GCC_BASE                0x00100000ULL   // dtsi:961-963 gcc: clock-controller@100000 size 0x1f0000
#define WPB_GCC_SIZE                0x001f0000ULL
#define WPB_TLMM_BASE               0x0f000000ULL   // dtsi:5132-5136 & pinctrl-sm8250.c three tiles (west/south/north)
#define WPB_TLMM_TILE_WEST          0x00100000u     // 0x0f100000 size 0x300000
#define WPB_TLMM_TILE_SOUTH         0x00500000u     // 0x0f500000 size 0x300000
#define WPB_TLMM_TILE_NORTH         0x00900000u     // 0x0f900000 size 0x300000
#define WPB_TLMM_GPIO_STRIDE        0x1000u         // pinctrl-sm8250.c REG_SIZE 0x1000
#define WPB_APPS_SMMU_BASE          0x15000000ULL   // dtsi:5896-5898 apps_smmu: iommu@15000000 size 0x100000
#define WPB_APPS_SMMU_SIZE          0x00100000ULL
#define WPB_RPMH_RSC_DRV2_BASE      0x18220000ULL   // dtsi:6202-6215 apps_rsc DRV2 (GpuProbe.cpp:385)
#define WPB_RPMH_RSC_DRV2_SIZE      0x00010000ULL
#define WPB_CMD_DB_BASE             0x80860000ULL   // dtsi:786-788 cmd_db: memory@80860000 size 0x20000
#define WPB_CMD_DB_SIZE             0x00020000ULL

// SM8250 PCIe0 controller & QMP Gen3x1 PHY MMIO windows (dtsi:2140-2158, 2231-2234; stock-dts:7591-7599)
#define WPB_PCIE0_PARF_BASE         0x01c00000ULL   // reg-names = "parf", size 0x3000
#define WPB_PCIE0_PARF_SIZE         0x00003000ULL
#define WPB_PCIE0_MHI_BASE          0x01c03000ULL   // reg-names = "mhi", size 0x1000
#define WPB_PCIE0_MHI_SIZE          0x00001000ULL
#define WPB_PCIE0_PHY_BASE          0x01c06000ULL   // pcie0_phy: phy@1c06000, size 0x1000
#define WPB_PCIE0_PHY_SIZE          0x00001000ULL
#define WPB_PCIE0_DBI_BASE          0x60000000ULL   // reg-names = "dbi", size 0xf1d (4 KiB page holds DBI + ELBI)
#define WPB_PCIE0_DBI_SIZE          0x00000f1dULL
#define WPB_PCIE0_ELBI_BASE         0x60000f20ULL   // reg-names = "elbi", size 0xa8 (DBI + 0xf20)
#define WPB_PCIE0_ELBI_OFFSET       0x00000f20u
#define WPB_PCIE0_ELBI_SIZE         0x000000a8ULL
#define WPB_PCIE0_DBI_PAGE_SIZE     0x00001000ULL
#define WPB_PCIE0_ATU_BASE          0x60001000ULL   // reg-names = "atu", size 0x1000
#define WPB_PCIE0_ATU_SIZE          0x00001000ULL
#define WPB_PCIE0_CONFIG_BASE       0x60100000ULL   // reg-names = "config", size 0x100000 (1 MiB outbound CFG0/CFG1)
#define WPB_PCIE0_CONFIG_SIZE       0x00100000ULL
#define WPB_PCIE0_IO_CPU_BASE       0x60200000ULL   // ranges: I/O CPU 0x60200000 -> PCI 0x0, size 0x100000
#define WPB_PCIE0_IO_SIZE           0x00100000ULL
#define WPB_PCIE0_MEM_BASE          0x60300000ULL   // ranges: 32-bit MEM CPU/PCI 0x60300000, size 0x3d00000 (61 MiB)
#define WPB_PCIE0_MEM_SIZE          0x03d00000ULL
#define WPB_PCIE0_NUM_LANES         1u              // dtsi:2152 num-lanes = <1>
#define WPB_PCIE0_DOMAIN            0u              // dtsi:2150 linux,pci-domain = <0>

// Interrupts (dtsi:2160-2183, GIC SPI number; GIC INTID = SPI + 32)
#define WPB_GIC_SPI_BASE            32u
#define WPB_PCIE0_IRQ_GLOBAL_SPI    140u            // 0x8c, interrupt-names = "global"
#define WPB_PCIE0_IRQ_MSI0_SPI      141u            // dtsi:2160-2167 msi0..msi7 = SPI 141..148
#define WPB_PCIE0_IRQ_MSI_COUNT     8u              // 8 DWC integrated MSI lines (up to 32 vectors per group)
#define WPB_PCIE0_IRQ_INTA_SPI      149u            // 0x95..0x98 int_a..int_d = SPI 149..152
#define WPB_PCIE0_IRQ_INTB_SPI      150u
#define WPB_PCIE0_IRQ_INTC_SPI      151u
#define WPB_PCIE0_IRQ_INTD_SPI      152u
// Stock GICv3 MSI controller doorbell (stock-dts:7655-7661 qcom,pcie0_msi@17a10040, SPIs 0x300..0x31f = 768..799)
#define WPB_PCIE0_QCOM_MSI_ADDR     0x17a10040ULL
#define WPB_PCIE0_QCOM_MSI_SPI_BASE 0x300u
#define WPB_PCIE0_QCOM_MSI_VECTORS  32u

// SMMU Stream IDs (dtsi:2202-2203 iommu-map; stock-dts:7629-7630)
#define WPB_PCIE0_RC_BDF            0x0000u         // Bus 0, Dev 0, Fn 0 -> apps_smmu SID 0x1c00
#define WPB_PCIE0_EP_BDF            0x0100u         // Bus 1, Dev 0, Fn 0 (QCA6390) -> apps_smmu SID 0x1c01
#define WPB_PCIE0_SMMU_SID_BASE     0x1c00u
#define WPB_PCIE0_SMMU_SID_RC       0x1c00u
#define WPB_PCIE0_SMMU_SID_EP       0x1c01u

// ============================================================================================================================
// 2. GCC Clocks, Resets & Power Domain for SM8250 PCIe0 (gcc-sm8250.c)
// ============================================================================================================================
#define WPB_GCC_VOTE_REG            0x52008u        // gcc-sm8250.c:1619-1694 APCS clock branch vote register
#define WPB_GCC_GPLL0_VOTE_REG      0x52018u        // gcc-sm8250.c GPLL0 vote (BIT(0))
#define WPB_GCC_GPLL0_MODE_REG      0x00000u        // GPLL0 Lucid PLL MODE (LOCK_DET = BIT(31))

// Voted branch bits in GCC + 0x52008 (gcc-sm8250.c:1615-1700)
#define WPB_VOTE_PCIE0_SLV_AXI      (1u << 0)       // halt 0x6b014, hwcg bit 1
#define WPB_VOTE_PCIE0_MSTR_AXI     (1u << 1)       // halt 0x6b01c
#define WPB_VOTE_PCIE0_CFG_AHB      (1u << 2)       // halt 0x6b024, hwcg bit 1
#define WPB_VOTE_PCIE0_AUX          (1u << 3)       // halt 0x6b028, parent gcc_pcie_0_aux_clk_src (0x6b038)
#define WPB_VOTE_PCIE0_PIPE         (1u << 4)       // halt 0x6b02c, BRANCH_HALT_SKIP (PHY pipe clock)
#define WPB_VOTE_PCIE0_SLV_Q2A_AXI  (1u << 5)       // halt 0x6b010
#define WPB_VOTE_PCIE0_NON_PIPE     (WPB_VOTE_PCIE0_SLV_AXI | WPB_VOTE_PCIE0_MSTR_AXI | WPB_VOTE_PCIE0_CFG_AHB | \
                                     WPB_VOTE_PCIE0_AUX | WPB_VOTE_PCIE0_SLV_Q2A_AXI)
#define WPB_VOTE_PCIE0_ALL          (WPB_VOTE_PCIE0_NON_PIPE | WPB_VOTE_PCIE0_PIPE)

// GCC CBCR / GDSC / BCR / RCG offsets relative to WPB_GCC_BASE (gcc-sm8250.c)
#define WPB_GCC_PCIE0_BCR           0x6b000u        // gcc:3540 GCC_PCIE_0_BCR
#define WPB_GCC_PCIE0_GDSCR         0x6b004u        // gcc:3225 pcie_0_gdsc (PWRSTS_RET_ON)
#define WPB_GCC_PCIE0_SLV_Q2A_CBCR  0x6b010u        // gcc:1690 gcc_pcie_0_slv_q2a_axi_clk
#define WPB_GCC_PCIE0_SLV_AXI_CBCR  0x6b014u        // gcc:1675 gcc_pcie_0_slv_axi_clk (hwcg bit 1)
#define WPB_GCC_PCIE0_MSTR_AXI_CBCR 0x6b01cu        // gcc:1649 gcc_pcie_0_mstr_axi_clk
#define WPB_GCC_PCIE0_CFG_AHB_CBCR  0x6b024u        // gcc:1634 gcc_pcie_0_cfg_ahb_clk (hwcg bit 1)
#define WPB_GCC_PCIE0_AUX_CBCR      0x6b028u        // gcc:1616 gcc_pcie_0_aux_clk
#define WPB_GCC_PCIE0_PIPE_CBCR     0x6b02cu        // gcc:1662 gcc_pcie_0_pipe_clk
#define WPB_GCC_PCIE0_AUX_RCGR      0x6b038u        // gcc:266  gcc_pcie_0_aux_clk_src (cmd_rcgr 0x6b038, 19.2 MHz = TCXO/1)
#define WPB_GCC_PCIE0_LINK_DOWN_BCR 0x6c014u        // gcc:3541 GCC_PCIE_0_LINK_DOWN_BCR
#define WPB_GCC_PCIE0_PHY_BCR       0x6c01cu        // gcc:3543 GCC_PCIE_0_PHY_BCR
#define WPB_GCC_PCIE0_NOCSR_PHY_BCR 0x6c020u        // gcc:3542 GCC_PCIE_0_NOCSR_COM_PHY_BCR
#define WPB_GCC_PCIE_PHY_BCR        0x6f000u        // gcc:3555 GCC_PCIE_PHY_BCR
#define WPB_GCC_PCIE_PHY_AUX_CBCR   0x6f004u        // gcc:1890 gcc_pcie_phy_aux_clk (direct BIT(0))
#define WPB_GCC_PCIE_REFGEN_RCGR    0x6f014u        // gcc:314  gcc_pcie_phy_refgen_clk_src (100 MHz = GPLL0_MAIN / 6)
#define WPB_GCC_PCIE0_REFGEN_CBCR   0x6f02cu        // gcc:1562 gcc_pcie0_phy_refgen_clk (direct BIT(0))
#define WPB_GCC_PCIE_WIFI_CLKREF    0x8c004u        // gcc:1908 gcc_pcie_wifi_clkref_en (direct BIT(0))
#define WPB_GCC_DDRSS_PCIE_SF_TBU   0x8d058u        // gcc:1282 gcc_ddrss_pcie_sf_tbu_clk (direct BIT(0))
#define WPB_GCC_AGGRE_PCIE_TBU      0x9000cu        // gcc:1059 gcc_aggre_noc_pcie_tbu_clk (direct BIT(0))

#define WPB_CBCR_ENABLE             (1u << 0)
#define WPB_CBCR_HW_CTL             (1u << 1)
#define WPB_CBCR_CLK_OFF            (1u << 31)
#define WPB_BCR_BLK_ARES            (1u << 0)
#define WPB_GDSC_SW_COLLAPSE        (1u << 0)
#define WPB_GDSC_PWR_ON             (1u << 31)
#define WPB_RCG_CMD_UPDATE          (1u << 0)
#define WPB_RCG_CMD_ROOT_EN         (1u << 1)
#define WPB_RCG_CMD_ROOT_OFF        (1u << 31)
#define WPB_RCG_CFG_CLEAR           ((7u << 8) | 0x1fu)
// gcc_pcie_phy_refgen_clk_src: 100 MHz = GPLL0_OUT_MAIN (600 MHz, parent_map_0 sel=1) / 6 (hid = 2*6 - 1 = 11)
#define WPB_REFGEN_100M_SRC_SEL     1u
#define WPB_REFGEN_100M_HID         11u
// gcc_pcie_0_aux_clk_src: 19.2 MHz = BI_TCXO (sel=0) / 1 (hid = 1)
#define WPB_AUX_19P2M_SRC_SEL       0u
#define WPB_AUX_19P2M_HID           1u

// ============================================================================================================================
// 3. TLMM GPIOs & Pinmux (dtsi:2222-2223, 5826-5847; pipa-dts:185-186, 1299-1305; pinctrl-sm8250.c)
// ============================================================================================================================
// Every Wi-Fi & PCIe0 pin on SM8250 resides in the NORTH tile (+0x900000 = 0x0f900000, stride 0x1000):
//   PINGROUP(20, NORTH, qup7, ...):    wlan-enable-gpios = <&tlmm 20 GPIO_ACTIVE_HIGH> (drive 16 mA, pull-up)
//   PINGROUP(21, NORTH, qup7, ...):    bt-enable-gpios   = <&tlmm 21 GPIO_ACTIVE_HIGH> (owned by BT; read-only here)
//   PINGROUP(79, NORTH, pci_e0, ...):  reset-gpios       = <&tlmm 79 GPIO_ACTIVE_LOW>  (PERST#, func gpio, 2 mA, pull-down)
//   PINGROUP(80, NORTH, pci_e0, ...):  clkreq-pins       = "gpio80", function "pci_e0" (slot 1, 2 mA, pull-up)
//   PINGROUP(81, NORTH, phase_flag):   wake-gpios        = <&tlmm 81 GPIO_ACTIVE_LOW>  (WAKE#, func gpio, 2 mA, pull-up)
#define WPB_GPIO_WLAN_EN            20u
#define WPB_GPIO_BT_EN              21u
#define WPB_GPIO_PCIE0_PERST        79u
#define WPB_GPIO_PCIE0_CLKREQ       80u
#define WPB_GPIO_PCIE0_WAKE         81u

#define WPB_TLMM_PULL_NONE          0u
#define WPB_TLMM_PULL_DOWN          1u
#define WPB_TLMM_PULL_KEEPER        2u
#define WPB_TLMM_PULL_UP            3u
#define WPB_TLMM_FUNC_GPIO          0u
#define WPB_TLMM_FUNC_PCIE0         1u              // pinctrl-sm8250.c PINGROUP(80, NORTH, pci_e0, ...) -> slot 1
#define WPB_TLMM_DRIVE_2MA          0u              // (mA / 2) - 1
#define WPB_TLMM_DRIVE_16MA         7u              // pipa-dts:1303 drive-strength = <16>
#define WPB_TLMM_OE                 (1u << 9)
#define WPB_TLMM_IO_IN              (1u << 0)
#define WPB_TLMM_IO_OUT             (1u << 1)

static inline uint32_t wpb_tlmm_tile(unsigned gpio) {
    // All SM8250 PCIe0 & QCA6390 pins (20, 21, 79, 80, 81) live in the NORTH tile.
    (void)gpio;
    return WPB_TLMM_TILE_NORTH;
}
static inline uint32_t wpb_tlmm_ctl_off(unsigned gpio) {
    return wpb_tlmm_tile(gpio) + (uint32_t)gpio * WPB_TLMM_GPIO_STRIDE;
}
static inline uint32_t wpb_tlmm_io_off(unsigned gpio) {
    return wpb_tlmm_ctl_off(gpio) + 4u;
}
static inline uint64_t wpb_tlmm_ctl_phys(unsigned gpio) {
    return WPB_TLMM_BASE + wpb_tlmm_ctl_off(gpio);
}
static inline uint32_t wpb_pin_cfg(unsigned pull, unsigned func, unsigned drive_code, int output_enable) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | (output_enable ? WPB_TLMM_OE : 0u);
}

// ============================================================================================================================
// 4. RPMh VRM Power Rails for PCIe0 PHY & QCA6390 PMU (pipa-dts:169-229, 310-493, 1132-1152; rpmh-vreg:35-55)
// ============================================================================================================================
#define WPB_VRM_REG_VOLTAGE         0x0u            // mV in bits [12:0]
#define WPB_VRM_REG_ENABLE          0x4u            // 1 = enable, 0 = disable
#define WPB_VRM_REG_MODE            0x8u            // PMIC5: 7 = HPM/PWM, 4 = LPM
#define WPB_PMIC5_MODE_LPM          4u
#define WPB_PMIC5_MODE_HPM          7u

struct wpb_vreg_spec {
    const char *cmd_db_name;                        // 8-byte CMD-DB resource ID (PM8150 = "a", PM8150L = "c")
    const char *supply_name;
    uint32_t mv;                                    // target millivolts from pipa-dts
    uint32_t mode;                                  // PMIC5 VRM mode
};

// Required rails before enabling QMP PCIe0 PHY and deasserting WLAN_EN / PERST#:
static const struct wpb_vreg_spec wpb_wifi_vregs[] = {
    { "ldoa5",  "pcie0_phy vdda-phy (vreg_l5a_0p88)",   880u, WPB_PMIC5_MODE_HPM }, // pipa-dts:372-377, 1133
    { "ldoa9",  "pcie0_phy vdda-pll (vreg_l9a_1p2)",   1200u, WPB_PMIC5_MODE_HPM }, // pipa-dts:391-396, 1134
    { "smpa4",  "qca6390 vddio (vreg_s4a_1p8)",        1800u, WPB_PMIC5_MODE_HPM }, // pipa-dts:183, 332-340
    { "smpa5",  "qca6390 vddrfa/pcie1p9 (vreg_s5a)",   1900u, WPB_PMIC5_MODE_HPM }, // pipa-dts:178,180,182, 342-347
    { "smpa6",  "qca6390 vddaon/pmu (vreg_s6a_0p95)",   950u, WPB_PMIC5_MODE_HPM }, // pipa-dts:175,177, 349-354
    { "smpc8",  "qca6390 vddrfa/pcie1p3 (vreg_s8c)",   1350u, WPB_PMIC5_MODE_HPM }, // pipa-dts:179,181, 487-492
    { "ldoa16", "qca6390 vddasd (vreg_l16a_3p0)",      3024u, WPB_PMIC5_MODE_HPM }, // pipa-dts:176, 418-426
};
#define WPB_WIFI_VREG_COUNT         (sizeof(wpb_wifi_vregs) / sizeof(wpb_wifi_vregs[0]))

// ============================================================================================================================
// 5. SM8250 PCIe0 PARF / ELBI / DBI / iATU Registers (pcie-qcom.c & pcie-designware.h, ops_1_9_0 / init_2_7_0)
// ============================================================================================================================
// PARF registers (base 0x01c00000)
#define WPB_PARF_SYS_CTRL           0x0000u
#define WPB_PARF_PM_CTRL            0x0020u
#define WPB_PARF_PHY_CTRL           0x0040u
#define WPB_PARF_PHY_REFCLK         0x004cu
#define WPB_PARF_DBI_BASE_ADDR      0x0168u
#define WPB_PARF_SLV_ADDR_SPACE_SZ  0x016cu
#define WPB_PARF_MHI_CLK_RST_CTRL   0x0174u
#define WPB_PARF_AXI_MSTR_WR_HALT2  0x01a8u
#define WPB_PARF_Q2A_FLUSH          0x01acu
#define WPB_PARF_LTSSM              0x01b0u
#define WPB_PARF_INT_ALL_STATUS     0x0224u
#define WPB_PARF_INT_ALL_CLEAR      0x0228u
#define WPB_PARF_INT_ALL_MASK       0x022cu
#define WPB_PARF_DBI_BASE_V2        0x0350u
#define WPB_PARF_DBI_BASE_V2_HI     0x0354u
#define WPB_PARF_SLV_ADDR_SZ_V2     0x0358u
#define WPB_PARF_SLV_ADDR_SZ_V2_HI  0x035cu
#define WPB_PARF_ECAM_BASE          0x0380u
#define WPB_PARF_ECAM_BASE_HI       0x0384u
#define WPB_PARF_NO_SNOOP_OVERIDE   0x03d4u
#define WPB_PARF_ATU_BASE_ADDR      0x0634u
#define WPB_PARF_ATU_BASE_ADDR_HI   0x0638u
#define WPB_PARF_DEVICE_TYPE        0x1000u
#define WPB_PARF_BDF_TO_SID_TABLE   0x2000u         // 256 x 32-bit CRC-8 hash table (pcie-qcom.c:68,1055)
#define WPB_PARF_BDF_TO_SID_CFG     0x2c00u

// PARF bit fields (pcie-qcom.c:86-149)
#define WPB_PARF_SYS_CTRL_MAC_PHY_PD_MUX (1u << 29) // MAC_PHY_POWERDOWN_IN_P2_D_MUX_EN
#define WPB_PARF_PM_CTRL_REQ_NO_L1  (1u << 5)
#define WPB_PARF_PHY_TEST_PWR_DOWN  (1u << 0)
#define WPB_PARF_MHI_BYPASS         (1u << 4)
#define WPB_PARF_LTSSM_EN           (1u << 8)
#define WPB_PARF_INT_LINK_UP        (1u << 13)
#define WPB_PARF_DEVICE_TYPE_RC     0x4u
#define WPB_PARF_BDF_TO_SID_BYPASS  (1u << 0)
#define WPB_PARF_SLV_ADDR_SPACE_VAL 0x80000000u     // pcie-qcom.c:121,385 written to SLV_ADDR_SPACE_SIZE_V2_HI
#define WPB_PCIE_CRC8_POLY          0x07u           // pcie-qcom.c:172 QCOM_PCIE_CRC8_POLYNOMIAL (BIT(2)|BIT(1)|BIT(0))

// ELBI registers (base 0x60000f20, offset 0xf20 inside DBI page)
#define WPB_ELBI_SYS_CTRL           0x0004u
#define WPB_ELBI_SYS_CTRL_LT_EN     (1u << 0)

// DWC DBI Port Logic & Integrated MSI registers (pcie-designware.h:72-186)
#define WPB_DBI_PORT_LINK_CTRL      0x0710u
#define WPB_DBI_PORT_DEBUG0         0x0728u
#define WPB_DBI_PORT_DEBUG1         0x072cu
#define WPB_DBI_DEBUG1_LINK_UP      (1u << 4)       // PCIE_PORT_DEBUG1_LINK_UP
#define WPB_DBI_DEBUG1_IN_TRAINING  (1u << 29)      // PCIE_PORT_DEBUG1_LINK_IN_TRAINING
#define WPB_DBI_LINK_WIDTH_SPEED    0x080cu
#define WPB_DBI_AXI_MSTR_RESP_CTRL0 0x0818u
#define WPB_DBI_AXI_MSTR_RESP_CTRL1 0x081cu
#define WPB_DBI_MSI_ADDR_LO         0x0820u         // PCIE_MSI_ADDR_LO
#define WPB_DBI_MSI_ADDR_HI         0x0824u         // PCIE_MSI_ADDR_HI
#define WPB_DBI_MSI_INTR0_ENABLE    0x0828u         // PCIE_MSI_INTR0_ENABLE (vectors 0..31)
#define WPB_DBI_MSI_INTR0_MASK      0x082cu         // PCIE_MSI_INTR0_MASK
#define WPB_DBI_MSI_INTR0_STATUS    0x0830u         // PCIE_MSI_INTR0_STATUS (W1C)
#define WPB_DBI_MISC_CONTROL_1      0x08bcu         // BIT(0) = DBI_RO_WR_EN
#define WPB_DBI_RO_WR_EN            (1u << 0)

// DWC Unrolled Outbound iATU registers (base 0x60001000, stride 0x200 per region; pcie-designware.h:159-242)
#define WPB_ATU_OB_BASE(idx)        ((uint32_t)(idx) * 0x200u)
#define WPB_ATU_UNR_CTRL1           0x00u
#define WPB_ATU_UNR_CTRL2           0x04u
#define WPB_ATU_UNR_LOWER_BASE      0x08u
#define WPB_ATU_UNR_UPPER_BASE      0x0cu
#define WPB_ATU_UNR_LOWER_LIMIT     0x10u
#define WPB_ATU_UNR_LOWER_TARGET    0x14u
#define WPB_ATU_UNR_UPPER_TARGET    0x18u
#define WPB_ATU_UNR_UPPER_LIMIT     0x20u
#define WPB_ATU_TYPE_MEM            0x0u
#define WPB_ATU_TYPE_IO             0x2u
#define WPB_ATU_TYPE_CFG0           0x4u
#define WPB_ATU_TYPE_CFG1           0x5u
#define WPB_ATU_ENABLE              (1u << 31)

// Standard PCI configuration space offsets
#define WPB_PCI_VENDOR_ID           0x00u
#define WPB_PCI_COMMAND             0x04u
#define WPB_PCI_CLASS_REV           0x08u
#define WPB_PCI_BAR0                0x10u
#define WPB_PCI_PRIMARY_BUS         0x18u           // Root Port Type 1 header: [7:0] pri, [15:8] sec, [23:16] sub
#define WPB_PCI_MEM_BASE_LIMIT      0x20u           // Root Port memory window [15:0] base>>16, [31:16] limit>>16
#define WPB_PCI_SUBSYS_VENDOR_ID    0x2cu
#define WPB_PCI_CAP_PTR             0x34u
#define WPB_PCI_CMD_MEMORY          (1u << 1)
#define WPB_PCI_CMD_MASTER          (1u << 2)
#define WPB_PCI_CMD_INTX_DISABLE    (1u << 10)
#define WPB_PCI_CAP_ID_MSI          0x05u
#define WPB_PCI_CAP_ID_EXP          0x10u

// ============================================================================================================================
// 6. SM8250 QMP Gen3x1 PCIe0 PHY Sequence (stock-dts:7639-7643 qcom,pcie@1c00000)
// ============================================================================================================================
#define WPB_QMP_PHY_STATUS_OFF      0x814u          // qcom,phy-status-offset = <0x814>
#define WPB_QMP_PHY_STATUS_BIT      (1u << 6)       // qcom,phy-status-bit = <0x6> (0 = ready, 1 = busy)
#define WPB_QMP_PHY_POWER_DOWN_OFF  0x840u          // qcom,phy-power-down-offset = <0x840>
#define WPB_QMP_PHY_SW_RESET_OFF    0x800u          // PCS SW_RESET
#define WPB_QMP_PHY_START_CTRL_OFF  0x844u          // PCS START_CONTROL

struct wpb_phy_reg_write {
    uint16_t offset;
    uint8_t value;
    uint8_t delay_us;
};

// Verbatim 99-entry init table from stock MIUI pipa vendor_boot_00.dts:7643 (qcom,pcie-phy-ver = <0x44e>).
static const struct wpb_phy_reg_write wpb_sm8250_qmp_pcie0_seq[] = {
    { 0x840, 0x03, 0 }, { 0x094, 0x08, 0 }, { 0x154, 0x34, 0 }, { 0x16c, 0x08, 0 },
    { 0x058, 0x0f, 0 }, { 0x0a4, 0x42, 0 }, { 0x110, 0x24, 0 }, { 0x11c, 0x03, 0 },
    { 0x118, 0xb4, 0 }, { 0x10c, 0x02, 0 }, { 0x1bc, 0x11, 0 }, { 0x0bc, 0x82, 0 },
    { 0x0d4, 0x03, 0 }, { 0x0d0, 0x55, 0 }, { 0x0cc, 0x55, 0 }, { 0x0b0, 0x1a, 0 },
    { 0x0ac, 0x0a, 0 }, { 0x0c4, 0x68, 0 }, { 0x0e0, 0x02, 0 }, { 0x0dc, 0xaa, 0 },
    { 0x0d8, 0xab, 0 }, { 0x0b8, 0x34, 0 }, { 0x0b4, 0x14, 0 }, { 0x158, 0x01, 0 },
    { 0x074, 0x06, 0 }, { 0x07c, 0x16, 0 }, { 0x084, 0x36, 0 }, { 0x078, 0x06, 0 },
    { 0x080, 0x16, 0 }, { 0x088, 0x36, 0 }, { 0x1b0, 0x1e, 0 }, { 0x1ac, 0xca, 0 },
    { 0x1b8, 0x18, 0 }, { 0x1b4, 0xa2, 0 }, { 0x050, 0x07, 0 }, { 0x010, 0x01, 0 },
    { 0x01c, 0x31, 0 }, { 0x020, 0x01, 0 }, { 0x024, 0xde, 0 }, { 0x028, 0x07, 0 },
    { 0x030, 0x4c, 0 }, { 0x034, 0x06, 0 }, { 0x29c, 0x12, 0 }, { 0x284, 0x35, 0 },
    { 0x23c, 0x11, 0 }, { 0x51c, 0x03, 0 }, { 0x518, 0x1c, 0 }, { 0x524, 0x1e, 0 },
    { 0x4e8, 0x00, 0 }, { 0x4ec, 0x0e, 0 }, { 0x4f0, 0x4a, 0 }, { 0x4f4, 0x0f, 0 },
    { 0x5b4, 0x04, 0 }, { 0x434, 0x7f, 0 }, { 0x444, 0x70, 0 }, { 0x510, 0x17, 0 },
    { 0x4d4, 0x04, 0 }, { 0x4d8, 0x07, 0 }, { 0x598, 0xd4, 0 }, { 0x59c, 0x54, 0 },
    { 0x5a0, 0xdb, 0 }, { 0x5a4, 0x3b, 0 }, { 0x5a8, 0x31, 0 }, { 0x584, 0x24, 0 },
    { 0x588, 0xe4, 0 }, { 0x58c, 0xec, 0 }, { 0x590, 0x3b, 0 }, { 0x594, 0x36, 0 },
    { 0x570, 0x3f, 0 }, { 0x574, 0x3f, 0 }, { 0x578, 0xff, 0 }, { 0x57c, 0x7f, 0 },
    { 0x580, 0x14, 0 }, { 0x4fc, 0x00, 0 }, { 0x4f8, 0xc0, 0 }, { 0x460, 0x30, 0 },
    { 0x464, 0x00, 0 }, { 0x5bc, 0x0c, 0 }, { 0x4dc, 0x1b, 0 }, { 0x408, 0x0c, 0 },
    { 0x414, 0x03, 0 }, { 0x5b8, 0x30, 0 }, { 0x9a4, 0x01, 0 }, { 0xc90, 0x00, 0 },
    { 0xc40, 0x01, 0 }, { 0xc48, 0x01, 0 }, { 0xc50, 0x00, 0 }, { 0xcb4, 0x33, 0 },
    { 0xcbc, 0x00, 0 }, { 0xce0, 0x58, 0 }, { 0xca4, 0x0f, 0 }, { 0x048, 0x90, 0 },
    { 0xc1c, 0xc1, 0 }, { 0x988, 0x77, 0 }, { 0x998, 0x0b, 0 }, { 0x8dc, 0x0d, 0 },
    { 0x9ec, 0x12, 0 }, { 0x800, 0x00, 0 }, { 0x844, 0x03, 0 },
};
#define WPB_QMP_PCIE0_SEQ_LEN       (sizeof(wpb_sm8250_qmp_pcie0_seq) / sizeof(wpb_sm8250_qmp_pcie0_seq[0]))

// ============================================================================================================================
// 7. QCA6390 Endpoint & ath11k_pci Constants (pipa-dts:1139-1152; ath11k/{pci.c,pci.h,mhi.c,core.c,hw.h})
// ============================================================================================================================
#define WPB_QCA_VENDOR_ID           0x17cbu         // Qualcomm Technologies, Inc.
#define WPB_QCA6390_DEVICE_ID       0x1101u         // ath11k/pci.c:28 QCA6390_DEVICE_ID, pipa-dts:1140 "pci17cb,1101"
#define WPB_QCA6390_BAR0_DEFAULT    0x00200000ULL   // 2 MiB BAR0 register aperture (ath11k_pci)
#define WPB_QCA6390_WIN_START       0x00080000u     // ath11k/pci.c:60 ATH11K_PCI_WINDOW_START (512 KiB)
#define WPB_QCA6390_WIN_RANGE_MASK  0x0007ffffu     // ath11k/pci.c:62 ATH11K_PCI_WINDOW_RANGE_MASK
#define WPB_QCA6390_WIN_REG_ADDR    0x0000310cu     // PCIE_REMAP_1M / QCA6390 window register
#define WPB_QCA6390_SOC_WAKE_REG    0x00003004u     // ath11k/pci.h:25 PCIE_SOC_WAKE_PCIE_LOCAL_REG
#define WPB_QCA6390_SOC_RESET_REG   0x00003008u     // ath11k/pci.h:13 PCIE_SOC_GLOBAL_RESET
#define WPB_QCA6390_SCRATCH_0_REG   0x00004040u     // ath11k/pci.h:22 PCIE_SCRATCH_0_SOC_PCIE_REG
#define WPB_QCA6390_RDDM_SIZE       0x00420000u     // ath11k/mhi.c:21, stock-dts:5176 wlan-ramdump-dynamic
#define WPB_QCA6390_FW_DIR          "ath11k/QCA6390/hw2.0"
#define WPB_QCA6390_FW_AMSS         "amss.bin"
#define WPB_QCA6390_FW_M3           "m3.bin"
#define WPB_QCA6390_FW_BOARD2       "board-2.bin"
#define WPB_QCA6390_FW_BOARD        "board.bin"
#define WPB_QCA6390_BOARD_MAGIC     "QCA-ATH11K-BOARD"
#define WPB_WIFI_DMA_WINDOW_BYTES   (64ULL * 1024ULL * 1024ULL) // 64 MiB contiguous DMA pool for MHI/QMI/CE/DP rings

// ============================================================================================================================
// 8. Pure Host-Testable Hardware Helpers (Clocks, CRC-8 BDF->SID, iATU, PCI Cap Walk, QMP PHY, Staged State Machine)
// ============================================================================================================================

static inline int wpb_clock_on(uint32_t cbcr) {
    return (cbcr & WPB_CBCR_CLK_OFF) == 0;
}

static inline int wpb_gdsc_on(uint32_t gdscr) {
    return (gdscr & WPB_GDSC_PWR_ON) != 0;
}

static inline uint64_t wpb_rcg_src_hz(unsigned sel) {
    // gcc_parent_map_0 (gcc-sm8250.c): 0 = BI_TCXO (19.2 MHz), 1 = GPLL0_OUT_MAIN (600 MHz), 6 = GPLL0_OUT_EVEN (300 MHz).
    return sel == 0u ? 19200000ULL : sel == 1u ? 600000000ULL : sel == 6u ? 300000000ULL : 0ULL;
}

static inline uint64_t wpb_rcg_rate_hz(uint32_t cfg) {
    unsigned sel = (cfg >> 8) & 7u;
    unsigned hid = cfg & 0x1fu;
    uint64_t prate = wpb_rcg_src_hz(sel);
    if (!prate) return 0ULL;
    if (hid) {
        prate *= 2ULL;
        prate /= (uint64_t)(hid + 1u);
    }
    return prate;
}

// CRC-8 MSB-first with polynomial 0x07 (Linux lib/crc8.c + pcie-qcom.c:172,1080,1094).
// Input is a 16-bit PCI BDF encoded big-endian: { bdf >> 8, bdf & 0xff }.
static inline uint8_t wpb_crc8_bdf(uint16_t bdf) {
    uint8_t bytes[2];
    bytes[0] = (uint8_t)(bdf >> 8);
    bytes[1] = (uint8_t)(bdf & 0xffu);
    uint8_t crc = 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8u; ++bit) {
            if (crc & 0x80u) crc = (uint8_t)((crc << 1) ^ WPB_PCIE_CRC8_POLY);
            else crc = (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// Entry encoding in PARF_BDF_TO_SID_TABLE_N (pcie-qcom.c:1113): BDF [31:16] | SID_OFFSET [15:8] | NEXT [7:0]
static inline uint32_t wpb_bdf_to_sid_entry(uint16_t bdf, uint16_t sid, uint16_t sid_base, uint8_t next_hash) {
    uint32_t sid_off = (uint32_t)(sid - sid_base) & 0xffu;
    return ((uint32_t)bdf << 16) | (sid_off << 8) | (uint32_t)next_hash;
}

// MMIO callback interface for pure, host-testable PCIe0 bring-up routines (mirrors gpb_io in GpuPowerBoard.h).
enum wpb_window {
    WPB_WIN_GCC = 0,
    WPB_WIN_TLMM = 1,
    WPB_WIN_PARF = 2,
    WPB_WIN_PHY = 3,
    WPB_WIN_DBI = 4,
    WPB_WIN_ATU = 5,
    WPB_WIN_CFG = 6,
    WPB_WIN_SMMU = 7,
    WPB_WIN_COUNT = 8
};

struct wpb_io {
    void *ctx;
    uint32_t (*rd32)(void *ctx, unsigned win, uint32_t off);
    void (*wr32)(void *ctx, unsigned win, uint32_t off, uint32_t val);
    void (*delay_us)(void *ctx, unsigned us);       // may be NULL in host unit tests
};

// Program PARF_BDF_TO_SID_TABLE_N for an array of {bdf, sid} pairs (pcie-qcom.c:1046-1115).
struct wpb_bdf_sid_map {
    uint16_t bdf;
    uint16_t sid;
};

static inline int wpb_program_bdf_to_sid(const struct wpb_io *io, uint16_t sid_base,
                                         const struct wpb_bdf_sid_map *entries, unsigned count) {
    if (!io || !entries || !count) return -1;
    uint32_t cfg = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_CFG);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_CFG, cfg & ~WPB_PARF_BDF_TO_SID_BYPASS);
    for (unsigned i = 0; i < 256u; ++i) {
        io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_TABLE + i * 4u, 0u);
    }
    for (unsigned i = 0; i < count; ++i) {
        if (entries[i].sid < sid_base) return -2;
        uint8_t hash = wpb_crc8_bdf(entries[i].bdf);
        uint32_t val = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_TABLE + (uint32_t)hash * 4u);
        unsigned guard = 0;
        while (val) {
            if (++guard >= 256u) return -3;
            uint8_t cur = hash++;
            if (!(val & 0xffu)) {
                io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_TABLE + (uint32_t)cur * 4u, val | (uint32_t)hash);
            }
            val = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_TABLE + (uint32_t)hash * 4u);
        }
        io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_BDF_TO_SID_TABLE + (uint32_t)hash * 4u,
                 wpb_bdf_to_sid_entry(entries[i].bdf, entries[i].sid, sid_base, 0u));
    }
    return 0;
}

// Program an unrolled DWC outbound iATU viewport (pcie-designware.c dw_pcie_prog_outbound_atu).
static inline int wpb_atu_program_ob(const struct wpb_io *io, unsigned index, uint32_t type,
                                     uint64_t cpu_addr, uint64_t pci_addr, uint64_t size) {
    if (!io || !size) return -1;
    uint64_t limit = cpu_addr + size - 1ULL;
    uint32_t base = WPB_ATU_OB_BASE(index);
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_LOWER_BASE, (uint32_t)(cpu_addr & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_UPPER_BASE, (uint32_t)(cpu_addr >> 32));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_LOWER_LIMIT, (uint32_t)(limit & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_UPPER_LIMIT, (uint32_t)(limit >> 32));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_LOWER_TARGET, (uint32_t)(pci_addr & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_UPPER_TARGET, (uint32_t)(pci_addr >> 32));
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_CTRL1, type);
    io->wr32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_CTRL2, WPB_ATU_ENABLE);
    for (unsigned retry = 0; retry < 50u; ++retry) {
        if (io->rd32(io->ctx, WPB_WIN_ATU, base + WPB_ATU_UNR_CTRL2) & WPB_ATU_ENABLE) return 0;
        if (io->delay_us) io->delay_us(io->ctx, 10u);
    }
    return -2;
}

// Compute DWC CFG0 target address for (bus, dev, fn) (pcie-designware.h:180-182).
static inline uint64_t wpb_atu_cfg_target(uint8_t bus, uint8_t dev, uint8_t fn) {
    return ((uint64_t)bus << 24) | ((uint64_t)(dev & 0x1fu) << 19) | ((uint64_t)(fn & 7u) << 16);
}

// Run the verbatim SM8250 QMP Gen3x1 PCIe0 PHY init sequence and wait for PHYSTATUS bit 6 to clear.
// Returns 0 on ready, -1 on timeout.
static inline int wpb_qmp_phy_init(const struct wpb_io *io, unsigned max_polls, unsigned *polls_out) {
    if (!io) return -1;
    for (unsigned i = 0; i < WPB_QMP_PCIE0_SEQ_LEN; ++i) {
        io->wr32(io->ctx, WPB_WIN_PHY, wpb_sm8250_qmp_pcie0_seq[i].offset, wpb_sm8250_qmp_pcie0_seq[i].value);
        if (wpb_sm8250_qmp_pcie0_seq[i].delay_us && io->delay_us) {
            io->delay_us(io->ctx, wpb_sm8250_qmp_pcie0_seq[i].delay_us);
        }
    }
    // Wait >= 1 ms after START_CONTROL (0x844 = 3) before polling PCS_STATUS1 (qmp_pcie_power_on / PcieInitDxe).
    if (io->delay_us) io->delay_us(io->ctx, 1000u);
    for (unsigned p = 0; p < max_polls; ++p) {
        uint32_t st = io->rd32(io->ctx, WPB_WIN_PHY, WPB_QMP_PHY_STATUS_OFF);
        if ((st & WPB_QMP_PHY_STATUS_BIT) == 0u) {
            if (polls_out) *polls_out = p + 1u;
            return 0;
        }
        if (io->delay_us) io->delay_us(io->ctx, 200u);
    }
    if (polls_out) *polls_out = max_polls;
    return -1;
}

// Walk PCI standard capability list in WPB_WIN_CFG (returns capability offset, or 0 if not found).
static inline uint16_t wpb_pci_find_cap(const struct wpb_io *io, uint8_t target_id) {
    if (!io) return 0u;
    uint32_t ptr = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_CAP_PTR) & 0xfcu;
    for (unsigned guard = 0; ptr >= 0x40u && ptr < 0x100u && guard < 48u; ++guard) {
        uint32_t hdr = io->rd32(io->ctx, WPB_WIN_CFG, ptr);
        if ((hdr & 0xffu) == target_id) return (uint16_t)ptr;
        ptr = (hdr >> 8) & 0xfcu;
    }
    return 0u;
}

// Decode a BAR size from the readback value after writing 0xffffffff to BAR0 (handles 32-bit and 64-bit MEM BARs).
static inline uint64_t wpb_pci_bar_size_from_mask(uint32_t mask_lo, uint32_t mask_hi, int is_64bit) {
    uint64_t mask = (uint64_t)(mask_lo & ~0xfu);
    if (is_64bit) {
        mask |= ((uint64_t)mask_hi << 32);
        if (!mask) return 0ULL;
        return (~mask) + 1ULL;
    }
    uint32_t m32 = (uint32_t)mask;
    if (!m32) return 0ULL;
    return (uint64_t)((~m32) + 1u);
}

// QCA6390 BAR0 windowed register translation (ath11k/pci.c:55-128).
// Returns the BAR0 offset and writes the required window-register value (shifted >> 19) to *win_val_out if windowed.
static inline uint32_t wpb_qca6390_reg_offset(uint32_t reg, uint32_t *win_val_out, int *needs_window_out) {
    if (reg < WPB_QCA6390_WIN_START) {
        if (needs_window_out) *needs_window_out = 0;
        if (win_val_out) *win_val_out = 0u;
        return reg;
    }
    if (needs_window_out) *needs_window_out = 1;
    if (win_val_out) *win_val_out = (reg >> 19) & 0x3fu;
    return WPB_QCA6390_WIN_START + (reg & WPB_QCA6390_WIN_RANGE_MASK);
}

// ============================================================================================================================
// 9. Staged Probe Snapshot & Result Structures (pipa-wifi=<stage> 1..5)
// ============================================================================================================================
enum wpb_stage_id {
    WPB_STAGE_OFF = 0,
    WPB_STAGE_SNAPSHOT = 1,         // Read-only GCC/GDSC/TLMM/PARF snapshot (zero hardware writes)
    WPB_STAGE_POWER_PHY = 2,        // RPMh regulators + GCC clocks/GDSC/resets + TLMM pins + QMP PCIe0 PHY init
    WPB_STAGE_LINK_ENUM = 3,        // PARF RC setup + PERST#/WLAN_EN + LTSSM train + QCA6390 17cb:1101 enum
    WPB_STAGE_BAR_MSI_SMMU = 4,     // BAR0 assign/map + DWC MSI target + BDF->SID + SMMU bypass + 64 MiB DMA pool
    WPB_STAGE_ATH11K_HANDOFF = 5    // Handoff to PipaAth11kWifi (nw_wifi_start / MHI / QRTR / mac80211 / org.unixnu.wifi.control)
};

struct wpb_snapshot {
    uint32_t gdscr;
    uint32_t gcc_vote;
    uint32_t cbcr_slv_axi, cbcr_mstr_axi, cbcr_cfg_ahb, cbcr_aux, cbcr_pipe, cbcr_slv_q2a;
    uint32_t cbcr_phy_aux, cbcr_refgen, cbcr_clkref, cbcr_tbu, cbcr_ddrss_tbu;
    uint32_t refgen_cfg, aux_cfg;
    uint32_t pin_wlan_en, pin_perst, pin_clkreq, pin_wake;
    uint32_t io_wlan_en, io_perst, io_wake;
    uint32_t parf_ltssm;            // Only read when GDSC + cfg_ahb are already running
    int parf_readable;
};

// Stage 1: strictly read-only snapshot (never writes any register, safe even if PCIe0 power domain is collapsed).
static inline void wpb_stage1_snapshot(const struct wpb_io *io, struct wpb_snapshot *s) {
    __builtin_memset(s, 0, sizeof *s);
    if (!io) return;
    s->gdscr          = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_GDSCR);
    s->gcc_vote       = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_VOTE_REG);
    s->cbcr_slv_q2a   = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_SLV_Q2A_CBCR);
    s->cbcr_slv_axi   = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_SLV_AXI_CBCR);
    s->cbcr_mstr_axi  = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_MSTR_AXI_CBCR);
    s->cbcr_cfg_ahb   = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_CFG_AHB_CBCR);
    s->cbcr_aux       = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_AUX_CBCR);
    s->cbcr_pipe      = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_PIPE_CBCR);
    s->cbcr_phy_aux   = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE_PHY_AUX_CBCR);
    s->cbcr_refgen    = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_REFGEN_CBCR);
    s->cbcr_clkref    = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE_WIFI_CLKREF);
    s->cbcr_tbu       = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_AGGRE_PCIE_TBU);
    s->cbcr_ddrss_tbu = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_DDRSS_PCIE_SF_TBU);
    s->refgen_cfg     = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE_REFGEN_RCGR + 4u);
    s->aux_cfg        = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_AUX_RCGR + 4u);

    s->pin_wlan_en = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_WLAN_EN));
    s->io_wlan_en  = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_WLAN_EN));
    s->pin_perst   = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_PERST));
    s->io_perst    = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST));
    s->pin_clkreq  = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_CLKREQ));
    s->pin_wake    = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_WAKE));
    s->io_wake     = io->rd32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_PCIE0_WAKE));

    if (wpb_gdsc_on(s->gdscr) && (s->cbcr_cfg_ahb & WPB_CBCR_ENABLE)) {
        s->parf_readable = 1;
        s->parf_ltssm = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_LTSSM);
    }
}

// Helper: configure a GCC RCG2 (clk-rcg2.c / GpuPowerBoard.h:253).
static inline int wpb_gcc_rcg_set(const struct wpb_io *io, uint32_t rcgr, uint32_t src_sel, uint32_t hid) {
    uint32_t cmd = io->rd32(io->ctx, WPB_WIN_GCC, rcgr);
    io->wr32(io->ctx, WPB_WIN_GCC, rcgr, cmd | WPB_RCG_CMD_ROOT_EN);
    for (unsigned i = 0; i < 500u; ++i) {
        cmd = io->rd32(io->ctx, WPB_WIN_GCC, rcgr);
        if (!(cmd & WPB_RCG_CMD_ROOT_OFF)) break;
        if (io->delay_us) io->delay_us(io->ctx, 1u);
    }
    uint32_t cfg = io->rd32(io->ctx, WPB_WIN_GCC, rcgr + 4u);
    io->wr32(io->ctx, WPB_WIN_GCC, rcgr + 4u,
             (cfg & ~(WPB_RCG_CFG_CLEAR | (3u << 12))) | ((src_sel & 7u) << 8) | (hid & 0x1fu));
    cmd = io->rd32(io->ctx, WPB_WIN_GCC, rcgr);
    io->wr32(io->ctx, WPB_WIN_GCC, rcgr, cmd | WPB_RCG_CMD_UPDATE);
    int ok = 0;
    for (unsigned i = 0; i < 500u; ++i) {
        cmd = io->rd32(io->ctx, WPB_WIN_GCC, rcgr);
        if (!(cmd & WPB_RCG_CMD_UPDATE)) { ok = 1; break; }
        if (io->delay_us) io->delay_us(io->ctx, 1u);
    }
    io->wr32(io->ctx, WPB_WIN_GCC, rcgr, cmd & ~WPB_RCG_CMD_ROOT_EN);
    return ok ? 0 : -1;
}

// Stage 2: enable PCIE_0_GDSC, vote/enable GCC clocks, configure TLMM pins, reset & initialize QMP Gen3x1 PHY.
// Note: RPMh VRM regulators are enabled by the caller prior to calling wpb_stage2_clocks_phy().
// Returns 0 on success, negative error code on failure.
static inline int wpb_stage2_clocks_phy(const struct wpb_io *io, unsigned *phy_polls_out) {
    if (!io) return -1;
    // 1. Enable PCIE_0_GDSC (clear SW_COLLAPSE, poll PWR_ON).
    uint32_t gdscr = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_GDSCR);
    if (!wpb_gdsc_on(gdscr)) {
        io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_GDSCR, gdscr & ~WPB_GDSC_SW_COLLAPSE);
        int on = 0;
        for (unsigned i = 0; i < 2000u; ++i) {
            if (wpb_gdsc_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_GDSCR))) { on = 1; break; }
            if (io->delay_us) io->delay_us(io->ctx, 1u);
        }
        if (!on) return -2;
    }

    // 2. Program AUX (19.2 MHz) and REFGEN (100 MHz) RCGs.
    if (wpb_gcc_rcg_set(io, WPB_GCC_PCIE0_AUX_RCGR, WPB_AUX_19P2M_SRC_SEL, WPB_AUX_19P2M_HID)) return -3;
    if (wpb_gcc_rcg_set(io, WPB_GCC_PCIE_REFGEN_RCGR, WPB_REFGEN_100M_SRC_SEL, WPB_REFGEN_100M_HID)) return -4;

    // 3. Vote non-pipe PCIe0 branches + enable direct PHY/TBU/CLKREF branches.
    uint32_t vote = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_VOTE_REG);
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_VOTE_REG, vote | WPB_VOTE_PCIE0_NON_PIPE);
    static const uint32_t direct_clks[] = {
        WPB_GCC_PCIE_PHY_AUX_CBCR, WPB_GCC_PCIE0_REFGEN_CBCR, WPB_GCC_PCIE_WIFI_CLKREF,
        WPB_GCC_AGGRE_PCIE_TBU, WPB_GCC_DDRSS_PCIE_SF_TBU,
    };
    for (unsigned i = 0; i < sizeof(direct_clks) / sizeof(direct_clks[0]); ++i) {
        uint32_t v = io->rd32(io->ctx, WPB_WIN_GCC, direct_clks[i]);
        io->wr32(io->ctx, WPB_WIN_GCC, direct_clks[i], v | WPB_CBCR_ENABLE);
    }

    // Wait for non-hwcg controller, TBU, and PHY branches to unhalt before resetting/programming controller and QMP PHY.
    for (unsigned i = 0; i < 2000u; ++i) {
        if (wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_MSTR_AXI_CBCR)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_AUX_CBCR)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_SLV_Q2A_CBCR)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_AGGRE_PCIE_TBU)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_DDRSS_PCIE_SF_TBU)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE_PHY_AUX_CBCR)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_REFGEN_CBCR)) &&
            wpb_clock_on(io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE_WIFI_CLKREF))) break;
        if (io->delay_us) io->delay_us(io->ctx, 1u);
    }

    // 4. Configure TLMM pins: PERST# asserted LOW, CLKREQ# -> pci_e0, WAKE# input pull-up, WLAN_EN output HIGH.
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST), 0u);
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_PERST),
             wpb_pin_cfg(WPB_TLMM_PULL_DOWN, WPB_TLMM_FUNC_GPIO, WPB_TLMM_DRIVE_2MA, 1));
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_CLKREQ),
             wpb_pin_cfg(WPB_TLMM_PULL_UP, WPB_TLMM_FUNC_PCIE0, WPB_TLMM_DRIVE_2MA, 0));
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_PCIE0_WAKE),
             wpb_pin_cfg(WPB_TLMM_PULL_UP, WPB_TLMM_FUNC_GPIO, WPB_TLMM_DRIVE_2MA, 0));
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_ctl_off(WPB_GPIO_WLAN_EN),
             wpb_pin_cfg(WPB_TLMM_PULL_UP, WPB_TLMM_FUNC_GPIO, WPB_TLMM_DRIVE_16MA, 1));
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_WLAN_EN), WPB_TLMM_IO_OUT);

    // 5. Pulse GCC_PCIE_0_BCR controller reset before PARF setup (pcie-qcom.c:950-965).
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_BCR, WPB_BCR_BLK_ARES);
    if (io->delay_us) io->delay_us(io->ctx, 1000u);
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_BCR, 0u);
    if (io->delay_us) io->delay_us(io->ctx, 1000u);

    // 6. PARF RC mode + DBI/ATU/ECAM base + PHY power-up (pcie-qcom.c:967-985 / qcom_pcie_init_2_7_0).
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_DEVICE_TYPE, WPB_PARF_DEVICE_TYPE_RC);
    uint32_t phy_ctrl = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_PHY_CTRL);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_PHY_CTRL, phy_ctrl & ~WPB_PARF_PHY_TEST_PWR_DOWN);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_DBI_BASE_V2, (uint32_t)(WPB_PCIE0_DBI_BASE & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_DBI_BASE_V2_HI, (uint32_t)(WPB_PCIE0_DBI_BASE >> 32));
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_ATU_BASE_ADDR, (uint32_t)(WPB_PCIE0_ATU_BASE & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_ATU_BASE_ADDR_HI, (uint32_t)(WPB_PCIE0_ATU_BASE >> 32));
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_SLV_ADDR_SZ_V2, 0u);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_SLV_ADDR_SZ_V2_HI, WPB_PARF_SLV_ADDR_SPACE_VAL);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_ECAM_BASE, (uint32_t)(WPB_PCIE0_DBI_BASE & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_ECAM_BASE_HI, (uint32_t)(WPB_PCIE0_DBI_BASE >> 32));
    uint32_t sys_ctrl = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_SYS_CTRL);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_SYS_CTRL, sys_ctrl & ~WPB_PARF_SYS_CTRL_MAC_PHY_PD_MUX);
    uint32_t mhi_ctrl = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_MHI_CLK_RST_CTRL);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_MHI_CLK_RST_CTRL, mhi_ctrl | WPB_PARF_MHI_BYPASS);
    uint32_t pm_ctrl = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_PM_CTRL);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_PM_CTRL, pm_ctrl & ~WPB_PARF_PM_CTRL_REQ_NO_L1);
    uint32_t wr_halt = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_AXI_MSTR_WR_HALT2);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_AXI_MSTR_WR_HALT2, wr_halt | (1u << 31));

    // 7. Reset QMP PHY (GCC_PCIE_0_PHY_BCR), vote GCC_PCIE_0_PIPE_CLK before PHY start/status poll
    // (qmp_pcie_power_on / PcieInitDxe), then run verbatim QMP Gen3x1 PHY sequence to ready.
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_PHY_BCR, WPB_BCR_BLK_ARES);
    if (io->delay_us) io->delay_us(io->ctx, 1000u);
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_PCIE0_PHY_BCR, 0u);
    if (io->delay_us) io->delay_us(io->ctx, 1000u);
    vote = io->rd32(io->ctx, WPB_WIN_GCC, WPB_GCC_VOTE_REG);
    io->wr32(io->ctx, WPB_WIN_GCC, WPB_GCC_VOTE_REG, vote | WPB_VOTE_PCIE0_PIPE);
    if (wpb_qmp_phy_init(io, 1000u, phy_polls_out) != 0) return -5;
    return 0;
}

struct wpb_enum_info {
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t subsys_vendor_id;
    uint16_t subsys_device_id;
    uint16_t msi_cap;
    uint16_t pcie_cap;
    uint32_t class_rev;
    uint32_t debug1;
    unsigned link_polls;
};

// Stage 3: deassert PERST#, enable LTSSM, wait for link up, configure Root Port bus/mem & outbound CFG0 iATU,
// and enumerate QCA6390 (0x17cb:0x1101) at BDF 01:00.0.
static inline int wpb_stage3_link_enum(const struct wpb_io *io, unsigned max_link_polls, struct wpb_enum_info *out) {
    if (!io || !out) return -1;
    __builtin_memset(out, 0, sizeof *out);

    // 1. Deassert PERST# (active-low GPIO 79 -> HIGH) after >= 100 ms settle (pcie-qcom.c:288-294).
    if (io->delay_us) io->delay_us(io->ctx, 100000u);
    io->wr32(io->ctx, WPB_WIN_TLMM, wpb_tlmm_io_off(WPB_GPIO_PCIE0_PERST), WPB_TLMM_IO_OUT);
    if (io->delay_us) io->delay_us(io->ctx, 1000u);

    // 2. Configure DWC Root Port (dw_pcie_setup_rc / PcieInitDxe.c): clear RP BAR0/BAR1 so inbound EP DMA
    // never aliases RC BAR0, set bridge class (0x0604), bus numbers (pri=0, sec=1, sub=0xff), MEM aperture, BM+MEM+SERR.
    uint32_t dbi_ro = io->rd32(io->ctx, WPB_WIN_DBI, WPB_DBI_MISC_CONTROL_1);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MISC_CONTROL_1, dbi_ro | WPB_DBI_RO_WR_EN);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_BAR0, 0x00000004u);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_BAR0 + 4u, 0u);
    uint32_t cls_rev = io->rd32(io->ctx, WPB_WIN_DBI, WPB_PCI_CLASS_REV);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_CLASS_REV, (cls_rev & 0xffffu) | 0x06040000u);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_PRIMARY_BUS, 0x00ff0100u);
    uint32_t mem_base = (uint32_t)((WPB_PCIE0_MEM_BASE >> 16) & 0xfff0u);
    uint32_t mem_lim  = (uint32_t)(((WPB_PCIE0_MEM_BASE + WPB_PCIE0_MEM_SIZE - 1ULL) >> 16) & 0xfff0u);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_MEM_BASE_LIMIT, mem_base | (mem_lim << 16));
    uint32_t rc_cmd = io->rd32(io->ctx, WPB_WIN_DBI, WPB_PCI_COMMAND);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_PCI_COMMAND,
             rc_cmd | WPB_PCI_CMD_MEMORY | WPB_PCI_CMD_MASTER | (1u << 8));
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MISC_CONTROL_1, dbi_ro & ~WPB_DBI_RO_WR_EN);

    // 3. Enable LTSSM in PARF_LTSSM (qcom_pcie_2_3_2_ltssm_enable, pcie-qcom.c:620).
    uint32_t ltssm = io->rd32(io->ctx, WPB_WIN_PARF, WPB_PARF_LTSSM);
    io->wr32(io->ctx, WPB_WIN_PARF, WPB_PARF_LTSSM, ltssm | WPB_PARF_LTSSM_EN);

    // 4. Poll DBI PCIE_PORT_DEBUG1 for LINK_UP and !LINK_IN_TRAINING.
    int up = 0;
    for (unsigned p = 0; p < max_link_polls; ++p) {
        uint32_t d1 = io->rd32(io->ctx, WPB_WIN_DBI, WPB_DBI_PORT_DEBUG1);
        out->debug1 = d1;
        out->link_polls = p + 1u;
        if ((d1 & WPB_DBI_DEBUG1_LINK_UP) && !(d1 & WPB_DBI_DEBUG1_IN_TRAINING)) {
            up = 1;
            break;
        }
        if (io->delay_us) io->delay_us(io->ctx, 1000u);
    }
    if (!up) return -2;

    // 5. Program outbound iATU viewport 0 = MEM (0x60300000 -> 0x60300000), viewport 1 = CFG0 (0x60100000 -> BDF 01:00.0).
    if (wpb_atu_program_ob(io, 0u, WPB_ATU_TYPE_MEM, WPB_PCIE0_MEM_BASE, WPB_PCIE0_MEM_BASE, WPB_PCIE0_MEM_SIZE) != 0)
        return -3;
    if (wpb_atu_program_ob(io, 1u, WPB_ATU_TYPE_CFG0, WPB_PCIE0_CONFIG_BASE, wpb_atu_cfg_target(1u, 0u, 0u),
                           WPB_PCIE0_CONFIG_SIZE) != 0)
        return -4;

    // 6. Read QCA6390 Vendor/Device ID, Subsystem ID, Class, and walk capabilities (MSI + PCIe).
    uint32_t id = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_VENDOR_ID);
    out->vendor_id = (uint16_t)(id & 0xffffu);
    out->device_id = (uint16_t)(id >> 16);
    if (out->vendor_id != WPB_QCA_VENDOR_ID || out->device_id != WPB_QCA6390_DEVICE_ID) return -5;

    uint32_t sub = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_SUBSYS_VENDOR_ID);
    out->subsys_vendor_id = (uint16_t)(sub & 0xffffu);
    out->subsys_device_id = (uint16_t)(sub >> 16);
    out->class_rev = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_CLASS_REV);
    out->msi_cap = wpb_pci_find_cap(io, WPB_PCI_CAP_ID_MSI);
    out->pcie_cap = wpb_pci_find_cap(io, WPB_PCI_CAP_ID_EXP);
    return 0;
}

struct wpb_bar_msi_info {
    uint64_t bar0_phys;
    uint64_t bar0_size;
    int bar0_is_64bit;
    uint64_t msi_target_addr;
    uint32_t msi_data_base;
    uint32_t msi_vectors;
};

// Stage 4 (hardware-independent half): size & assign BAR0 inside 0x60300000..0x64000000, enable Bus Master + MEM,
// program PARF BDF->SID for RC (0x1c00) and EP (0x1c01), and configure DWC integrated MSI target registers.
// SMMU pass-through (SmmuBypass.h) and 64 MiB DMA allocation are orchestrated by PipaWifiPcie.cpp.
static inline int wpb_stage4_bar_msi_sid(const struct wpb_io *io, uint64_t msi_target_addr,
                                         struct wpb_bar_msi_info *out) {
    if (!io || !out) return -1;
    __builtin_memset(out, 0, sizeof *out);

    // 1. Size BAR0 (disable memory decode during probing).
    uint32_t ep_cmd = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_COMMAND);
    io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_COMMAND, ep_cmd & ~(WPB_PCI_CMD_MEMORY | WPB_PCI_CMD_MASTER));

    uint32_t orig_lo = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0);
    int is_64 = ((orig_lo >> 1) & 3u) == 2u;
    io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0, 0xffffffffu);
    uint32_t mask_lo = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0);
    uint32_t mask_hi = 0xffffffffu;
    if (is_64) {
        io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0 + 4u, 0xffffffffu);
        mask_hi = io->rd32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0 + 4u);
    }
    uint64_t bar_sz = wpb_pci_bar_size_from_mask(mask_lo, mask_hi, is_64);
    if (!bar_sz || bar_sz > WPB_PCIE0_MEM_SIZE) return -2;

    // Assign BAR0 at WPB_PCIE0_MEM_BASE (aligned to bar_sz).
    uint64_t bar_phys = (WPB_PCIE0_MEM_BASE + bar_sz - 1ULL) & ~(bar_sz - 1ULL);
    if (bar_phys + bar_sz > WPB_PCIE0_MEM_BASE + WPB_PCIE0_MEM_SIZE) return -3;
    io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0, (uint32_t)(bar_phys & 0xffffffffULL));
    if (is_64) io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_BAR0 + 4u, (uint32_t)(bar_phys >> 32));
    io->wr32(io->ctx, WPB_WIN_CFG, WPB_PCI_COMMAND, ep_cmd | WPB_PCI_CMD_MEMORY | WPB_PCI_CMD_MASTER | WPB_PCI_CMD_INTX_DISABLE);

    // 2. Program PARF BDF->SID hash table for RC (00:00.0 -> 0x1c00) and QCA6390 EP (01:00.0 -> 0x1c01).
    static const struct wpb_bdf_sid_map sid_maps[2] = {
        { WPB_PCIE0_RC_BDF, WPB_PCIE0_SMMU_SID_RC },
        { WPB_PCIE0_EP_BDF, WPB_PCIE0_SMMU_SID_EP },
    };
    if (wpb_program_bdf_to_sid(io, WPB_PCIE0_SMMU_SID_BASE, sid_maps, 2u) != 0) return -4;

    // 3. Configure DWC integrated MSI receiver (vectors 0..31 enabled, unmasked, status cleared).
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MSI_ADDR_LO, (uint32_t)(msi_target_addr & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MSI_ADDR_HI, (uint32_t)(msi_target_addr >> 32));
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MSI_INTR0_STATUS, 0xffffffffu);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MSI_INTR0_MASK, 0u);
    io->wr32(io->ctx, WPB_WIN_DBI, WPB_DBI_MSI_INTR0_ENABLE, 0xffffffffu);

    out->bar0_phys = bar_phys;
    out->bar0_size = bar_sz;
    out->bar0_is_64bit = is_64;
    out->msi_target_addr = msi_target_addr;
    out->msi_data_base = 0u;
    out->msi_vectors = 32u;
    return 0;
}

// ============================================================================================================================
// 10. Darwin IOKit Wi-Fi Registry & IONetworkStack Helpers (wifid, SystemConfiguration, configd InterfaceNamer, MobileGestalt)
// ============================================================================================================================
// Clean BSD-2-Clause-Patent implementation informed by Darwin daemon ABI / IOKit property requirements documented in:
//   - hakios-xnu-kernel (https://github.com/oosexgang/hakios-xnu-kernel, NOTICE.md, APSL-2.0):
//     drivers/iokit/BoardWLAN.cpp & drivers/iokit/MiniIONetworkStack.cpp
//   - ios-sapphire patches 0157/0158 (MobileGestalt / lsd "wlan" local-mac-address 5 s/bundle stall avoidance)
//
// Summary of Darwin userland expectations:
//   1. configd's InterfaceNamer opens IOService:/IOResources/IONetworkStack before publishing Plugin:InterfaceNamer="*QUIET*"
//      (otherwise SCNetworkInterfaceCopyAll(), wifid, and SpringBoard block for a 5-minute "*TIMEOUT*").
//   2. wifid matches a service with IO80211InterfaceRole="Infrastructure" and IOInterfaceName="en0"; returning
//      kIOReturnUnsupported from newUserClient triggers IO80211.framework's socket IOCTL fallback path.
//   3. SystemConfiguration (SCNetworkInterfaceCopyAll) identifies en0 as built-in primary Wi-Fi when an IONetworkInterface
//      child carries IOInterfaceName, BSD Name, IOInterfaceNamePrefix="en", IOInterfaceType=6 (IFT_ETHER), IOInterfaceUnit,
//      IOBuiltin=true, IOPrimaryInterface=true under an IO80211Controller carrying IOMACAddress and IOBuiltin=true.
//   4. MobileGestalt checks "local-mac-address" on the device-tree "wlan" node first; publishing it eliminates per-bundle
//      5-second timeouts during LaunchServices database rebuilds.

#define WPB_IFT_ETHER               6u
#define WPB_WLAN_MAC_LEN            6u
#define WPB_WLAN_IFNAME_MAX         16u
#define WPB_WLAN_PREFIX_MAX         8u

#define WPB_REG_DT_WLAN_NODE        "wlan"
#define WPB_REG_KEY_DT_LOCAL_MAC    "local-mac-address"
#define WPB_REG_KEY_IO_MAC_ADDR     "IOMACAddress"
#define WPB_REG_KEY_IO_BUILTIN      "IOBuiltin"
#define WPB_REG_KEY_IO_PRIMARY_IF   "IOPrimaryInterface"
#define WPB_REG_KEY_IO_IF_NAME      "IOInterfaceName"
#define WPB_REG_KEY_BSD_NAME        "BSD Name"
#define WPB_REG_KEY_IO_IF_PREFIX    "IOInterfaceNamePrefix"
#define WPB_REG_KEY_IO_IF_TYPE      "IOInterfaceType"
#define WPB_REG_KEY_IO_IF_UNIT      "IOInterfaceUnit"
#define WPB_REG_KEY_IO80211_ROLE    "IO80211InterfaceRole"
#define WPB_REG_VAL_ROLE_INFRA      "Infrastructure"
#define WPB_REG_NETSTACK_CLASS      "IONetworkStack"
#define WPB_REG_NETSTACK_UC_CLASS   "IONetworkStackUserClient"
#define WPB_REG_WLAN_CTRL_CLASS     "IO80211Controller"
#define WPB_REG_WLAN_IFACE_CLASS    "IONetworkInterface"

struct wpb_wlan_iface_desc {
    char ifname[WPB_WLAN_IFNAME_MAX];
    char prefix[WPB_WLAN_PREFIX_MAX];
    uint32_t unit;
    uint32_t if_type;
    uint8_t mac[WPB_WLAN_MAC_LEN];
    int builtin;
    int primary;
    const char *role;
};

struct wpb_netstack_state {
    uint32_t stack_registered;
    uint32_t stack_open_count;
    uint32_t stack_name_refused;
    uint32_t wlan_published;
    uint32_t wlan_reattach_ignored;
    uint32_t wlan_uc_refused;
    uint32_t dt_local_mac_set;
    struct wpb_wlan_iface_desc primary_iface;
};

// Parse a BSD interface name such as "en0" or "en10" into alphabetic prefix + multi-digit decimal unit.
// Returns 0 on success, negative error code on malformed names.
static inline int wpb_wlan_parse_ifname(const char *ifname, char *prefix_out, size_t prefix_cap, uint32_t *unit_out) {
    if (!ifname || !prefix_out || !unit_out || prefix_cap < 2u) return -1;
    size_t i = 0u;
    while (ifname[i] && ((ifname[i] >= 'a' && ifname[i] <= 'z') || (ifname[i] >= 'A' && ifname[i] <= 'Z'))) {
        if (i + 1u >= prefix_cap) return -2;
        prefix_out[i] = ifname[i];
        ++i;
    }
    if (i == 0u || !ifname[i]) return -3;
    prefix_out[i] = '\0';

    uint64_t unit = 0ULL;
    size_t digits = 0u;
    while (ifname[i]) {
        if (ifname[i] < '0' || ifname[i] > '9') return -4;
        unit = unit * 10ULL + (uint64_t)(ifname[i] - '0');
        if (unit > 0xffffffffULL) return -5;
        ++digits;
        ++i;
    }
    if (digits == 0u || i >= WPB_WLAN_IFNAME_MAX) return -6;
    *unit_out = (uint32_t)unit;
    return 0;
}

// Validate a 6-byte unicast non-zero, non-broadcast Ethernet/802.11 MAC address.
static inline int wpb_wlan_mac_valid(const uint8_t mac[WPB_WLAN_MAC_LEN]) {
    if (!mac) return 0;
    if (mac[0] & 0x01u) return 0; // multicast/broadcast bit must be clear
    uint8_t or_all = 0u;
    uint8_t and_all = 0xffu;
    for (unsigned i = 0; i < WPB_WLAN_MAC_LEN; ++i) {
        or_all |= mac[i];
        and_all &= mac[i];
    }
    return (or_all != 0u) && (and_all != 0xffu);
}

// Derive a deterministic locally-administered unicast MAC (02:xx:xx:xx:xx:xx) for early boot before wlan_mac.bin is read.
static inline void wpb_wlan_derive_fallback_mac(uint64_t seed, uint8_t mac_out[WPB_WLAN_MAC_LEN]) {
    if (!mac_out) return;
    // Mix seed with splitmix64 finalizer so even seed=0 yields a valid non-zero unicast locally-administered MAC.
    uint64_t z = seed + 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    z ^= (z >> 31);
    mac_out[0] = (uint8_t)(((z & 0xffu) | 0x02u) & ~0x01u); // locally-administered, unicast
    mac_out[1] = (uint8_t)((z >> 8) & 0xffu);
    mac_out[2] = (uint8_t)((z >> 16) & 0xffu);
    mac_out[3] = (uint8_t)((z >> 24) & 0xffu);
    mac_out[4] = (uint8_t)((z >> 32) & 0xffu);
    mac_out[5] = (uint8_t)((z >> 40) & 0xffu);
    if (!wpb_wlan_mac_valid(mac_out)) {
        mac_out[0] = 0x02u;
        mac_out[5] = 0x01u;
    }
}

// Build a validated Darwin IO80211Controller / IONetworkInterface descriptor.
static inline int wpb_wlan_build_iface_desc(const char *ifname, const uint8_t mac[WPB_WLAN_MAC_LEN],
                                            int primary, struct wpb_wlan_iface_desc *out) {
    if (!ifname || !mac || !out) return -1;
    __builtin_memset(out, 0, sizeof *out);
    if (!wpb_wlan_mac_valid(mac)) return -2;
    if (wpb_wlan_parse_ifname(ifname, out->prefix, sizeof out->prefix, &out->unit) != 0) return -3;
    size_t len = 0u;
    while (ifname[len] && len + 1u < sizeof out->ifname) {
        out->ifname[len] = ifname[len];
        ++len;
    }
    if (ifname[len] != '\0') return -4;
    out->ifname[len] = '\0';
    for (unsigned i = 0; i < WPB_WLAN_MAC_LEN; ++i) out->mac[i] = mac[i];
    out->if_type = WPB_IFT_ETHER;
    out->builtin = 1;
    out->primary = primary ? 1 : 0;
    out->role = WPB_REG_VAL_ROLE_INFRA;
    return 0;
}

static inline void wpb_netstack_init(struct wpb_netstack_state *st) {
    if (st) __builtin_memset(st, 0, sizeof *st);
}

// Register IOService:/IOResources/IONetworkStack once (idempotent). Returns 1 if newly registered, 0 if already registered, <0 on error.
static inline int wpb_netstack_register(struct wpb_netstack_state *st) {
    if (!st) return -1;
    if (st->stack_registered) return 0;
    st->stack_registered = 1u;
    return 1;
}

// Record a client open on IONetworkStackUserClient (e.g. configd InterfaceNamer).
static inline int wpb_netstack_open(struct wpb_netstack_state *st) {
    if (!st || !st->stack_registered) return -1;
    st->stack_open_count++;
    return 0;
}

// Refuse an interface-naming setProperties request on IONetworkStackUserClient (BSD interface already named).
// Returns -1 (maps to kIOReturnUnsupported).
static inline int wpb_netstack_handle_name_req(struct wpb_netstack_state *st) {
    if (st) st->stack_name_refused++;
    return -1;
}

// Publish the primary Wi-Fi IOKit registry entry once; duplicate re-attaches are ignored so only one primary interface exists.
// Returns 1 on initial publish, 0 on duplicate re-attach (ignored), negative on invalid input.
static inline int wpb_netstack_publish_wlan(struct wpb_netstack_state *st, const char *ifname,
                                            const uint8_t mac[WPB_WLAN_MAC_LEN], int has_dt_wlan_node) {
    if (!st) return -1;
    if (st->wlan_published) {
        st->wlan_reattach_ignored++;
        return 0;
    }
    struct wpb_wlan_iface_desc desc;
    int rc = wpb_wlan_build_iface_desc(ifname, mac, 1, &desc);
    if (rc != 0) return rc;
    st->primary_iface = desc;
    st->wlan_published = 1u;
    st->dt_local_mac_set = has_dt_wlan_node ? 1u : 0u;
    return 1;
}

// Record IO80211.framework newUserClient refusal (maps to kIOReturnUnsupported -> IOCTL fallback).
static inline int wpb_netstack_wlan_uc_refuse(struct wpb_netstack_state *st) {
    if (st) st->wlan_uc_refused++;
    return -1;
}

// ============================================================================================================================
// 11. Stage-1 AArch64 4K SMMU Translation for QCA6390 32-bit Coherent DMA Mask (vendor_boot_00.dts 0xa0000000 pool)
// ============================================================================================================================
// QCA6390 sets ATH11K_PCI_COHERENT_DMA_MASK=32 (ath11k/pci.c:25) while XNU physical RAM starts >= 4 GiB (0x100000000+),
// and stock vendor_boot_00.dts:7661 places QCA6390's IOMMU DMA pool at 0xa0000000. Mapping up to 64 MiB at
// IOVA 0xa0000000..0xa3ffffff (+ MSI doorbell IOVA 0xa4000000) via a dedicated apps_smmu Stage-1 bank keeps all
// device DMA strictly 32-bit (supporting scatter-gather physical pages >= 4 GiB), uses Normal Non-Cacheable Attr0=0x44
// matching kIOMapWriteCombineCache, and accommodates full QCA6390 DP RX refill rings (4096+1024*2 SKBs) + QMI/CE/MHI.
#define WPB_WIFI_DMA_IOVA_BASE      0xa0000000ULL
#define WPB_WIFI_MSI_IOVA_BASE      0xa4000000ULL
#define WPB_WIFI_SMMU_MAX_BYTES     (64ULL * 1024ULL * 1024ULL)
#define WPB_WIFI_SMMU_MAX_L3        32u
#define WPB_WIFI_SMMU_MSI_L3_IDX    (2u + WPB_WIFI_SMMU_MAX_L3)
#define WPB_WIFI_SMMU_TABLE_BYTES   ((WPB_WIFI_SMMU_MSI_L3_IDX + 1u) * 4096u) // 1 L1 + 1 L2 + 32 DMA L3s + 1 MSI L3

#define WPB_SMMU_GFSR               0x048u
#define WPB_SMMU_CB_SCTLR           0x000u
#define WPB_SMMU_CB_TCR2            0x010u
#define WPB_SMMU_CB_TTBR0_LO        0x020u
#define WPB_SMMU_CB_TTBR0_HI        0x024u
#define WPB_SMMU_CB_TTBR1_LO        0x028u
#define WPB_SMMU_CB_TTBR1_HI        0x02cu
#define WPB_SMMU_CB_TCR             0x030u
#define WPB_SMMU_CB_MAIR0           0x038u
#define WPB_SMMU_CB_MAIR1           0x03cu
#define WPB_SMMU_CB_FSR             0x058u
#define WPB_SMMU_CB_FAR_LO          0x060u
#define WPB_SMMU_CB_FAR_HI          0x064u
#define WPB_SMMU_CB_TLBIASID        0x610u
#define WPB_SMMU_CB_TLBSYNC         0x7f0u
#define WPB_SMMU_CB_TLBSTATUS       0x7f4u

#define WPB_SMMU_CBAR_S1_BYPASS_S2  ((1u << 16) | (0xfu << 12) | (3u << 8))
#define WPB_SMMU_CB_TCR_64G_WB_ISH  (28u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23))
#define WPB_SMMU_CB_SCTLR_S1        (1u | (1u << 1) | (1u << 2) | (1u << 5) | (1u << 12))
#define WPB_SMMU_MAIR0_NORMAL_NC    0x44u

struct wpb_smmu_stage1_plan {
    unsigned slots[2];
    unsigned bank;
    unsigned pages;
    unsigned oas;
    const char *error;
};

static inline int wpb_smmu_build_dma_tables_pages(uint8_t *table_virt, size_t table_bytes, uint64_t table_pa,
                                                  const uint64_t *dma_pages, size_t page_count, uint64_t msi_pa) {
    if (!table_virt || table_bytes < WPB_WIFI_SMMU_TABLE_BYTES || (table_pa & 0xfffULL)) return -1;
    if (!dma_pages || !page_count || page_count > (size_t)(WPB_WIFI_SMMU_MAX_BYTES / 4096ULL)) return -2;
    if (msi_pa & 0xfffULL) return -3;

    __builtin_memset(table_virt, 0, WPB_WIFI_SMMU_TABLE_BYTES);
    uint64_t *l1 = (uint64_t *)(table_virt + 0u);
    uint64_t *l2 = (uint64_t *)(table_virt + 4096u);
    l1[(unsigned)(WPB_WIFI_DMA_IOVA_BASE >> 30)] = ((table_pa + 4096ULL) & 0xfffffffff000ULL) | 0x3ULL;

    const uint64_t page_flags = (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 0x3ULL; // AF=1, ISH, AP_RW, L3 page, AttrIdx=0
    unsigned l3_count = (unsigned)((page_count + 511u) / 512u);
    unsigned l2_dma_base = (unsigned)((WPB_WIFI_DMA_IOVA_BASE & 0x3fffffffULL) >> 21);
    for (unsigned k = 0; k < l3_count; ++k) {
        uint64_t l3_pa = table_pa + (2ULL + (uint64_t)k) * 4096ULL;
        l2[l2_dma_base + k] = (l3_pa & 0xfffffffff000ULL) | 0x3ULL;
        uint64_t *l3 = (uint64_t *)(table_virt + (2u + k) * 4096u);
        for (unsigned p = 0; p < 512u; ++p) {
            size_t idx = (size_t)k * 512u + (size_t)p;
            if (idx >= page_count) break;
            uint64_t pa = dma_pages[idx];
            if (!pa || (pa & 0xfffULL)) return -4;
            l3[p] = (pa & 0xfffffffff000ULL) | page_flags;
        }
    }

    unsigned l2_msi_idx = (unsigned)((WPB_WIFI_MSI_IOVA_BASE & 0x3fffffffULL) >> 21);
    uint64_t msi_l3_pa = table_pa + (uint64_t)WPB_WIFI_SMMU_MSI_L3_IDX * 4096ULL;
    l2[l2_msi_idx] = (msi_l3_pa & 0xfffffffff000ULL) | 0x3ULL;
    uint64_t *msi_l3 = (uint64_t *)(table_virt + WPB_WIFI_SMMU_MSI_L3_IDX * 4096u);
    msi_l3[(unsigned)((WPB_WIFI_MSI_IOVA_BASE >> 12) & 0x1ffu)] = (msi_pa & 0xfffffffff000ULL) | page_flags;
    return 0;
}

static inline int wpb_smmu_build_dma_tables(uint8_t *table_virt, size_t table_bytes, uint64_t table_pa,
                                            uint64_t dma_pa, uint64_t dma_bytes, uint64_t msi_pa) {
    if (!table_virt || table_bytes < WPB_WIFI_SMMU_TABLE_BYTES || (table_pa & 0xfffULL)) return -1;
    if (!dma_bytes || dma_bytes > WPB_WIFI_SMMU_MAX_BYTES || (dma_bytes & 0xfffULL)) return -2;
    if ((dma_pa & 0xfffULL) || (msi_pa & 0xfffULL)) return -3;

    __builtin_memset(table_virt, 0, WPB_WIFI_SMMU_TABLE_BYTES);
    uint64_t *l1 = (uint64_t *)(table_virt + 0u);
    uint64_t *l2 = (uint64_t *)(table_virt + 4096u);
    l1[(unsigned)(WPB_WIFI_DMA_IOVA_BASE >> 30)] = ((table_pa + 4096ULL) & 0xfffffffff000ULL) | 0x3ULL;

    const uint64_t page_flags = (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 0x3ULL; // AF=1, ISH, AP_RW, L3 page, AttrIdx=0
    unsigned l3_count = (unsigned)((dma_bytes + (2ULL * 1024ULL * 1024ULL) - 1ULL) / (2ULL * 1024ULL * 1024ULL));
    unsigned l2_dma_base = (unsigned)((WPB_WIFI_DMA_IOVA_BASE & 0x3fffffffULL) >> 21);
    for (unsigned k = 0; k < l3_count; ++k) {
        uint64_t l3_pa = table_pa + (2ULL + (uint64_t)k) * 4096ULL;
        l2[l2_dma_base + k] = (l3_pa & 0xfffffffff000ULL) | 0x3ULL;
        uint64_t *l3 = (uint64_t *)(table_virt + (2u + k) * 4096u);
        for (unsigned p = 0; p < 512u; ++p) {
            uint64_t off = ((uint64_t)k * 512ULL + (uint64_t)p) * 4096ULL;
            if (off >= dma_bytes) break;
            l3[p] = ((dma_pa + off) & 0xfffffffff000ULL) | page_flags;
        }
    }

    unsigned l2_msi_idx = (unsigned)((WPB_WIFI_MSI_IOVA_BASE & 0x3fffffffULL) >> 21);
    uint64_t msi_l3_pa = table_pa + (uint64_t)WPB_WIFI_SMMU_MSI_L3_IDX * 4096ULL;
    l2[l2_msi_idx] = (msi_l3_pa & 0xfffffffff000ULL) | 0x3ULL;
    uint64_t *msi_l3 = (uint64_t *)(table_virt + WPB_WIFI_SMMU_MSI_L3_IDX * 4096u);
    msi_l3[(unsigned)((WPB_WIFI_MSI_IOVA_BASE >> 12) & 0x1ffu)] = (msi_pa & 0xfffffffff000ULL) | page_flags;
    return 0;
}

static inline struct wpb_smmu_stage1_plan wpb_smmu_configure_stage1(
    const struct wpb_io *io, const uint16_t streams[2], uint64_t table_pa, uint64_t dma_pa,
    uint64_t dma_bytes, uint64_t msi_pa) {
    struct wpb_smmu_stage1_plan p;
    __builtin_memset(&p, 0, sizeof p);
    p.slots[0] = 0xffffffffu;
    p.slots[1] = 0xffffffffu;
    p.bank = 0xffffffffu;

    if (!io || !io->rd32 || !io->wr32 || !streams || (table_pa & 0xfffULL)) {
        p.error = "invalid SMMU Stage-1 args";
        return p;
    }
    uint32_t idr0 = io->rd32(io->ctx, WPB_WIN_SMMU, 0x20u);
    uint32_t idr1 = io->rd32(io->ctx, WPB_WIN_SMMU, 0x24u);
    uint32_t idr2 = io->rd32(io->ctx, WPB_WIN_SMMU, 0x28u);
    if (!(idr0 & (1u << 30)) || !(idr2 & (1u << 12))) {
        p.error = "SMMU AArch64 4K stage 1 unsupported";
        return p;
    }
    unsigned ias = idr2 & 15u;
    unsigned oas = (idr2 >> 4) & 15u;
    if (ias < 1u || oas < 1u || oas > 5u) {
        p.error = "SMMU address width unsupported";
        return p;
    }
    static const unsigned kWidthBits[6] = { 32u, 36u, 40u, 42u, 44u, 48u };
    uint64_t max_pa = 1ULL << kWidthBits[oas];
    if (table_pa >= max_pa || dma_pa >= max_pa || dma_bytes > max_pa - dma_pa || msi_pa >= max_pa) {
        p.error = "PA exceeds SMMU OAS";
        return p;
    }
    p.oas = oas;

    unsigned groups = idr0 & 255u;
    if (groups > 128u) groups = 128u;
    unsigned banks = idr1 & 255u;
    p.pages = 1u << (((idr1 >> 28) & 7u) + 1u);
    if ((idr1 >> 31) || !groups || p.pages > 128u || banks < 2u || banks > 128u ||
        (p.pages + banks) * 4096u > 0xd0000u) {
        p.error = "unsupported SMMU geometry";
        return p;
    }

    uint64_t used_banks[2] = { 0ULL, 0ULL };
    for (unsigned i = 0; i < groups; ++i) {
        uint32_t smr = io->rd32(io->ctx, WPB_WIN_SMMU, 0x800u + 4u * i);
        if (!(smr & 0x80000000u)) {
            if (p.slots[0] == 0xffffffffu) p.slots[0] = i;
            else if (p.slots[1] == 0xffffffffu) p.slots[1] = i;
            continue;
        }
        uint32_t s2cr = io->rd32(io->ctx, WPB_WIN_SMMU, 0xc00u + 4u * i);
        uint32_t mask = (smr >> 16) & 0x7fffu;
        for (unsigned k = 0; k < 2u; ++k) {
            if (((smr ^ streams[k]) & 0xffffu & ~mask) == 0u) {
                p.error = "conflicting PCIe SMMU stream";
                return p;
            }
        }
        if (((s2cr >> 16) & 3u) == 0u && (s2cr & 255u) < 128u) {
            unsigned b = s2cr & 255u;
            used_banks[b / 64u] |= 1ULL << (b % 64u);
        }
    }
    if (p.slots[0] == 0xffffffffu || p.slots[1] == 0xffffffffu) {
        p.error = "no free SMMU SMR slots";
        return p;
    }

    // Reserve bank (banks - 1) as shared bypass; pick highest free unused bank below it.
    for (unsigned b = banks - 1u; b-- > 0u;) {
        if ((used_banks[b / 64u] >> (b % 64u)) & 1ULL) continue;
        if (io->rd32(io->ctx, WPB_WIN_SMMU, (p.pages + b) * 4096u) & 1u) continue;
        p.bank = b;
        break;
    }
    if (p.bank == 0xffffffffu) {
        p.error = "no free SMMU Stage-1 bank";
        return p;
    }

    unsigned cb = (p.pages + p.bank) * 4096u;
    io->wr32(io->ctx, WPB_WIN_SMMU, 0x1800u + 4u * p.bank, 1u);
    io->wr32(io->ctx, WPB_WIN_SMMU, 0x1000u + 4u * p.bank, WPB_SMMU_CBAR_S1_BYPASS_S2);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TCR2, oas | (7u << 15));
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TCR, WPB_SMMU_CB_TCR_64G_WB_ISH);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TTBR0_LO, (uint32_t)(table_pa & 0xffffffffULL));
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TTBR0_HI, (uint32_t)(table_pa >> 32));
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TTBR1_LO, 0u);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TTBR1_HI, 0u);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_MAIR0, WPB_SMMU_MAIR0_NORMAL_NC);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_MAIR1, 0u);

    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TLBIASID, 0u);
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TLBSYNC, 0u);
    for (unsigned i = 0; i < 1000u && (io->rd32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_TLBSTATUS) & 1u); ++i) {
        if (io->delay_us) io->delay_us(io->ctx, 10u);
    }
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_FSR, io->rd32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_FSR));
    io->wr32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_SCTLR, WPB_SMMU_CB_SCTLR_S1);

    for (unsigned k = 0; k < 2u; ++k) {
        io->wr32(io->ctx, WPB_WIN_SMMU, 0xc00u + 4u * p.slots[k], p.bank);
        io->wr32(io->ctx, WPB_WIN_SMMU, 0x800u + 4u * p.slots[k], 0x80000000u | (uint32_t)streams[k]);
        if ((io->rd32(io->ctx, WPB_WIN_SMMU, 0xc00u + 4u * p.slots[k]) & 255u) != p.bank ||
            io->rd32(io->ctx, WPB_WIN_SMMU, 0x800u + 4u * p.slots[k]) != (0x80000000u | (uint32_t)streams[k])) {
            p.error = "SMMU stream readback mismatch";
            return p;
        }
    }
    if ((io->rd32(io->ctx, WPB_WIN_SMMU, cb + WPB_SMMU_CB_SCTLR) & 1u) == 0u) {
        p.error = "SMMU Stage-1 enable readback mismatch";
    }
    return p;
}

#ifdef __cplusplus
}
#endif
#endif // PIPA_WIFI_PCIE_BOARD_H
