// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's Qualcomm QCA6390 Bluetooth controller on QUPv3 wrapper 0 SE6 (uart6),
// plus macOS 27.3 (26C5035r) IOSerialFamily IORS232SerialStreamSync HCI H4 serial transport (/dev/cu.BLTH).
//
// Boot argument `pipa-bt=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of GCC wrap0/s6 clocks, TLMM pins 16..21 (NORTH), and GENI SE6 firmware revision/status
//   2  vote GCC wrap0 + s6 clocks, mux GPIO 16..19 to qup6, initialize GENI SE6 (CGC/IO/IRQ_EN/packing),
//      configure 115200 8N1 HS-UART, and run GENI loopback self-test
//   3  pulse BT_EN (GPIO 21 LOW 100 ms -> HIGH 300 ms), send H4 HCI_Reset + QCA EDL_PATCH_VER_REQ (0xFC00/0x19),
//      decode QCA6390 soc_id / rom_ver / patch_ver
//   4  download weak-linked QCA6390 rampatch (htbtfw20.tlv) and NVM (htnv20.bin) if embedded, switch to
//      high-speed operating baud (3.0 Mbps from 48 MHz s6 RCG), send post-download HCI_Reset, publish IOKit
//      `PipaBluetooth` service, and on macOS 27.3 (PIPA_BT_HAVE_MACOS27_SERIAL_ABI) publish
//      `PipaBluetoothSerial` (IORS232SerialStreamSync, IOTTYBaseName="BLTH") so IOSerialBSDClient creates
//      /dev/cu.BLTH & /dev/tty.BLTH for bluetoothd.
//
// Safety:
//   - All MMIO polls and UART RX/TX loops are strictly bounded.
//   - Runs on a dedicated kernel thread from stage 3 onward so BT_EN power-up delays never stall boot.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOService.h>
#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
#include "OriginalSerialStreamABI.h"
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#endif
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include <sys/errno.h>
#include "PipaBluetoothTty.h"
#include "PipaWifiPcie.h"
extern "C" int qbt_transport_init(const struct qbt_transport_ops *) __attribute__((weak_import));
#include "BluetoothBoard.h"
#include "PipaBluetooth.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
extern kmod_info_t g_kernel_kmod_info;
kern_return_t OSKextLoadKextWithIdentifier(const char *identifier);
void pipa_bt_static_init(void) __asm__("__GLOBAL__sub_I_PipaBluetooth.cpp");
#endif
}

char pipa_bt_row[128];
volatile uint32_t pipa_bt_stage_req;
volatile uint32_t pipa_bt_stage_done;
volatile uint32_t pipa_bt_soc_ver;
volatile uint32_t pipa_bt_rom_ver;
volatile uint32_t pipa_bt_baud;
volatile uint32_t pipa_bt_serial_ready;
volatile uint32_t pipa_bt_tx_bytes;
volatile uint32_t pipa_bt_rx_bytes;
volatile int pipa_bt_error;

namespace {

constexpr uint32_t kPollLimit = 50000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct BtState {
    Region gccLow, gccVote, gccWrap0, gccCore0, tlmmNorth, se;
    IOLock *lock = nullptr;
    IOLock *serialLock = nullptr;
    bool uartReady = false;
    bool flowEnabled = true;
    unsigned rxBytesPerWord = 4;
    bool seInited = false;
    uint32_t fwRev = 0;
    uint32_t ifDisable = 0;
    uint32_t hwParam0 = 0;
    uint32_t txFifoDepth = 16u;
    uint32_t rxFifoDepth = 16u;
    uint32_t currentBaud = BT_INIT_BAUD;
    struct bt_qca_version ver = {};
    bool patchLoaded = false;
    bool nvmLoaded = false;
    bool controllerReady = false; // the reset after the NVM was answered at the operating baud rate
    uint32_t loopbackOk = 0;

    // Serial stream state & RX ring buffer (guarded by serialLock).
    struct bt_rx_ring rxRing = {};
    uint32_t serialState = 0;
    uint32_t serialDataRate = BT_OPER_BAUD * 2u;
    uint32_t serialDataSize = 16u; // 8 bits * 2
    uint32_t serialStopBits = 2u;  // 1 stop bit * 2
    uint32_t serialIntegrity = 1u; // PD_RS232_PARITY_NONE
    uint32_t serialFlowCtrl = BT_PD_RS232_A_CTS | BT_PD_RS232_A_RFR;
    uint32_t serialXon = 0x11u;
    uint32_t serialXoff = 0x13u;
    uint32_t serialLatency = 0u;
    bool rxThreadRunning = false;
};

BtState gBt;
PipaBluetooth *gService = nullptr;

bool mapRegion(uint64_t phys, uint64_t len, Region &out) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    out.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    out.va = out.keep ? static_cast<uintptr_t>(out.keep->getVirtualAddress()) : 0;
    return out.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t *>(base + reg);
}

inline void wr32(uintptr_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void updateRow(const char *note) {
    snprintf(pipa_bt_row, sizeof pipa_bt_row,
             "bt stg=%u/%u err=%d fw=%08x soc=%08x rom=%02x baud=%u ser=%u tx=%u rx=%u %s",
             pipa_bt_stage_done, pipa_bt_stage_req, pipa_bt_error,
             gBt.fwRev, gBt.ver.soc_ver, gBt.ver.fw_rom_ver,
             gBt.currentBaud, pipa_bt_serial_ready,
             pipa_bt_tx_bytes, pipa_bt_rx_bytes, note ? note : "");
}

int waitClkReady(uintptr_t base, uint32_t offset) {
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if ((rd32(base, offset) & BT_CBCR_CLK_OFF) == 0) return 0;
        IODelay(2);
    }
    return -10;
}

void geniStopSequencers(uintptr_t se) {
    wr32(se, BT_GENI_TX_WATERMARK, 0u);
    if (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE) {
        wr32(se, BT_GENI_M_CMD_CTRL, BT_GENI_M_CMD_CANCEL);
        for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE); ++i) {
            if (rd32(se, BT_GENI_M_IRQ_STATUS) & BT_GENI_M_CMD_CANCEL_DONE) break;
            IODelay(2);
        }
        if (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE) {
            wr32(se, BT_GENI_M_CMD_CTRL, BT_GENI_M_CMD_ABORT);
            for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE); ++i) {
                if (rd32(se, BT_GENI_M_IRQ_STATUS) & BT_GENI_M_CMD_ABORT_DONE) break;
                IODelay(2);
            }
        }
    }
    if (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE) {
        wr32(se, BT_GENI_S_CMD_CTRL, BT_GENI_S_CMD_CANCEL);
        for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE); ++i) {
            if (rd32(se, BT_GENI_S_IRQ_STATUS) & BT_GENI_S_CMD_CANCEL_DONE) break;
            IODelay(2);
        }
        if (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE) {
            wr32(se, BT_GENI_S_CMD_CTRL, BT_GENI_S_CMD_ABORT);
            for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE); ++i) {
                if (rd32(se, BT_GENI_S_IRQ_STATUS) & BT_GENI_S_CMD_ABORT_DONE) break;
                IODelay(2);
            }
        }
    }
    wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BT_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
}

void geniSeInit(uintptr_t se) {
    // Follow Linux geni_se_init() / GeniSpi.c sequence: enable internal CGCs, IO output drivers,
    // FIFO mode, and M/S IRQ status latches (with SE_IRQ_EN=0 for clean poll-only operation).
    wr32(se, BT_GENI_GSI_EVENT_EN, 0u);
    wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BT_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);

    uint32_t cgc = rd32(se, BT_GENI_CGC_CTRL);
    wr32(se, BT_GENI_CGC_CTRL, cgc | BT_GENI_DEFAULT_CGC_EN);
    uint32_t dcfg = rd32(se, BT_GENI_DMA_GENERAL_CFG);
    wr32(se, BT_GENI_DMA_GENERAL_CFG, dcfg | BT_GENI_DMA_CGC_DEFAULT);

    wr32(se, BT_GENI_OUTPUT_CTRL, BT_GENI_DEFAULT_IO_CTRL);
    wr32(se, BT_GENI_FORCE_DEFAULT, BT_GENI_FORCE_DEF_BIT);
    wr32(se, BT_GENI_DFS_IF_CFG, 0u);
    wr32(se, BT_GENI_DMA_MODE_EN, rd32(se, BT_GENI_DMA_MODE_EN) & ~1u);

    gBt.hwParam0 = rd32(se, BT_GENI_HW_PARAM_0);
    gBt.ifDisable = rd32(se, BT_GENI_IF_DISABLE_RO);
    uint32_t hwParam1 = rd32(se, BT_GENI_HW_PARAM_1);
    uint32_t txDepth = (gBt.hwParam0 >> 16) & 0x3Fu;
    uint32_t rxDepth = (hwParam1 >> 16) & 0x3Fu;
    gBt.txFifoDepth = (txDepth >= 4u) ? txDepth : 16u;
    gBt.rxFifoDepth = (rxDepth >= 4u) ? rxDepth : 16u;

    // Enable M/S status bits so M_IRQ_STATUS/S_IRQ_STATUS latch CMD_DONE and RX_LAST,
    // while keeping SE_IRQ_EN=0 so no unhandled interrupt is forwarded to the GIC.
    wr32(se, BT_GENI_M_IRQ_EN, BT_GENI_M_IRQ_POLL_MASK);
    wr32(se, BT_GENI_S_IRQ_EN, BT_GENI_S_IRQ_POLL_MASK);
    wr32(se, BT_GENI_SE_IRQ_EN, 0u);
    gBt.seInited = true;
}

int programS6Rcg(unsigned freqIdx) {
    if (freqIdx >= BT_S6_FREQ_COUNT || !gBt.gccWrap0.va || !gBt.gccVote.va) return -13;
    const struct bt_rcg_freq &f = kBtS6FreqTable[freqIdx];

    // Ensure GPLL0 is voted and locked when the chosen frequency uses GPLL0 main/even.
    if (f.src_sel != BT_SRC_TCXO) {
        uint32_t gpllVote = rd32(gBt.gccVote.va, BT_GCC_GPLL0_ENABLE & 0xFFFu);
        if ((gpllVote & 1u) == 0u) {
            wr32(gBt.gccVote.va, BT_GCC_GPLL0_ENABLE & 0xFFFu, gpllVote | 1u);
        }
        if (gBt.gccLow.va) {
            for (uint32_t i = 0; i < kPollLimit; ++i) {
                if (rd32(gBt.gccLow.va, BT_GCC_GPLL0_MODE) & (1u << 31)) break;
                IODelay(2);
            }
        }
    }

    uint32_t rcgOff = BT_S6_RCG & 0xFFFu;
    if (f.n != 0u) {
        wr32(gBt.gccWrap0.va, rcgOff + BT_RCG_M, bt_rcg_m_reg(f.m));
        wr32(gBt.gccWrap0.va, rcgOff + BT_RCG_N, bt_rcg_n_reg(f.m, f.n));
        wr32(gBt.gccWrap0.va, rcgOff + BT_RCG_D, bt_rcg_d_reg(f.n));
    }
    wr32(gBt.gccWrap0.va, rcgOff + BT_RCG_CFG, bt_rcg_cfg(f.src_sel, f.pre_div, f.n));
    wr32(gBt.gccWrap0.va, rcgOff + BT_RCG_CMD, BT_RCG_CMD_UPDATE);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if ((rd32(gBt.gccWrap0.va, rcgOff + BT_RCG_CMD) & BT_RCG_CMD_UPDATE) == 0u) {
            return 0;
        }
        IODelay(2);
    }
    return -14;
}

int geniUartConfigure(uintptr_t se, uint32_t baud, bool flowControl, bool loopback, bool byteRx = false) {
    uint64_t freqs[BT_S6_FREQ_COUNT];
    for (unsigned i = 0; i < BT_S6_FREQ_COUNT; ++i) freqs[i] = kBtS6FreqTable[i].freq_hz;

    struct bt_uart_clock_choice clk = {};
    // On SM8250 QUPv3 (GENI 2.5), UART oversampling is 16.
    if (bt_choose_uart_clock(freqs, BT_S6_FREQ_COUNT, BT_UART_OVERSAMPLING_V2, baud, &clk) != 0) {
        return -12;
    }

    if (!gBt.seInited) {
        geniSeInit(se);
    }
    geniStopSequencers(se);

    int rcgRc = programS6Rcg(clk.level);
    if (rcgRc != 0) return rcgRc;

    // 4 bytes per FIFO word, 8 bits per character, LSB-first (qcom_geni_serial.c / geni_se_config_packing).
    uint32_t pack0 = 0u, pack1 = 0u;
    (void)bt_geni_pack_cfg(8u, 4u, 0, &pack0, &pack1);
    wr32(se, BT_GENI_DMA_MODE_EN, 0u);
    wr32(se, BT_GENI_BYTE_GRAN, 0u);
    wr32(se, BT_GENI_TX_PACKING_CFG0, pack0);
    wr32(se, BT_GENI_TX_PACKING_CFG1, pack1);
    gBt.rxBytesPerWord = byteRx ? 1u : 4u;
    if (byteRx) (void)bt_geni_pack_cfg(8u, 1u, 0, &pack0, &pack1);
    wr32(se, BT_GENI_RX_PACKING_CFG0, pack0);
    wr32(se, BT_GENI_RX_PACKING_CFG1, pack1);

    wr32(se, BT_UART_TX_WORD_LEN, 8u);
    wr32(se, BT_UART_RX_WORD_LEN, 8u);
    wr32(se, BT_UART_TX_STOP_BIT_LEN, BT_UART_STOP_1BIT);
    wr32(se, BT_UART_TX_PARITY_CFG, 0u);
    wr32(se, BT_UART_RX_PARITY_CFG, 0u);
    wr32(se, BT_UART_TX_TRANS_CFG, flowControl ? 0u : BT_UART_CTS_MASK);
    wr32(se, BT_UART_RX_TRANS_CFG, 0u);
    wr32(se, BT_UART_RX_STALE_CNT, 16u * 10u);
    wr32(se, BT_UART_LOOPBACK_CFG, loopback ? BT_UART_LOOPBACK_BOTH : 0u);
    wr32(se, BT_GENI_TX_WATERMARK, 0u);
    wr32(se, BT_GENI_RX_WATERMARK, 1u);
    // One character per word: half the FIFO stays free for what the controller still sends after RTS goes up.
    uint32_t rfrWm = byteRx ? ((gBt.rxFifoDepth >= 8u) ? gBt.rxFifoDepth / 2u : 8u)
                            : (gBt.rxFifoDepth > 4u) ? (gBt.rxFifoDepth - 2u) : 12u;
    wr32(se, BT_GENI_RX_RFR_WM, rfrWm);
    wr32(se, BT_UART_MANUAL_RFR, 0u); // hardware-controlled RFR/RTS

    // Plain RCG mode: disable DFS, select clock slot 0, and apply the exact GENI clock divider.
    wr32(se, BT_GENI_DFS_IF_CFG, 0u);
    wr32(se, BT_GENI_CLK_SEL, 0u);
    wr32(se, BT_GENI_SER_M_CLK_CFG, bt_geni_clk_cfg(clk.div));
    wr32(se, BT_GENI_SER_S_CLK_CFG, bt_geni_clk_cfg(clk.div));

    // Re-arm M/S status latches and clear stale IRQs before launching RX sequencer.
    wr32(se, BT_GENI_M_IRQ_EN, BT_GENI_M_IRQ_POLL_MASK);
    wr32(se, BT_GENI_S_IRQ_EN, BT_GENI_S_IRQ_POLL_MASK);
    wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BT_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);

    // Start continuous RX secondary sequencer.
    wr32(se, BT_GENI_S_CMD0, BT_UART_START_RX_CMD);
    gBt.currentBaud = baud;
    gBt.flowEnabled = flowControl;
    pipa_bt_baud = baud;
    return 0;
}

int uartWriteLocked(const uint8_t *data, size_t len) {
    if (!gBt.se.va || !data || len == 0) return -20;
    uintptr_t se = gBt.se.va;

    size_t totalSent = 0;
    while (totalSent < len) {
        size_t chunkLen = len - totalSent;
        if (chunkLen > BT_GENI_MAX_TX_CHUNK) chunkLen = BT_GENI_MAX_TX_CHUNK;

        // Ensure previous M_CMD has finished before issuing a new TX command.
        for (uint32_t i = 0; i < kPollLimit && (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE); ++i) {
            IODelay(2);
        }
        if (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE) return -23;

        wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
        wr32(se, BT_UART_TX_TRANS_LEN, static_cast<uint32_t>(chunkLen));
        wr32(se, BT_GENI_M_CMD0, BT_UART_START_TX_CMD);

        size_t sent = 0;
        uint32_t txLimit = (gBt.txFifoDepth > 2u) ? (gBt.txFifoDepth - 2u) : 14u;
        while (sent < chunkLen) {
            uint32_t word = 0;
            size_t n = (chunkLen - sent >= 4u) ? 4u : (chunkLen - sent);
            for (size_t i = 0; i < n; ++i) {
                word |= static_cast<uint32_t>(data[totalSent + sent + i]) << (8u * i);
            }
            uint32_t spins = 0;
            while ((rd32(se, BT_GENI_TX_FIFO_STATUS) & 0x0FFFFFFFu) >= txLimit) {
                if (++spins > kPollLimit) return -21;
                IODelay(2);
            }
            wr32(se, BT_GENI_TX_FIFO0, word);
            sent += n;
        }

        bool done = false;
        for (uint32_t i = 0; i < kPollLimit; ++i) {
            uint32_t irq = rd32(se, BT_GENI_M_IRQ_STATUS);
            if (irq & BT_GENI_M_CMD_DONE) {
                wr32(se, BT_GENI_M_IRQ_CLEAR, irq);
                done = true;
                break;
            }
            if (irq & BT_GENI_M_ERRORS) {
                wr32(se, BT_GENI_M_IRQ_CLEAR, irq);
                return -24;
            }
            IODelay(5);
        }
        if (!done) return -22;
        totalSent += chunkLen;
    }
    return 0;
}

struct VersionRxTrace {
    struct Sample {
        uint32_t fifo;
        uint32_t irq;
    };
    Sample samples[8];
    unsigned count;
};

// Non-blocking drain of all currently available bytes from the GENI SE6 RX FIFO.
size_t uartDrainRxNowLocked(uint8_t *buf, size_t cap, VersionRxTrace *trace = nullptr) {
    if (!gBt.se.va || !buf || cap == 0) return 0u;
    uintptr_t se = gBt.se.va;
    size_t got = 0u;

    for (unsigned pass = 0; pass < 8u && got < cap; ++pass) {
        uint32_t rxStat = rd32(se, BT_GENI_RX_FIFO_STATUS);
        uint32_t wc = rxStat & BT_GENI_RX_WC_MASK;
        uint32_t lastValid = (rxStat >> BT_GENI_RX_LAST_VALID_SHIFT) & 0x7u;
        bool hasLast = (rxStat & BT_GENI_RX_LAST_BIT) != 0;
        if (wc == 0u) break;
        if (trace && trace->count < sizeof trace->samples / sizeof trace->samples[0]) {
            trace->samples[trace->count++] = {rxStat, rd32(se, BT_GENI_S_IRQ_STATUS)};
        }

        for (uint32_t w = 0; w < wc && got < cap; ++w) {
            uint32_t word = rd32(se, BT_GENI_RX_FIFO0);
            unsigned nbytes = gBt.rxBytesPerWord;
            if (hasLast && (w + 1u == wc) && lastValid > 0u && lastValid < nbytes) {
                nbytes = lastValid;
            }
            for (uint32_t b = 0; b < nbytes && got < cap; ++b) {
                buf[got++] = static_cast<uint8_t>((word >> (8u * b)) & 0xFFu);
            }
        }
        wr32(se, BT_GENI_S_IRQ_CLEAR, BT_GENI_S_RX_LAST_IRQ | BT_GENI_S_RX_WM_IRQ);
    }
    return got;
}

int uartReadLocked(uint8_t *buf, size_t cap, unsigned timeoutMs, VersionRxTrace *trace = nullptr) {
    if (!gBt.se.va || !buf || cap == 0) return -20;
    uintptr_t se = gBt.se.va;
    size_t got = 0;
    unsigned elapsedUs = 0;
    const unsigned limitUs = timeoutMs * 1000u;

    while (got < cap && elapsedUs < limitUs) {
        size_t n = uartDrainRxNowLocked(buf + got, cap - got, trace);
        if (n > 0u) {
            got += n;
            continue;
        }
        if (got > 0u && (rd32(se, BT_GENI_S_IRQ_STATUS) & BT_GENI_S_RX_LAST_IRQ)) {
            wr32(se, BT_GENI_S_IRQ_CLEAR, BT_GENI_S_RX_LAST_IRQ | BT_GENI_S_RX_WM_IRQ);
            break;
        }
        IODelay(50);
        elapsedUs += 50u;
    }
    return static_cast<int>(got);
}

void setBtEnableGpio(bool high) {
    uint32_t ctlOff = BT_GPIO_BT_EN * BT_GPIO_STRIDE;
    uint32_t cfg = bt_pin_cfg(BT_FUNC_GPIO, BT_DRIVE_16MA, BT_PULL_UP, 1u);
    wr32(gBt.tlmmNorth.va, ctlOff, cfg);
    wr32(gBt.tlmmNorth.va, ctlOff + 4u, high ? 2u : 0u);
}

int runLoopbackSelfTest(void) {
    static const uint8_t pattern[4] = {0x5Au, 0xA5u, 0x3Cu, 0xC3u};
    uint8_t rx[4] = {0};
    int rc = geniUartConfigure(gBt.se.va, BT_INIT_BAUD, false, true);
    if (rc) return rc;
    rc = uartWriteLocked(pattern, sizeof pattern);
    if (rc) {
        IOLog("PipaBluetooth: loopback tx err=%d status=%08x mirq=%08x men=%08x txfs=%08x ifdis=%08x hwp0=%08x\n",
              rc, rd32(gBt.se.va, BT_GENI_STATUS), rd32(gBt.se.va, BT_GENI_M_IRQ_STATUS),
              rd32(gBt.se.va, BT_GENI_M_IRQ_EN), rd32(gBt.se.va, BT_GENI_TX_FIFO_STATUS),
              gBt.ifDisable, gBt.hwParam0);
        return rc;
    }
    int got = uartReadLocked(rx, sizeof rx, 200u);
    if (got != 4) {
        IOLog("PipaBluetooth: loopback rx short got=%d status=%08x sirq=%08x rxfs=%08x\n",
              got, rd32(gBt.se.va, BT_GENI_STATUS), rd32(gBt.se.va, BT_GENI_S_IRQ_STATUS),
              rd32(gBt.se.va, BT_GENI_RX_FIFO_STATUS));
        return -25;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (rx[i] != pattern[i]) return -26;
    }
    gBt.loopbackOk = 1u;
    return 0;
}

void logHexBytes(const char *tag, const uint8_t *buf, int len) {
    char hex[100];
    int n = (len < 0) ? 0 : (len > 32 ? 32 : len);
    size_t pos = 0;
    hex[0] = '\0';
    for (int i = 0; i < n && pos + 4u < sizeof hex; ++i) {
        int w = snprintf(hex + pos, sizeof hex - pos, "%s%02x", i ? " " : "", buf[i]);
        if (w <= 0) break;
        pos += static_cast<size_t>(w);
    }
    IOLog("PipaBluetooth: %s (%d B): %s\n", tag, len, hex);
}

int downloadTlvBlobLocked(const uint8_t *blob, size_t size, const char *tag) {
    struct bt_qca_tlv_info info = {};
    if (bt_parse_qca_tlv_header(blob, size, &info) != 0) {
        IOLog("PipaBluetooth: %s TLV header invalid (size=%zu)\n", tag, size);
        return -35;
    }
    uint8_t cmdBuf[BT_QCA_MAX_TLV_SEG + 8u];
    uint8_t rxBuf[64];
    size_t offset = 0;
    uint32_t segIdx = 0;
    while (offset < size) {
        uint8_t segLen = static_cast<uint8_t>((size - offset > BT_QCA_MAX_TLV_SEG)
                                                  ? BT_QCA_MAX_TLV_SEG
                                                  : (size - offset));
        size_t pktLen = bt_build_qca_tlv_seg_cmd(cmdBuf, sizeof cmdBuf, blob + offset, segLen);
        if (!pktLen) return -36;
        int rc = uartWriteLocked(cmdBuf, pktLen);
        if (rc) {
            IOLog("PipaBluetooth: %s seg %u/%u tx err=%d\n", tag, segIdx, info.segments, rc);
            return rc;
        }
        if (bt_qca_seg_expects_ack(info.download_mode, segIdx, info.segments)) {
            unsigned waitMs = (segIdx + 1u >= info.segments) ? 2000u : 250u;
            int got = uartReadLocked(rxBuf, sizeof rxBuf, waitMs);
            if (got < 4) {
                IOLog("PipaBluetooth: %s seg %u/%u ack timeout (got=%d mode=%u)\n",
                      tag, segIdx, info.segments, got, info.download_mode);
                return -37;
            }
        } else {
            // download_mode == 3 (SKIP_EVT_VSE_CC): controller skips intermediate ACKs; drain any unsolicited bytes.
            (void)uartDrainRxNowLocked(rxBuf, sizeof rxBuf);
            IODelay(150);
        }
        offset += segLen;
        segIdx++;
    }
    IOLog("PipaBluetooth: downloaded %s (%u bytes, %u segments, mode=%u)\n",
          tag, info.total_len, info.segments, info.download_mode);
    return 0;
}

int mapHardware(void) {
    if (!mapRegion(BT_GCC_BASE, 0x1000, gBt.gccLow)) return -1;
    if (!mapRegion(BT_GCC_BASE + (BT_GCC_VOTE_ENABLE & ~0xFFFu), 0x1000, gBt.gccVote)) return -2;
    if (!mapRegion(BT_GCC_BASE + 0x17000ULL, 0x1000, gBt.gccWrap0)) return -3;
    if (!mapRegion(BT_GCC_BASE + 0x23000ULL, 0x1000, gBt.gccCore0)) return -4;
    if (!mapRegion(BT_TLMM_BASE + BT_TILE_NORTH, 0x20000ULL, gBt.tlmmNorth)) return -5;
    if (!mapRegion(BT_SE_BASE, BT_SE_SIZE, gBt.se)) return -6;
    return 0;
}

#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
// Drain hardware UART RX FIFO into gBt.rxRing and wake IOSerialBSDClient::rxFunc waiters.
void drainUartIntoRing(void) {
    if (!gBt.lock || !gBt.serialLock || !gBt.uartReady) return;
    uint8_t tmp[256];
    IOLockLock(gBt.lock);
    size_t got = uartDrainRxNowLocked(tmp, sizeof tmp);
    IOLockUnlock(gBt.lock);
    if (got == 0u) return;

    IOLockLock(gBt.serialLock);
    uint32_t pushed = bt_rx_ring_push(&gBt.rxRing, tmp, static_cast<uint32_t>(got));
    if (pushed > 0u) {
        gBt.serialState = bt_serial_update_rx_state(gBt.serialState, bt_rx_ring_count(&gBt.rxRing));
        IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
    }
    IOLockUnlock(gBt.serialLock);
}

void btRxPollThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    for (;;) {
        IOLockLock(gBt.serialLock);
        bool keepGoing = (gBt.serialState & BT_PD_S_ACQUIRED) != 0u;
        if (!keepGoing) {
            gBt.rxThreadRunning = false;
            IOLockUnlock(gBt.serialLock);
            return;
        }
        IOLockUnlock(gBt.serialLock);

        drainUartIntoRing();
        IOSleep(2u);
    }
}
#endif

} // namespace

#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
// Real macOS 27.3 (26C5035r) IOSerialFamily::IORS232SerialStreamSync subclass.
// Publishing this service with IOTTYBaseName="BLTH" and IOTTYSuffix="" causes
// IOSerialBSDClient to attach automatically and expose /dev/cu.BLTH & /dev/tty.BLTH
// for macOS bluetoothd HCI H4 transport.
class PipaBluetoothSerial : public IORS232SerialStreamSync {
    OSDeclareDefaultStructors(PipaBluetoothSerial)

public:
    bool attach(IOService *provider) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    IOReturn acquirePort(bool sleep) override;
    IOReturn releasePort() override;
    IOReturn setState(UInt32 state, UInt32 mask) override;
    UInt32 getState() override;
    IOReturn watchState(UInt32 *state, UInt32 mask) override;
    UInt32 nextEvent() override;
    IOReturn executeEvent(UInt32 event, UInt32 data) override;
    IOReturn requestEvent(UInt32 event, UInt32 *data) override;
    IOReturn enqueueEvent(UInt32 event, UInt32 data, bool sleep) override;
    IOReturn dequeueEvent(UInt32 *event, UInt32 *data, bool sleep) override;
    IOReturn enqueueData(UInt8 *buffer, UInt32 size, UInt32 *count, bool sleep) override;
    IOReturn dequeueData(UInt8 *buffer, UInt32 size, UInt32 *count, UInt32 min) override;
};

OSDefineMetaClassAndStructors(PipaBluetoothSerial, IORS232SerialStreamSync)

namespace {
PipaBluetoothSerial *gSerial = nullptr;
} // namespace

bool PipaBluetoothSerial::attach(IOService *provider) {
    // Bypass IOSerialStreamSync::attach()'s IOSerialDriverSync cast (same pattern as IOUserSerial).
    return IOService::attach(provider);
}

bool PipaBluetoothSerial::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaBluetoothSerial");
    // Properties read by IOSerialBSDClient::createDevNodes() -> /dev/cu.BLTH & /dev/tty.BLTH.
    setProperty("IOTTYBaseName", "BLTH");
    setProperty("IOTTYSuffix", "");
    setProperty("IOTTYDevice", "BLTH");
    setProperty("IOSerialBSDClientType", "IORS232SerialStream");
    setProperty("Transport", "UART");
    setProperty("Protocol", "H4");
    setProperty("BaudRate", static_cast<uint64_t>(gBt.currentBaud), 32);
    setProperty("VendorID", 0x05C6ULL, 32);  // Qualcomm
    setProperty("ProductID", 0x6390ULL, 32); // QCA6390
    setProperty("IOBuiltin", kOSBooleanTrue);
    static const uint8_t kBtAddr[6] = {0x02u, 0x50u, 0x49u, 0x50u, 0x41u, 0xB7u};
    if (OSData *addrData = OSData::withBytes(kBtAddr, sizeof kBtAddr)) {
        setProperty("local-mac-address", addrData);
        addrData->release();
    }
    registerService();
    return true;
}

void PipaBluetoothSerial::stop(IOService *provider) {
    (void)releasePort();
    IOService::stop(provider);
}

void PipaBluetoothSerial::free() {
    IORS232SerialStreamSync::free();
}

IOReturn PipaBluetoothSerial::acquirePort(bool sleep) {
    (void)sleep;
    if (!gBt.serialLock || !gBt.uartReady) return kIOReturnNotReady;

    IOLockLock(gBt.serialLock);
    if (gBt.serialState & BT_PD_S_ACQUIRED) {
        IOLockUnlock(gBt.serialLock);
        return kIOReturnExclusiveAccess;
    }
    bt_rx_ring_reset(&gBt.rxRing);
    gBt.serialDataRate = gBt.currentBaud * 2u;
    gBt.serialState = BT_PD_S_ACQUIRED | BT_PD_S_ACTIVE |
                      BT_PD_S_TX_ENABLE | BT_PD_S_RX_ENABLE |
                      BT_PD_S_TXQ_EMPTY | BT_PD_S_TXQ_LOW_WATER |
                      BT_PD_S_RXQ_EMPTY | BT_PD_S_RXQ_LOW_WATER |
                      BT_PD_RS232_S_CTS | BT_PD_RS232_S_DSR |
                      BT_PD_RS232_S_CAR | BT_PD_RS232_S_RTS | BT_PD_RS232_S_DTR;
    bool needThread = !gBt.rxThreadRunning;
    if (needThread) gBt.rxThreadRunning = true;
    IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
    IOLockUnlock(gBt.serialLock);

    if (needThread) {
        thread_t th = nullptr;
        if (kernel_thread_start(btRxPollThread, nullptr, &th) == KERN_SUCCESS) {
            thread_deallocate(th);
        } else {
            IOLockLock(gBt.serialLock);
            gBt.rxThreadRunning = false;
            IOLockUnlock(gBt.serialLock);
        }
    }
    IOLog("PipaBluetoothSerial: acquirePort (/dev/cu.BLTH active, baud=%u)\n", gBt.currentBaud);
    return kIOReturnSuccess;
}

IOReturn PipaBluetoothSerial::releasePort() {
    if (!gBt.serialLock) return kIOReturnSuccess;
    IOLockLock(gBt.serialLock);
    gBt.serialState &= ~(BT_PD_S_ACQUIRED | BT_PD_S_ACTIVE | BT_PD_S_RX_EVENT);
    bt_rx_ring_reset(&gBt.rxRing);
    IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
    IOLockUnlock(gBt.serialLock);
    IOLog("PipaBluetoothSerial: releasePort (tx=%u rx=%u)\n", pipa_bt_tx_bytes, pipa_bt_rx_bytes);
    return kIOReturnSuccess;
}

IOReturn PipaBluetoothSerial::setState(UInt32 state, UInt32 mask) {
    if (!gBt.serialLock) return kIOReturnNotReady;
    IOLockLock(gBt.serialLock);
    // Preserve hardware-owned status bits except explicit RX_EVENT acknowledgement from IOSerialBSDClient::rxFunc.
    uint32_t writable = BT_PD_S_RX_EVENT | BT_PD_S_TX_ENABLE | BT_PD_S_RX_ENABLE |
                        BT_PD_RS232_S_DTR | BT_PD_RS232_S_RTS;
    uint32_t effMask = mask & writable;
    uint32_t prev = gBt.serialState;
    gBt.serialState = (gBt.serialState & ~effMask) | (state & effMask);
    // If RX ring still has unread bytes, keep RX_EVENT asserted so rxFunc drains everything.
    if (bt_rx_ring_count(&gBt.rxRing) > 0u && !(effMask & BT_PD_S_RX_EVENT)) {
        gBt.serialState |= BT_PD_S_RX_EVENT;
    }
    if (gBt.serialState != prev) {
        IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
    }
    IOLockUnlock(gBt.serialLock);
    return kIOReturnSuccess;
}

UInt32 PipaBluetoothSerial::getState() {
    if (!gBt.serialLock) return 0u;
    drainUartIntoRing();
    IOLockLock(gBt.serialLock);
    gBt.serialState = bt_serial_update_rx_state(gBt.serialState, bt_rx_ring_count(&gBt.rxRing));
    UInt32 st = gBt.serialState;
    IOLockUnlock(gBt.serialLock);
    return st;
}

IOReturn PipaBluetoothSerial::watchState(UInt32 *state, UInt32 mask) {
    if (!state || !gBt.serialLock) return kIOReturnBadArgument;

    IOLockLock(gBt.serialLock);
    for (;;) {
        if ((gBt.serialState & BT_PD_S_ACQUIRED) == 0u) {
            *state = gBt.serialState;
            IOLockUnlock(gBt.serialLock);
            return kIOReturnOffline;
        }
        gBt.serialState = bt_serial_update_rx_state(gBt.serialState, bt_rx_ring_count(&gBt.rxRing));
        if (((*state ^ gBt.serialState) & mask) != 0u) {
            *state = gBt.serialState;
            IOLockUnlock(gBt.serialLock);
            return kIOReturnSuccess;
        }
        AbsoluteTime deadline;
        clock_interval_to_deadline(50u, kMillisecondScale, &deadline);
        int waitRc = IOLockSleepDeadline(gBt.serialLock, &gBt.serialState, deadline, THREAD_ABORTSAFE);
        if (waitRc == THREAD_INTERRUPTED) {
            *state = gBt.serialState;
            IOLockUnlock(gBt.serialLock);
            return kIOReturnAborted;
        }
    }
}

UInt32 PipaBluetoothSerial::nextEvent() {
    return BT_PD_E_EOQ;
}

IOReturn PipaBluetoothSerial::executeEvent(UInt32 event, UInt32 data) {
    if (!gBt.serialLock) return kIOReturnNotReady;
    switch (event) {
        case BT_PD_E_ACTIVE:
            IOLockLock(gBt.serialLock);
            if (data) gBt.serialState |= BT_PD_S_ACTIVE;
            else gBt.serialState &= ~BT_PD_S_ACTIVE;
            IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
            IOLockUnlock(gBt.serialLock);
            return kIOReturnSuccess;
        case BT_PD_E_DATA_RATE: {
            uint32_t reqBaud = data >> 1; // IOSerial passes half-bits/second
            IOLockLock(gBt.serialLock);
            gBt.serialDataRate = data;
            IOLockUnlock(gBt.serialLock);
            // Keep QCA6390 operating baud (3.0 Mbps) unless userspace explicitly requests a valid QCA UART baud.
            if (reqBaud >= 115200u && reqBaud != gBt.currentBaud && bt_qca_baud_code(reqBaud) >= 0 && gBt.lock && gBt.se.va) {
                IOLockLock(gBt.lock);
                (void)geniUartConfigure(gBt.se.va, reqBaud, gBt.flowEnabled, false);
                IOLockUnlock(gBt.lock);
            }
            return kIOReturnSuccess;
        }
        case BT_PD_E_FLOW_CONTROL: {
            bool flow = (data & (BT_PD_RS232_A_CTS | BT_PD_RS232_A_RFR)) != 0u;
            IOLockLock(gBt.serialLock);
            gBt.serialFlowCtrl = data;
            IOLockUnlock(gBt.serialLock);
            if (gBt.lock && gBt.se.va && flow != gBt.flowEnabled) {
                IOLockLock(gBt.lock);
                wr32(gBt.se.va, BT_UART_TX_TRANS_CFG, flow ? 0u : BT_UART_CTS_MASK);
                gBt.flowEnabled = flow;
                IOLockUnlock(gBt.lock);
            }
            return kIOReturnSuccess;
        }
        case BT_PD_E_RXQ_FLUSH: {
            uint8_t sink[128];
            if (gBt.lock && gBt.se.va) {
                IOLockLock(gBt.lock);
                (void)uartDrainRxNowLocked(sink, sizeof sink);
                IOLockUnlock(gBt.lock);
            }
            IOLockLock(gBt.serialLock);
            bt_rx_ring_reset(&gBt.rxRing);
            gBt.serialState = bt_serial_update_rx_state(gBt.serialState, 0u);
            IOLockWakeup(gBt.serialLock, &gBt.serialState, false);
            IOLockUnlock(gBt.serialLock);
            return kIOReturnSuccess;
        }
        case BT_PD_E_TXQ_FLUSH:
            return kIOReturnSuccess;
        case BT_PD_E_DATA_SIZE:
            gBt.serialDataSize = data;
            return kIOReturnSuccess;
        case BT_PD_E_DATA_INTEGRITY:
            gBt.serialIntegrity = data;
            return kIOReturnSuccess;
        case BT_PD_RS232_E_STOP_BITS:
            gBt.serialStopBits = data;
            return kIOReturnSuccess;
        case BT_PD_E_DATA_LATENCY:
            gBt.serialLatency = data;
            return kIOReturnSuccess;
        case BT_PD_RS232_E_XON_BYTE:
            gBt.serialXon = data & 0xFFu;
            return kIOReturnSuccess;
        case BT_PD_RS232_E_XOFF_BYTE:
            gBt.serialXoff = data & 0xFFu;
            return kIOReturnSuccess;
        case BT_PD_E_RXQ_SIZE:
        case BT_PD_E_TXQ_SIZE:
        case BT_PD_E_RXQ_HIGH_WATER:
        case BT_PD_E_RXQ_LOW_WATER:
        case BT_PD_E_TXQ_HIGH_WATER:
        case BT_PD_E_TXQ_LOW_WATER:
        case BT_PD_RS232_E_LINE_BREAK:
        case BT_PD_E_DELAY:
            return kIOReturnSuccess;
        default:
            return kIOReturnSuccess;
    }
}

IOReturn PipaBluetoothSerial::requestEvent(UInt32 event, UInt32 *data) {
    if (!data) return kIOReturnBadArgument;
    switch (event) {
        case BT_PD_E_ACTIVE:         *data = (gBt.serialState & BT_PD_S_ACTIVE) ? 1u : 0u; break;
        case BT_PD_E_DATA_RATE:      *data = gBt.currentBaud * 2u; break;
        case BT_PD_E_DATA_SIZE:      *data = gBt.serialDataSize; break;
        case BT_PD_E_DATA_INTEGRITY: *data = gBt.serialIntegrity; break;
        case BT_PD_RS232_E_STOP_BITS:*data = gBt.serialStopBits; break;
        case BT_PD_E_FLOW_CONTROL:   *data = gBt.serialFlowCtrl; break;
        case BT_PD_E_RXQ_SIZE:       *data = BT_RX_RING_SIZE; break;
        case BT_PD_E_TXQ_SIZE:       *data = BT_GENI_MAX_TX_CHUNK; break;
        case BT_PD_E_DATA_LATENCY:   *data = gBt.serialLatency; break;
        case BT_PD_RS232_E_XON_BYTE: *data = gBt.serialXon; break;
        case BT_PD_RS232_E_XOFF_BYTE:*data = gBt.serialXoff; break;
        default:                     *data = 0u; break;
    }
    return kIOReturnSuccess;
}

IOReturn PipaBluetoothSerial::enqueueEvent(UInt32 event, UInt32 data, bool sleep) {
    (void)sleep;
    return executeEvent(event, data);
}

IOReturn PipaBluetoothSerial::dequeueEvent(UInt32 *event, UInt32 *data, bool sleep) {
    (void)sleep;
    if (event) *event = BT_PD_E_EOQ;
    if (data) *data = 0u;
    return kIOReturnSuccess;
}

IOReturn PipaBluetoothSerial::enqueueData(UInt8 *buffer, UInt32 size, UInt32 *count, bool sleep) {
    (void)sleep;
    if (count) *count = 0u;
    if (!buffer || !count) return kIOReturnBadArgument;
    if (size == 0u) return kIOReturnSuccess;
    if (!gBt.lock || !gBt.uartReady) return kIOReturnNotReady;

    IOLockLock(gBt.lock);
    int rc = uartWriteLocked(buffer, size);
    IOLockUnlock(gBt.lock);
    if (rc != 0) return kIOReturnIOError;

    *count = size;
    pipa_bt_tx_bytes = pipa_bt_tx_bytes + size;
    return kIOReturnSuccess;
}

IOReturn PipaBluetoothSerial::dequeueData(UInt8 *buffer, UInt32 size, UInt32 *count, UInt32 min) {
    if (count) *count = 0u;
    if (!buffer || !count || !gBt.serialLock) return kIOReturnBadArgument;
    if (size == 0u) return kIOReturnSuccess;
    if (min > size) min = size;

    UInt32 total = 0u;
    for (unsigned attempt = 0; attempt < 20u; ++attempt) {
        drainUartIntoRing();
        IOLockLock(gBt.serialLock);
        uint32_t popped = bt_rx_ring_pop(&gBt.rxRing, buffer + total, size - total);
        total += popped;
        gBt.serialState = bt_serial_update_rx_state(gBt.serialState, bt_rx_ring_count(&gBt.rxRing));
        bool active = (gBt.serialState & BT_PD_S_ACQUIRED) != 0u;
        if (total >= min || !active) {
            IOLockUnlock(gBt.serialLock);
            break;
        }
        AbsoluteTime deadline;
        clock_interval_to_deadline(5u, kMillisecondScale, &deadline);
        int waitRc = IOLockSleepDeadline(gBt.serialLock, &gBt.serialState, deadline, THREAD_ABORTSAFE);
        IOLockUnlock(gBt.serialLock);
        if (waitRc == THREAD_INTERRUPTED) break;
    }

    *count = total;
    if (total > 0u) pipa_bt_rx_bytes = pipa_bt_rx_bytes + total;
    return kIOReturnSuccess;
}
#endif // PIPA_BT_HAVE_MACOS27_SERIAL_ABI

namespace {

const uint8_t kBtAddressLe[6] = { 0xB7, 0x41, 0x50, 0x49, 0x50, 0x02 };

// What bluetoothd reads to choose its transport (as UniXNU-sheng package/BluetoothProbe.cpp address(), 632d260): a service named
// "bluetooth" with transport-encoding 1 (H4 on a serial line); without it the daemon assumes Apple's PCIe part and looks for that
// part's firmware. local-mac-address is in network order.
void publishRadio() {
    uint8_t address[6];
    for (unsigned i = 0; i < 6; ++i) address[i] = kBtAddressLe[5 - i];
    const uint32_t encoding = 1, speed = BT_OPER_BAUD;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        chosen->setProperty("mac-address-bluetooth0", address, sizeof address);
        chosen->release();
    }
    IOService *radio = new IOService, *provider = IOService::getPlatform();
    bool ok = radio && provider && radio->init();
    if (ok) {
        radio->setName("bluetooth");
        ok = radio->setProperty("device_type", "bluetooth") &&
             radio->setProperty("transport-encoding", const_cast<uint32_t *>(&encoding), sizeof encoding) &&
             radio->setProperty("transport-speed", const_cast<uint32_t *>(&speed), sizeof speed) &&
             radio->setProperty("local-mac-address", address, sizeof address) && radio->attach(provider);
    }
    if (ok) radio->registerService(); else if (radio) radio->release();
    IOLog("PipaBluetooth: radio service %s\n", ok ? "published" : "NOT published");
}

// Collect a command's reply until its Command Complete is there or the controller has been quiet for 500 ms.
int commandReplyLocked(uint8_t *rx, size_t cap, uint16_t opcode) {
    int got = 0;
    while (static_cast<size_t>(got) < cap) {
        const int n = uartReadLocked(rx + got, cap - static_cast<size_t>(got), 500u);
        if (n <= 0) break;
        got += n;
        if (bt_find_cmd_complete(rx, static_cast<size_t>(got), opcode) >= 0) break;
    }
    return got;
}

// The serial device /dev/cu.BLTH (PipaBluetoothTty.c): this thread owns the UART and moves the bytes of both directions.
volatile uint32_t gTtyWake, gTtyPower; // gTtyPower: 1 on requested, 2 off requested
volatile uint64_t gTtyRx, gTtyTx;
volatile uint32_t gTtyTxErrors;
void ttyWake(void *) {
    __atomic_store_n(&gTtyWake, 1u, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gTtyWake);
}
int ttyPower(void *, bool on) {
    __atomic_store_n(&gTtyPower, on ? 1u : 2u, __ATOMIC_RELEASE);
    ttyWake(nullptr);
    return 0;
}
// In-band sleep (BluetoothBoard.h): answer the controller's wake bytes, wake it before our first packet, and never tell it that we sleep,
// so it stays awake for what we send. [0] its wakes, [1] its sleeps, [2] its answers, [3] our wakes without an answer
volatile uint32_t gTtyIbs[4];
void btTtyThread(void *, int) {
    static uint8_t rx[512], tx[512];
    static bt_h4_walk rxWalk, txWalk;
    bool answerWake = false, hostAwake = false, askedWake = false;
    uint64_t wakeAt = 0;
    unsigned wakeTries = 0;
    size_t held = 0;
    unsigned quiet = 0;
    const int error = gBt.controllerReady ? 0 : EIO;
    qbt_transport_boot_result(error, "htbtfw20", gBt.currentBaud);
    for (;;) {
        if (__atomic_exchange_n(&gTtyPower, 0u, __ATOMIC_ACQ_REL)) // the controller stays on: a start answers what the bring-up gave
            qbt_transport_power_result(true, error, "htbtfw20", gBt.currentBaud);
        bool moved = false;
        IOLockLock(gBt.lock);
        const size_t got = held < sizeof rx ? uartDrainRxNowLocked(rx + held, sizeof rx - held) : 0u;
        IOLockUnlock(gBt.lock);
        unsigned saw = 0;
        held += bt_h4_pass(&rxWalk, rx + held, got, &saw);
        if (saw & BT_IBS_SAW_WAKE) {answerWake = true; gTtyIbs[0] = gTtyIbs[0] + 1u;}
        if (saw & BT_IBS_SAW_SLEEP) gTtyIbs[1] = gTtyIbs[1] + 1u;
        if (saw & BT_IBS_SAW_ACK) {
            gTtyIbs[2] = gTtyIbs[2] + 1u;
            if (!hostAwake) IOLog("PipaBluetooth: the controller answered our wake byte (try %u)\n", wakeTries);
            hostAwake = true;
        }
        if (answerWake && bt_h4_between(&txWalk)) {   // never inside a packet of ours
            const uint8_t ack = BT_IBS_WAKE_ACK;
            IOLockLock(gBt.lock);
            (void)uartWriteLocked(&ack, 1u);
            IOLockUnlock(gBt.lock);
            answerWake = false;
            moved = true;
        }
        if (!hostAwake && qbt_transport_tx_pending()) {
            uint64_t ns = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            if (!askedWake || ns - wakeAt > 20000000ull) {
                if (wakeTries == 10u) {
                    gTtyIbs[3] = gTtyIbs[3] + 1u;
                    IOLog("PipaBluetooth: no answer to our wake byte, sending anyway\n");
                    hostAwake = true;
                } else {
                    const uint8_t wake = BT_IBS_WAKE_IND;
                    IOLockLock(gBt.lock);
                    (void)uartWriteLocked(&wake, 1u);
                    IOLockUnlock(gBt.lock);
                    askedWake = true;
                    wakeAt = ns;
                    ++wakeTries;
                }
            }
        }
        gTtyRx = gTtyRx + got;
        if (held) {
            const uint32_t taken = qbt_transport_receive(rx, static_cast<uint32_t>(held));
            if (taken) {
                held -= taken;
                memmove(rx, rx + taken, held);
                moved = true;
            }
        }
        if (const uint32_t n = hostAwake ? qbt_transport_tx_take(tx, sizeof tx) : 0u) {
            (void)bt_h4_pass(&txWalk, tx, n, nullptr);
            IOLockLock(gBt.lock);
            const int rc = uartWriteLocked(tx, n);
            IOLockUnlock(gBt.lock);
            gTtyTx = gTtyTx + n;
            if (rc) {
                gTtyTxErrors = gTtyTxErrors + 1u;
                if (gTtyTxErrors <= 8u) IOLog("PipaBluetooth: UART write of %u bytes failed: %d\n", n, rc);
            }
            moved = true;
        }
        pipa_bt_rx_bytes = static_cast<uint32_t>(gTtyRx);
        pipa_bt_tx_bytes = static_cast<uint32_t>(gTtyTx);
        if (moved) { quiet = 0; continue; }
        // A packet's bytes come 3 us apart: stay for 200 us after the last one, then look once a millisecond (20 ms while nobody has it open).
        if (++quiet < 10u) { IODelay(20); continue; }
        uint64_t deadline;
        clock_interval_to_deadline(qbt_transport_active() ? 1u : 20u, kMillisecondScale, &deadline);
        assert_wait_deadline((event_t)&gTtyWake, THREAD_UNINT, deadline);
        if (__atomic_exchange_n(&gTtyWake, 0u, __ATOMIC_ACQ_REL)) clear_wait(current_thread(), THREAD_AWAKENED);
        thread_block(THREAD_CONTINUE_NULL);
    }
}

void btBringupThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    uint32_t stage = pipa_bt_stage_req;

    // Stage 3: power-cycle QCA6390 via BT_EN (GPIO 21), issue HCI_Reset and EDL_PATCH_VER_REQ.
    IOLockLock(gBt.lock);
    // Use one character per RX FIFO word during the low-speed version exchange.
    int rc = geniUartConfigure(gBt.se.va, BT_INIT_BAUD, true, false, true);
    if (rc) {
        IOLockUnlock(gBt.lock);
        pipa_bt_error = rc;
        updateRow("cfg-fail");
        return;
    }

    setBtEnableGpio(false);
    IOSleep(100);
    setBtEnableGpio(true);
    IOSleep(300); // QCA6390 ROM boot time (~100-300 ms)

    uint8_t cmd[16];
    uint8_t rx[64];
    size_t cmdLen = bt_build_hci_reset(cmd, sizeof cmd);
    rc = uartWriteLocked(cmd, cmdLen);
    int got = rc ? 0 : uartReadLocked(rx, sizeof rx, 600u);
    if (got <= 0) {
        // Fallback without CTS flow control in case CTS has not asserted yet.
        (void)geniUartConfigure(gBt.se.va, BT_INIT_BAUD, false, false, true);
        rc = uartWriteLocked(cmd, cmdLen);
        got = rc ? 0 : uartReadLocked(rx, sizeof rx, 600u);
    }
    if (got < 4) {
        IOLockUnlock(gBt.lock);
        pipa_bt_error = -30;
        updateRow("reset-timeout");
        IOLog("PipaBluetooth: HCI_Reset no reply (rc=%d got=%d)\n", rc, got);
        return;
    }

    // Drain any trailing bytes from HCI_Reset before sending EDL_PATCH_VER_REQ.
    (void)uartDrainRxNowLocked(rx, sizeof rx);

    VersionRxTrace versionRx = {};
    cmdLen = bt_build_qca_ver_req(cmd, sizeof cmd);
    rc = uartWriteLocked(cmd, cmdLen);
    got = rc ? 0 : uartReadLocked(rx, sizeof rx, 600u, &versionRx);
    int firstGot = got;
    int more = 0;
    bool versionReady = got > 0 && bt_parse_qca_ver_evt(rx, static_cast<size_t>(got), &gBt.ver) == 0;
    if (!rc && !versionReady && got > 0 && static_cast<size_t>(got) < sizeof rx) {
        // GENI can end a read before the whole HCI event arrives, even at 17 or more bytes.
        more = uartReadLocked(rx + got, sizeof rx - static_cast<size_t>(got), 300u, &versionRx);
        if (more > 0) {
            got += more;
            versionReady = bt_parse_qca_ver_evt(rx, static_cast<size_t>(got), &gBt.ver) == 0;
        }
    }
    IOLog("PipaBluetooth: version RX first=%d follow=%d fifo=%08x irq=%08x geni=%08x\n",
          firstGot, more, rd32(gBt.se.va, BT_GENI_RX_FIFO_STATUS),
          rd32(gBt.se.va, BT_GENI_S_IRQ_STATUS), rd32(gBt.se.va, BT_GENI_STATUS));
    for (unsigned i = 0; i < versionRx.count; ++i) {
        IOLog("PipaBluetooth: version RX sample %u fifo=%08x irq=%08x\n",
              i, versionRx.samples[i].fifo, versionRx.samples[i].irq);
    }
    logHexBytes("QCA ver rx", rx, got);
    if (!versionReady) {
        IOLockUnlock(gBt.lock);
        pipa_bt_error = -31;
        updateRow("ver-fail");
        IOLog("PipaBluetooth: QCA version reply invalid (got=%d)\n", got);
        return;
    }
    pipa_bt_soc_ver = gBt.ver.soc_ver;
    pipa_bt_rom_ver = gBt.ver.fw_rom_ver;
    gBt.uartReady = true;
    pipa_bt_stage_done = 3u;
    updateRow("qca-ver-ok");
    IOLog("PipaBluetooth: QCA6390 soc_ver=%08x rom=%02x patch=%04x (expect htbtfw%02x.tlv / htnv%02x.bin)\n",
          gBt.ver.soc_ver, gBt.ver.fw_rom_ver, gBt.ver.patch_ver, gBt.ver.fw_rom_ver, gBt.ver.fw_rom_ver);

    if (stage < 4u) {
        IOLockUnlock(gBt.lock);
        return;
    }

    // Stage 4: download embedded QCA6390 rampatch + NVM, switch to 3.0 Mbps, and publish IOKit + macOS serial transport.
    const uint8_t *patchFw = &pipa_bt_rampatch_fw != nullptr ? pipa_bt_rampatch_fw : nullptr;
    const uint8_t *nvmFw = &pipa_bt_nvm_fw != nullptr ? pipa_bt_nvm_fw : nullptr;
    size_t patchSize = patchFw && &pipa_bt_rampatch_size != nullptr ? pipa_bt_rampatch_size : 0u;
    size_t nvmFwSize = nvmFw && &pipa_bt_nvm_size != nullptr ? pipa_bt_nvm_size : 0u;
    if (patchSize <= 4u && &pipa_addon_firmware) {
        for (unsigned waited = 0; waited < 100u && !(patchFw = pipa_addon_firmware("htbtfw20.tlv", &patchSize)); ++waited) IOSleep(100);
        nvmFw = pipa_addon_firmware("htnv20.bin", &nvmFwSize);
        IOLog("PipaBluetooth: addon firmware: patch %zu bytes, NVM %zu bytes\n", patchSize, nvmFwSize);
    }
    if (gBt.ver.fw_rom_ver == 0x20u && patchFw && patchSize > 4u) {
        // Switch to operating baud before large TLV upload (Linux hci_qca.c qca_set_baudrate).
        (void)uartDrainRxNowLocked(rx, sizeof rx);
        cmdLen = bt_build_qca_set_baud(cmd, sizeof cmd, BT_OPER_BAUD);
        if (cmdLen && uartWriteLocked(cmd, cmdLen) == 0) {
            int baudGot = uartReadLocked(rx, sizeof rx, 250u);
            logHexBytes("QCA set_baud rx", rx, baudGot);
            IOSleep(25);
            // One character per RX word here as well: the polled FIFO can hold the ends of two packets, and the status register gives
            // the valid bytes of the last word only.
            if (geniUartConfigure(gBt.se.va, BT_OPER_BAUD, true, false, true) == 0) {
                if (downloadTlvBlobLocked(patchFw, patchSize, "rampatch") == 0) {
                    gBt.patchLoaded = true;
                }
            }
        }
        if (gBt.patchLoaded && nvmFw && nvmFwSize > 4u) {
            // Patch a mutable copy of htnv20.bin to disable QCA IBS sleep (tag 27 bit 0) for pure H4 mode.
            size_t nvmSize = nvmFwSize;
            uint8_t *nvmCopy = static_cast<uint8_t *>(IOMalloc(nvmSize));
            const uint8_t *nvmSrc = nvmFw;
            if (nvmCopy) {
                memcpy(nvmCopy, nvmFw, nvmSize);
                int ibsPatched = bt_patch_qca_nvm_disable_ibs(nvmCopy, nvmSize);
                uint8_t nvmBaud = 0;
                int uartPatched = bt_patch_qca_nvm_uart(nvmCopy, nvmSize, BT_OPER_BAUD, &nvmBaud);
                IOLog("PipaBluetooth: NVM IBS tag27 disable patched=%d, UART tag17 patched=%d (baud code %u -> %d)\n",
                      ibsPatched, uartPatched, nvmBaud, bt_qca_baud_code(BT_OPER_BAUD));
                nvmSrc = nvmCopy;
            }
            if (downloadTlvBlobLocked(nvmSrc, nvmSize, "nvm") == 0) {
                gBt.nvmLoaded = true;
                IOSleep(50);
                (void)uartDrainRxNowLocked(rx, sizeof rx);
                cmdLen = bt_build_hci_reset(cmd, sizeof cmd);
                (void)uartWriteLocked(cmd, cmdLen);
                int rstGot = commandReplyLocked(rx, sizeof rx, BT_HCI_OP_RESET);
                logHexBytes("post-NVM HCI_Reset rx", rx, rstGot);
                const int resetStatus = bt_find_cmd_complete(rx, rstGot > 0 ? static_cast<size_t>(rstGot) : 0u, BT_HCI_OP_RESET);
                IOLog("PipaBluetooth: post-NVM HCI_Reset %s (status %d)\n", resetStatus == 0 ? "ok" : "FAILED", resetStatus);
                if (resetStatus == 0) {
                    gBt.controllerReady = true;
                    const uint8_t quiet[2] = { 0x14u, 0x00u };
                    cmdLen = bt_build_hci_cmd(cmd, sizeof cmd, BT_QCA_OP_DISABLE_LOG, quiet, sizeof quiet);
                    (void)uartWriteLocked(cmd, cmdLen);
                    rstGot = commandReplyLocked(rx, sizeof rx, BT_QCA_OP_DISABLE_LOG);
                    logHexBytes("disable logging rx", rx, rstGot);
                    // The NVM's address is a placeholder; give the controller the one PipaBluetooth publishes (low byte first).
                    cmdLen = bt_build_hci_cmd(cmd, sizeof cmd, BT_QCA_OP_WRITE_BDADDR, kBtAddressLe, sizeof kBtAddressLe);
                    (void)uartWriteLocked(cmd, cmdLen);
                    rstGot = uartReadLocked(rx, sizeof rx, 500u);
                    logHexBytes("write address rx", rx, rstGot);
                    IOSleep(20);
                    (void)uartDrainRxNowLocked(rx, sizeof rx);
                    cmdLen = bt_build_hci_cmd(cmd, sizeof cmd, 0x1009u /* Read_BD_ADDR */, nullptr, 0u);
                    (void)uartWriteLocked(cmd, cmdLen);
                    rstGot = commandReplyLocked(rx, sizeof rx, 0x1009u);
                    logHexBytes("read address rx", rx, rstGot);
                    cmdLen = bt_build_hci_cmd(cmd, sizeof cmd, 0x1001u /* Read_Local_Version */, nullptr, 0u);
                    (void)uartWriteLocked(cmd, cmdLen);
                    rstGot = commandReplyLocked(rx, sizeof rx, 0x1001u);
                    logHexBytes("local version rx", rx, rstGot);
                }
            }
            if (nvmCopy) IOFree(nvmCopy, nvmSize);
        }
    }
    IOLockUnlock(gBt.lock);

#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
    bool serialMetaOk = false;
    (void)OSKextLoadKextWithIdentifier("com.apple.iokit.IOSerialFamily");
    const OSSymbol *sym = OSSymbol::withCString("IORS232SerialStreamSync");
    const OSMetaClass *parentMeta = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
    OSSafeReleaseNULL(sym);
    if (parentMeta && parentMeta->getClassSize() == BT_MACOS27_SERIAL_CLASS_SIZE) {
        void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (modHandle) {
            pipa_bt_static_init();
            if (OSMetaClass::postModLoad(modHandle) == kIOReturnSuccess) {
                serialMetaOk = true;
            }
        }
    } else {
        IOLog("PipaBluetooth: IORS232SerialStreamSync missing or size mismatch (%u)\n",
              parentMeta ? static_cast<unsigned>(parentMeta->getClassSize()) : 0u);
    }
    if (!serialMetaOk) {
        pipa_bt_error = -41;
        updateRow("serial-meta-fail");
        return;
    }
#endif

    PipaBluetooth *svc = new PipaBluetooth;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gService = svc;
        gService->publishTelemetry();
        publishRadio();
        if (&qbt_transport_init) {
            static const qbt_transport_ops ops = { nullptr, ttyWake, ttyPower };
            thread_t thread = nullptr;
            const int rc = qbt_transport_init(&ops);
            if (!rc && kernel_thread_start(btTtyThread, nullptr, &thread) == KERN_SUCCESS) {
                thread_deallocate(thread);
                pipa_bt_serial_ready = 1u;
            }
            IOLog("PipaBluetooth: /dev/cu.BLTH (rc=%d, controller %s, baud=%u)\n", rc, gBt.controllerReady ? "ready" : "NOT ready", gBt.currentBaud);
        }
#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
        // IOSerialBSDClient does not attach to this one on the device (perf32: no /dev node); kept for builds without the tty.
        PipaBluetoothSerial *ser = &qbt_transport_init ? nullptr : new PipaBluetoothSerial;
        if (ser && ser->IOService::init() && ser->attach(svc) && ser->start(svc)) {
            gSerial = ser;
            pipa_bt_serial_ready = 1u;
            IOLog("PipaBluetooth: published IORS232SerialStreamSync (/dev/cu.BLTH, baud=%u, patch=%u nvm=%u)\n",
                  gBt.currentBaud, gBt.patchLoaded ? 1u : 0u, gBt.nvmLoaded ? 1u : 0u);
        } else if (!pipa_bt_serial_ready) {
            if (ser) ser->release();
            IOLog("PipaBluetooth: PipaBluetoothSerial publish failed\n");
        }
#endif
        pipa_bt_stage_done = 4u;
        updateRow(pipa_bt_serial_ready ? (gBt.nvmLoaded ? "ready-blth-fw" : "ready-blth-rom")
                                       : (gBt.nvmLoaded ? "ready-fw" : "ready-rom"));
        IOLog("PipaBluetooth: IOKit HCI transport published (patch=%u nvm=%u baud=%u serial=%u)\n",
              gBt.patchLoaded ? 1u : 0u, gBt.nvmLoaded ? 1u : 0u, gBt.currentBaud, pipa_bt_serial_ready);
    } else {
        if (svc) svc->release();
        pipa_bt_error = -40;
        updateRow("iokit-fail");
    }
}

} // namespace

OSDefineMetaClassAndStructors(PipaBluetooth, IOService)

bool PipaBluetooth::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaBluetooth");
    setProperty("compatible", "qcom,qca6390-bt");
    setProperty("Transport", "HS-UART-H4");
    setProperty("UARTBus", "uart6");
    publishTelemetry();
    registerService();
    return true;
}

void PipaBluetooth::stop(IOService *provider) {
    IOService::stop(provider);
}

void PipaBluetooth::publishTelemetry(void) {
    setProperty("SoCVersion", static_cast<uint64_t>(gBt.ver.soc_ver), 32);
    setProperty("ROMVersion", static_cast<uint64_t>(gBt.ver.fw_rom_ver), 32);
    setProperty("PatchVersion", static_cast<uint64_t>(gBt.ver.patch_ver), 32);
    setProperty("BaudRate", static_cast<uint64_t>(gBt.currentBaud), 32);
    setProperty("RampatchLoaded", gBt.patchLoaded);
    setProperty("NVMLoaded", gBt.nvmLoaded);
}

IOReturn PipaBluetooth::sendHCICommand(const uint8_t *h4Packet, size_t len,
                                       uint8_t *replyBuf, size_t replyCap, size_t *replyLen) {
    if (!h4Packet || len == 0 || !gBt.lock || !gBt.uartReady) return kIOReturnNotReady;
    IOLockLock(gBt.lock);
    int rc = uartWriteLocked(h4Packet, len);
    int got = 0;
    if (!rc && replyBuf && replyCap > 0) {
        got = uartReadLocked(replyBuf, replyCap, 500u);
    }
    IOLockUnlock(gBt.lock);
    if (replyLen) *replyLen = (got > 0) ? static_cast<size_t>(got) : 0u;
    return rc ? kIOReturnIOError : kIOReturnSuccess;
}

extern "C" int pipa_bt_h4_write(const uint8_t *data, size_t len) {
    if (!gBt.lock || !gBt.uartReady) return -31;
    IOLockLock(gBt.lock);
    int rc = uartWriteLocked(data, len);
    IOLockUnlock(gBt.lock);
    if (rc == 0) pipa_bt_tx_bytes = pipa_bt_tx_bytes + static_cast<uint32_t>(len);
    return rc;
}

extern "C" int pipa_bt_h4_read(uint8_t *buf, size_t cap, unsigned timeout_ms) {
    if (!gBt.lock || !gBt.uartReady) return -31;
    IOLockLock(gBt.lock);
    int got = uartReadLocked(buf, cap, timeout_ms);
    IOLockUnlock(gBt.lock);
    if (got > 0) pipa_bt_rx_bytes = pipa_bt_rx_bytes + static_cast<uint32_t>(got);
    return got;
}

extern "C" int pipa_bt_reset_controller(void) {
    if (!gBt.lock || !gBt.uartReady) return -31;
    uint8_t cmd[8];
    uint8_t rx[32];
    size_t cmdLen = bt_build_hci_reset(cmd, sizeof cmd);
    IOLockLock(gBt.lock);
    int rc = uartWriteLocked(cmd, cmdLen);
    int got = rc ? 0 : uartReadLocked(rx, sizeof rx, 500u);
    IOLockUnlock(gBt.lock);
    return (rc == 0 && got >= 4) ? 0 : -32;
}

extern "C" void pipa_bt_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;

    uint32_t stage = 0u;
    PE_parse_boot_argn("pipa-bt", &stage, sizeof stage);
    pipa_bt_stage_req = stage;
    if (stage == 0u) return;

    gBt.lock = IOLockAlloc();
    gBt.serialLock = IOLockAlloc();
    if (!gBt.lock || !gBt.serialLock) {
        pipa_bt_error = -1;
        updateRow("lock-fail");
        return;
    }

    int rc = mapHardware();
    if (rc) {
        pipa_bt_error = rc;
        updateRow("map-fail");
        IOLog("PipaBluetooth: MMIO map failed (%d)\n", rc);
        return;
    }

    // Stage 1: read-only snapshot of GCC wrap0/s6 clocks, TLMM pins 16..21, and GENI SE6 identity.
    uint32_t vote = rd32(gBt.gccVote.va, BT_GCC_VOTE_ENABLE & 0xFFFu);
    uint32_t s6Cbcr = rd32(gBt.gccWrap0.va, BT_HALT_S6 & 0xFFFu);
    uint32_t txCtl = rd32(gBt.tlmmNorth.va, BT_GPIO_UART_TX * BT_GPIO_STRIDE);
    uint32_t btEnIo = rd32(gBt.tlmmNorth.va, BT_GPIO_BT_EN * BT_GPIO_STRIDE + 4u);
    IOLog("PipaBluetooth: stage1 vote=%08x s6=%08x txCtl=%08x btEn=%x\n",
          vote, s6Cbcr, txCtl, btEnIo & 3u);
    pipa_bt_stage_done = 1u;
    updateRow("snap");
    if (stage < 2u) return;

    // Stage 2: vote wrap0 + SE6 clocks, mux GPIO 16..19 to qup6, verify GENI_SE_UART, run internal loopback.
    wr32(gBt.gccVote.va, BT_GCC_VOTE_ENABLE & 0xFFFu, vote | BT_VOTE_ALL);
    if ((rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_M_AHB & 0xFFFu)) != 0 ||
        (rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_S_AHB & 0xFFFu)) != 0 ||
        (rc = waitClkReady(gBt.gccCore0.va, BT_HALT_CORE & 0xFFFu)) != 0 ||
        (rc = waitClkReady(gBt.gccCore0.va, BT_HALT_CORE_2X & 0xFFFu)) != 0 ||
        (rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_S6 & 0xFFFu)) != 0) {
        pipa_bt_error = rc;
        updateRow("clk-fail");
        IOLog("PipaBluetooth: QUP0/SE6 clock wait failed (%d)\n", rc);
        return;
    }

    uint32_t uartPinCfg = bt_pin_cfg(BT_FUNC_QUP6, BT_DRIVE_2MA, BT_PULL_NONE, 0u);
    for (unsigned p = BT_GPIO_UART_CTS; p <= BT_GPIO_UART_RX; ++p) {
        wr32(gBt.tlmmNorth.va, p * BT_GPIO_STRIDE, uartPinCfg);
    }

    gBt.fwRev = rd32(gBt.se.va, BT_GENI_FW_REVISION_RO);
    gBt.ifDisable = rd32(gBt.se.va, BT_GENI_IF_DISABLE_RO);
    if (bt_geni_proto(gBt.fwRev) != BT_GENI_PROTO_UART) {
        pipa_bt_error = -15;
        updateRow("proto-mismatch");
        IOLog("PipaBluetooth: SE6 fwRev=%08x proto=%u (expected UART=2)\n", gBt.fwRev, bt_geni_proto(gBt.fwRev));
        return;
    }

    IOLockLock(gBt.lock);
    rc = runLoopbackSelfTest();
    IOLockUnlock(gBt.lock);
    if (rc) {
        pipa_bt_error = rc;
        updateRow("loopback-fail");
        IOLog("PipaBluetooth: UART6 loopback test failed (%d)\n", rc);
        return;
    }

    pipa_bt_stage_done = 2u;
    updateRow("uart-ok");
    if (stage < 3u) return;

    // Stages 3-4 run on a background kernel thread so BT_EN boot delays do not block display/system init.
    thread_t th = nullptr;
    if (kernel_thread_start(btBringupThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    } else {
        pipa_bt_error = -29;
        updateRow("thread-fail");
    }
}
