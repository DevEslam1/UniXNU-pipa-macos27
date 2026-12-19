// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 (pipa, SM8250 "kona") primary USB3 Host (DWC3 / xHCI) board facts, register maps, PHY sequences,
// PM8150B Type-C / VBUS OTG helpers, and staged bring-up logic; host-tested by UsbHostTests.c. Nothing here maps
// hardware directly; PipaUsbHost.cpp owns the XNU/IOKit MMIO, SPMI, SMMU, and IOUSBHostFamily/AppleUSBXHCI bridge.
//
// Sources (every constant below cites its verified upstream/board source):
//   sm8250.dtsi    : /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi (mainline Linux SM8250 DTSI)
//   pipa-mainline  : /run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts
//   pipa.dts       : uefi-pipa/Resources/DTBs/pipa.dts (tablet's stock SM8250 DTB dump)
//   gcc-sm8250.c   : /run/media/eslam/linux/woa/ref_linux/gcc-sm8250.c (mainline Linux GCC SM8250 clock/GDSC/BCR driver)
//   pinctrl-sm8250 : Linux drivers/pinctrl/qcom/pinctrl-sm8250.c
//   dwc3-qcom.c    : Linux drivers/usb/dwc3/dwc3-qcom.c & drivers/usb/dwc3/core.h
//   snps-femto-v2  : Linux drivers/phy/qualcomm/phy-qcom-snps-femto-v2.c (qcom,sm8250-usb-hs-phy)
//   qmp-combo      : Linux drivers/phy/qualcomm/phy-qcom-qmp-combo.c, phy-qcom-qmp-dp-com-v3.h,
//                    phy-qcom-qmp-pcs-v4.h, phy-qcom-qmp-pcs-usb-v4.h, phy-qcom-qmp-pcs-misc-v4.h
//   pm8150b-typec  : Linux arch/arm64/boot/dts/qcom/pm8150b.dtsi, drivers/usb/typec/tcpm/qcom/qcom_pmic_typec_port.c,
//                    and LineageOS android_kernel_xiaomi_sm8250 drivers/power/supply/qcom/smb5-reg.h
#ifndef PIPA_USB_HOST_BOARD_H
#define PIPA_USB_HOST_BOARD_H

#include <stddef.h>
#include <stdint.h>

// ============================================================================
// 1. Physical MMIO Windows, Interrupts, and SMMU Stream ID
// ============================================================================

// sm8250.dtsi: gcc: clock-controller@100000 reg = <0x0 0x00100000 0x0 0x1f0000>
#define USBH_GCC_BASE                   0x00100000ULL
#define USBH_GCC_SIZE                   0x001f0000ULL

// sm8250.dtsi: usb_1_hsphy: phy@88e3000 reg = <0 0x088e3000 0 0x400>
// pipa.dts:    hsphy@88e3000 reg = <0x88e3000 0x110 0x88e2000 0x04> (hsusb_phy_base, eud_enable_reg)
#define USBH_HSPHY_BASE                 0x088e3000ULL
#define USBH_HSPHY_SIZE                 0x00000400ULL
#define USBH_EUD_ENABLE_REG_PHYS        0x088e2000ULL

// sm8250.dtsi: usb_1_qmpphy: phy@88e8000 reg = <0 0x088e8000 0 0x3000>
// pipa.dts:    ssphy@88e8000 reg = <0x88e8000 0x3000>
#define USBH_QMPPHY_BASE                0x088e8000ULL
#define USBH_QMPPHY_SIZE                0x00003000ULL

// sm8250.dtsi: usb_1_dwc3: usb@a600000 reg = <0 0x0a600000 0 0xcd00>
// pipa.dts:    dwc3@a600000 reg = <0xa600000 0xd93c>
// xHCI host register region spans 0x0000..0x7fff (DWC3_XHCI_REGS_END); DWC3 global regs begin at +0xc100.
#define USBH_DWC3_BASE                  0x0a600000ULL
#define USBH_DWC3_SIZE                  0x0000cd00ULL
#define USBH_XHCI_WINDOW_BASE           0x0a600000ULL
#define USBH_XHCI_WINDOW_SIZE           0x00008000ULL
#define USBH_DWC3_GLOBALS_BASE          0x0a60c000ULL
#define USBH_DWC3_GLOBALS_SIZE          0x00001000ULL

// sm8250.dtsi: usb_1: usb@a6f8800 reg = <0 0x0a6f8800 0 0x400> (dwc3-qcom.c SDM845_QSCRATCH_BASE_OFFSET 0xf8800)
#define USBH_QSCRATCH_BASE              0x0a6f8800ULL
#define USBH_QSCRATCH_SIZE              0x00000400ULL

// sm8250.dtsi: usb_1_dwc3 iommus = <&apps_smmu 0x0 0x0>; pipa.dts: ssusb@a600000 iommus = <0x47 0x00 0x00>
// apps_smmu@15000000 size 0x100000 (shared with TouchBoard.h TB_APPS_SMMU_BASE).
#define USBH_APPS_SMMU_BASE             0x15000000ULL
#define USBH_APPS_SMMU_SIZE             0x00100000ULL
#define USBH_SMMU_SID                   0x0000u

// Apps SMMUv2 stage-1 Normal Non-Cacheable identity context bank registers & attributes.
// SM8250 usb_1_dwc3 (aggre1_noc MASTER_USB3) has NO dma-coherent in sm8250.dtsi; MAIR0=0x44 (Attr0 Normal NC)
// matches kIOMapWriteCombineCache on CPU buffers and IODMACommand kNonCoherent for caller transfer buffers.
#define USBH_SMMU_CB_SCTLR              0x000u
#define USBH_SMMU_CB_TCR2               0x010u
#define USBH_SMMU_CB_TTBR0_LO           0x020u
#define USBH_SMMU_CB_TTBR0_HI           0x024u
#define USBH_SMMU_CB_TTBR1_LO           0x028u
#define USBH_SMMU_CB_TTBR1_HI           0x02cu
#define USBH_SMMU_CB_TCR                0x030u
#define USBH_SMMU_CB_MAIR0              0x038u
#define USBH_SMMU_CB_MAIR1              0x03cu
#define USBH_SMMU_CB_FSR                0x058u
#define USBH_SMMU_CB_FAR_LO             0x060u
#define USBH_SMMU_CB_FAR_HI             0x064u
#define USBH_SMMU_CB_FSR_FAULT_MASK     0x1feu  // TF|AFF|PF|EF|TLBMCF|TLBLKF|IPM|UPM (excludes RO FORMAT[10:9]=2)
#define USBH_SMMU_CB_TLBIASID           0x610u
#define USBH_SMMU_CB_TLBSYNC            0x7f0u
#define USBH_SMMU_CB_TLBSTATUS          0x7f4u
#define USBH_SMMU_GFSR                  0x048u
#define USBH_SMMU_CB_SCTLR_S1           (1u | (1u << 1) | (1u << 2) | (1u << 5) | (1u << 12))  // M|TRE|AFE|CFRE|ASIDPNE
#define USBH_SMMU_CBAR_S1_BYPASS_S2     ((1u << 16) | (0xfu << 12) | (3u << 8))               // TYPE=S1_TRANS_S2_BYPASS
#define USBH_SMMU_CB_TCR_64G_WB_ISH     (28u | (1u << 8) | (1u << 10) | (3u << 12) | (1u << 23))
#define USBH_SMMU_MAIR0_NORMAL_NC       0x44u

// sm8250.dtsi: usb_1_dwc3 interrupts = <GIC_SPI 133 IRQ_TYPE_LEVEL_HIGH> (pipa.dts: <0x00 0x85 0x04>)
// GICv3 INTID = 32 + SPI = 165. QSCRATCH pwr_event = SPI 130 (INTID 162), hs_phy_irq = SPI 131 (INTID 163).
#define USBH_IRQ_DWC3_SPI               133u
#define USBH_IRQ_DWC3_INTID             (32u + USBH_IRQ_DWC3_SPI)
#define USBH_IRQ_PWR_EVENT_SPI          130u
#define USBH_IRQ_PWR_EVENT_INTID        (32u + USBH_IRQ_PWR_EVENT_SPI)
#define USBH_IRQ_HS_PHY_SPI             131u
#define USBH_IRQ_HS_PHY_INTID           (32u + USBH_IRQ_HS_PHY_SPI)

// pipa.dts: qcom,qpnp-smb5 vbus-disable-gpio = <0x65 0x4a 0x00> (TLMM GPIO 74, active high).
// pinctrl-sm8250.c: PINGROUP(74, SOUTH, ...); TLMM base 0x0f000000, SOUTH tile +0x500000, stride 0x1000.
#define USBH_TLMM_BASE                  0x0f000000ULL
#define USBH_TLMM_SOUTH_TILE            0x00500000u
#define USBH_TLMM_GPIO_STRIDE           0x00001000u
#define USBH_GPIO_VBUS_DISABLE          74u
#define USBH_GPIO_VBUS_DISABLE_CTL      (USBH_TLMM_SOUTH_TILE + USBH_GPIO_VBUS_DISABLE * USBH_TLMM_GPIO_STRIDE)
#define USBH_GPIO_VBUS_DISABLE_IO       (USBH_GPIO_VBUS_DISABLE_CTL + 4u)
#define USBH_TLMM_CFG_OFF               0x00u
#define USBH_TLMM_IN_OUT_OFF            0x04u
#define USBH_TLMM_PULL_DOWN             1u
#define USBH_TLMM_OE_BIT                (1u << 9)
#define USBH_TLMM_IN_BIT                (1u << 0)
#define USBH_TLMM_OUT_BIT               (1u << 1)
#define USBH_TLMM_VBUS_SUSPEND_CFG      (USBH_TLMM_OE_BIT | USBH_TLMM_PULL_DOWN)

// ============================================================================
// 2. GCC USB30 Primary Clocks, RCGs, GDSC, and Resets (gcc-sm8250.c)
// ============================================================================

// Resets (gcc_sm8250_resets[]):
#define USBH_GCC_USB30_PRIM_BCR         0x0f000u  // GCC_USB30_PRIM_BCR
#define USBH_GCC_QUSB2PHY_PRIM_BCR      0x12000u  // GCC_QUSB2PHY_PRIM_BCR
#define USBH_GCC_USB3_PHY_PRIM_BCR      0x50000u  // GCC_USB3_PHY_PRIM_BCR ("common")
#define USBH_GCC_USB3PHY_PHY_PRIM_BCR   0x50004u  // GCC_USB3PHY_PHY_PRIM_BCR
#define USBH_GCC_USB3_DP_PHY_PRIM_BCR   0x50008u  // GCC_USB3_DP_PHY_PRIM_BCR ("phy")
#define USBH_BCR_BLK_ARES               (1u << 0)

// Power domain (usb30_prim_gdsc, PWRSTS_RET_ON):
#define USBH_GCC_USB30_PRIM_GDSCR       0x0f004u  // USB30_PRIM_GDSC
#define USBH_GDSC_SW_COLLAPSE           (1u << 0)
#define USBH_GDSC_PWR_ON                (1u << 31)

// Branch clocks (clk_branch, enable_mask = BIT(0), CLK_OFF = BIT(31)):
#define USBH_GCC_USB30_PRIM_MASTER_CBCR 0x0f010u  // gcc_usb30_prim_master_clk (BRANCH_HALT_VOTED)
#define USBH_GCC_USB30_PRIM_SLEEP_CBCR  0x0f018u  // gcc_usb30_prim_sleep_clk (BRANCH_HALT)
#define USBH_GCC_USB30_PRIM_UTMI_CBCR   0x0f01cu  // gcc_usb30_prim_mock_utmi_clk (BRANCH_HALT)
#define USBH_GCC_USB3_PRIM_AUX_CBCR     0x0f054u  // gcc_usb3_prim_phy_aux_clk (BRANCH_HALT)
#define USBH_GCC_USB3_PRIM_COM_AUX_CBCR 0x0f058u  // gcc_usb3_prim_phy_com_aux_clk (BRANCH_HALT)
#define USBH_GCC_USB3_PRIM_PIPE_CBCR    0x0f05cu  // gcc_usb3_prim_phy_pipe_clk (BRANCH_HALT_DELAY)
#define USBH_GCC_CFG_NOC_USB3_AXI_CBCR  0x0f07cu  // gcc_cfg_noc_usb3_prim_axi_clk (BRANCH_HALT_VOTED)
#define USBH_GCC_AGGRE_USB3_AXI_CBCR    0x0f080u  // gcc_aggre_usb3_prim_axi_clk (BRANCH_HALT_VOTED)
#define USBH_GCC_USB3_SEC_CLKREF_EN     0x8c010u  // gcc_usb3_sec_clkref_en (sm8250.dtsi usb_1 "xo" clk)

#define USBH_CBCR_ENABLE                (1u << 0)
#define USBH_CBCR_CLK_OFF               (1u << 31)

// RCG2 root clock generators (gcc-sm8250.c):
//   gcc_usb30_prim_master_clk_src    cmd_rcgr = 0x0f020 (200 MHz: P_GPLL0_OUT_MAIN src=1, div=3 -> hid=5)
//   gcc_usb30_prim_mock_utmi_clk_src cmd_rcgr = 0x0f038 (19.2 MHz: P_BI_TCXO src=0, div=1 -> hid=1), postdiv 0x0f050
//   gcc_usb3_prim_phy_aux_clk_src    cmd_rcgr = 0x0f064 (19.2 MHz: P_BI_TCXO src=0, div=1 -> hid=1)
#define USBH_GCC_MASTER_CMD_RCGR        0x0f020u
#define USBH_GCC_MOCK_UTMI_CMD_RCGR     0x0f038u
#define USBH_GCC_MOCK_UTMI_POSTDIV      0x0f050u
#define USBH_GCC_PHY_AUX_CMD_RCGR       0x0f064u

#define USBH_RCG_CMD_OFF                0x00u
#define USBH_RCG_CFG_OFF                0x04u
#define USBH_RCG_M_OFF                  0x08u
#define USBH_RCG_N_OFF                  0x0cu
#define USBH_RCG_D_OFF                  0x10u
#define USBH_RCG_CMD_UPDATE             (1u << 0)
#define USBH_RCG_CMD_ROOT_OFF           (1u << 31)
#define USBH_RCG_SRC_BI_TCXO            0u        // gcc_parent_map_0 & gcc_parent_map_2: 19.2 MHz
#define USBH_RCG_SRC_GPLL0_MAIN         1u        // gcc_parent_map_0: 600 MHz
#define USBH_RCG_SRC_GPLL0_EVEN         6u        // gcc_parent_map_0: 300 MHz

// ============================================================================
// 3. QSCRATCH Wrapper Registers (dwc3-qcom.c, base 0x0a6f8800)
// ============================================================================

#define USBH_QSCRATCH_GENERAL_CFG       0x08u
#define USBH_QSCRATCH_PIPE_UTMI_CLK_SEL (1u << 0)
#define USBH_QSCRATCH_PIPE3_PHYSTATUS_SW (1u << 3)
#define USBH_QSCRATCH_PIPE_UTMI_CLK_DIS (1u << 8)

#define USBH_QSCRATCH_HS_PHY_CTRL       0x10u
#define USBH_QSCRATCH_UTMI_OTG_VBUS_VLD (1u << 20)
#define USBH_QSCRATCH_SW_SESSVLD_SEL    (1u << 28)

#define USBH_QSCRATCH_RAM1_REG          0x28u
#define USBH_QSCRATCH_RAM1_RAM13_EN     (1u << 1)

#define USBH_QSCRATCH_SS_PHY_CTRL       0x30u
#define USBH_QSCRATCH_LANE0_PWR_PRESENT (1u << 24)

#define USBH_QSCRATCH_PWR_EVNT_IRQ_STAT 0x58u

// ============================================================================
// 4. Synopsys DWC3 Global & xHCI Registers (dwc3/core.h, base 0x0a600000)
// ============================================================================

// DWC3 Global registers (offsets relative to USBH_DWC3_GLOBALS_BASE = 0x0a60c000):
#define USBH_DWC3_GSBUSCFG0             0x100u    // 0xc100
#define USBH_DWC3_GSBUSCFG1             0x104u    // 0xc104
#define USBH_DWC3_GRXTHRCFG             0x10cu    // 0xc10c
#define USBH_DWC3_GCTL                  0x110u    // 0xc110
#define USBH_DWC3_GSTS                  0x118u    // 0xc118
#define USBH_DWC3_GUCTL1                0x11cu    // 0xc11c
#define USBH_DWC3_GSNPSID               0x120u    // 0xc120
#define USBH_DWC3_GUCTL                 0x12cu    // 0xc12c
#define USBH_DWC3_GHWPARAMS0            0x140u    // 0xc140
#define USBH_DWC3_GHWPARAMS1            0x144u    // 0xc144
#define USBH_DWC3_GHWPARAMS2            0x148u    // 0xc148
#define USBH_DWC3_GHWPARAMS3            0x14cu    // 0xc14c
#define USBH_DWC3_GUSB2PHYCFG0          0x200u    // 0xc200
#define USBH_DWC3_GUSB3PIPECTL0         0x2c0u    // 0xc2c0
#define USBH_DWC3_GFLADJ                0x630u    // 0xc630

#define USBH_DWC3_GSBUSCFG0_INCRBRST_MASK 0xffu
#define USBH_DWC3_GSBUSCFG0_DEFAULT_HOST 0x0eu    // INCR4 | INCR8 | INCR16
#define USBH_DWC3_GSBUSCFG1_HOST_INIT   0x00001e00u  // pipa UsbConfigDxe SynopsysInitHostConfig
#define USBH_DWC3_GRXTHRCFG_HOST_INIT   0x04630000u  // pipa UsbConfigDxe SynopsysInitHostConfig

#define USBH_DWC3_GCTL_DSBLCLKGTNG      (1u << 0)
#define USBH_DWC3_GCTL_U2EXIT_LFPS      (1u << 2)
#define USBH_DWC3_GCTL_CORESOFTRESET    (1u << 11)
#define USBH_DWC3_GCTL_PRTCAP_SHIFT     12u
#define USBH_DWC3_GCTL_PRTCAP_MASK      (3u << 12)
#define USBH_DWC3_GCTL_PRTCAP_HOST      1u
#define USBH_DWC3_GCTL_PRTCAP_DEVICE    2u
#define USBH_DWC3_GCTL_PRTCAP_OTG       3u
#define USBH_DWC3_GCTL_U2RSTECN         (1u << 16)

#define USBH_DWC3_GSTS_CURMOD_MASK      0x3u
#define USBH_DWC3_GSTS_CURMOD_DEVICE    0u
#define USBH_DWC3_GSTS_CURMOD_HOST      1u

#define USBH_DWC3_GUCTL_HOST_IN_AUTORETRY (1u << 14)
#define USBH_DWC3_GUCTL_REFCLKPER_SHIFT 22u
#define USBH_DWC3_GUCTL_REFCLKPER_MASK  (0x3ffu << 22)
#define USBH_DWC3_REF_CLK_HZ            19200000ULL  // sm8250.dtsi mock_utmi / xo = 19.2 MHz (52 ns)

#define USBH_DWC3_GUCTL1_PARK_DIS_HS    (1u << 16)
#define USBH_DWC3_GUCTL1_PARK_DIS_SS    (1u << 17)
#define USBH_DWC3_GUCTL1_IP_GAP_MASK    (0x7u << 21)
#define USBH_DWC3_GUCTL1_IP_GAP_3       (0x3u << 21)
#define USBH_DWC3_GUCTL1_DEV_L1_EXIT_HW (1u << 24)
#define USBH_DWC3_GUCTL1_DEV_DECOUPLE   (1u << 31)

#define USBH_DWC3_GUSB2PHYCFG_PHYIF_SHIFT 3u
#define USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK (1u << 3)
#define USBH_DWC3_GUSB2PHYCFG_ULPI_UTMI (1u << 4)
#define USBH_DWC3_GUSB2PHYCFG_SUSPHY    (1u << 6)
#define USBH_DWC3_GUSB2PHYCFG_ENBLSLPM  (1u << 8)
#define USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_SHIFT 10u
#define USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_MASK (0xfu << 10)
#define USBH_DWC3_USBTRDTIM_8BIT        9u
#define USBH_DWC3_USBTRDTIM_16BIT       5u
#define USBH_DWC3_GUSB2PHYCFG_PHYSOFTRST (1u << 31)

#define USBH_DWC3_GUSB3PIPECTL_SUSPHY   (1u << 17)
#define USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST (1u << 31)

#define USBH_DWC3_GFLADJ_30MHZ_MASK     0x3fu
#define USBH_DWC3_GFLADJ_30MHZ_DEFAULT  0x20u
#define USBH_DWC3_GFLADJ_30MHZ_SDBND_SEL (1u << 7)
#define USBH_DWC3_GFLADJ_REFCLK_FLADJ_SHIFT 8u
#define USBH_DWC3_GFLADJ_REFCLK_FLADJ_MASK (0x3fffu << 8)
#define USBH_DWC3_GFLADJ_REFCLK_LPM_SEL (1u << 23)
#define USBH_DWC3_GFLADJ_240MHZDECR_SHIFT 24u
#define USBH_DWC3_GFLADJ_240MHZDECR_MASK (0x7fu << 24)
#define USBH_DWC3_GFLADJ_240MHZDECR_PLS1 (1u << 31)

// Valid Synopsys DWC3 / DWC3.1 / DWC3.2 ID upper 16 bits (dwc3/core.h & QcomDwc3.cpp):
#define USBH_DWC3_ID_MASK               0xffff0000u
#define USBH_DWC3_ID_DWC3               0x55330000u  // "U3"
#define USBH_DWC3_ID_DWC31              0x33310000u  // "31"
#define USBH_DWC3_ID_DWC32              0x33320000u  // "32"

// xHCI Capability & Operational register offsets (xHCI 1.1 Spec, base 0x0a600000):
#define USBH_XHCI_CAPLENGTH_HCIVERSION  0x00u
#define USBH_XHCI_HCSPARAMS1            0x04u
#define USBH_XHCI_HCSPARAMS2            0x08u
#define USBH_XHCI_HCSPARAMS3            0x0cu
#define USBH_XHCI_HCCPARAMS1            0x10u
#define USBH_XHCI_DBOFF                 0x14u
#define USBH_XHCI_RTSOFF                0x18u
#define USBH_XHCI_OP_USBCMD             0x00u
#define USBH_XHCI_OP_USBSTS             0x04u
#define USBH_XHCI_OP_PAGESIZE           0x08u
#define USBH_XHCI_OP_PORTSC_BASE        0x400u
#define USBH_XHCI_OP_PORTSC_STRIDE      0x10u
#define USBH_XHCI_USBCMD_RS             (1u << 0)
#define USBH_XHCI_USBCMD_HCRST          (1u << 1)
#define USBH_XHCI_USBSTS_HCH            (1u << 0)
#define USBH_XHCI_USBSTS_CNR            (1u << 11)
#define USBH_XHCI_PORTSC_CCS            (1u << 0)
#define USBH_XHCI_PORTSC_PED            (1u << 1)
#define USBH_XHCI_PORTSC_PLS_SHIFT      5u
#define USBH_XHCI_PORTSC_PLS_MASK       0xfu
#define USBH_XHCI_PORTSC_PP             (1u << 9)
#define USBH_XHCI_PORTSC_SPEED_SHIFT    10u
#define USBH_XHCI_PORTSC_SPEED_MASK     0xfu

// ============================================================================
// 5. QUSB2 SNPS Femto v2 HS PHY Registers (phy-qcom-snps-femto-v2.c, 0x088e3000)
// ============================================================================

#define USBH_HS_UTMI_CTRL0              0x3cu
#define USBH_HS_UTMI_CTRL0_SLEEPM       (1u << 0)
#define USBH_HS_UTMI_CTRL1              0x40u
#define USBH_HS_UTMI_CTRL5              0x50u
#define USBH_HS_UTMI_CTRL5_SLEEP        (1u << 0)
#define USBH_HS_UTMI_CTRL5_POR          (1u << 1)
#define USBH_HS_CTRL_COMMON0            0x54u
#define USBH_HS_CTRL_COMMON0_LOW_MASK   0x3u
#define USBH_HS_CTRL_COMMON0_SIDDQ      (1u << 2)
#define USBH_HS_CTRL_COMMON0_RETENABLEN (1u << 3)
#define USBH_HS_CTRL_COMMON0_FSEL_MASK  (0x7u << 4)
#define USBH_HS_CTRL_COMMON1            0x58u
#define USBH_HS_CTRL_COMMON1_VBUSVLDEXTSEL0 (1u << 4)
#define USBH_HS_CTRL_COMMON1_PLLBTUNE   (1u << 5)
#define USBH_HS_CTRL_COMMON2            0x5cu
#define USBH_HS_CTRL_COMMON2_VREGBYPASS (1u << 0)
#define USBH_HS_CTRL1                   0x60u
#define USBH_HS_CTRL1_VBUSVLDEXT0       (1u << 0)
#define USBH_HS_CTRL2                   0x64u
#define USBH_HS_CTRL2_AUTO_RESUME       (1u << 0)
#define USBH_HS_CTRL2_SUSPEND_N         (1u << 2)
#define USBH_HS_CTRL2_SUSPEND_N_SEL     (1u << 3)
#define USBH_HS_OVERRIDE_X0             0x6cu
#define USBH_HS_OVERRIDE_X1             0x70u
#define USBH_HS_OVERRIDE_X2             0x74u
#define USBH_HS_OVERRIDE_X3             0x78u
#define USBH_HS_MISC_REG0               0x80u
#define USBH_HS_MISC_REG0_CLEAR_MASK    0xffu
#define USBH_HS_MISC_REG1               0x84u
#define USBH_HS_MISC_REG1_CLEAR_MASK    ((1u << 4) | (1u << 6))
#define USBH_HS_CFG0                    0x94u
#define USBH_HS_CFG0_CMN_CTRL_OVRD_EN   (1u << 1)
#define USBH_HS_REFCLK_CTRL             0xa0u
#define USBH_HS_REFCLK_SEL_MASK         0x3u
#define USBH_HS_REFCLK_SEL_DEFAULT      0x2u
#define USBH_HS_PHY_CTRL_COMMON3        0xb4u
#define USBH_HS_PHY_CTRL_COMMON3_BIT0   (1u << 0)

// pipa.dts hsphy@88e3000 qcom,param-override-seq = <0x67 0x6c 0xc8 0x70 0x73 0x74>
// (and global host-mode override qcom,global-param-override-seq = <0xfb 0x6c 0xc8 0x70 0x73 0x74>).
#define USBH_PIPA_HS_OVRD_X0_HOST       0xfbu
#define USBH_PIPA_HS_OVRD_X0_DEV        0x67u
#define USBH_PIPA_HS_OVRD_X1            0xc8u
#define USBH_PIPA_HS_OVRD_X2            0x73u

// ============================================================================
// 6. QMP USB3/DP Combo PHY Registers (phy-qcom-qmp-combo.c, 0x088e8000)
// ============================================================================

// qmp_combo_offsets_v3 (sm8250_usb3dpphy_cfg):
#define USBH_QMP_COM_OFF                0x0000u
#define USBH_QMP_USB3_SERDES_OFF        0x1000u
#define USBH_QMP_TXA_OFF                0x1200u
#define USBH_QMP_RXA_OFF                0x1400u
#define USBH_QMP_TXB_OFF                0x1600u
#define USBH_QMP_RXB_OFF                0x1800u
#define USBH_QMP_USB3_PCS_MISC_OFF      0x1a00u
#define USBH_QMP_USB3_PCS_OFF           0x1c00u
#define USBH_QMP_USB3_PCS_USB_OFF       0x1f00u

// phy-qcom-qmp-dp-com-v3.h (offsets relative to USBH_QMP_COM_OFF = 0x0000):
#define USBH_QMP_DP_COM_PHY_MODE_CTRL   0x0000u
#define USBH_QMP_DP_COM_SW_RESET        0x0004u
#define USBH_QMP_DP_COM_POWER_DOWN_CTRL 0x0008u
#define USBH_QMP_DP_COM_SWI_CTRL        0x000cu
#define USBH_QMP_DP_COM_TYPEC_CTRL      0x0010u
#define USBH_QMP_DP_COM_RESET_OVRD_CTRL 0x001cu

#define USBH_QMP_MODE_USB3              (1u << 0)
#define USBH_QMP_MODE_DP                (1u << 1)
#define USBH_QMP_COM_SW_PWRDN           (1u << 0)
#define USBH_QMP_SW_DPPHY_RESET         (1u << 0)
#define USBH_QMP_SW_DPPHY_RESET_MUX     (1u << 1)
#define USBH_QMP_SW_USB3PHY_RESET       (1u << 2)
#define USBH_QMP_SW_USB3PHY_RESET_MUX   (1u << 3)
#define USBH_QMP_TYPEC_PORTSELECT_VAL   (1u << 0)  // 0 = normal (CC1), 1 = reverse (CC2)
#define USBH_QMP_TYPEC_PORTSELECT_MUX   (1u << 1)

// phy-qcom-qmp-pcs-v4.h (offsets relative to USBH_QMP_USB3_PCS_OFF = 0x1c00):
#define USBH_QMP_PCS_SW_RESET           (USBH_QMP_USB3_PCS_OFF + 0x000u)  // 0x1c00
#define USBH_QMP_PCS_STATUS1            (USBH_QMP_USB3_PCS_OFF + 0x014u)  // 0x1c14
#define USBH_QMP_PCS_POWER_DOWN_CTRL    (USBH_QMP_USB3_PCS_OFF + 0x040u)  // 0x1c40
#define USBH_QMP_PCS_START_CTRL         (USBH_QMP_USB3_PCS_OFF + 0x044u)  // 0x1c44
#define USBH_QMP_PCS_CLAMP_ENABLE       (USBH_QMP_USB3_PCS_OFF + 0x08cu)  // 0x1c8c

#define USBH_QMP_PCS_SW_RESET_BIT       (1u << 0)
#define USBH_QMP_PCS_PWRDN_BIT          (1u << 0)
#define USBH_QMP_PCS_SERDES_START       (1u << 0)
#define USBH_QMP_PCS_PCS_START          (1u << 1)
#define USBH_QMP_PCS_PHYSTATUS_BUSY     (1u << 6)  // 0 = PHY ready (phy-qcom-qmp.h PHYSTATUS BIT(6))

// ============================================================================
// 7. PM8150B Type-C & VBUS OTG SPMI Registers (USID 2, pm8150b.dtsi & smb5-reg.h)
// ============================================================================

// SPMI PPID = (USID << 8) | (periph_addr >> 8), USID = 2 for PM8150B:
#define USBH_SPMI_PPID_SMB_DCDC         0x211u  // qcom,dcdc@1100 / pm8150b_vbus
#define USBH_SPMI_PPID_SMB_USBIN        0x213u  // qcom,usb@1300
#define USBH_SPMI_PPID_SMB_TYPEC        0x215u  // qcom,typec@1500 / pm8150b_typec

// DCDC OTG 5V VBUS boost (smb5-reg.h, PPID 0x211):
#define USBH_SMB_DCDC_CMD_OTG           0x40u
#define USBH_SMB_DCDC_OTG_EN            (1u << 0)
#define USBH_SMB_DCDC_OTG_ICL_CFG       0x52u
#define USBH_SMB_DCDC_OTG_ICL_MASK      0x1fu
#define USBH_SMB_DCDC_OTG_ICL_DEFAULT   0x1eu  // 1200 mA (PmicDxeLa max OTG current limit)
#define USBH_SMB_DCDC_OTG_CFG           0x53u
#define USBH_SMB_DCDC_OTG_EN_SRC_CFG    (1u << 1)  // 0 = SW CMD_OTG, 1 = HW Type-C

// USBIN status (smb5-reg.h, PPID 0x213):
#define USBH_SMB_USBIN_RT_STS           0x10u
#define USBH_SMB_USBIN_PLUGIN           (1u << 4)

// Type-C status & mode control (qcom_pmic_typec_port.c & smb5-reg.h, PPID 0x215):
#define USBH_SMB_TYPEC_SNK_STATUS       0x06u
#define USBH_SMB_TYPEC_SRC_STATUS       0x08u
#define USBH_SMB_TYPEC_SM_STATE         0x09u
#define USBH_SMB_TYPEC_SM_STATUS        0x0au
#define USBH_SMB_TYPEC_MISC_STATUS      0x0bu
#define USBH_SMB_TYPEC_MODE_CFG         0x44u
#define USBH_SMB_TYPEC_VCONN_CTRL       0x46u

#define USBH_TYPEC_MISC_CC_ATTACHED     (1u << 0)
#define USBH_TYPEC_MISC_CC_ORIENTATION  (1u << 1)  // 0 = CC1 (normal), 1 = CC2 (reverse)
#define USBH_TYPEC_MISC_DEBOUNCE_DONE   (1u << 3)
#define USBH_TYPEC_MISC_VBUS_ERROR      (1u << 4)
#define USBH_TYPEC_MISC_VBUS_DETECT     (1u << 5)
#define USBH_TYPEC_MISC_SNK_SRC_MODE    (1u << 6)  // 0 = Sink (device), 1 = Source (host)

#define USBH_TYPEC_SRC_RD_OPEN          (1u << 3)  // Sink (UFP peripheral) detected on CC
#define USBH_TYPEC_SRC_RD_RA_VCONN      (1u << 2)  // Sink + powered cable (VCONN) detected
#define USBH_TYPEC_SRC_DEBUG_ACCESS     (1u << 4)

#define USBH_TYPEC_MODE_DISABLE_CMD     (1u << 0)
#define USBH_TYPEC_MODE_EN_SNK_ONLY     (1u << 1)
#define USBH_TYPEC_MODE_EN_SRC_ONLY     (1u << 2)
#define USBH_TYPEC_MODE_EN_TRY_SRC      (1u << 3)
#define USBH_TYPEC_MODE_EN_TRY_SNK      (1u << 4)

// ============================================================================
// 8. Complete SM8250 / pipa QMP USB3 Init Table (pipa.dts ssphy@88e8000, 153 entries)
// ============================================================================

struct usbh_reg_val {
    uint16_t offset;
    uint8_t value;
};

// Extracted verbatim from uefi-pipa/Resources/DTBs/pipa.dts ssphy@88e8000 qcom,qmp-phy-init-seq
// and cross-verified against Linux phy-qcom-qmp-combo.c sm8250_usb3dpphy_cfg (SerDes + TxA/RxA + TxB/RxB + PCS + PCS_USB).
static const struct usbh_reg_val kUsbhPipaQmpUsb3InitSeq[] = {
    {0x1010u, 0x01u}, {0x101cu, 0x31u}, {0x1020u, 0x01u}, {0x1024u, 0xdeu}, {0x1028u, 0x07u}, {0x1030u, 0xdeu},
    {0x1034u, 0x07u}, {0x1050u, 0x0au}, {0x1060u, 0x20u}, {0x1074u, 0x06u}, {0x1078u, 0x06u}, {0x107cu, 0x16u},
    {0x1080u, 0x16u}, {0x1084u, 0x36u}, {0x1088u, 0x36u}, {0x1094u, 0x1au}, {0x10a4u, 0x04u}, {0x10acu, 0x14u},
    {0x10b0u, 0x34u}, {0x10b4u, 0x34u}, {0x10b8u, 0x82u}, {0x10bcu, 0x82u}, {0x10c4u, 0x82u}, {0x10ccu, 0xabu},
    {0x10d0u, 0xeau}, {0x10d4u, 0x02u}, {0x10d8u, 0xabu}, {0x10dcu, 0xeau}, {0x10e0u, 0x02u}, {0x110cu, 0x02u},
    {0x1110u, 0x24u}, {0x1118u, 0x24u}, {0x111cu, 0x02u}, {0x1158u, 0x01u}, {0x116cu, 0x08u}, {0x11acu, 0xcau},
    {0x11b0u, 0x1eu}, {0x11b4u, 0xcau}, {0x11b8u, 0x1eu}, {0x11bcu, 0x11u}, {0x1234u, 0x60u}, {0x1238u, 0x60u},
    {0x123cu, 0x11u}, {0x1240u, 0x02u}, {0x1284u, 0xd5u}, {0x1288u, 0x00u}, {0x129cu, 0x12u}, {0x1304u, 0x40u},
    {0x1408u, 0x09u}, {0x1414u, 0x05u}, {0x1430u, 0x2fu}, {0x1434u, 0x7fu}, {0x143cu, 0xffu}, {0x1440u, 0x0fu},
    {0x1444u, 0x99u}, {0x144cu, 0x08u}, {0x1450u, 0x08u}, {0x1454u, 0x00u}, {0x1458u, 0x04u}, {0x14d4u, 0x54u},
    {0x14d8u, 0x0cu}, {0x14ecu, 0x0fu}, {0x14f0u, 0x4au}, {0x14f4u, 0x0au}, {0x14f8u, 0xc0u}, {0x14fcu, 0x00u},
    {0x1510u, 0x77u}, {0x151cu, 0x04u}, {0x1524u, 0x0eu}, {0x1570u, 0xffu}, {0x1574u, 0x7fu}, {0x1578u, 0x7fu},
    {0x157cu, 0x7fu}, {0x1580u, 0x97u}, {0x1584u, 0xdcu}, {0x1588u, 0xdcu}, {0x158cu, 0x5cu}, {0x1590u, 0x7bu},
    {0x1594u, 0xb4u}, {0x15b4u, 0x04u}, {0x15b8u, 0x38u}, {0x1460u, 0xa0u}, {0x15bcu, 0x0cu}, {0x14dcu, 0x1fu},
    {0x15c4u, 0x10u}, {0x1634u, 0x60u}, {0x1638u, 0x60u}, {0x163cu, 0x11u}, {0x1640u, 0x02u}, {0x1684u, 0xd5u},
    {0x1688u, 0x00u}, {0x169cu, 0x12u}, {0x1704u, 0x54u}, {0x1808u, 0x09u}, {0x1814u, 0x05u}, {0x1830u, 0x2fu},
    {0x1834u, 0x7fu}, {0x183cu, 0xffu}, {0x1840u, 0x0fu}, {0x1844u, 0x99u}, {0x184cu, 0x08u}, {0x1850u, 0x08u},
    {0x1854u, 0x00u}, {0x1858u, 0x04u}, {0x18d4u, 0x54u}, {0x18d8u, 0x0cu}, {0x18ecu, 0x0fu}, {0x18f0u, 0x4au},
    {0x18f4u, 0x0au}, {0x18f8u, 0xc0u}, {0x18fcu, 0x00u}, {0x1910u, 0x77u}, {0x191cu, 0x04u}, {0x1924u, 0x0eu},
    {0x1970u, 0x7fu}, {0x1974u, 0xffu}, {0x1978u, 0x3fu}, {0x197cu, 0x7fu}, {0x1980u, 0xa6u}, {0x1984u, 0xdcu},
    {0x1988u, 0xdcu}, {0x198cu, 0x5cu}, {0x1990u, 0x7bu}, {0x1994u, 0xb4u}, {0x19b4u, 0x04u}, {0x19b8u, 0x38u},
    {0x1860u, 0xa0u}, {0x19bcu, 0x0cu}, {0x18dcu, 0x1fu}, {0x19c4u, 0x10u}, {0x1cc4u, 0xd0u}, {0x1cc8u, 0x07u},
    {0x1cccu, 0x20u}, {0x1cd8u, 0x13u}, {0x1cdcu, 0x21u}, {0x1d88u, 0xa9u}, {0x1db0u, 0x0au}, {0x1dc0u, 0x88u},
    {0x1dc4u, 0x13u}, {0x1dd0u, 0x0cu}, {0x1ddcu, 0x4bu}, {0x1decu, 0x10u}, {0x1f18u, 0xf8u}, {0x1f38u, 0x07u},
    {0x1214u, 0x00u}, {0x1614u, 0x00u}, {0x1308u, 0x2eu}, {0x1708u, 0x2du}, {0x120cu, 0x01u}, {0x160cu, 0x01u},
    {0x1d38u, 0x1fu}, {0x1d6cu, 0x11u}, {0x1d60u, 0x1fu},
};
#define USBH_PIPA_QMP_INIT_COUNT        (sizeof(kUsbhPipaQmpUsb3InitSeq) / sizeof(kUsbhPipaQmpUsb3InitSeq[0]))

// ============================================================================
// 9. Pure Decoding, RCG, Type-C, xHCI, and Staged Bring-Up Logic (Host-Testable)
// ============================================================================

enum usbh_window {
    USBH_WIN_GCC = 0,
    USBH_WIN_QSCRATCH = 1,
    USBH_WIN_DWC3_GLOBALS = 2,
    USBH_WIN_XHCI = 3,
    USBH_WIN_HSPHY = 4,
    USBH_WIN_QMPPHY = 5,
    USBH_WIN_COUNT = 6,
};

enum usbh_typec_role {
    USBH_ROLE_NONE = 0,
    USBH_ROLE_HOST = 1,    // DFP / Source (USB-C peripheral attached: keyboard, mouse, Ethernet, DAC)
    USBH_ROLE_DEVICE = 2,  // UFP / Sink (USB host / charger attached)
};

enum usbh_orientation {
    USBH_ORIENT_NORMAL = 0,   // CC1
    USBH_ORIENT_REVERSE = 1,  // CC2
};

struct usbh_typec_state {
    uint8_t misc_sts;
    uint8_t src_sts;
    uint8_t snk_sts;
    uint8_t otg_cmd;
    uint8_t usbin_sts;
    uint8_t otg_cfg;
    uint8_t mode_cfg;
    int attached;
    enum usbh_orientation orientation;
    enum usbh_typec_role role;
    int vbus_in;
    int vbus_out_enabled;
    int vbus_error;
};

struct usbh_xhci_caps {
    uint8_t cap_length;
    uint16_t hci_version;
    uint8_t max_slots;
    uint16_t max_intrs;
    uint8_t max_ports;
    uint32_t hccparams1;
    int ac64;
    int context_64b;
};

struct usbh_io {
    void *cookie;
    int (*read32)(void *cookie, unsigned window, uint32_t offset, uint32_t *out);
    int (*write32)(void *cookie, unsigned window, uint32_t offset, uint32_t value);
    int (*spmi_read8)(void *cookie, uint16_t ppid, uint8_t reg, uint8_t *out);
    int (*spmi_write8)(void *cookie, uint16_t ppid, uint8_t reg, uint8_t value);
    void (*delay_us)(void *cookie, unsigned us);  // may be NULL in host tests
};

struct usbh_snapshot {
    uint32_t gdscr;
    uint32_t cbcr_master;
    uint32_t cbcr_sleep;
    uint32_t cbcr_utmi;
    uint32_t cbcr_aux;
    uint32_t cbcr_com_aux;
    uint32_t cbcr_pipe;
    uint32_t cbcr_cfg_noc;
    uint32_t cbcr_aggre;
    uint32_t cbcr_clkref;
    uint32_t master_rcg_cfg;
    uint32_t utmi_rcg_cfg;
    uint32_t qscratch_general;
    uint32_t qscratch_hs_ctrl;
    uint32_t qscratch_ss_ctrl;
    struct usbh_typec_state typec;
};

struct usbh_dwc3_regs {
    uint32_t gsbuscfg0;
    uint32_t gsbuscfg1;
    uint32_t grxthrcfg;
    uint32_t gctl;
    uint32_t guctl;
    uint32_t guctl1;
    uint32_t gusb2phycfg0;
    uint32_t gusb3pipectl0;
    uint32_t gfladj;
};

struct usbh_bringup_result {
    unsigned stage_req;
    unsigned stage_done;
    int error;
    int superspeed_ready;
    int utmi_fallback;
    uint32_t dwc3_id;
    uint32_t ghwparams0;
    uint32_t ghwparams1;
    uint32_t ghwparams3;
    uint32_t gctl_after;
    uint32_t gsts_after;
    uint32_t xhci_usbcmd;
    uint32_t xhci_usbsts;
    struct usbh_xhci_caps xhci_caps;
    struct usbh_snapshot snap;
    struct usbh_dwc3_regs dwc3_pre;
    struct usbh_dwc3_regs dwc3_post;
};

// Pure helpers:
static inline int usbh_cbcr_running(uint32_t cbcr) {
    return (cbcr & USBH_CBCR_CLK_OFF) == 0u;
}

static inline int usbh_gdsc_powered(uint32_t gdscr) {
    return (gdscr & USBH_GDSC_PWR_ON) != 0u;
}

// Compute RCG2 CFG register value: hid_div (bits 4:0) = 2*div - 1, src_sel (bits 10:8).
// Example: 200 MHz from 600 MHz GPLL0_MAIN (src=1, div=3) -> hid=5 -> 0x105.
// Example: 19.2 MHz from 19.2 MHz BI_TCXO (src=0, div=1) -> hid=1 -> 0x001.
static inline uint32_t usbh_rcg_cfg_val(unsigned src_sel, unsigned hid_div) {
    return ((src_sel & 7u) << 8) | (hid_div & 0x1fu);
}

static inline uint64_t usbh_rcg_rate_hz(uint32_t cfg) {
    unsigned src = (cfg >> 8) & 7u;
    unsigned hid = cfg & 0x1fu;
    uint64_t parent = 0;
    if (src == USBH_RCG_SRC_BI_TCXO) parent = 19200000ULL;
    else if (src == USBH_RCG_SRC_GPLL0_MAIN) parent = 600000000ULL;
    else if (src == USBH_RCG_SRC_GPLL0_EVEN) parent = 300000000ULL;
    else return 0;
    if (hid <= 1u) return parent;
    return (parent * 2ULL) / (uint64_t)(hid + 1u);
}

static inline int usbh_dwc3_id_valid(uint32_t id) {
    uint32_t family = id & USBH_DWC3_ID_MASK;
    return family == USBH_DWC3_ID_DWC3 || family == USBH_DWC3_ID_DWC31 || family == USBH_DWC3_ID_DWC32;
}

static inline uint32_t usbh_dwc3_gctl_set_host(uint32_t gctl) {
    gctl &= ~USBH_DWC3_GCTL_PRTCAP_MASK;
    gctl |= (USBH_DWC3_GCTL_PRTCAP_HOST << USBH_DWC3_GCTL_PRTCAP_SHIFT);
    gctl |= USBH_DWC3_GCTL_DSBLCLKGTNG | USBH_DWC3_GCTL_U2EXIT_LFPS;
    return gctl;
}

static inline struct usbh_xhci_caps usbh_decode_xhci_caps(uint32_t cap_ver, uint32_t hcsparams1, uint32_t hccparams1) {
    struct usbh_xhci_caps c;
    c.cap_length = (uint8_t)(cap_ver & 0xffu);
    c.hci_version = (uint16_t)((cap_ver >> 16) & 0xffffu);
    c.max_slots = (uint8_t)(hcsparams1 & 0xffu);
    c.max_intrs = (uint16_t)((hcsparams1 >> 8) & 0x7ffu);
    c.max_ports = (uint8_t)((hcsparams1 >> 24) & 0xffu);
    c.hccparams1 = hccparams1;
    c.ac64 = (int)(hccparams1 & 1u);
    c.context_64b = (int)((hccparams1 >> 2) & 1u);
    return c;
}

static inline struct usbh_typec_state usbh_decode_typec(uint8_t misc_sts, uint8_t src_sts, uint8_t snk_sts,
                                                        uint8_t otg_cmd, uint8_t usbin_sts) {
    struct usbh_typec_state st;
    st.misc_sts = misc_sts;
    st.src_sts = src_sts;
    st.snk_sts = snk_sts;
    st.otg_cmd = otg_cmd;
    st.usbin_sts = usbin_sts;
    st.otg_cfg = 0u;
    st.mode_cfg = 0u;
    st.attached = (misc_sts & USBH_TYPEC_MISC_CC_ATTACHED) != 0u;
    st.orientation = (misc_sts & USBH_TYPEC_MISC_CC_ORIENTATION) ? USBH_ORIENT_REVERSE : USBH_ORIENT_NORMAL;
    st.vbus_in = (usbin_sts & USBH_SMB_USBIN_PLUGIN) != 0u;
    st.vbus_out_enabled = (otg_cmd & USBH_SMB_DCDC_OTG_EN) != 0u;
    st.vbus_error = (misc_sts & USBH_TYPEC_MISC_VBUS_ERROR) != 0u;

    if (!st.attached) {
        st.role = USBH_ROLE_NONE;
    } else if ((misc_sts & USBH_TYPEC_MISC_SNK_SRC_MODE) ||
               (src_sts & (USBH_TYPEC_SRC_RD_OPEN | USBH_TYPEC_SRC_RD_RA_VCONN))) {
        // PM8150B is acting as Source (DFP) -> Sink (UFP peripheral) is attached -> USB Host mode.
        st.role = USBH_ROLE_HOST;
    } else if (snk_sts != 0u || st.vbus_in) {
        // PM8150B is acting as Sink (UFP) -> USB Host / charger attached -> USB Device mode.
        st.role = USBH_ROLE_DEVICE;
    } else {
        st.role = USBH_ROLE_NONE;
    }
    return st;
}

// Compute QMP DP_COM_TYPEC_CTRL value for the given CC orientation (phy-qcom-qmp-combo.c qmp_combo_com_init).
static inline uint32_t usbh_qmp_typec_ctrl_val(enum usbh_orientation orient) {
    return USBH_QMP_TYPEC_PORTSELECT_MUX | (orient == USBH_ORIENT_REVERSE ? USBH_QMP_TYPEC_PORTSELECT_VAL : 0u);
}

// True only if TLMM GPIO74 (vbus-disable-gpio) was explicitly driven output-high (`vbus_disable_active`).
static inline int usbh_vbus_gpio_explicitly_disabled(uint32_t ctl, uint32_t io) {
    return ((ctl & USBH_TLMM_OE_BIT) != 0u && (io & USBH_TLMM_OUT_BIT) != 0u) ? 1 : 0;
}

// True if PM8150B Type-C MODE_CFG is locked into SNK-only, SRC-only, or disabled (cannot detect both DRP roles).
static inline int usbh_typec_needs_drp_fix(uint8_t mode_cfg) {
    return (mode_cfg & (USBH_TYPEC_MODE_DISABLE_CMD | USBH_TYPEC_MODE_EN_SNK_ONLY |
                        USBH_TYPEC_MODE_EN_SRC_ONLY)) != 0u ? 1 : 0;
}

// Dual-role Try.SNK value matching pipamainline.dts (`try-power-role = "sink"`) & PmicDxeLa (`0x2ca0`).
static inline uint8_t usbh_typec_drp_val(uint8_t mode_cfg) {
    uint8_t role_mask = (uint8_t)(USBH_TYPEC_MODE_DISABLE_CMD | USBH_TYPEC_MODE_EN_SNK_ONLY |
                                  USBH_TYPEC_MODE_EN_SRC_ONLY | USBH_TYPEC_MODE_EN_TRY_SRC |
                                  USBH_TYPEC_MODE_EN_TRY_SNK);
    return (uint8_t)((mode_cfg & (uint8_t)~role_mask) | USBH_TYPEC_MODE_EN_TRY_SNK);
}

// True when PM8150B DCDC OTG is switched to SW CMD_OTG control and CMD_OTG.OTG_EN is asserted.
static inline int usbh_otg_vbus_hw_on(uint8_t otg_cmd, uint8_t otg_cfg) {
    return ((otg_cmd & USBH_SMB_DCDC_OTG_EN) != 0u &&
            (otg_cfg & USBH_SMB_DCDC_OTG_EN_SRC_CFG) == 0u) ? 1 : 0;
}

// Debounce transient CC detach glitches (e.g. cc=04 with CC_ATTACHED=0, DEBOUNCE_DONE=0) so 5V OTG VBUS is not
// dropped mid-enumeration on a brief Type-C debounce blip.
static inline int usbh_otg_hold_on_glitch(int otg_was_on, const struct usbh_typec_state *tc,
                                          unsigned *detach_streak, unsigned limit) {
    if (!tc) return 0;
    if (tc->role == USBH_ROLE_HOST) {
        if (detach_streak) *detach_streak = 0u;
        return 1;
    }
    if (!otg_was_on || tc->role == USBH_ROLE_DEVICE || tc->vbus_in ||
        (tc->misc_sts & USBH_TYPEC_MISC_DEBOUNCE_DONE)) {
        if (detach_streak) *detach_streak = 0u;
        return 0;
    }
    if (detach_streak && *detach_streak < limit) {
        (*detach_streak)++;
        return 1;
    }
    return 0;
}

// Internal I/O helpers for staged bring-up:
static inline void usbh_delay(const struct usbh_io *io, unsigned us) {
    if (io && io->delay_us) io->delay_us(io->cookie, us);
}

static inline int usbh_rd(const struct usbh_io *io, unsigned win, uint32_t off, uint32_t *out) {
    return io->read32(io->cookie, win, off, out);
}

static inline int usbh_wr(const struct usbh_io *io, unsigned win, uint32_t off, uint32_t val) {
    return io->write32(io->cookie, win, off, val);
}

static inline int usbh_rmw(const struct usbh_io *io, unsigned win, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t cur = 0;
    if (usbh_rd(io, win, off, &cur)) return -1;
    cur = (cur & ~mask) | (val & mask);
    if (usbh_wr(io, win, off, cur)) return -1;
    (void)usbh_rd(io, win, off, &cur);
    return 0;
}

static inline int usbh_enable_cbcr(const struct usbh_io *io, uint32_t off, int check_halt) {
    uint32_t v = 0;
    if (usbh_rd(io, USBH_WIN_GCC, off, &v)) return -1;
    if (!(v & USBH_CBCR_ENABLE)) {
        if (usbh_wr(io, USBH_WIN_GCC, off, v | USBH_CBCR_ENABLE)) return -1;
    }
    if (!check_halt) {
        usbh_delay(io, 10);
        return 0;
    }
    for (unsigned i = 0; i < 200u; ++i) {
        if (usbh_rd(io, USBH_WIN_GCC, off, &v)) return -1;
        if (usbh_cbcr_running(v)) return 0;
        usbh_delay(io, 5);
    }
    return -2;
}

static inline int usbh_configure_rcg(const struct usbh_io *io, uint32_t cmd_rcgr, unsigned src_sel, unsigned hid_div) {
    if (usbh_wr(io, USBH_WIN_GCC, cmd_rcgr + USBH_RCG_CFG_OFF, usbh_rcg_cfg_val(src_sel, hid_div))) return -1;
    uint32_t cmd = 0;
    if (usbh_rd(io, USBH_WIN_GCC, cmd_rcgr + USBH_RCG_CMD_OFF, &cmd)) return -1;
    if (usbh_wr(io, USBH_WIN_GCC, cmd_rcgr + USBH_RCG_CMD_OFF, cmd | USBH_RCG_CMD_UPDATE)) return -1;
    for (unsigned i = 0; i < 200u; ++i) {
        if (usbh_rd(io, USBH_WIN_GCC, cmd_rcgr + USBH_RCG_CMD_OFF, &cmd)) return -1;
        if (!(cmd & USBH_RCG_CMD_UPDATE)) return 0;
        usbh_delay(io, 5);
    }
    return -2;
}

static inline int usbh_pulse_bcr(const struct usbh_io *io, uint32_t bcr_off, unsigned hold_us) {
    if (usbh_wr(io, USBH_WIN_GCC, bcr_off, USBH_BCR_BLK_ARES)) return -1;
    usbh_delay(io, hold_us);
    if (usbh_wr(io, USBH_WIN_GCC, bcr_off, 0u)) return -1;
    usbh_delay(io, 10);
    return 0;
}

// Stage 1: Read-only snapshot of GCC clocks/GDSC, QSCRATCH, and PM8150B Type-C/OTG status.
static inline int usbh_stage1_snapshot(const struct usbh_io *io, struct usbh_snapshot *s) {
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_GDSCR, &s->gdscr)) return -101;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_MASTER_CBCR, &s->cbcr_master)) return -102;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_SLEEP_CBCR, &s->cbcr_sleep)) return -103;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_UTMI_CBCR, &s->cbcr_utmi)) return -104;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_AUX_CBCR, &s->cbcr_aux)) return -105;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_COM_AUX_CBCR, &s->cbcr_com_aux)) return -106;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB3_PRIM_PIPE_CBCR, &s->cbcr_pipe)) return -107;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_CFG_NOC_USB3_AXI_CBCR, &s->cbcr_cfg_noc)) return -108;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_AGGRE_USB3_AXI_CBCR, &s->cbcr_aggre)) return -109;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB3_SEC_CLKREF_EN, &s->cbcr_clkref)) return -110;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_MASTER_CMD_RCGR + USBH_RCG_CFG_OFF, &s->master_rcg_cfg)) return -111;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_MOCK_UTMI_CMD_RCGR + USBH_RCG_CFG_OFF, &s->utmi_rcg_cfg)) return -112;

    if (usbh_gdsc_powered(s->gdscr) && usbh_cbcr_running(s->cbcr_cfg_noc) && usbh_cbcr_running(s->cbcr_master)) {
        (void)usbh_rd(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_GENERAL_CFG, &s->qscratch_general);
        (void)usbh_rd(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_HS_PHY_CTRL, &s->qscratch_hs_ctrl);
        (void)usbh_rd(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_SS_PHY_CTRL, &s->qscratch_ss_ctrl);
    }

    if (io->spmi_read8) {
        uint8_t misc = 0, src = 0, snk = 0, otg = 0, usbin = 0, otg_cfg = 0, mode_cfg = 0;
        if (!io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MISC_STATUS, &misc)) {
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SRC_STATUS, &src);
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_SNK_STATUS, &snk);
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &otg);
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_USBIN, USBH_SMB_USBIN_RT_STS, &usbin);
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, &otg_cfg);
            (void)io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MODE_CFG, &mode_cfg);
            s->typec = usbh_decode_typec(misc, src, snk, otg, usbin);
            s->typec.otg_cfg = otg_cfg;
            s->typec.mode_cfg = mode_cfg;
        }
    }
    return 0;
}

// Stage 2: Enable USB30_PRIM_GDSC, configure SM8250 USB3 RCGs, enable branch clocks, and deassert core reset.
static inline int usbh_stage2_clocks_power(const struct usbh_io *io) {
    uint32_t gdscr = 0;
    if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_GDSCR, &gdscr)) return -201;
    if (!usbh_gdsc_powered(gdscr)) {
        if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_GDSCR, gdscr & ~USBH_GDSC_SW_COLLAPSE)) return -202;
        int ready = 0;
        for (unsigned i = 0; i < 400u; ++i) {
            if (usbh_rd(io, USBH_WIN_GCC, USBH_GCC_USB30_PRIM_GDSCR, &gdscr)) return -203;
            if (usbh_gdsc_powered(gdscr)) { ready = 1; break; }
            usbh_delay(io, 5);
        }
        if (!ready) return -204;
    }

    // sm8250.dtsi assigned-clock-rates: mock_utmi = 19.2 MHz, master = 200 MHz; phy_aux = 19.2 MHz.
    if (usbh_configure_rcg(io, USBH_GCC_MASTER_CMD_RCGR, USBH_RCG_SRC_GPLL0_MAIN, 5u)) return -205;
    if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_MOCK_UTMI_POSTDIV, 0u)) return -206;
    if (usbh_configure_rcg(io, USBH_GCC_MOCK_UTMI_CMD_RCGR, USBH_RCG_SRC_BI_TCXO, 1u)) return -207;
    if (usbh_configure_rcg(io, USBH_GCC_PHY_AUX_CMD_RCGR, USBH_RCG_SRC_BI_TCXO, 1u)) return -208;

    if (usbh_enable_cbcr(io, USBH_GCC_USB3_SEC_CLKREF_EN, 1)) return -209;
    if (usbh_enable_cbcr(io, USBH_GCC_CFG_NOC_USB3_AXI_CBCR, 1)) return -210;
    if (usbh_enable_cbcr(io, USBH_GCC_AGGRE_USB3_AXI_CBCR, 1)) return -211;
    if (usbh_enable_cbcr(io, USBH_GCC_USB30_PRIM_MASTER_CBCR, 1)) return -212;
    if (usbh_enable_cbcr(io, USBH_GCC_USB30_PRIM_SLEEP_CBCR, 1)) return -213;
    if (usbh_enable_cbcr(io, USBH_GCC_USB30_PRIM_UTMI_CBCR, 1)) return -214;
    if (usbh_enable_cbcr(io, USBH_GCC_USB3_PRIM_AUX_CBCR, 1)) return -215;
    if (usbh_enable_cbcr(io, USBH_GCC_USB3_PRIM_COM_AUX_CBCR, 1)) return -216;
    // PIPE clock is BRANCH_HALT_DELAY until QMP PHY outputs pipe clock.
    if (usbh_enable_cbcr(io, USBH_GCC_USB3_PRIM_PIPE_CBCR, 0)) return -217;

    // Pulse controller BCR cleanly to reset DWC3/QSCRATCH state before PHY bring-up.
    if (usbh_pulse_bcr(io, USBH_GCC_USB30_PRIM_BCR, 100u)) return -218;
    return 0;
}

// Stage 3a: Initialize SM8250 QUSB2 SNPS Femto v2 HS PHY (exact sequence of phy-qcom-snps-femto-v2.c + pipa UsbConfigDxe).
static inline int usbh_init_hsphy(const struct usbh_io *io, int host_tuning) {
    if (usbh_pulse_bcr(io, USBH_GCC_QUSB2PHY_PRIM_BCR, 120u)) return -301;

    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CFG0, USBH_HS_CFG0_CMN_CTRL_OVRD_EN, USBH_HS_CFG0_CMN_CTRL_OVRD_EN)) return -302;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_UTMI_CTRL5, USBH_HS_UTMI_CTRL5_POR, USBH_HS_UTMI_CTRL5_POR)) return -303;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL_COMMON0, USBH_HS_CTRL_COMMON0_FSEL_MASK, 0u)) return -304;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL_COMMON1, USBH_HS_CTRL_COMMON1_PLLBTUNE, USBH_HS_CTRL_COMMON1_PLLBTUNE)) return -305;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_REFCLK_CTRL, USBH_HS_REFCLK_SEL_MASK, USBH_HS_REFCLK_SEL_DEFAULT)) return -306;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL_COMMON1, USBH_HS_CTRL_COMMON1_VBUSVLDEXTSEL0, USBH_HS_CTRL_COMMON1_VBUSVLDEXTSEL0)) return -307;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL1, USBH_HS_CTRL1_VBUSVLDEXT0, USBH_HS_CTRL1_VBUSVLDEXT0)) return -308;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_PHY_CTRL_COMMON3, USBH_HS_PHY_CTRL_COMMON3_BIT0, 0u)) return -309;

    // Apply Xiaomi Pad 6 (pipa.dts) HS PHY tuning overrides:
    uint32_t ovrd_x0 = host_tuning ? USBH_PIPA_HS_OVRD_X0_HOST : USBH_PIPA_HS_OVRD_X0_DEV;
    if (usbh_wr(io, USBH_WIN_HSPHY, USBH_HS_OVERRIDE_X0, ovrd_x0)) return -310;
    if (usbh_wr(io, USBH_WIN_HSPHY, USBH_HS_OVERRIDE_X1, USBH_PIPA_HS_OVRD_X1)) return -311;
    if (usbh_wr(io, USBH_WIN_HSPHY, USBH_HS_OVERRIDE_X2, USBH_PIPA_HS_OVRD_X2)) return -312;

    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL_COMMON2, USBH_HS_CTRL_COMMON2_VREGBYPASS, USBH_HS_CTRL_COMMON2_VREGBYPASS)) return -313;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_UTMI_CTRL5, USBH_HS_UTMI_CTRL5_SLEEP, 0u)) return -314;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_MISC_REG1, USBH_HS_MISC_REG1_CLEAR_MASK, 0u)) return -315;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL_COMMON0,
                 USBH_HS_CTRL_COMMON0_LOW_MASK | USBH_HS_CTRL_COMMON0_SIDDQ | USBH_HS_CTRL_COMMON0_RETENABLEN,
                 USBH_HS_CTRL_COMMON0_RETENABLEN)) return -316;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_MISC_REG0, USBH_HS_MISC_REG0_CLEAR_MASK, 0u)) return -317;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL2, USBH_HS_CTRL2_SUSPEND_N_SEL | USBH_HS_CTRL2_SUSPEND_N,
                 USBH_HS_CTRL2_SUSPEND_N_SEL | USBH_HS_CTRL2_SUSPEND_N)) return -318;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_UTMI_CTRL0, USBH_HS_UTMI_CTRL0_SLEEPM, USBH_HS_UTMI_CTRL0_SLEEPM)) return -319;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_UTMI_CTRL5, USBH_HS_UTMI_CTRL5_POR, 0u)) return -320;
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CTRL2, USBH_HS_CTRL2_SUSPEND_N_SEL, 0u)) return -321;
    usbh_delay(io, 20u);
    if (usbh_rmw(io, USBH_WIN_HSPHY, USBH_HS_CFG0, USBH_HS_CFG0_CMN_CTRL_OVRD_EN, 0u)) return -322;
    usbh_delay(io, 20u);
    usbh_delay(io, 1000u);
    return 0;
}

// Stage 3b: Initialize SM8250 QMP USB3/DP Combo PHY in USB3-only mode (phy-qcom-qmp-combo.c + pipa.dts table).
// Returns 0 if SuperSpeed PHY locked (PHYSTATUS == 0), or negative error (caller falls back to UTMI-only HS mode).
static inline int usbh_init_qmp_usb3(const struct usbh_io *io, enum usbh_orientation orient) {
    // Assert both common + phy resets, then release (sm8250.dtsi usb_1_qmpphy resets).
    if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_USB3_PHY_PRIM_BCR, USBH_BCR_BLK_ARES)) return -330;
    if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_USB3_DP_PHY_PRIM_BCR, USBH_BCR_BLK_ARES)) return -331;
    usbh_delay(io, 100u);
    if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_USB3_DP_PHY_PRIM_BCR, 0u)) return -332;
    if (usbh_wr(io, USBH_WIN_GCC, USBH_GCC_USB3_PHY_PRIM_BCR, 0u)) return -333;
    usbh_delay(io, 50u);

    // qmp_combo_com_init(): power up COM block, assert reset overrides, set CC orientation, enable USB3 mode, deassert USB3 reset.
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_POWER_DOWN_CTRL, USBH_QMP_COM_SW_PWRDN, USBH_QMP_COM_SW_PWRDN)) return -334;
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_RESET_OVRD_CTRL,
                 USBH_QMP_SW_DPPHY_RESET | USBH_QMP_SW_DPPHY_RESET_MUX |
                 USBH_QMP_SW_USB3PHY_RESET | USBH_QMP_SW_USB3PHY_RESET_MUX,
                 USBH_QMP_SW_DPPHY_RESET | USBH_QMP_SW_DPPHY_RESET_MUX |
                 USBH_QMP_SW_USB3PHY_RESET | USBH_QMP_SW_USB3PHY_RESET_MUX)) return -335;
    if (usbh_wr(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_TYPEC_CTRL, usbh_qmp_typec_ctrl_val(orient))) return -336;
    // Match Linux v6.6 phy-qcom-qmp-combo.c qmp_combo_com_init(): USB3|DP mode, release both resets, clear SWI_CTRL.
    if (usbh_wr(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_PHY_MODE_CTRL, USBH_QMP_MODE_USB3 | USBH_QMP_MODE_DP)) return -337;
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_RESET_OVRD_CTRL,
                 USBH_QMP_SW_DPPHY_RESET | USBH_QMP_SW_DPPHY_RESET_MUX |
                 USBH_QMP_SW_USB3PHY_RESET | USBH_QMP_SW_USB3PHY_RESET_MUX, 0u)) return -338;
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_SWI_CTRL, 0x03u, 0u)) return -338;
    if (usbh_wr(io, USBH_WIN_QMPPHY, USBH_QMP_DP_COM_SW_RESET, 0u)) return -339;
    if (usbh_wr(io, USBH_WIN_QMPPHY, USBH_QMP_PCS_POWER_DOWN_CTRL, USBH_QMP_PCS_PWRDN_BIT)) return -340;

    // Program all 153 verified SerDes / Tx / Rx / PCS / PCS_USB registers from pipa.dts.
    for (size_t i = 0; i < USBH_PIPA_QMP_INIT_COUNT; ++i) {
        if (usbh_wr(io, USBH_WIN_QMPPHY, kUsbhPipaQmpUsb3InitSeq[i].offset, kUsbhPipaQmpUsb3InitSeq[i].value))
            return -341;
    }

    usbh_delay(io, 20u);
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_PCS_SW_RESET, USBH_QMP_PCS_SW_RESET_BIT, 0u)) return -342;
    if (usbh_rmw(io, USBH_WIN_QMPPHY, USBH_QMP_PCS_START_CTRL,
                 USBH_QMP_PCS_SERDES_START | USBH_QMP_PCS_PCS_START,
                 USBH_QMP_PCS_SERDES_START | USBH_QMP_PCS_PCS_START)) return -343;

    for (unsigned i = 0; i < 50u; ++i) {
        uint32_t st = 0;
        if (usbh_rd(io, USBH_WIN_QMPPHY, USBH_QMP_PCS_STATUS1, &st)) return -344;
        if (!(st & USBH_QMP_PCS_PHYSTATUS_BUSY)) return 0;
        usbh_delay(io, 200u);
    }
    return -345;  // PHYSTATUS timeout -> caller selects UTMI clock fallback
}

// xHCI 1.2 §5.4.8 PORTSC RW1C change bits (CSC..CEC, bits 23:17) and safe-write helpers.
// Mask 0x80ff0012u clears WPR(31), RW1C(23:17), LWS(16), PR(4), and PED(1, RW1CS - writing 1 disables port!).
#define USBH_XHCI_PORTSC_W1C_MASK       0x00fe0000u
#define USBH_XHCI_PORTSC_CEC_PLC_MASK   0x00c00000u
#define USBH_XHCI_PORTSC_CSC_BIT        (1u << 17)
#define USBH_XHCI_PORTSC_WPR_BIT        (1u << 31)
#define USBH_XHCI_PORTSC_PRESERVE_MASK  (~0x80ff0012u)

static inline uint32_t usbh_xhci_portsc_clear_w1c(uint32_t portsc, uint32_t w1c_bits) {
    return (portsc & USBH_XHCI_PORTSC_PRESERVE_MASK) | (w1c_bits & USBH_XHCI_PORTSC_W1C_MASK);
}

static inline uint32_t usbh_xhci_portsc_warm_reset(uint32_t portsc) {
    return (portsc & USBH_XHCI_PORTSC_PRESERVE_MASK) | USBH_XHCI_PORTSC_WPR_BIT;
}

// xHCI 1.2 §4.15.1.2: USB3 SuperSpeed U3 (PLS=3) -> U0 (PLS=0) resume value:
// Clear WPR(31), RW1C(23:17), LWS(16), PLS(8:5), PR(4), PED(1), then set LWS=1 (bit 16) with PLS=0 (U0).
static inline uint32_t usbh_xhci_portsc_usb3_u3_resume(uint32_t portsc) {
    return (portsc & ~0x80ff01f2u) | (1u << 16);
}

// Classify an xHCI Transfer Ring TRB for non-coherent DMA cache maintenance on SM8250 DWC3.
// Returns:
//   0 = skip (no external DRAM buffer: Setup/Status/No-Op/EventData/IDT=1/len=0)
//   1 = data TRB (Normal=1, Data Stage=3, Isoch=5) -> *out_len in [1..65536], *out_is_in (1=Device->CPU, 0=CPU->Device)
//   2 = Link TRB (type=6) -> caller may follow next ring segment pointer
// Parade PS5169 USB-C 3.2 Redriver on SM8250 QUPv3 Wrapper 2 SE3 (i2c17 @ 0x0088c000, addr 0x28, GPIO 69).
// Matches sm8250.dtsi (qup_i2c17_default: GPIO 52/53 SOUTH func 1), gcc-sm8250.c (wrap2_s3 bit 7, halt 0x1e39c),
// and UniXNU/QcomDwc3.cpp retimerApplyModeLocked (USB3-only mode: 0x40 = 0xc0 normal / 0xd0 reverse, 0xa0 = 0x02, 0xa1 = 0x00).
#define USBH_I2C17_BASE                 0x0088c000ULL
#define USBH_I2C17_SIZE                 0x00004000ULL
#define USBH_GCC_WRAP2_VOTE             0x52010u
#define USBH_VOTE_WRAP2_I2C17_ALL       ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 7))
#define USBH_HALT_WRAP2_M_AHB           0x1e004u
#define USBH_HALT_WRAP2_S_AHB           0x1e008u
#define USBH_HALT_WRAP2_S3              0x1e39cu
#define USBH_HALT_WRAP2_CORE            0x23270u
#define USBH_GPIO_I2C17_SDA             52u
#define USBH_GPIO_I2C17_SCL             53u
#define USBH_GPIO_PS5169_EN             69u
#define USBH_PS5169_I2C_ADDR            0x28u
#define USBH_PS5169_REG_MODE            0x40u
#define USBH_PS5169_REG_AUX             0xa0u
#define USBH_PS5169_REG_HPD             0xa1u
#define USBH_PS5169_REG_CHIP_ID_LO      0xacu
#define USBH_PS5169_REG_CHIP_ID_HI      0xadu

static inline uint8_t usbh_ps5169_mode_reg(enum usbh_orientation orient) {
    return (orient == USBH_ORIENT_REVERSE) ? 0xd0u : 0xc0u;
}

static inline int usbh_xhci_trb_cache_op(uint32_t dci, uint32_t trb_w2, uint32_t trb_w3,
                                         uint32_t *out_len, int *out_is_in) {
    uint32_t trb_type = (trb_w3 >> 10) & 0x3fu;
    if (trb_type == 6u) {
        if (out_len) *out_len = 0u;
        if (out_is_in) *out_is_in = 0;
        return 2;
    }
    if (trb_type != 1u && trb_type != 3u && trb_type != 5u) return 0;
    if ((trb_w3 & (1u << 6)) != 0u) return 0;  // IDT=1: immediate data inline in TRB
    uint32_t len = trb_w2 & 0x1ffffu;
    if (len == 0u) return 0;
    if (len > 0x10000u) len = 0x10000u;        // xHCI 1.2 §6.4.1.1 max 64 KiB per TRB
    int is_in = (trb_type == 3u) ? (((trb_w3 >> 16) & 1u) != 0u)
                                 : ((dci >= 2u) && ((dci & 1u) != 0u));
    if (out_len) *out_len = len;
    if (out_is_in) *out_is_in = is_in;
    return 1;
}

// Live Type-C CC1<->CC2 orientation switch (matches Linux v6.6 qmp_combo_typec_switch_set):
// SM8250 QMP v4 only latches DP_COM_TYPEC_CTRL during a full QMP COM/PCS reset + re-init.
// Pulse GUSB3PIPECTL0.PHYSOFTRST and release it BEFORE polling PCS_STATUS1.PHYSTATUS,
// because holding PHYSOFTRST=1 across usbh_init_qmp_usb3 keeps PHYSTATUS busy (-345).
static inline int usbh_reinit_qmp_orientation(const struct usbh_io *io, enum usbh_orientation orient) {
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0,
                 USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST, USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST)) return -346;
    usbh_delay(io, 100u);
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0,
                 USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST | USBH_DWC3_GUSB3PIPECTL_SUSPHY, 0u)) return -347;
    usbh_delay(io, 50u);
    return usbh_init_qmp_usb3(io, orient);
}

// QSCRATCH UTMI clock fallback (dwc3-qcom.c dwc3_qcom_select_utmi_clk): lets HS/FS/LS USB 2.0 work even without QMP PIPE clock.
static inline int usbh_select_utmi_fallback(const struct usbh_io *io) {
    if (usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_GENERAL_CFG,
                 USBH_QSCRATCH_PIPE_UTMI_CLK_DIS, USBH_QSCRATCH_PIPE_UTMI_CLK_DIS)) return -350;
    usbh_delay(io, 100u);
    if (usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_GENERAL_CFG,
                 USBH_QSCRATCH_PIPE_UTMI_CLK_SEL | USBH_QSCRATCH_PIPE3_PHYSTATUS_SW,
                 USBH_QSCRATCH_PIPE_UTMI_CLK_SEL | USBH_QSCRATCH_PIPE3_PHYSTATUS_SW)) return -351;
    usbh_delay(io, 100u);
    if (usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_GENERAL_CFG,
                 USBH_QSCRATCH_PIPE_UTMI_CLK_DIS, 0u)) return -352;
    return 0;
}

// Ensure PM8150B Type-C port mode is DRP Try.SNK if left in Sink-only, Source-only, or Disabled by bootloader/fastboot.
static inline int usbh_ensure_typec_drp(const struct usbh_io *io, int *changed, uint8_t *old_mode, uint8_t *new_mode) {
    if (changed) *changed = 0;
    if (!io || !io->spmi_read8 || !io->spmi_write8) return -1;
    uint8_t cur = 0;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MODE_CFG, &cur)) return -441;
    if (old_mode) *old_mode = cur;
    if (new_mode) *new_mode = cur;
    if (!usbh_typec_needs_drp_fix(cur)) return 0;

    uint8_t want = usbh_typec_drp_val(cur);
    if (io->spmi_write8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MODE_CFG, want)) return -442;
    usbh_delay(io, 5000u);
    uint8_t rb = 0;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_TYPEC, USBH_SMB_TYPEC_MODE_CFG, &rb)) return -443;
    if (new_mode) *new_mode = rb;
    if (changed) *changed = 1;
    return usbh_typec_needs_drp_fix(rb) ? -444 : 0;
}

// Enable or disable PM8150B 5V OTG VBUS boost following pipa PmicDxeLa (`pm_schg_otg_enable` 0x22e08):
// 1) clear OTG_CFG.OTG_EN_SRC_CFG (0x211:0x53 bit 1 = 0 -> SW CMD_OTG control),
// 2) ensure non-zero OTG_ICL_CFG (0x211:0x52) when enabling,
// 3) RMW CMD_OTG.OTG_EN (0x211:0x40 bit 0) and verify readback.
static inline int usbh_set_otg_vbus(const struct usbh_io *io, int enable) {
    if (!io || !io->spmi_read8 || !io->spmi_write8) return -1;

    uint8_t otg_cfg = 0;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, &otg_cfg)) return -451;
    if ((otg_cfg & USBH_SMB_DCDC_OTG_EN_SRC_CFG) != 0u) {
        uint8_t sw_cfg = (uint8_t)(otg_cfg & (uint8_t)~USBH_SMB_DCDC_OTG_EN_SRC_CFG);
        if (io->spmi_write8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, sw_cfg)) return -452;
    }

    if (enable) {
        uint8_t icl = 0;
        if (!io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_ICL_CFG, &icl) &&
            (icl & USBH_SMB_DCDC_OTG_ICL_MASK) < USBH_SMB_DCDC_OTG_ICL_DEFAULT) {
            uint8_t want_icl = (uint8_t)((icl & (uint8_t)~USBH_SMB_DCDC_OTG_ICL_MASK) | USBH_SMB_DCDC_OTG_ICL_DEFAULT);
            if (io->spmi_write8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_ICL_CFG, want_icl)) return -453;
        }
    }

    uint8_t cmd = 0;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &cmd)) return -454;
    uint8_t want_cmd = enable ? (uint8_t)(cmd | USBH_SMB_DCDC_OTG_EN)
                              : (uint8_t)(cmd & (uint8_t)~USBH_SMB_DCDC_OTG_EN);
    if (io->spmi_write8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, want_cmd)) return -455;

    uint8_t rb_cmd = 0, rb_cfg = 0;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_CMD_OTG, &rb_cmd)) return -456;
    if (io->spmi_read8(io->cookie, USBH_SPMI_PPID_SMB_DCDC, USBH_SMB_DCDC_OTG_CFG, &rb_cfg)) return -457;
    return (usbh_otg_vbus_hw_on(rb_cmd, rb_cfg) == (enable ? 1 : 0)) ? 0 : -458;
}

// Compute GSBUSCFG0 for host mode: preserve upper bits (REQINFO) and burst bits from pre-reset if present.
static inline uint32_t usbh_dwc3_gsbuscfg0_host(uint32_t pre_cfg0, uint32_t cur_cfg0) {
    uint32_t burst = pre_cfg0 & USBH_DWC3_GSBUSCFG0_INCRBRST_MASK;
    if (!burst) burst = cur_cfg0 & USBH_DWC3_GSBUSCFG0_INCRBRST_MASK;
    if (!burst) burst = USBH_DWC3_GSBUSCFG0_DEFAULT_HOST;
    uint32_t upper = pre_cfg0 & ~USBH_DWC3_GSBUSCFG0_INCRBRST_MASK;
    if (!upper) upper = cur_cfg0 & ~USBH_DWC3_GSBUSCFG0_INCRBRST_MASK;
    return upper | burst;
}

// Compute GUCTL with REFCLKPER set to floor(1e9 / ref_clk_hz) (52 ns for 19.2 MHz on SM8250)
// and HOST_IN_AUTORETRY enabled so DWC3 retries IN transfers instead of stalling control/bulk pipes.
static inline uint32_t usbh_dwc3_guctl_host(uint32_t pre_guctl, uint32_t cur_guctl, uint64_t ref_clk_hz) {
    uint32_t base = (pre_guctl != 0u) ? pre_guctl : cur_guctl;
    uint32_t period_ns = ref_clk_hz ? (uint32_t)(1000000000ULL / ref_clk_hz) : 52u;
    return (base & ~USBH_DWC3_GUCTL_REFCLKPER_MASK) |
           USBH_DWC3_GUCTL_HOST_IN_AUTORETRY |
           ((period_ns & 0x3ffu) << USBH_DWC3_GUCTL_REFCLKPER_SHIFT);
}

// Compute GFLADJ matching Linux dwc3_ref_clk_period() + dwc3_frame_length_adjustment(0x20):
// For 19.2 MHz (period=52 ns): REFCLK_FLADJ=200 (0xc800), REFCLK_LPM_SEL=1, 240MHZDECR=12, PLS1=1 -> 0x8c80c8a0.
static inline uint32_t usbh_dwc3_gfladj_host(uint32_t pre_gfladj, uint32_t cur_gfladj, uint64_t ref_clk_hz) {
    uint32_t fladj_30m = pre_gfladj & USBH_DWC3_GFLADJ_30MHZ_MASK;
    if (!fladj_30m) fladj_30m = cur_gfladj & USBH_DWC3_GFLADJ_30MHZ_MASK;
    if (!fladj_30m) fladj_30m = USBH_DWC3_GFLADJ_30MHZ_DEFAULT;
    if (!ref_clk_hz) ref_clk_hz = USBH_DWC3_REF_CLK_HZ;

    uint64_t period = 1000000000ULL / ref_clk_hz;
    if (!period) period = 1ULL;
    uint64_t fladj_ref = (125000ULL * 1000000000ULL) / (ref_clk_hz * period);
    fladj_ref = (fladj_ref >= 125000ULL) ? (fladj_ref - 125000ULL) : 0ULL;
    uint64_t decr = 480000000ULL / ref_clk_hz;

    return fladj_30m | USBH_DWC3_GFLADJ_30MHZ_SDBND_SEL |
           (((uint32_t)fladj_ref << USBH_DWC3_GFLADJ_REFCLK_FLADJ_SHIFT) & USBH_DWC3_GFLADJ_REFCLK_FLADJ_MASK) |
           USBH_DWC3_GFLADJ_REFCLK_LPM_SEL |
           ((((uint32_t)(decr >> 1)) << USBH_DWC3_GFLADJ_240MHZDECR_SHIFT) & USBH_DWC3_GFLADJ_240MHZDECR_MASK) |
           ((decr & 1ULL) ? USBH_DWC3_GFLADJ_240MHZDECR_PLS1 : 0u);
}

// Compute GUSB2PHYCFG0 for host mode: UTMI (ULPI_UTMI=0), clear SUSPHY & ENBLSLPM, keep PHYIF & match USBTRDTIM (5 vs 9).
static inline uint32_t usbh_dwc3_gusb2phycfg_host(uint32_t pre_phycfg, uint32_t cur_phycfg) {
    uint32_t phyif = (pre_phycfg & USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK) ? 1u
                     : ((cur_phycfg & USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK) ? 1u : 0u);
    uint32_t trdtim = phyif ? USBH_DWC3_USBTRDTIM_16BIT : USBH_DWC3_USBTRDTIM_8BIT;
    uint32_t clear = USBH_DWC3_GUSB2PHYCFG_SUSPHY | USBH_DWC3_GUSB2PHYCFG_ENBLSLPM |
                     USBH_DWC3_GUSB2PHYCFG_ULPI_UTMI | USBH_DWC3_GUSB2PHYCFG_PHYIF_MASK |
                     USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_MASK;
    return (cur_phycfg & ~clear) |
           (phyif << USBH_DWC3_GUSB2PHYCFG_PHYIF_SHIFT) |
           (trdtim << USBH_DWC3_GUSB2PHYCFG_USBTRDTIM_SHIFT);
}

static inline void usbh_dwc3_snapshot_regs(const struct usbh_io *io, struct usbh_dwc3_regs *out) {
    __builtin_memset(out, 0, sizeof *out);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSBUSCFG0, &out->gsbuscfg0);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSBUSCFG1, &out->gsbuscfg1);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GRXTHRCFG, &out->grxthrcfg);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GCTL, &out->gctl);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUCTL, &out->guctl);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUCTL1, &out->guctl1);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB2PHYCFG0, &out->gusb2phycfg0);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0, &out->gusb3pipectl0);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GFLADJ, &out->gfladj);
}

// Stage 4: Configure DWC3 core into Host (xHCI) mode, apply SM8250 quirks, optionally enable PM8150B 5V OTG VBUS,
// and verify xHCI capability/operational registers.
static inline int usbh_stage4_dwc3_host_init(const struct usbh_io *io, int enable_otg_vbus,
                                             struct usbh_bringup_result *res) {
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSNPSID, &res->dwc3_id)) return -401;
    if (!usbh_dwc3_id_valid(res->dwc3_id)) return -402;
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GHWPARAMS0, &res->ghwparams0);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GHWPARAMS1, &res->ghwparams1);
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GHWPARAMS3, &res->ghwparams3);

    // Snapshot pre-reset DWC3 configuration left by firmware/XBL before CORESOFTRESET resets global registers.
    usbh_dwc3_snapshot_regs(io, &res->dwc3_pre);

    // Clear QSCRATCH device-mode VBUS override and enable QSCRATCH RAM1 (pipa UsbConfigDxe SSUsb1InitCommon).
    (void)usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_SS_PHY_CTRL, USBH_QSCRATCH_LANE0_PWR_PRESENT, 0u);
    (void)usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_HS_PHY_CTRL,
                   USBH_QSCRATCH_UTMI_OTG_VBUS_VLD | USBH_QSCRATCH_SW_SESSVLD_SEL, 0u);
    (void)usbh_rmw(io, USBH_WIN_QSCRATCH, USBH_QSCRATCH_RAM1_REG,
                   USBH_QSCRATCH_RAM1_RAM13_EN, USBH_QSCRATCH_RAM1_RAM13_EN);

    // Core + PHY soft reset sequence (dwc3 core.c dwc3_core_soft_reset):
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GCTL, USBH_DWC3_GCTL_CORESOFTRESET, USBH_DWC3_GCTL_CORESOFTRESET)) return -403;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0, USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST, USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST)) return -404;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB2PHYCFG0, USBH_DWC3_GUSB2PHYCFG_PHYSOFTRST, USBH_DWC3_GUSB2PHYCFG_PHYSOFTRST)) return -405;
    usbh_delay(io, 1000u);
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0, USBH_DWC3_GUSB3PIPECTL_PHYSOFTRST, 0u)) return -406;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB2PHYCFG0, USBH_DWC3_GUSB2PHYCFG_PHYSOFTRST, 0u)) return -407;
    usbh_delay(io, 1000u);
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GCTL, USBH_DWC3_GCTL_CORESOFTRESET, 0u)) return -408;

    // Set PRTCAPDIR = HOST (1) + U2EXIT_LFPS + disable clock gating (pipa.dts + UsbConfigDxe SynopsysInitHostConfig).
    uint32_t gctl = 0;
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GCTL, &gctl)) return -409;
    gctl = usbh_dwc3_gctl_set_host(gctl);
    if (usbh_wr(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GCTL, gctl)) return -410;

    // Restore/program SM8250 19.2 MHz refclk, SOF FLADJ, AXI bursts, and HS UTMI turnaround/PHYIF after reset:
    uint32_t gsbuscfg0 = 0, guctl = 0, gfladj = 0, gusb2phycfg0 = 0;
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSBUSCFG0, &gsbuscfg0)) return -422;
    if (usbh_wr(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSBUSCFG0,
                usbh_dwc3_gsbuscfg0_host(res->dwc3_pre.gsbuscfg0, gsbuscfg0))) return -423;
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUCTL, &guctl)) return -424;
    if (usbh_wr(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUCTL,
                usbh_dwc3_guctl_host(res->dwc3_pre.guctl, guctl, USBH_DWC3_REF_CLK_HZ))) return -425;
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GFLADJ, &gfladj)) return -426;
    if (usbh_wr(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GFLADJ,
                usbh_dwc3_gfladj_host(res->dwc3_pre.gfladj, gfladj, USBH_DWC3_REF_CLK_HZ))) return -427;
    if (usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB2PHYCFG0, &gusb2phycfg0)) return -411;
    if (usbh_wr(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB2PHYCFG0,
                usbh_dwc3_gusb2phycfg_host(res->dwc3_pre.gusb2phycfg0, gusb2phycfg0))) return -411;

    // SM8250 quirks (sm8250.dtsi + pipa UsbConfigDxe SynopsysInitHostConfig / SSUsb1InitCommon):
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSBUSCFG1,
                 USBH_DWC3_GSBUSCFG1_HOST_INIT, USBH_DWC3_GSBUSCFG1_HOST_INIT)) return -420;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GRXTHRCFG,
                 USBH_DWC3_GRXTHRCFG_HOST_INIT, USBH_DWC3_GRXTHRCFG_HOST_INIT)) return -421;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUSB3PIPECTL0,
                 USBH_DWC3_GUSB3PIPECTL_SUSPHY, 0u)) return -412;
    if (usbh_rmw(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GUCTL1,
                 USBH_DWC3_GUCTL1_PARK_DIS_HS | USBH_DWC3_GUCTL1_PARK_DIS_SS |
                 USBH_DWC3_GUCTL1_IP_GAP_MASK | USBH_DWC3_GUCTL1_DEV_L1_EXIT_HW |
                 USBH_DWC3_GUCTL1_DEV_DECOUPLE,
                 USBH_DWC3_GUCTL1_PARK_DIS_HS | USBH_DWC3_GUCTL1_PARK_DIS_SS |
                 USBH_DWC3_GUCTL1_IP_GAP_3 | USBH_DWC3_GUCTL1_DEV_L1_EXIT_HW |
                 USBH_DWC3_GUCTL1_DEV_DECOUPLE)) return -413;

    usbh_dwc3_snapshot_regs(io, &res->dwc3_post);
    res->gctl_after = res->dwc3_post.gctl;
    (void)usbh_rd(io, USBH_WIN_DWC3_GLOBALS, USBH_DWC3_GSTS, &res->gsts_after);

    // Optional PM8150B 5V OTG VBUS boost via SMB5 DCDC OTG_CFG + CMD_OTG for powering bus-powered USB peripherals.
    if (enable_otg_vbus && io->spmi_read8 && io->spmi_write8) {
        (void)usbh_set_otg_vbus(io, 1);
    }

    // Verify xHCI capability & operational header registers at 0x0a600000:
    uint32_t cap_ver = 0, hcsparams1 = 0, hccparams1 = 0;
    if (usbh_rd(io, USBH_WIN_XHCI, USBH_XHCI_CAPLENGTH_HCIVERSION, &cap_ver)) return -414;
    if (usbh_rd(io, USBH_WIN_XHCI, USBH_XHCI_HCSPARAMS1, &hcsparams1)) return -415;
    if (usbh_rd(io, USBH_WIN_XHCI, USBH_XHCI_HCCPARAMS1, &hccparams1)) return -416;
    res->xhci_caps = usbh_decode_xhci_caps(cap_ver, hcsparams1, hccparams1);
    if (res->xhci_caps.cap_length < 0x20u || res->xhci_caps.max_ports == 0u || res->xhci_caps.hci_version < 0x0100u)
        return -417;

    uint32_t op_base = res->xhci_caps.cap_length;
    if (usbh_rd(io, USBH_WIN_XHCI, op_base + USBH_XHCI_OP_USBCMD, &res->xhci_usbcmd)) return -418;
    if (usbh_rd(io, USBH_WIN_XHCI, op_base + USBH_XHCI_OP_USBSTS, &res->xhci_usbsts)) return -419;
    return 0;
}

// Run staged SM8250 USB Host bring-up up to `stage_req` (1..4 in pure board logic; stage 5 publishes IOKit xHCI nub).
// `enable_ss`: 1 to attempt QMP USB3 SuperSpeed init (falls back to UTMI HS on failure), 0 for HS-only UTMI mode.
static inline int usbh_run_stages(const struct usbh_io *io, unsigned stage_req, int enable_ss,
                                  int enable_otg_vbus, struct usbh_bringup_result *res) {
    __builtin_memset(res, 0, sizeof *res);
    res->stage_req = stage_req;
    if (stage_req == 0u) return 0;

    int rc = usbh_stage1_snapshot(io, &res->snap);
    if (rc) { res->error = rc; return rc; }
    res->stage_done = 1u;
    if (stage_req < 2u) return 0;

    rc = usbh_stage2_clocks_power(io);
    if (rc) { res->error = rc; return rc; }
    res->stage_done = 2u;
    if (stage_req < 3u) return 0;

    rc = usbh_init_hsphy(io, 1);
    if (rc) { res->error = rc; return rc; }

    if (enable_ss) {
        int qmp_rc = usbh_init_qmp_usb3(io, res->snap.typec.orientation);
        if (qmp_rc == 0) {
            res->superspeed_ready = 1;
        } else {
            rc = usbh_select_utmi_fallback(io);
            if (rc) { res->error = rc; return rc; }
            res->utmi_fallback = 1;
        }
    } else {
        rc = usbh_select_utmi_fallback(io);
        if (rc) { res->error = rc; return rc; }
        res->utmi_fallback = 1;
    }
    res->stage_done = 3u;
    if (stage_req < 4u) return 0;

    rc = usbh_stage4_dwc3_host_init(io, enable_otg_vbus, res);
    if (rc) { res->error = rc; return rc; }
    res->stage_done = 4u;
    return 0;
}

// ============================================================================
// 10. Normal Non-Cacheable Stage-1 Identity SMMU Setup for SM8250 DWC3 DMA
// ============================================================================
// SM8250 usb_1_dwc3 (aggre1_noc MASTER_USB3) lacks `dma-coherent` in sm8250.dtsi and cannot snoop CPU caches.
// Map SID 0x0000 through a dedicated Stage-1 Normal Non-Cacheable (MAIR0=0x44, matching WifiPcieBoard.h) identity
// context bank (2..64 GiB in 1 GiB blocks), paired with kIOMapWriteCombineCache on AppleUSBXHCI rings/contexts and
// IODMACommand::kNonCoherent on caller transfer buffers.
struct usbh_smmu_nc_io {
    void *ctx;
    uint32_t (*rd)(void *ctx, unsigned offset);
    void (*wr)(void *ctx, unsigned offset, uint32_t value);
    void (*delay_us)(void *ctx, unsigned us);
};

struct usbh_smmu_nc_plan {
    unsigned slot;
    unsigned bank;
    unsigned pages;
    unsigned oas;
    int reclaimed;
    uint32_t old_smr;
    uint32_t old_s2cr;
    uint32_t old_sctlr;
    uint32_t old_cbar;
    uint32_t old_cba2r;
    const char *error;
};

static inline void usbh_smmu_fill_identity_l1(uint64_t *l1_512) {
    for (unsigned i = 0; i < 512u; ++i) l1_512[i] = 0ULL;
    // T0SZ=28 (64 GiB L1 table): map 1 GiB blocks at 2 GiB .. 63 GiB with AF=1, SH=ISH(3), AP=RW(1), Attr=0 (MAIR0=0x44 NC).
    // Keep 0..2 GiB unmapped (fault) so null/low stray DMA addresses trap cleanly.
    for (uint64_t i = 2ULL; i < 64ULL; ++i) {
        l1_512[i] = (i << 30) | (1ULL << 10) | (3ULL << 8) | (1ULL << 6) | 1ULL;
    }
}

static inline struct usbh_smmu_nc_plan usbh_smmu_configure_nc(
    const struct usbh_smmu_nc_io *io, uint16_t stream, uint64_t table_pa) {
    struct usbh_smmu_nc_plan p;
    __builtin_memset(&p, 0, sizeof p);
    p.slot = 0xffffffffu;
    p.bank = 0xffffffffu;

    if (!io || !io->rd || !io->wr || !table_pa || (table_pa & 0xfffULL)) {
        p.error = "invalid SMMU arguments";
        return p;
    }

    uint32_t idr0 = io->rd(io->ctx, 0x20u);
    uint32_t idr1 = io->rd(io->ctx, 0x24u);
    uint32_t idr2 = io->rd(io->ctx, 0x28u);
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
    static const unsigned kWidthBits[6] = {32u, 36u, 40u, 42u, 44u, 48u};
    if (table_pa >= (1ULL << kWidthBits[oas])) {
        p.error = "SMMU L1 table PA exceeds OAS";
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

    uint64_t used_banks[2] = {0ULL, 0ULL};
    unsigned free_slot = 0xffffffffu;
    unsigned reclaim_slot = 0xffffffffu;
    unsigned reclaim_bank = 0xffffffffu;
    unsigned matches = 0u;

    for (unsigned i = 0; i < groups; ++i) {
        uint32_t smr = io->rd(io->ctx, 0x800u + 4u * i);
        if (!(smr & 0x80000000u)) {
            if (free_slot == 0xffffffffu) free_slot = i;
            continue;
        }
        uint32_t s2cr = io->rd(io->ctx, 0xc00u + 4u * i);
        uint32_t mask = (smr >> 16) & 0x7fffu;
        uint32_t s2cr_type = (s2cr >> 16) & 3u;
        unsigned s2cr_bank = s2cr & 255u;

        if (((smr ^ stream) & 0xffffu & ~mask) == 0u) {
            if (matches == 0u && mask == 0u && (smr & 0xffffu) == stream) {
                reclaim_slot = i;
                reclaim_bank = s2cr_bank;
                p.old_smr = smr;
                p.old_s2cr = s2cr;
                if (s2cr_bank < banks) {
                    p.old_sctlr = io->rd(io->ctx, (p.pages + s2cr_bank) * 4096u);
                    p.old_cbar = io->rd(io->ctx, 0x1000u + 4u * s2cr_bank);
                    p.old_cba2r = io->rd(io->ctx, 0x1800u + 4u * s2cr_bank);
                }
            }
            ++matches;
            continue;
        }
        if (s2cr_type == 0u && s2cr_bank < 128u) {
            used_banks[s2cr_bank / 64u] |= 1ULL << (s2cr_bank % 64u);
        }
    }

    if (matches > 1u || (matches == 1u && reclaim_slot == 0xffffffffu)) {
        p.slot = reclaim_slot;
        p.error = "conflicting stream mapping";
        return p;
    }

    p.slot = (reclaim_slot != 0xffffffffu) ? reclaim_slot : free_slot;
    if (p.slot == 0xffffffffu) {
        p.error = "no free stream-match group";
        return p;
    }

    // Reserve bank (banks - 1) as shared bypass bank; choose highest unused, disabled context bank below it.
    for (unsigned b = banks - 1u; b-- > 0u;) {
        if ((used_banks[b / 64u] >> (b % 64u)) & 1ULL) continue;
        if (reclaim_slot != 0xffffffffu && b == reclaim_bank) continue;
        if (io->rd(io->ctx, (p.pages + b) * 4096u) & 1u) continue;
        p.bank = b;
        break;
    }
    if (p.bank == 0xffffffffu) {
        p.error = "no free context bank";
        return p;
    }

    if (reclaim_slot != 0xffffffffu) {
        io->wr(io->ctx, 0x800u + 4u * p.slot, 0u);
        if (io->rd(io->ctx, 0x800u + 4u * p.slot) & 0x80000000u) {
            p.error = "SMR reclaim write-protected";
            return p;
        }
        p.reclaimed = 1;
    }

    unsigned cb = (p.pages + p.bank) * 4096u;
    io->wr(io->ctx, 0x1800u + 4u * p.bank, 1u);  // CBA2R: VA64
    io->wr(io->ctx, 0x1000u + 4u * p.bank, USBH_SMMU_CBAR_S1_BYPASS_S2);
    io->wr(io->ctx, cb + USBH_SMMU_CB_TCR2, oas | (7u << 15));
    io->wr(io->ctx, cb + USBH_SMMU_CB_TCR, USBH_SMMU_CB_TCR_64G_WB_ISH);
    io->wr(io->ctx, cb + USBH_SMMU_CB_TTBR0_LO, (uint32_t)table_pa);
    io->wr(io->ctx, cb + USBH_SMMU_CB_TTBR0_HI, (uint32_t)(table_pa >> 32));
    io->wr(io->ctx, cb + USBH_SMMU_CB_TTBR1_LO, 0u);
    io->wr(io->ctx, cb + USBH_SMMU_CB_TTBR1_HI, 0u);
    io->wr(io->ctx, cb + USBH_SMMU_CB_MAIR0, USBH_SMMU_MAIR0_NORMAL_NC);  // Attr0 = Normal Non-Cacheable
    io->wr(io->ctx, cb + USBH_SMMU_CB_MAIR1, 0u);

    io->wr(io->ctx, cb + USBH_SMMU_CB_TLBIASID, 0u);
    io->wr(io->ctx, cb + USBH_SMMU_CB_TLBSYNC, 0u);
    for (unsigned i = 0; i < 1000u && (io->rd(io->ctx, cb + USBH_SMMU_CB_TLBSTATUS) & 1u); ++i) {
        if (io->delay_us) io->delay_us(io->ctx, 10u);
    }
    io->wr(io->ctx, cb + USBH_SMMU_CB_FSR, io->rd(io->ctx, cb + USBH_SMMU_CB_FSR));
    io->wr(io->ctx, cb + USBH_SMMU_CB_SCTLR, USBH_SMMU_CB_SCTLR_S1);

    io->wr(io->ctx, 0xc00u + 4u * p.slot, p.bank);
    io->wr(io->ctx, 0x800u + 4u * p.slot, 0x80000000u | (uint32_t)stream);

    if ((io->rd(io->ctx, cb + USBH_SMMU_CB_SCTLR) & 1u) == 0u ||
        (io->rd(io->ctx, 0xc00u + 4u * p.slot) & 255u) != p.bank ||
        io->rd(io->ctx, 0x800u + 4u * p.slot) != (0x80000000u | (uint32_t)stream)) {
        p.error = "SMMU NC readback mismatch";
    }
    return p;
}

typedef struct usbh_smmu_nc_io usbh_smmu_coherent_io;
typedef struct usbh_smmu_nc_plan usbh_smmu_coherent_plan;

static inline usbh_smmu_coherent_plan usbh_smmu_configure_coherent(
    const usbh_smmu_coherent_io *io, uint16_t stream, uint64_t table_pa) {
    return usbh_smmu_configure_nc(io, stream, table_pa);
}

#endif  // PIPA_USB_HOST_BOARD_H
