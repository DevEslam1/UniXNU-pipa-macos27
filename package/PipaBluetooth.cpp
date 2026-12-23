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
extern "C" IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                                      uint32_t *readback, uint64_t *router) __attribute__((weak_import));
extern "C" IOReturn armcpu_spi_mask(uint32_t intid, bool mask) __attribute__((weak_import));
#include "SmmuBypass.h"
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

#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif
namespace {

constexpr uint32_t kPollLimit = 50000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct BtState {
    Region gccLow, gccVote, gccWrap0, gccCore0, tlmmNorth, se;
    IOLock *lock = nullptr;
    bool uartReady = false;
    bool flowEnabled = true;
    bool irqAttached = false;
    bool smmuBypassed = false;
    volatile uint32_t irqCount = 0;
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

int waitClkReady(uintptr_t base, uint32_t offset, bool allowHwcg) {
    uint32_t last = 0;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        last = rd32(base, offset);
        if ((last & BT_CBCR_CLK_OFF) == 0u || (allowHwcg && (last & 2u) != 0u)) return 0;
        IODelay(2);
    }
    IOLog("PipaBluetooth: clk timeout off=0x%x val=%08x\n", offset, last);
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

#if defined(__clang__)
#pragma clang attribute pop
#endif
__attribute__((noinline))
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

// Non-blocking drain of all currently available bytes from the GENI SE6 RX FIFO.
__attribute__((noinline))
size_t uartDrainRxNowLocked(uint8_t *buf, size_t cap) {
    if (!gBt.se.va || !buf || cap == 0) return 0u;
    uintptr_t se = gBt.se.va;
    size_t got = 0u;

    for (unsigned pass = 0; pass < 32u && got < cap; ++pass) {
        uint32_t rxStat = rd32(se, BT_GENI_RX_FIFO_STATUS);
        uint32_t wc = rxStat & BT_GENI_RX_WC_MASK;
        uint32_t lastValid = (rxStat >> BT_GENI_RX_LAST_VALID_SHIFT) & 0x7u;
        bool hasLast = (rxStat & BT_GENI_RX_LAST_BIT) != 0;
        if (wc == 0u) break;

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
#if defined(__clang__)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#endif

__attribute__((noinline))
int uartReadLocked(uint8_t *buf, size_t cap, unsigned timeoutMs) {
    if (!gBt.se.va || !buf || cap == 0) return -20;
    uintptr_t se = gBt.se.va;
    size_t got = 0;
    unsigned elapsedUs = 0;
    const unsigned limitUs = timeoutMs * 1000u;

    while (got < cap && elapsedUs < limitUs) {
        size_t n = uartDrainRxNowLocked(buf + got, cap - got);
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

} // namespace

#ifdef PIPA_BT_HAVE_MACOS27_SERIAL_ABI
// Minimal IORS232SerialStreamSync ABI stub preserving the verified 301-slot vtable & PAC diversities
// for build-gop-legacy-display.py; live /dev/cu.BLTH traffic runs through PipaBluetoothTty.c.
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

bool PipaBluetoothSerial::attach(IOService *p) { return IOService::attach(p); }
bool PipaBluetoothSerial::start(IOService *p) { (void)p; return false; }
void PipaBluetoothSerial::stop(IOService *p) { IOService::stop(p); }
void PipaBluetoothSerial::free() { IORS232SerialStreamSync::free(); }
IOReturn PipaBluetoothSerial::acquirePort(bool) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::releasePort() { return kIOReturnSuccess; }
IOReturn PipaBluetoothSerial::setState(UInt32, UInt32) { return kIOReturnUnsupported; }
UInt32 PipaBluetoothSerial::getState() { return 0u; }
IOReturn PipaBluetoothSerial::watchState(UInt32 *, UInt32) { return kIOReturnUnsupported; }
UInt32 PipaBluetoothSerial::nextEvent() { return BT_PD_E_EOQ; }
IOReturn PipaBluetoothSerial::executeEvent(UInt32, UInt32) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::requestEvent(UInt32, UInt32 *) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::enqueueEvent(UInt32, UInt32, bool) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::dequeueEvent(UInt32 *, UInt32 *, bool) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::enqueueData(UInt8 *, UInt32, UInt32 *, bool) { return kIOReturnUnsupported; }
IOReturn PipaBluetoothSerial::dequeueData(UInt8 *, UInt32, UInt32 *, UInt32) { return kIOReturnUnsupported; }
#endif // PIPA_BT_HAVE_MACOS27_SERIAL_ABI

namespace {

// Network (MSB-first) unicast locally-administered address 02:50:49:50:41:B7 and its HCI wire (LSB-first) form.
// IORegistry local-mac-address and QCA EDL_WRITE_BD_ADDR (0xFC14) take network order; NVM tag 2 and HCI Read_BD_ADDR (0x1009) use LSB-first.
const uint8_t kBtAddressBe[6] = { 0x02u, 0x50u, 0x49u, 0x50u, 0x41u, 0xB7u };
const uint8_t kBtAddressLe[6] = { 0xB7u, 0x41u, 0x50u, 0x49u, 0x50u, 0x02u };

// What bluetoothd reads to choose its transport (as UniXNU-sheng package/BluetoothProbe.cpp address(), 632d260): a service named
// "bluetooth" with transport-encoding 1 (H4 on a serial line); without it the daemon assumes Apple's PCIe part and looks for that
// part's firmware. local-mac-address is in network order.
void publishRadio() {
    const uint32_t encoding = 1, speed = BT_OPER_BAUD;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        chosen->setProperty("mac-address-bluetooth0", const_cast<uint8_t *>(kBtAddressBe), sizeof kBtAddressBe);
        chosen->release();
    }
    IOService *radio = new IOService, *provider = IOService::getPlatform();
    bool ok = radio && provider && radio->init();
    if (ok) {
        radio->setName("bluetooth");
        ok = radio->setProperty("device_type", "bluetooth") &&
             radio->setProperty("transport-encoding", const_cast<uint32_t *>(&encoding), sizeof encoding) &&
             radio->setProperty("transport-speed", const_cast<uint32_t *>(&speed), sizeof speed) &&
             radio->setProperty("local-mac-address", const_cast<uint8_t *>(kBtAddressBe), sizeof kBtAddressBe) &&
             radio->attach(provider);
    }
    if (ok) radio->registerService(); else if (radio) radio->release();
    IOLog("PipaBluetooth: radio service %s\n", ok ? "published" : "NOT published");
}

// Collect a command's reply until its Command Complete arrives (or any whole H4 packet when opcode == 0),
// stripping inter-packet Qualcomm IBS bytes and answering controller WAKE_IND (0xFD) with WAKE_ACK (0xFC).
int commandReplyLocked(uint8_t *rx, size_t cap, uint16_t opcode) {
    struct bt_h4_walk w = {};
    const uint8_t ack = BT_IBS_WAKE_ACK;
    size_t got = 0u;
    for (unsigned polls = 0u; polls < 16u && got < cap; ++polls) {
        const int n = uartReadLocked(rx + got, cap - got, 150u);
        if (n <= 0) break;
        unsigned saw = 0u;
        got += bt_h4_pass(&w, rx + got, static_cast<size_t>(n), &saw);
        if (saw & BT_IBS_SAW_WAKE) (void)uartWriteLocked(&ack, 1u);
        if (opcode == 0u) {
            if (got > 0u && bt_h4_between(&w)) break;
        } else if (bt_find_cmd_complete(rx, got, opcode) >= 0) {
            break;
        }
    }
    return static_cast<int>(got);
}

// The serial device /dev/cu.BLTH (PipaBluetoothTty.c): this thread owns the UART and moves the bytes of both directions.
volatile uint32_t gTtyWake, gTtyPower; // gTtyPower: 1 on requested, 2 off requested
volatile uint64_t gTtyRx, gTtyTx;
volatile uint32_t gTtyTxErrors, gTtyRxErrors;
void ttyWake(void *) {
    __atomic_store_n(&gTtyWake, 1u, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gTtyWake);
}

void btGeniSpiHandler(void *) {
    if (gBt.se.va) {
        // Oneshot mask SE_IRQ_EN to prevent level-IRQ storm while btTtyThread drains RX FIFO.
        wr32(gBt.se.va, BT_GENI_SE_IRQ_EN, 0u);
    }
    __atomic_fetch_add(&gBt.irqCount, 1u, __ATOMIC_RELAXED);
    ttyWake(nullptr);
}

volatile uint32_t gTtySuspend; // 1 = suspended (send IBS sleep if active), 0 = resumed

void btConfigureSmmuAndIrq(void) {
    unsigned useIrq = 1u;
    PE_parse_boot_argn("pipa-bt-irq", &useIrq, sizeof useIrq);
    if (!useIrq) {
        IOLog("PipaBluetooth: GENI SE6 IRQ disabled by pipa-bt-irq=0; using polling\n");
        return;
    }
    Region smmu;
    if (mapRegion(0x15000000ULL, 0xca000ULL, smmu)) {
        struct smmu_io io = {
            .ctx = reinterpret_cast<void *>(smmu.va),
            .rd = [](void *c, unsigned off) -> uint32_t {
                return *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(c) + off);
            },
            .wr = [](void *c, unsigned off, uint32_t v) {
                *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(c) + off) = v;
                __asm__ volatile("dsb sy" ::: "memory");
            },
        };
        struct smmu_plan plan = smmu_plan_bypass(&io, BT_QUP_SMMU_SID, 0x80000000ULL, 0x80000000ULL);
        const char *err = plan.error ? plan.error : smmu_configure_bypass(&io, &plan, BT_QUP_SMMU_SID);
        gBt.smmuBypassed = (err == nullptr);
    }
    if (&armcpu_spi_attach != nullptr && gBt.se.va) {
        uint32_t rb = 0;
        uint64_t router = 0;
        IOReturn rc = armcpu_spi_attach(BT_SE_INTID, false, btGeniSpiHandler, nullptr, &rb, &router);
        if (rc == kIOReturnSuccess || rc == kIOReturnExclusiveAccess) {
            gBt.irqAttached = true;
            if (&armcpu_spi_mask != nullptr) (void)armcpu_spi_mask(BT_SE_INTID, false);
            IOLog("PipaBluetooth: attached GENI SE6 SPI %u (intid=%u smmu=%u)\n",
                  BT_SE_GIC_SPI, BT_SE_INTID, gBt.smmuBypassed ? 1u : 0u);
        } else {
            gBt.irqAttached = false;
            IOLog("PipaBluetooth: GENI SE6 SPI attach failed (0x%x); falling back to polling\n", rc);
        }
    } else {
        gBt.irqAttached = false;
        IOLog("PipaBluetooth: GENI SE6 SPI unavailable; falling back to polling\n");
    }
}

extern "C" int pipa_bt_suspend(void) {
    __atomic_store_n(&gTtySuspend, 1u, __ATOMIC_RELEASE);
    ttyWake(nullptr);
    return 0;
}

extern "C" int pipa_bt_resume(void) {
    __atomic_store_n(&gTtySuspend, 0u, __ATOMIC_RELEASE);
    ttyWake(nullptr);
    return 0;
}
int ttyPower(void *, bool on) {
    __atomic_store_n(&gTtyPower, on ? 1u : 2u, __ATOMIC_RELEASE);
    ttyWake(nullptr);
    return 0;
}
// Bounded Qualcomm IBS wake handshake for bring-up commands sent after post-NVM HCI_Reset.
__attribute__((noinline))
void ibsWakeLocked(void) {
    uint8_t b[32];
    const uint8_t wake = BT_IBS_WAKE_IND;
    const uint8_t ack = BT_IBS_WAKE_ACK;
    for (unsigned tries = 0; tries < 5u; ++tries) {
        (void)uartWriteLocked(&wake, 1u);
        const int n = uartReadLocked(b, sizeof b, 40u);
        bool gotAck = false, sawWake = false;
        for (int i = 0; i < n; ++i) {
            if (b[i] == BT_IBS_WAKE_ACK) gotAck = true;
            if (b[i] == BT_IBS_WAKE_IND) sawWake = true;
        }
        if (sawWake) (void)uartWriteLocked(&ack, 1u);
        if (gotAck) break;
    }
}

// In-band sleep (BluetoothBoard.h): answer the controller's wake bytes, wake it before our first packet, and never tell it that we sleep,
// so it stays awake for what we send. [0] its wakes, [1] its sleeps, [2] its answers, [3] our wakes without an answer
volatile uint32_t gTtyIbs[4];
constexpr uint32_t kHciTraceMax = 192u;
constexpr uint32_t kAclTraceMax = 36u;
constexpr uint32_t kConnAclTraceMax = 12u;
constexpr uint32_t kLeRetryTraceMax = 4u;
struct HciTraceState {
    uint32_t count;
    uint32_t aclTraceCount;
    uint32_t connAclTrace;
    uint32_t aclTxPkts;
    uint32_t aclRxPkts;
    uint32_t aclAckPkts;
    uint64_t lastAclTxNs;
    uint64_t lastAclRxNs;
    uint16_t lastTxCid;
    uint16_t lastRxCid;
    uint8_t lastTxOp;
    uint8_t lastRxOp;
    uint32_t le2043Count;
    uint32_t le200eCount;
    uint32_t leScanCount;
    uint32_t leFalCount;
    uint32_t le0aSameCount;
    uint32_t le0aCancelCount;
    uint32_t le3eCount;
    uint8_t leLastPeer[6];
    bool hasLeLastPeer;
    struct bt_h4_walk rxEvtWalk;
    uint8_t evtBuf[36];
    uint8_t evtHave;
    bool inEvt;
    bool inRxAcl;
    uint8_t rxAclBuf[9];
    uint8_t rxAclHave;
    struct bt_h4_walk txCmdWalk;
    uint8_t cmdBuf[48];
    uint8_t cmdHave;
    bool inCmd;
    bool inTxAcl;
    uint8_t txAclBuf[9];
    uint8_t txAclHave;
    bool inRxSco;
    bool inTxSco;
    struct bt_sco_state sco;
    struct bt_acl_state acl;
};
static inline uint16_t rdLe16(const uint8_t *p) {
    return static_cast<uint16_t>(static_cast<unsigned>(p[0]) | (static_cast<unsigned>(p[1]) << 8));
}
static inline uint32_t rdLe32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
__attribute__((noinline))
void walkH4NoInline(struct bt_h4_walk *w, const uint8_t *data, size_t n) {
    bt_h4_walk_bytes(w, data, n);
}
__attribute__((noinline))
void logAclPkt(HciTraceState *ts, bool isTx, const uint8_t *a, uint8_t have) {
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    const uint16_t hdr = (have >= 2u) ? rdLe16(a) : 0u;
    const uint8_t pb = (hdr >> 12) & 0x03u;
    const uint16_t cid = (have >= 8u && pb != 1u) ? rdLe16(a + 6) : 0u;
    const uint8_t op = (have >= 9u && pb != 1u) ? a[8] : 0u;
    if (isTx) {
        ++ts->aclTxPkts;
        ts->lastAclTxNs = nowNs;
        if (cid) { ts->lastTxCid = cid; ts->lastTxOp = op; }
    } else {
        ++ts->aclRxPkts;
        ts->lastAclRxNs = nowNs;
        if (cid) { ts->lastRxCid = cid; ts->lastRxOp = op; }
    }
    if (have < 4u || ts->aclTraceCount >= kAclTraceMax || ts->connAclTrace >= kConnAclTraceMax) return;
    const uint16_t h = hdr & 0x0FFFu;
    const uint16_t len = rdLe16(a + 2);
    // Log L2CAP start frames (pb != 1) or unexpected QCA diag handle 0x2EDC; never log payload/key material.
    if (pb == 1u && hdr != 0x2EDCu) return;
    ++ts->aclTraceCount;
    ++ts->connAclTrace;
    const uint16_t l2 = (have >= 6u) ? rdLe16(a + 4) : 0u;
    IOLog("BT: hci acl %s h=0x%04x pb=%u len=%u cid=0x%04x l2=%u op=0x%02x\n",
          isTx ? "tx" : "rx", h, pb, len, cid, l2, op);
}
__attribute__((noinline))
void logTxCmd(HciTraceState *ts) {
    const uint8_t *c = ts->cmdBuf;
    const size_t len = ts->cmdHave;
    if (len < 3u || ts->count >= kHciTraceMax) return;
    const uint16_t op = rdLe16(c);
    if (!bt_hci_should_trace_cmd(op)) return;
    const uint8_t *p = c + 3;
    if (op == 0x2043u) {
        if (++ts->le2043Count > kLeRetryTraceMax) return;
        ++ts->count;
        if (len >= 25u) {
            IOLog("BT: tx 0x2043 fp=%u own=%u pt=%u peer=%02x:%02x:%02x:%02x:%02x:%02x phys=0x%02x si=%u sw=%u ci=%u..%u lat=%u sto=%u\n",
                  p[0], p[1], p[2], p[8], p[7], p[6], p[5], p[4], p[3], p[9],
                  rdLe16(p + 10), rdLe16(p + 12), rdLe16(p + 14), rdLe16(p + 16), rdLe16(p + 18), rdLe16(p + 20));
            return;
        }
    } else if (op == 0x200Eu) {
        if (++ts->le200eCount > kLeRetryTraceMax) return;
        ++ts->count;
    } else if (op == 0x2011u && len >= 10u) {
        if (++ts->leFalCount > kLeRetryTraceMax) return;
        ++ts->count;
        IOLog("BT: tx 0x2011 at=%u peer=%02x:%02x:%02x:%02x:%02x:%02x\n",
              p[0], p[6], p[5], p[4], p[3], p[2], p[1]);
        return;
    } else if (op == 0x2041u && len >= 6u) {
        if (++ts->leScanCount > kLeRetryTraceMax) return;
        ++ts->count;
        IOLog("BT: tx 0x2041 own=%u fp=%u phys=0x%02x\n", p[0], p[1], p[2]);
        return;
    } else if (op == 0x2042u && len >= 9u) {
        if (++ts->leScanCount > kLeRetryTraceMax) return;
        ++ts->count;
        IOLog("BT: tx 0x2042 en=%u dup=%u dur=%u per=%u\n", p[0], p[1], rdLe16(p + 2), rdLe16(p + 4));
        return;
    } else if (op == 0x2005u && len >= 9u) {
        ++ts->count;
        IOLog("BT: tx 0x2005 rnd=%02x:%02x:%02x:%02x:%02x:%02x\n",
              p[5], p[4], p[3], p[2], p[1], p[0]);
        return;
    } else if (op == 0x200Du && len >= 20u) {
        ++ts->count;
        IOLog("BT: tx 0x200d fp=%u pt=%u peer=%02x:%02x:%02x:%02x:%02x:%02x own=%u ci=%u..%u\n",
              p[4], p[5], p[11], p[10], p[9], p[8], p[7], p[6], p[12], rdLe16(p + 13), rdLe16(p + 15));
        return;
    } else if (op == 0x0405u && len >= 9u) {
        ++ts->count;
        IOLog("BT: tx 0x0405 peer=%02x:%02x:%02x:%02x:%02x:%02x\n",
              p[5], p[4], p[3], p[2], p[1], p[0]);
        return;
    } else if (op == 0x042Bu && len >= 12u) {
        ++ts->count;
        IOLog("BT: tx 0x042b io=%u oob=%u auth=0x%02x\n", p[6], p[7], p[8]);
        return;
    } else if (op == 0x0406u && len >= 6u) {
        ++ts->count;
        IOLog("BT: tx 0x0406 h=0x%04x r=0x%02x\n", rdLe16(p), p[2]);
        return;
    } else if ((op == 0x0C37u || op == 0x080Du) && len >= 7u) {
        ++ts->count;
        IOLog("BT: tx 0x%04x h=0x%04x v=0x%04x\n", op, rdLe16(p), rdLe16(p + 2));
        return;
    } else if (op == 0x080Fu && len >= 5u) {
        ++ts->count;
        IOLog("BT: tx 0x080f v=0x%04x\n", rdLe16(p));
        return;
    } else if (op == 0x0803u && len >= 9u) {
        ++ts->count;
        IOLog("BT: tx 0x0803 h=0x%04x max=%u min=%u\n", rdLe16(p), rdLe16(p + 2), rdLe16(p + 4));
        return;
    } else {
        ++ts->count;
    }
    IOLog("BT: tx cmd=0x%04x plen=%u\n", op, c[2]);
}
__attribute__((noinline))
void traceTxBytes(HciTraceState *ts, const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = data[i];
        const bool wasBetween = bt_h4_between(&ts->txCmdWalk);
        walkH4NoInline(&ts->txCmdWalk, &b, 1u);
        if (wasBetween) {
            ts->inCmd = (b == BT_HCI_PKT_CMD);
            ts->cmdHave = 0u;
            ts->inTxAcl = (b == BT_HCI_PKT_ACL);
            ts->txAclHave = 0u;
            ts->inTxSco = (b == BT_HCI_PKT_SCO);
            if (ts->inTxSco) ++ts->sco.tx_pkts;
        } else if (ts->inCmd) {
            if (ts->cmdHave < sizeof ts->cmdBuf) ts->cmdBuf[ts->cmdHave++] = b;
            if (bt_h4_between(&ts->txCmdWalk)) {
                bt_sco_on_cmd(&ts->sco, ts->cmdBuf, ts->cmdHave);
                logTxCmd(ts);
                ts->inCmd = false;
                ts->cmdHave = 0u;
            }
        } else if (ts->inTxAcl) {
            if (ts->txAclHave < sizeof ts->txAclBuf) ts->txAclBuf[ts->txAclHave++] = b;
            if (bt_h4_between(&ts->txCmdWalk)) {
                logAclPkt(ts, true, ts->txAclBuf, ts->txAclHave);
                ts->inTxAcl = false;
                ts->txAclHave = 0u;
            }
        } else if (ts->inTxSco && bt_h4_between(&ts->txCmdWalk)) {
            ts->inTxSco = false;
        }
    }
}
__attribute__((noinline))
void logRxEvent(HciTraceState *ts) {
    const uint8_t *e = ts->evtBuf;
    const size_t len = ts->evtHave;
    bt_sco_on_evt(&ts->sco, e, len);
    bt_acl_on_evt(&ts->acl, e, len);
    if (len >= 3u && e[0] == 0x13u) {
        ts->aclAckPkts += bt_hci_num_completed_pkts(e, len);
        return;
    }
    if (ts->count >= kHciTraceMax || !bt_hci_should_trace_evt(e, len)) return;
    const uint8_t code = e[0];
    if (code == 0x03u && len >= 3u && e[2] == 0x00u) ts->connAclTrace = 0u;
    if (code == 0x3Eu && len >= 4u && e[2] == 0x0Au) {
        if (e[3] == 0x00u && len >= 14u) {
            ts->connAclTrace = 0u;
            if (ts->hasLeLastPeer && memcmp(ts->leLastPeer, e + 8, 6u) == 0) {
                if (++ts->le0aSameCount > kLeRetryTraceMax) return;
            } else {
                memcpy(ts->leLastPeer, e + 8, 6u);
                ts->hasLeLastPeer = true;
                ts->le0aSameCount = 1u;
            }
        } else if (e[3] == 0x02u && ++ts->le0aCancelCount > kLeRetryTraceMax) {
            return;
        }
    }
    if (code == 0x05u && len >= 6u && e[5] == 0x3Eu && ++ts->le3eCount > kLeRetryTraceMax) return;
    ++ts->count;
    if (code == 0x0Eu && len >= 6u) {
        const uint16_t op = rdLe16(e + 3);
        if (op == 0x1009u && len >= 12u) {
            IOLog("BT: rx cc op=0x1009 st=0x%02x bd=%02x:%02x:%02x:%02x:%02x:%02x\n",
                  e[5], e[11], e[10], e[9], e[8], e[7], e[6]);
        } else {
            IOLog("BT: rx cc op=0x%04x st=0x%02x\n", op, e[5]);
        }
    } else if (code == 0x0Fu && len >= 6u) {
        const uint16_t op = rdLe16(e + 4);
        IOLog("BT: rx cs op=0x%04x st=0x%02x\n", op, e[2]);
    } else if (code == 0x3Eu && len >= 4u) {
        const uint16_t h = len >= 6u ? rdLe16(e + 4) : 0u;
        if (e[2] == 0x0Au && len >= 33u) {
            IOLog("BT: rx le sub=0x0a st=0x%02x h=0x%04x r=%u pt=%u peer=%02x:%02x:%02x:%02x:%02x:%02x ci=%u sca=%u\n",
                  e[3], h, e[6], e[7], e[13], e[12], e[11], e[10], e[9], e[8], rdLe16(e + 26), e[32]);
        } else {
            IOLog("BT: rx le sub=0x%02x st=0x%02x h=0x%04x\n", e[2], e[3], h);
        }
    } else if (code == 0x32u && len >= 11u) {
        IOLog("BT: rx evt=0x32 io=%u oob=%u auth=0x%02x\n", e[8], e[9], e[10]);
    } else if (code == 0x33u && len >= 12u) {
        IOLog("BT: rx evt=0x33 num=%06u\n", rdLe32(e + 8));
    } else if (code == 0x12u && len >= 10u) {
        IOLog("BT: rx evt=0x12 st=0x%02x role=%u\n", e[2], e[9]);
    } else if (code == 0x14u && len >= 8u) {
        IOLog("BT: rx evt=0x14 st=0x%02x h=0x%04x mode=%u ivl=%u\n", e[2], rdLe16(e + 3), e[5], rdLe16(e + 6));
    } else if (code == 0x38u && len >= 6u) {
        IOLog("BT: rx evt=0x38 h=0x%04x to=%u\n", rdLe16(e + 2), rdLe16(e + 4));
    } else if (code == 0x05u && len >= 6u && e[5] != 0x3Eu) {
        uint64_t nowNs = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
        const uint32_t txIdle = (ts->lastAclTxNs && nowNs > ts->lastAclTxNs)
                                    ? static_cast<uint32_t>((nowNs - ts->lastAclTxNs) / 1000000ull) : 0u;
        const uint32_t rxIdle = (ts->lastAclRxNs && nowNs > ts->lastAclRxNs)
                                    ? static_cast<uint32_t>((nowNs - ts->lastAclRxNs) / 1000000ull) : 0u;
        IOLog("BT: rx evt=0x05 st=0x%02x h=0x%04x x=0x%02x acl=%u/%u ack=%u idle=%u/%u last=%04x:%02x/%04x:%02x err=%u/%u ibs=%u/%u/%u/%u\n",
              e[2], rdLe16(e + 3), e[5], ts->aclTxPkts, ts->aclRxPkts, ts->aclAckPkts, txIdle, rxIdle,
              ts->lastTxCid, ts->lastTxOp, ts->lastRxCid, ts->lastRxOp, gTtyTxErrors, gTtyRxErrors,
              gTtyIbs[0], gTtyIbs[1], gTtyIbs[2], gTtyIbs[3]);
    } else if ((code == 0x03u || code == 0x05u || code == 0x06u || code == 0x08u) && len >= 5u) {
        const uint16_t h = rdLe16(e + 3);
        const uint8_t extra = len >= 6u ? e[5] : 0u;
        IOLog("BT: rx evt=0x%02x st=0x%02x h=0x%04x x=0x%02x\n", code, e[2], h, extra);
    } else {
        IOLog("BT: rx evt=0x%02x plen=%u p0=0x%02x\n", code, len >= 2u ? e[1] : 0u, len >= 3u ? e[2] : 0u);
    }
}
__attribute__((noinline))
void traceRxBytes(HciTraceState *ts, const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = data[i];
        const bool wasBetween = bt_h4_between(&ts->rxEvtWalk);
        walkH4NoInline(&ts->rxEvtWalk, &b, 1u);
        if (wasBetween) {
            ts->inEvt = (b == BT_HCI_PKT_EVT);
            ts->evtHave = 0u;
            ts->inRxAcl = (b == BT_HCI_PKT_ACL);
            ts->rxAclHave = 0u;
            ts->inRxSco = (b == BT_HCI_PKT_SCO);
            if (ts->inRxSco) ++ts->sco.rx_pkts;
        } else if (ts->inEvt) {
            if (ts->evtHave < sizeof ts->evtBuf) ts->evtBuf[ts->evtHave++] = b;
            if (bt_h4_between(&ts->rxEvtWalk)) {
                logRxEvent(ts);
                ts->inEvt = false;
                ts->evtHave = 0u;
            }
        } else if (ts->inRxAcl) {
            if (ts->rxAclHave < sizeof ts->rxAclBuf) ts->rxAclBuf[ts->rxAclHave++] = b;
            if (bt_h4_between(&ts->rxEvtWalk)) {
                logAclPkt(ts, false, ts->rxAclBuf, ts->rxAclHave);
                ts->inRxAcl = false;
                ts->rxAclHave = 0u;
            }
        } else if (ts->inRxSco && bt_h4_between(&ts->rxEvtWalk)) {
            ts->inRxSco = false;
        }
    }
}
void btTtyThread(void *, int) {
    static uint8_t rx[4096], tx[4096];
    static bt_h4_walk rxWalk;
    static HciTraceState hciTrace;
    struct bt_ibs_sm ibs;
    uint64_t nowMs = 0, stormWinMs = 0, lastAclBurstMs = 0;
    uint32_t stormIrqBase = 0;
    bool wasActive = false;
    size_t held = 0;
    unsigned quiet = 0;
    unsigned ibsSleepArg = 0u;
    PE_parse_boot_argn("pipa-bt-ibs-sleep", &ibsSleepArg, sizeof ibsSleepArg);
    const int ibsSleepEnabled = (ibsSleepArg != 0u) ? 1 : 0;
    unsigned ibsIdleMs = BT_IBS_SAFE_IDLE_SLEEP_MS;
    if (PE_parse_boot_argn("pipa-bt-ibs-ms", &ibsIdleMs, sizeof ibsIdleMs) == 0 && !ibsSleepEnabled) {
        ibsIdleMs = BT_IBS_IDLE_SLEEP_MS;
    }
    bt_sco_init(&hciTrace.sco);
    bt_acl_init(&hciTrace.acl);
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowMs);
    nowMs /= 1000000ull;
    bt_ibs_init(&ibs, nowMs);
    stormWinMs = nowMs;
    stormIrqBase = __atomic_load_n(&gBt.irqCount, __ATOMIC_RELAXED);
    const int error = gBt.controllerReady ? 0 : EIO;
    qbt_transport_boot_result(error, "htbtfw20", gBt.currentBaud);
    for (;;) {
        absolutetime_to_nanoseconds(mach_absolute_time(), &nowMs);
        nowMs /= 1000000ull;
        if (gBt.irqAttached && nowMs >= stormWinMs && (nowMs - stormWinMs) >= 1000u) {
            const uint32_t irqNow = __atomic_load_n(&gBt.irqCount, __ATOMIC_RELAXED);
            const uint32_t delta = irqNow - stormIrqBase;
            const uint32_t winMs = static_cast<uint32_t>(nowMs - stormWinMs);
            if (bt_irq_storm_tripped(delta, winMs, BT_IRQ_STORM_MAX_PER_SEC)) {
                IOLog("PipaBluetooth: GENI SE6 IRQ storm (%u in %u ms); falling back to polling\n", delta, winMs);
                IOLockLock(gBt.lock);
                if (gBt.se.va) wr32(gBt.se.va, BT_GENI_SE_IRQ_EN, 0u);
                IOLockUnlock(gBt.lock);
                if (&armcpu_spi_mask != nullptr) (void)armcpu_spi_mask(BT_SE_INTID, true);
                gBt.irqAttached = false;
            }
            stormIrqBase = irqNow;
            stormWinMs = nowMs;
        }
        const bool active = qbt_transport_active();
        const bool suspended = (__atomic_load_n(&gTtySuspend, __ATOMIC_ACQUIRE) != 0u);
        if (__atomic_exchange_n(&gTtyPower, 0u, __ATOMIC_ACQ_REL)) { // the controller stays on: a start answers what the bring-up gave
            if (!active) {
                held = 0;
                rxWalk = {};
                hciTrace.rxEvtWalk = {};
                hciTrace.inEvt = false;
                hciTrace.evtHave = 0u;
                hciTrace.inRxAcl = false;
                hciTrace.rxAclHave = 0u;
                hciTrace.txCmdWalk = {};
                hciTrace.inCmd = false;
                hciTrace.cmdHave = 0u;
                hciTrace.inTxAcl = false;
                hciTrace.txAclHave = 0u;
                bt_ibs_reset(&ibs, nowMs);
            }
            qbt_transport_power_result(true, error, "htbtfw20", gBt.currentBaud);
        }
        if (active != wasActive) {
            wasActive = active;
            held = 0;
            rxWalk = {};
            hciTrace.rxEvtWalk = {};
            hciTrace.inEvt = false;
            hciTrace.evtHave = 0u;
            hciTrace.inRxAcl = false;
            hciTrace.rxAclHave = 0u;
            hciTrace.txCmdWalk = {};
            hciTrace.inCmd = false;
            hciTrace.cmdHave = 0u;
            hciTrace.inTxAcl = false;
            hciTrace.txAclHave = 0u;
            if (!active) bt_ibs_reset(&ibs, nowMs);
        }
        bool moved = false;
        IOLockLock(gBt.lock);
        const uint32_t sErr = gBt.se.va ? (rd32(gBt.se.va, BT_GENI_S_IRQ_STATUS) & BT_GENI_S_RX_ERRORS) : 0u;
        uint32_t sErrFifo = 0u;
        if (sErr) {
            sErrFifo = rd32(gBt.se.va, BT_GENI_RX_FIFO_STATUS);
            wr32(gBt.se.va, BT_GENI_S_IRQ_CLEAR, sErr);
        }
        const size_t got = held < sizeof rx ? uartDrainRxNowLocked(rx + held, sizeof rx - held) : 0u;
        IOLockUnlock(gBt.lock);
        if (sErr) {
            gTtyRxErrors = gTtyRxErrors + 1u;
            if (gTtyRxErrors <= 8u) IOLog("PipaBluetooth: UART rx err sirq=%08x rxfs=%08x\n", sErr, sErrFifo);
        }
        unsigned saw = 0;
        const size_t kept = bt_h4_pass(&rxWalk, rx + held, got, &saw);
        if (active && kept) {
            traceRxBytes(&hciTrace, rx + held, kept);
            bt_ibs_record_activity(&ibs, nowMs);
        }
        held += kept;
        if (saw & BT_IBS_SAW_WAKE) gTtyIbs[0] = gTtyIbs[0] + 1u;
        if (saw & BT_IBS_SAW_SLEEP) gTtyIbs[1] = gTtyIbs[1] + 1u;
        if (saw & BT_IBS_SAW_ACK) {
            const uint32_t acks = gTtyIbs[2] + 1u;
            gTtyIbs[2] = acks;
            if (ibs.state != BT_IBS_AWAKE && (acks == 1u || (ibs.wake_tries > 1u && (acks <= 8u || (acks % 64u) == 0u)))) {
                IOLog("PipaBluetooth: the controller answered our wake byte (try %u, ack #%u)\n", ibs.wake_tries, acks);
            }
        }
        bt_ibs_on_rx(&ibs, saw, nowMs);
        if (ibs.answer_wake && bt_h4_between(&hciTrace.txCmdWalk)) {   // never inside a packet of ours
            const uint8_t ack = BT_IBS_WAKE_ACK;
            IOLockLock(gBt.lock);
            (void)uartWriteLocked(&ack, 1u);
            IOLockUnlock(gBt.lock);
            ibs.answer_wake = 0u;
            moved = true;
        }
        const uint32_t txPending = suspended ? 0u : qbt_transport_tx_pending();
        if (ibs.state != BT_IBS_AWAKE && txPending) {
            const int act = bt_ibs_next_tx_action(&ibs, 1, nowMs);
            if (act == 2) {
                gTtyIbs[3] = gTtyIbs[3] + 1u;
                IOLog("PipaBluetooth: no answer to our wake byte, sending anyway\n");
            } else if (act == 1) {
                const uint8_t wake = BT_IBS_WAKE_IND;
                IOLockLock(gBt.lock);
                (void)uartWriteLocked(&wake, 1u);
                IOLockUnlock(gBt.lock);
            }
        }
        gTtyRx = gTtyRx + got;
        if (held) {
            if (!active) {
                held = 0;
            } else {
                const uint32_t taken = qbt_transport_receive(rx, static_cast<uint32_t>(held));
                if (taken) {
                    held -= taken;
                    memmove(rx, rx + taken, held);
                    bt_ibs_record_activity(&ibs, nowMs);
                    moved = true;
                }
            }
        }
        const uint32_t burstLen = txPending > sizeof tx ? static_cast<uint32_t>(sizeof tx) : txPending;
        const bool a2dpOk = !bt_acl_has_active(&hciTrace.acl) ||
                            bt_a2dp_acl_can_burst(static_cast<uint32_t>(sizeof tx), 0u,
                                                  burstLen ? burstLen : BT_ACL_TX_HEADROOM_MIN,
                                                  nowMs, lastAclBurstMs, BT_A2DP_MIN_PACING_INTERVAL_MS);
        const bool canTx = active && !suspended && ibs.state == BT_IBS_AWAKE && a2dpOk &&
                           bt_acl_has_tx_headroom(static_cast<uint32_t>(sizeof tx), 0u, BT_ACL_TX_HEADROOM_MIN);
        if (const uint32_t n = canTx ? qbt_transport_tx_take(tx, sizeof tx) : 0u) {
            traceTxBytes(&hciTrace, tx, n);
            IOLockLock(gBt.lock);
            const int rc = uartWriteLocked(tx, n);
            IOLockUnlock(gBt.lock);
            gTtyTx = gTtyTx + n;
            lastAclBurstMs = nowMs;
            bt_ibs_record_activity(&ibs, nowMs);
            if (rc) {
                gTtyTxErrors = gTtyTxErrors + 1u;
                if (gTtyTxErrors <= 8u) IOLog("PipaBluetooth: UART write of %u bytes failed: %d\n", n, rc);
            }
            moved = true;
        } else if (bt_ibs_should_send_sleep_gated(&ibs, active ? 1 : 0, suspended ? 1 : 0,
                                                   ibsSleepEnabled,
                                                   bt_sco_has_active(&hciTrace.sco),
                                                   bt_acl_has_active(&hciTrace.acl),
                                                   txPending ? 1 : 0,
                                                   bt_h4_between(&hciTrace.txCmdWalk) ? 1 : 0,
                                                   nowMs, suspended ? 1u : ibsIdleMs)) {
            const uint8_t sleepByte = BT_IBS_SLEEP_IND;
            IOLockLock(gBt.lock);
            (void)uartWriteLocked(&sleepByte, 1u);
            IOLockUnlock(gBt.lock);
            bt_ibs_note_sleep_sent(&ibs, nowMs);
        }
        pipa_bt_rx_bytes = static_cast<uint32_t>(gTtyRx);
        pipa_bt_tx_bytes = static_cast<uint32_t>(gTtyTx);
        if (moved) { quiet = 0; continue; }
        // A packet's bytes come 3 us apart: stay for 200 us after the last one, then look once a millisecond (20 ms while nobody has it open).
        if (++quiet < 10u) { IODelay(20); continue; }
        if (gBt.irqAttached && gBt.se.va) {
            IOLockLock(gBt.lock);
            wr32(gBt.se.va, BT_GENI_SE_IRQ_EN, 1u);
            IOLockUnlock(gBt.lock);
        }
        uint64_t deadline;
        const unsigned waitMs = gBt.irqAttached ? (active ? 20u : 100u) : (active ? 1u : 20u);
        clock_interval_to_deadline(waitMs, kMillisecondScale, &deadline);
        assert_wait_deadline((event_t)&gTtyWake, THREAD_UNINT, deadline);
        if (__atomic_exchange_n(&gTtyWake, 0u, __ATOMIC_ACQ_REL)) clear_wait(current_thread(), THREAD_AWAKENED);
        thread_block(THREAD_CONTINUE_NULL);
    }
}

void btBringupThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    uint32_t stage = pipa_bt_stage_req;

    // Stage 3: wait for shared QCA6390 VRM rails if Wi-Fi bring-up is active (pwrseq-qcom-wcn.c),
    // then power-cycle QCA6390 via BT_EN (GPIO 21), issue HCI_Reset and EDL_PATCH_VER_REQ.
    if (native_wifi_stage_req >= 2u) {
        for (unsigned waited = 0; waited < 50u && native_wifi_stage_done < 2u; ++waited) IOSleep(100);
    }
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

    cmdLen = bt_build_qca_ver_req(cmd, sizeof cmd);
    rc = uartWriteLocked(cmd, cmdLen);
    got = rc ? 0 : uartReadLocked(rx, sizeof rx, 600u);
    bool versionReady = got > 0 && bt_parse_qca_ver_evt(rx, static_cast<size_t>(got), &gBt.ver) == 0;
    if (!rc && !versionReady && got > 0 && static_cast<size_t>(got) < sizeof rx) {
        int more = uartReadLocked(rx + got, sizeof rx - static_cast<size_t>(got), 300u);
        if (more > 0) {
            got += more;
            versionReady = bt_parse_qca_ver_evt(rx, static_cast<size_t>(got), &gBt.ver) == 0;
        }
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
        unsigned reqBaud = BT_OPER_BAUD;
        PE_parse_boot_argn("pipa-bt-baud", &reqBaud, sizeof reqBaud);
        const uint32_t operBaud = bt_select_oper_baud(reqBaud);
        // Switch to operating baud before large TLV upload (Linux hci_qca.c qca_set_baudrate).
        (void)uartDrainRxNowLocked(rx, sizeof rx);
        cmdLen = bt_build_qca_set_baud(cmd, sizeof cmd, operBaud);
        if (cmdLen && uartWriteLocked(cmd, cmdLen) == 0) {
            int baudGot = uartReadLocked(rx, sizeof rx, 250u);
            logHexBytes("QCA set_baud rx", rx, baudGot);
            IOSleep(25);
            // One character per RX word here as well: the polled FIFO can hold the ends of two packets, and the status register gives
            // the valid bytes of the last word only.
            if (geniUartConfigure(gBt.se.va, operBaud, true, false, true) == 0) {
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
                int bdPatched = bt_patch_qca_nvm_bdaddr(nvmCopy, nvmSize, kBtAddressLe);
                int ibsPatched = bt_patch_qca_nvm_disable_ibs(nvmCopy, nvmSize);
                int lpoPatched = bt_patch_qca_nvm_sleep_clk(nvmCopy, nvmSize);
                int coexPatched = bt_patch_qca_nvm_coex(nvmCopy, nvmSize);
                uint8_t nvmBaud = 0;
                int uartPatched = bt_patch_qca_nvm_uart(nvmCopy, nvmSize, operBaud, &nvmBaud);
                IOLog("PipaBluetooth: NVM tag2=%d tag27=%d tag28=%d coex=%d tag17=%d (%u->%d)\n",
                      bdPatched, ibsPatched, lpoPatched, coexPatched, uartPatched, nvmBaud, bt_qca_baud_code(operBaud));
                nvmSrc = nvmCopy;
            }
            if (downloadTlvBlobLocked(nvmSrc, nvmSize, "nvm") == 0) {
                gBt.nvmLoaded = true;
                IOSleep(50);
                (void)uartDrainRxNowLocked(rx, sizeof rx);
                // Linux btqca.c qca_uart_setup(): disable QCA6390 SoC logging (0xFC17) BEFORE HCI_Reset,
                // while controller is awake and IBS sleep is inactive.
                const uint8_t quiet[2] = { BT_QCA_DISABLE_LOG_SUB, 0x00u };
                cmdLen = bt_build_hci_cmd(cmd, sizeof cmd, BT_QCA_OP_DISABLE_LOG, quiet, sizeof quiet);
                (void)uartWriteLocked(cmd, cmdLen);
                int logGot = commandReplyLocked(rx, sizeof rx, BT_QCA_OP_DISABLE_LOG);
                logHexBytes("disable logging rx", rx, logGot);

                (void)uartDrainRxNowLocked(rx, sizeof rx);
                cmdLen = bt_build_hci_reset(cmd, sizeof cmd);
                (void)uartWriteLocked(cmd, cmdLen);
                int rstGot = commandReplyLocked(rx, sizeof rx, BT_HCI_OP_RESET);
                logHexBytes("post-NVM HCI_Reset rx", rx, rstGot);
                const int resetStatus = bt_find_cmd_complete(rx, rstGot > 0 ? static_cast<size_t>(rstGot) : 0u, BT_HCI_OP_RESET);
                IOLog("PipaBluetooth: post-NVM HCI_Reset %s (status %d)\n", resetStatus == 0 ? "ok" : "FAILED", resetStatus);
                if (resetStatus == 0) {
                    gBt.controllerReady = true;
                    // QCA6390 activates IBS sleep after post-NVM HCI_Reset; wake it before post-reset HCI commands.
                    ibsWakeLocked();
                    // QCA EDL_WRITE_BD_ADDR (0xFC14) expects network (MSB-first) order (btqca.c baswap); Read_BD_ADDR returns LSB-first.
                    cmdLen = bt_build_qca_write_bdaddr(cmd, sizeof cmd, kBtAddressBe);
                    (void)uartWriteLocked(cmd, cmdLen);
                    rstGot = commandReplyLocked(rx, sizeof rx, 0u);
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
        btConfigureSmmuAndIrq();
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
    setProperty("IrqAttached", gBt.irqAttached);
    setProperty("SmmuBypassed", gBt.smmuBypassed);
    setProperty("IrqCount", static_cast<uint64_t>(__atomic_load_n(&gBt.irqCount, __ATOMIC_RELAXED)), 32);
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

#if defined(XNU_TARGET_OS_OSX) || (defined(NATIVE_LEGACY_MACOS) && NATIVE_LEGACY_MACOS) || defined(PIPA_BT_HAVE_MACOS27_SERIAL_ABI)
    uint32_t stage = 4u;
#else
    uint32_t stage = 0u;
#endif
    PE_parse_boot_argn("pipa-bt", &stage, sizeof stage);
    pipa_bt_stage_req = stage;
    if (stage == 0u) return;

    gBt.lock = IOLockAlloc();
    if (!gBt.lock) {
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
    (void)rd32(gBt.gccVote.va, BT_GCC_VOTE_ENABLE & 0xFFFu);
    if ((rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_M_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_S_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gBt.gccCore0.va, BT_HALT_CORE & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gBt.gccCore0.va, BT_HALT_CORE_2X & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gBt.gccWrap0.va, BT_HALT_S6 & 0xFFFu, false)) != 0) {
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
#if defined(__clang__)
#pragma clang attribute pop
#endif
