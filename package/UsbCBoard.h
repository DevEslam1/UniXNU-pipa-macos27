// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 (pipa, SM8250 "kona") USB-C Role Switch (PM8150B Type-C / PD PHY) and Orientation / Audio
// Accessory Mux (ON Semiconductor FSA4480 on i2c15) board facts and pure helpers; host-tested by UsbCTests.c.
// Nothing here maps MMIO directly; PipaUsbC.cpp owns XNU/IOKit MMIO, GENI I2C15, and SPMI access.
//
// Sources (every constant cites its verified DTS / mainline Linux / stock DTB source):
//   sm8250.dtsi       : /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi
//                       (qupv3_id_2@8c0000 L1024, i2c15@884000 L1081, qup_i2c15_default L5402)
//   pipamainline.dts  : /run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts
//                       (i2c15 typec-mux@42 L869-887, pm8150b_vbus/pm8150b_typec L1165-1230)
//   pipa.dts          : uefi-pipa/Resources/DTBs/pipa.dts
//                       (qcom,qpnp-smb5 L4729-4774, qcom,usb-pdphy@1700 L4776-4788, i2c@884000 fsa4480@42 L34200-34219)
//   gcc-sm8250.c      : /run/media/eslam/linux/woa/ref_linux/gcc-sm8250.c
//                       (wrap2 vote 0x52010, s1_clk halt 0x1e13c, s1_clk_src 0x1e140, wrap2 core/ahb L2371-2587)
//   pinctrl-sm8250.c  : Linux drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 44/45 SOUTH, qup15 func 1)
//   fsa4480.c         : Linux drivers/usb/typec/mux/fsa4480.c
//   pm8150b-typec     : Linux drivers/usb/typec/tcpm/qcom/{qcom_pmic_typec_port.c,qcom_pmic_typec_pdphy.c}
//   geni-i2c          : Linux include/linux/soc/qcom/geni-se.h & drivers/i2c/busses/i2c-qcom-geni.c
#ifndef PIPA_USBC_BOARD_H
#define PIPA_USBC_BOARD_H

#include <stddef.h>
#include <stdint.h>

// ============================================================================
// 1. QUPv3 Wrapper 2 & I2C15 (FSA4480 Bus) — sm8250.dtsi L1024-1102
// ============================================================================

#define USBC_QUP2_WRAPPER_BASE          0x008c0000ULL
#define USBC_QUP2_WRAPPER_SIZE          0x00006000ULL
#define USBC_QUP2_SMMU_SID              0x0063u       // iommus = <&apps_smmu 0x63 0x0>

#define USBC_I2C15_BASE                 0x00884000ULL // QUPv3 wrapper 2 SE1
#define USBC_I2C15_SIZE                 0x00004000ULL
#define USBC_I2C15_GIC_SPI              583u          // 0x247 -> GIC INTID 615
#define USBC_I2C15_INTID                (32u + USBC_I2C15_GIC_SPI)
#define USBC_I2C15_FREQ_HZ              400000u       // clock-frequency = <400000>

// GCC QUPv3 wrapper 2 clocks (gcc-sm8250.c: enable_reg = 0x52010):
#define USBC_GCC_BASE                   0x00100000ULL
#define USBC_GCC_WRAP2_VOTE             0x52010u
#define USBC_VOTE_WRAP2_CORE            (1u << 0)     // halt 0x23270
#define USBC_VOTE_WRAP2_S_AHB           (1u << 1)     // halt 0x1e008 (hwcg bit 1)
#define USBC_VOTE_WRAP2_M_AHB           (1u << 2)     // halt 0x1e004
#define USBC_VOTE_WRAP2_CORE_2X         (1u << 3)     // halt 0x23278
#define USBC_VOTE_WRAP2_S1              (1u << 5)     // halt 0x1e13c (i2c15)
#define USBC_VOTE_I2C15_ALL             (USBC_VOTE_WRAP2_CORE | USBC_VOTE_WRAP2_S_AHB | \
                                         USBC_VOTE_WRAP2_M_AHB | USBC_VOTE_WRAP2_CORE_2X | USBC_VOTE_WRAP2_S1)
#define USBC_HALT_WRAP2_M_AHB           0x1e004u
#define USBC_HALT_WRAP2_S_AHB           0x1e008u
#define USBC_HALT_WRAP2_S1              0x1e13cu
#define USBC_HALT_WRAP2_CORE            0x23270u
#define USBC_HALT_WRAP2_CORE_2X         0x23278u
#define USBC_RCG_WRAP2_S1               0x1e140u      // gcc_qupv3_wrap2_s1_clk_src
#define USBC_CBCR_CLK_OFF               (1u << 31)

// TLMM pins for i2c15 (sm8250.dtsi L5402, pinctrl-sm8250.c L1175-1176: GPIO 44/45 SOUTH, func 1 = qup15):
#define USBC_TLMM_BASE                  0x0f000000ULL
#define USBC_TLMM_TILE_SOUTH            0x00500000u
#define USBC_TLMM_GPIO_STRIDE           0x00001000u
#define USBC_GPIO_I2C15_SDA             44u
#define USBC_GPIO_I2C15_SCL             45u
#define USBC_FUNC_QUP15                 1u
#define USBC_DRIVE_2MA                  0u            // (2 / 2 - 1) = 0

// GENI I2C register offsets & 19.2 MHz 400 kHz timing (i2c-qcom-geni.c geni_i2c_clk_map_19p2mhz[1]):
#define USBC_GENI_FORCE_DEFAULT         0x020u
#define USBC_GENI_OUTPUT_CTRL           0x024u
#define USBC_GENI_STATUS                0x040u
#define USBC_GENI_SER_M_CLK_CFG         0x048u
#define USBC_GENI_FW_REVISION_RO        0x068u
#define USBC_GENI_CLK_SEL               0x07cu
#define USBC_GENI_BYTE_GRAN             0x254u
#define USBC_GENI_DMA_MODE_EN           0x258u
#define USBC_GENI_TX_PACKING_CFG0       0x260u
#define USBC_GENI_TX_PACKING_CFG1       0x264u
#define USBC_I2C_TX_TRANS_LEN           0x26cu
#define USBC_I2C_RX_TRANS_LEN           0x270u
#define USBC_I2C_SCL_COUNTERS           0x278u
#define USBC_GENI_RX_PACKING_CFG0       0x284u
#define USBC_GENI_RX_PACKING_CFG1       0x288u
#define USBC_GENI_M_CMD0                0x600u
#define USBC_GENI_M_CMD_CTRL            0x604u
#define USBC_GENI_M_IRQ_STATUS          0x610u
#define USBC_GENI_M_IRQ_EN              0x614u
#define USBC_GENI_M_IRQ_CLEAR           0x618u
#define USBC_GENI_TX_FIFO0              0x700u
#define USBC_GENI_RX_FIFO0              0x780u
#define USBC_GENI_TX_FIFO_STATUS        0x800u
#define USBC_GENI_RX_FIFO_STATUS        0x804u

#define USBC_GENI_PROTO_I2C             3u
#define USBC_GENI_I2C_400K_DIV          2u
#define USBC_GENI_I2C_400K_THIGH        5u
#define USBC_GENI_I2C_400K_TLOW         11u
#define USBC_GENI_I2C_400K_TCYCLE       22u
#define USBC_GENI_I2C_CMD_WRITE         1u
#define USBC_GENI_I2C_CMD_READ          2u
#define USBC_GENI_I2C_STOP_STRETCH      (1u << 2)
#define USBC_GENI_M_CMD_DONE            (1u << 0)
#define USBC_GENI_M_I2C_ERR_MASK        ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))
// 4x8-bit MSB-first FIFO packing (UniXNU QcomGeniSpi/GeniSpi.c & Linux i2c-qcom-geni.c geni_se_config_packing(se, 8, 4, true)):
#define USBC_GENI_PACKING_CFG0          0x0007f8feu
#define USBC_GENI_PACKING_CFG1          0x000ffefeu

// ============================================================================
// 2. FSA4480 USB-C Orientation / SBU / Audio Accessory Mux (fsa4480.c, addr 0x42)
// ============================================================================

#define FSA4480_I2C_ADDR                0x42u
#define FSA4480_REG_DEVICE_ID           0x00u
#define FSA4480_REG_SWITCH_ENABLE       0x04u
#define FSA4480_REG_SWITCH_SELECT       0x05u
#define FSA4480_REG_SWITCH_STATUS1      0x07u
#define FSA4480_REG_SLOW_L              0x08u
#define FSA4480_REG_SLOW_R              0x09u
#define FSA4480_REG_SLOW_MIC            0x0au
#define FSA4480_REG_SLOW_SENSE          0x0bu
#define FSA4480_REG_SLOW_GND            0x0cu
#define FSA4480_REG_DELAY_L_R           0x0du
#define FSA4480_REG_DELAY_L_MIC         0x0eu
#define FSA4480_REG_DELAY_L_SENSE       0x0fu
#define FSA4480_REG_DELAY_L_AGND        0x10u
#define FSA4480_REG_FUNCTION_ENABLE     0x12u
#define FSA4480_REG_RESET               0x1eu

// SWITCH_ENABLE (0x04) bits (fsa4480.c L37-42):
#define FSA4480_ENABLE_DEVICE           (1u << 7)
#define FSA4480_ENABLE_SBU              (3u << 5)   // bits 6:5
#define FSA4480_ENABLE_USB              (3u << 3)   // bits 4:3
#define FSA4480_ENABLE_SENSE            (1u << 2)
#define FSA4480_ENABLE_MIC              (1u << 1)
#define FSA4480_ENABLE_AGND             (1u << 0)

// SWITCH_SELECT (0x05) bits (fsa4480.c L44-48):
#define FSA4480_SEL_SBU_REVERSE         (3u << 5)   // bits 6:5
#define FSA4480_SEL_USB                 (3u << 3)   // bits 4:3
#define FSA4480_SEL_SENSE               (1u << 2)
#define FSA4480_SEL_MIC                 (1u << 1)
#define FSA4480_SEL_AGND                (1u << 0)

// FUNCTION_ENABLE (0x12) bits:
#define FSA4480_ENABLE_AUTO_JACK_DET    (1u << 0)
#define FSA4480_DEFAULT_DELAY_L_AGND    0x09u       // fsa4480.c L297

// ============================================================================
// 3. PM8150B Type-C Port & USB-PD PHY SPMI Registers (USID 2, pm8150b.dtsi)
// ============================================================================

#define USBC_SPMI_PPID_DCDC             0x211u      // qcom,dcdc@1100 (pm8150b_vbus)
#define USBC_SPMI_PPID_USBIN            0x213u      // qcom,usb@1300
#define USBC_SPMI_PPID_TYPEC            0x215u      // qcom,typec@1500 (pm8150b_typec)
#define USBC_SPMI_PPID_PDPHY            0x217u      // qcom,usb-pdphy@1700

// Type-C port registers (PPID 0x215, qcom_pmic_typec_port.c L24-120):
#define USBC_TC_SNK_STATUS              0x06u
#define USBC_TC_SRC_STATUS              0x08u
#define USBC_TC_SM_STATE                0x09u
#define USBC_TC_SM_STATUS               0x0au
#define USBC_TC_MISC_STATUS             0x0bu
#define USBC_TC_MODE_CFG                0x44u
#define USBC_TC_VCONN_CTRL              0x46u
#define USBC_TC_CURRSRC_CFG             0x52u

#define USBC_TC_SNK_RP_STD              (1u << 3)
#define USBC_TC_SNK_RP_1P5              (1u << 2)
#define USBC_TC_SNK_RP_3P0              (1u << 1)

#define USBC_TC_SRC_RD_OPEN             (1u << 3)
#define USBC_TC_SRC_RD_RA_VCONN         (1u << 2)
#define USBC_TC_SRC_RA_OPEN             (1u << 1)
#define USBC_TC_SRC_AUDIO_RA_RA         (1u << 0)

#define USBC_TC_MISC_CC_ATTACHED        (1u << 0)
#define USBC_TC_MISC_CC_ORIENTATION     (1u << 1)   // 0 = CC1 (normal), 1 = CC2 (reverse)
#define USBC_TC_MISC_DEBOUNCE_DONE      (1u << 3)
#define USBC_TC_MISC_VBUS_ERROR         (1u << 4)
#define USBC_TC_MISC_VBUS_DETECT        (1u << 5)
#define USBC_TC_MISC_SNK_SRC_MODE       (1u << 6)   // 0 = Sink (UFP), 1 = Source (DFP)
#define USBC_TC_MISC_WATER_DET          (1u << 7)

#define USBC_TC_MODE_DISABLE            (1u << 0)
#define USBC_TC_MODE_SNK_ONLY           (1u << 1)
#define USBC_TC_MODE_SRC_ONLY           (1u << 2)
#define USBC_TC_MODE_TRY_SRC            (1u << 3)
#define USBC_TC_MODE_TRY_SNK            (1u << 4)

// PM8150B USB-PD PHY registers (PPID 0x217, qcom_pmic_typec_pdphy.c L21-60):
#define USBC_PD_MSG_CONFIG              0x40u
#define USBC_PD_MSG_DATA_ROLE_DFP       (1u << 3)
#define USBC_PD_MSG_POWER_ROLE_SRC      (1u << 2)
#define USBC_PD_MSG_SPEC_REV_2_0        0x01u
#define USBC_PD_MSG_SPEC_REV_3_0        0x02u

#define USBC_PD_TX_SIZE                 0x42u
#define USBC_PD_TX_CONTROL              0x44u
#define USBC_PD_EN_CONTROL              0x46u
#define USBC_PD_EN_CONTROL_ENABLE       (1u << 0)
#define USBC_PD_RX_SIZE                 0x48u
#define USBC_PD_RX_STATUS               0x4au
#define USBC_PD_RX_ACK                  0x4bu
#define USBC_PD_RX_ACK_TOKEN            (1u << 0)
#define USBC_PD_FRAME_FILTER            0x4cu
#define USBC_PD_FILTER_EN_SOP           (1u << 0)
#define USBC_PD_FILTER_EN_HARD_RESET    (1u << 5)
#define USBC_PD_BIST_MODE               0x4eu
#define USBC_PD_TX_BUFFER_HDR           0x60u
#define USBC_PD_TX_BUFFER_DATA          0x62u
#define USBC_PD_RX_BUFFER               0x80u

// DCDC OTG (PPID 0x211) & USBIN (PPID 0x213):
#define USBC_DCDC_CMD_OTG               0x40u
#define USBC_DCDC_OTG_EN                (1u << 0)
#define USBC_USBIN_RT_STS               0x10u
#define USBC_USBIN_PLUGIN               (1u << 4)

// pipa usb-c-connector PD capabilities (pipamainline.dts L1184-1202 & pipa.dts L4781):
#define USBC_PIPA_OP_SINK_UW            15000000u   // 15 W operating sink power
#define USBC_PIPA_SRC_PDO_MV            5000u
#define USBC_PIPA_SRC_PDO_MA            3000u
#define USBC_PIPA_DP_ALTMODE_SVID       0xff01u
#define USBC_PIPA_DP_ALTMODE_VDO        0x00001c46u

// ============================================================================
// 4. Pure Helpers: Pinmux, GENI I2C Timing, FSA4480 Mux, Type-C & PD PHY Logic
// ============================================================================

enum usbc_mux_mode {
    USBC_MUX_SAFE = 0,          // USB2 D+/D- safe default, SBU disconnected
    USBC_MUX_USB = 1,           // USB2/USB3 data
    USBC_MUX_DP_ALT = 2,        // USB + DisplayPort Alt-Mode (SBU1/2 routed per CC orientation)
    USBC_MUX_AUDIO_ACC = 3,     // Analog USB-C audio accessory (auto jack detect -> WCD9380)
};

enum usbc_orient {
    USBC_ORIENT_NONE = 0,
    USBC_ORIENT_NORMAL = 1,     // CC1
    USBC_ORIENT_REVERSE = 2,    // CC2
};

enum usbc_data_role {
    USBC_DATA_NONE = 0,
    USBC_DATA_HOST = 1,         // DFP (tablet is USB Host)
    USBC_DATA_DEVICE = 2,       // UFP (tablet is USB Device)
    USBC_DATA_AUDIO_ACC = 3,    // Analog USB-C headset (Ra/Ra)
};

struct fsa4480_id {
    uint8_t raw;
    uint8_t vendor_id;
    uint8_t version_id;
    uint8_t rev_id;
};

struct usbc_port_state {
    uint8_t misc_sts;
    uint8_t src_sts;
    uint8_t snk_sts;
    uint8_t usbin_sts;
    uint8_t otg_cmd;
    int attached;
    int vbus_present;
    int vbus_error;
    int water_detected;
    enum usbc_orient orientation;
    enum usbc_data_role data_role;
    unsigned advertised_sink_ma;  // 500, 1500, or 3000 mA from Rp when Sink
};

struct usbc_io {
    void *cookie;
    int (*i2c_read8)(void *cookie, uint8_t addr, uint8_t reg, uint8_t *out);
    int (*i2c_write8)(void *cookie, uint8_t addr, uint8_t reg, uint8_t val);
    int (*spmi_read8)(void *cookie, uint16_t ppid, uint8_t reg, uint8_t *out);
    int (*spmi_write8)(void *cookie, uint16_t ppid, uint8_t reg, uint8_t val);
    void (*delay_us)(void *cookie, unsigned us);
};

static inline uint32_t usbc_tlmm_ctl(unsigned gpio) {
    return USBC_TLMM_TILE_SOUTH + (uint32_t)gpio * USBC_TLMM_GPIO_STRIDE;
}

static inline uint32_t usbc_pin_cfg(unsigned func, unsigned drive, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

static inline uint32_t usbc_geni_ser_clk_cfg(unsigned div) {
    return 1u | (((uint32_t)div & 0xfffu) << 4);
}

static inline uint32_t usbc_geni_scl_counters(unsigned t_high, unsigned t_low, unsigned t_cycle) {
    return (((uint32_t)t_high & 0x3ffu) << 20) |
           (((uint32_t)t_low & 0x3ffu) << 10) |
           ((uint32_t)t_cycle & 0x3ffu);
}

static inline uint32_t usbc_geni_i2c_m_cmd(unsigned opcode, uint8_t addr7, uint32_t flags) {
    uint32_t params = (flags & 0x07ffffffu) | (((uint32_t)(addr7 & 0x7fu)) << 9);
    return ((uint32_t)(opcode & 0x1fu) << 27) | (params & 0x07ffffffu);
}

static inline struct fsa4480_id fsa4480_decode_id(uint8_t raw) {
    struct fsa4480_id id;
    id.raw = raw;
    id.vendor_id = (uint8_t)((raw >> 6) & 0x3u);
    id.version_id = (uint8_t)((raw >> 3) & 0x7u);
    id.rev_id = (uint8_t)(raw & 0x7u);
    return id;
}

// Compute FSA4480 SWITCH_ENABLE (0x04) and SWITCH_SELECT (0x05) bytes (matches Linux fsa4480.c L79-114).
static inline int fsa4480_compute_regs(enum usbc_mux_mode mode, enum usbc_orient orient,
                                       uint8_t *out_enable, uint8_t *out_select) {
    uint8_t en = FSA4480_ENABLE_DEVICE;
    uint8_t sel = 0u;
    switch (mode) {
        case USBC_MUX_SAFE:
        case USBC_MUX_USB:
            en |= FSA4480_ENABLE_USB;
            sel = FSA4480_SEL_USB;
            break;
        case USBC_MUX_DP_ALT:
            en |= FSA4480_ENABLE_USB | FSA4480_ENABLE_SBU;
            sel = FSA4480_SEL_USB;
            if (orient == USBC_ORIENT_REVERSE) sel |= FSA4480_SEL_SBU_REVERSE;
            break;
        case USBC_MUX_AUDIO_ACC:
            en |= FSA4480_ENABLE_USB | FSA4480_ENABLE_AGND;
            sel = 0u;
            break;
        default:
            return -1;
    }
    *out_enable = en;
    *out_select = sel;
    return 0;
}

// Decode PM8150B Type-C status registers into unified role, orientation, and advertised sink current.
static inline struct usbc_port_state usbc_decode_port_state(uint8_t misc, uint8_t src, uint8_t snk,
                                                            uint8_t usbin, uint8_t otg_cmd) {
    struct usbc_port_state st;
    __builtin_memset(&st, 0, sizeof st);
    st.misc_sts = misc;
    st.src_sts = src;
    st.snk_sts = snk;
    st.usbin_sts = usbin;
    st.otg_cmd = otg_cmd;
    st.attached = (misc & USBC_TC_MISC_CC_ATTACHED) != 0u;
    st.vbus_present = ((misc & USBC_TC_MISC_VBUS_DETECT) != 0u) || ((usbin & USBC_USBIN_PLUGIN) != 0u);
    st.vbus_error = (misc & USBC_TC_MISC_VBUS_ERROR) != 0u;
    st.water_detected = (misc & USBC_TC_MISC_WATER_DET) != 0u;

    if (!st.attached) {
        st.orientation = USBC_ORIENT_NONE;
        st.data_role = USBC_DATA_NONE;
        return st;
    }

    st.orientation = (misc & USBC_TC_MISC_CC_ORIENTATION) ? USBC_ORIENT_REVERSE : USBC_ORIENT_NORMAL;

    if ((src & USBC_TC_SRC_AUDIO_RA_RA) != 0u) {
        st.data_role = USBC_DATA_AUDIO_ACC;
    } else if ((misc & USBC_TC_MISC_SNK_SRC_MODE) != 0u ||
               (src & (USBC_TC_SRC_RD_OPEN | USBC_TC_SRC_RD_RA_VCONN)) != 0u) {
        st.data_role = USBC_DATA_HOST;
    } else {
        st.data_role = USBC_DATA_DEVICE;
        if (snk & USBC_TC_SNK_RP_3P0) st.advertised_sink_ma = 3000u;
        else if (snk & USBC_TC_SNK_RP_1P5) st.advertised_sink_ma = 1500u;
        else if (snk & USBC_TC_SNK_RP_STD) st.advertised_sink_ma = 500u;
    }
    return st;
}

// Compute PM8150B PD PHY MSG_CONFIG (0x217:0x40) for USB PD 3.0 based on current data/power role.
static inline uint8_t usbc_pdphy_msg_config(enum usbc_data_role role) {
    uint8_t cfg = USBC_PD_MSG_SPEC_REV_3_0;
    if (role == USBC_DATA_HOST) {
        cfg |= USBC_PD_MSG_DATA_ROLE_DFP | USBC_PD_MSG_POWER_ROLE_SRC;
    }
    return cfg;
}

// USB-PD Fixed Supply PDO builder (USB PD 3.0 Spec Table 6-9; matches pipamainline.dts PDO_FIXED).
static inline uint32_t usbc_pd_fixed_pdo(unsigned mv, unsigned ma, int dual_role_power, int usb_comm, int data_swap) {
    uint32_t v = ((uint32_t)(mv / 50u) & 0x3ffu) << 10;
    uint32_t c = ((uint32_t)(ma / 10u) & 0x3ffu);
    uint32_t flags = 0u;
    if (dual_role_power) flags |= (1u << 29);
    if (usb_comm) flags |= (1u << 26);
    if (data_swap) flags |= (1u << 25);
    return flags | v | c;
}

// Program FSA4480 default safe register state (fsa4480.c fsa4480_probe L289-299).
static inline int fsa4480_init_defaults(const struct usbc_io *io, uint8_t *cur_enable) {
    static const uint8_t kZeroRegs[] = {
        FSA4480_REG_SLOW_L, FSA4480_REG_SLOW_R, FSA4480_REG_SLOW_MIC, FSA4480_REG_SLOW_SENSE,
        FSA4480_REG_SLOW_GND, FSA4480_REG_DELAY_L_R, FSA4480_REG_DELAY_L_MIC, FSA4480_REG_DELAY_L_SENSE
    };
    for (size_t i = 0; i < sizeof(kZeroRegs); ++i) {
        if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, kZeroRegs[i], 0x00u)) return -1;
    }
    if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_DELAY_L_AGND, FSA4480_DEFAULT_DELAY_L_AGND)) return -2;
    uint8_t en = FSA4480_ENABLE_DEVICE | FSA4480_ENABLE_USB;
    if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_SWITCH_SELECT, FSA4480_SEL_USB)) return -3;
    if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_SWITCH_ENABLE, en)) return -4;
    if (cur_enable) *cur_enable = en;
    return 0;
}

// Break-before-make FSA4480 switch programming (fsa4480.c fsa4480_set L115-138).
static inline int fsa4480_apply_mode(const struct usbc_io *io, uint8_t *cur_enable,
                                     enum usbc_mux_mode mode, enum usbc_orient orient) {
    uint8_t en = 0u, sel = 0u;
    if (fsa4480_compute_regs(mode, orient, &en, &sel)) return -1;

    if (cur_enable && (*cur_enable & FSA4480_ENABLE_SBU)) {
        if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_SWITCH_ENABLE,
                           (uint8_t)(*cur_enable & ~FSA4480_ENABLE_SBU))) return -2;
        if (io->delay_us) io->delay_us(io->cookie, 50u);  // >= 35 us SBU turn-off guard
    }
    if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_SWITCH_SELECT, sel)) return -3;
    if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_SWITCH_ENABLE, en)) return -4;
    if (en & FSA4480_ENABLE_AGND) {
        if (io->i2c_write8(io->cookie, FSA4480_I2C_ADDR, FSA4480_REG_FUNCTION_ENABLE,
                           FSA4480_ENABLE_AUTO_JACK_DET)) return -5;
    }
    if ((en & FSA4480_ENABLE_SBU) && io->delay_us) {
        io->delay_us(io->cookie, 25u);  // >= 15 us SBU turn-on settle
    }
    if (cur_enable) *cur_enable = en;
    return 0;
}

// Configure PM8150B PD PHY (PPID 0x217) into active SOP/Hard-Reset receive state (qcom_pmic_typec_pdphy.c).
static inline int usbc_pdphy_enable(const struct usbc_io *io, enum usbc_data_role role) {
    if (io->spmi_write8(io->cookie, USBC_SPMI_PPID_PDPHY, USBC_PD_TX_CONTROL, 0x00u)) return -1;
    if (io->spmi_write8(io->cookie, USBC_SPMI_PPID_PDPHY, USBC_PD_MSG_CONFIG, usbc_pdphy_msg_config(role))) return -2;
    if (io->spmi_write8(io->cookie, USBC_SPMI_PPID_PDPHY, USBC_PD_FRAME_FILTER,
                        USBC_PD_FILTER_EN_SOP | USBC_PD_FILTER_EN_HARD_RESET)) return -3;
    if (io->spmi_write8(io->cookie, USBC_SPMI_PPID_PDPHY, USBC_PD_EN_CONTROL, USBC_PD_EN_CONTROL_ENABLE)) return -4;
    return 0;
}

// Debounce transient CC detach glitches (e.g. cc=04 with CC_ATTACHED=0 and DEBOUNCE_DONE=0 between valid
// host/device states). Returns 1 if PD PHY / mux should stay latched as previously attached, 0 otherwise.
static inline int usbc_absorb_detach_glitch(int was_attached, const struct usbc_port_state *cur,
                                            unsigned *detach_streak, unsigned limit) {
    if (!cur) return 0;
    if (cur->attached) {
        if (detach_streak) *detach_streak = 0u;
        return 0;
    }
    if (!was_attached || cur->vbus_present || (cur->misc_sts & USBC_TC_MISC_DEBOUNCE_DONE)) {
        if (detach_streak) *detach_streak = 0u;
        return 0;
    }
    if (detach_streak && *detach_streak < limit) {
        (*detach_streak)++;
        return 1;
    }
    return 0;
}

// 0182-usb-typec-qcom-program-the-CC-mode-in-set_cc.patch:
// Map requested Type-C role mode to PM8150B TYPEC_MODE_CFG (0x44), including DISABLE for CC_OPEN.
static inline uint8_t usbc_cc_mode_for_role(enum usbc_data_role role) {
    switch (role) {
        case USBC_DATA_HOST:   return USBC_TC_MODE_SRC_ONLY;
        case USBC_DATA_DEVICE: return USBC_TC_MODE_SNK_ONLY;
        default:               return USBC_TC_MODE_DISABLE;
    }
}

static inline int usbc_set_cc_mode(const struct usbc_io *io, enum usbc_data_role role) {
    if (!io || !io->spmi_write8) return -1;
    return io->spmi_write8(io->cookie, USBC_SPMI_PPID_TYPEC, USBC_TC_MODE_CFG, usbc_cc_mode_for_role(role));
}

// 0183-usb-typec-qcom-hold-orientation-and-defer-the-VBUS-c.patch:
// Hold CC orientation only during PR_SWAP via TYPEC_CCOUT_CONTROL_REG (0x45), clear on open/toggle.
#define USBC_TC_CCOUT_CONTROL           0x45u
static inline int usbc_should_defer_vsafe0v(int has_ext_vbus_switch, int role_applied) {
    return (has_ext_vbus_switch && !role_applied) ? 1 : 0;
}

// 0204-arm64-dts-qcom-pipa-wire-VBUS-regulator-to-Type-C-co.patch:
// Control PM8150B DCDC OTG VBUS boost regulator (PPID 0x211, CMD_OTG = 0x40).
static inline int usbc_vbus_source_enable(const struct usbc_io *io, int enable) {
    if (!io || !io->spmi_write8) return -1;
    return io->spmi_write8(io->cookie, USBC_SPMI_PPID_DCDC, USBC_DCDC_CMD_OTG,
                           enable ? USBC_DCDC_OTG_EN : 0x00u);
}

// Default ON at stage 4 (0 bytes in kernel_args) with explicit `pipa-usbc=0` kill-switch; clamped to 0..4.
static inline uint32_t usbc_default_stage(int has_explicit, uint32_t explicit_stage) {
    uint32_t stage = has_explicit ? explicit_stage : 4u;
    if (stage > 4u) stage = 4u;
    return stage;
}

#endif  // PIPA_USBC_BOARD_H
