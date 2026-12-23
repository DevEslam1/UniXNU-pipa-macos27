// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") WCD9380 audio codec + SoundWire v1.5.1 + LPASS LPI board facts
// and pure helpers for PipaWcd9380.cpp; host-tested by Wcd9380Tests.c.
//
// Hardware topology:
//   - Codec: Qualcomm WCD9380 (`qcom,wcd9380-codec`), reset TLMM GPIO 32 (SOUTH, active-low).
//     Provides internal quad analog microphones (0059: AMIC1->MIC BIAS1, AMIC2->MIC BIAS2,
//     AMIC3 & AMIC4->MIC BIAS3, AMIC5->MIC BIAS4; all MICBIAS1..4 at 2750 mV) and analog USB-C
//     headphone/headset playback + MBHC jack/button detection
//     (paired externally with FSA4480 USB-C SBU/audio switch at i2c15:0x42 via decoupled callback).
//   - SoundWire RX master (`swr1` @ 0x03210000, GIC_SPI 298, `qcom,soundwire-v1.5.1`, 5 dout ports):
//     WCD9380 RX slave `sdw20217010d00` @ (0, 4), ports <1 2 3 4 5>, RX_CODEC_DMA_RX_0 (DAI 113).
//   - SoundWire TX master (`swr2` @ 0x03230000, GIC_SPI 297, `qcom,soundwire-v1.5.1`, 5 din ports):
//     WCD9380 TX slave `sdw20217010d00` @ (0, 3), ports <2 3 4 5>, TX_CODEC_DMA_TX_3 (DAI 120).
//   - LPASS macros: `rxmacro` @ 0x03200000, `txmacro` @ 0x03220000, `vamacro` @ 0x03370000 (required on pipa
//     so WCD9380 capture does not crash).
//   - LPASS LPI TLMM (`lpass_tlmm` @ 0x033c0000 size 0x20000, slew @ 0x03550000 size 0x10000, 14 pins):
//     TX SWR: LPI GPIO 0 (func 1 `swr_tx_clk`), GPIO 1..2 (func 1 `swr_tx_data`);
//     RX SWR: LPI GPIO 3 (func 1 `swr_rx_clk`), GPIO 4 (func 1 `swr_rx_data`), GPIO 5 (func 2 `swr_rx_data`).
//
// Sources:
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (L231-252 wcd938x, L978-984 DAI, L999-1052 macros/swr1/swr2/routing, L1096-1125)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts (L13997-14133 wcd938x-tx/rx-slave, swrm-io-base, version 0x1050001)
//   - ref_linux/sm8250.dtsi (L2689-2908 vamacro/rxmacro/swr1/txmacro/swr2/lpass_tlmm/rx_swr_active/tx_swr_active)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 32 SOUTH)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-lpass-lpi.h & pinctrl-sm8250-lpass-lpi.c (LPI_PINGROUP 0..5, GPIO 5 func 2!)
//   - Linux mainline drivers/soundwire/qcom.c (SWRM v1.5.1 register map & SWRM_REG_VAL_PACK)
//   - Linux mainline sound/soc/codecs/wcd938x.h, wcd938x.c, wcd-common.c (WCD9380 registers & MICBIAS formula)
#ifndef PIPA_WCD9380_BOARD_H
#define PIPA_WCD9380_BOARD_H
#include <stddef.h>
#include <stdint.h>

// LPASS macro & SoundWire v1.5.1 MMIO blocks (ref_linux/sm8250.dtsi L2689-2803).
#define WCD_RXMACRO_BASE        0x03200000ULL
#define WCD_RXMACRO_SIZE        0x1000ULL
#define WCD_SWR1_BASE           0x03210000ULL   // SoundWire RX master (WCD9380-rx @ 0,4)
#define WCD_SWR1_SIZE           0x2000ULL
#define WCD_SWR1_GIC_SPI        298u
#define WCD_SWR1_INTID          (WCD_SWR1_GIC_SPI + 32u)

#define WCD_TXMACRO_BASE        0x03220000ULL
#define WCD_TXMACRO_SIZE        0x1000ULL
#define WCD_SWR2_BASE           0x03230000ULL   // SoundWire TX master (WCD9380-tx @ 0,3)
#define WCD_SWR2_SIZE           0x2000ULL
#define WCD_SWR2_GIC_SPI        297u
#define WCD_SWR2_INTID          (WCD_SWR2_GIC_SPI + 32u)

#define WCD_VAMACRO_BASE        0x03370000ULL   // VA macro (DMIC 4.8 MHz; required for WCD9380 capture)
#define WCD_VAMACRO_SIZE        0x1000ULL
#define WCD_VAMACRO_DMIC_HZ     4800000u

// LPASS LPI TLMM (ref_linux/sm8250.dtsi L2797-2804 & drivers/pinctrl/qcom/pinctrl-lpass-lpi.h).
#define WCD_LPASS_TLMM_BASE     0x033c0000ULL
#define WCD_LPASS_TLMM_SIZE     0x20000ULL
#define WCD_LPASS_SLEW_BASE     0x03550000ULL
#define WCD_LPASS_SLEW_SIZE     0x10000ULL
#define WCD_LPI_PIN_COUNT       14u
#define WCD_LPI_STRIDE          0x1000u
#define WCD_LPI_SLEW_CTL_REG    0xa000u         // LPI_SLEW_RATE_CTL_REG in pinctrl-lpass-lpi.h

// LPI SoundWire pin assignments (sm8250.dtsi L2874-2908 & pinctrl-sm8250-lpass-lpi.c L81-86).
#define WCD_LPI_TX_SWR_CLK      0u              // func 1 = swr_tx_clk, slew bit 0
#define WCD_LPI_TX_SWR_DATA0    1u              // func 1 = swr_tx_data, slew bit 2
#define WCD_LPI_TX_SWR_DATA1    2u              // func 1 = swr_tx_data, slew bit 4
#define WCD_LPI_RX_SWR_CLK      3u              // func 1 = swr_rx_clk, slew bit 8
#define WCD_LPI_RX_SWR_DATA0    4u              // func 1 = swr_rx_data, slew bit 10
#define WCD_LPI_RX_SWR_DATA1    5u              // func 2 = swr_rx_data (func 1 is swr_tx_data!), slew bit 12
#define WCD_LPI_FUNC_TX_CLK     1u
#define WCD_LPI_FUNC_TX_DATA    1u
#define WCD_LPI_FUNC_RX_CLK     1u
#define WCD_LPI_FUNC_RX_DATA0   1u
#define WCD_LPI_FUNC_RX_DATA1   2u
#define WCD_LPI_PULL_DISABLE    0u
#define WCD_LPI_PULL_DOWN       1u
#define WCD_LPI_PULL_KEEPER     2u              // bias-bus-hold
#define WCD_LPI_PULL_UP         3u
#define WCD_LPI_DRIVE_2MA       0u              // LPI_GPIO_DS_TO_VAL(2) = 0

// Main SoC TLMM: WCD9380 reset GPIO 32 (SOUTH tile, active-low; sm8250-xiaomi-pipa-pipamainline.dts L234).
#define WCD_TLMM_BASE           0x0f000000ULL
#define WCD_TLMM_SOUTH          0x500000u
#define WCD_TLMM_STRIDE         0x1000u
#define WCD_GPIO_RESET          32u

// Qualcomm SoundWire v1.5.1 master register map (Linux drivers/soundwire/qcom.c L25-147).
#define SWRM_VERSION_1_5_1              0x01050001u
#define SWRM_COMP_HW_VERSION            0x000u
#define SWRM_COMP_CFG_ADDR              0x004u
#define SWRM_COMP_SW_RESET              0x008u
#define SWRM_COMP_STATUS                0x014u
#define SWRM_LINK_MANAGER_EE            0x018u
#define SWRM_COMP_PARAMS                0x100u
#define SWRM_COMP_MASTER_ID             0x104u
#define SWRM_INTERRUPT_STATUS           0x200u
#define SWRM_INTERRUPT_MASK_ADDR        0x204u
#define SWRM_INTERRUPT_CLEAR            0x208u
#define SWRM_INTERRUPT_CPU_EN           0x210u
#define SWRM_CMD_FIFO_WR_CMD            0x300u
#define SWRM_CMD_FIFO_RD_CMD            0x304u
#define SWRM_CMD_FIFO_CMD               0x308u
#define SWRM_CMD_FIFO_STATUS            0x30Cu
#define SWRM_CMD_FIFO_CFG_ADDR          0x314u
#define SWRM_CMD_FIFO_RD_FIFO_ADDR      0x318u
#define SWRM_ENUMERATOR_CFG_ADDR        0x500u
#define SWRM_ENUMERATOR_SLV_DEV_ID1(m)  (0x530u + 8u * (m))
#define SWRM_ENUMERATOR_SLV_DEV_ID2(m)  (0x534u + 8u * (m))
#define SWRM_MCP_FRAME_CTRL_BANK(m)     (0x101Cu + 0x40u * (m))
#define SWRM_MCP_BUS_CTRL               0x1044u
#define SWRM_MCP_CFG_ADDR               0x1048u
#define SWRM_MCP_STATUS                 0x104Cu
#define SWRM_MCP_SLV_STATUS             0x1090u

#define SWRM_COMP_CFG_ENABLE            (1u << 0)
#define SWRM_COMP_CFG_IRQ_LEVEL         (1u << 1)
#define SWRM_FRM_GEN_ENABLED            (1u << 0)
#define SWRM_CMD_FIFO_FLUSH             (1u << 0)
#define SWRM_MCP_BUS_CLK_START          (1u << 1)
#define SWRM_DEFAULT_CLK_FREQ_HZ        9600000u
#define SWRM_MAX_CMD_ID                 14u
#define SWRM_BROADCAST_CMD_ID           0x0Fu
#define SWRM_SLV_STATUS_ATTACHED        1u

// SoundWire slave identity for WCD9380 (`compatible = "sdw20217010d00"`, sm8250-xiaomi-pipa-pipamainline.dts L1016-1030).
#define WCD_SDW_VERSION                 0x2u
#define WCD_SDW_MFG_ID                  0x0217u // Qualcomm MIPI manufacturer ID
#define WCD_SDW_PART_ID                 0x010Du // WCD9380 part ID
#define WCD_SDW_CLASS_ID                0x00u
#define WCD_SDW_RX_INSTANCE             4u      // wcd9380-rx@0,4 on swr1
#define WCD_SDW_TX_INSTANCE             3u      // wcd9380-tx@0,3 on swr2
#define WCD_SWR1_DOUT_PORTS             5u
#define WCD_SWR2_DIN_PORTS              5u

// WCD9380 register map (Linux sound/soc/codecs/wcd938x.h).
#define WCD_REG_ANA_TX_CH1              0x300Eu
#define WCD_REG_ANA_TX_CH2              0x300Fu
#define WCD_REG_ANA_TX_CH3              0x3010u
#define WCD_REG_ANA_TX_CH4              0x3011u
#define WCD_REG_ANA_MICB12_DSP_EN       0x3012u
#define WCD_REG_ANA_MICB3_DSP_EN        0x3013u
#define WCD_REG_ANA_MBHC_MECH           0x3014u
#define WCD_REG_ANA_MBHC_ELECT          0x3015u
#define WCD_REG_ANA_MBHC_ZDET           0x3016u
#define WCD_REG_ANA_MBHC_RESULT_1       0x3017u
#define WCD_REG_ANA_MBHC_RESULT_2       0x3018u
#define WCD_REG_ANA_MBHC_RESULT_3       0x3019u
#define WCD_REG_ANA_MBHC_BTN0           0x301Au
#define WCD_REG_ANA_MBHC_BTN1           0x301Bu
#define WCD_REG_ANA_MBHC_BTN2           0x301Cu
#define WCD_REG_ANA_MBHC_BTN3           0x301Du
#define WCD_REG_ANA_MBHC_BTN4           0x301Eu
#define WCD_REG_ANA_MBHC_BTN5           0x301Fu
#define WCD_REG_ANA_MBHC_BTN6           0x3020u
#define WCD_REG_ANA_MBHC_BTN7           0x3021u
#define WCD_REG_ANA_MICB1               0x3022u
#define WCD_REG_ANA_MICB2               0x3023u
#define WCD_REG_ANA_MICB2_RAMP          0x3024u
#define WCD_REG_ANA_MICB3               0x3025u
#define WCD_REG_ANA_MICB4               0x3026u
#define WCD_REG_MBHC_CTL_CLK            0x3056u
#define WCD_REG_MBHC_CTL_ANA            0x3057u
#define WCD_REG_MBHC_CTL_BCS            0x305Au
#define WCD_REG_HPH_L_STATUS            0x30C9u
#define WCD_REG_HPH_R_STATUS            0x30CAu
#define WCD_REG_HPH_CNP_EN              0x30CBu
#define WCD_REG_HPH_L_EN                0x30D3u
#define WCD_REG_HPH_R_EN                0x30D6u
#define WCD_REG_HPH_L_DAC_CTL           0x30DFu
#define WCD_REG_HPH_R_DAC_CTL           0x30E0u
#define WCD_REG_DIGITAL_CHIP_ID0        0x3401u
#define WCD_REG_DIGITAL_CHIP_ID1        0x3402u
#define WCD_REG_DIGITAL_CHIP_ID2        0x3403u
#define WCD_REG_DIGITAL_CHIP_ID3        0x3404u
#define WCD_REG_DIGITAL_SWR_TX_CLK      0x3405u
#define WCD_REG_DIGITAL_CDC_ANA_CLK     0x3408u
#define WCD_REG_DIGITAL_CDC_ANA_TX_CLK  0x3417u
#define WCD_REG_DIGITAL_EFUSE_REG_0     0x34B0u

// WCD9380 bitfields and pipa DTS calibration values (sm8250-xiaomi-pipa-pipamainline.dts L241-247).
#define WCD_MICB_MIN_MV                 1000u
#define WCD_MICB_DEF_MV                 1800u
#define WCD_MICB_MAX_MV                 2850u
#define WCD_MICB_STEP_MV                50u
#define WCD_PIPA_MICB_MV                2750u   // qcom,micbias1..4-microvolt = <2750000>
#define WCD_MICB_VOUT_MASK              0x3Fu
#define WCD_MICB_EN_SHIFT               6u
#define WCD_MICB_DISABLE                0u
#define WCD_MICB_ENABLE                 1u
#define WCD_MICB_PULL_UP                2u
#define WCD_MICB_PULL_DOWN              3u

#define WCD_EFUSE_VARIANT_MASK          0x1Eu   // GENMASK(4, 1)
#define WCD_EFUSE_VARIANT_SHIFT         1u
#define WCD_VARIANT_WCD9380             0u
#define WCD_VARIANT_WCD9385             5u

#define WCD_MBHC_MECH_INS_MASK          (1u << 5)
#define WCD_MBHC_BTN_RESULT_MASK        0x07u
#define WCD_MBHC_BTN_COUNT              8u
#define WCD_PIPA_MBHC_HEADSET_MV        1700u   // qcom,mbhc-headset-vthreshold-microvolt = <1700000>
#define WCD_PIPA_MBHC_HEADPHONE_MV      50u     // qcom,mbhc-headphone-vthreshold-microvolt = <50000>

static const uint16_t kPipaMbhcBtnMv[WCD_MBHC_BTN_COUNT] = {
    75u, 150u, 237u, 500u, 500u, 500u, 500u, 500u
};

// Decoupled analog USB-C audio switch mode notified by FSA4480 (i2c15 @ 0x42).
enum wcd_usbc_audio_mode {
    WCD_USBC_AUDIO_NONE = 0,
    WCD_USBC_AUDIO_HEADSET_NORMAL = 1,
    WCD_USBC_AUDIO_HEADSET_FLIPPED = 2,
};

// Darwin 26/27 VirtualAudio.plugin `"Codec"` 4-microphone data-source contract ('MCCs' = 4).
// Informed by oosexgang/hakios-xnu-kernel (components/audio/audio_plugin.c; APSL-2.0, clean-room BSD-2-Clause-Patent).
// Maps directly onto Xiaomi Pad 6's 4 physical WCD9380 analog microphones (AMIC1..4, MICBIAS1..4 @ 2750 mV).
#define WCD_HAL_CODEC_MAX_IN_CH         4u
#define WCD_HAL_FOURCC_MCCS             0x4D434373u // 'MCCs' custom MaxInputChannelCount property
#define WCD_HAL_MIC_IMIC                0x696D6963u // 'imic' internal bottom mic -> MICBIAS1 (bit 0)
#define WCD_HAL_MIC_SMIC                0x736D6963u // 'smic' back/secondary mic  -> MICBIAS2 (bit 1)
#define WCD_HAL_MIC_FMIC                0x666D6963u // 'fmic' front mic           -> MICBIAS3 (bit 2)
#define WCD_HAL_MIC_LMIC                0x6C6D6963u // 'lmic' second bottom mic   -> MICBIAS4 (bit 3)

static inline uint32_t wcd_mic_fourcc_to_bias_bit(uint32_t fourcc) {
    switch (fourcc) {
    case WCD_HAL_MIC_IMIC: return (1u << 0);
    case WCD_HAL_MIC_SMIC: return (1u << 1);
    case WCD_HAL_MIC_FMIC: return (1u << 2);
    case WCD_HAL_MIC_LMIC: return (1u << 3);
    default:               return 0u;
    }
}

// Convert a list of Darwin CoreAudio microphone data-source FourCCs (up to 4) into a WCD9380 MICBIAS1..4 mask.
static inline uint32_t wcd_mic_sources_to_bias_mask(const uint32_t *fourccs, size_t count) {
    if (!fourccs || count == 0u) return 0u;
    uint32_t mask = 0u;
    if (count > WCD_HAL_CODEC_MAX_IN_CH) count = WCD_HAL_CODEC_MAX_IN_CH;
    for (size_t i = 0; i < count; ++i) {
        mask |= wcd_mic_fourcc_to_bias_bit(fourccs[i]);
    }
    return mask;
}

struct wcd_sdw_dev_id {
    uint8_t  version;
    uint16_t mfg_id;
    uint16_t part_id;
    uint8_t  class_id;
    uint8_t  unique_id;
};

static inline uint32_t wcd_reset_tlmm_ctl(void) {
    return WCD_TLMM_SOUTH + WCD_GPIO_RESET * WCD_TLMM_STRIDE;
}

static inline uint32_t wcd_reset_tlmm_io(void) {
    return wcd_reset_tlmm_ctl() + 4u;
}

static inline uint32_t wcd_lpi_cfg_offset(unsigned pin) {
    return (uint32_t)pin * WCD_LPI_STRIDE;
}

static inline uint32_t wcd_lpi_pin_cfg(unsigned func, unsigned drive_code, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

// Pack a Qualcomm SoundWire v1.5.1 command FIFO word (drivers/soundwire/qcom.c SWRM_REG_VAL_PACK).
static inline uint32_t swrm_pack_cmd(uint8_t data, uint8_t dev_num, uint8_t cmd_id, uint16_t reg_addr) {
    return ((uint32_t)reg_addr) |
           (((uint32_t)cmd_id & 0xFu) << 16) |
           (((uint32_t)dev_num & 0xFu) << 20) |
           (((uint32_t)data & 0xFFu) << 24);
}

// Extract the 2-bit slave status for device number `dev_num` (0..11) from SWRM_MCP_SLV_STATUS.
static inline unsigned swrm_slave_status(uint32_t mcp_slv_status, unsigned dev_num) {
    if (dev_num >= 16u) return 0u;
    return (mcp_slv_status >> (dev_num * 2u)) & 0x3u;
}

// Parse SoundWire COMP_PARAMS (0x100) into FIFO depths and port counts (drivers/soundwire/qcom.c L41-45).
static inline unsigned swrm_params_dout_ports(uint32_t params) { return params & 0x1Fu; }
static inline unsigned swrm_params_din_ports(uint32_t params)  { return (params >> 5) & 0x1Fu; }
static inline unsigned swrm_params_wr_fifo(uint32_t params)    { return (params >> 10) & 0x1Fu; }
static inline unsigned swrm_params_rd_fifo(uint32_t params)    { return (params >> 15) & 0x1Fu; }

// Decode MIPI SoundWire 48-bit DevID from SWRM_ENUMERATOR_SLAVE_DEV_ID_1/2 registers.
static inline void swrm_decode_dev_id(uint32_t id1, uint32_t id2, struct wcd_sdw_dev_id *out) {
    if (!out) return;
    // id1 = bytes [0..3] (bit 7:4 version, 3:0 unique_id in byte 0; mfg_id bytes 1..2; part_id hi byte 3),
    // id2 = bytes [4..5] (part_id lo byte 4; class_id byte 5).
    out->version   = (uint8_t)((id1 >> 4) & 0xFu);
    out->unique_id = (uint8_t)(id1 & 0xFu);
    out->mfg_id    = (uint16_t)(((id1 >> 8) & 0xFFu) << 8 | ((id1 >> 16) & 0xFFu));
    out->part_id   = (uint16_t)(((id1 >> 24) & 0xFFu) << 8 | (id2 & 0xFFu));
    out->class_id  = (uint8_t)((id2 >> 8) & 0xFFu);
}

static inline int wcd_is_wcd9380_dev_id(const struct wcd_sdw_dev_id *id) {
    if (!id) return 0;
    return (id->version == WCD_SDW_VERSION &&
            id->mfg_id == WCD_SDW_MFG_ID &&
            id->part_id == WCD_SDW_PART_ID &&
            id->class_id == WCD_SDW_CLASS_ID) ? 1 : 0;
}

// Convert MICBIAS target voltage in mV (1000..2850 mV, 50 mV step) to WCD938X_ANA_MICB* VOUT field.
// Matches Linux sound/soc/codecs/wcd-common.c wcd_get_micb_vout_ctl_val(). Returns -1 if out of range.
static inline int wcd_micb_mv_to_vout(uint32_t mv) {
    if (mv < WCD_MICB_MIN_MV || mv > WCD_MICB_MAX_MV) return -1;
    return (int)((mv - WCD_MICB_MIN_MV) / WCD_MICB_STEP_MV);
}

static inline uint8_t wcd_micb_reg_val(unsigned mode, uint8_t vout_ctl) {
    return (uint8_t)(((mode & 0x3u) << WCD_MICB_EN_SHIFT) | (vout_ctl & WCD_MICB_VOUT_MASK));
}

// Decode WCD9380 vs WCD9385 variant from DIGITAL_EFUSE_REG_0 (0x34B0).
static inline unsigned wcd_decode_variant(uint8_t efuse_reg0) {
    return (unsigned)((efuse_reg0 & WCD_EFUSE_VARIANT_MASK) >> WCD_EFUSE_VARIANT_SHIFT);
}

// Classify analog jack accessory from measured mic-line voltage in mV against pipa DTS thresholds:
// < 50 mV = 3-pole headphone (no mic); >= 50 mV and <= 1700 mV = 4-pole headset (with mic); > 1700 mV = open/line-out.
static inline int wcd_classify_jack_mv(uint32_t mv) {
    if (mv < WCD_PIPA_MBHC_HEADPHONE_MV) return 1; // headphone (3-pole)
    if (mv <= WCD_PIPA_MBHC_HEADSET_MV)  return 2; // headset (4-pole with mic)
    return 0;                                      // open / unattached
}

// Match an MBHC button press voltage (mV) against pipa's 8-entry threshold table; returns button index 0..7 or -1.
static inline int wcd_match_mbhc_button_mv(uint32_t mv) {
    for (unsigned i = 0; i < WCD_MBHC_BTN_COUNT; ++i) {
        if (mv <= kPipaMbhcBtnMv[i]) return (int)i;
    }
    return -1;
}

// 0059-arm64-dts-sm8250-xiaomi-pipa-Add-WCD9380-microphones.patch:
// Full WCD9380 analog microphone routing table (AMIC1..5 -> MICBIAS1..4, ADC1..4 -> TX SWR_ADC0..3).
#define WCD_AMIC_COUNT                  5u
#define WCD_ACTIVE_AMIC_COUNT           4u

struct wcd_amic_route {
    uint8_t amic_id;      // 1..5 (AMIC1..AMIC5)
    uint8_t micbias_id;   // 1..4 (MICBIAS1..MICBIAS4)
    uint8_t adc_id;       // 1..4 (0 = unused/headset alternate)
    uint8_t swr_adc_ch;   // TX SWR_ADC0..3 (0..3, 0xFF = unmapped)
};

static const struct wcd_amic_route kPipaAmicRoutes[WCD_AMIC_COUNT] = {
    { 1u, 1u, 1u, 0u },   // AMIC1 -> MIC BIAS1 -> ADC1 -> TX SWR_ADC0
    { 2u, 2u, 2u, 1u },   // AMIC2 -> MIC BIAS2 -> ADC2 -> TX SWR_ADC1
    { 3u, 3u, 3u, 2u },   // AMIC3 -> MIC BIAS3 -> ADC3 -> TX SWR_ADC2
    { 4u, 3u, 4u, 3u },   // AMIC4 -> MIC BIAS3 -> ADC4 -> TX SWR_ADC3
    { 5u, 4u, 0u, 0xFFu } // AMIC5 -> MIC BIAS4 (unrouted to ADC in default quad profile)
};

// Return 1-based MICBIAS ID (1..4) for AMIC `amic_id` (1..5), or 0 if invalid.
static inline uint8_t wcd_amic_to_micbias(uint8_t amic_id) {
    for (size_t i = 0; i < WCD_AMIC_COUNT; ++i) {
        if (kPipaAmicRoutes[i].amic_id == amic_id) return kPipaAmicRoutes[i].micbias_id;
    }
    return 0u;
}

// Convert a bitmask of AMICs (bit 0 = AMIC1 .. bit 4 = AMIC5) to the required MICBIAS1..4 bitmask (bits 0..3).
static inline uint32_t wcd_amic_mask_to_micbias_mask(uint32_t amic_mask) {
    uint32_t bias_mask = 0u;
    for (size_t i = 0; i < WCD_AMIC_COUNT; ++i) {
        if ((amic_mask & (1u << (kPipaAmicRoutes[i].amic_id - 1u))) != 0u) {
            bias_mask |= (1u << (kPipaAmicRoutes[i].micbias_id - 1u));
        }
    }
    return bias_mask;
}

// 0057 (lpass-va-macro) & 0058 (pinctrl-lpass-lpi): bounded clock-enable retry helpers.
#define WCD_VA_CLK_ENABLE_RETRIES       20u
#define WCD_LPI_CLK_ENABLE_RETRIES      10u
#define WCD_CLK_ENABLE_RETRY_MS         100u

typedef int (*wcd_clk_enable_fn)(void *ctx);
typedef void (*wcd_delay_ms_fn)(void *ctx, uint32_t ms);

// Retry `enable_fn` up to `max_retries` times with `delay_ms` pause on failure.
// Returns 0 on success or the last non-zero error code.
static inline int wcd_enable_with_retry(wcd_clk_enable_fn enable_fn,
                                        wcd_delay_ms_fn delay_fn,
                                        void *ctx,
                                        uint32_t max_retries,
                                        uint32_t delay_ms,
                                        uint32_t *out_attempts) {
    if (!enable_fn || max_retries == 0u) return -1;
    int rc = -1;
    uint32_t attempt = 0u;
    while (attempt < max_retries) {
        ++attempt;
        rc = enable_fn(ctx);
        if (rc == 0) break;
        if (attempt < max_retries && delay_fn) delay_fn(ctx, delay_ms);
    }
    if (out_attempts) *out_attempts = attempt;
    return rc;
}

#endif
