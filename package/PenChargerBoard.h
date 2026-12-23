// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") Xiaomi Smart Pen Wireless Charger (nuvolta,rx1665 on i2c8 @ 0x41) AND
// Novatek NT36532 WGP Stylus report decoder/HID formatter; host-tested by PenChargerTests.c.
//
// Hardware:
//   1) NuVolta NU1665 / RX1665 wireless reverse-TX pen charger on QUPv3 wrapper 1 SE0 (i2c8, 400 kHz, 7-bit addr 0x41,
//      16-bit big-endian register addressing), paired with magnetic dock Hall sensors (GPIO 136 hall3, GPIO 138 hall4),
//      reverse boost GPIO 22, TX-on/OVP GPIO 47, WPC power-good GPIO 145, and RX IRQ GPIO 113.
//   2) Novatek NT36532 in-cell WGP active stylus reports embedded at offset 65 (14 bytes, 2's-complement checksum at +13)
//      of the 108-byte SPI point-report packet read by TouchProbe.cpp (NvtProtocol.h:128-140, nt36532/nt36xxx.c:1686-2125).
//
// Sources:
//   - ref_linux/sm8250.dtsi (L1791-1824 qupv3_id_1 & i2c8@a80000 SPI 353, L5353-5358 qup_i2c8_default)
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (L833-850 i2c8 nuvolta_1665@41, L941-964 spi4 novatek pen-support/wgp-stylus, L1435-1618 hall/idt pinctrl)
//   - uefi-pipa/Resources/DTBs/pipa.dts (L33538-33550 novatek stylus-resol-double, L33773-33786 nuvolta_1665@41)
//   - ref_linux/gcc-sm8250.c (L519-526 wrap1_s0_clk_src 0x18010, L2263-2279 wrap1_s0_clk 0x1800c BIT(22), wrap1 m/s_ahb & core)
//   - Linux v6.12 drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 22/113 NORTH, 24/25/47 SOUTH, 136/138/145 WEST)
//   - linux-android-xiaomi-pipa drivers/power/supply/nuvolta/{nu1665.h,nu1665.c} (16-bit regmap, TRX_MODE_EN 0x0063, FW check 0x0028, SRAM 0x1200)
//   - linux-android-xiaomi-pipa drivers/input/touchscreen/nt36532/nt36xxx.c (L1686-1713, L2050-2125 PEN_DATA_LEN 14)
#ifndef PIPA_PEN_CHARGER_BOARD_H
#define PIPA_PEN_CHARGER_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================================================================
// 1. QUPv3 Wrapper 1 & i2c8 (QUP1 SE0) Hardware Base Addresses (sm8250.dtsi:1791-1824)
// ============================================================================================================================
#define PEN_QUP_WRAPPER_BASE        0x00ac0000ULL   // qupv3_id_1: geniqup@ac0000 size 0x6000
#define PEN_QUP_WRAPPER_SIZE        0x00006000ULL
#define PEN_QUP_SMMU_SID            0x0043u         // iommus = <&apps_smmu 0x43 0x0>
#define PEN_SE_BASE                 0x00a80000ULL   // i2c8: i2c@a80000 size 0x4000
#define PEN_SE_SIZE                 0x00004000ULL
#define PEN_SE_GIC_SPI              353u            // interrupts = <GIC_SPI 353 IRQ_TYPE_LEVEL_HIGH>
#define PEN_SE_INTID                (PEN_SE_GIC_SPI + 32u)
#define PEN_I2C_ADDR                0x41u           // nuvolta_1665@41
#define PEN_I2C_FREQ_HZ             400000u         // pipamainline.dts:834 clock-frequency = <400000>

// ============================================================================================================================
// 2. GCC Clocks for QUPv3 Wrapper 1 SE0 (ref_linux/gcc-sm8250.c)
// ============================================================================================================================
#define PEN_GCC_BASE                0x00100000ULL
#define PEN_GCC_SIZE                0x001f0000ULL
#define PEN_GCC_VOTE_ENABLE         0x52008u
#define PEN_VOTE_WRAP1_CORE_2X      (1u << 18)      // gcc_qupv3_wrap1_core_2x_clk, halt 0x23140
#define PEN_VOTE_WRAP1_CORE         (1u << 19)      // gcc_qupv3_wrap1_core_clk, halt 0x23138
#define PEN_VOTE_WRAP1_M_AHB        (1u << 20)      // gcc_qupv3_wrap_1_m_ahb_clk, halt 0x18004
#define PEN_VOTE_WRAP1_S_AHB        (1u << 21)      // gcc_qupv3_wrap_1_s_ahb_clk, halt 0x18008
#define PEN_VOTE_WRAP1_S0           (1u << 22)      // gcc_qupv3_wrap1_s0_clk, halt 0x1800c (gcc-sm8250.c:2263-2268)
#define PEN_VOTE_ALL                (PEN_VOTE_WRAP1_CORE_2X | PEN_VOTE_WRAP1_CORE | \
                                     PEN_VOTE_WRAP1_M_AHB | PEN_VOTE_WRAP1_S_AHB | PEN_VOTE_WRAP1_S0)
#define PEN_HALT_M_AHB              0x18004u
#define PEN_HALT_S_AHB              0x18008u
#define PEN_HALT_S0                 0x1800cu        // gcc-sm8250.c:2264
#define PEN_HALT_CORE               0x23138u
#define PEN_HALT_CORE_2X            0x23140u
#define PEN_S0_RCG                  0x18010u        // gcc-sm8250.c:520 gcc_qupv3_wrap1_s0_clk_src cmd_rcgr
#define PEN_CBCR_CLK_OFF            (1u << 31)

// ============================================================================================================================
// 3. TLMM GPIOs & Pinmux (pinctrl-sm8250.c, sm8250.dtsi:5353-5358, pipamainline.dts:840-848, 1435-1618)
// ============================================================================================================================
#define PEN_TLMM_BASE               0x0f000000ULL
#define PEN_TILE_WEST               0x00100000u     // 0x0f100000
#define PEN_TILE_SOUTH              0x00500000u     // 0x0f500000
#define PEN_TILE_NORTH              0x00900000u     // 0x0f900000
#define PEN_GPIO_STRIDE             0x1000u

#define PEN_GPIO_I2C_SDA            24u             // SOUTH, func 1 (qup8), 2 mA, bias-disable
#define PEN_GPIO_I2C_SCL            25u             // SOUTH, func 1 (qup8), 2 mA, bias-disable
#define PEN_GPIO_RX_IRQ             113u            // NORTH, rx_irq_gpio (0x71), 2 mA, pull-up, input
#define PEN_GPIO_HALL3              136u            // WEST,  hall,int3 (0x88), 2 mA, pull-up, input (LOW = pen attached)
#define PEN_GPIO_HALL4              138u            // WEST,  hall,int4 (0x8a), 2 mA, pull-up, input (LOW = pen attached)
#define PEN_GPIO_REV_CHG_OVP        47u             // SOUTH, reverse_chg_ovp_gpio / txon_enable (0x2f), 16 mA, pull-down, out
#define PEN_GPIO_REV_BOOST          22u             // NORTH, reverse_boost_gpio (0x16), 16 mA, pull-down, out
#define PEN_GPIO_WPC_DET            145u            // WEST,  idt,wpc-det / power_good (0x91), 2 mA, pull-down, input

#define PEN_FUNC_GPIO               0u
#define PEN_FUNC_QUP8               1u              // pinctrl-sm8250.c PINGROUP(24..25, SOUTH, qup8, ...)
#define PEN_PULL_NONE               0u
#define PEN_PULL_DOWN               1u
#define PEN_PULL_UP                 3u
#define PEN_DRIVE_2MA               0u
#define PEN_DRIVE_16MA              7u              // pipamainline.dts:1537,1599 drive-strength = <16>
#define PEN_TLMM_OE                 (1u << 9)
#define PEN_TLMM_IO_IN              (1u << 0)
#define PEN_TLMM_IO_OUT             (1u << 1)

static inline uint32_t pen_tlmm_tile(unsigned gpio) {
    if (gpio == PEN_GPIO_HALL3 || gpio == PEN_GPIO_HALL4 || gpio == PEN_GPIO_WPC_DET) return PEN_TILE_WEST;
    if (gpio == PEN_GPIO_I2C_SDA || gpio == PEN_GPIO_I2C_SCL || gpio == PEN_GPIO_REV_CHG_OVP) return PEN_TILE_SOUTH;
    return PEN_TILE_NORTH; // 22, 113
}

static inline uint32_t pen_tlmm_ctl_off(unsigned gpio) {
    return pen_tlmm_tile(gpio) + (uint32_t)gpio * PEN_GPIO_STRIDE;
}

static inline uint32_t pen_tlmm_io_off(unsigned gpio) {
    return pen_tlmm_ctl_off(gpio) + 4u;
}

static inline uint64_t pen_tlmm_ctl_phys(unsigned gpio) {
    return PEN_TLMM_BASE + pen_tlmm_ctl_off(gpio);
}

static inline uint32_t pen_pin_cfg(unsigned pull, unsigned func, unsigned drive_code, int output_enable) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | (output_enable ? PEN_TLMM_OE : 0u);
}

// TLMM summary interrupt (shared GIC SPI 208 -> INTID 240, falling-edge non-threaded per Linux patch 0102).
#define PEN_TLMM_SUMMARY_INTID      240u
#define PEN_GPIO_INTR_CFG_OFF       0x08u
#define PEN_GPIO_INTR_STATUS_OFF    0x0cu
#define PEN_TLMM_INTR_ENABLE        (1u << 0)
#define PEN_TLMM_INTR_POL_HIGH      (1u << 1)
#define PEN_TLMM_INTR_DET_FALLING   (2u << 2)
#define PEN_TLMM_INTR_RAW_EN        (1u << 4)
#define PEN_TLMM_INTR_TARGET_APSS   (3u << 5)

static inline uint32_t pen_tlmm_intr_cfg_falling(void) {
    return PEN_TLMM_INTR_ENABLE | PEN_TLMM_INTR_POL_HIGH | PEN_TLMM_INTR_DET_FALLING |
           PEN_TLMM_INTR_RAW_EN | PEN_TLMM_INTR_TARGET_APSS;
}

// ============================================================================================================================
// 4. GENI I2C Registers & 19.2 MHz TCXO 400 kHz Timing (i2c-qcom-geni.c)
// ============================================================================================================================
#define PEN_GENI_FORCE_DEFAULT      0x020u
#define PEN_GENI_OUTPUT_CTRL        0x024u
#define PEN_GENI_SER_M_CLK_CFG      0x048u
#define PEN_GENI_FW_REVISION_RO     0x068u
#define PEN_GENI_CLK_SEL            0x07cu
#define PEN_GENI_BYTE_GRAN          0x254u
#define PEN_GENI_DMA_MODE_EN        0x258u
#define PEN_GENI_TX_PACKING_CFG0    0x260u
#define PEN_GENI_TX_PACKING_CFG1    0x264u
#define PEN_I2C_TX_TRANS_LEN        0x26cu
#define PEN_I2C_RX_TRANS_LEN        0x270u
#define PEN_I2C_SCL_COUNTERS        0x278u
#define PEN_GENI_RX_PACKING_CFG0    0x284u
#define PEN_GENI_RX_PACKING_CFG1    0x288u
#define PEN_GENI_M_CMD0             0x600u
#define PEN_GENI_M_CMD_CTRL         0x604u
#define PEN_GENI_M_IRQ_STATUS       0x610u
#define PEN_GENI_M_IRQ_CLEAR        0x618u
#define PEN_GENI_TX_FIFO0           0x700u
#define PEN_GENI_RX_FIFO0           0x780u
#define PEN_GENI_TX_FIFO_STATUS     0x800u
#define PEN_GENI_RX_FIFO_STATUS     0x804u

#define PEN_GENI_SER_CLK_EN         (1u << 0)
#define PEN_GENI_M_CMD_DONE         (1u << 0)
#define PEN_GENI_M_CMD_ABORT        (1u << 1)
#define PEN_GENI_M_CMD_CANCEL       (1u << 2)
#define PEN_GENI_M_I2C_ERR_MASK     ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13))
#define PEN_I2C_CMD_WRITE           1u
#define PEN_I2C_CMD_READ            2u
#define PEN_I2C_PARAM_STOP_STR      (1u << 2)
#define PEN_I2C_400K_CLK_DIV        2u
#define PEN_I2C_400K_SCL_COUNTERS   ((5u << 20) | (11u << 10) | 22u)
// GENI FIFO 4x8-bit MSB-first packing (geni_se_config_packing(se, 8, 4, true), GeniSpi.c):
#define PEN_GENI_PACKING_CFG0       0x0007f8feu
#define PEN_GENI_PACKING_CFG1       0x000ffefeu

static inline uint32_t pen_geni_i2c_m_cmd(uint32_t opcode, uint8_t addr7, int stretch) {
    return (opcode << 27) | (((uint32_t)addr7 & 0x7fu) << 9) | (stretch ? PEN_I2C_PARAM_STOP_STR : 0u);
}

// ============================================================================================================================
// 5. NuVolta RX1665 / NU1665 16-bit Register Map & Telemetry Decoders (nu1665.h & nu1665.c)
// ============================================================================================================================
#define RX1665_REG_SRAM_PREP        0x0000u         // nu1665.c:1306 write 0x88 before SRAM latch
#define RX1665_REG_RX_REV_CMD       0x0020u         // nu1665.h:15
#define RX1665_REG_RX_REV_DATA1     0x0021u         // nu1665.h:16
#define RX1665_REG_FW_STATUS_BASE   0x0028u         // nu1665.h:17 / nu1665.c:4059 (7-byte FW check/ID block)
#define RX1665_REG_RX_RTX_MODE      0x002fu         // nu1665.h:19
#define RX1665_REG_TX_INFO_LATCH    0x0060u         // nu1665.c:1310 write 0x01 + wait 20 ms -> read 0x1200
#define RX1665_REG_TRX_MODE_EN      0x0063u         // nu1665.h:18: 0x00=off, 0x01=RTX on, 0x02=FW status
#define RX1665_REG_SRAM_DATA_INFO   0x1200u         // nu1665.h:20 / nu1665.c:1316 (256-byte telemetry SRAM)
#define RX1665_REG_POWER_MODE       0x1203u         // nu1665.h:21
#define RX1665_REG_FASTCHG_RESULT   0x1209u         // nu1665.h:22
#define RX1665_REG_TX_MANU_ID_L     0x1224u         // nu1665.h:23
#define RX1665_REG_TX_MANU_ID_H     0x1225u         // nu1665.h:24

#define RX1665_TRX_DISABLE          0x00u
#define RX1665_TRX_ENABLE           0x01u
#define RX1665_TRX_FW_QUERY         0x02u
#define RX1665_SRAM_PREP_MAGIC      0x88u
#define RX1665_FW_OK_MARKER         0x66u           // nu1665.c:4070-4080 boot/rx/tx check == 0x66
#define RX1665_FW_BAD_ID            0xfeu

// Reverse TX interrupt status bits (nu1665.h:59-67)
#define RX1665_RTX_INT_EPT          (1u << 0)
#define RX1665_RTX_INT_START_DPING  (1u << 1)
#define RX1665_RTX_INT_GET_SS       (1u << 2)
#define RX1665_RTX_INT_GET_ID       (1u << 3)
#define RX1665_RTX_INT_GET_CFG      (1u << 4)
#define RX1665_RTX_INT_GET_PPP      (1u << 5)
#define RX1665_RTX_INT_GET_DPING    (1u << 6)
#define RX1665_RTX_INT_INIT_TX      (1u << 7)
#define RX1665_RTX_INT_GET_BLE_ADDR (1u << 8)

// Reverse TX telemetry SRAM layout at 0x1200 (nu1665.c:415, 1330, 1343, 1367, 1383, 2323)
#define RX1665_SRAM_MIN_LEN         42u
#define RX1665_SRAM_OFF_SOC         9u
#define RX1665_SRAM_OFF_EPT         10u
#define RX1665_SRAM_OFF_TEMP_LO     14u
#define RX1665_SRAM_OFF_IOUT_LO     16u
#define RX1665_SRAM_OFF_VOUT_LO     18u
#define RX1665_SRAM_OFF_BLE_MAC     36u
#define RX1665_IOUT_MIN_MA          50u             // nu1665.c:1348 misaligned if < 50 mA or > 500 mA
#define RX1665_IOUT_MAX_MA          500u
#define RX1665_MISALIGN_MAX_CNT     5u              // nu1665.c:1351
#define RX1665_FULL_SOC_MAX_CNT     6u              // nu1665.c:1375 SOC_100_RETRY

struct rx1665_fw_info {
    uint8_t boot_ok, rx_ok, tx_ok;
    uint8_t boot_id, rx_id, tx_id;
};

static inline void rx1665_decode_fw_status(const uint8_t buf[7], struct rx1665_fw_info *out) {
    __builtin_memset(out, 0, sizeof *out);
    if (!buf) return;
    out->boot_ok = (buf[0] == RX1665_FW_OK_MARKER) ? 1u : 0u;
    out->rx_ok   = (buf[1] == RX1665_FW_OK_MARKER) ? 1u : 0u;
    out->tx_ok   = (buf[2] == RX1665_FW_OK_MARKER) ? 1u : 0u;
    out->boot_id = out->boot_ok ? buf[4] : RX1665_FW_BAD_ID;
    out->rx_id   = out->rx_ok   ? buf[5] : RX1665_FW_BAD_ID;
    out->tx_id   = out->tx_ok   ? buf[6] : RX1665_FW_BAD_ID;
}

struct rx1665_tx_telemetry {
    uint8_t raw_soc;            // 0..100 or 0xff unknown
    uint8_t ui_soc;             // 1..100 (raw + 1 clamped to 100) or 0xff unknown
    uint8_t ept_code;
    uint16_t temp_raw;
    uint16_t iout_ma;
    uint16_t vout_mv;
    uint8_t pen_mac[6];
    int iout_aligned;           // 1 iff 50 <= iout_ma <= 500
};

static inline int rx1665_decode_sram(const uint8_t *sram, size_t len, struct rx1665_tx_telemetry *out) {
    if (!sram || !out || len < RX1665_SRAM_MIN_LEN) return -22;
    __builtin_memset(out, 0, sizeof *out);
    out->raw_soc  = sram[RX1665_SRAM_OFF_SOC];
    out->ept_code = sram[RX1665_SRAM_OFF_EPT];
    out->temp_raw = (uint16_t)((uint16_t)sram[RX1665_SRAM_OFF_TEMP_LO] | ((uint16_t)sram[RX1665_SRAM_OFF_TEMP_LO + 1u] << 8));
    out->iout_ma  = (uint16_t)((uint16_t)sram[RX1665_SRAM_OFF_IOUT_LO] | ((uint16_t)sram[RX1665_SRAM_OFF_IOUT_LO + 1u] << 8));
    out->vout_mv  = (uint16_t)((uint16_t)sram[RX1665_SRAM_OFF_VOUT_LO] | ((uint16_t)sram[RX1665_SRAM_OFF_VOUT_LO + 1u] << 8));
    for (unsigned i = 0; i < 6u; ++i) out->pen_mac[i] = sram[RX1665_SRAM_OFF_BLE_MAC + i];

    if (out->raw_soc <= 100u) {
        uint8_t ui = (uint8_t)(out->raw_soc + 1u);
        out->ui_soc = (ui > 100u) ? 100u : ui;
    } else {
        out->ui_soc = 0xffu;
    }
    out->iout_aligned = (out->iout_ma >= RX1665_IOUT_MIN_MA && out->iout_ma <= RX1665_IOUT_MAX_MA) ? 1 : 0;
    return 0;
}

// Hall3 (GPIO 136) and Hall4 (GPIO 138) are active-LOW when the Xiaomi Smart Pen is magnetically docked (nu1665.c:3385-3432).
static inline int rx1665_pen_attached(int hall3_gpio_level, int hall4_gpio_level) {
    return (hall3_gpio_level == 0 || hall4_gpio_level == 0) ? 1 : 0;
}

// When no pen is magnetically docked (hall3==1 && hall4==1), the NuVolta RX1665 may be unpowered or
// asleep on i2c8; an I2C NACK (-5) in that state is expected standby rather than a fatal bring-up error.
static inline int pen_nack_is_expected_standby(int hall3, int hall4, int err) {
    return (!rx1665_pen_attached(hall3, hall4) && err == -5) ? 1 : 0;
}

// Pure reverse-charge supervisor state machine (handles attach, detach, full-SOC latch, and misalignment latch cleanly).
struct rx1665_chg_fsm {
    int chg_active;
    unsigned full_soc_cnt;
    unsigned misalign_cnt;
    uint8_t ui_soc;
};

// Advance supervisor on attach/detach (before polling telemetry). Returns +1 to enable HW, -1 to disable HW, 0 for no change.
static inline int rx1665_chg_fsm_dock_step(struct rx1665_chg_fsm *s, int attached) {
    if (!attached) {
        int was_active = s->chg_active;
        s->chg_active = 0;
        s->full_soc_cnt = 0u;
        s->misalign_cnt = 0u;
        s->ui_soc = 0xffu;
        return was_active ? -1 : 0;
    }
    if (!s->chg_active &&
        s->full_soc_cnt < RX1665_FULL_SOC_MAX_CNT &&
        s->misalign_cnt < RX1665_MISALIGN_MAX_CNT) {
        s->chg_active = 1;
        return 1;
    }
    return 0;
}

// Advance supervisor on a fresh SRAM telemetry sample while charging. Returns -1 if HW must be disabled, 0 otherwise.
static inline int rx1665_chg_fsm_telem_step(struct rx1665_chg_fsm *s, const struct rx1665_tx_telemetry *t) {
    if (!s->chg_active || !t) return 0;
    s->ui_soc = t->ui_soc;
    if (t->raw_soc == 100u) {
        if (++s->full_soc_cnt >= RX1665_FULL_SOC_MAX_CNT) {
            s->chg_active = 0;
            return -1;
        }
    } else {
        s->full_soc_cnt = 0u;
    }
    if (!t->iout_aligned) {
        if (++s->misalign_cnt >= RX1665_MISALIGN_MAX_CNT) {
            s->chg_active = 0;
            return -1;
        }
    } else {
        s->misalign_cnt = 0u;
    }
    return 0;
}

// ============================================================================================================================
// 6. Novatek NT36532 WGP Stylus Report Decoder & HID Stylus Formatter (nt36532/nt36xxx.c:1686-2125, NvtProtocol.h:128-140)
// ============================================================================================================================
// In NvtProtocol.c's 108-byte `data[0..107]` buffer (no leading SPI dummy byte), the 14-byte WGP pen packet sits at
// data[65..78] (equivalent to point_data[66..79] in Linux nt36xxx.c).
#define NVT_PEN_REPORT_OFFSET       65u
#define NVT_PEN_DATA_LEN            14u             // nt36xxx.c:1686 PEN_DATA_LEN
#define NVT_PEN_FORMAT_ACTIVE       0x01u           // nt36xxx.c:2077 coordinate/pressure/tilt/hover/buttons
#define NVT_PEN_FORMAT_ID           0xf0u           // nt36xxx.c:2103 pen ID packet
#define NVT_PEN_FORMAT_NONE         0xffu           // nt36xxx.c:2110 no pen present
#define NVT_PEN_MAX_X_DOUBLE        36000u          // 18000 * 2 (pipa.dts:33548 novatek,stylus-resol-double)
#define NVT_PEN_MAX_Y_DOUBLE        57600u          // 28800 * 2
#define NVT_PEN_MAX_PRESSURE        4095u           // 12-bit WGP pressure

struct nvt_stylus_report {
    uint8_t format_id;          // 0x01 active, 0xf0 id, 0xff none
    uint8_t in_range;           // 1 if distance > 0 || pressure > 0 (hover or contact)
    uint8_t tip_down;           // 1 if pressure > 0
    uint8_t btn1;               // primary barrel button (PageDown)
    uint8_t btn2;               // secondary barrel button (PageUp)
    uint8_t battery;            // pen battery byte
    uint16_t x;                 // big-endian raw X
    uint16_t y;                 // big-endian raw Y
    uint16_t pressure;          // big-endian 0..4095
    uint16_t distance;          // big-endian hover distance
    int8_t tilt_x;              // signed tilt X (-90..+90 deg)
    int8_t tilt_y;              // signed tilt Y (-90..+90 deg)
};

// Standard 11-byte HID Stylus Input Report (Report ID 5: Digitizer/Pen/Stylus).
struct nvt_hid_stylus_report {
    uint8_t report_id;          // 5
    uint8_t flags;              // bit 0 Tip Switch, bit 1 Barrel Switch, bit 2 Secondary Barrel, bit 5 In Range
    uint8_t x_lo, x_hi;         // 0..32767 normalized X
    uint8_t y_lo, y_hi;         // 0..32767 normalized Y
    uint8_t p_lo, p_hi;         // 0..4095 tip pressure
    int8_t tilt_x;              // -90..+90
    int8_t tilt_y;              // -90..+90
    uint8_t battery;            // 0..100
};

// Verify 14-byte NT36532 pen packet two's-complement checksum (nt36xxx.c:1688-1713). Returns 1 if valid.
static inline int nvt_pen_checksum_ok(const uint8_t pen[NVT_PEN_DATA_LEN]) {
    if (!pen) return 0;
    uint8_t sum = 0u;
    for (unsigned i = 0; i < NVT_PEN_DATA_LEN - 1u; ++i) sum = (uint8_t)(sum + pen[i]);
    uint8_t expected = (uint8_t)((uint8_t)(~sum) + 1u);
    return (expected == pen[NVT_PEN_DATA_LEN - 1u]) ? 1 : 0;
}

// Compute checksum byte for a 14-byte pen packet (useful for tests/synthesis).
static inline uint8_t nvt_pen_calc_checksum(const uint8_t pen[NVT_PEN_DATA_LEN - 1u]) {
    uint8_t sum = 0u;
    for (unsigned i = 0; i < NVT_PEN_DATA_LEN - 1u; ++i) sum = (uint8_t)(sum + pen[i]);
    return (uint8_t)((uint8_t)(~sum) + 1u);
}

// Decode the 14-byte pen slice from a 108-byte NvtProtocol point buffer (data[65..78]).
// Returns 0 on valid packet, -1 on checksum mismatch, -22 on invalid input/unknown format.
static inline int nvt_parse_stylus(const uint8_t *touch_data, size_t touch_len, struct nvt_stylus_report *out) {
    if (!touch_data || !out || touch_len < NVT_PEN_REPORT_OFFSET + NVT_PEN_DATA_LEN) return -22;
    __builtin_memset(out, 0, sizeof *out);
    const uint8_t *pen = touch_data + NVT_PEN_REPORT_OFFSET;
    if (!nvt_pen_checksum_ok(pen)) return -1;

    out->format_id = pen[0];
    if (pen[0] == NVT_PEN_FORMAT_NONE) return 0;
    if (pen[0] == NVT_PEN_FORMAT_ID) return 0;
    if (pen[0] != NVT_PEN_FORMAT_ACTIVE) return -22;

    out->x        = (uint16_t)(((uint16_t)pen[1] << 8) | pen[2]);
    out->y        = (uint16_t)(((uint16_t)pen[3] << 8) | pen[4]);
    out->pressure = (uint16_t)(((uint16_t)pen[5] << 8) | pen[6]);
    out->tilt_x   = (int8_t)pen[7];
    out->tilt_y   = (int8_t)pen[8];
    out->distance = (uint16_t)(((uint16_t)pen[9] << 8) | pen[10]);
    out->btn1     = pen[11] & 0x01u;
    out->btn2     = (pen[11] >> 1) & 0x01u;
    out->battery  = pen[12];
    out->tip_down = (out->pressure > 0u) ? 1u : 0u;
    out->in_range = (out->distance > 0u || out->pressure > 0u) ? 1u : 0u;
    return 0;
}

// Format a decoded NT36532 stylus report into a normalized 11-byte HID Stylus Input Report (0..32767 X/Y).
static inline void nvt_stylus_to_hid(const struct nvt_stylus_report *s, uint32_t max_x, uint32_t max_y,
                                     struct nvt_hid_stylus_report *out) {
    __builtin_memset(out, 0, sizeof *out);
    out->report_id = 5u;
    if (!s || s->format_id != NVT_PEN_FORMAT_ACTIVE || !s->in_range) return;
    if (!max_x) max_x = NVT_PEN_MAX_X_DOUBLE;
    if (!max_y) max_y = NVT_PEN_MAX_Y_DOUBLE;

    uint32_t cx = (s->x >= max_x) ? (max_x - 1u) : s->x;
    uint32_t cy = (s->y >= max_y) ? (max_y - 1u) : s->y;
    uint16_t nx = (uint16_t)(((uint64_t)cx * 32767ULL) / (max_x - 1u));
    uint16_t ny = (uint16_t)(((uint64_t)cy * 32767ULL) / (max_y - 1u));
    uint16_t p  = (s->pressure > NVT_PEN_MAX_PRESSURE) ? NVT_PEN_MAX_PRESSURE : s->pressure;

    out->flags = (uint8_t)((s->tip_down ? 0x01u : 0u) |
                           (s->btn1     ? 0x02u : 0u) |
                           (s->btn2     ? 0x04u : 0u) |
                           (s->in_range ? 0x20u : 0u));
    out->x_lo = (uint8_t)(nx & 0xffu);
    out->x_hi = (uint8_t)(nx >> 8);
    out->y_lo = (uint8_t)(ny & 0xffu);
    out->y_hi = (uint8_t)(ny >> 8);
    out->p_lo = (uint8_t)(p & 0xffu);
    out->p_hi = (uint8_t)(p >> 8);
    out->tilt_x = s->tilt_x;
    out->tilt_y = s->tilt_y;
    out->battery = s->battery;
}

// Stage definitions for `pipa-pen=<stage>` (1..4).
enum pen_stage {
    PEN_STAGE_OFF = 0,
    PEN_STAGE_SNAPSHOT = 1,         // Read-only GCC/TLMM/Hall3/Hall4/WPC snapshot
    PEN_STAGE_BUS_INIT = 2,         // GCC wrap1/s0 clocks + TLMM pinmux + GENI I2C init on i2c8@a80000
    PEN_STAGE_IDENTIFY = 3,         // Probe nuvolta,rx1665@41 FW status (0x0063 <- 0x02, read 7B at 0x0028)
    PEN_STAGE_ACTIVE = 4            // Active Hall3/Hall4 reverse-TX charging supervisor + PipaStylusHid IOHIDDevice
};

#ifdef __cplusplus
}
#endif
#endif // PIPA_PEN_CHARGER_BOARD_H
