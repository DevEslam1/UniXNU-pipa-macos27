// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 (pipa, SM8250) Hardware Video Codec (Qualcomm Venus Iris2 / VPU 1.0, HFI v6xx / v4 wire protocol)
// hardware facts, clock/GDSC/SMMU bring-up sequences, PIL ELF32 Xtensa validator, and HFI queue/packet helpers.
//
// Every MMIO base, clock, GDSC, reset, IRQ, SMMU stream ID, reserved memory region, PAS ID, and HFI register/packet
// constant is cited directly from:
//   - DTS:        /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi (L832-835, L4326-4399)
//                 /run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (L1690-1693)
//   - Clocks:     /run/media/eslam/linux/woa/ref_linux/gcc-sm8250.c (L3185-3222, L3579-3580, L3607)
//                 /run/media/eslam/linux/woa/ref_linux/videocc-sm8250.c (L29-415)
//                 Linux v6.12 drivers/clk/qcom/clk-alpha-pll.c (CLK_ALPHA_PLL_TYPE_TRION / LUCID)
//   - Venus/HFI:  Linux v6.12 drivers/media/platform/qcom/venus/{core.c,firmware.c,hfi.h,hfi_venus_io.h,
//                 hfi_venus.c,hfi_cmds.h,hfi_cmds.c,hfi_msgs.h,hfi_helper.h}
//   - SCM PIL:    Linux v6.12 drivers/firmware/qcom/qcom_scm.h & qcom_scm.c (matching package/GpuProbe.cpp)
//
// Nothing in this header touches hardware MMIO directly; PipaVenus.cpp supplies callbacks. Host-tested by VenusTests.c.
#ifndef PIPA_VENUS_BOARD_H
#define PIPA_VENUS_BOARD_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "SmmuBypass.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// 1. SM8250 MMIO Windows, Reserved Memory, IRQ, SMMU, and PIL PAS Constants
// ============================================================================

// sm8250.dtsi: venus: video-codec@aa00000 { compatible = "qcom,sm8250-venus"; reg = <0 0x0aa00000 0 0x100000>; };
#define VENUS_MMIO_BASE                 0x0aa00000ULL
#define VENUS_MMIO_SIZE                 0x00100000ULL

// sm8250.dtsi: videocc: clock-controller@abf0000 { compatible = "qcom,sm8250-videocc"; reg = <0 0x0abf0000 0 0x10000>; };
#define VENUS_VIDEOCC_BASE              0x0abf0000ULL
#define VENUS_VIDEOCC_SIZE              0x00010000ULL

// sm8250.dtsi: gcc: clock-controller@100000; gcc-sm8250.c video branches live in page 0x0010b000 (GCC + 0x0b000).
#define VENUS_GCC_BASE                  0x00100000ULL
#define VENUS_GCC_VIDEO_PAGE            0x0010b000ULL
#define VENUS_GCC_VIDEO_PAGE_SIZE       0x00001000ULL

// sm8250.dtsi: apps_smmu: iommu@15000000; SmmuBypass.h: 128 global pages + 74 context banks = 0xca000 bytes on pipa.
#define VENUS_APPS_SMMU_BASE            0x15000000ULL
#define VENUS_APPS_SMMU_SIZE            0x000d0000ULL

// sm8250.dtsi:4349: iommus = <&apps_smmu 0x2100 0x0400>;
// Base SID 0x2100 with mask 0x0400 produces two non-secure Venus DMA stream IDs: 0x2100 and 0x2500.
#define VENUS_SMMU_SID_PRIMARY          0x2100u
#define VENUS_SMMU_SID_MASK             0x0400u
#define VENUS_SMMU_SID_SECONDARY        (VENUS_SMMU_SID_PRIMARY | VENUS_SMMU_SID_MASK)

// sm8250.dtsi:832-835: video_mem: memory@86e00000 { no-map; reg = <0 0x86e00000 0 0x500000>; };
#define VENUS_FW_MEM_PHYS               0x86e00000ULL
#define VENUS_FW_MEM_SIZE               0x00500000ULL   // 5 MiB

// sm8250.dtsi:4330: interrupts = <GIC_SPI 174 IRQ_TYPE_LEVEL_HIGH>; (INTID = 32 + 174 = 206)
#define VENUS_GIC_SPI                   174u
#define VENUS_GIC_INTID                 (32u + VENUS_GIC_SPI)

// Linux drivers/media/platform/qcom/venus/firmware.c:24: #define VENUS_PAS_ID 9
#define VENUS_PAS_ID                    9u

// Linux drivers/media/platform/qcom/venus/core.c:863-870 (sm8250_res):
//   .hfi_version = HFI_VERSION_6XX, .vpu_version = VPU_VERSION_IRIS2, .num_vpp_pipes = 4,
//   .max_load = 7833600 (4K@60fps + headroom), .dma_mask = 0xe0000000 - 1.
#define VENUS_DMA_ADDR_LIMIT            0xe0000000ULL
#define VENUS_DMA_MASK                  (VENUS_DMA_ADDR_LIMIT - 1ULL)
#define VENUS_MAX_LOAD_MBPS             7833600u
#define VENUS_NUM_VPP_PIPES             4u

// maakiopus/linux-pipa-patches 0088-media-venus-add-SM8250-secure-CP-layout.patch:
#define VENUS_CP_START                  0x00000000ULL
#define VENUS_CP_SIZE                   0x25800000ULL
#define VENUS_CP_NONPIXEL_START         0x01000000ULL
#define VENUS_CP_NONPIXEL_SIZE          0x24800000ULL
#define VENUS_VP9_EXTRADATA_SIZE        (16u * 1024u)

// Qualcomm SIP SCM SMC64 call IDs (qcom_scm.h & package/GpuProbe.cpp:863):
//   ARM_SMCCC_CALL_VAL(STD=0, SMC_64=1<<30, OWNER_SIP=2<<24, svc<<8 | cmd) = 0x42000000 | (svc << 8) | cmd
#define VENUS_SCM_SMC64(svc, cmd)       (0x42000000u | (((uint32_t)(svc) & 0xffu) << 8) | ((uint32_t)(cmd) & 0xffu))
#define VENUS_SCM_SVC_BOOT              0x01u
#define VENUS_SCM_BOOT_SET_REMOTE_STATE 0x0au
#define VENUS_SCM_SVC_PIL               0x02u
#define VENUS_SCM_PIL_PAS_INIT_IMAGE    0x01u
#define VENUS_SCM_PIL_PAS_MEM_SETUP     0x02u
#define VENUS_SCM_PIL_PAS_AUTH_AND_RESET 0x05u
#define VENUS_SCM_PIL_PAS_SHUTDOWN      0x06u
#define VENUS_SCM_PIL_PAS_IS_SUPPORTED  0x07u

#define VENUS_SCM_FN_PAS_INIT_IMAGE     VENUS_SCM_SMC64(VENUS_SCM_SVC_PIL, VENUS_SCM_PIL_PAS_INIT_IMAGE)
#define VENUS_SCM_FN_PAS_MEM_SETUP      VENUS_SCM_SMC64(VENUS_SCM_SVC_PIL, VENUS_SCM_PIL_PAS_MEM_SETUP)
#define VENUS_SCM_FN_PAS_AUTH_AND_RESET VENUS_SCM_SMC64(VENUS_SCM_SVC_PIL, VENUS_SCM_PIL_PAS_AUTH_AND_RESET)
#define VENUS_SCM_FN_PAS_SHUTDOWN       VENUS_SCM_SMC64(VENUS_SCM_SVC_PIL, VENUS_SCM_PIL_PAS_SHUTDOWN)
#define VENUS_SCM_FN_SET_REMOTE_STATE   VENUS_SCM_SMC64(VENUS_SCM_SVC_BOOT, VENUS_SCM_BOOT_SET_REMOTE_STATE)

// ============================================================================
// 2. GCC Video Branches & Resets (offsets relative to VENUS_GCC_VIDEO_PAGE = 0x0010b000)
//    Cited from ref_linux/gcc-sm8250.c (L3185-3222, L3579-3580, L3607).
// ============================================================================

#define VENUS_GCC_VIDEO_AHB_CBCR        0x004u   // GCC + 0x0b004 (critical CBCR)
#define VENUS_GCC_QMIP_CVP_AHB_CBCR     0x010u   // GCC + 0x0b010
#define VENUS_GCC_QMIP_VCODEC_AHB_CBCR  0x014u   // GCC + 0x0b014
#define VENUS_GCC_VIDEO_AXI0_CBCR       0x024u   // GCC + 0x0b024 (BRANCH_HALT_VOTED; ARES bit 2, udelay 150)
#define VENUS_GCC_VIDEO_AXI1_CBCR       0x028u   // GCC + 0x0b028 (BRANCH_HALT_VOTED; ARES bit 2, udelay 150)
#define VENUS_GCC_VIDEO_XO_CBCR         0x03cu   // GCC + 0x0b03c (BRANCH_HALT)

#define VENUS_CBCR_ENABLE               (1u << 0)
#define VENUS_CBCR_ARES                 (1u << 2)
#define VENUS_CBCR_CLK_OFF              (1u << 31)

// ============================================================================
// 3. VIDEOCC Registers (offsets relative to VENUS_VIDEOCC_BASE = 0x0abf0000)
//    Cited from ref_linux/videocc-sm8250.c & Linux v6.12 clk-alpha-pll.c.
// ============================================================================

// Lucid (Trion layout) Alpha PLL0 @ +0x42c (720 MHz default: 19.2 MHz * (0x25 + 0x8000/65536) = 720 MHz)
#define VENUS_CC_PLL0_BASE              0x042cu
#define VENUS_CC_PLL1_BASE              0x07d0u
#define VENUS_PLL_OFF_MODE              0x00u
#define VENUS_PLL_OFF_L_VAL             0x04u
#define VENUS_PLL_OFF_CAL_L_VAL         0x08u
#define VENUS_PLL_OFF_USER_CTL          0x0cu
#define VENUS_PLL_OFF_USER_CTL_U        0x10u
#define VENUS_PLL_OFF_USER_CTL_U1       0x14u
#define VENUS_PLL_OFF_CONFIG_CTL        0x18u
#define VENUS_PLL_OFF_CONFIG_CTL_U      0x1cu
#define VENUS_PLL_OFF_CONFIG_CTL_U1     0x20u
#define VENUS_PLL_OFF_STATUS            0x30u
#define VENUS_PLL_OFF_OPMODE            0x38u
#define VENUS_PLL_OFF_ALPHA_VAL         0x40u

// videocc-sm8250.c:33-42 (video_pll0_config) & clk-alpha-pll.c:17-34,290-300
#define VENUS_PLL0_CFG_L                0x25u
#define VENUS_PLL0_CFG_ALPHA            0x8000u
#define VENUS_PLL0_CFG_CAL_L            0x44u          // TRION_PLL_CAL_VAL
#define VENUS_PLL0_CFG_CONFIG_CTL       0x20485699u
#define VENUS_PLL0_CFG_CONFIG_CTL_HI    0x00002261u
#define VENUS_PLL0_CFG_CONFIG_CTL_HI1   0x329a699cu
#define VENUS_PLL0_CFG_USER_CTL         0x00000000u
#define VENUS_PLL0_CFG_USER_CTL_HI      0x00000805u
#define VENUS_PLL0_CFG_USER_CTL_HI1     0x00000000u

#define VENUS_PLL_MODE_OUTCTRL          (1u << 0)
#define VENUS_PLL_MODE_RESET_N          (1u << 2)
#define VENUS_PLL_MODE_VOTE_FSM_ENA     (1u << 20)
#define VENUS_PLL_MODE_UPDATE_BYPASS    (1u << 23)
#define VENUS_PLL_MODE_LOCK_DET         (1u << 31)
#define VENUS_PLL_OPMODE_STANDBY        0x0u
#define VENUS_PLL_OPMODE_RUN            0x1u
#define VENUS_PLL_USER_CTL_OUT_MASK     0x7u
#define VENUS_PLL_STATUS_LUCID_PCAL_DONE (1u << 27)

// RCG2, dividers, branches, GDSCs, and resets (videocc-sm8250.c:109-351)
#define VENUS_CC_MVS0_CMD_RCGR          0x0b94u  // video_cc_mvs0_clk_src (hid=5, parent 0=XO, 1=PLL0)
#define VENUS_CC_MVS0_CFG_RCGR          0x0b98u
#define VENUS_CC_MVS0C_BCR              0x0bf4u  // VIDEO_CC_CVP_MVS0C_BCR
#define VENUS_CC_MVS0C_GDSCR            0x0bf8u  // MVS0C_GDSC ("venus", PWRSTS_OFF_ON, flags 0)
#define VENUS_CC_MVS0C_CBCR             0x0c34u  // video_cc_mvs0c_clk (ARES bit 2, udelay 150)
#define VENUS_CC_MVS0C_DIV2_RO          0x0c54u  // video_cc_mvs0c_div2_div_clk_src (RO width 2)
#define VENUS_CC_MVS0_BCR               0x0d14u  // VIDEO_CC_CVP_MVS0_BCR
#define VENUS_CC_MVS0_GDSCR             0x0d18u  // MVS0_GDSC ("vcodec0", PWRSTS_OFF_ON, HW_CTRL_TRIGGER)
#define VENUS_CC_MVS0_CBCR              0x0d34u  // video_cc_mvs0_clk (BRANCH_HALT_VOTED)
#define VENUS_CC_MVS0_DIV_RO            0x0d54u  // video_cc_mvs0_div_clk_src (RO width 2)
#define VENUS_CC_INTERFACE_BCR          0x0e54u  // VIDEO_CC_CVP_INTERFACE_BCR
#define VENUS_CC_AHB_CBCR               0x0e58u  // VIDEO_CC_AHB_CLK (critical CBCR)
#define VENUS_CC_XO_CBCR                0x0eecu  // VIDEO_CC_XO_CLK (critical CBCR)

#define VENUS_RCG_CMD_UPDATE            (1u << 0)
#define VENUS_RCG_CMD_ROOT_EN           (1u << 1)
#define VENUS_RCG_CMD_ROOT_OFF          (1u << 31)
#define VENUS_RCG_CFG_CLEAR             (0x1fu | (7u << 8) | (3u << 12) | (1u << 20))
#define VENUS_RCG_SRC_SEL_XO            0u
#define VENUS_RCG_SRC_SEL_PLL0          1u
#define VENUS_RCG_HID_DIV1              1u       // 2 * 1 - 1 = 1

#define VENUS_GDSC_SW_COLLAPSE          (1u << 0)
#define VENUS_GDSC_HW_CONTROL           (1u << 1)
#define VENUS_GDSC_PWR_ON               (1u << 31)

// sm8250.dtsi:4358-4384 (venus_opp_table) & core.c:819-824 (sm8250_freq_table)
#define VENUS_OPP_SVS_LOW_HZ            240000000u  // PLL0 720 MHz / 3
#define VENUS_OPP_SVS_HZ                338000000u  // PLL0 1014 MHz / 3
#define VENUS_OPP_SVS_L1_HZ             366000000u  // PLL0 1098 MHz / 3
#define VENUS_OPP_NOM_HZ                444000000u  // PLL0 1332 MHz / 3

// ============================================================================
// 4. SM8250 Venus Iris2 (HFI_VERSION_6XX / VPU_VERSION_IRIS2) MMIO Offsets
//    Cited from Linux v6.12 drivers/media/platform/qcom/venus/hfi_venus_io.h & core.c:256-263,840-842.
// ============================================================================

#define VENUS_VBIF_BASE                 0x080000u
#define VENUS_CPU_CS_BASE_V6            0x0a0000u
#define VENUS_CPU_IC_BASE_V6            0x0a0138u
#define VENUS_WRAPPER_BASE_V6           0x0b0000u
#define VENUS_WRAPPER_TZ_BASE_V6        0x0c0000u
#define VENUS_AON_BASE_V6               0x0e0000u

// Relative to VENUS_MMIO_BASE (0x0aa00000)
#define VENUS_REG_CPU_CS_A2HSOFTINTCLR  (VENUS_CPU_CS_BASE_V6 + 0x01cu)
#define VENUS_REG_VIDC_CTRL_INIT        (VENUS_CPU_CS_BASE_V6 + 0x048u)
#define VENUS_REG_CPU_CS_SCIACMDARG0    (VENUS_CPU_CS_BASE_V6 + 0x04cu) // HFI control status
#define VENUS_REG_CPU_CS_SCIACMDARG1    (VENUS_CPU_CS_BASE_V6 + 0x050u) // HFI queue table info
#define VENUS_REG_CPU_CS_SCIACMDARG2    (VENUS_CPU_CS_BASE_V6 + 0x054u) // HFI queue table addr
#define VENUS_REG_CPU_CS_SCIACMDARG3    (VENUS_CPU_CS_BASE_V6 + 0x058u)
#define VENUS_REG_SFR_ADDR              (VENUS_CPU_CS_BASE_V6 + 0x05cu)
#define VENUS_REG_MMAP_ADDR             (VENUS_CPU_CS_BASE_V6 + 0x060u)
#define VENUS_REG_UC_REGION_ADDR        (VENUS_CPU_CS_BASE_V6 + 0x064u)
#define VENUS_REG_UC_REGION_SIZE        (VENUS_CPU_CS_BASE_V6 + 0x068u)
#define VENUS_REG_CPU_CS_H2XSOFTINTEN   (VENUS_CPU_CS_BASE_V6 + 0x148u)
#define VENUS_REG_CPU_IC_SOFTINT_V6     (VENUS_CPU_IC_BASE_V6 + 0x018u) // 0x0a0150 (CPU_IC_BASE_V6 + CPU_IC_SOFTINT)
#define VENUS_REG_CPU_CS_X2RPMH_V6      (VENUS_CPU_CS_BASE_V6 + 0x168u)

// Relative to VENUS_WRAPPER_BASE_V6 (0x0b0000)
#define VENUS_REG_WRAPPER_HW_VERSION    (VENUS_WRAPPER_BASE_V6 + 0x000u)
#define VENUS_REG_WRAPPER_CLOCK_CONFIG  (VENUS_WRAPPER_BASE_V6 + 0x004u)
#define VENUS_REG_WRAPPER_INTR_STATUS   (VENUS_WRAPPER_BASE_V6 + 0x00cu)
#define VENUS_REG_WRAPPER_INTR_MASK     (VENUS_WRAPPER_BASE_V6 + 0x010u)
#define VENUS_REG_WRAPPER_INTR_CLEAR    (VENUS_WRAPPER_BASE_V6 + 0x014u)
#define VENUS_REG_WRAPPER_DBLP_CTRL_V6  (VENUS_WRAPPER_BASE_V6 + 0x054u)
#define VENUS_REG_WRAPPER_DBLP_STAT_V6  (VENUS_WRAPPER_BASE_V6 + 0x058u)
#define VENUS_REG_WRAPPER_CORE_PWR_STAT (VENUS_WRAPPER_BASE_V6 + 0x080u)
#define VENUS_REG_WRAPPER_CORE_PWR_CTRL (VENUS_WRAPPER_BASE_V6 + 0x084u)
#define VENUS_REG_SM8250_PRESET_0       (VENUS_WRAPPER_BASE_V6 + 0x088u) // core.c:840: { 0xb0088, 0 }

// Relative to VENUS_AON_BASE_V6 (0x0e0000)
#define VENUS_REG_AON_MVP_LPI_CTRL      (VENUS_AON_BASE_V6 + 0x000u)
#define VENUS_REG_AON_MVP_LPI_STAT      (VENUS_AON_BASE_V6 + 0x004u)

// Bitfields (hfi_venus_io.h)
#define VENUS_CTRL_INIT_CTRL_BIT        (1u << 0)
#define VENUS_SCIACMDARG0_INIT_STATUS   (1u << 0)
#define VENUS_SCIACMDARG0_ERR_MASK      0xfeu
#define VENUS_SCIACMDARG0_ERR_UC_REGION 0x04u
#define VENUS_SCIACMDARG0_PC_READY      (1u << 8)
#define VENUS_SCIACMDARG0_INIT_IDLE_MSG (1u << 30)
#define VENUS_CPU_IC_SOFTINT_H2A_V6     (1u << 0)
#define VENUS_WRAPPER_INTR_A2H          (1u << 2)   // 0x4
#define VENUS_WRAPPER_INTR_A2HWD_V6     (1u << 3)   // 0x8

// ============================================================================
// 5. HFI v4 / v6xx Wire Protocol Constants & Structs
//    Cited from hfi.h, hfi_helper.h, hfi_cmds.h, hfi_msgs.h, hfi_venus.c.
// ============================================================================

#define HFI_VIDEO_ARCH_OX                       0x1u
#define HFI_SESSION_TYPE_VPE                    0u
#define HFI_SESSION_TYPE_ENC                    1u
#define HFI_SESSION_TYPE_DEC                    2u

// Codec bitmasks (hfi_helper.h:237-249)
#define HFI_VIDEO_CODEC_H264                    0x00000002u
#define HFI_VIDEO_CODEC_VP8                     0x00001000u
#define HFI_VIDEO_CODEC_HEVC                    0x00002000u
#define HFI_VIDEO_CODEC_VP9                     0x00004000u

// Commands (hfi_cmds.h:12-43)
#define HFI_CMD_SYS_INIT                        0x10001u
#define HFI_CMD_SYS_PC_PREP                     0x10002u
#define HFI_CMD_SYS_SET_PROPERTY                0x10005u
#define HFI_CMD_SYS_GET_PROPERTY                0x10006u
#define HFI_CMD_SYS_SESSION_INIT                0x10007u
#define HFI_CMD_SYS_SESSION_END                 0x10008u
#define HFI_CMD_SESSION_SET_PROPERTY            0x11001u
#define HFI_CMD_SESSION_SET_BUFFERS             0x11002u
#define HFI_CMD_SYS_SESSION_ABORT               0x210001u
#define HFI_CMD_SYS_PING                        0x210002u
#define HFI_CMD_SESSION_LOAD_RESOURCES          0x211001u
#define HFI_CMD_SESSION_START                   0x211002u
#define HFI_CMD_SESSION_STOP                    0x211003u
#define HFI_CMD_SESSION_EMPTY_BUFFER            0x211004u
#define HFI_CMD_SESSION_FILL_BUFFER             0x211005u
#define HFI_CMD_SESSION_FLUSH                   0x211008u
#define HFI_CMD_SESSION_RELEASE_BUFFERS         0x21100bu
#define HFI_CMD_SESSION_RELEASE_RESOURCES       0x21100cu

// Messages (hfi_msgs.h:10-37)
#define HFI_MSG_SYS_INIT                        0x20001u
#define HFI_MSG_SYS_PC_PREP                     0x20002u
#define HFI_MSG_SYS_DEBUG                       0x20004u
#define HFI_MSG_SYS_SESSION_INIT                0x20006u
#define HFI_MSG_SYS_SESSION_END                 0x20007u
#define HFI_MSG_SYS_IDLE                        0x20008u
#define HFI_MSG_SYS_PROPERTY_INFO               0x2000au
#define HFI_MSG_EVENT_NOTIFY                    0x21001u
#define HFI_MSG_SYS_PING_ACK                    0x220002u
#define HFI_MSG_SESSION_LOAD_RESOURCES          0x221001u
#define HFI_MSG_SESSION_START                   0x221002u
#define HFI_MSG_SESSION_STOP                    0x221003u
#define HFI_MSG_SESSION_FLUSH                   0x221006u
#define HFI_MSG_SESSION_EMPTY_BUFFER            0x221007u
#define HFI_MSG_SESSION_FILL_BUFFER             0x221008u
#define HFI_MSG_SESSION_PROPERTY_INFO           0x221009u
#define HFI_MSG_SESSION_RELEASE_RESOURCES       0x22100au
#define HFI_MSG_SESSION_RELEASE_BUFFERS         0x22100cu

// Properties & Formats (hfi_helper.h)
#define HFI_PROPERTY_SYS_IDLE_INDICATOR         0x4u
#define HFI_PROPERTY_SYS_IMAGE_VERSION          0x6u
#define HFI_PROPERTY_PARAM_FRAME_SIZE           0x1001u
#define HFI_PROPERTY_PARAM_UNCOMPRESSED_PLANE_ACTUAL_INFO 0x1002u
#define HFI_PROPERTY_PARAM_UNCOMPRESSED_FMT_SEL 0x1003u
#define HFI_PROPERTY_PARAM_SECURE_SESSION       0x1011u
#define HFI_PROPERTY_PARAM_WORK_MODE            0x1015u
#define HFI_PROPERTY_PARAM_WORK_ROUTE           0x1017u
#define HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL  0x201001u
#define HFI_PROPERTY_PARAM_UNCOMPRESSED_PLANE_ACTUAL_CONSTRAINTS_INFO 0x201009u
#define HFI_PROPERTY_PARAM_BUFFER_SIZE_ACTUAL   0x20100cu
#define HFI_PROPERTY_CONFIG_FRAME_RATE          0x2001u
#define HFI_PROPERTY_CONFIG_VENC_TARGET_BITRATE 0x2006001u

// iris-gen1 0194-media-iris-support-decoder-display-delay-controls-on.patch
#define HFI_OUTPUT_ORDER_DISPLAY                0x1000001u
#define HFI_OUTPUT_ORDER_DECODE                 0x1000002u
#define HFI_PROPERTY_PARAM_VDEC_OUTPUT_ORDER    0x1203005u

// Linear formats ONLY (no UBWC 4.0 enabled). P010 & TP10 from iris-gen1 patches 0173/0201.
#define HFI_COLOR_FORMAT_NV12                   0x0002u
#define HFI_COLOR_FORMAT_P010                   0x4003u
#define HFI_COLOR_FORMAT_NV12_UBWC              0x8002u // defined only to reject
#define HFI_COLOR_FORMAT_YUV420_TP10_UBWC       0xc002u // defined only to reject

#define HFI_BIT_DEPTH_LUMA_MASK                 0x0000ffffu
#define HFI_BIT_DEPTH_CHROMA_MASK               0xffff0000u
#define HFI_BIT_DEPTH_8                         0x0u
#define HFI_BIT_DEPTH_10                        0x2u

// Buffer types for HFI_VERSION_4XX / HFI_VERSION_6XX (hfi_helper.h:393-406)
#define HFI_BUFFER_INPUT                        0x1u
#define HFI_BUFFER_OUTPUT                       0x2u
#define HFI_BUFFER_OUTPUT2                      0x3u
#define HFI_BUFFER_INTERNAL_PERSIST             0x4u
#define HFI_BUFFER_INTERNAL_PERSIST_1           0x5u
#define HFI_BUFFER_INTERNAL_SCRATCH             0x6u
#define HFI_BUFFER_INTERNAL_SCRATCH_1           0x7u
#define HFI_BUFFER_INTERNAL_SCRATCH_2           0x8u

// Buffer flags & Flush types & Events & Errors (hfi_helper.h)
#define HFI_BUFFERFLAG_EOS                      0x00000001u
#define HFI_BUFFERFLAG_ENDOFFRAME               0x00000010u
#define HFI_BUFFERFLAG_SYNCFRAME                0x00000020u
#define HFI_BUFFERFLAG_CODECCONFIG              0x00000080u
#define HFI_FLUSH_INPUT                         0x1000001u
#define HFI_FLUSH_OUTPUT                        0x1000002u
#define HFI_FLUSH_ALL                           0x1000004u

#define HFI_EVENT_SYS_ERROR                     0x1u
#define HFI_EVENT_SESSION_ERROR                 0x2u
#define HFI_EVENT_SEQ_CHANGED_SUFFICIENT        0x1000001u
#define HFI_EVENT_SEQ_CHANGED_INSUFFICIENT      0x1000002u
#define HFI_ERR_NONE                            0x0u

// Interface queues (hfi_venus.c:27-95)
#define VENUS_IFACEQ_NUM                        3u
#define VENUS_IFACEQ_CMD_IDX                    0u
#define VENUS_IFACEQ_MSG_IDX                    1u
#define VENUS_IFACEQ_DBG_IDX                    2u
#define VENUS_QHDR_TYPE_DEFAULT                 0x01010000u
#define VENUS_QHDR_TYPE_CMD_Q                   0x0u
#define VENUS_QHDR_TYPE_MSG_Q                   0x1u
#define VENUS_QHDR_TYPE_DBG_Q                   0x2u
#define VENUS_IFACEQ_MIN_PKT_BYTES              8u
#define VENUS_IFACEQ_MAX_PKT_BYTES              4096u
#define VENUS_SFR_SIZE                          4096u
#define VENUS_SHARED_QSIZE_ALIGN                (1024u * 1024u)

// Queue table & queue header (hfi_venus.c:49-73)
struct venus_hfi_qtable_hdr {
    uint32_t version;
    uint32_t size;
    uint32_t qhdr0_offset;
    uint32_t qhdr_size;
    uint32_t num_q;
    uint32_t num_active_q;
};

struct venus_hfi_qhdr {
    uint32_t status;
    uint32_t start_addr;
    uint32_t type;
    uint32_t q_size;       // in 32-bit dwords!
    uint32_t pkt_size;     // 0 = variable packet size
    uint32_t pkt_drop_cnt;
    uint32_t rx_wm;
    uint32_t tx_wm;
    uint32_t rx_req;
    uint32_t tx_req;
    uint32_t rx_irq_status;
    uint32_t tx_irq_status;
    uint32_t read_idx;     // in 32-bit dwords
    uint32_t write_idx;    // in 32-bit dwords
};

// Packet wire headers & payloads (hfi_helper.h, hfi_cmds.h, hfi_msgs.h)
struct venus_hfi_pkt_hdr {
    uint32_t size;
    uint32_t pkt_type;
};

struct venus_hfi_session_hdr {
    struct venus_hfi_pkt_hdr hdr;
    uint32_t session_id;
};

struct venus_hfi_sys_init_pkt {
    struct venus_hfi_pkt_hdr hdr;
    uint32_t arch_type;
};

struct venus_hfi_sys_get_prop_pkt {
    struct venus_hfi_pkt_hdr hdr;
    uint32_t num_properties;
    uint32_t property;
};

struct venus_hfi_sys_ping_pkt {
    struct venus_hfi_pkt_hdr hdr;
    uint32_t client_data;
};

struct venus_hfi_session_init_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t session_domain;
    uint32_t session_codec;
};

struct venus_hfi_session_prop_framesize_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t num_properties;
    uint32_t property;
    uint32_t buffer_type;
    uint32_t width;
    uint32_t height;
};

struct venus_hfi_session_prop_format_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t num_properties;
    uint32_t property;
    uint32_t buffer_type;
    uint32_t format;
};

struct venus_hfi_session_prop_bufcount_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t num_properties;
    uint32_t property;
    uint32_t buffer_type;
    uint32_t count_actual;
};

struct venus_hfi_session_prop_u32_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t num_properties;
    uint32_t property;
    uint32_t value;
};

struct venus_hfi_session_etb_dec_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t time_stamp_hi;
    uint32_t time_stamp_lo;
    uint32_t flags;
    uint32_t mark_target;
    uint32_t mark_data;
    uint32_t offset;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t input_tag;
    uint32_t packet_buffer;
    uint32_t extradata_buffer;
    uint32_t data;
};

struct venus_hfi_session_etb_enc_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t view_id;
    uint32_t time_stamp_hi;
    uint32_t time_stamp_lo;
    uint32_t flags;
    uint32_t mark_target;
    uint32_t mark_data;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t offset;
    uint32_t input_tag;
    uint32_t packet_buffer;
    uint32_t extradata_buffer;
    uint32_t data;
};

struct venus_hfi_session_ftb_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t stream_id;
    uint32_t offset;
    uint32_t alloc_len;
    uint32_t filled_len;
    uint32_t output_tag;
    uint32_t packet_buffer;
    uint32_t extradata_buffer;
    uint32_t data;
};

struct venus_hfi_session_flush_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t flush_type;
};

// ============================================================================
// 6. Pure MMIO Callback Abstraction & Stage 1/2/3 Pure Helpers
// ============================================================================

enum venus_win {
    VENUS_WIN_GCC = 0,
    VENUS_WIN_VIDEOCC = 1,
    VENUS_WIN_MMIO = 2,
    VENUS_WIN_COUNT = 3
};

struct venus_io {
    void *ctx;
    uint32_t (*rd32)(void *ctx, unsigned win, uint32_t off);
    void (*wr32)(void *ctx, unsigned win, uint32_t off, uint32_t val);
    void (*delay_us)(void *ctx, unsigned us);
};

struct venus_snapshot {
    uint32_t gcc_ahb;
    uint32_t gcc_axi0;
    uint32_t gcc_xo;
    uint32_t gcc_qmip_cvp;
    uint32_t gcc_qmip_vcodec;
    int videocc_read;
    uint32_t pll0_mode;
    uint32_t pll0_opmode;
    uint32_t pll0_status;
    uint32_t mvs0c_gdscr;
    uint32_t mvs0_gdscr;
    uint32_t mvs0c_cbcr;
    uint32_t mvs0_cbcr;
    uint32_t mvs0_rcg_cmd;
    uint32_t cc_ahb_cbcr;
    uint32_t cc_xo_cbcr;
    int venus_read;
    uint32_t hw_version;
    uint32_t intr_status;
    uint32_t scia_cmd_arg0;
};

static inline int venus_cbcr_on(uint32_t cbcr) {
    return (cbcr & VENUS_CBCR_CLK_OFF) == 0u;
}

static inline int venus_cbcr_enabled(uint32_t cbcr) {
    return (cbcr & VENUS_CBCR_ENABLE) != 0u;
}

static inline int venus_gdsc_on(uint32_t gdscr) {
    return (gdscr & VENUS_GDSC_PWR_ON) != 0u;
}

static inline void venus_decode_hw_version(uint32_t ver, uint32_t *major, uint32_t *minor, uint32_t *step) {
    if (major) *major = (ver & 0x78000000u) >> 28;
    if (minor) *minor = (ver & 0x0fff0000u) >> 16;
    if (step)  *step  = ver & 0x0000ffffu;
}

// Stage 1: read-only snapshot, strictly respecting clock/GDSC bus-hang prerequisites.
static inline void venus_snapshot_read(const struct venus_io *io, unsigned have_mask, struct venus_snapshot *s) {
    memset(s, 0, sizeof(*s));
    if (!(have_mask & (1u << VENUS_WIN_GCC))) return;

    s->gcc_ahb         = io->rd32(io->ctx, VENUS_WIN_GCC, VENUS_GCC_VIDEO_AHB_CBCR);
    s->gcc_qmip_cvp    = io->rd32(io->ctx, VENUS_WIN_GCC, VENUS_GCC_QMIP_CVP_AHB_CBCR);
    s->gcc_qmip_vcodec = io->rd32(io->ctx, VENUS_WIN_GCC, VENUS_GCC_QMIP_VCODEC_AHB_CBCR);
    s->gcc_axi0        = io->rd32(io->ctx, VENUS_WIN_GCC, VENUS_GCC_VIDEO_AXI0_CBCR);
    s->gcc_xo          = io->rd32(io->ctx, VENUS_WIN_GCC, VENUS_GCC_VIDEO_XO_CBCR);

    if ((have_mask & (1u << VENUS_WIN_VIDEOCC)) && venus_cbcr_enabled(s->gcc_ahb)) {
        s->videocc_read = 1;
        s->pll0_mode    = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_MODE);
        s->pll0_opmode  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_OPMODE);
        s->pll0_status  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_STATUS);
        s->mvs0c_gdscr  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_GDSCR);
        s->mvs0_gdscr   = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_GDSCR);
        s->mvs0c_cbcr   = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_CBCR);
        s->mvs0_cbcr    = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CBCR);
        s->mvs0_rcg_cmd = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CMD_RCGR);
        s->cc_ahb_cbcr  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_AHB_CBCR);
        s->cc_xo_cbcr   = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_XO_CBCR);
    }

    if ((have_mask & (1u << VENUS_WIN_MMIO)) && s->videocc_read &&
        venus_cbcr_on(s->gcc_axi0) && venus_gdsc_on(s->mvs0c_gdscr) && venus_cbcr_on(s->mvs0c_cbcr)) {
        s->venus_read    = 1;
        s->hw_version    = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_HW_VERSION);
        s->intr_status   = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_STATUS);
        s->scia_cmd_arg0 = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG0);
    }
}

static inline int venus_poll_mask_eq(const struct venus_io *io, unsigned win, uint32_t off,
                                     uint32_t mask, uint32_t want, unsigned max_polls, unsigned step_us) {
    for (unsigned i = 0; i < max_polls; ++i) {
        if ((io->rd32(io->ctx, win, off) & mask) == want) return 0;
        if (io->delay_us) io->delay_us(io->ctx, step_us);
    }
    return -1;
}

static inline int venus_enable_cbcr(const struct venus_io *io, unsigned win, uint32_t off, int check_clk_off) {
    uint32_t v = io->rd32(io->ctx, win, off);
    if (!(v & VENUS_CBCR_ENABLE)) {
        io->wr32(io->ctx, win, off, v | VENUS_CBCR_ENABLE);
    }
    if (!check_clk_off) return 0;
    return venus_poll_mask_eq(io, win, off, VENUS_CBCR_CLK_OFF, 0u, 200u, 5u);
}

static inline int venus_enable_gdsc(const struct venus_io *io, uint32_t gdscr_off) {
    uint32_t v = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, gdscr_off);
    if (venus_gdsc_on(v)) return 0;
    v &= ~VENUS_GDSC_SW_COLLAPSE;
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, gdscr_off, v);
    if (io->delay_us) io->delay_us(io->ctx, 1u);
    return venus_poll_mask_eq(io, VENUS_WIN_VIDEOCC, gdscr_off, VENUS_GDSC_PWR_ON, VENUS_GDSC_PWR_ON, 250u, 10u);
}

// Configure and lock Lucid Alpha PLL0 (videocc + 0x42c) at 720 MHz (L=0x25, alpha=0x8000),
// matching videocc-sm8250.c:33-42 and clk-alpha-pll.c:clk_trion_pll_configure + clk_trion_pll_enable.
static inline int venus_configure_enable_pll0(const struct venus_io *io) {
    const uint32_t b = VENUS_CC_PLL0_BASE;
    uint32_t mode = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE);
    uint32_t opmode = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_OPMODE);

    // If bootloader already left PLL0 running and locked with OUTCTRL set, do not disrupt active RCGs.
    if ((opmode & VENUS_PLL_OPMODE_RUN) && (mode & VENUS_PLL_MODE_OUTCTRL) && (mode & VENUS_PLL_MODE_LOCK_DET)) {
        return 0;
    }

    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_L_VAL, VENUS_PLL0_CFG_L);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_CAL_L_VAL, VENUS_PLL0_CFG_CAL_L);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_ALPHA_VAL, VENUS_PLL0_CFG_ALPHA);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_CONFIG_CTL, VENUS_PLL0_CFG_CONFIG_CTL);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_CONFIG_CTL_U, VENUS_PLL0_CFG_CONFIG_CTL_HI);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_CONFIG_CTL_U1, VENUS_PLL0_CFG_CONFIG_CTL_HI1);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_USER_CTL, VENUS_PLL0_CFG_USER_CTL);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_USER_CTL_U, VENUS_PLL0_CFG_USER_CTL_HI);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_USER_CTL_U1, VENUS_PLL0_CFG_USER_CTL_HI1);

    mode |= VENUS_PLL_MODE_UPDATE_BYPASS;
    mode &= ~VENUS_PLL_MODE_OUTCTRL;
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE, mode);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_OPMODE, VENUS_PLL_OPMODE_STANDBY);
    mode |= VENUS_PLL_MODE_RESET_N;
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE, mode);

    // Transition to RUN and wait for LOCK_DET
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_OPMODE, VENUS_PLL_OPMODE_RUN);
    if (venus_poll_mask_eq(io, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE,
                           VENUS_PLL_MODE_LOCK_DET, VENUS_PLL_MODE_LOCK_DET, 100u, 5u) != 0) {
        return -11;
    }

    uint32_t uctl = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_USER_CTL);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_USER_CTL, uctl | VENUS_PLL_USER_CTL_OUT_MASK);
    mode = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, b + VENUS_PLL_OFF_MODE, mode | VENUS_PLL_MODE_OUTCTRL);
    return 0;
}

// Stage 2: enable GCC video branches, Lucid PLL0, video_cc_mvs0_clk_src, MVS0C/MVS0 GDSCs, and core/vcodec clocks.
struct venus_clock_report {
    unsigned step_failed; // 0 = success, 1..9 = step index
    uint32_t pll0_mode;
    uint32_t mvs0c_gdscr;
    uint32_t mvs0_gdscr;
    uint32_t mvs0c_cbcr;
    uint32_t mvs0_cbcr;
    uint32_t mvs0c_div_ro;
    uint32_t mvs0_div_ro;
};

static inline int venus_power_clocks_enable(const struct venus_io *io, struct venus_clock_report *rep) {
    memset(rep, 0, sizeof(*rep));

    // Step 1: GCC_VIDEO_AHB_CLK (critical CBCR), GCC_VIDEO_XO_CLK, GCC_VIDEO_AXI0_CLK
    if (venus_enable_cbcr(io, VENUS_WIN_GCC, VENUS_GCC_VIDEO_AHB_CBCR, 0) != 0) { rep->step_failed = 1; return -1; }
    if (venus_enable_cbcr(io, VENUS_WIN_GCC, VENUS_GCC_VIDEO_XO_CBCR, 1) != 0)  { rep->step_failed = 2; return -2; }
    if (venus_enable_cbcr(io, VENUS_WIN_GCC, VENUS_GCC_VIDEO_AXI0_CBCR, 1) != 0){ rep->step_failed = 3; return -3; }

    // Step 2: videocc critical CBCRs (VIDEO_CC_AHB_CLK, VIDEO_CC_XO_CLK)
    if (venus_enable_cbcr(io, VENUS_WIN_VIDEOCC, VENUS_CC_AHB_CBCR, 0) != 0)    { rep->step_failed = 4; return -4; }
    if (venus_enable_cbcr(io, VENUS_WIN_VIDEOCC, VENUS_CC_XO_CBCR, 0) != 0)     { rep->step_failed = 4; return -4; }

    // Step 3: Lucid Alpha PLL0 (720 MHz)
    if (venus_configure_enable_pll0(io) != 0) { rep->step_failed = 5; return -5; }
    rep->pll0_mode = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_PLL0_BASE + VENUS_PLL_OFF_MODE);

    // Step 4: video_cc_mvs0_clk_src -> VIDEO_PLL0_OUT_MAIN (parent 1, HID=1 -> 720 MHz -> 240 MHz OPP after RO /3)
    uint32_t cmd = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CMD_RCGR);
    uint32_t cfg = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CFG_RCGR);
    cfg = (cfg & ~VENUS_RCG_CFG_CLEAR) | (VENUS_RCG_SRC_SEL_PLL0 << 8) | VENUS_RCG_HID_DIV1;
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CFG_RCGR, cfg);
    io->wr32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CMD_RCGR, cmd | VENUS_RCG_CMD_ROOT_EN | VENUS_RCG_CMD_UPDATE);
    if (venus_poll_mask_eq(io, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CMD_RCGR, VENUS_RCG_CMD_UPDATE, 0u, 100u, 5u) != 0) {
        rep->step_failed = 6;
        return -6;
    }

    // Step 5: Power on MVS0C_GDSC ("venus") and MVS0_GDSC ("vcodec0")
    if (venus_enable_gdsc(io, VENUS_CC_MVS0C_GDSCR) != 0) { rep->step_failed = 7; return -7; }
    if (venus_enable_gdsc(io, VENUS_CC_MVS0_GDSCR) != 0)  { rep->step_failed = 8; return -8; }
    rep->mvs0c_gdscr = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_GDSCR);
    rep->mvs0_gdscr  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_GDSCR);

    // Step 6: Enable VIDEO_CC_MVS0C_CLK (core) and VIDEO_CC_MVS0_CLK (vcodec0_core)
    if (venus_enable_cbcr(io, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_CBCR, 1) != 0) { rep->step_failed = 9; return -9; }
    if (venus_enable_cbcr(io, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CBCR, 1) != 0)  { rep->step_failed = 10; return -10; }

    rep->mvs0c_cbcr   = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_CBCR);
    rep->mvs0_cbcr    = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_CBCR);
    rep->mvs0c_div_ro = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0C_DIV2_RO) & 0x3u;
    rep->mvs0_div_ro  = io->rd32(io->ctx, VENUS_WIN_VIDEOCC, VENUS_CC_MVS0_DIV_RO) & 0x3u;
    return 0;
}

// ============================================================================
// 7. apps_smmu Dual-SID Bypass (0x2100 & 0x2500) + 32-bit DMA Range Guard
// ============================================================================

static inline int venus_dma_range_valid(uint64_t dma_addr, uint64_t bytes) {
    return sm8250_dma_window_valid(dma_addr, bytes, VENUS_DMA_ADDR_LIMIT, 1ULL);
}

static inline int venus_dma_buffer_valid(uint64_t dma_addr, uint64_t bytes) {
    return sm8250_dma_window_valid(dma_addr, bytes, VENUS_DMA_ADDR_LIMIT, SM8250_DMA_PAGE_SIZE);
}

struct venus_smmu_result {
    struct smmu_plan primary;
    struct smmu_plan secondary;
    const char *error;
};

static inline int venus_smmu_configure_streams(const struct smmu_io *io, uint64_t dma_addr, uint64_t bytes,
                                               struct venus_smmu_result *out) {
    memset(out, 0, sizeof(*out));
    if (!venus_dma_range_valid(dma_addr, bytes)) {
        out->error = "DMA exceeds SM8250 Venus 0xe0000000 limit";
        return -1;
    }
    out->primary = smmu_plan_bypass(io, VENUS_SMMU_SID_PRIMARY, dma_addr, bytes);
    if (out->primary.error) { out->error = out->primary.error; return -2; }
    out->error = smmu_configure_bypass(io, &out->primary, VENUS_SMMU_SID_PRIMARY);
    if (out->error) return -3;

    out->secondary = smmu_plan_bypass(io, VENUS_SMMU_SID_SECONDARY, dma_addr, bytes);
    if (out->secondary.error) { out->error = out->secondary.error; return -4; }
    out->error = smmu_configure_bypass(io, &out->secondary, VENUS_SMMU_SID_SECONDARY);
    if (out->error) return -5;

    return 0;
}

// ============================================================================
// 8. Pure PIL ELF32 Xtensa (e_machine == 94) Firmware Validator
// ============================================================================

#define VENUS_ELF_MACHINE_XTENSA        94u
#define VENUS_ELF_PT_LOAD               1u
#define VENUS_QCOM_SEG_HASH             2u
#define VENUS_QCOM_SEG_RELOCATABLE      (1u << 27)
#define VENUS_ELF_MAX_PHDRS             32u

struct venus_elf_info {
    uint32_t entry;
    uint32_t phoff;
    uint16_t phnum;
    uint16_t hash_idx;
    uint32_t ehdr_filesz;
    uint32_t hash_offset;
    uint32_t hash_filesz;
    uint32_t load_lo;
    uint32_t load_hi;
    uint32_t load_span;
    uint32_t loadable_count;
    int relocatable;
};

static inline uint16_t venus_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t venus_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int venus_elf_validate_mbn(const uint8_t *fw, size_t size, struct venus_elf_info *info) {
    memset(info, 0, sizeof(*info));
    if (!fw || size < 52u) return -1;
    if (fw[0] != 0x7fu || fw[1] != 'E' || fw[2] != 'L' || fw[3] != 'F') return -2;
    if (fw[4] != 1u || fw[5] != 1u) return -3; // ELF32 little-endian

    uint16_t machine = venus_le16(fw + 18);
    if (machine != VENUS_ELF_MACHINE_XTENSA) return -4;

    uint32_t entry = venus_le32(fw + 24);
    uint32_t phoff = venus_le32(fw + 28);
    uint16_t phent = venus_le16(fw + 42);
    uint16_t phnum = venus_le16(fw + 44);
    if (phent != 32u || phnum < 2u || phnum > VENUS_ELF_MAX_PHDRS) return -5;
    if ((uint64_t)phoff + (uint64_t)phnum * 32ULL > (uint64_t)size) return -6;

    uint32_t lo = 0xffffffffu;
    uint32_t hi = 0u;
    uint16_t hash_idx = 0u;
    uint32_t loadable = 0u;
    int reloc = 0;

    uint32_t ph0_type = venus_le32(fw + phoff);
    uint32_t ph0_filesz = venus_le32(fw + phoff + 16);
    if (ph0_type == VENUS_ELF_PT_LOAD || ph0_filesz == 0u || ph0_filesz > size) return -7;

    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t *ph = fw + phoff + (size_t)i * 32u;
        uint32_t p_type   = venus_le32(ph + 0);
        uint32_t p_offset = venus_le32(ph + 4);
        uint32_t p_paddr  = venus_le32(ph + 12);
        uint32_t p_filesz = venus_le32(ph + 16);
        uint32_t p_memsz  = venus_le32(ph + 20);
        uint32_t p_flags  = venus_le32(ph + 24);
        uint32_t seg_type = (p_flags >> 24) & 7u;

        if (p_filesz > 0u && ((uint64_t)p_offset + (uint64_t)p_filesz > (uint64_t)size)) return -8;
        if (i > 0u && seg_type == VENUS_QCOM_SEG_HASH && hash_idx == 0u) {
            hash_idx = i;
            info->hash_offset = p_offset;
            info->hash_filesz = p_filesz;
        }
        if (p_type != VENUS_ELF_PT_LOAD || seg_type == VENUS_QCOM_SEG_HASH || p_memsz == 0u) continue;
        if (p_filesz > p_memsz) return -9;
        if (p_flags & VENUS_QCOM_SEG_RELOCATABLE) reloc = 1;

        uint64_t end64 = ((uint64_t)p_paddr + (uint64_t)p_memsz + 0xfffULL) & ~0xfffULL;
        if (end64 > 0xffffffffULL) return -10;
        if (p_paddr < lo) lo = p_paddr;
        if ((uint32_t)end64 > hi) hi = (uint32_t)end64;
        ++loadable;
    }

    if (hash_idx == 0u || info->hash_filesz == 0u) return -11;
    if (loadable == 0u || lo >= hi) return -12;
    uint32_t span = hi - lo;
    if ((uint64_t)span > VENUS_FW_MEM_SIZE) return -13;

    info->entry = entry;
    info->phoff = phoff;
    info->phnum = phnum;
    info->hash_idx = hash_idx;
    info->ehdr_filesz = ph0_filesz;
    info->load_lo = lo;
    info->load_hi = hi;
    info->load_span = span;
    info->loadable_count = loadable;
    info->relocatable = reloc;
    return 0;
}

// ============================================================================
// 9. Iris2 (V6) Boot Core & AXI Halt Sequences (hfi_venus.c:456-593)
// ============================================================================

static inline int venus_iris2_boot_core(const struct venus_io *io, uint32_t qtbl_da,
                                        uint32_t shared_qsize, uint32_t sfr_da, uint32_t *out_hw_ver) {
    if (!venus_dma_range_valid(qtbl_da, shared_qsize)) return -1;
    if (sfr_da && !venus_dma_range_valid(sfr_da, VENUS_SFR_SIZE)) return -2;

    // sm8250_reg_preset[] = { { 0xb0088, 0 } } (core.c:840)
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_SM8250_PRESET_0, 0u);

    // Program UC_REGION + queue table + SFR (hfi_venus.c:533-538)
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_UC_REGION_ADDR, qtbl_da);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_UC_REGION_SIZE, shared_qsize);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG2, qtbl_da);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG1, 0x01u);
    if (sfr_da) {
        io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_SFR_ADDR, sfr_da);
    }

    // Unmask A2H CPU + V6 watchdog interrupts (hfi_venus.c:466-474)
    uint32_t mask_val = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_MASK);
    mask_val &= ~(VENUS_WRAPPER_INTR_A2HWD_V6 | VENUS_WRAPPER_INTR_A2H);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_MASK, mask_val);

    // Trigger firmware boot & poll CPU_CS_SCIACMDARG0 (hfi_venus.c:478-492)
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_VIDC_CTRL_INIT, VENUS_CTRL_INIT_CTRL_BIT);
    uint32_t ctrl_status = 0u;
    for (unsigned tries = 0; tries < 100u; ++tries) {
        ctrl_status = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_SCIACMDARG0);
        if ((ctrl_status & VENUS_SCIACMDARG0_ERR_MASK) == VENUS_SCIACMDARG0_ERR_UC_REGION) {
            return -3; // invalid UC_REGION
        }
        if (ctrl_status != 0u) break;
        if (io->delay_us) io->delay_us(io->ctx, 500u);
    }
    if (ctrl_status == 0u) return -4; // timeout

    // Iris2 post-boot H2X doorbell enable & X2RPMH unmask (hfi_venus.c:494-497)
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_H2XSOFTINTEN, 0x1u);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_X2RPMH_V6, 0x0u);

    if (out_hw_ver) {
        *out_hw_ver = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_HW_VERSION);
    }
    return 0;
}

static inline void venus_iris2_ring_doorbell(const struct venus_io *io) {
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_IC_SOFTINT_V6, VENUS_CPU_IC_SOFTINT_H2A_V6);
}

static inline uint32_t venus_iris2_ack_irq(const struct venus_io *io) {
    uint32_t status = io->rd32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_INTR_STATUS);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_A2HSOFTINTCLR, 1u);
    return status;
}

static inline int venus_iris2_halt_axi(const struct venus_io *io) {
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_CPU_CS_X2RPMH_V6, 0x3u);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_AON_MVP_LPI_CTRL, 0x1u);
    if (venus_poll_mask_eq(io, VENUS_WIN_MMIO, VENUS_REG_AON_MVP_LPI_STAT, 1u, 1u, 100u, 50u) != 0) {
        return -1;
    }
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_DBLP_CTRL_V6, 0x7u);
    io->wr32(io->ctx, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_DBLP_CTRL_V6, 0x0u);
    if (venus_poll_mask_eq(io, VENUS_WIN_MMIO, VENUS_REG_WRAPPER_DBLP_STAT_V6, 0xffffffffu, 0u, 100u, 50u) != 0) {
        return -2;
    }
    return 0;
}

// ============================================================================
// 10. Pure HFI v4 / v6xx Shared Queue Ring Engine (hfi_venus.c:162-332, 747-843)
// ============================================================================

struct venus_hfi_queue {
    struct venus_hfi_qhdr *qhdr;
    uint8_t *kva;
    uint32_t da;
    uint32_t size_bytes;
};

struct venus_hfi_ring_ctx {
    struct venus_hfi_qtable_hdr *tbl_hdr;
    uint8_t *base_kva;
    uint32_t base_da;
    uint32_t total_bytes;
    struct venus_hfi_queue q[VENUS_IFACEQ_NUM];
};

static inline uint32_t venus_hfi_table_header_bytes(void) {
    return (uint32_t)(sizeof(struct venus_hfi_qtable_hdr) + sizeof(struct venus_hfi_qhdr) * VENUS_IFACEQ_NUM);
}

static inline int venus_hfi_ring_init(struct venus_hfi_ring_ctx *ctx, void *mem_kva, uint32_t mem_da,
                                      uint32_t per_queue_bytes) {
    memset(ctx, 0, sizeof(*ctx));
    if (!mem_kva || per_queue_bytes < 64u || (per_queue_bytes & 3u) != 0u) return -1;

    uint32_t tbl_bytes = venus_hfi_table_header_bytes();
    uint32_t total = tbl_bytes + per_queue_bytes * VENUS_IFACEQ_NUM;
    if (!venus_dma_range_valid(mem_da, total)) return -2;

    uint8_t *base = (uint8_t *)mem_kva;
    memset(base, 0, total);

    ctx->base_kva = base;
    ctx->base_da = mem_da;
    ctx->total_bytes = total;
    ctx->tbl_hdr = (struct venus_hfi_qtable_hdr *)base;

    ctx->tbl_hdr->version = 0u;
    ctx->tbl_hdr->size = tbl_bytes;
    ctx->tbl_hdr->qhdr0_offset = (uint32_t)sizeof(struct venus_hfi_qtable_hdr);
    ctx->tbl_hdr->qhdr_size = (uint32_t)sizeof(struct venus_hfi_qhdr);
    ctx->tbl_hdr->num_q = VENUS_IFACEQ_NUM;
    ctx->tbl_hdr->num_active_q = VENUS_IFACEQ_NUM;

    uint32_t off = tbl_bytes;
    for (unsigned i = 0; i < VENUS_IFACEQ_NUM; ++i) {
        struct venus_hfi_qhdr *qh = (struct venus_hfi_qhdr *)(base + sizeof(struct venus_hfi_qtable_hdr) +
                                                              i * sizeof(struct venus_hfi_qhdr));
        ctx->q[i].qhdr = qh;
        ctx->q[i].kva = base + off;
        ctx->q[i].da = mem_da + off;
        ctx->q[i].size_bytes = per_queue_bytes;
        off += per_queue_bytes;

        qh->status = 1u;
        qh->start_addr = ctx->q[i].da;
        qh->type = VENUS_QHDR_TYPE_DEFAULT |
                   (i == VENUS_IFACEQ_CMD_IDX ? VENUS_QHDR_TYPE_CMD_Q :
                    i == VENUS_IFACEQ_MSG_IDX ? VENUS_QHDR_TYPE_MSG_Q : VENUS_QHDR_TYPE_DBG_Q);
        qh->q_size = per_queue_bytes >> 2;
        qh->pkt_size = 0u;
        qh->rx_wm = 1u;
        qh->tx_wm = 1u;
        // hfi_venus.c:824-828: debug queue leaves rx_req = 0 to avoid spurious interrupts.
        qh->rx_req = (i == VENUS_IFACEQ_DBG_IDX) ? 0u : 1u;
        qh->tx_req = 0u;
        qh->read_idx = 0u;
        qh->write_idx = 0u;
    }
    return 0;
}

// Push a 4-byte-aligned HFI packet into a ring queue. Returns 0 on success, -28 (ENOSPC) if full, <0 on invalid args.
static inline int venus_hfi_queue_write(struct venus_hfi_queue *q, const void *pkt, uint32_t *out_rx_req) {
    if (!q || !q->kva || !q->qhdr || !pkt) return -22;
    struct venus_hfi_qhdr *qh = q->qhdr;

    uint32_t pkt_bytes = 0u;
    memcpy(&pkt_bytes, pkt, sizeof(pkt_bytes));
    if (pkt_bytes < VENUS_IFACEQ_MIN_PKT_BYTES || (pkt_bytes & 3u) != 0u || pkt_bytes > VENUS_IFACEQ_MAX_PKT_BYTES) {
        return -22;
    }

    uint32_t dwords = pkt_bytes >> 2;
    uint32_t qsize = qh->q_size;
    uint32_t rd_idx = qh->read_idx;
    uint32_t wr_idx = qh->write_idx;
    if (qsize == 0u || (qsize << 2) > q->size_bytes || rd_idx >= qsize || wr_idx >= qsize) return -22;

    uint32_t empty_space = (wr_idx >= rd_idx) ? (qsize - (wr_idx - rd_idx)) : (rd_idx - wr_idx);
    if (empty_space <= dwords) {
        qh->tx_req = 1u;
        return -28; // ENOSPC
    }
    qh->tx_req = 0u;

    uint32_t new_wr = wr_idx + dwords;
    const uint8_t *src = (const uint8_t *)pkt;
    if (new_wr < qsize) {
        memcpy(q->kva + (wr_idx << 2), src, pkt_bytes);
    } else {
        new_wr -= qsize;
        uint32_t first_bytes = (dwords - new_wr) << 2;
        memcpy(q->kva + (wr_idx << 2), src, first_bytes);
        if (new_wr > 0u) {
            memcpy(q->kva, src + first_bytes, new_wr << 2);
        }
    }

    qh->write_idx = new_wr;
    if (out_rx_req) *out_rx_req = qh->rx_req ? 1u : 0u;
    return 0;
}

// Pop one HFI packet from a ring queue. Returns 0 on success, -61 (ENODATA) if empty, -74 (EBADMSG) on corrupt packet.
static inline int venus_hfi_queue_read(struct venus_hfi_queue *q, void *out_pkt, uint32_t out_cap_bytes,
                                       uint32_t *out_tx_req) {
    if (!q || !q->kva || !q->qhdr || !out_pkt || out_cap_bytes < VENUS_IFACEQ_MIN_PKT_BYTES) return -22;
    struct venus_hfi_qhdr *qh = q->qhdr;

    uint32_t qsize = qh->q_size;
    uint32_t rd_idx = qh->read_idx;
    uint32_t wr_idx = qh->write_idx;
    // hfi_venus.c:261-269: request doorbell on empty MSG_Q (and CMD_Q in loopback tests), never on DBG_Q.
    uint32_t recv_req = ((qh->type & 0xffu) != VENUS_QHDR_TYPE_DBG_Q) ? 1u : 0u;
    if (qsize == 0u || (qsize << 2) > q->size_bytes || rd_idx >= qsize || wr_idx >= qsize) return -22;

    if (rd_idx == wr_idx) {
        qh->rx_req = recv_req;
        if (out_tx_req) *out_tx_req = 0u;
        return -61; // ENODATA
    }

    uint32_t pkt_bytes = 0u;
    memcpy(&pkt_bytes, q->kva + (rd_idx << 2), sizeof(pkt_bytes));
    uint32_t dwords = pkt_bytes >> 2;
    uint32_t used_dwords = (wr_idx >= rd_idx) ? (wr_idx - rd_idx) : (qsize - (rd_idx - wr_idx));

    int ret = 0;
    uint32_t new_rd = rd_idx + dwords;
    if (dwords < 2u || (pkt_bytes & 3u) != 0u || pkt_bytes > out_cap_bytes || dwords > used_dwords) {
        // Drop corrupt queue tail just like hfi_venus.c:302-304
        new_rd = wr_idx;
        ret = -74; // EBADMSG
    } else if (new_rd < qsize) {
        memcpy(out_pkt, q->kva + (rd_idx << 2), pkt_bytes);
    } else {
        new_rd -= qsize;
        uint32_t first_bytes = (dwords - new_rd) << 2;
        memcpy(out_pkt, q->kva + (rd_idx << 2), first_bytes);
        if (new_rd > 0u) {
            memcpy((uint8_t *)out_pkt + first_bytes, q->kva, new_rd << 2);
        }
    }

    qh->read_idx = new_rd;
    qh->rx_req = (qh->read_idx != qh->write_idx) ? 0u : recv_req;
    if (out_tx_req) *out_tx_req = qh->tx_req ? 1u : 0u;
    return ret;
}

// ============================================================================
// 11. Pure HFI Packet Builders & Response/Event Parsers
// ============================================================================

static inline void venus_pkt_sys_init(struct venus_hfi_sys_init_pkt *p) {
    memset(p, 0, sizeof(*p));
    p->hdr.size = (uint32_t)sizeof(*p);
    p->hdr.pkt_type = HFI_CMD_SYS_INIT;
    p->arch_type = HFI_VIDEO_ARCH_OX;
}

static inline void venus_pkt_sys_image_version(struct venus_hfi_sys_get_prop_pkt *p) {
    memset(p, 0, sizeof(*p));
    p->hdr.size = (uint32_t)sizeof(*p);
    p->hdr.pkt_type = HFI_CMD_SYS_GET_PROPERTY;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_SYS_IMAGE_VERSION;
}

static inline void venus_pkt_sys_ping(struct venus_hfi_sys_ping_pkt *p, uint32_t cookie) {
    memset(p, 0, sizeof(*p));
    p->hdr.size = (uint32_t)sizeof(*p);
    p->hdr.pkt_type = HFI_CMD_SYS_PING;
    p->client_data = cookie;
}

static inline void venus_pkt_sys_pc_prep(struct venus_hfi_pkt_hdr *p) {
    p->size = (uint32_t)sizeof(*p);
    p->pkt_type = HFI_CMD_SYS_PC_PREP;
}

static inline int venus_codec_supported(uint32_t session_type, uint32_t codec) {
    if (session_type == HFI_SESSION_TYPE_DEC) {
        return codec == HFI_VIDEO_CODEC_H264 || codec == HFI_VIDEO_CODEC_HEVC ||
               codec == HFI_VIDEO_CODEC_VP9  || codec == HFI_VIDEO_CODEC_VP8;
    }
    if (session_type == HFI_SESSION_TYPE_ENC) {
        return codec == HFI_VIDEO_CODEC_H264 || codec == HFI_VIDEO_CODEC_HEVC ||
               codec == HFI_VIDEO_CODEC_VP8;
    }
    return 0;
}

static inline int venus_pkt_session_init(struct venus_hfi_session_init_pkt *p, uint32_t session_id,
                                         uint32_t session_type, uint32_t codec) {
    if (!p || !session_id || !venus_codec_supported(session_type, codec)) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SYS_SESSION_INIT;
    p->shdr.session_id = session_id;
    p->session_domain = session_type;
    p->session_codec = codec;
    return 0;
}

static inline void venus_pkt_session_cmd(struct venus_hfi_session_hdr *p, uint32_t session_id, uint32_t pkt_type) {
    p->hdr.size = (uint32_t)sizeof(*p);
    p->hdr.pkt_type = pkt_type;
    p->session_id = session_id;
}

static inline void venus_pkt_session_set_framesize(struct venus_hfi_session_prop_framesize_pkt *p,
                                                   uint32_t session_id, uint32_t buf_type,
                                                   uint32_t width, uint32_t height) {
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_FRAME_SIZE;
    p->buffer_type = buf_type;
    p->width = width;
    p->height = height;
}

static inline int venus_color_fmt_is_linear(uint32_t color_fmt) {
    return color_fmt == HFI_COLOR_FORMAT_NV12 || color_fmt == HFI_COLOR_FORMAT_P010;
}

static inline int venus_pkt_session_set_format(struct venus_hfi_session_prop_format_pkt *p,
                                               uint32_t session_id, uint32_t buf_type, uint32_t color_fmt) {
    if (!p || !session_id || !venus_color_fmt_is_linear(color_fmt)) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_UNCOMPRESSED_FMT_SEL;
    p->buffer_type = buf_type;
    p->format = color_fmt;
    return 0;
}

static inline void venus_pkt_session_set_secure(struct venus_hfi_session_prop_u32_pkt *p,
                                                uint32_t session_id, uint32_t secure) {
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_SECURE_SESSION;
    p->value = secure ? 1u : 0u;
}

static inline void venus_pkt_session_set_bufcount(struct venus_hfi_session_prop_bufcount_pkt *p,
                                                  uint32_t session_id, uint32_t buf_type, uint32_t count) {
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_BUFFER_COUNT_ACTUAL;
    p->buffer_type = buf_type;
    p->count_actual = count;
}

static inline int venus_pkt_session_etb_dec(struct venus_hfi_session_etb_dec_pkt *p, uint32_t session_id,
                                            uint64_t dma_addr, uint32_t alloc_len, uint32_t filled_len,
                                            uint32_t offset, uint64_t timestamp_us, uint32_t flags, uint32_t tag) {
    if (!p || !session_id || (alloc_len && !venus_dma_range_valid(dma_addr, alloc_len))) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_EMPTY_BUFFER;
    p->shdr.session_id = session_id;
    p->time_stamp_hi = (uint32_t)(timestamp_us >> 32);
    p->time_stamp_lo = (uint32_t)(timestamp_us & 0xffffffffu);
    p->flags = flags;
    p->offset = offset;
    p->alloc_len = alloc_len;
    p->filled_len = filled_len;
    p->input_tag = tag;
    p->packet_buffer = (uint32_t)dma_addr;
    return 0;
}

static inline int venus_pkt_session_etb_enc(struct venus_hfi_session_etb_enc_pkt *p, uint32_t session_id,
                                            uint64_t dma_addr, uint32_t alloc_len, uint32_t filled_len,
                                            uint32_t offset, uint64_t timestamp_us, uint32_t flags, uint32_t tag) {
    if (!p || !session_id || !venus_dma_range_valid(dma_addr, alloc_len)) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_EMPTY_BUFFER;
    p->shdr.session_id = session_id;
    p->view_id = 0u;
    p->time_stamp_hi = (uint32_t)(timestamp_us >> 32);
    p->time_stamp_lo = (uint32_t)(timestamp_us & 0xffffffffu);
    p->flags = flags;
    p->alloc_len = alloc_len;
    p->filled_len = filled_len;
    p->offset = offset;
    p->input_tag = tag;
    p->packet_buffer = (uint32_t)dma_addr;
    return 0;
}

static inline int venus_pkt_session_ftb(struct venus_hfi_session_ftb_pkt *p, uint32_t session_id,
                                        uint32_t stream_id, uint64_t dma_addr, uint32_t alloc_len, uint32_t tag) {
    if (!p || !session_id || !venus_dma_range_valid(dma_addr, alloc_len)) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_FILL_BUFFER;
    p->shdr.session_id = session_id;
    p->stream_id = stream_id;
    p->offset = 0u;
    p->alloc_len = alloc_len;
    p->filled_len = 0u;
    p->output_tag = tag;
    p->packet_buffer = (uint32_t)dma_addr;
    return 0;
}

static inline void venus_pkt_session_flush(struct venus_hfi_session_flush_pkt *p, uint32_t session_id,
                                           uint32_t flush_type) {
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_FLUSH;
    p->shdr.session_id = session_id;
    p->flush_type = flush_type;
}

// Decoded HFI response/event summary
struct venus_hfi_msg_info {
    uint32_t pkt_type;
    uint32_t session_id;
    uint32_t error_type;
    uint32_t event_id;
    uint32_t tag;
    uint32_t dma_addr;
    uint32_t filled_len;
    uint32_t offset;
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint64_t timestamp_us;
};

static inline int venus_hfi_parse_msg(const void *pkt, uint32_t pkt_bytes, int is_encoder,
                                      struct venus_hfi_msg_info *out) {
    memset(out, 0, sizeof(*out));
    if (!pkt || pkt_bytes < sizeof(struct venus_hfi_pkt_hdr)) return -22;

    const uint8_t *b = (const uint8_t *)pkt;
    uint32_t size = venus_le32(b + 0);
    uint32_t type = venus_le32(b + 4);
    if (size < sizeof(struct venus_hfi_pkt_hdr) || size > pkt_bytes) return -74;
    out->pkt_type = type;

    switch (type) {
    case HFI_MSG_SYS_INIT:
        if (size < 16u) return -74;
        out->error_type = venus_le32(b + 8);
        return 0;
    case HFI_MSG_SYS_PING_ACK:
        if (size < 12u) return -74;
        out->tag = venus_le32(b + 8);
        return 0;
    case HFI_MSG_SYS_PC_PREP:
        if (size < 12u) return -74;
        out->error_type = venus_le32(b + 8);
        return 0;
    case HFI_MSG_SYS_SESSION_INIT:
    case HFI_MSG_SYS_SESSION_END:
    case HFI_MSG_SESSION_LOAD_RESOURCES:
    case HFI_MSG_SESSION_START:
    case HFI_MSG_SESSION_STOP:
    case HFI_MSG_SESSION_FLUSH:
    case HFI_MSG_SESSION_RELEASE_RESOURCES:
    case HFI_MSG_SESSION_RELEASE_BUFFERS:
        if (size < 16u) return -74;
        out->session_id = venus_le32(b + 8);
        out->error_type = venus_le32(b + 12);
        return 0;
    case HFI_MSG_SESSION_EMPTY_BUFFER:
        // hfi_msg_session_empty_buffer_done_pkt: shdr(12) + error_type(4) + offset(4) + filled_len(4) + input_tag(4) + packet_buffer(4)
        if (size < 32u) return -74;
        out->session_id = venus_le32(b + 8);
        out->error_type = venus_le32(b + 12);
        out->offset     = venus_le32(b + 16);
        out->filled_len = venus_le32(b + 20);
        out->tag        = venus_le32(b + 24);
        out->dma_addr   = venus_le32(b + 28);
        return 0;
    case HFI_MSG_SESSION_FILL_BUFFER:
        if (is_encoder) {
            // hfi_msg_session_fbd_compressed_pkt (72 B base)
            if (size < 72u) return -74;
            out->session_id   = venus_le32(b + 8);
            out->timestamp_us = ((uint64_t)venus_le32(b + 12) << 32) | venus_le32(b + 16);
            out->error_type   = venus_le32(b + 20);
            out->flags        = venus_le32(b + 24);
            out->offset       = venus_le32(b + 40);
            out->filled_len   = venus_le32(b + 48);
            out->tag          = venus_le32(b + 56);
            out->dma_addr     = venus_le32(b + 64);
        } else {
            // hfi_msg_session_fbd_uncompressed_plane0_pkt (100 B base)
            if (size < 100u) return -74;
            out->session_id   = venus_le32(b + 8);
            out->error_type   = venus_le32(b + 20);
            out->timestamp_us = ((uint64_t)venus_le32(b + 24) << 32) | venus_le32(b + 28);
            out->flags        = venus_le32(b + 32);
            out->filled_len   = venus_le32(b + 52);
            out->offset       = venus_le32(b + 56);
            out->width        = venus_le32(b + 60);
            out->height       = venus_le32(b + 64);
            out->tag          = venus_le32(b + 84);
            out->dma_addr     = venus_le32(b + 92);
        }
        return 0;
    case HFI_MSG_EVENT_NOTIFY:
        if (size < 24u) return -74;
        out->session_id = venus_le32(b + 8);
        out->event_id   = venus_le32(b + 12);
        out->width      = venus_le32(b + 16); // event_data1
        out->height     = venus_le32(b + 20); // event_data2
        return 0;
    default:
        return 0;
    }
}

// ============================================================================
// 12. NV12 Hardware Buffer Geometry (128B stride / 32L scanlines) & SM8250 OPP Picker
// ============================================================================

struct venus_nv12_layout {
    uint32_t y_stride;
    uint32_t y_scanlines;
    uint32_t y_plane_bytes;
    uint32_t uv_offset;
    uint32_t uv_plane_bytes;
    uint32_t total_bytes;
};

static inline uint32_t venus_align_up(uint32_t v, uint32_t align) {
    return (v + align - 1u) & ~(align - 1u);
}

static inline int venus_nv12_calc_layout(uint32_t width, uint32_t height, struct venus_nv12_layout *out) {
    memset(out, 0, sizeof(*out));
    if (width < 64u || height < 64u || width > 4096u || height > 2304u) return -22;

    // SM8250 Venus Iris2 NV12 linear plane alignment: 128-byte stride, 32-line Y scanlines, 16-line UV scanlines, 4K page total.
    uint32_t y_stride    = venus_align_up(width, 128u);
    uint32_t y_scanlines = venus_align_up(height, 32u);
    uint32_t uv_scanlines = venus_align_up((height + 1u) / 2u, 16u);
    uint32_t y_bytes     = y_stride * y_scanlines;
    uint32_t uv_bytes    = y_stride * uv_scanlines;
    uint32_t total       = venus_align_up(y_bytes + uv_bytes, 4096u);

    out->y_stride       = y_stride;
    out->y_scanlines    = y_scanlines;
    out->y_plane_bytes  = y_bytes;
    out->uv_offset      = y_bytes;
    out->uv_plane_bytes = uv_bytes;
    out->total_bytes    = total;
    return 0;
}

// SM8250 Venus Iris2 / Gen1 linear 10-bit P010 plane alignment (iris-gen1 0173/0201):
// 256-byte stride on width * 2, 32-line Y scanlines, 16-line UV scanlines, 4 KiB page total. NO UBWC 4.0.
static inline int venus_p010_calc_layout(uint32_t width, uint32_t height, struct venus_nv12_layout *out) {
    memset(out, 0, sizeof(*out));
    if (width < 64u || height < 64u || width > 4096u || height > 2304u) return -22;

    uint32_t y_stride     = venus_align_up(width * 2u, 256u);
    uint32_t y_scanlines  = venus_align_up(height, 32u);
    uint32_t uv_scanlines = venus_align_up((height + 1u) / 2u, 16u);
    uint32_t y_bytes      = y_stride * y_scanlines;
    uint32_t uv_bytes     = y_stride * uv_scanlines;
    uint32_t total        = venus_align_up(y_bytes + uv_bytes, 4096u);

    out->y_stride       = y_stride;
    out->y_scanlines    = y_scanlines;
    out->y_plane_bytes  = y_bytes;
    out->uv_offset      = y_bytes;
    out->uv_plane_bytes = uv_bytes;
    out->total_bytes    = total;
    return 0;
}

static inline int venus_cp_layout_valid(void) {
    return VENUS_CP_SIZE == 0x25800000ULL &&
           VENUS_CP_NONPIXEL_START + VENUS_CP_NONPIXEL_SIZE == VENUS_CP_SIZE &&
           VENUS_CP_SIZE < VENUS_DMA_ADDR_LIMIT;
}

// Select SM8250 Venus OPP frequency (Hz) from macroblocks/sec load (core.c:819-838).
// Returns 0 if load exceeds VENUS_MAX_LOAD_MBPS (7833600).
static inline uint32_t venus_select_opp_hz(uint32_t width, uint32_t height, uint32_t fps) {
    if (!width || !height || !fps || width > 4096u || height > 2304u || fps > 240u) return 0u;
    uint64_t mbs_per_frame = (uint64_t)((width + 15u) / 16u) * (uint64_t)((height + 15u) / 16u);
    uint64_t load = mbs_per_frame * (uint64_t)fps;
    if (load > VENUS_MAX_LOAD_MBPS) return 0u;
    if (load <= 244800ULL)  return VENUS_OPP_SVS_LOW_HZ;  // <= 1080p@30
    if (load <= 489600ULL)  return VENUS_OPP_SVS_HZ;      // <= 1080p@60
    if (load <= 1036800ULL) return VENUS_OPP_SVS_L1_HZ;   // <= 4K@30
    return VENUS_OPP_NOM_HZ;                              // <= 4K@60+
}

// ============================================================================
// 13. iris-gen1 Patch Parity Helpers (0191, 0194, 0195, 0196, 0201)
// ============================================================================

// 0194-media-iris-support-decoder-display-delay-controls-on.patch:
// Preserve firmware default unless client explicitly sets the control.
// SM8250 HFI Gen1 only supports delay == 0 (decode-order output when enabled).
static inline int venus_dec_display_delay_order(int client_set, int enable, uint32_t delay, uint32_t *out_order) {
    if (!out_order) return -22;
    if (delay != 0u) return -22;
    if (!client_set) return 0;
    *out_order = enable ? HFI_OUTPUT_ORDER_DECODE : HFI_OUTPUT_ORDER_DISPLAY;
    return 1;
}

static inline int venus_pkt_session_set_output_order(struct venus_hfi_session_prop_u32_pkt *p,
                                                     uint32_t session_id, uint32_t order) {
    if (!p || !session_id) return -22;
    if (order != HFI_OUTPUT_ORDER_DISPLAY && order != HFI_OUTPUT_ORDER_DECODE) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_VDEC_OUTPUT_ORDER;
    p->value = order;
    return 0;
}

// 0195-media-iris-fix-SM8250-VP9-firmware-session-and-buffe.patch:
// Declare non-secure VP9 sessions before LOAD_RESOURCES and optionally attach 16 KiB extradata on FTB.
static inline int venus_vp9_needs_nonsecure_init(uint32_t domain, uint32_t codec) {
    return (domain == HFI_SESSION_TYPE_DEC && codec == HFI_VIDEO_CODEC_VP9) ? 1 : 0;
}

static inline int venus_pkt_session_ftb_with_extradata(struct venus_hfi_session_ftb_pkt *p,
                                                       uint32_t session_id, uint32_t stream_id,
                                                       uint64_t dma_addr, uint32_t alloc_len,
                                                       uint64_t extradata_da, uint32_t extradata_size,
                                                       uint32_t tag) {
    if (extradata_size != 0u && !venus_dma_range_valid(extradata_da, extradata_size)) return -22;
    int rc = venus_pkt_session_ftb(p, session_id, stream_id, dma_addr, alloc_len, tag);
    if (rc != 0) return rc;
    p->extradata_buffer = (uint32_t)extradata_da;
    p->data = extradata_size;
    return 0;
}

// 0196-media-iris-Preserve-timestamps-on-error-buffers.patch:
// Zero filled_len on error buffers while preserving the firmware-reported timestamp_us.
static inline void venus_completion_preserve_pts(const struct venus_hfi_msg_info *mi,
                                                 uint32_t *out_filled_len,
                                                 uint64_t *out_pts_us) {
    if (!mi) return;
    if (out_filled_len) {
        *out_filled_len = (mi->error_type != HFI_ERR_NONE) ? 0u : mi->filled_len;
    }
    if (out_pts_us) {
        *out_pts_us = mi->timestamp_us;
    }
}

// 0191-media-iris-encode-the-requested-size-not-the-aligned.patch:
// Keep macroblock/128x32 alignment strictly for buffer layout; default crop and CAPTURE to
// the requested visible size, mark scaling only when output != crop, and send crop to HFI.
struct venus_enc_geometry {
    uint32_t req_w;
    uint32_t req_h;
    uint32_t buf_w;
    uint32_t buf_h;
    uint32_t crop_w;
    uint32_t crop_h;
    uint32_t scale_w;
    uint32_t scale_h;
    int is_scaled;
};

static inline int venus_enc_calc_geometry(uint32_t in_w, uint32_t in_h,
                                          uint32_t out_w, uint32_t out_h,
                                          struct venus_enc_geometry *out) {
    memset(out, 0, sizeof(*out));
    if (in_w < 64u || in_h < 64u || in_w > 4096u || in_h > 2304u) return -22;
    uint32_t eff_out_w = out_w ? out_w : in_w;
    uint32_t eff_out_h = out_h ? out_h : in_h;
    if (eff_out_w < 64u || eff_out_h < 64u || eff_out_w > 4096u || eff_out_h > 2304u) return -22;

    out->req_w = in_w;
    out->req_h = in_h;
    out->buf_w = venus_align_up(in_w, 128u);
    out->buf_h = venus_align_up(in_h, 32u);
    out->crop_w = in_w;
    out->crop_h = in_h;
    out->scale_w = eff_out_w;
    out->scale_h = eff_out_h;
    out->is_scaled = (eff_out_w != out->crop_w || eff_out_h != out->crop_h) ? 1 : 0;
    return 0;
}

static inline void venus_enc_frame_size_for_hfi(const struct venus_enc_geometry *g,
                                                uint32_t *out_w, uint32_t *out_h) {
    if (!g) return;
    if (out_w) *out_w = g->crop_w;
    if (out_h) *out_h = g->crop_h;
}

// 0201-media-iris-fix-Gen1-10-bit-capture-state-and-stride.patch (with 0173 plane constraints):
// Update decoded bit depth before selecting P010/NV12 capture format, and serialize caller-supplied
// plane constraints (256B stride multiple for P010, 128B for NV12).
struct venus_plane_format {
    uint32_t stride_multiples;
    uint32_t max_stride;
    uint32_t min_plane_buffer_height_multiple;
    uint32_t buffer_alignment;
};

struct venus_plane_constraints {
    uint32_t buffer_type;
    uint32_t num_planes;
    struct venus_plane_format plane_format[2];
};

struct venus_hfi_session_prop_constraints_pkt {
    struct venus_hfi_session_hdr shdr;
    uint32_t num_properties;
    uint32_t property;
    struct venus_plane_constraints info;
};

static inline uint32_t venus_capture_state_from_bit_depth(uint32_t bit_depth_word) {
    uint32_t luma = bit_depth_word & HFI_BIT_DEPTH_LUMA_MASK;
    uint32_t chroma = (bit_depth_word & HFI_BIT_DEPTH_CHROMA_MASK) >> 16;
    return (luma == HFI_BIT_DEPTH_10 || chroma == HFI_BIT_DEPTH_10) ? HFI_BIT_DEPTH_10 : HFI_BIT_DEPTH_8;
}

static inline int venus_capture_constraints_init(uint32_t color_fmt,
                                                 struct venus_plane_constraints *out) {
    if (!out || !venus_color_fmt_is_linear(color_fmt)) return -22;
    memset(out, 0, sizeof(*out));
    uint32_t stride_mul = (color_fmt == HFI_COLOR_FORMAT_P010) ? 256u : 128u;
    out->buffer_type = HFI_BUFFER_OUTPUT2;
    out->num_planes = 2u;
    out->plane_format[0].stride_multiples = stride_mul;
    out->plane_format[0].max_stride = 8192u;
    out->plane_format[0].min_plane_buffer_height_multiple = 32u;
    out->plane_format[0].buffer_alignment = 256u;
    out->plane_format[1].stride_multiples = stride_mul;
    out->plane_format[1].max_stride = 8192u;
    out->plane_format[1].min_plane_buffer_height_multiple = 16u;
    out->plane_format[1].buffer_alignment = 256u;
    return 0;
}

static inline int venus_pkt_session_set_plane_constraints(struct venus_hfi_session_prop_constraints_pkt *p,
                                                          uint32_t session_id,
                                                          const struct venus_plane_constraints *in) {
    if (!p || !session_id || !in) return -22;
    memset(p, 0, sizeof(*p));
    p->shdr.hdr.size = (uint32_t)sizeof(*p);
    p->shdr.hdr.pkt_type = HFI_CMD_SESSION_SET_PROPERTY;
    p->shdr.session_id = session_id;
    p->num_properties = 1u;
    p->property = HFI_PROPERTY_PARAM_UNCOMPRESSED_PLANE_ACTUAL_CONSTRAINTS_INFO;
    p->info = *in;
    return 0;
}

// ============================================================================
// 14. A2H IRQ Storm-Guard Timed Recovery & VideoToolbox Readiness Diagnostics
// ============================================================================

#define VENUS_IRQ_STORM_LIMIT_DEFAULT       1024u
#define VENUS_IRQ_STORM_WINDOW_US_DEFAULT   100000ULL  /* 100 ms */
#define VENUS_IRQ_STORM_COOLDOWN_US_DEFAULT 250000ULL  /* 250 ms */

struct venus_irq_storm_state {
    uint32_t limit;
    uint64_t window_us;
    uint64_t cooldown_us;
    uint64_t burst_start_us;
    uint64_t masked_at_us;
    uint32_t burst_count;
    uint32_t drops;
    uint32_t unmask_count;
    uint8_t  masked;
};

static inline void venus_storm_init(struct venus_irq_storm_state *st,
                                    uint32_t limit, uint64_t window_us, uint64_t cooldown_us) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->limit = limit ? limit : VENUS_IRQ_STORM_LIMIT_DEFAULT;
    st->window_us = window_us ? window_us : VENUS_IRQ_STORM_WINDOW_US_DEFAULT;
    st->cooldown_us = cooldown_us ? cooldown_us : VENUS_IRQ_STORM_COOLDOWN_US_DEFAULT;
}

// Returns 1 if IRQ storm tripped (caller must mask A2H IRQ), 0 if normal.
static inline int venus_storm_record_irq(struct venus_irq_storm_state *st, uint64_t now_us) {
    if (!st) return 0;
    if (st->masked) {
        st->drops++;
        return 1;
    }
    if (st->burst_count == 0u || (uint64_t)(now_us - st->burst_start_us) > st->window_us) {
        st->burst_start_us = now_us;
        st->burst_count = 1u;
        return 0;
    }
    if (++st->burst_count > st->limit) {
        st->masked = 1u;
        st->masked_at_us = now_us;
        st->drops++;
        return 1;
    }
    return 0;
}

// Timed watchdog / periodic recovery helper: returns 1 when cooldown has elapsed and
// caller should unmask A2H IRQ, 0 otherwise. Safe to call without an active poll.
static inline int venus_storm_try_unmask(struct venus_irq_storm_state *st, uint64_t now_us) {
    if (!st || !st->masked) return 0;
    if ((uint64_t)(now_us - st->masked_at_us) < st->cooldown_us) return 0;
    st->masked = 0u;
    st->masked_at_us = 0ULL;
    st->burst_start_us = now_us;
    st->burst_count = 0u;
    st->unmask_count++;
    return 1;
}

// VideoToolbox / iris-gen1 parity readiness flags (0191, 0194, 0195, 0196, 0201).
#define VENUS_VT_FIX_0191_ENC_CROP       (1u << 0)
#define VENUS_VT_FIX_0194_DISPLAY_DELAY  (1u << 1)
#define VENUS_VT_FIX_0195_VP9_NONSEC_EXT (1u << 2)
#define VENUS_VT_FIX_0196_ERR_PTS        (1u << 3)
#define VENUS_VT_FIX_0201_P010_STRIDE    (1u << 4)
#define VENUS_VT_FIX_ALL                 0x1Fu

#define VENUS_VT_SESS_VP9_NONSEC_INIT    (1u << 0)
#define VENUS_VT_SESS_P010_STRIDE_256    (1u << 1)

struct venus_vt_readiness {
    uint8_t  hfi_ready;
    uint8_t  irq_attached;
    uint8_t  storm_masked;
    uint8_t  vt_ready;
    uint32_t fix_mask;
    uint32_t session_flags;
};

static inline int venus_vt_check_readiness(int hfi_ready, int irq_attached, int storm_masked,
                                           uint32_t domain, uint32_t codec, uint32_t bit_depth_word,
                                           struct venus_vt_readiness *out) {
    if (!out) return -22;
    memset(out, 0, sizeof(*out));
    out->hfi_ready = hfi_ready ? 1u : 0u;
    out->irq_attached = irq_attached ? 1u : 0u;
    out->storm_masked = storm_masked ? 1u : 0u;
    out->fix_mask = VENUS_VT_FIX_ALL;
    if (venus_vp9_needs_nonsecure_init(domain, codec)) {
        out->session_flags |= VENUS_VT_SESS_VP9_NONSEC_INIT;
    }
    if (venus_capture_state_from_bit_depth(bit_depth_word) == HFI_BIT_DEPTH_10) {
        out->session_flags |= VENUS_VT_SESS_P010_STRIDE_256;
    }
    out->vt_ready = (out->hfi_ready && !out->storm_masked) ? 1u : 0u;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif // PIPA_VENUS_BOARD_H
