// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") QCA6390 Bluetooth board facts and pure helpers for PipaBluetooth.cpp;
// host-tested by BluetoothTests.c.
//
// Hardware: Qualcomm QCA6390 Bluetooth 5.1 controller on QUPv3 wrapper 0 SE6 (uart6, 4-wire HS-UART with CTS/RTS),
// powered through the shared qca6390-pmu (BT_EN = TLMM GPIO 21 active-high; co-located WLAN_EN = GPIO 20).
// Firmware: QCA TLV rampatch (htbtfw10.tlv / htbtfw20.tlv) and NVM (htnv10.bin / htnv20.bin) selected by ROM version.
//
// Sources:
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (lines 42-44 aliases, 169-229 qca6390-pmu, 1289-1307 bt/wlan_en_state, 1622-1634 uart6)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts (lines 12012-12030 bt_qca6390: bt-reset-gpio=0x15/21, bt-sw-ctrl-gpio=0x7c/124)
//   - ref_linux/sm8250.dtsi (lines 1364-1374 qupv3_id_0, 1708-1723 uart6, 5762-5765 qup_uart6_default)
//   - ref_linux/gcc-sm8250.c (lines 487-494 s6_clk_src, 2067-2091 wrap0 core, 2201-2217 wrap0_s6_clk, 2505-2531 wrap0 m/s_ahb)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 16..21 and 124: all NORTH; 16..19 func 1 = qup6)
//   - Linux mainline include/linux/soc/qcom/geni-se.h & drivers/tty/serial/qcom_geni_serial.c (GENI UART registers & dividers)
//   - Linux mainline drivers/bluetooth/btqca.h, btqca.c, hci_qca.c (HCI H4, EDL opcodes, QCA6390 baudrate & TLV framing)
#ifndef PIPA_BLUETOOTH_BOARD_H
#define PIPA_BLUETOOTH_BOARD_H
#include <stddef.h>
#include <stdint.h>

// QUPv3 wrapper 0 and serial engine uart6 (QUP0 SE6): sm8250.dtsi lines 1364-1374, 1708-1723.
#define BT_QUP_WRAPPER_BASE     0x009c0000ULL
#define BT_QUP_WRAPPER_SIZE     0x6000ULL
#define BT_QUP_SMMU_SID         0x5a3u
#define BT_SE_BASE              0x00998000ULL
#define BT_SE_SIZE              0x4000ULL
#define BT_SE_GIC_SPI           607u
#define BT_SE_INTID             (BT_SE_GIC_SPI + 32u)

// GCC clocks: ref_linux/gcc-sm8250.c (GCC base 0x00100000, QUP vote reg 0x52008).
#define BT_GCC_BASE             0x00100000ULL
#define BT_GCC_VOTE_ENABLE      0x52008u
#define BT_VOTE_WRAP0_M_AHB     (1u << 6)   // gcc_qupv3_wrap_0_m_ahb_clk, halt 0x17004
#define BT_VOTE_WRAP0_S_AHB     (1u << 7)   // gcc_qupv3_wrap_0_s_ahb_clk, halt 0x17008
#define BT_VOTE_WRAP0_CORE      (1u << 8)   // gcc_qupv3_wrap0_core_clk, halt 0x23000
#define BT_VOTE_WRAP0_CORE_2X   (1u << 9)   // gcc_qupv3_wrap0_core_2x_clk, halt 0x23008
#define BT_VOTE_WRAP0_S6        (1u << 16)  // gcc_qupv3_wrap0_s6_clk, halt 0x1772c
#define BT_VOTE_ALL             (BT_VOTE_WRAP0_M_AHB | BT_VOTE_WRAP0_S_AHB | \
                                 BT_VOTE_WRAP0_CORE | BT_VOTE_WRAP0_CORE_2X | BT_VOTE_WRAP0_S6)
#define BT_HALT_M_AHB           0x17004u
#define BT_HALT_S_AHB           0x17008u
#define BT_HALT_S6              0x1772cu
#define BT_HALT_CORE            0x23000u
#define BT_HALT_CORE_2X         0x23008u
#define BT_S6_RCG               0x17730u    // gcc_qupv3_wrap0_s6_clk_src cmd_rcgr (mnd=16, hid=5, parent_map_0)
#define BT_GCC_GPLL0_ENABLE     0x52018u    // GPLL0 vote bit 0
#define BT_GCC_GPLL0_MODE       0x00000u    // Lucid PLL MODE, LOCK_DET bit 31
#define BT_RCG_CMD              0x00u       // bit 0 = UPDATE
#define BT_RCG_CFG              0x04u       // bits 4:0 hid, bits 10:8 src_sel, bits 13:12 mode (2 = dual-edge)
#define BT_RCG_M                0x08u
#define BT_RCG_N                0x0Cu
#define BT_RCG_D                0x10u
#define BT_RCG_DFSR_CMD         0x14u
#define BT_RCG_CMD_UPDATE       (1u << 0)
#define BT_SRC_TCXO             0u          // gcc_parent_map_0: bi_tcxo = 19.2 MHz
#define BT_SRC_GPLL0_MAIN       1u          // gcc_parent_map_0: gpll0 = 600 MHz
#define BT_SRC_GPLL0_EVEN       6u          // gcc_parent_map_0: gpll0_out_even = 300 MHz
#define BT_CBCR_CLK_OFF         (1u << 31)

// TLMM: all uart6 and QCA6390 BT control GPIOs reside in the NORTH tile (+0x900000 from 0x0f000000).
#define BT_TLMM_BASE            0x0f000000ULL
#define BT_TILE_NORTH           0x900000u
#define BT_GPIO_STRIDE          0x1000u
#define BT_GPIO_UART_CTS        16u         // qup_uart6_default: gpio16..19, func 1 = qup6
#define BT_GPIO_UART_RTS        17u
#define BT_GPIO_UART_TX         18u
#define BT_GPIO_UART_RX         19u
#define BT_GPIO_WLAN_EN         20u         // qca6390-pmu wlan-enable-gpios (active-high)
#define BT_GPIO_BT_EN           21u         // qca6390-pmu bt-enable-gpios (active-high, 16 mA, pull-up)
#define BT_GPIO_SW_CTRL         124u        // stock dtbo_16 qca,bt-sw-ctrl-gpio (0x7c, NORTH)
#define BT_FUNC_GPIO            0u
#define BT_FUNC_QUP6            1u
#define BT_DRIVE_2MA            0u
#define BT_DRIVE_16MA           7u          // drive-strength = <16> -> (16/2 - 1) = 7
#define BT_PULL_NONE            0u
#define BT_PULL_UP              3u

// GENI SE common and UART registers (geni-se.h, GeniSpi.h & qcom_geni_serial.c).
#define BT_GENI_FORCE_DEFAULT   0x020u
#define BT_GENI_OUTPUT_CTRL     0x024u
#define BT_GENI_CGC_CTRL        0x028u
#define BT_GENI_STATUS          0x040u
#define BT_GENI_SER_M_CLK_CFG   0x048u
#define BT_GENI_SER_S_CLK_CFG   0x04cu
#define BT_GENI_IF_DISABLE_RO   0x064u
#define BT_GENI_FW_REVISION_RO  0x068u
#define BT_GENI_CLK_SEL         0x07cu
#define BT_GENI_DFS_IF_CFG      0x080u
#define BT_UART_LOOPBACK_CFG    0x22cu
#define BT_UART_IO_MACRO_CTRL   0x240u
#define BT_GENI_BYTE_GRAN       0x254u
#define BT_GENI_DMA_MODE_EN     0x258u
#define BT_UART_TX_TRANS_CFG    0x25cu
#define BT_GENI_TX_PACKING_CFG0 0x260u
#define BT_GENI_TX_PACKING_CFG1 0x264u
#define BT_UART_TX_WORD_LEN     0x268u
#define BT_UART_TX_STOP_BIT_LEN 0x26cu
#define BT_UART_TX_TRANS_LEN    0x270u
#define BT_UART_RX_TRANS_CFG    0x280u
#define BT_GENI_RX_PACKING_CFG0 0x284u
#define BT_GENI_RX_PACKING_CFG1 0x288u
#define BT_UART_RX_WORD_LEN     0x28cu
#define BT_UART_RX_STALE_CNT    0x294u
#define BT_UART_TX_PARITY_CFG   0x2a4u
#define BT_UART_RX_PARITY_CFG   0x2a8u
#define BT_UART_MANUAL_RFR      0x2acu
#define BT_GENI_M_CMD0          0x600u
#define BT_GENI_M_CMD_CTRL      0x604u
#define BT_GENI_M_IRQ_STATUS    0x610u
#define BT_GENI_M_IRQ_EN        0x614u
#define BT_GENI_M_IRQ_CLEAR     0x618u
#define BT_GENI_S_CMD0          0x630u
#define BT_GENI_S_CMD_CTRL      0x634u
#define BT_GENI_S_IRQ_STATUS    0x640u
#define BT_GENI_S_IRQ_EN        0x644u
#define BT_GENI_S_IRQ_CLEAR     0x648u
#define BT_GENI_TX_FIFO0        0x700u
#define BT_GENI_RX_FIFO0        0x780u
#define BT_GENI_TX_FIFO_STATUS  0x800u
#define BT_GENI_RX_FIFO_STATUS  0x804u
#define BT_GENI_TX_WATERMARK    0x80cu
#define BT_GENI_RX_WATERMARK    0x810u
#define BT_GENI_RX_RFR_WM       0x814u
#define BT_GENI_GSI_EVENT_EN    0xe18u
#define BT_GENI_SE_IRQ_EN       0xe1cu
#define BT_GENI_HW_PARAM_0      0xe24u
#define BT_GENI_HW_PARAM_1      0xe28u
#define BT_GENI_DMA_GENERAL_CFG 0xe30u

#define BT_GENI_PROTO_UART      2u          // enum geni_se_protocol_type GENI_SE_UART
#define BT_GENI_FW_PROTO_SHIFT  8u
#define BT_GENI_FW_PROTO_MASK   0xFFu
#define BT_GENI_FORCE_DEF_BIT   (1u << 0)
#define BT_GENI_DEFAULT_IO_CTRL 0x7Fu
#define BT_GENI_DEFAULT_CGC_EN  0x7Fu
#define BT_GENI_DMA_CGC_DEFAULT 0x0Fu       // DMA_RX|DMA_TX|DMA_AHB_SLV|AHB_SEC_SLV
#define BT_GENI_FIFO_IF_DISABLE (1u << 0)
#define BT_GENI_M_CMD_ACTIVE    (1u << 0)
#define BT_GENI_S_CMD_ACTIVE    (1u << 12)
#define BT_GENI_SER_CLK_EN      (1u << 0)
#define BT_GENI_CLK_DIV_SHIFT   4u
#define BT_GENI_M_CMD_DONE      (1u << 0)
#define BT_GENI_M_CMD_OVERRUN   (1u << 1)
#define BT_GENI_M_ILLEGAL_CMD   (1u << 2)
#define BT_GENI_M_CMD_FAILURE   (1u << 3)
#define BT_GENI_M_CMD_CANCEL_DONE (1u << 4)
#define BT_GENI_M_CMD_ABORT_DONE  (1u << 5)
#define BT_GENI_M_CMD_ABORT     (1u << 1)
#define BT_GENI_M_CMD_CANCEL    (1u << 2)
#define BT_GENI_M_TX_WM_IRQ     (1u << 30)
#define BT_GENI_M_ERRORS        (BT_GENI_M_CMD_OVERRUN | BT_GENI_M_ILLEGAL_CMD | BT_GENI_M_CMD_FAILURE | \
                                 (1u << 24) | (1u << 25) | (1u << 28) | (1u << 29))
#define BT_GENI_M_IRQ_POLL_MASK (BT_GENI_M_CMD_DONE | BT_GENI_M_CMD_CANCEL_DONE | BT_GENI_M_CMD_ABORT_DONE | \
                                 BT_GENI_M_ERRORS)
#define BT_GENI_S_CMD_DONE      (1u << 0)
#define BT_GENI_S_CMD_ABORT     (1u << 1)
#define BT_GENI_S_CMD_CANCEL    (1u << 2)
#define BT_GENI_S_CMD_CANCEL_DONE (1u << 4)
#define BT_GENI_S_CMD_ABORT_DONE  (1u << 5)
#define BT_GENI_S_RX_WM_IRQ     (1u << 26)
#define BT_GENI_S_RX_LAST_IRQ   (1u << 27)
#define BT_GENI_S_RX_ERRORS     ((3u << 9) | (3u << 11) | (1u << 24) | (1u << 25))
#define BT_GENI_S_IRQ_POLL_MASK (BT_GENI_S_CMD_DONE | BT_GENI_S_CMD_CANCEL_DONE | BT_GENI_S_CMD_ABORT_DONE | \
                                 BT_GENI_S_RX_WM_IRQ | BT_GENI_S_RX_LAST_IRQ | BT_GENI_S_RX_ERRORS)
#define BT_GENI_RX_WC_MASK      0x01FFFFFFu
#define BT_GENI_RX_LAST_BIT     (1u << 31)
#define BT_GENI_RX_LAST_VALID_SHIFT 28u

// GENI packing vector field positions (geni-se.h / GeniSpi.h).
#define BT_GENI_PACK_START_SHIFT  5u
#define BT_GENI_PACK_DIR_SHIFT    4u
#define BT_GENI_PACK_LEN_SHIFT    1u
#define BT_GENI_PACK_STOP_BIT     (1u << 0)
#define BT_GENI_PACK_VEC_SHIFT    10u

// IOSerialFamily / IORS232SerialStreamSync state & event constants (verified against 26C5035r IOSerialBSDClient).
#define BT_PD_S_ACQUIRED          0x80000000u
#define BT_PD_S_ACTIVE            0x40000000u
#define BT_PD_S_TX_ENABLE         0x20000000u
#define BT_PD_S_TX_BUSY           0x10000000u
#define BT_PD_S_TXQ_EMPTY         0x08000000u
#define BT_PD_S_TXQ_LOW_WATER     0x04000000u
#define BT_PD_S_TXQ_HIGH_WATER    0x02000000u
#define BT_PD_S_TXQ_FULL          0x01000000u
#define BT_PD_S_TX_EVENT          0x00800000u
#define BT_PD_S_RX_ENABLE         0x00400000u
#define BT_PD_S_RX_BUSY           0x00200000u
#define BT_PD_S_RX_EVENT          0x00100000u
#define BT_PD_S_RXQ_EMPTY         0x00080000u
#define BT_PD_S_RXQ_LOW_WATER     0x00040000u
#define BT_PD_S_RXQ_HIGH_WATER    0x00020000u
#define BT_PD_S_RXQ_FULL          0x00010000u
#define BT_PD_RS232_S_CTS         0x00000080u
#define BT_PD_RS232_S_RFR         0x00000040u
#define BT_PD_RS232_S_RTS         0x00000040u
#define BT_PD_RS232_S_DTR         0x00000020u
#define BT_PD_RS232_S_CAR         0x00000010u
#define BT_PD_RS232_S_RNG         0x00000008u
#define BT_PD_RS232_S_DSR         0x00000004u
#define BT_PD_RS232_S_TXO         0x00000002u
#define BT_PD_RS232_S_RXO         0x00000001u

#define BT_PD_E_EOQ               0x00u
#define BT_PD_E_ACTIVE            0x03u
#define BT_PD_E_DATA_LATENCY      0x13u
#define BT_PD_E_DATA_SIZE         0x23u
#define BT_PD_E_DATA_RATE         0x33u
#define BT_PD_E_DATA_INTEGRITY    0x43u
#define BT_PD_E_RXQ_SIZE          0x53u
#define BT_PD_E_TXQ_SIZE          0x63u
#define BT_PD_E_FLOW_CONTROL      0x73u
#define BT_PD_E_RXQ_HIGH_WATER    0x83u
#define BT_PD_E_RXQ_LOW_WATER     0x93u
#define BT_PD_E_TXQ_HIGH_WATER    0xa3u
#define BT_PD_E_TXQ_LOW_WATER     0xb3u
#define BT_PD_E_RXQ_FLUSH         0xc3u
#define BT_PD_E_TXQ_FLUSH         0xd3u
#define BT_PD_E_DELAY             0x4bu
#define BT_PD_RS232_E_STOP_BITS   0x07u
#define BT_PD_RS232_E_XON_BYTE    0x17u
#define BT_PD_RS232_E_XOFF_BYTE   0x27u
#define BT_PD_RS232_E_LINE_BREAK  0xf9u
#define BT_PD_RS232_A_CTS         0x00000008u
#define BT_PD_RS232_A_RFR         0x00000004u

// macOS 27.3 (26C5035r) IORS232SerialStreamSync ABI constants (verified from kernelcache.decompressed).
#define BT_MACOS27_SERIAL_CLASS_SIZE    0x98u
#define BT_MACOS27_SERIAL_VTABLE_SLOTS  301u
#define BT_RX_RING_SIZE                 16384u
#define BT_RX_RING_MASK                 (BT_RX_RING_SIZE - 1u)
#define BT_GENI_MAX_TX_CHUNK            1024u

// GENI UART bitfields (qcom_geni_serial.c lines 50-97).
#define BT_UART_TX_PAR_EN       (1u << 0)
#define BT_UART_CTS_MASK        (1u << 1)   // 1 = ignore CTS (no flow control), 0 = honor CTS
#define BT_UART_RX_PAR_EN       (1u << 4)
#define BT_UART_STOP_1BIT       0u
#define BT_UART_LOOPBACK_BOTH   0x3u        // RX_TX_SORTED | CTS_RTS_SORTED
#define BT_UART_MANUAL_RFR_EN   (1u << 31)
#define BT_UART_RFR_NOT_READY   (1u << 1)
#define BT_UART_RFR_READY       (1u << 0)
#define BT_UART_START_TX_CMD    (1u << 27)
#define BT_UART_START_RX_CMD    (1u << 27)
#define BT_UART_OVERSAMPLING_V1 32u         // GENI < 2.5
#define BT_UART_OVERSAMPLING_V2 16u         // GENI >= 2.5 (SM8250 QUPv3)

// QCA6390 UART speeds and HCI/EDL protocol constants (Linux drivers/bluetooth/btqca.h & hci_qca.c).
// 3000000 bps is achieved with 0 bps error from 48 MHz / (16 * 1) in ftbl_gcc_qupv3_wrap0_s2_clk_src (max 100 MHz).
#define BT_INIT_BAUD            115200u
#define BT_OPER_BAUD            3000000u

// Exact 12-entry frequency table for gcc_qupv3_wrap0_s6_clk_src (ref_linux/gcc-sm8250.c lines 400-414, 487-494).
#define BT_S6_FREQ_COUNT        12u
struct bt_rcg_freq {
    uint64_t freq_hz;
    uint8_t  src_sel;   // gcc_parent_map_0: 0=TCXO (19.2M), 1=GPLL0_MAIN (600M), 6=GPLL0_EVEN (300M)
    uint8_t  pre_div;   // integer divider h -> hid = 2*h - 1
    uint16_t m;
    uint16_t n;
};

static const struct bt_rcg_freq kBtS6FreqTable[BT_S6_FREQ_COUNT] = {
    {   7372800ULL, BT_SRC_GPLL0_EVEN, 1u,  384u, 15625u },
    {  14745600ULL, BT_SRC_GPLL0_EVEN, 1u,  768u, 15625u },
    {  19200000ULL, BT_SRC_TCXO,       1u,    0u,     0u },
    {  29491200ULL, BT_SRC_GPLL0_EVEN, 1u, 1536u, 15625u },
    {  32000000ULL, BT_SRC_GPLL0_EVEN, 1u,    8u,    75u },
    {  48000000ULL, BT_SRC_GPLL0_EVEN, 1u,    4u,    25u },
    {  50000000ULL, BT_SRC_GPLL0_EVEN, 6u,    0u,     0u },
    {  64000000ULL, BT_SRC_GPLL0_EVEN, 1u,   16u,    75u },
    {  75000000ULL, BT_SRC_GPLL0_EVEN, 4u,    0u,     0u },
    {  80000000ULL, BT_SRC_GPLL0_EVEN, 1u,    4u,    15u },
    {  96000000ULL, BT_SRC_GPLL0_EVEN, 1u,    8u,    25u },
    { 100000000ULL, BT_SRC_GPLL0_MAIN, 6u,    0u,     0u },
};

#define BT_HCI_PKT_CMD          0x01u
#define BT_HCI_PKT_ACL          0x02u
#define BT_HCI_PKT_SCO          0x03u
#define BT_HCI_PKT_EVT          0x04u

#define BT_HCI_EVT_CMD_COMPLETE 0x0Eu
#define BT_HCI_EVT_CMD_STATUS   0x0Fu
#define BT_HCI_EVT_VENDOR       0xFFu

#define BT_HCI_OP_RESET         0x0C03u
#define BT_QCA_OP_EDL_PATCH     0xFC00u
#define BT_QCA_OP_PRE_SHUTDOWN  0xFC08u
#define BT_QCA_OP_DISABLE_LOG   0xFC17u
#define BT_QCA_OP_SET_BAUDRATE  0xFC48u

#define BT_QCA_EDL_PATCH_VER    0x19u
#define BT_QCA_EDL_PATCH_TLV    0x1Eu
#define BT_QCA_EDL_BUILD_INFO   0x20u
#define BT_QCA_EDL_VER_RES_EVT  0x19u
#define BT_QCA_EDL_APP_VER_EVT  0x02u
#define BT_QCA_EDL_TLV_RES_EVT  0x04u
#define BT_QCA_EDL_CMD_RES_EVT  0x00u
#define BT_QCA_EDL_BAUD_RES_EVT 0x92u
#define BT_QCA_DISABLE_LOG_SUB  0x14u
#define BT_QCA_MAX_TLV_SEG      243u

// QCA baudrate enum codes (Linux btqca.h lines 58-76).
#define BT_QCA_BAUD_115200      0u
#define BT_QCA_BAUD_230400      5u
#define BT_QCA_BAUD_460800      7u
#define BT_QCA_BAUD_921600      10u
#define BT_QCA_BAUD_1000000     11u
#define BT_QCA_BAUD_2000000     13u
#define BT_QCA_BAUD_3000000     14u
#define BT_QCA_BAUD_4000000     15u
#define BT_QCA_BAUD_3200000     17u

// QCA TLV firmware container types & patch download modes (Linux btqca.h / btqca.c).
#define BT_QCA_TLV_TYPE_PATCH   1u
#define BT_QCA_TLV_TYPE_NVM     2u
#define BT_QCA_DL_ACK_ALL       0u
#define BT_QCA_DL_SKIP_VSE      1u
#define BT_QCA_DL_SKIP_CC       2u
#define BT_QCA_DL_SKIP_VSE_CC   3u
#define BT_QCA_NVM_TAG_BDADDR   2u      // Default BD_ADDR in HCI LSB-first wire order
#define BT_QCA_NVM_TAG_IBS      27u
#define BT_QCA_NVM_TAG_SLEEP_CLK 28u    // 32 kHz sleep clock / LPO source & calibration
#define BT_QCA_NVM_TAG_COEX_A1  161u    // QCA6390 WLAN/BT coex arbitration table 1 (byte 0 = enable)
#define BT_QCA_NVM_TAG_COEX_A2  162u    // QCA6390 WLAN/BT coex arbitration table 2 (byte 0 = enable)
#define BT_QCA_NVM_TAG_HCI      17u     // UART settings: byte 1 is the baud rate code the controller runs at after the download
#define BT_QCA_OP_WRITE_BDADDR  0xFC14u // btqca.h EDL_WRITE_BD_ADDR_OPCODE; takes network (MSB-first) order, answered by a vendor event
#define BT_QCA_OP_DISABLE_LOG   0xFC17u // btqca.h QCA_DISABLE_LOGGING, sub-command 0x14

struct bt_uart_clock_choice {
    unsigned level;
    unsigned div;
    uint64_t sclk_hz;
    uint64_t actual_baud;
    uint64_t error_bps;
};

struct bt_qca_version {
    uint32_t product_id;
    uint16_t patch_ver;
    uint16_t rom_ver;
    uint32_t soc_id;
    uint32_t soc_ver;
    uint8_t  fw_rom_ver;
};

struct bt_qca_tlv_info {
    uint8_t  type;
    uint8_t  download_mode;
    uint32_t payload_len;
    uint32_t total_len;
    uint32_t segments;
};

static inline uint32_t bt_tlmm_ctl(unsigned gpio) {
    return BT_TILE_NORTH + (uint32_t)gpio * BT_GPIO_STRIDE;
}

static inline uint32_t bt_tlmm_io(unsigned gpio) {
    return bt_tlmm_ctl(gpio) + 4u;
}

static inline uint32_t bt_pin_cfg(unsigned func, unsigned drive_code, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

static inline unsigned bt_geni_proto(uint32_t fw_rev_ro) {
    return (fw_rev_ro >> BT_GENI_FW_PROTO_SHIFT) & BT_GENI_FW_PROTO_MASK;
}

static inline uint32_t bt_geni_clk_cfg(unsigned div) {
    return BT_GENI_SER_CLK_EN | (((uint32_t)div & 0xFFFu) << BT_GENI_CLK_DIV_SHIFT);
}

// GCC RCG2 register encoders/decoders (Linux drivers/clk/qcom/clk-rcg2.c, mnd_width=16, hid_width=5).
static inline uint64_t bt_src_rate_hz(unsigned src_sel) {
    if (src_sel == BT_SRC_TCXO)       return 19200000ULL;
    if (src_sel == BT_SRC_GPLL0_MAIN) return 600000000ULL;
    if (src_sel == BT_SRC_GPLL0_EVEN) return 300000000ULL;
    return 0ULL;
}

static inline uint32_t bt_rcg_cfg(unsigned src_sel, unsigned pre_div, uint16_t n) {
    unsigned hid = (pre_div > 0u) ? ((2u * pre_div - 1u) & 0x1Fu) : 0u;
    unsigned mode = (n != 0u) ? 2u : 0u; // dual-edge M/N mode when n != 0
    return (hid & 0x1Fu) | (((uint32_t)src_sel & 7u) << 8) | ((mode & 3u) << 12);
}

static inline uint32_t bt_rcg_m_reg(uint16_t m) {
    return (uint32_t)m;
}

static inline uint32_t bt_rcg_n_reg(uint16_t m, uint16_t n) {
    return (n != 0u) ? ((~(uint32_t)(n - m)) & 0xFFFFu) : 0u;
}

static inline uint32_t bt_rcg_d_reg(uint16_t n) {
    return (n != 0u) ? ((~(uint32_t)n) & 0xFFFFu) : 0u;
}

static inline uint64_t bt_rcg_rate_hz(uint32_t cfg, uint32_t mreg, uint32_t nreg) {
    unsigned hid  = cfg & 0x1Fu;
    unsigned src  = (cfg >> 8) & 7u;
    unsigned mode = (cfg >> 12) & 3u;
    uint64_t rate = bt_src_rate_hz(src);
    if (!rate) return 0ULL;
    if (hid) {
        rate = (rate * 2ULL) / (uint64_t)(hid + 1u);
    }
    if (mode) {
        uint32_t m = mreg & 0xFFFFu;
        uint32_t n = ((~nreg) & 0xFFFFu) + m;
        if (n) rate = (rate * (uint64_t)m) / (uint64_t)n;
    }
    return rate;
}

// Map UART baud rate to QCA vendor command code (Linux hci_qca.c qca_get_baudrate_value).
static inline int bt_qca_baud_code(uint32_t baud) {
    switch (baud) {
        case 115200u:  return (int)BT_QCA_BAUD_115200;
        case 230400u:  return (int)BT_QCA_BAUD_230400;
        case 460800u:  return (int)BT_QCA_BAUD_460800;
        case 921600u:  return (int)BT_QCA_BAUD_921600;
        case 1000000u: return (int)BT_QCA_BAUD_1000000;
        case 2000000u: return (int)BT_QCA_BAUD_2000000;
        case 3000000u: return (int)BT_QCA_BAUD_3000000;
        case 3200000u: return (int)BT_QCA_BAUD_3200000;
        case 4000000u: return (int)BT_QCA_BAUD_4000000;
        default:       return -1;
    }
}

// Pick the best GENI source clock level & divider for target UART baud with given oversampling (16 or 32).
// Rejects solutions with > 2% baud error. Returns 0 on success.
static inline int bt_choose_uart_clock(const uint64_t *level_hz, unsigned n, unsigned oversampling,
                                       uint32_t target_baud, struct bt_uart_clock_choice *out) {
    if (!level_hz || !n || !oversampling || !target_baud || !out) return -1;
    int found = 0;
    uint64_t denom_base = (uint64_t)oversampling * (uint64_t)target_baud;
    uint64_t max_err = (uint64_t)target_baud / 50u; // 2% tolerance
    if (max_err < 1u) max_err = 1u;

    for (unsigned l = 0; l < n; ++l) {
        uint64_t f = level_hz[l];
        if (!f) continue;
        uint64_t d = (f + denom_base / 2u) / denom_base;
        if (d < 1u) d = 1u;
        if (d > 0xFFFu) continue;
        uint64_t actual = f / ((uint64_t)oversampling * d);
        uint64_t err = (actual > target_baud) ? (actual - target_baud) : (target_baud - actual);
        if (err > max_err) continue;
        if (!found || err < out->error_bps || (err == out->error_bps && d < out->div)) {
            out->level = l;
            out->div = (unsigned)d;
            out->sclk_hz = f;
            out->actual_baud = actual;
            out->error_bps = err;
            found = 1;
        }
    }
    return found ? 0 : -1;
}

// Build an H4 HCI command packet (type 0x01 + 16-bit LE opcode + param_len + params). Returns total byte length.
static inline size_t bt_build_hci_cmd(uint8_t *buf, size_t cap, uint16_t opcode,
                                      const uint8_t *params, uint8_t param_len) {
    size_t total = 4u + (size_t)param_len;
    if (!buf || cap < total) return 0u;
    buf[0] = (uint8_t)BT_HCI_PKT_CMD;
    buf[1] = (uint8_t)(opcode & 0xFFu);
    buf[2] = (uint8_t)((opcode >> 8) & 0xFFu);
    buf[3] = param_len;
    for (uint8_t i = 0; i < param_len; ++i) {
        buf[4u + i] = params ? params[i] : 0u;
    }
    return total;
}

static inline size_t bt_build_hci_reset(uint8_t *buf, size_t cap) {
    return bt_build_hci_cmd(buf, cap, BT_HCI_OP_RESET, NULL, 0u);
}

static inline size_t bt_build_qca_ver_req(uint8_t *buf, size_t cap) {
    uint8_t sub = (uint8_t)BT_QCA_EDL_PATCH_VER;
    return bt_build_hci_cmd(buf, cap, BT_QCA_OP_EDL_PATCH, &sub, 1u);
}

static inline size_t bt_build_qca_set_baud(uint8_t *buf, size_t cap, uint32_t baud) {
    int code = bt_qca_baud_code(baud);
    if (code < 0) return 0u;
    uint8_t c = (uint8_t)code;
    return bt_build_hci_cmd(buf, cap, BT_QCA_OP_SET_BAUDRATE, &c, 1u);
}

// Build EDL_WRITE_BD_ADDR_OPCODE (0xFC14). Per Linux btqca.c qca_set_bdaddr() (baswap) and QcaBluetooth fc81e48,
// QCA6390/WCN expects the 6-byte public BD_ADDR in network (MSB-first) order on the wire, and Read_BD_ADDR (0x1009)
// returns it in standard HCI LSB-first order. Rejects all-zero and multicast (MSB bit 0 set) addresses.
static inline size_t bt_build_qca_write_bdaddr(uint8_t *buf, size_t cap, const uint8_t bdaddr_be[6]) {
    if (!bdaddr_be) return 0u;
    if (!(bdaddr_be[0] | bdaddr_be[1] | bdaddr_be[2] | bdaddr_be[3] | bdaddr_be[4] | bdaddr_be[5])) return 0u;
    if (bdaddr_be[0] & 0x01u) return 0u;
    return bt_build_hci_cmd(buf, cap, BT_QCA_OP_WRITE_BDADDR, bdaddr_be, 6u);
}

// Linux btqca.c line 763 & 777: compute soc_ver and firmware ROM revision byte (e.g. 0x10 or 0x20 for QCA6390).
static inline uint32_t bt_qca_soc_ver(uint32_t soc_id, uint16_t rom_ver) {
    return ((soc_id & 0xFFFFu) << 16) | (uint32_t)rom_ver;
}

static inline uint8_t bt_qca_fw_rom_ver(uint32_t soc_ver) {
    return (uint8_t)(((soc_ver & 0x00000F00u) >> 4) | (soc_ver & 0x0000000Fu));
}

// Decode 12-byte qca_btsoc_version payload into bt_qca_version. Returns 0 on success.
static inline int bt_decode_qca_ver_fields(const uint8_t *v, struct bt_qca_version *out) {
    if (!v || !out) return -1;
    uint32_t prod  = (uint32_t)v[0] | ((uint32_t)v[1] << 8) | ((uint32_t)v[2] << 16) | ((uint32_t)v[3] << 24);
    uint16_t patch = (uint16_t)((uint16_t)v[4] | ((uint16_t)v[5] << 8));
    uint16_t rom   = (uint16_t)((uint16_t)v[6] | ((uint16_t)v[7] << 8));
    uint32_t soc   = (uint32_t)v[8] | ((uint32_t)v[9] << 8) | ((uint32_t)v[10] << 16) | ((uint32_t)v[11] << 24);
    if (soc == 0u || rom == 0u) return -6;
    out->product_id = prod;
    out->patch_ver  = patch;
    out->rom_ver    = rom;
    out->soc_id     = soc;
    out->soc_ver    = bt_qca_soc_ver(soc, rom);
    out->fw_rom_ver = bt_qca_fw_rom_ver(out->soc_ver);
    return 0;
}

// Parse H4 response stream to EDL_PATCH_VER_REQ_CMD (0xFC00 / sub 0x19).
// Handles all QCA6390/Rome/Hastings response formats:
//   1. VSE (0x04 0xFF <plen>=14+ 0x00 <0x19|0x02> <12B qca_btsoc_version>) — standalone or following CC/CS
//   2. QCA6390 unified Command Complete (21 bytes): sub-event at p[7], extra byte at p[8], version at p[9].
//   3. Command Complete 20-byte (0x04 0x0E <plen>=17 <ncmd> 0x00 0xFC 0x00 <0x19|0x02> <12B qca_btsoc_version>)
//   4. Command Complete 19-byte+ (0x04 0x0E <plen>=16+ <ncmd> 0x00 0xFC 0x00 <12B qca_btsoc_version>)
// Returns 0 on success.
static inline int bt_parse_qca_ver_evt(const uint8_t *pkt, size_t len, struct bt_qca_version *out) {
    if (!pkt || !out || len < 17u) return -1;

    size_t pos = 0u;
    while (pos + 3u <= len) {
        if (pkt[pos] != BT_HCI_PKT_EVT) {
            pos++;
            continue;
        }
        uint8_t evt = pkt[pos + 1u];
        uint8_t plen = pkt[pos + 2u];
        size_t total = 3u + (size_t)plen;
        if (pos + total > len) {
            // Also tolerate truncated tail if header is intact and remaining bytes cover payload.
            pos++;
            continue;
        }
        const uint8_t *p = pkt + pos;

        // Format 1: Vendor-Specific Event (0x04 0xFF <plen>=14+ 0x00 <0x19|0x02> <12B version>).
        if (evt == BT_HCI_EVT_VENDOR && plen >= 14u &&
            p[3] == BT_QCA_EDL_CMD_RES_EVT &&
            (p[4] == BT_QCA_EDL_VER_RES_EVT || p[4] == BT_QCA_EDL_APP_VER_EVT)) {
            if (bt_decode_qca_ver_fields(p + 5u, out) == 0) return 0;
        }

        // Format 2 & 3: HCI Command Complete for opcode 0xFC00 (status 0x00).
        if (evt == BT_HCI_EVT_CMD_COMPLETE && plen >= 16u &&
            p[4] == (uint8_t)(BT_QCA_OP_EDL_PATCH & 0xFFu) &&
            p[5] == (uint8_t)((BT_QCA_OP_EDL_PATCH >> 8) & 0xFFu) &&
            p[6] == 0x00u) {
            if (plen == 18u && p[7] == BT_QCA_EDL_VER_RES_EVT) {
                if (bt_decode_qca_ver_fields(p + 9u, out) == 0) return 0;
                pos += total;
                continue;
            }
            // 20-byte reply with sub-event byte (0x19/0x02) at p[7], 12B version at p[8..19].
            if (plen >= 17u && (p[7] == BT_QCA_EDL_VER_RES_EVT || p[7] == BT_QCA_EDL_APP_VER_EVT)) {
                if (bt_decode_qca_ver_fields(p + 8u, out) == 0) return 0;
            }
            // 19-byte+ reply with 12B version directly after status at p[7..18].
            if (bt_decode_qca_ver_fields(p + 7u, out) == 0) return 0;
        }

        pos += total;
    }
    return -2;
}

// Parse and validate a QCA TLV header (byte 0 = type 1/2, bytes 1..3 = 24-bit LE payload length).
// For patch TLVs (type 1), also extracts download_mode at offset 4+10 (e.g. 3 = SKIP_EVT_VSE_CC on htbtfw20.tlv).
// Returns 0 on success.
static inline int bt_parse_qca_tlv_header(const uint8_t *data, size_t len, struct bt_qca_tlv_info *out) {
    if (!data || !out || len < 4u) return -1;
    uint8_t type = data[0];
    if (type != BT_QCA_TLV_TYPE_PATCH && type != BT_QCA_TLV_TYPE_NVM) return -2;
    uint32_t plen = (uint32_t)data[1] | ((uint32_t)data[2] << 8) | ((uint32_t)data[3] << 16);
    if (plen == 0u || (size_t)plen + 4u != len) return -3;
    out->type = type;
    out->download_mode = BT_QCA_DL_ACK_ALL;
    if (type == BT_QCA_TLV_TYPE_PATCH && len >= 26u && data[14] <= BT_QCA_DL_SKIP_VSE_CC) {
        out->download_mode = data[14];
    }
    out->payload_len = plen;
    out->total_len = plen + 4u;
    out->segments = (out->total_len + BT_QCA_MAX_TLV_SEG - 1u) / BT_QCA_MAX_TLV_SEG;
    return 0;
}

// Whether segment seg_idx of total_segs expects a VSE/CC reply under download_mode (final segment always does).
static inline int bt_qca_seg_expects_ack(uint8_t download_mode, uint32_t seg_idx, uint32_t total_segs) {
    if (total_segs == 0u || seg_idx + 1u >= total_segs) return 1;
    return (download_mode == BT_QCA_DL_SKIP_VSE_CC) ? 0 : 1;
}

// Clear QCA IBS in-band sleep bit (NVM tag 27 byte 0 bit 0) in a mutable copy of a QCA NVM TLV blob
// so the controller stays awake in pure H4 mode for macOS bluetoothd. Returns number of tags patched (>=0), or <0 on error.
static inline int bt_patch_qca_nvm_disable_ibs(uint8_t *nvm, size_t len) {
    if (!nvm || len < 4u || nvm[0] != BT_QCA_TLV_TYPE_NVM) return -1;
    uint32_t plen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
    if ((size_t)plen + 4u != len) return -2;

    int patched = 0;
    size_t off = 4u;
    while (off + 12u <= len) {
        uint16_t tid  = (uint16_t)((uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8));
        uint16_t tlen = (uint16_t)((uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8));
        off += 12u;
        if (off + (size_t)tlen > len) return -3;
        if (tid == BT_QCA_NVM_TAG_IBS && tlen >= 1u) {
            if (nvm[off] & 0x01u) {
                nvm[off] = (uint8_t)(nvm[off] & ~0x01u);
                patched++;
            }
        }
        off += (size_t)tlen;
    }
    return patched;
}

// Switch QCA6390 NVM tag 28 from Android SM8250 external PMIC sleep clock (0x09, 0x02) to mainline
// QCA6390 hw2.0 internal LPO (0x01, 0x01, matching linux-firmware htnv20.bin where bytes 2..19 are
// identical). Prevents baseband/LE sleep-clock drift (Classic 0x08 / BLE 0x3e) when no PMIC sleep
// clock vote is active. Returns number of tags patched (>=0), or <0 on malformed TLV.
static inline int bt_patch_qca_nvm_sleep_clk(uint8_t *nvm, size_t len) {
    if (!nvm || len < 4u || nvm[0] != BT_QCA_TLV_TYPE_NVM) return -1;
    uint32_t plen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
    if ((size_t)plen + 4u != len) return -2;

    int patched = 0;
    size_t off = 4u;
    while (off + 12u <= len) {
        uint16_t tid  = (uint16_t)((uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8));
        uint16_t tlen = (uint16_t)((uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8));
        off += 12u;
        if (off + (size_t)tlen > len) return -3;
        if (tid == BT_QCA_NVM_TAG_SLEEP_CLK && tlen >= 2u) {
            if (nvm[off] == 0x09u && nvm[off + 1u] == 0x02u) {
                nvm[off] = 0x01u;
                nvm[off + 1u] = 0x01u;
                patched++;
            }
        }
        off += (size_t)tlen;
    }
    return patched;
}

// Clear QCA6390 Android-only WLAN/BT coex enable flags (NVM tags 161 & 162 byte 0: 0x01 -> 0x00,
// matching mainline linux-firmware htnv20.bin where bytes 1..end are identical) so BT does not
// stall/starve against mismatched Windows amss.bin / unconfigured ath11k WMI_COEX.
// Returns number of tags patched (>=0), or <0 on malformed TLV.
static inline int bt_patch_qca_nvm_coex(uint8_t *nvm, size_t len) {
    if (!nvm || len < 4u || nvm[0] != BT_QCA_TLV_TYPE_NVM) return -1;
    uint32_t plen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
    if ((size_t)plen + 4u != len) return -2;

    int patched = 0;
    size_t off = 4u;
    while (off + 12u <= len) {
        uint16_t tid  = (uint16_t)((uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8));
        uint16_t tlen = (uint16_t)((uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8));
        off += 12u;
        if (off + (size_t)tlen > len) return -3;
        if ((tid == BT_QCA_NVM_TAG_COEX_A1 || tid == BT_QCA_NVM_TAG_COEX_A2) && tlen >= 1u) {
            if (nvm[off] == 0x01u) {
                nvm[off] = 0x00u;
                patched++;
            }
        }
        off += (size_t)tlen;
    }
    return patched;
}

// Sum completed packet counts in an HCI Number_Of_Completed_Packets event (0x13, without H4 indicator).
static inline uint32_t bt_hci_num_completed_pkts(const uint8_t *evt, size_t len) {
    if (!evt || len < 3u || evt[0] != 0x13u) return 0u;
    const uint8_t n = evt[2];
    uint32_t total = 0u;
    for (uint8_t i = 0u; i < n; ++i) {
        const size_t off = 3u + (size_t)i * 4u;
        if (off + 4u > len) break;
        total += (uint32_t)evt[off + 2u] | ((uint32_t)evt[off + 3u] << 8);
    }
    return total;
}

// Qualcomm in-band sleep (IBS) on an H4 line: between packets either side sends one byte, FE "I sleep", FD "wake up" (repeated until it is
// answered) or FC "I am awake". The controller does this even with the NVM's sleep bits clear (measured 2026-12-11: FD every 500 ms).
// These bytes are not H4 packets, so the host stack must not see them. A walker follows the packets of one direction, because the same
// values are ordinary data inside one.
#define BT_IBS_SLEEP_IND 0xFEu
#define BT_IBS_WAKE_IND  0xFDu
#define BT_IBS_WAKE_ACK  0xFCu
#define BT_IBS_SAW_SLEEP 1u
#define BT_IBS_SAW_WAKE  2u
#define BT_IBS_SAW_ACK   4u
struct bt_h4_walk {
    uint8_t type;       // the packet being passed, 0 between packets
    uint8_t have;       // header bytes seen
    uint8_t header[4];
    uint32_t left;      // payload bytes to come
};
static inline unsigned bt_h4_header(uint8_t type) {
    return type == 1u ? 3u : type == 2u ? 4u : type == 3u ? 3u : type == 4u ? 2u : type == 5u ? 4u : 0u;
}
static inline int bt_h4_between(const struct bt_h4_walk *w) {return w->type == 0u;}
// Passes n bytes through in place without the sleep bytes between packets; returns the bytes kept, *saw the BT_IBS_SAW_* met.
static inline size_t bt_h4_pass(struct bt_h4_walk *w, uint8_t *data, size_t n, unsigned *saw) {
    size_t kept = 0;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = data[i];
        if (!w->type) {
            if (b >= BT_IBS_WAKE_ACK && b <= BT_IBS_SLEEP_IND) {
                if (saw) *saw |= b == BT_IBS_SLEEP_IND ? BT_IBS_SAW_SLEEP : b == BT_IBS_WAKE_IND ? BT_IBS_SAW_WAKE : BT_IBS_SAW_ACK;
                continue;
            }
            if (bt_h4_header(b)) {w->type = b; w->have = 0; w->left = 0;}
        } else if (w->have < bt_h4_header(w->type)) {
            w->header[w->have++] = b;
            if (w->have == bt_h4_header(w->type)) {
                const uint8_t *h = w->header;
                w->left = w->type == 1u || w->type == 3u ? h[2] : w->type == 4u ? h[1] :
                          ((uint32_t)h[2] | (uint32_t)h[3] << 8) & (w->type == 5u ? 0x3fffu : 0xffffu);
                if (!w->left) w->type = 0;
            }
        } else if (--w->left == 0u) {
            w->type = 0;
        }
        data[kept++] = b;
    }
    return kept;
}
// Read-only H4 packet-boundary walker for host TX (never strips or mutates bytes).
static inline void bt_h4_walk_bytes(struct bt_h4_walk *w, const uint8_t *data, size_t n) {
    if (!w || !data) return;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = data[i];
        if (!w->type) {
            if (bt_h4_header(b)) {w->type = b; w->have = 0; w->left = 0;}
        } else if (w->have < bt_h4_header(w->type)) {
            w->header[w->have++] = b;
            if (w->have == bt_h4_header(w->type)) {
                const uint8_t *h = w->header;
                w->left = w->type == 1u || w->type == 3u ? h[2] : w->type == 4u ? h[1] :
                          ((uint32_t)h[2] | (uint32_t)h[3] << 8) & (w->type == 5u ? 0x3fffu : 0xffffu);
                if (!w->left) w->type = 0;
            }
        } else if (--w->left == 0u) {
            w->type = 0;
        }
    }
}

// Patch NVM tag 2 (EDL_TAG_ID_BD_ADDR, 6 bytes in HCI LSB-first wire order) so the controller's
// default unicast BD_ADDR matches local-mac-address even across subsequent HCI_Reset commands.
static inline int bt_patch_qca_nvm_bdaddr(uint8_t *nvm, size_t len, const uint8_t bdaddr_le[6]) {
    if (!nvm || !bdaddr_le || len < 4u || nvm[0] != BT_QCA_TLV_TYPE_NVM) return -1;
    if (!(bdaddr_le[0] | bdaddr_le[1] | bdaddr_le[2] | bdaddr_le[3] | bdaddr_le[4] | bdaddr_le[5])) return -1;
    if (bdaddr_le[5] & 0x01u) return -1; // MSB bit 0 is multicast
    uint32_t plen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
    if ((size_t)plen + 4u != len) return -2;
    int patched = 0;
    size_t off = 4u;
    while (off + 12u <= len) {
        uint16_t tid  = (uint16_t)((uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8));
        uint16_t tlen = (uint16_t)((uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8));
        off += 12u;
        if (off + (size_t)tlen > len) return -3;
        if (tid == BT_QCA_NVM_TAG_BDADDR && tlen == 6u) {
            for (unsigned i = 0; i < 6u; ++i) nvm[off + i] = bdaddr_le[i];
            patched++;
        }
        off += (size_t)tlen;
    }
    return patched;
}

// Low-noise HCI connection/pairing/error trace predicates (excludes discovery/adv spam and key material).
static inline int bt_hci_should_trace_cmd(uint16_t opcode) {
    switch (opcode) {
        case 0x0C03u: // HCI_Reset
        case 0x0C37u: // Write_Link_Supervision_Timeout
        case 0x0405u: // Create_Connection
        case 0x0406u: // Disconnect
        case 0x0409u: // Accept_Connection_Request
        case 0x040Au: // Reject_Connection_Request
        case 0x040Bu: // Link_Key_Request_Reply
        case 0x040Cu: // Link_Key_Request_Negative_Reply
        case 0x0411u: // Authentication_Requested
        case 0x0413u: // Set_Connection_Encryption
        case 0x0428u: // Setup_Synchronous_Connection
        case 0x0429u: // Accept_Synchronous_Connection_Request
        case 0x042Bu: // IO_Capability_Request_Reply
        case 0x042Cu: // User_Confirmation_Request_Reply
        case 0x042Du: // User_Confirmation_Request_Negative_Reply
        case 0x042Eu: // User_Passkey_Request_Reply
        case 0x042Fu: // User_Passkey_Request_Negative_Reply
        case 0x0434u: // IO_Capability_Request_Negative_Reply
        case 0x0C26u: // Write_Voice_Setting
        case 0x0803u: // Sniff_Mode
        case 0x0804u: // Exit_Sniff_Mode
        case 0x080Bu: // Switch_Role
        case 0x080Du: // Write_Link_Policy_Settings
        case 0x080Fu: // Write_Default_Link_Policy_Settings
        case 0x1408u: // Read_Encryption_Key_Size
        case 0x2005u: // LE_Set_Random_Address
        case 0x200Du: // LE_Create_Connection
        case 0x200Eu: // LE_Create_Connection_Cancel
        case 0x2011u: // LE_Add_Device_To_Filter_Accept_List
        case 0x2019u: // LE_Enable_Encryption
        case 0x201Au: // LE_Long_Term_Key_Request_Reply
        case 0x201Bu: // LE_Long_Term_Key_Request_Negative_Reply
        case 0x2041u: // LE_Set_Extended_Scan_Parameters
        case 0x2042u: // LE_Set_Extended_Scan_Enable
        case 0x2043u: // LE_Extended_Create_Connection
            return 1;
        default:
            return 0;
    }
}

static inline int bt_hci_should_trace_evt(const uint8_t *evt, size_t len) {
    if (!evt || len < 2u) return 0;
    const uint8_t code = evt[0];
    switch (code) {
        case 0x03u: // Connection Complete
        case 0x04u: // Connection Request
        case 0x05u: // Disconnection Complete
        case 0x06u: // Authentication Complete
        case 0x08u: // Encryption Change
        case 0x10u: // Hardware Error
        case 0x12u: // Role Change
        case 0x14u: // Mode Change
        case 0x17u: // Link Key Request
        case 0x18u: // Link Key Notification
        case 0x2Cu: // Synchronous Connection Complete (eSCO/SCO)
        case 0x31u: // IO Capability Request
        case 0x32u: // IO Capability Response
        case 0x33u: // User Confirmation Request
        case 0x36u: // Simple Pairing Complete
        case 0x38u: // Link Supervision Timeout Changed
            return 1;
        case 0x0Eu: // Command Complete: log Read_BD_ADDR (0x1009) or any non-zero status
            if (len >= 6u) {
                uint16_t op = (uint16_t)((uint16_t)evt[3] | ((uint16_t)evt[4] << 8));
                return (op == 0x1009u || evt[5] != 0u) ? 1 : 0;
            }
            return 0;
        case 0x0Fu: // Command Status: log non-zero status only
            return (len >= 6u && evt[2] != 0u) ? 1 : 0;
        case 0x3Eu: // LE Meta: connection & LTK events only (never advertising reports 0x02/0x0D)
            return (len >= 3u && (evt[2] == 0x01u || evt[2] == 0x05u || evt[2] == 0x0Au)) ? 1 : 0;
        default:
            return 0;
    }
}

// Linux v6.6 btqca.c qca_tlv_check_data: the baud rate in the NVM's HCI tag is replaced by the one the host uses. The shipped
// htnv20.bin holds 0x11 (3.2 Mbaud), so without this the controller leaves the host's rate with the next HCI_Reset. Its in-band sleep
// bit (byte 0, bit 7) is cleared as well: the host sends no wake bytes. Returns the number of tags found, or <0.
static inline int bt_patch_qca_nvm_uart(uint8_t *nvm, size_t len, uint32_t baud, uint8_t *old_code) {
    int code = bt_qca_baud_code(baud);
    if (!nvm || len < 4u || nvm[0] != BT_QCA_TLV_TYPE_NVM || code < 0) return -1;
    uint32_t plen = (uint32_t)nvm[1] | ((uint32_t)nvm[2] << 8) | ((uint32_t)nvm[3] << 16);
    if ((size_t)plen + 4u != len) return -2;
    int found = 0;
    size_t off = 4u;
    while (off + 12u <= len) {
        uint16_t tid  = (uint16_t)((uint16_t)nvm[off] | ((uint16_t)nvm[off + 1u] << 8));
        uint16_t tlen = (uint16_t)((uint16_t)nvm[off + 2u] | ((uint16_t)nvm[off + 3u] << 8));
        off += 12u;
        if (off + (size_t)tlen > len) return -3;
        if (tid == BT_QCA_NVM_TAG_HCI && tlen >= 2u) {
            if (old_code) *old_code = nvm[off + 1u];
            nvm[off] = (uint8_t)(nvm[off] & ~0x80u);
            nvm[off + 1u] = (uint8_t)code;
            found++;
        }
        off += (size_t)tlen;
    }
    return found;
}

// Find the Command Complete event of opcode in a run of H4 event packets, skipping any inter-packet
// Qualcomm IBS bytes (0xFC..0xFE). Returns its status byte, or -1 when there is none.
static inline int bt_find_cmd_complete(const uint8_t *rx, size_t len, uint16_t opcode) {
    size_t off = 0u;
    while (rx && off < len) {
        if (rx[off] >= BT_IBS_WAKE_ACK && rx[off] <= BT_IBS_SLEEP_IND) {
            off++;
            continue;
        }
        if (off + 3u > len || rx[off] != 0x04u) return -1;
        size_t total = 3u + (size_t)rx[off + 2u];
        if (off + total > len) return -1;
        if (rx[off + 1u] == 0x0eu && rx[off + 2u] >= 4u &&
            rx[off + 4u] == (uint8_t)(opcode & 0xffu) && rx[off + 5u] == (uint8_t)(opcode >> 8)) return rx[off + 6u];
        off += total;
    }
    return -1;
}

// Build one EDL_PATCH_TLV_REQ_CMD H4 packet for a <= 243 byte chunk of TLV data. Returns packet byte length.
static inline size_t bt_build_qca_tlv_seg_cmd(uint8_t *buf, size_t cap, const uint8_t *seg, uint8_t seg_len) {
    if (!buf || !seg || seg_len == 0u || seg_len > BT_QCA_MAX_TLV_SEG) return 0u;
    uint8_t param_len = (uint8_t)(seg_len + 2u);
    size_t total = 4u + (size_t)param_len;
    if (cap < total) return 0u;
    buf[0] = (uint8_t)BT_HCI_PKT_CMD;
    buf[1] = (uint8_t)(BT_QCA_OP_EDL_PATCH & 0xFFu);
    buf[2] = (uint8_t)((BT_QCA_OP_EDL_PATCH >> 8) & 0xFFu);
    buf[3] = param_len;
    buf[4] = (uint8_t)BT_QCA_EDL_PATCH_TLV;
    buf[5] = seg_len;
    for (uint8_t i = 0; i < seg_len; ++i) {
        buf[6u + i] = seg[i];
    }
    return total;
}

// Compute Qualcomm GENI TX/RX packing CFG0 & CFG1 registers (matches geni_se_config_packing / GeniSpi.c).
// For HS-UART (bpw=8, pack_words=4, msb_first=0): cfg0=0x0004380Eu, cfg1=0x000C3E0Eu.
static inline int bt_geni_pack_cfg(unsigned bpw, unsigned pack_words, int msb_first,
                                   uint32_t *cfg0_out, uint32_t *cfg1_out) {
    if (!cfg0_out || !cfg1_out || bpw == 0u || bpw > 32u || pack_words == 0u) return -1;
    unsigned ceil_bpw = (bpw + 7u) & ~7u;
    unsigned iter = (ceil_bpw * pack_words) / 8u;
    if (iter == 0u || iter > 4u) return -1;

    uint32_t vec[4] = {0u, 0u, 0u, 0u};
    int idx_start = msb_first ? ((int)bpw - 1) : 0;
    int idx = idx_start;
    int idx_delta = msb_first ? -8 : 8;
    int temp_bpw = (int)bpw;

    for (unsigned i = 0; i < iter; ++i) {
        int len = (temp_bpw < 8 ? temp_bpw : 8) - 1;
        vec[i] = ((uint32_t)idx << BT_GENI_PACK_START_SHIFT) |
                 ((uint32_t)(msb_first ? 1u : 0u) << BT_GENI_PACK_DIR_SHIFT) |
                 ((uint32_t)len << BT_GENI_PACK_LEN_SHIFT);
        if (temp_bpw <= 8) {
            idx = (int)(i + 1u) * 8 + idx_start;
            temp_bpw = (int)bpw;
        } else {
            idx += idx_delta;
            temp_bpw -= 8;
        }
    }
    vec[iter - 1u] |= BT_GENI_PACK_STOP_BIT;
    *cfg0_out = vec[0] | (vec[1] << BT_GENI_PACK_VEC_SHIFT);
    *cfg1_out = vec[2] | (vec[3] << BT_GENI_PACK_VEC_SHIFT);
    return 0;
}

// Bounded power-of-two ring buffer for H4 UART RX bridging into IORS232SerialStreamSync.
struct bt_rx_ring {
    uint8_t  data[BT_RX_RING_SIZE];
    uint32_t head;
    uint32_t tail;
    uint32_t dropped;
};

static inline void bt_rx_ring_reset(struct bt_rx_ring *r) {
    if (!r) return;
    r->head = 0u;
    r->tail = 0u;
}

static inline uint32_t bt_rx_ring_count(const struct bt_rx_ring *r) {
    return r ? (uint32_t)(r->head - r->tail) : 0u;
}

static inline uint32_t bt_rx_ring_free(const struct bt_rx_ring *r) {
    if (!r) return 0u;
    uint32_t used = bt_rx_ring_count(r);
    return (used >= BT_RX_RING_SIZE) ? 0u : (BT_RX_RING_SIZE - used);
}

static inline uint32_t bt_rx_ring_push(struct bt_rx_ring *r, const uint8_t *src, uint32_t len) {
    if (!r || !src || len == 0u) return 0u;
    uint32_t pushed = 0u;
    for (uint32_t i = 0; i < len; ++i) {
        if (bt_rx_ring_count(r) >= BT_RX_RING_SIZE) {
            r->dropped += (len - i);
            break;
        }
        r->data[r->head & BT_RX_RING_MASK] = src[i];
        r->head++;
        pushed++;
    }
    return pushed;
}

static inline uint32_t bt_rx_ring_pop(struct bt_rx_ring *r, uint8_t *dst, uint32_t cap) {
    if (!r || !dst || cap == 0u) return 0u;
    uint32_t avail = bt_rx_ring_count(r);
    uint32_t n = (avail < cap) ? avail : cap;
    for (uint32_t i = 0; i < n; ++i) {
        dst[i] = r->data[r->tail & BT_RX_RING_MASK];
        r->tail++;
    }
    return n;
}

// Compute derived RX queue flags for IOSerialStreamSync state word.
static inline uint32_t bt_serial_update_rx_state(uint32_t state, uint32_t rx_count) {
    state &= ~(BT_PD_S_RXQ_EMPTY | BT_PD_S_RXQ_LOW_WATER | BT_PD_S_RXQ_HIGH_WATER | BT_PD_S_RXQ_FULL);
    if (rx_count == 0u) {
        state |= BT_PD_S_RXQ_EMPTY | BT_PD_S_RXQ_LOW_WATER;
        state &= ~BT_PD_S_RX_EVENT;
    } else {
        state |= BT_PD_S_RX_EVENT;
        if (rx_count <= (BT_RX_RING_SIZE / 4u)) state |= BT_PD_S_RXQ_LOW_WATER;
        if (rx_count >= ((BT_RX_RING_SIZE * 3u) / 4u)) state |= BT_PD_S_RXQ_HIGH_WATER;
        if (rx_count >= BT_RX_RING_SIZE) state |= BT_PD_S_RXQ_FULL;
    }
    return state;
}

// Qualcomm IBS sleep/wake state machine, ACL/A2DP TX headroom, baud selection, and IRQ storm guard.
#define BT_IBS_IDLE_SLEEP_MS      500u
#define BT_IBS_WAKE_RETRY_MS      20u
#define BT_IBS_WAKE_MAX_TRIES     10u
#define BT_ACL_TX_HEADROOM_MIN    128u
#define BT_IRQ_STORM_MAX_PER_SEC  20000u

enum bt_ibs_state {
    BT_IBS_ASLEEP = 0,
    BT_IBS_WAKING = 1,
    BT_IBS_AWAKE  = 2,
};

struct bt_ibs_sm {
    enum bt_ibs_state state;
    uint8_t  asked_wake;
    uint8_t  answer_wake;
    uint8_t  wake_tries;
    uint8_t  pad;
    uint64_t last_activity_ms;
    uint64_t wake_sent_ms;
    uint32_t sleep_sent_count;
    uint32_t wake_sent_count;
    uint32_t wake_ack_count;
    uint32_t wake_timeout_count;
};

static inline void bt_ibs_init(struct bt_ibs_sm *sm, uint64_t now_ms) {
    if (!sm) return;
    sm->state = BT_IBS_ASLEEP;
    sm->asked_wake = 0u;
    sm->answer_wake = 0u;
    sm->wake_tries = 0u;
    sm->pad = 0u;
    sm->last_activity_ms = now_ms;
    sm->wake_sent_ms = 0u;
    sm->sleep_sent_count = 0u;
    sm->wake_sent_count = 0u;
    sm->wake_ack_count = 0u;
    sm->wake_timeout_count = 0u;
}

static inline void bt_ibs_reset(struct bt_ibs_sm *sm, uint64_t now_ms) {
    if (!sm) return;
    sm->state = BT_IBS_ASLEEP;
    sm->asked_wake = 0u;
    sm->answer_wake = 0u;
    sm->wake_tries = 0u;
    sm->last_activity_ms = now_ms;
    sm->wake_sent_ms = 0u;
}

static inline void bt_ibs_record_activity(struct bt_ibs_sm *sm, uint64_t now_ms) {
    if (!sm) return;
    sm->last_activity_ms = now_ms;
}

static inline void bt_ibs_on_rx(struct bt_ibs_sm *sm, unsigned saw_bits, uint64_t now_ms) {
    if (!sm) return;
    if (saw_bits & BT_IBS_SAW_WAKE) {
        sm->answer_wake = 1u;
        sm->last_activity_ms = now_ms;
    }
    if (saw_bits & BT_IBS_SAW_ACK) {
        sm->state = BT_IBS_AWAKE;
        sm->asked_wake = 0u;
        sm->wake_tries = 0u;
        sm->wake_ack_count++;
        sm->last_activity_ms = now_ms;
    }
}

// Returns 1 when idle timeout elapsed while awake and safe to send 0xFE SLEEP_IND.
static inline int bt_ibs_should_send_sleep(const struct bt_ibs_sm *sm, int active, int tx_pending,
                                           int between_pkts, uint64_t now_ms, uint32_t idle_ms) {
    if (!sm || !active || tx_pending || !between_pkts) return 0;
    if (sm->state != BT_IBS_AWAKE || sm->answer_wake) return 0;
    if (idle_ms == 0u) idle_ms = BT_IBS_IDLE_SLEEP_MS;
    return (now_ms >= sm->last_activity_ms && (now_ms - sm->last_activity_ms) >= idle_ms) ? 1 : 0;
}

static inline void bt_ibs_note_sleep_sent(struct bt_ibs_sm *sm, uint64_t now_ms) {
    if (!sm) return;
    sm->state = BT_IBS_ASLEEP;
    sm->asked_wake = 0u;
    sm->wake_tries = 0u;
    sm->sleep_sent_count++;
    sm->last_activity_ms = now_ms;
}

// Returns 0 = no action/wait, 1 = transmit 0xFD WAKE_IND, 2 = retry budget exhausted (proceed awake).
static inline int bt_ibs_next_tx_action(struct bt_ibs_sm *sm, int tx_pending, uint64_t now_ms) {
    if (!sm || !tx_pending || sm->state == BT_IBS_AWAKE) return 0;
    if (!sm->asked_wake || (now_ms >= sm->wake_sent_ms && (now_ms - sm->wake_sent_ms) > BT_IBS_WAKE_RETRY_MS)) {
        if (sm->wake_tries >= BT_IBS_WAKE_MAX_TRIES) {
            sm->state = BT_IBS_AWAKE;
            sm->asked_wake = 0u;
            sm->wake_timeout_count++;
            sm->last_activity_ms = now_ms;
            return 2;
        }
        sm->state = BT_IBS_WAKING;
        sm->asked_wake = 1u;
        sm->wake_sent_ms = now_ms;
        sm->wake_tries++;
        sm->wake_sent_count++;
        return 1;
    }
    return 0;
}

// Verify sufficient TX headroom for A2DP/ACL bursts without overflowing the UART FIFO.
static inline int bt_acl_has_tx_headroom(uint32_t free_bytes, uint32_t pending_bytes, uint32_t pkt_len) {
    if (free_bytes < BT_ACL_TX_HEADROOM_MIN) return 0;
    if (pending_bytes > free_bytes) return 0;
    return (free_bytes - pending_bytes) >= pkt_len ? 1 : 0;
}

// Select validated operating baud: allows optional 3.2 Mbps (3200000) otherwise defaults to 3.0 Mbps (BT_OPER_BAUD).
static inline uint32_t bt_select_oper_baud(uint32_t requested_baud) {
    return (requested_baud == 3200000u) ? 3200000u : BT_OPER_BAUD;
}

// Returns 1 if observed IRQ rate exceeds max_per_sec over window_ms (storm guard fallback to polling).
static inline int bt_irq_storm_tripped(uint32_t count_in_window, uint32_t window_ms, uint32_t max_per_sec) {
    if (window_ms == 0u || max_per_sec == 0u) return 0;
    uint64_t scaled = (uint64_t)count_in_window * 1000ULL;
    return (scaled > (uint64_t)max_per_sec * (uint64_t)window_ms) ? 1 : 0;
}

// ============================================================================
// HCI SCO/eSCO (0x03) Audio Framing, Handle Tracking, A2DP Pacing & Gated IBS
// ============================================================================

#define BT_HCI_OP_WRITE_VOICE_SETTING  0x0C26u
#define BT_HCI_EVT_SYNC_CONN_COMPLETE  0x2Cu
#define BT_HCI_EVT_DISCONN_COMPLETE    0x05u
#define BT_SCO_MAX_PAYLOAD             255u
#define BT_SCO_MAX_HANDLES             4u
#define BT_A2DP_MIN_PACING_INTERVAL_MS 10u
#define BT_IBS_SAFE_IDLE_SLEEP_MS      5000u

struct bt_sco_hdr {
    uint16_t handle;        // 12-bit connection handle (bits 11:0)
    uint8_t  pkt_status;    // 2-bit packet status flag (bits 13:12)
    uint8_t  data_len;      // 8-bit payload length (0..255)
};

// Build an H4 HCI Synchronous Data (SCO/eSCO, type 0x03) packet.
static inline size_t bt_build_hci_sco_pkt(uint8_t *buf, size_t cap,
                                          uint16_t handle, uint8_t pkt_status,
                                          const uint8_t *payload, uint8_t len) {
    size_t total = 4u + (size_t)len;
    if (!buf || cap < total || (len > 0u && !payload)) return 0u;
    uint16_t hfield = (uint16_t)((handle & 0x0FFFu) | (((uint16_t)(pkt_status & 0x03u)) << 12));
    buf[0] = (uint8_t)BT_HCI_PKT_SCO;
    buf[1] = (uint8_t)(hfield & 0xFFu);
    buf[2] = (uint8_t)((hfield >> 8) & 0xFFu);
    buf[3] = len;
    for (uint8_t i = 0u; i < len; ++i) buf[4u + i] = payload[i];
    return total;
}

// Parse H4 HCI SCO header (accepts with or without leading 0x03 H4 packet indicator).
static inline int bt_parse_hci_sco_hdr(const uint8_t *buf, size_t len, struct bt_sco_hdr *out) {
    if (!buf || !out || len < 3u) return -1;
    size_t off = 0u;
    if (buf[0] == BT_HCI_PKT_SCO) {
        if (len < 4u) return -1;
        off = 1u;
    }
    uint16_t hfield = (uint16_t)((uint16_t)buf[off] | ((uint16_t)buf[off + 1u] << 8));
    out->handle     = (uint16_t)(hfield & 0x0FFFu);
    out->pkt_status = (uint8_t)((hfield >> 12) & 0x03u);
    out->data_len   = buf[off + 2u];
    return 0;
}

struct bt_sco_state {
    uint16_t voice_setting;
    uint8_t  voice_setting_valid;
    uint8_t  active_count;
    uint16_t handles[BT_SCO_MAX_HANDLES];
    uint32_t tx_pkts;
    uint32_t rx_pkts;
};

static inline void bt_sco_init(struct bt_sco_state *st) {
    if (!st) return;
    st->voice_setting = 0x0060u;  // Default CVSD 16-bit linear (BT Core Spec default)
    st->voice_setting_valid = 0u;
    st->active_count = 0u;
    for (unsigned i = 0u; i < BT_SCO_MAX_HANDLES; ++i) st->handles[i] = 0u;
    st->tx_pkts = 0u;
    st->rx_pkts = 0u;
}

static inline int bt_sco_has_active(const struct bt_sco_state *st) {
    return (st && st->active_count > 0u) ? 1 : 0;
}

static inline void bt_sco_on_cmd(struct bt_sco_state *st, const uint8_t *cmd, size_t len) {
    if (!st || !cmd || len < 5u) return;
    uint16_t op = (uint16_t)((uint16_t)cmd[0] | ((uint16_t)cmd[1] << 8));
    if (op == BT_HCI_OP_WRITE_VOICE_SETTING && cmd[2] >= 2u) {
        st->voice_setting = (uint16_t)((uint16_t)cmd[3] | ((uint16_t)cmd[4] << 8));
        st->voice_setting_valid = 1u;
    }
}

static inline void bt_sco_on_evt(struct bt_sco_state *st, const uint8_t *evt, size_t len) {
    if (!st || !evt || len < 5u) return;
    uint8_t code = evt[0];
    if (code == BT_HCI_EVT_SYNC_CONN_COMPLETE && len >= 5u && evt[2] == 0x00u) {
        uint16_t h = (uint16_t)(((uint16_t)evt[3] | ((uint16_t)evt[4] << 8)) & 0x0FFFu);
        for (unsigned i = 0u; i < st->active_count; ++i) {
            if (st->handles[i] == h) return;
        }
        if (st->active_count < BT_SCO_MAX_HANDLES) {
            st->handles[st->active_count++] = h;
        }
    } else if (code == BT_HCI_EVT_DISCONN_COMPLETE && len >= 5u && evt[2] == 0x00u) {
        uint16_t h = (uint16_t)(((uint16_t)evt[3] | ((uint16_t)evt[4] << 8)) & 0x0FFFu);
        for (unsigned i = 0u; i < st->active_count; ++i) {
            if (st->handles[i] == h) {
                st->handles[i] = st->handles[--st->active_count];
                st->handles[st->active_count] = 0u;
                return;
            }
        }
    }
}

// A2DP ACL throughput pacing check: verifies both FIFO headroom and minimum burst interval.
static inline int bt_a2dp_acl_can_burst(uint32_t free_bytes, uint32_t pending_bytes, uint32_t pkt_len,
                                        uint64_t now_ms, uint64_t last_burst_ms, uint32_t min_interval_ms) {
    if (!bt_acl_has_tx_headroom(free_bytes, pending_bytes, pkt_len)) return 0;
    if (min_interval_ms == 0u || last_burst_ms == 0u) return 1;
    return (now_ms >= last_burst_ms && (now_ms - last_burst_ms) >= min_interval_ms) ? 1 : 0;
}

// Opt-in gated IBS idle SLEEP_IND (0xFE): stays awake unless suspended OR (ibs_sleep_enabled &&
// zero active ACL/SCO traffic && idle timeout elapsed). Defaults to BT_IBS_SAFE_IDLE_SLEEP_MS (5000 ms).
static inline int bt_ibs_should_send_sleep_gated(const struct bt_ibs_sm *sm, int active, int suspended,
                                                 int ibs_sleep_enabled, int sco_active, int acl_active,
                                                 int tx_pending, int between_pkts,
                                                 uint64_t now_ms, uint32_t idle_ms) {
    if (!sm || !active || tx_pending || !between_pkts) return 0;
    if (suspended) {
        return bt_ibs_should_send_sleep(sm, active, tx_pending, between_pkts, now_ms, 1u);
    }
    if (!ibs_sleep_enabled || sco_active || acl_active) return 0;
    if (idle_ms == 0u) idle_ms = BT_IBS_SAFE_IDLE_SLEEP_MS;
    return bt_ibs_should_send_sleep(sm, active, tx_pending, between_pkts, now_ms, idle_ms);
}

// Active ACL connection handle tracker (HCI_EV_CONN_COMPLETE 0x03, HCI_EV_DISCONN_COMPLETE 0x05).
#define BT_HCI_EVT_CONN_COMPLETE       0x03u
#define BT_ACL_MAX_HANDLES             8u

struct bt_acl_state {
    uint8_t  active_count;
    uint16_t handles[BT_ACL_MAX_HANDLES];
};

static inline void bt_acl_init(struct bt_acl_state *st) {
    if (!st) return;
    st->active_count = 0u;
    for (unsigned i = 0u; i < BT_ACL_MAX_HANDLES; ++i) st->handles[i] = 0u;
}

static inline int bt_acl_has_active(const struct bt_acl_state *st) {
    return (st && st->active_count > 0u) ? 1 : 0;
}

static inline void bt_acl_on_evt(struct bt_acl_state *st, const uint8_t *evt, size_t len) {
    if (!st || !evt || len < 5u) return;
    uint8_t code = evt[0];
    if (code == BT_HCI_EVT_CONN_COMPLETE && evt[2] == 0x00u) {
        uint16_t h = (uint16_t)(((uint16_t)evt[3] | ((uint16_t)evt[4] << 8)) & 0x0FFFu);
        for (unsigned i = 0u; i < st->active_count; ++i) {
            if (st->handles[i] == h) return;
        }
        if (st->active_count < BT_ACL_MAX_HANDLES) {
            st->handles[st->active_count++] = h;
        }
    } else if (code == BT_HCI_EVT_DISCONN_COMPLETE && evt[2] == 0x00u) {
        uint16_t h = (uint16_t)(((uint16_t)evt[3] | ((uint16_t)evt[4] << 8)) & 0x0FFFu);
        for (unsigned i = 0u; i < st->active_count; ++i) {
            if (st->handles[i] == h) {
                st->handles[i] = st->handles[--st->active_count];
                st->handles[st->active_count] = 0u;
                return;
            }
        }
    }
}

#endif
