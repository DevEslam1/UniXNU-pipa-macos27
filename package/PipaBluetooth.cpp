// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's Qualcomm QCA6390 Bluetooth controller on QUPv3 wrapper 0 SE6 (uart6).
//
// Boot argument `pipa-bt=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of GCC wrap0/s6 clocks, TLMM pins 16..21 (NORTH), and GENI SE6 firmware revision/status
//   2  vote GCC wrap0 + s6 clocks, mux GPIO 16..19 to qup6, configure 115200 8N1 HS-UART, run GENI loopback self-test
//   3  pulse BT_EN (GPIO 21 LOW 100 ms -> HIGH 300 ms), send H4 HCI_Reset + QCA EDL_PATCH_VER_REQ (0xFC00/0x19),
//      decode QCA6390 soc_id / rom_ver / patch_ver
//   4  download weak-linked QCA6390 rampatch (htbtfw{10,20}.tlv) and NVM (htnv{10,20}.bin) if embedded, switch to
//      high-speed operating baud (3.0 Mbps from 48 MHz s6 RCG), send post-download HCI_Reset, and publish IOKit `PipaBluetooth` service
//
// Safety:
//   - All MMIO polls and UART RX/TX loops are strictly bounded.
//   - Runs on a dedicated kernel thread from stage 3 onward so BT_EN power-up delays never stall boot.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "BluetoothBoard.h"
#include "PipaBluetooth.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
}

char pipa_bt_row[128];
volatile uint32_t pipa_bt_stage_req;
volatile uint32_t pipa_bt_stage_done;
volatile uint32_t pipa_bt_soc_ver;
volatile uint32_t pipa_bt_rom_ver;
volatile uint32_t pipa_bt_baud;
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
    bool uartReady = false;
    bool flowEnabled = true;
    uint32_t fwRev = 0;
    uint32_t currentBaud = BT_INIT_BAUD;
    struct bt_qca_version ver = {};
    bool patchLoaded = false;
    bool nvmLoaded = false;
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

uint32_t rd32(uintptr_t base, uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t *>(base + reg);
}

void wr32(uintptr_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

void updateRow(const char *note) {
    snprintf(pipa_bt_row, sizeof pipa_bt_row,
             "bt stg=%u/%u err=%d fw=%08x soc=%08x rom=%02x baud=%u lb=%u %s",
             pipa_bt_stage_done, pipa_bt_stage_req, pipa_bt_error,
             gBt.fwRev, gBt.ver.soc_ver, gBt.ver.fw_rom_ver,
             gBt.currentBaud, gBt.loopbackOk, note ? note : "");
}

int waitClkReady(uintptr_t base, uint32_t offset) {
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        if ((rd32(base, offset) & BT_CBCR_CLK_OFF) == 0) return 0;
        IODelay(2);
    }
    return -10;
}

void geniStopSequencers(uintptr_t se) {
    if (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE) {
        wr32(se, BT_GENI_M_CMD_CTRL, BT_GENI_M_CMD_CANCEL);
        for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_M_CMD_ACTIVE); ++i) IODelay(2);
    }
    if (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE) {
        wr32(se, BT_GENI_S_CMD_CTRL, BT_GENI_S_CMD_CANCEL);
        for (uint32_t i = 0; i < 5000u && (rd32(se, BT_GENI_STATUS) & BT_GENI_S_CMD_ACTIVE); ++i) IODelay(2);
    }
    wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BT_GENI_S_IRQ_CLEAR, 0xFFFFFFFFu);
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

int geniUartConfigure(uintptr_t se, uint32_t baud, bool flowControl, bool loopback) {
    uint64_t freqs[BT_S6_FREQ_COUNT];
    for (unsigned i = 0; i < BT_S6_FREQ_COUNT; ++i) freqs[i] = kBtS6FreqTable[i].freq_hz;

    struct bt_uart_clock_choice clk = {};
    // On SM8250 QUPv3 (GENI 2.5), UART oversampling is 16.
    if (bt_choose_uart_clock(freqs, BT_S6_FREQ_COUNT, BT_UART_OVERSAMPLING_V2, baud, &clk) != 0) {
        return -12;
    }

    geniStopSequencers(se);
    int rcgRc = programS6Rcg(clk.level);
    if (rcgRc != 0) return rcgRc;

    wr32(se, BT_GENI_DMA_MODE_EN, 0u);  // FIFO mode
    wr32(se, BT_GENI_BYTE_GRAN, 0u);
    // 4 bytes per FIFO word, 8 bits per character (qcom_geni_serial.c).
    wr32(se, BT_GENI_TX_PACKING_CFG0, 0x00000080u | (7u << 0) | (1u << 4) | (7u << 10) | (1u << 14));
    wr32(se, BT_GENI_TX_PACKING_CFG1, (7u << 0) | (1u << 4) | (7u << 10) | (1u << 14) | (1u << 20));
    wr32(se, BT_GENI_RX_PACKING_CFG0, 0x00000080u | (7u << 0) | (1u << 4) | (7u << 10) | (1u << 14));
    wr32(se, BT_GENI_RX_PACKING_CFG1, (7u << 0) | (1u << 4) | (7u << 10) | (1u << 14) | (1u << 20));

    wr32(se, BT_UART_TX_WORD_LEN, 8u);
    wr32(se, BT_UART_RX_WORD_LEN, 8u);
    wr32(se, BT_UART_TX_STOP_BIT_LEN, BT_UART_STOP_1BIT);
    wr32(se, BT_UART_TX_PARITY_CFG, 0u);
    wr32(se, BT_UART_RX_PARITY_CFG, 0u);
    wr32(se, BT_UART_TX_TRANS_CFG, flowControl ? 0u : BT_UART_CTS_MASK);
    wr32(se, BT_UART_RX_TRANS_CFG, 0u);
    wr32(se, BT_UART_RX_STALE_CNT, 16u * 10u);
    wr32(se, BT_UART_LOOPBACK_CFG, loopback ? BT_UART_LOOPBACK_BOTH : 0u);
    wr32(se, BT_GENI_RX_RFR_WM, 12u);
    wr32(se, BT_UART_MANUAL_RFR, 0u); // hardware-controlled RFR/RTS

    // Plain RCG mode: select DFS slot 0 and apply the exact GENI clock divider.
    wr32(se, BT_GENI_CLK_SEL, 0u);
    wr32(se, BT_GENI_SER_M_CLK_CFG, bt_geni_clk_cfg(clk.div));
    wr32(se, BT_GENI_SER_S_CLK_CFG, bt_geni_clk_cfg(clk.div));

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
    wr32(se, BT_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BT_UART_TX_TRANS_LEN, static_cast<uint32_t>(len));
    wr32(se, BT_GENI_M_CMD0, BT_UART_START_TX_CMD);

    size_t sent = 0;
    while (sent < len) {
        uint32_t word = 0;
        size_t chunk = (len - sent >= 4u) ? 4u : (len - sent);
        for (size_t i = 0; i < chunk; ++i) {
            word |= static_cast<uint32_t>(data[sent + i]) << (8u * i);
        }
        uint32_t spins = 0;
        while ((rd32(se, BT_GENI_TX_FIFO_STATUS) & 0x0FFFFFFFu) >= 14u) {
            if (++spins > kPollLimit) return -21;
            IODelay(2);
        }
        wr32(se, BT_GENI_TX_FIFO0, word);
        sent += chunk;
    }

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t irq = rd32(se, BT_GENI_M_IRQ_STATUS);
        if (irq & BT_GENI_M_CMD_DONE) {
            wr32(se, BT_GENI_M_IRQ_CLEAR, irq);
            return 0;
        }
        IODelay(5);
    }
    return -22;
}

int uartReadLocked(uint8_t *buf, size_t cap, unsigned timeoutMs) {
    if (!gBt.se.va || !buf || cap == 0) return -20;
    uintptr_t se = gBt.se.va;
    size_t got = 0;
    unsigned elapsedUs = 0;
    const unsigned limitUs = timeoutMs * 1000u;

    while (got < cap && elapsedUs < limitUs) {
        uint32_t rxStat = rd32(se, BT_GENI_RX_FIFO_STATUS);
        uint32_t wc = rxStat & BT_GENI_RX_WC_MASK;
        uint32_t lastValid = (rxStat >> BT_GENI_RX_LAST_VALID_SHIFT) & 0x7u;
        bool hasLast = (rxStat & BT_GENI_RX_LAST_BIT) != 0;

        if (wc == 0u) {
            if (got > 0u && (rd32(se, BT_GENI_S_IRQ_STATUS) & BT_GENI_S_RX_LAST_IRQ)) {
                wr32(se, BT_GENI_S_IRQ_CLEAR, BT_GENI_S_RX_LAST_IRQ | BT_GENI_S_RX_WM_IRQ);
                break;
            }
            IODelay(50);
            elapsedUs += 50u;
            continue;
        }

        for (uint32_t w = 0; w < wc && got < cap; ++w) {
            uint32_t word = rd32(se, BT_GENI_RX_FIFO0);
            uint32_t nbytes = 4u;
            if (hasLast && (w + 1u == wc) && lastValid > 0u && lastValid < 4u) {
                nbytes = lastValid;
            }
            for (uint32_t b = 0; b < nbytes && got < cap; ++b) {
                buf[got++] = static_cast<uint8_t>((word >> (8u * b)) & 0xFFu);
            }
        }
        wr32(se, BT_GENI_S_IRQ_CLEAR, BT_GENI_S_RX_LAST_IRQ | BT_GENI_S_RX_WM_IRQ);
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
    if (rc) return rc;
    int got = uartReadLocked(rx, sizeof rx, 200u);
    if (got != 4) return -25;
    for (unsigned i = 0; i < 4; ++i) {
        if (rx[i] != pattern[i]) return -26;
    }
    gBt.loopbackOk = 1u;
    return 0;
}

int downloadTlvBlobLocked(const uint8_t *blob, size_t size, const char *tag) {
    struct bt_qca_tlv_info info = {};
    if (bt_parse_qca_tlv_header(blob, size, &info) != 0) {
        IOLog("PipaBluetooth: %s TLV header invalid (size=%zu)\n", tag, size);
        return -35;
    }
    uint8_t cmdBuf[BT_QCA_MAX_TLV_SEG + 8u];
    uint8_t rxBuf[32];
    size_t offset = 0;
    while (offset < size) {
        uint8_t segLen = static_cast<uint8_t>((size - offset > BT_QCA_MAX_TLV_SEG)
                                                  ? BT_QCA_MAX_TLV_SEG
                                                  : (size - offset));
        size_t pktLen = bt_build_qca_tlv_seg_cmd(cmdBuf, sizeof cmdBuf, blob + offset, segLen);
        if (!pktLen) return -36;
        int rc = uartWriteLocked(cmdBuf, pktLen);
        if (rc) return rc;
        // Wait for controller VSE/CC acknowledgement on segment download.
        int got = uartReadLocked(rxBuf, sizeof rxBuf, 200u);
        if (got < 4) return -37;
        offset += segLen;
    }
    IOLog("PipaBluetooth: downloaded %s (%u bytes, %u segments)\n", tag, info.total_len, info.segments);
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

void btBringupThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    uint32_t stage = pipa_bt_stage_req;

    // Stage 3: power-cycle QCA6390 via BT_EN (GPIO 21), issue HCI_Reset and EDL_PATCH_VER_REQ.
    IOLockLock(gBt.lock);
    int rc = geniUartConfigure(gBt.se.va, BT_INIT_BAUD, true, false);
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
        (void)geniUartConfigure(gBt.se.va, BT_INIT_BAUD, false, false);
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

    cmdLen = bt_build_qca_ver_req(cmd, sizeof cmd);
    rc = uartWriteLocked(cmd, cmdLen);
    got = rc ? 0 : uartReadLocked(rx, sizeof rx, 600u);
    if (got < 17 || bt_parse_qca_ver_evt(rx, static_cast<size_t>(got), &gBt.ver) != 0) {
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

    // Stage 4: optionally download embedded QCA6390 rampatch + NVM, switch to 3.0 Mbps, publish IOKit transport.
    if (gBt.ver.fw_rom_ver == 0x20u &&
        &pipa_bt_rampatch_fw != nullptr && &pipa_bt_rampatch_size != nullptr && pipa_bt_rampatch_size > 4u) {
        // Switch to operating baud before large TLV upload (Linux hci_qca.c qca_set_baudrate).
        cmdLen = bt_build_qca_set_baud(cmd, sizeof cmd, BT_OPER_BAUD);
        if (cmdLen && uartWriteLocked(cmd, cmdLen) == 0) {
            (void)uartReadLocked(rx, sizeof rx, 200u);
            IOSleep(20);
            if (geniUartConfigure(gBt.se.va, BT_OPER_BAUD, true, false) == 0) {
                if (downloadTlvBlobLocked(pipa_bt_rampatch_fw, pipa_bt_rampatch_size, "rampatch") == 0) {
                    gBt.patchLoaded = true;
                }
            }
        }
        if (gBt.patchLoaded && &pipa_bt_nvm_fw != nullptr && &pipa_bt_nvm_size != nullptr && pipa_bt_nvm_size > 4u) {
            if (downloadTlvBlobLocked(pipa_bt_nvm_fw, pipa_bt_nvm_size, "nvm") == 0) {
                gBt.nvmLoaded = true;
                cmdLen = bt_build_hci_reset(cmd, sizeof cmd);
                (void)uartWriteLocked(cmd, cmdLen);
                (void)uartReadLocked(rx, sizeof rx, 500u);
            }
        }
    }
    IOLockUnlock(gBt.lock);

    PipaBluetooth *svc = new PipaBluetooth;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gService = svc;
        gService->publishTelemetry();
        pipa_bt_stage_done = 4u;
        updateRow(gBt.nvmLoaded ? "ready-fw" : "ready-rom");
        IOLog("PipaBluetooth: IOKit HCI transport published (patch=%u nvm=%u baud=%u)\n",
              gBt.patchLoaded ? 1u : 0u, gBt.nvmLoaded ? 1u : 0u, gBt.currentBaud);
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
    return rc;
}

extern "C" int pipa_bt_h4_read(uint8_t *buf, size_t cap, unsigned timeout_ms) {
    if (!gBt.lock || !gBt.uartReady) return -31;
    IOLockLock(gBt.lock);
    int got = uartReadLocked(buf, cap, timeout_ms);
    IOLockUnlock(gBt.lock);
    return got;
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
    if (kernel_thread_start(btBringupThread, nullptr, &th) == kIOReturnSuccess) {
        thread_deallocate(th);
    } else {
        pipa_bt_error = -29;
        updateRow("thread-fail");
    }
}
