// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi Pad 6 (pipa, SM8250 "kona") 33W Fast Charging (TI BQ25970 / Southchip SC8551 / NuVolta NU2105
// 2:1 switched-capacitor charge pump on i2c16 @ 0x66) board facts, register map, threshold encoders,
// integer-only 9-channel ADC decoders, and safety-gated charge-pump state machine; host-tested by FastChargeTests.c.
// Nothing here maps MMIO directly; PipaFastCharge.cpp owns XNU/IOKit MMIO and GENI I2C16 transactions.
//
// Sources (every constant cites its verified DTS / mainline Linux / LineageOS source):
//   sm8250.dtsi       : /run/media/eslam/linux/woa/ref_linux/sm8250.dtsi
//                       (qupv3_id_2@8c0000 L1024, i2c16@888000 L1126, qup_i2c16_default L5409)
//   pipamainline.dts  : /run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts
//                       (i2c16 bq2597x-standalone@66 L889-929)
//   pipa.dts          : uefi-pipa/Resources/DTBs/pipa.dts
//                       (bq2597x_master_int_default GPIO 68 L17802-17819, i2c@888000 bq2597x-standalone@66 L34295-34339)
//   gcc-sm8250.c      : /run/media/eslam/linux/woa/ref_linux/gcc-sm8250.c
//                       (wrap2 vote 0x52010, s2_clk bit 6 halt 0x1e26c, s2_clk_src 0x1e270)
//   pinctrl-sm8250.c  : Linux drivers/pinctrl/qcom/pinctrl-sm8250.c
//                       (PINGROUP 48/49 SOUTH qup16 func 1, PINGROUP 68 NORTH GPIO func 0)
//   bq25970_reg.h     : LineageOS android_kernel_xiaomi_sm8250 drivers/power/supply/ti/{bq25970_reg.h,bq2597x_charger.c}
#ifndef PIPA_FASTCHARGE_BOARD_H
#define PIPA_FASTCHARGE_BOARD_H

#include <stddef.h>
#include <stdint.h>

// ============================================================================
// 1. QUPv3 Wrapper 2 SE2 (i2c16) & TLMM Pins — sm8250.dtsi L1126, L5409
// ============================================================================

#define FC_QUP2_WRAPPER_BASE            0x008c0000ULL
#define FC_QUP2_SMMU_SID                0x0063u

#define FC_I2C16_BASE                   0x00888000ULL  // QUPv3 wrapper 2 SE2
#define FC_I2C16_SIZE                   0x00004000ULL
#define FC_I2C16_GIC_SPI                584u           // 0x248 -> GIC INTID 616
#define FC_I2C16_INTID                  (32u + FC_I2C16_GIC_SPI)
#define FC_I2C16_FREQ_HZ                400000u

// GCC QUPv3 wrapper 2 clocks (gcc-sm8250.c: enable_reg = 0x52010):
#define FC_GCC_BASE                     0x00100000ULL
#define FC_GCC_WRAP2_VOTE               0x52010u
#define FC_VOTE_WRAP2_CORE              (1u << 0)      // halt 0x23270
#define FC_VOTE_WRAP2_S_AHB             (1u << 1)      // halt 0x1e008
#define FC_VOTE_WRAP2_M_AHB             (1u << 2)      // halt 0x1e004
#define FC_VOTE_WRAP2_CORE_2X           (1u << 3)      // halt 0x23278
#define FC_VOTE_WRAP2_S2                (1u << 6)      // halt 0x1e26c (i2c16)
#define FC_VOTE_I2C16_ALL               (FC_VOTE_WRAP2_CORE | FC_VOTE_WRAP2_S_AHB | \
                                         FC_VOTE_WRAP2_M_AHB | FC_VOTE_WRAP2_CORE_2X | FC_VOTE_WRAP2_S2)
#define FC_HALT_WRAP2_M_AHB             0x1e004u
#define FC_HALT_WRAP2_S_AHB             0x1e008u
#define FC_HALT_WRAP2_S2                0x1e26cu
#define FC_HALT_WRAP2_CORE              0x23270u
#define FC_HALT_WRAP2_CORE_2X           0x23278u
#define FC_RCG_WRAP2_S2                 0x1e270u       // gcc_qupv3_wrap2_s2_clk_src
#define FC_CBCR_CLK_OFF                 (1u << 31)

// TLMM pins (pinctrl-sm8250.c: GPIO 48/49 SOUTH func 1 = qup16; GPIO 68 NORTH func 0 = GPIO IRQ):
#define FC_TLMM_BASE                    0x0f000000ULL
#define FC_TLMM_TILE_SOUTH              0x00500000u
#define FC_TLMM_TILE_NORTH              0x00900000u
#define FC_TLMM_GPIO_STRIDE             0x00001000u
#define FC_GPIO_I2C16_SDA               48u            // SOUTH
#define FC_GPIO_I2C16_SCL               49u            // SOUTH
#define FC_GPIO_INT                     68u            // NORTH (pipa.dts <0x44 0x2002>, falling edge, pull-up)
#define FC_FUNC_GPIO                    0u
#define FC_FUNC_QUP16                   1u
#define FC_DRIVE_2MA                    0u
#define FC_PULL_NONE                    0u
#define FC_PULL_UP                      3u

// GENI I2C offsets & 19.2 MHz 400 kHz timing (i2c-qcom-geni.c):
#define FC_GENI_SER_M_CLK_CFG           0x048u
#define FC_GENI_FW_REVISION_RO          0x068u
#define FC_GENI_CLK_SEL                 0x07cu
#define FC_GENI_BYTE_GRAN               0x254u
#define FC_GENI_DMA_MODE_EN             0x258u
#define FC_GENI_TX_PACKING_CFG0         0x260u
#define FC_GENI_TX_PACKING_CFG1         0x264u
#define FC_I2C_TX_TRANS_LEN             0x26cu
#define FC_I2C_RX_TRANS_LEN             0x270u
#define FC_I2C_SCL_COUNTERS             0x278u
#define FC_GENI_RX_PACKING_CFG0         0x284u
#define FC_GENI_RX_PACKING_CFG1         0x288u
#define FC_GENI_M_CMD0                  0x600u
#define FC_GENI_M_CMD_CTRL              0x604u
#define FC_GENI_M_IRQ_STATUS            0x610u
#define FC_GENI_M_IRQ_CLEAR             0x618u
#define FC_GENI_TX_FIFO0                0x700u
#define FC_GENI_RX_FIFO0                0x780u
#define FC_GENI_PROTO_I2C               3u
#define FC_GENI_I2C_400K_DIV            2u
#define FC_GENI_I2C_400K_THIGH          5u
#define FC_GENI_I2C_400K_TLOW           11u
#define FC_GENI_I2C_400K_TCYCLE         22u
#define FC_GENI_I2C_CMD_WRITE           1u
#define FC_GENI_I2C_CMD_READ            2u
#define FC_GENI_I2C_STOP_STRETCH        (1u << 2)
#define FC_GENI_M_CMD_DONE              (1u << 0)
#define FC_GENI_M_I2C_ERR_MASK          ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))
// 4x8-bit MSB-first FIFO packing (UniXNU QcomGeniSpi/GeniSpi.c & Linux i2c-qcom-geni.c geni_se_config_packing(se, 8, 4, true)):
#define FC_GENI_PACKING_CFG0            0x0007f8feu
#define FC_GENI_PACKING_CFG1            0x000ffefeu

// ============================================================================
// 2. BQ25970 / SC8551 / NU2105 Charge Pump Register Map (bq25970_reg.h, 0x66)
// ============================================================================

#define BQ_I2C_ADDR                     0x66u

#define BQ_REG_BAT_OVP                  0x00u  // bit 7 DIS, bits 5:0 threshold (BQ: 3475+25*n; SC8551: 3500+25*n mV)
#define BQ_REG_BAT_OVP_ALM              0x01u  // bit 7 DIS, bits 5:0 threshold (3500+25*n mV)
#define BQ_REG_BAT_OCP                  0x02u  // bit 7 DIS, bits 6:0 threshold (2000+100*n mA)
#define BQ_REG_BAT_OCP_ALM              0x03u  // bit 7 DIS, bits 6:0 threshold (2000+100*n mA)
#define BQ_REG_BAT_UCP_ALM              0x04u  // bit 7 DIS, bits 6:0 threshold (50*n mA)
#define BQ_REG_AC_OVP                   0x05u  // bits 2:0 threshold (11+n V, 7 = 6.5V)
#define BQ_REG_BUS_OVP                  0x06u  // bit 7 VBUS_PD_EN, bits 6:0 threshold (5950+50*n mV)
#define BQ_REG_BUS_OVP_ALM              0x07u  // bit 7 DIS, bits 6:0 threshold (6000+50*n mV)
#define BQ_REG_BUS_OCP                  0x08u  // bit 7 DIS, bits 3:0 threshold (1000+250*n mA)
#define BQ_REG_BUS_OCP_ALM              0x09u  // bit 7 DIS, bits 6:0 threshold (50*n mA)
#define BQ_REG_CONVERTER_STATE          0x0au  // TSHUT/VBUS_ERR_LO/HI/SS_TIMEOUT/CONV_SWITCHING/CONV_OCP/PIN_DIAG
#define BQ_REG_CTRL1                    0x0bu  // bit 7 REG_RST, bits 6:4 FSW, bit 3 WD_FLAG, bit 2 WD_DIS, bits 1:0 WD_TIME
#define BQ_REG_CTRL2                    0x0cu  // bit 7 CHG_EN, bits 6:5 MS, bits 4:3 FREQ_SHIFT, bits 2:0 TSBUS/TSBAT/TDIE_DIS
#define BQ_REG_INT_STAT                 0x0du  // Alarm/insert/ADC_DONE live status
#define BQ_REG_INT_FLAG                 0x0eu  // Latched alarm/insert flags
#define BQ_REG_INT_MASK                 0x0fu
#define BQ_REG_FLT_STAT                 0x10u  // BAT_OVP/BAT_OCP/BUS_OVP/BUS_OCP/TSBUS/TSBAT/TDIE live fault status
#define BQ_REG_FLT_FLAG                 0x11u  // Latched fault flags
#define BQ_REG_FLT_MASK                 0x12u
#define BQ_REG_PART_INFO                0x13u  // Device ID
#define BQ_REG_ADC_CTRL                 0x14u  // bit 7 ADC_EN, bit 6 RATE, bit 5 AVG, bits 3:2 SAMPLE, bit 0 IBUS_DIS
#define BQ_REG_ADC_FN_DIS               0x15u  // VBUS/VAC/VOUT/VBAT/IBAT/TSBUS/TSBAT/TDIE channel disable bits
#define BQ_REG_IBUS_ADC1                0x16u  // 16-bit BE (0x16 MSB, 0x17 LSB)
#define BQ_REG_VBUS_ADC1                0x18u
#define BQ_REG_VAC_ADC1                 0x1au
#define BQ_REG_VOUT_ADC1                0x1cu
#define BQ_REG_VBAT_ADC1                0x1eu
#define BQ_REG_IBAT_ADC1                0x20u
#define BQ_REG_TSBUS_ADC1               0x22u
#define BQ_REG_TSBAT_ADC1               0x24u
#define BQ_REG_TDIE_ADC1                0x26u
#define BQ_REG_TSBUS_FLT                0x28u
#define BQ_REG_TSBAT_FLT                0x29u
#define BQ_REG_TDIE_ALM                 0x2au  // 30 C + 0.5 C * val (val = (degC - 30) * 2)
#define BQ_REG_CTRL3                    0x2bu
#define BQ_REG_REGULATION               0x2cu
#define BQ_REG_SC8551_ADC_ACC           0x34u  // SC8551 ADC accuracy enhancement (write 0x01)

// Chip IDs (bq25970_reg.h L441-446 & bq2597x_charger.c L1459-1466):
#define BQ_DEV_ID_BQ25970               0x10u
#define BQ_DEV_ID_BQ25968               0x16u
#define BQ_DEV_ID_SC8551                0x00u
#define BQ_DEV_ID_SC8551A               0x51u
#define BQ_DEV_ID_NU2105                0xc0u

// CONVERTER_STATE (0x0A) & FLT_STAT (0x10) masks:
#define BQ_STAT_TSHUT_FLAG              (1u << 7)
#define BQ_STAT_TSHUT                   (1u << 6)
#define BQ_STAT_VBUS_ERR_LO             (1u << 5)
#define BQ_STAT_VBUS_ERR_HI             (1u << 4)
#define BQ_STAT_SS_TIMEOUT              (1u << 3)
#define BQ_STAT_CONV_SWITCHING          (1u << 2)
#define BQ_STAT_CONV_OCP                (1u << 1)
#define BQ_STAT_PIN_DIAG_FAIL           (1u << 0)
#define BQ_CONV_FAULT_MASK              (BQ_STAT_TSHUT | BQ_STAT_VBUS_ERR_LO | BQ_STAT_VBUS_ERR_HI | \
                                         BQ_STAT_SS_TIMEOUT | BQ_STAT_CONV_OCP)

#define BQ_FLT_BAT_OVP                  (1u << 7)
#define BQ_FLT_BAT_OCP                  (1u << 6)
#define BQ_FLT_BUS_OVP                  (1u << 5)
#define BQ_FLT_BUS_OCP                  (1u << 4)
#define BQ_FLT_TSBAT                    (1u << 2)
#define BQ_FLT_TSBUS                    (1u << 1)
#define BQ_FLT_TDIE_ALM                 (1u << 0)
#define BQ_HARD_FAULT_MASK              (BQ_FLT_BAT_OVP | BQ_FLT_BAT_OCP | BQ_FLT_BUS_OVP | BQ_FLT_BUS_OCP)

// CTRL1 (0x0B) & CTRL2 (0x0C) & ADC_CTRL (0x14) fields:
#define BQ_CTRL1_REG_RST                (1u << 7)
#define BQ_CTRL1_FSW_500KHZ             (4u << 4)
#define BQ_CTRL1_WD_DIS                 (1u << 2)
#define BQ_CTRL1_WD_5S                  2u
#define BQ_CTRL1_WD_30S                 3u

#define BQ_CTRL2_CHG_EN                 (1u << 7)
#define BQ_CTRL2_MS_STANDALONE          (0u << 5)
#define BQ_CTRL2_TSBUS_DIS              (1u << 2)
#define BQ_CTRL2_TSBAT_DIS              (1u << 1)
#define BQ_CTRL2_TDIE_DIS               (1u << 0)

#define BQ_ADC_CTRL_EN                  (1u << 7)
#define BQ_ADC_CTRL_CONTINOUS           (0u << 6)
#define BQ_ADC_CTRL_SAMPLE_15BIT        (0u << 2)

// Exact Xiaomi Pad 6 (pipa) DTS thresholds (pipamainline.dts L911-927 & pipa.dts L34327-34337):
#define FC_PIPA_BAT_OVP_MV              4550u  // 0x11c6
#define FC_PIPA_BAT_OVP_ALM_MV          4525u  // 0x11ad (disabled)
#define FC_PIPA_BUS_OVP_MV              12000u // 0x2ee0
#define FC_PIPA_BUS_OVP_ALM_MV          11000u // 0x2af8
#define FC_PIPA_BUS_OCP_MA              3800u  // 0xed8
#define FC_PIPA_BUS_OCP_ALM_MA          3500u  // 0xdac
#define FC_PIPA_AC_OVP_V                14u    // 0x0e
#define FC_PIPA_TSBUS_TH                0x15u  // 4.1%
#define FC_PIPA_TSBAT_TH                0x15u  // 4.1%
#define FC_PIPA_TDIE_ALM_C              145u   // 0x91

// Safe runtime envelope for enabling 2:1 charge pump (33W PPS: ~9V-11V VBUS, 3.5V-4.45V VBAT):
#define FC_SAFE_VBAT_MIN_MV             3500
#define FC_SAFE_VBAT_MAX_MV             4450
#define FC_SAFE_VBUS_MAX_MV             11500
#define FC_SAFE_VBUS_HEADROOM_MV        200    // require VBUS >= 2*VBAT + 200 mV before enabling 2:1 pump
#define FC_SAFE_TDIE_MAX_DECI_C         950    // 95.0 C software ceiling (well below 145 C hardware alarm)

// ============================================================================
// 3. Pure Helpers: Vendor ID, Threshold Encoding, Integer ADC Scaling, Safety Gate
// ============================================================================

enum fc_chip_vendor {
    FC_VENDOR_UNKNOWN = 0,
    FC_VENDOR_BQ25970 = 1,
    FC_VENDOR_SC8551  = 2,
    FC_VENDOR_NU2105  = 3,
    FC_VENDOR_BQ25968 = 4,
};

enum fc_adc_chan {
    FC_ADC_IBUS = 0,
    FC_ADC_VBUS = 1,
    FC_ADC_VAC  = 2,
    FC_ADC_VOUT = 3,
    FC_ADC_VBAT = 4,
    FC_ADC_IBAT = 5,
    FC_ADC_TSBUS = 6,
    FC_ADC_TSBAT = 7,
    FC_ADC_TDIE = 8,
    FC_ADC_COUNT = 9,
};

struct fc_telemetry {
    int ibus_ma;
    int vbus_mv;
    int vac_mv;
    int vout_mv;
    int vbat_mv;
    int ibat_ma;
    int tdie_deci_c;  // tenths of deg C (e.g., 365 = 36.5 C)
    uint8_t conv_state;
    uint8_t int_stat;
    uint8_t flt_stat;
    int switching;
    int adapter_present;
    int vbat_present;
    int fault_active;
};

struct fc_io {
    void *cookie;
    int (*i2c_read8)(void *cookie, uint8_t addr, uint8_t reg, uint8_t *out);
    int (*i2c_write8)(void *cookie, uint8_t addr, uint8_t reg, uint8_t val);
};

static inline uint32_t fc_tlmm_tile(unsigned gpio) {
    return (gpio == FC_GPIO_INT) ? FC_TLMM_TILE_NORTH : FC_TLMM_TILE_SOUTH;
}

static inline uint32_t fc_tlmm_ctl(unsigned gpio) {
    return fc_tlmm_tile(gpio) + (uint32_t)gpio * FC_TLMM_GPIO_STRIDE;
}

static inline uint32_t fc_pin_cfg(unsigned func, unsigned drive, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

static inline enum fc_chip_vendor fc_identify_vendor(uint8_t reg13) {
    if (reg13 == BQ_DEV_ID_SC8551 || reg13 == BQ_DEV_ID_SC8551A) return FC_VENDOR_SC8551;
    if (reg13 == BQ_DEV_ID_NU2105) return FC_VENDOR_NU2105;
    if (reg13 == BQ_DEV_ID_BQ25968) return FC_VENDOR_BQ25968;
    if (reg13 == BQ_DEV_ID_BQ25970 || (reg13 & 0x0fu) == 0x00u) return FC_VENDOR_BQ25970;
    return FC_VENDOR_UNKNOWN;
}

// Threshold register encoders (verified against bq25970_reg.h & bq2597x_charger.c):
static inline uint8_t fc_encode_bat_ovp(enum fc_chip_vendor vendor, unsigned mv, int disable) {
    unsigned base = (vendor == FC_VENDOR_SC8551) ? 3500u : 3475u;
    unsigned code = (mv > base) ? (mv - base) / 25u : 0u;
    if (code > 0x3fu) code = 0x3fu;
    return (uint8_t)((disable ? 0x80u : 0x00u) | code);
}

static inline uint8_t fc_encode_bat_ovp_alm(unsigned mv, int disable) {
    unsigned code = (mv > 3500u) ? (mv - 3500u) / 25u : 0u;
    if (code > 0x3fu) code = 0x3fu;
    return (uint8_t)((disable ? 0x80u : 0x00u) | code);
}

static inline uint8_t fc_encode_ac_ovp(unsigned volts) {
    if (volts == 65u) return 0x07u;  // 6.5 V special code
    unsigned code = (volts > 11u) ? (volts - 11u) : 0u;
    if (code > 6u) code = 6u;
    return (uint8_t)code;
}

static inline uint8_t fc_encode_bus_ovp(unsigned mv) {
    unsigned code = (mv > 5950u) ? (mv - 5950u) / 50u : 0u;
    if (code > 0x7fu) code = 0x7fu;
    return (uint8_t)code;
}

static inline uint8_t fc_encode_bus_ovp_alm(unsigned mv, int disable) {
    unsigned code = (mv > 6000u) ? (mv - 6000u) / 50u : 0u;
    if (code > 0x7fu) code = 0x7fu;
    return (uint8_t)((disable ? 0x80u : 0x00u) | code);
}

static inline uint8_t fc_encode_bus_ocp(unsigned ma, int disable) {
    unsigned code = (ma > 1000u) ? (ma - 1000u) / 250u : 0u;
    if (code > 0x0fu) code = 0x0fu;
    return (uint8_t)((disable ? 0x80u : 0x00u) | code);
}

static inline uint8_t fc_encode_bus_ocp_alm(unsigned ma, int disable) {
    unsigned code = ma / 50u;
    if (code > 0x7fu) code = 0x7fu;
    return (uint8_t)((disable ? 0x80u : 0x00u) | code);
}

static inline uint8_t fc_encode_tdie_alm(unsigned deg_c) {
    unsigned code = (deg_c > 30u) ? (deg_c - 30u) * 2u : 0u;
    if (code > 0xffu) code = 0xffu;
    return (uint8_t)code;
}

// Integer-only ADC scaling (zero FP/NEON in kernel!) matching bq25970_reg.h & bq2597x_charger.c:
// Input: big-endian (msb, lsb) register pair from 0x16..0x27.
// Output: mA for IBUS/IBAT, mV for VBUS/VAC/VOUT/VBAT, deci-C for TDIE (0.5 C/LSB -> raw * 5 deci-C).
static inline int fc_decode_adc(enum fc_chip_vendor vendor, enum fc_adc_chan chan, uint8_t msb, uint8_t lsb) {
    int16_t raw = (int16_t)(((uint16_t)msb << 8) | (uint16_t)lsb);
    int64_t r = (int64_t)raw;
    if (chan == FC_ADC_TDIE) {
        // Both BQ25970 (0.5 C/LSB) and SC8551 (0.5 C/LSB): raw * 5 deci-C.
        return (int)(r * 5);
    }
    if (vendor == FC_VENDOR_SC8551) {
        switch (chan) {
            case FC_ADC_IBUS: return (int)((r * 25) / 16);     // 1.5625 mA/LSB
            case FC_ADC_VBUS: return (int)((r * 15) / 4);      // 3.75 mV/LSB
            case FC_ADC_VAC:  return (int)(r * 5);             // 5.0 mV/LSB
            case FC_ADC_VOUT: return (int)((r * 5) / 4);       // 1.25 mV/LSB
            case FC_ADC_VBAT: return (int)((r * 503) / 400);   // 1.2575 mV/LSB
            case FC_ADC_IBAT: return (int)((r * 25) / 8);      // 3.125 mA/LSB
            default:          return (int)r;
        }
    }
    if (vendor == FC_VENDOR_NU2105 && chan == FC_ADC_VBAT) {
        return (int)((r * 1001803LL) / 1000000LL);             // NU2105 1 + 0.001803 calibration
    }
    // BQ25970 / BQ25968: 1 mA / 1 mV per LSB directly:
    return (int)r;
}

// Program Xiaomi Pad 6 DTS safety thresholds + standalone mode (CHG_EN=0, 30s watchdog enabled) + continuous ADC:
static inline int fc_program_pipa_config(const struct fc_io *io, enum fc_chip_vendor vendor) {
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BAT_OVP,
                       fc_encode_bat_ovp(vendor, FC_PIPA_BAT_OVP_MV, 0))) return -1;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BAT_OVP_ALM,
                       fc_encode_bat_ovp_alm(FC_PIPA_BAT_OVP_ALM_MV, 1))) return -2;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BAT_OCP, 0x80u)) return -3;      // bat-ocp-disable
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BAT_OCP_ALM, 0x80u)) return -4;  // bat-ocp-alarm-disable
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BAT_UCP_ALM, 0x80u)) return -5;  // bat-ucp-alarm-disable
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_AC_OVP, fc_encode_ac_ovp(FC_PIPA_AC_OVP_V))) return -6;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BUS_OVP, fc_encode_bus_ovp(FC_PIPA_BUS_OVP_MV))) return -7;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BUS_OVP_ALM,
                       fc_encode_bus_ovp_alm(FC_PIPA_BUS_OVP_ALM_MV, 0))) return -8;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BUS_OCP,
                       fc_encode_bus_ocp(FC_PIPA_BUS_OCP_MA, 0))) return -9;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_BUS_OCP_ALM,
                       fc_encode_bus_ocp_alm(FC_PIPA_BUS_OCP_ALM_MA, 0))) return -10;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_TSBUS_FLT, FC_PIPA_TSBUS_TH)) return -11;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_TSBAT_FLT, FC_PIPA_TSBAT_TH)) return -12;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_TDIE_ALM, fc_encode_tdie_alm(FC_PIPA_TDIE_ALM_C))) return -13;

    // 500 kHz switching frequency, 30 s hardware watchdog ENABLED (WD_DIS = 0) so OS hang auto-disables pump:
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_CTRL1, BQ_CTRL1_FSW_500KHZ | BQ_CTRL1_WD_30S)) return -14;
    // Standalone mode, CHG_EN = 0 (safe off until PPS window verified), therm disables matching pipa.dts:
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_CTRL2,
                       BQ_CTRL2_MS_STANDALONE | BQ_CTRL2_TSBUS_DIS | BQ_CTRL2_TSBAT_DIS | BQ_CTRL2_TDIE_DIS)) return -15;
    // Enable continuous 15-bit ADC across all channels:
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_ADC_FN_DIS, 0x00u)) return -16;
    if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_ADC_CTRL,
                       BQ_ADC_CTRL_EN | BQ_ADC_CTRL_CONTINOUS | BQ_ADC_CTRL_SAMPLE_15BIT)) return -17;
    if (vendor == FC_VENDOR_SC8551) {
        if (io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_SC8551_ADC_ACC, 0x01u)) return -18;
    }
    return 0;
}

// Read live status & 7 key ADC channels (IBUS, VBUS, VAC, VOUT, VBAT, IBAT, TDIE):
static inline int fc_read_telemetry(const struct fc_io *io, enum fc_chip_vendor vendor, struct fc_telemetry *t) {
    __builtin_memset(t, 0, sizeof *t);
    if (io->i2c_read8(io->cookie, BQ_I2C_ADDR, BQ_REG_CONVERTER_STATE, &t->conv_state)) return -1;
    if (io->i2c_read8(io->cookie, BQ_I2C_ADDR, BQ_REG_INT_STAT, &t->int_stat)) return -2;
    if (io->i2c_read8(io->cookie, BQ_I2C_ADDR, BQ_REG_FLT_STAT, &t->flt_stat)) return -3;

    t->switching = (t->conv_state & BQ_STAT_CONV_SWITCHING) != 0u;
    t->adapter_present = (t->int_stat & (1u << 2)) != 0u;
    t->vbat_present = (t->int_stat & (1u << 1)) != 0u;
    t->fault_active = ((t->conv_state & BQ_CONV_FAULT_MASK) != 0u) || ((t->flt_stat & BQ_HARD_FAULT_MASK) != 0u);

    static const struct { uint8_t reg; enum fc_adc_chan ch; } kChans[] = {
        { BQ_REG_IBUS_ADC1, FC_ADC_IBUS }, { BQ_REG_VBUS_ADC1, FC_ADC_VBUS },
        { BQ_REG_VAC_ADC1,  FC_ADC_VAC  }, { BQ_REG_VOUT_ADC1, FC_ADC_VOUT },
        { BQ_REG_VBAT_ADC1, FC_ADC_VBAT }, { BQ_REG_IBAT_ADC1, FC_ADC_IBAT },
        { BQ_REG_TDIE_ADC1, FC_ADC_TDIE },
    };
    int vals[7] = {0};
    for (size_t i = 0; i < 7u; ++i) {
        uint8_t hi = 0, lo = 0;
        if (io->i2c_read8(io->cookie, BQ_I2C_ADDR, kChans[i].reg, &hi)) return -10 - (int)i;
        if (io->i2c_read8(io->cookie, BQ_I2C_ADDR, (uint8_t)(kChans[i].reg + 1u), &lo)) return -20 - (int)i;
        vals[i] = fc_decode_adc(vendor, kChans[i].ch, hi, lo);
    }
    t->ibus_ma = vals[0];
    t->vbus_mv = vals[1];
    t->vac_mv = vals[2];
    t->vout_mv = vals[3];
    t->vbat_mv = vals[4];
    t->ibat_ma = vals[5];
    t->tdie_deci_c = vals[6];
    return 0;
}

// Strict safety gate deciding whether the 2:1 charge pump may be enabled (CHG_EN=1):
// Returns 1 if ALL safety invariants hold (valid PPS 2*VBAT+200mV..11.5V window, safe VBAT, no faults, cool die), 0 otherwise.
static inline int fc_safety_allow_pump(enum fc_chip_vendor vendor, const struct fc_telemetry *t) {
    if (vendor == FC_VENDOR_UNKNOWN || !t) return 0;
    if (t->fault_active) return 0;
    if (!t->adapter_present || !t->vbat_present) return 0;
    if (t->vbat_mv < FC_SAFE_VBAT_MIN_MV || t->vbat_mv > FC_SAFE_VBAT_MAX_MV) return 0;
    int min_pps_vbus = 2 * t->vbat_mv + FC_SAFE_VBUS_HEADROOM_MV;
    if (t->vbus_mv < min_pps_vbus || t->vbus_mv > FC_SAFE_VBUS_MAX_MV) return 0;
    if (t->tdie_deci_c >= FC_SAFE_TDIE_MAX_DECI_C) return 0;
    return 1;
}

static inline int fc_set_pump_enable(const struct fc_io *io, int enable) {
    uint8_t ctrl2 = BQ_CTRL2_MS_STANDALONE | BQ_CTRL2_TSBUS_DIS | BQ_CTRL2_TSBAT_DIS | BQ_CTRL2_TDIE_DIS;
    if (enable) ctrl2 |= BQ_CTRL2_CHG_EN;
    return io->i2c_write8(io->cookie, BQ_I2C_ADDR, BQ_REG_CTRL2, ctrl2);
}


// Change-gated IORegistry telemetry cache for PipaFastCharge (avoids 10+ OSNumber allocations/2s when steady).
struct fc_telemetry_cache {
    int valid;
    int pump_enabled;
    int adapter_present;
    int vbat_present;
    int fault_active;
    uint8_t flt_stat;
    int vbus_mv;
    int ibus_ma;
    int vbat_mv;
    int ibat_ma;
    int tdie_deci_c;
};

static inline int fc_telemetry_is_dirty(struct fc_telemetry_cache *c,
                                        const struct fc_telemetry *t,
                                        int pump_enabled) {
    if (!c || !t) return 1;
    int dirty = !c->valid || c->pump_enabled != pump_enabled ||
                c->adapter_present != t->adapter_present ||
                c->vbat_present != t->vbat_present ||
                c->fault_active != t->fault_active ||
                c->flt_stat != t->flt_stat;
    if (!dirty) {
        int dvbus = t->vbus_mv - c->vbus_mv;
        int dibus = t->ibus_ma - c->ibus_ma;
        int dvbat = t->vbat_mv - c->vbat_mv;
        int dibat = t->ibat_ma - c->ibat_ma;
        int dtdie = t->tdie_deci_c - c->tdie_deci_c;
        if (dvbus < 0) dvbus = -dvbus;
        if (dibus < 0) dibus = -dibus;
        if (dvbat < 0) dvbat = -dvbat;
        if (dibat < 0) dibat = -dibat;
        if (dtdie < 0) dtdie = -dtdie;
        if (dvbus >= 25 || dibus >= 25 || dvbat >= 10 || dibat >= 25 || dtdie >= 10) dirty = 1;
    }
    if (dirty) {
        c->valid = 1;
        c->pump_enabled = pump_enabled;
        c->adapter_present = t->adapter_present;
        c->vbat_present = t->vbat_present;
        c->fault_active = t->fault_active;
        c->flt_stat = t->flt_stat;
        c->vbus_mv = t->vbus_mv;
        c->ibus_ma = t->ibus_ma;
        c->vbat_mv = t->vbat_mv;
        c->ibat_ma = t->ibat_ma;
        c->tdie_deci_c = t->tdie_deci_c;
    }
    return dirty;
}

// Thermal charging control & charge-bypass hysteresis policy (aligned with Xiaomi charging thermal policy).
// Enforces charge-pump bypass (CHG_EN=0) when SoC >= 47.0 C or BQ25970 die >= 90.0 C,
// and only re-enables once SoC <= 43.0 C and die <= 80.0 C (prevents rapid pump toggling).
#define FC_THM_SOC_BYPASS_ON_MC    47000
#define FC_THM_SOC_BYPASS_OFF_MC   43000
#define FC_THM_DIE_BYPASS_ON_DC    900
#define FC_THM_DIE_BYPASS_OFF_DC   800

static inline int fc_thermal_charge_bypass(int soc_temp_mc, int tdie_deci_c, int prev_bypass) {
    if (soc_temp_mc >= FC_THM_SOC_BYPASS_ON_MC || tdie_deci_c >= FC_THM_DIE_BYPASS_ON_DC) {
        return 1;
    }
    if (prev_bypass) {
        if ((soc_temp_mc <= 0 || soc_temp_mc <= FC_THM_SOC_BYPASS_OFF_MC) &&
            tdie_deci_c <= FC_THM_DIE_BYPASS_OFF_DC) {
            return 0;
        }
        return 1;
    }
    return 0;
}

// ============================================================================
// 4. SMB5 Input Current Limit (ICL) & input_suspend Bypass Helpers
//    Verified against maakiopus/linux-pipa-patches 0037, 0061, 0094, 0095, 0207
// ============================================================================

#define FC_SMB_PPID_CHGR                0x210u
#define FC_SMB_PPID_USBIN               0x213u
#define FC_SMB_CHG_ENABLE_CMD           0x42u   // CHGR 0x42 bit 0 (0037, 0095)
#define FC_SMB_CHG_ENABLE_BIT           (1u << 0)
#define FC_SMB_FAST_CHG_CURR_CFG        0x61u   // CHGR 0x61 (0037, 0094)
#define FC_SMB_PIPA_FCC_RAW             0x72u   // 0094: FAST_CHARGE_CURRENT_CFG = 0x72
#define FC_SMB_USBIN_RT_STS             0x10u   // USBIN 0x310 relative to 0x1000 (0037, 0207)
#define FC_SMB_USBIN_PLUGIN_BIT         (1u << 4)
#define FC_SMB_USBIN_CMD_IL             0x40u   // USBIN 0x340 relative to 0x1000 (0037, 0095)
#define FC_SMB_USBIN_SUSPEND_BIT        (1u << 0)
#define FC_SMB_USBIN_ICL_CFG            0x70u   // USBIN 0x370 relative to 0x1000 (0037)
#define FC_SMB_ICL_STEP_MA              50u     // 0037: CURRENT_SCALE_FACTOR = 50000 uA
#define FC_SMB_ICL_MAX_MA               4950u   // 0037: max 4950000 uA
#define FC_PIPA_5V3A_OP_SINK_UW         15000000u  // 0061: 5V/3A = 15W
#define FC_PUMP_MIN_ADVERTISED_MA       1500u   // minimum advertised input current before allowing 2:1 pump

enum fc_input_suspend_mode {
    FC_SUSPEND_NONE   = 0,  // USB active, charging enabled (0095 val=0)
    FC_SUSPEND_USB    = 1,  // USB input suspended, charging bit set (0095 val=1)
    FC_SUSPEND_BYPASS = 2,  // USB active (system power), charging disabled (0095 val=2)
};

// Always pet the 30 s hardware watchdog (BQ_REG_CTRL1) whenever stage >= 3 is active,
// even when CHG_EN=0, so the pump controller never resets or latches off in stage 3.
static inline int fc_watchdog_needs_pet(unsigned stage_done) {
    return stage_done >= 3u ? 1 : 0;
}

// Normalize SMB5 USBIN_RT_STS plugin bit to 0/1 (matches linux-pipa-patches 0207).
static inline int fc_smb_online(uint8_t usbin_rt_sts) {
    return (usbin_rt_sts & FC_SMB_USBIN_PLUGIN_BIT) ? 1 : 0;
}

// Encode USBIN input current limit (mA) for SMB5 USBIN_CURRENT_LIMIT_CFG (50 mA/LSB, max 4950 mA).
static inline uint8_t fc_smb_encode_icl_ma(uint32_t ma) {
    if (ma > FC_SMB_ICL_MAX_MA) ma = FC_SMB_ICL_MAX_MA;
    return (uint8_t)(ma / FC_SMB_ICL_STEP_MA);
}

// Compute SMB5 register values for input_suspend mode (matches linux-pipa-patches 0095).
static inline int fc_compute_input_suspend_regs(int mode, uint8_t *usbin_cmd_il_val, uint8_t *chg_en_val) {
    if (!usbin_cmd_il_val || !chg_en_val) return -1;
    if (mode == FC_SUSPEND_BYPASS) {
        *usbin_cmd_il_val = 0u;
        *chg_en_val = 0u;
        return 0;
    }
    if (mode == FC_SUSPEND_USB) {
        *usbin_cmd_il_val = FC_SMB_USBIN_SUSPEND_BIT;
        *chg_en_val = FC_SMB_CHG_ENABLE_BIT;
        return 0;
    }
    if (mode == FC_SUSPEND_NONE) {
        *usbin_cmd_il_val = 0u;
        *chg_en_val = FC_SMB_CHG_ENABLE_BIT;
        return 0;
    }
    return -2;
}

// Enforce advertised_ma, 5V/3A sink floor/ceiling, thermal bypass, and input_suspend mode.
static inline uint32_t fc_effective_icl_ma(int vbus_present, uint32_t advertised_ma,
                                           int thermal_bypass, int input_suspend_mode) {
    if (!vbus_present || input_suspend_mode == FC_SUSPEND_USB) return 0u;
    if (thermal_bypass || input_suspend_mode == FC_SUSPEND_BYPASS) return 500u;
    uint32_t limit = (advertised_ma > 0u) ? advertised_ma : 3000u;
    if (limit > FC_SMB_ICL_MAX_MA) limit = FC_SMB_ICL_MAX_MA;
    return limit;
}

static inline int fc_advertised_allows_pump(uint32_t advertised_ma, int input_suspend_mode) {
    if (input_suspend_mode != FC_SUSPEND_NONE) return 0;
    if (advertised_ma > 0u && advertised_ma < FC_PUMP_MIN_ADVERTISED_MA) return 0;
    return 1;
}

// ============================================================================
// 5. SPMI PMIC Arbiter v5 Constants for Direct SMB5 Writes (0037, 0095, 0207)
//    Matches SM8250 layout in ThermalBoard.h / RtcPowerBoard.h / PipaRtcPower.cpp
// ============================================================================

#define FC_SPMI_CORE_BASE               0x0C440000ULL
#define FC_SPMI_CHNLS_BASE              0x0C600000ULL
#define FC_SPMI_OBSRVR_BASE             0x0E600000ULL
#define FC_SPMI_CNFG_BASE               0x0C40A000ULL
#define FC_SPMI_CORE_SIZE               0x00004000ULL
#define FC_SPMI_CNFG_SIZE               0x00002000ULL
#define FC_SPMI_APID_MAP_OFF            0x0900u
#define FC_SPMI_CNFG_OWNER_OFF          0x0700u
#define FC_SPMI_MAX_APIDS               512u
#define FC_SPMI_OBS_STRIDE              0x0080ULL
#define FC_SPMI_CHNL_STRIDE             0x10000ULL
#define FC_SPMI_CMD_OFF                 0x00u
#define FC_SPMI_STATUS_OFF              0x08u
#define FC_SPMI_WDATA0_OFF              0x10u
#define FC_SPMI_RDATA0_OFF              0x18u
#define FC_SPMI_STATUS_DONE             (1u << 0)
#define FC_SPMI_STATUS_ERR_MASK         0xFF00u

static inline uint32_t fc_spmi_read_cmd(uint8_t reg) {
    return (1u << 27) | ((uint32_t)reg << 4);
}

static inline uint32_t fc_spmi_write_cmd(uint8_t reg) {
    return (uint32_t)reg << 4;
}

static inline int fc_spmi_apid_is_ee0(uint32_t cnfg_owner_reg) {
    return ((cnfg_owner_reg & 7u) == 0u) ? 1 : 0;
}

// ============================================================================
// 6. USB-PD PPS (0192 / 0204) PDO/APDO Negotiation & Thermal-Derated Envelope
//    Supports Fixed 5V/9V/12V PDOs + SPR PPS APDO 3.3-11.0V up to 3.0A (27-33W)
// ============================================================================

#define FC_PD_CAP_FIXED_5V              (1u << 0)
#define FC_PD_CAP_FIXED_9V              (1u << 1)
#define FC_PD_CAP_FIXED_12V             (1u << 2)
#define FC_PD_CAP_PPS_APDO              (1u << 3)

#define FC_PD_FIXED_5V_MV               5000u
#define FC_PD_FIXED_9V_MV               9000u
#define FC_PD_FIXED_12V_MV              12000u

#define FC_PD_PPS_MIN_MV                3300u
#define FC_PD_PPS_MAX_MV                11000u
#define FC_PD_PPS_MAX_MA                3000u
#define FC_PD_PPS_STEP_MV               20u
#define FC_PD_PPS_STEP_MA               50u

#define FC_PD_MAX_POWER_MW              33000u  // 33W PPS ceiling (Xiaomi Pad 6 pipa)
#define FC_PD_SAFE_FIXED_CAP_MW         27000u  // 27W Fixed PDO ceiling (9V/3A or 12V/2.25A)
#define FC_PD_WARM_CAP_MW               27000u  // Tier 1 thermal derating
#define FC_PD_HOT_CAP_MW                18000u  // Tier 2 thermal derating
#define FC_PD_CRIT_CAP_MW               10000u  // Tier 3 safe fallback (5V/2A, pump OFF)

// Thermal derating thresholds (aligned with PipaThermal & BQ25970 die limits):
#define FC_PD_THM_WARM_SOC_MC           38000
#define FC_PD_THM_HOT_SOC_MC            43000
#define FC_PD_THM_CRIT_SOC_MC           47000
#define FC_PD_THM_WARM_DIE_DC           650
#define FC_PD_THM_HOT_DIE_DC            750
#define FC_PD_THM_CRIT_DIE_DC           900

enum fc_pd_state {
    FC_PD_STATE_DISCONNECTED = 0,
    FC_PD_STATE_FIXED_5V     = 1,
    FC_PD_STATE_FIXED_HV     = 2,   // 9V or 12V Fixed PDO (> 10W)
    FC_PD_STATE_PPS_ACTIVE   = 3,   // 3.3-11.0V APDO (2:1 charge-pump eligible)
    FC_PD_STATE_THM_FALLBACK = 4,   // Derated to safe 5V/2A or bypass
    FC_PD_STATE_FAULT        = 5,
};

struct fc_pd_caps {
    uint32_t cap_mask;         // FC_PD_CAP_* bits
    uint32_t fixed_max_ma_5v;
    uint32_t fixed_max_ma_9v;
    uint32_t fixed_max_ma_12v;
    uint32_t pps_min_mv;
    uint32_t pps_max_mv;
    uint32_t pps_max_ma;
    uint8_t  pps_obj_pos;      // 1-based PDO position for RDO encoding
};

struct fc_pd_contract {
    enum fc_pd_state state;
    uint8_t  is_pps;
    uint8_t  thermal_tier;     // 0=cool, 1=warm, 2=hot, 3=critical
    uint8_t  allow_pump;
    uint32_t target_mv;
    uint32_t target_ma;
    uint32_t power_cap_mw;
    uint32_t neg_power_mw;
    uint32_t icl_ma;
};

static inline uint8_t fc_thermal_derating_tier(int soc_temp_mc, int tdie_deci_c) {
    if (soc_temp_mc >= FC_PD_THM_CRIT_SOC_MC || tdie_deci_c >= FC_PD_THM_CRIT_DIE_DC) return 3u;
    if (soc_temp_mc >= FC_PD_THM_HOT_SOC_MC  || tdie_deci_c >= FC_PD_THM_HOT_DIE_DC)  return 2u;
    if (soc_temp_mc >= FC_PD_THM_WARM_SOC_MC || tdie_deci_c >= FC_PD_THM_WARM_DIE_DC) return 1u;
    return 0u;
}

static inline uint32_t fc_pd_tier_cap_mw(uint8_t tier, int is_pps) {
    if (tier >= 3u) return FC_PD_CRIT_CAP_MW;
    if (tier == 2u) return FC_PD_HOT_CAP_MW;
    if (tier == 1u) return FC_PD_WARM_CAP_MW;
    return is_pps ? FC_PD_MAX_POWER_MW : FC_PD_SAFE_FIXED_CAP_MW;
}

// Decode a single 32-bit USB-PD Source Capabilities PDO/APDO (USB PD R3.1 Section 6.4.1.2).
// Returns 1 if recognized and merged into `caps`, 0 if ignored.
static inline int fc_pd_decode_pdo(uint32_t raw_pdo, uint8_t obj_pos, struct fc_pd_caps *caps) {
    if (!caps) return 0;
    uint32_t type = (raw_pdo >> 30) & 0x3u;
    if (type == 0u) {
        // Fixed Supply PDO: bits [19:10] voltage (50 mV/LSB), bits [9:0] max current (10 mA/LSB)
        uint32_t mv = ((raw_pdo >> 10) & 0x3FFu) * 50u;
        uint32_t ma = (raw_pdo & 0x3FFu) * 10u;
        if (mv == FC_PD_FIXED_5V_MV) {
            caps->cap_mask |= FC_PD_CAP_FIXED_5V;
            if (ma > caps->fixed_max_ma_5v) caps->fixed_max_ma_5v = ma;
            return 1;
        }
        if (mv == FC_PD_FIXED_9V_MV) {
            caps->cap_mask |= FC_PD_CAP_FIXED_9V;
            if (ma > caps->fixed_max_ma_9v) caps->fixed_max_ma_9v = ma;
            return 1;
        }
        if (mv == FC_PD_FIXED_12V_MV) {
            caps->cap_mask |= FC_PD_CAP_FIXED_12V;
            if (ma > caps->fixed_max_ma_12v) caps->fixed_max_ma_12v = ma;
            return 1;
        }
        return 0;
    }
    if (type == 3u) {
        // APDO: subtype [29:28] == 0 means SPR Programmable Power Supply (PPS)
        uint32_t subtype = (raw_pdo >> 28) & 0x3u;
        if (subtype != 0u) return 0;
        uint32_t min_mv = ((raw_pdo >> 8) & 0xFFu) * 100u;
        uint32_t max_mv = ((raw_pdo >> 17) & 0xFFu) * 100u;
        uint32_t max_ma = (raw_pdo & 0x7Fu) * 50u;
        if (max_mv < FC_PD_PPS_MIN_MV || max_ma == 0u) return 0;
        if (min_mv < FC_PD_PPS_MIN_MV) min_mv = FC_PD_PPS_MIN_MV;
        if (max_mv > FC_PD_PPS_MAX_MV) max_mv = FC_PD_PPS_MAX_MV;
        if (max_ma > FC_PD_PPS_MAX_MA) max_ma = FC_PD_PPS_MAX_MA;
        if (!(caps->cap_mask & FC_PD_CAP_PPS_APDO) || (max_mv * max_ma > caps->pps_max_mv * caps->pps_max_ma)) {
            caps->cap_mask |= FC_PD_CAP_PPS_APDO;
            caps->pps_min_mv = min_mv;
            caps->pps_max_mv = max_mv;
            caps->pps_max_ma = max_ma;
            caps->pps_obj_pos = obj_pos;
        }
        return 1;
    }
    return 0;
}

// Encode a 32-bit USB-PD Programmable RDO (USB PD R3.1 Section 6.4.2.3).
static inline uint32_t fc_pd_build_pps_rdo(uint8_t obj_pos, uint32_t req_mv, uint32_t req_ma) {
    if (req_mv < FC_PD_PPS_MIN_MV) req_mv = FC_PD_PPS_MIN_MV;
    if (req_mv > FC_PD_PPS_MAX_MV) req_mv = FC_PD_PPS_MAX_MV;
    if (req_ma > FC_PD_PPS_MAX_MA) req_ma = FC_PD_PPS_MAX_MA;
    uint32_t v_units = req_mv / FC_PD_PPS_STEP_MV;  // 20 mV units, 11 bits [19:9]
    uint32_t i_units = req_ma / FC_PD_PPS_STEP_MA;  // 50 mA units, 7 bits [6:0]
    return (((uint32_t)obj_pos & 0x7u) << 28) |
           ((v_units & 0x7FFu) << 9) |
           (i_units & 0x7Fu);
}

// Negotiate optimal safe USB-PD / PPS contract with thermal derating.
// Scales safely above 10W (18W/27W/33W) when a PD/PPS adapter is attached and thermal/fault gates pass.
static inline int fc_pd_negotiate(const struct fc_pd_caps *caps,
                                  int vbat_mv,
                                  int soc_temp_mc,
                                  int tdie_deci_c,
                                  int input_suspend_mode,
                                  int fault_active,
                                  struct fc_pd_contract *out) {
    if (!out) return -1;
    __builtin_memset(out, 0, sizeof *out);
    if (!caps || caps->cap_mask == 0u) {
        out->state = FC_PD_STATE_DISCONNECTED;
        return 0;
    }
    if (fault_active || input_suspend_mode == FC_SUSPEND_USB) {
        out->state = FC_PD_STATE_FAULT;
        out->target_mv = FC_PD_FIXED_5V_MV;
        out->target_ma = 0u;
        out->icl_ma = 0u;
        return 0;
    }

    uint8_t tier = fc_thermal_derating_tier(soc_temp_mc, tdie_deci_c);
    out->thermal_tier = tier;

    if (input_suspend_mode == FC_SUSPEND_BYPASS || tier >= 3u) {
        out->state = FC_PD_STATE_THM_FALLBACK;
        out->target_mv = FC_PD_FIXED_5V_MV;
        uint32_t ma = (input_suspend_mode == FC_SUSPEND_BYPASS) ? 500u : 2000u;
        if (caps->fixed_max_ma_5v > 0u && ma > caps->fixed_max_ma_5v) ma = caps->fixed_max_ma_5v;
        out->target_ma = ma;
        out->power_cap_mw = FC_PD_CRIT_CAP_MW;
        out->neg_power_mw = (out->target_mv * out->target_ma) / 1000u;
        out->icl_ma = ma;
        out->allow_pump = 0u;
        return 0;
    }

    // Prefer PPS APDO for 2:1 switched-capacitor charge pump when battery is within pump window.
    int vbat_ok_for_pump = (vbat_mv >= FC_SAFE_VBAT_MIN_MV && vbat_mv <= FC_SAFE_VBAT_MAX_MV);
    if ((caps->cap_mask & FC_PD_CAP_PPS_APDO) && vbat_ok_for_pump &&
        caps->pps_max_mv >= (uint32_t)(2 * vbat_mv + FC_SAFE_VBUS_HEADROOM_MV)) {
        uint32_t cap_mw = fc_pd_tier_cap_mw(tier, 1);
        uint32_t target_mv = (uint32_t)(2 * vbat_mv + FC_SAFE_VBUS_HEADROOM_MV);
        if (target_mv < caps->pps_min_mv) target_mv = caps->pps_min_mv;
        if (target_mv > caps->pps_max_mv) target_mv = caps->pps_max_mv;
        if (target_mv > FC_PD_PPS_MAX_MV) target_mv = FC_PD_PPS_MAX_MV;
        // Snap down to 20 mV PPS step
        target_mv = (target_mv / FC_PD_PPS_STEP_MV) * FC_PD_PPS_STEP_MV;

        uint32_t max_ma_from_cap = (target_mv > 0u) ? ((cap_mw * 1000u) / target_mv) : 0u;
        uint32_t target_ma = caps->pps_max_ma;
        if (target_ma > FC_PD_PPS_MAX_MA) target_ma = FC_PD_PPS_MAX_MA;
        if (target_ma > max_ma_from_cap) target_ma = max_ma_from_cap;
        // Snap down to 50 mA PPS step
        target_ma = (target_ma / FC_PD_PPS_STEP_MA) * FC_PD_PPS_STEP_MA;

        out->state = FC_PD_STATE_PPS_ACTIVE;
        out->is_pps = 1u;
        out->target_mv = target_mv;
        out->target_ma = target_ma;
        out->power_cap_mw = cap_mw;
        out->neg_power_mw = (target_mv * target_ma) / 1000u;
        out->icl_ma = (target_ma <= FC_SMB_ICL_MAX_MA) ? target_ma : FC_SMB_ICL_MAX_MA;
        out->allow_pump = (target_ma >= FC_PUMP_MIN_ADVERTISED_MA) ? 1u : 0u;
        return 0;
    }

    // Fallback to highest safe Fixed PDO (12V > 9V > 5V) capped by thermal tier.
    uint32_t cap_mw = fc_pd_tier_cap_mw(tier, 0);
    if ((caps->cap_mask & FC_PD_CAP_FIXED_12V) && caps->fixed_max_ma_12v > 0u) {
        uint32_t ma = caps->fixed_max_ma_12v;
        uint32_t max_ma = (cap_mw * 1000u) / FC_PD_FIXED_12V_MV;
        if (ma > max_ma) ma = max_ma;
        out->state = FC_PD_STATE_FIXED_HV;
        out->target_mv = FC_PD_FIXED_12V_MV;
        out->target_ma = ma;
    } else if ((caps->cap_mask & FC_PD_CAP_FIXED_9V) && caps->fixed_max_ma_9v > 0u) {
        uint32_t ma = caps->fixed_max_ma_9v;
        uint32_t max_ma = (cap_mw * 1000u) / FC_PD_FIXED_9V_MV;
        if (ma > max_ma) ma = max_ma;
        out->state = FC_PD_STATE_FIXED_HV;
        out->target_mv = FC_PD_FIXED_9V_MV;
        out->target_ma = ma;
    } else {
        uint32_t ma = caps->fixed_max_ma_5v ? caps->fixed_max_ma_5v : 2000u;
        uint32_t max_ma = (cap_mw * 1000u) / FC_PD_FIXED_5V_MV;
        if (ma > max_ma) ma = max_ma;
        out->state = FC_PD_STATE_FIXED_5V;
        out->target_mv = FC_PD_FIXED_5V_MV;
        out->target_ma = ma;
    }
    out->is_pps = 0u;
    out->power_cap_mw = cap_mw;
    out->neg_power_mw = (out->target_mv * out->target_ma) / 1000u;
    out->icl_ma = (out->target_ma <= FC_SMB_ICL_MAX_MA) ? out->target_ma : FC_SMB_ICL_MAX_MA;
    out->allow_pump = 0u;
    return 0;
}

#endif  // PIPA_FASTCHARGE_BOARD_H
