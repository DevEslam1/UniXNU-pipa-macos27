// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's Qualcomm WCD9380 audio codec over SoundWire v1.5.1 (swr1 RX + swr2 TX)
// and LPASS LPI TLMM for internal quad AMIC capture and analog USB-C headset playback/MBHC (paired with FSA4480).
//
// Boot argument `pipa-wcd9380=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of TLMM GPIO 32 (WCD9380 reset), LPASS LPI GPIOs 0..5, and swr1/swr2 HW version & status
//   2  configure LPASS LPI SoundWire pins (incl. LPI GPIO 5 func 2 `swr_rx_data`), pulse WCD9380 active-low reset
//      (GPIO 32 LOW 20 ms -> HIGH 20 ms), verify swr1 (0x03210000) & swr2 (0x03230000) v1.5.1 link & DevID enum
//   3  read WCD9380 DIGITAL_CHIP_ID0..3 & EFUSE_REG_0 over SoundWire command FIFO, program MICBIAS1..4 to 2750 mV
//      (0x23 per wcd-common.c), configure MBHC clock/debounce registers
//   4  publish IOKit `PipaWcd9380` service exposing quad-AMIC capture & analog USB-C headset/MBHC state +
//      `pipa_wcd9380_notify_usb_audio()` decoupled hook for FSA4480 (i2c15 @ 0x42)
//
// Safety:
//   - All MMIO polls and SoundWire FIFO waits are strictly bounded.
//   - Non-fatal if ADSP/LPASS power domains are not yet booted (records clear error stage in `pipa_wcd9380_row`).
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <pexpert/pexpert.h>
#include "Wcd9380Board.h"
#include "PipaWcd9380.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
}

char pipa_wcd9380_row[128];
volatile uint32_t pipa_wcd9380_stage_req;
volatile uint32_t pipa_wcd9380_stage_done;
volatile uint32_t pipa_wcd9380_swr1_ver;
volatile uint32_t pipa_wcd9380_swr2_ver;
volatile uint32_t pipa_wcd9380_variant;
volatile uint32_t pipa_wcd9380_micbias_mask;
volatile uint32_t pipa_wcd9380_usbc_audio_mode;
volatile uint32_t pipa_wcd9380_capture_active;
volatile int pipa_wcd9380_error;

namespace {

constexpr uint32_t kPollLimit = 20000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct WcdState {
    Region tlmmSouth, lpiTlmm, lpiSlew, swr1, swr2, rxMacro, txMacro, vaMacro;
    IOLock *lock = nullptr;
    bool hwReady = false;
    uint32_t swr1Ver = 0;
    uint32_t swr2Ver = 0;
    uint8_t rxDevNum = 0;
    uint8_t txDevNum = 0;
    uint8_t cmdId = 1u;
    uint8_t chipId[4] = {0, 0, 0, 0};
    uint8_t efuse0 = 0;
    uint32_t micbiasMask = 0;
    enum wcd_usbc_audio_mode usbAudioMode = WCD_USBC_AUDIO_NONE;
};

WcdState gWcd;
PipaWcd9380 *gService = nullptr;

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
    snprintf(pipa_wcd9380_row, sizeof pipa_wcd9380_row,
             "wcd stg=%u/%u err=%d swr1=%08x swr2=%08x rx=%u tx=%u var=%u mb=%x usb=%u %s",
             pipa_wcd9380_stage_done, pipa_wcd9380_stage_req, pipa_wcd9380_error,
             gWcd.swr1Ver, gWcd.swr2Ver, gWcd.rxDevNum, gWcd.txDevNum,
             pipa_wcd9380_variant, gWcd.micbiasMask, pipa_wcd9380_usbc_audio_mode,
             note ? note : "");
}

uint8_t nextCmdId(void) {
    uint8_t id = gWcd.cmdId++;
    if (gWcd.cmdId > SWRM_MAX_CMD_ID) gWcd.cmdId = 1u;
    return id;
}

// SoundWire v1.5.1 command FIFO single-byte read (drivers/soundwire/qcom.c).
int swrmRead8Locked(uintptr_t swrBase, uint8_t devNum, uint16_t reg, uint8_t *outVal) {
    if (!swrBase || !devNum || !outVal) return -20;
    uint8_t id = nextCmdId();
    uint32_t cmd = swrm_pack_cmd(1u, devNum, id, reg);
    wr32(swrBase, SWRM_CMD_FIFO_RD_CMD, cmd);

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(swrBase, SWRM_CMD_FIFO_STATUS);
        uint32_t rdCnt = (st >> 16) & 0x1Fu;
        if (rdCnt > 0u) {
            uint32_t word = rd32(swrBase, SWRM_CMD_FIFO_RD_FIFO_ADDR);
            if (((word >> 8) & 0xFu) == id) {
                *outVal = static_cast<uint8_t>(word & 0xFFu);
                return 0;
            }
            wr32(swrBase, SWRM_CMD_FIFO_CMD, SWRM_CMD_FIFO_FLUSH);
            break;
        }
        IODelay(5);
    }
    return -21;
}

// SoundWire v1.5.1 command FIFO single-byte write.
int swrmWrite8Locked(uintptr_t swrBase, uint8_t devNum, uint16_t reg, uint8_t val) {
    if (!swrBase || !devNum) return -20;
    uint8_t id = nextCmdId();
    uint32_t cmd = swrm_pack_cmd(val, devNum, id, reg);
    wr32(swrBase, SWRM_CMD_FIFO_WR_CMD, cmd);

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(swrBase, SWRM_CMD_FIFO_STATUS);
        uint32_t wrCnt = (st >> 8) & 0x1Fu;
        if (wrCnt == 0u) return 0;
        IODelay(5);
    }
    return -22;
}

int swrmUpdate8Locked(uintptr_t swrBase, uint8_t devNum, uint16_t reg, uint8_t mask, uint8_t val) {
    uint8_t cur = 0;
    int rc = swrmRead8Locked(swrBase, devNum, reg, &cur);
    if (rc) return rc;
    return swrmWrite8Locked(swrBase, devNum, reg, static_cast<uint8_t>((cur & ~mask) | (val & mask)));
}

// Scan SoundWire master enumerator slots (1..11) for WCD9380 `sdw20217010d00` with expected unique_id.
uint8_t findWcdSlave(uintptr_t swrBase, uint8_t expectedInstance) {
    uint32_t slvStat = rd32(swrBase, SWRM_MCP_SLV_STATUS);
    uint8_t wcdFallback = 0u, firstAttached = 0u;
    for (unsigned slot = 1u; slot <= 11u; ++slot) {
        if (swrm_slave_status(slvStat, slot) != SWRM_SLV_STATUS_ATTACHED) continue;
        if (!firstAttached) firstAttached = static_cast<uint8_t>(slot);
        // Qualcomm SWRM_ENUMERATOR_SLV_DEV_ID1/2 is 1-indexed by device slot (slot 1 = 0x538/0x53c).
        uint32_t id1 = rd32(swrBase, SWRM_ENUMERATOR_SLV_DEV_ID1(slot));
        uint32_t id2 = rd32(swrBase, SWRM_ENUMERATOR_SLV_DEV_ID2(slot));
        IOLog("PipaWcd9380: swr slot=%u id1=%08x id2=%08x\n", slot, id1, id2);
        struct wcd_sdw_dev_id devId = {};
        swrm_decode_dev_id(id1, id2, &devId);
        if (wcd_is_wcd9380_dev_id(&devId)) {
            if (devId.unique_id == expectedInstance) return static_cast<uint8_t>(slot);
            if (!wcdFallback) wcdFallback = static_cast<uint8_t>(slot);
        }
    }
    return wcdFallback ? wcdFallback : firstAttached;
}

static int enableMacroClocksOnce(void *) {
    // VA macro frame-sync generator & broadcast (required on SM8250 for TX macro fsgen).
    if (gWcd.vaMacro.va) {
        wr32(gWcd.vaMacro.va, 0x00u, rd32(gWcd.vaMacro.va, 0x00u) | 1u);
        if ((rd32(gWcd.vaMacro.va, 0x00u) & 1u) == 0u) return -11;
        wr32(gWcd.vaMacro.va, 0x04u, rd32(gWcd.vaMacro.va, 0x04u) | 3u);
        wr32(gWcd.vaMacro.va, 0x04u, (rd32(gWcd.vaMacro.va, 0x04u) & ~2u) | 1u);
        wr32(gWcd.vaMacro.va, 0x80u, rd32(gWcd.vaMacro.va, 0x80u) | 2u);
    }
    // TX macro MCLK + FS_CNT + SoundWire clock gate with reset pulse.
    if (gWcd.txMacro.va) {
        wr32(gWcd.txMacro.va, 0x90u, rd32(gWcd.txMacro.va, 0x90u) | 1u);
        wr32(gWcd.txMacro.va, 0x00u, rd32(gWcd.txMacro.va, 0x00u) | 1u);
        wr32(gWcd.txMacro.va, 0x04u, rd32(gWcd.txMacro.va, 0x04u) | 1u);
        wr32(gWcd.txMacro.va, 0x08u, rd32(gWcd.txMacro.va, 0x08u) | 2u);
        wr32(gWcd.txMacro.va, 0x08u, rd32(gWcd.txMacro.va, 0x08u) | 1u);
        wr32(gWcd.txMacro.va, 0x08u, rd32(gWcd.txMacro.va, 0x08u) & ~2u);
    }
    return 0;
}

static void wcdDelayMsCb(void *, uint32_t ms) {
    IOSleep(ms);
}

void enableMacroClocks(void) {
    // 0057/0058: retry enabling VA/TX macro clocks (bounded, 100 ms spacing).
    uint32_t attempts = 0u;
    int rc = wcd_enable_with_retry(enableMacroClocksOnce, wcdDelayMsCb, nullptr,
                                   WCD_LPI_CLK_ENABLE_RETRIES, WCD_CLK_ENABLE_RETRY_MS, &attempts);
    if (rc != 0 || attempts > 1u) {
        IOLog("PipaWcd9380: macro clk enable rc=%d attempts=%u\n", rc, attempts);
    }
}

void initSwrMaster(uintptr_t swrBase) {
    if (!swrBase) return;
    wr32(swrBase, SWRM_COMP_SW_RESET, 1u);
    IOSleep(1);
    wr32(swrBase, SWRM_MCP_FRAME_CTRL_BANK(0), (1u << 3) | 7u);  // 50 rows x 16 cols
    wr32(swrBase, SWRM_ENUMERATOR_CFG_ADDR, 1u);                  // auto-enumerate
    wr32(swrBase, SWRM_MCP_CFG_ADDR, (rd32(swrBase, SWRM_MCP_CFG_ADDR) & ~(0x1Fu << 17)) | (0x1Fu << 17));
    wr32(swrBase, SWRM_LINK_MANAGER_EE, 1u);                      // APPS EE
    wr32(swrBase, SWRM_CMD_FIFO_CFG_ADDR, 7u | (1u << 31));       // 7 retries + CONTINUE_EXEC_ON_CMD_IGNORE
    wr32(swrBase, SWRM_COMP_CFG_ADDR, SWRM_COMP_CFG_ENABLE);
    wr32(swrBase, SWRM_COMP_CFG_ADDR, SWRM_COMP_CFG_IRQ_LEVEL);
    wr32(swrBase, SWRM_INTERRUPT_CLEAR, 0xFFFFFFFFu);
    wr32(swrBase, SWRM_COMP_CFG_ADDR, SWRM_COMP_CFG_ENABLE | SWRM_COMP_CFG_IRQ_LEVEL);
    wr32(swrBase, SWRM_MCP_BUS_CTRL, SWRM_MCP_BUS_CLK_START);
}

int applyMicbiasMaskLocked(uint32_t mask);

// Configure WCD9380 internal AMIC1/AMIC3 -> ADC1/ADC2 -> SWR2 DP1 ch1+ch2 -> TX macro decimator 0 -> TX_CODEC_DMA_TX_3.
int configureMicCapturePathLocked(bool enable) {
    if (!gWcd.hwReady || !gWcd.txDevNum || !gWcd.swr2.va || !gWcd.txMacro.va) return -31;
    if (!enable) {
        wr32(gWcd.txMacro.va, 0x400u, rd32(gWcd.txMacro.va, 0x400u) | 0x10u); // mute decimator 0
        return applyMicbiasMaskLocked(0u);
    }
    const uintptr_t m = gWcd.swr2.va, tx = gWcd.txMacro.va;
    const uint8_t dev = gWcd.txDevNum;
    // 1. WCD9380 codec io_init (matching UniXNU-sheng AudioProbe.cpp & Linux wcd938x.c).
    int rc = swrmUpdate8Locked(m, dev, 0x3103u, 0x0Eu, 0x0Eu);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3103u, 0x80u, 0x80u);
    IOSleep(1);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3103u, 0x40u, 0x40u);
    IOSleep(1);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x312Au, 0x10u, 0x00u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3029u, 0xF0u, 0x80u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3001u, 0x80u, 0x80u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3001u, 0x40u, 0x40u);
    IOSleep(10);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3001u, 0x40u, 0x00u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x345Bu, 0x02u, 0x02u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x31E1u, 0xFFu, 0x14u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x31DFu, 0x1Fu, 0x08u);
    static const uint8_t fb[5] = {0x55u, 0x44u, 0x11u, 0x00u, 0x00u};
    for (unsigned i = 0; i < 5u && !rc; ++i) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x34D0u + i), fb[i]);
    static const uint16_t bcsRegs[4] = {0x306Bu, 0x306Eu, 0x3071u, 0x3074u};
    for (unsigned i = 0; i < 4u && !rc; ++i) rc = swrmUpdate8Locked(m, dev, bcsRegs[i], 0xE0u, 0xE0u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x308Fu, 0x01u, 0x00u);
    if (rc) return rc;

    // 2. 0059: AMIC1 + AMIC3 -> MICBIAS1 + MICBIAS3 at 2750 mV, ADC1 (AMIC1) + ADC2 (AMIC3), ADC clocks, gain 18/20.
    const uint32_t amicBiasMask = wcd_amic_mask_to_micbias_mask((1u << 0) | (1u << 2));
    rc = applyMicbiasMaskLocked(amicBiasMask);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3409u, 0xF0u, 0xF0u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3408u, 0x10u, 0x10u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3417u, 0x01u, 0x01u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3127u, 0x80u, 0x80u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3408u, 0x1Cu, 0x1Cu); // TX_DIV2 + ADC1 + ADC2 clocks
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3457u, 0x03u, 0x02u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Eu, 0x20u, 0x20u); // ADC1 (AMIC1)
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Fu, 0x20u, 0x20u); // ADC2 (AMIC3)
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3410u, 0xFFu, 0x33u); // ADC1 + ADC2 normal mode
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x3409u, 0x30u, 0x30u); // ADC1 + ADC2 dig clk
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Eu, 0x20u, 0x00u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Eu, 0x1Fu, 18u);   // ADC1 gain 18/20
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Fu, 0x20u, 0x00u);
    if (!rc) rc = swrmUpdate8Locked(m, dev, 0x300Fu, 0x1Fu, 18u);   // ADC2 gain 18/20
    if (rc) return rc;

    // 3. WCD9380 slave data port 1 ch 2 (both banks) + SWR2 master data port 2 (both banks).
    for (uint16_t bank = 0u; bank <= 0x10u && !rc; bank += 0x10u) {
        rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x122u + bank), 1u);
        if (!rc) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x123u + bank), 0u);
        if (!rc) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x124u + bank), 0u);
        if (!rc) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x125u + bank), 0u);
        if (!rc) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x126u + bank), 0xFFu);
        if (!rc) rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x128u + bank), 0u); // Lane 0 (LPI GPIO 1)
    }
    if (!rc) rc = swrmWrite8Locked(m, dev, 0x102u, 0u);
    if (!rc) rc = swrmWrite8Locked(m, dev, 0x103u, 0u);
    if (!rc) rc = swrmWrite8Locked(m, dev, 0x105u, 0x03u); // prepare DP1 ch1 (ADC1) + ch2 (ADC2)
    for (uint16_t bank = 0u; bank <= 0x10u && !rc; bank += 0x10u) {
        rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x120u + bank), 0x03u);
    }
    if (rc) return rc;

    for (uint32_t bank = 0u; bank < 2u; ++bank) {
        // SWRM v1.5.1 (drivers/soundwire/qcom.c): 0x1224 bits[24..31]=EN_CHAN (ch_mask 0x03 = ADC1+ADC2), 0x1228=lane_control (0=Lane 0).
        wr32(m, 0x1224u + 0x40u * bank, 0x01u | (0x03u << 24));
        wr32(m, 0x1228u + 0x40u * bank, 0x00u);
        wr32(m, 0x1234u + 0x40u * bank, 0xF0u);
        wr32(m, 0x1238u + 0x40u * bank, 0x00u);
    }
    wr32(m, 0x122Cu, 0u);

    // Trigger SoundWire v1.5.1 broadcast bank switch (SDW_SCP_FRAMECTRL_B0=0x60 / B1=0x70) so master & slave latch DP1/DP2.
    const uint32_t bankBefore = rd32(m, SWRM_MCP_STATUS) & 1u;
    const uint32_t nextBank = bankBefore ^ 1u;
    // WCD9380 wcd9380_bus_config() (wcd938x-sdw.c): set SWRS_SCP_HOST_CLK_DIV2_CTL_BANK(nextBank) = 0x01 before bank switch.
    rc = swrmWrite8Locked(m, dev, static_cast<uint16_t>(0x00E0u + 0x10u * nextBank), 0x01u);
    if (rc) return rc;
    const uint8_t frameCtrl = static_cast<uint8_t>((1u << 3) | 7u); // 50 rows x 16 cols
    wr32(m, SWRM_MCP_FRAME_CTRL_BANK(nextBank), frameCtrl);
    const uint16_t scpFrameReg = nextBank ? 0x0070u : 0x0060u;
    wr32(m, SWRM_CMD_FIFO_WR_CMD, swrm_pack_cmd(frameCtrl, 0x0Fu, SWRM_BROADCAST_CMD_ID, scpFrameReg));
    IOSleep(10);
    const uint32_t mcpAfter = rd32(m, SWRM_MCP_STATUS);

    // 4. TX macro decimator 0: SWR_MIC0 (ADC1 / AMIC1) -> 48 kHz -> TX_CODEC_DMA_TX_3, unmute after analog settling.
    wr32(tx, 0x100u, (rd32(tx, 0x100u) & ~0xFu) | 1u);
    wr32(tx, 0x104u, (rd32(tx, 0x104u) & ~3u) | 1u);
    wr32(tx, 0x404u, (rd32(tx, 0x404u) & ~((3u << 5) | (3u << 1))) | (2u << 5));
    wr32(tx, 0x400u, (rd32(tx, 0x400u) & ~0x3Fu) | 4u | 0x10u);
    wr32(tx, 0x40Cu, 0x1Au); // CDC_TX0_TX_VOL_CTL: +26 dB digital gain (alsa-ucm-conf TX_DEC0=110)
    wr32(tx, 0x400u, rd32(tx, 0x400u) | 0x20u);
    IOSleep(300);
    wr32(tx, 0x400u, rd32(tx, 0x400u) & ~0x10u);
    IOLog("PipaWcd9380: [mic] bank=%u->%u mcp=%08x tx100=%08x tx400=%08x tx40c=%08x\n",
          bankBefore, mcpAfter & 1u, mcpAfter, rd32(tx, 0x100u), rd32(tx, 0x400u), rd32(tx, 0x40Cu));
    return 0;
}

void configureLpiSwrPins(void) {
    // tx_swr_active: LPI GPIO 0 (clk func 1), 1..2 (data func 1, bus-hold keeper)
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_TX_SWR_CLK),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_TX_CLK, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_DISABLE, 0u));
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_TX_SWR_DATA0),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_TX_DATA, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_KEEPER, 0u));
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_TX_SWR_DATA1),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_TX_DATA, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_KEEPER, 0u));

    // rx_swr_active: LPI GPIO 3 (clk func 1), 4 (data func 1), 5 (data func 2!)
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_RX_SWR_CLK),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_RX_CLK, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_DISABLE, 0u));
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_RX_SWR_DATA0),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_RX_DATA0, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_KEEPER, 0u));
    wr32(gWcd.lpiTlmm.va, wcd_lpi_cfg_offset(WCD_LPI_RX_SWR_DATA1),
         wcd_lpi_pin_cfg(WCD_LPI_FUNC_RX_DATA1, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_KEEPER, 0u));

    // Slew-rate = 1 on all 6 SWR pins (slew offsets 0, 2, 4, 8, 10, 12 in LPI_SLEW_RATE_CTL_REG).
    if (gWcd.lpiSlew.va) {
        uint32_t slew = rd32(gWcd.lpiSlew.va, WCD_LPI_SLEW_CTL_REG);
        const unsigned shifts[6] = {0u, 2u, 4u, 8u, 10u, 12u};
        for (unsigned i = 0; i < 6u; ++i) {
            slew = (slew & ~(3u << shifts[i])) | (1u << shifts[i]);
        }
        wr32(gWcd.lpiSlew.va, WCD_LPI_SLEW_CTL_REG, slew);
    }
}

void pulseWcdResetGpio(void) {
    // Active-low reset on TLMM GPIO 32 (SOUTH): assert LOW 20 ms -> release HIGH 20 ms.
    uint32_t off = WCD_GPIO_RESET * WCD_TLMM_STRIDE;
    wr32(gWcd.tlmmSouth.va, off, (1u << 9)); // GPIO func 0, output enable
    wr32(gWcd.tlmmSouth.va, off + 4u, 0u);
    IOSleep(20);
    wr32(gWcd.tlmmSouth.va, off + 4u, 2u);
    IOSleep(20);
}

int applyMicbiasMaskLocked(uint32_t mask) {
    if (!gWcd.hwReady || !gWcd.txDevNum) return -31;
    int vout = wcd_micb_mv_to_vout(WCD_PIPA_MICB_MV);
    if (vout < 0) return -32;
    const uint16_t regs[4] = {
        WCD_REG_ANA_MICB1, WCD_REG_ANA_MICB2, WCD_REG_ANA_MICB3, WCD_REG_ANA_MICB4
    };
    int lastRc = 0;
    for (unsigned i = 0; i < 4u; ++i) {
        unsigned mode = (mask & (1u << i)) ? WCD_MICB_ENABLE : WCD_MICB_DISABLE;
        uint8_t val = wcd_micb_reg_val(mode, static_cast<uint8_t>(vout));
        int rc = swrmWrite8Locked(gWcd.swr2.va, gWcd.txDevNum, regs[i], val);
        if (rc) lastRc = rc;
    }
    if (!lastRc) {
        gWcd.micbiasMask = mask & 0xFu;
        pipa_wcd9380_micbias_mask = gWcd.micbiasMask;
    }
    return lastRc;
}

int mapHardware(void) {
    if (!mapRegion(WCD_TLMM_BASE + WCD_TLMM_SOUTH, 0x30000ULL, gWcd.tlmmSouth)) return -1;
    if (!mapRegion(WCD_LPASS_TLMM_BASE, WCD_LPASS_TLMM_SIZE, gWcd.lpiTlmm)) return -2;
    if (!mapRegion(WCD_LPASS_SLEW_BASE, WCD_LPASS_SLEW_SIZE, gWcd.lpiSlew)) return -3;
    if (!mapRegion(WCD_SWR1_BASE, WCD_SWR1_SIZE, gWcd.swr1)) return -4;
    if (!mapRegion(WCD_SWR2_BASE, WCD_SWR2_SIZE, gWcd.swr2)) return -5;
    (void)mapRegion(WCD_RXMACRO_BASE, WCD_RXMACRO_SIZE, gWcd.rxMacro);
    (void)mapRegion(WCD_TXMACRO_BASE, WCD_TXMACRO_SIZE, gWcd.txMacro);
    (void)mapRegion(WCD_VAMACRO_BASE, WCD_VAMACRO_SIZE, gWcd.vaMacro);
    return 0;
}

} // namespace

OSDefineMetaClassAndStructors(PipaWcd9380, IOService)

bool PipaWcd9380::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaWcd9380");
    setProperty("compatible", "qcom,wcd9380-codec");
    setProperty("AudioDeviceUID", "Codec");
    setProperty("SoundWireSlaveID", "sdw20217010d00");
    setProperty("MicBiasMV", static_cast<uint64_t>(WCD_PIPA_MICB_MV), 32);
    setProperty("MaxInputChannelCount", static_cast<uint64_t>(WCD_HAL_CODEC_MAX_IN_CH), 32);
    setProperty("CustomMaxInPropFourCC", static_cast<uint64_t>(WCD_HAL_FOURCC_MCCS), 32);
    publishTelemetry();
    registerService();
    return true;
}

void PipaWcd9380::stop(IOService *provider) {
    IOService::stop(provider);
}

void PipaWcd9380::publishTelemetry(void) {
    setProperty("SWR1Version", static_cast<uint64_t>(gWcd.swr1Ver), 32);
    setProperty("SWR2Version", static_cast<uint64_t>(gWcd.swr2Ver), 32);
    setProperty("RXSlaveDevNum", static_cast<uint64_t>(gWcd.rxDevNum), 32);
    setProperty("TXSlaveDevNum", static_cast<uint64_t>(gWcd.txDevNum), 32);
    setProperty("CodecVariant", static_cast<uint64_t>(pipa_wcd9380_variant), 32);
    setProperty("MicBiasMask", static_cast<uint64_t>(gWcd.micbiasMask), 32);
    setProperty("USBCAnalogAudioMode", static_cast<uint64_t>(gWcd.usbAudioMode), 32);
    setProperty("CaptureActive", pipa_wcd9380_capture_active != 0u);
}

IOReturn PipaWcd9380::setProperties(OSObject *properties) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict) return kIOReturnBadArgument;
    if (OSBoolean *cap = OSDynamicCast(OSBoolean, dict->getObject("capture-active"))) {
        pipa_wcd9380_capture_active = cap->isTrue() ? 1u : 0u;
    }
    if (OSNumber *mb = OSDynamicCast(OSNumber, dict->getObject("micbias-mask"))) {
        if (pipa_wcd9380_set_micbias(mb->unsigned32BitValue())) return kIOReturnIOError;
    }
    if (OSNumber *um = OSDynamicCast(OSNumber, dict->getObject("usbc-audio-mode"))) {
        if (pipa_wcd9380_notify_usb_audio(static_cast<enum wcd_usbc_audio_mode>(um->unsigned32BitValue()))) {
            return kIOReturnIOError;
        }
    }
    publishTelemetry();
    return kIOReturnSuccess;
}

extern "C" int pipa_wcd9380_set_micbias(uint32_t mask) {
    if (!gWcd.lock || !gWcd.hwReady) return -31;
    IOLockLock(gWcd.lock);
    int rc = applyMicbiasMaskLocked(mask);
    updateRow("micbias");
    IOLockUnlock(gWcd.lock);
    if (!rc && gService) gService->publishTelemetry();
    return rc;
}

extern "C" int pipa_wcd9380_select_mic_sources(const uint32_t *fourccs, size_t count) {
    uint32_t mask = wcd_mic_sources_to_bias_mask(fourccs, count);
    pipa_wcd9380_capture_active = (mask != 0u) ? 1u : 0u;
    return pipa_wcd9380_set_micbias(mask);
}

extern "C" int pipa_wcd9380_notify_usb_audio(enum wcd_usbc_audio_mode mode) {
    if (!gWcd.lock) return -31;
    IOLockLock(gWcd.lock);
    gWcd.usbAudioMode = mode;
    pipa_wcd9380_usbc_audio_mode = static_cast<uint32_t>(mode);
    int rc = 0;
    if (gWcd.hwReady && gWcd.txDevNum) {
        // Enable MICBIAS2 (headset mic) and MBHC mechanical detect on analog USB-C attach; disable on detach.
        uint32_t wantMask = (mode == WCD_USBC_AUDIO_NONE)
                                ? (gWcd.micbiasMask & ~(1u << 1))
                                : (gWcd.micbiasMask | (1u << 1));
        rc = applyMicbiasMaskLocked(wantMask);
        if (!rc) {
            uint8_t mech = (mode == WCD_USBC_AUDIO_NONE) ? 0u : static_cast<uint8_t>(WCD_MBHC_MECH_INS_MASK);
            (void)swrmWrite8Locked(gWcd.swr2.va, gWcd.txDevNum, WCD_REG_ANA_MBHC_MECH, mech);
            uint8_t r1 = 0, r2 = 0, r3 = 0;
            (void)swrmRead8Locked(gWcd.swr2.va, gWcd.txDevNum, WCD_REG_ANA_MBHC_RESULT_1, &r1);
            (void)swrmRead8Locked(gWcd.swr2.va, gWcd.txDevNum, WCD_REG_ANA_MBHC_RESULT_2, &r2);
            (void)swrmRead8Locked(gWcd.swr2.va, gWcd.txDevNum, WCD_REG_ANA_MBHC_RESULT_3, &r3);
            IOLog("PipaWcd9380: [mbhc] usb=%u micbias=0x%x mech=%02x res=%02x/%02x/%02x rc=%d\n",
                  static_cast<unsigned>(mode), gWcd.micbiasMask, mech, r1, r2, r3, rc);
        }
    }
    updateRow(mode == WCD_USBC_AUDIO_NONE ? "usb-detach" : "usb-attach");
    IOLockUnlock(gWcd.lock);
    if (gService) gService->publishTelemetry();
    return rc;
}

extern "C" void pipa_wcd9380_probe(void) {
    if (gWcd.hwReady || pipa_wcd9380_stage_done >= 2u) return;

    uint32_t stage = 0u;
    const bool hasExplicit = PE_parse_boot_argn("pipa-wcd9380", &stage, sizeof stage) != 0;
    if (!hasExplicit) {
        uint32_t adspStage = 0u;
        PE_parse_boot_argn("adsp", &adspStage, sizeof adspStage);
        if (adspStage >= 3u) stage = 4u; // Auto-enable quad AMIC + MBHC alongside active ADSP without extra boot args
    }
    pipa_wcd9380_stage_req = stage;
    if (stage == 0u) return;

    if (!gWcd.lock) {
        gWcd.lock = IOLockAlloc();
        if (!gWcd.lock) {
            pipa_wcd9380_error = -1;
            updateRow("lock-fail");
            return;
        }
    }

    int rc = 0;
    if (!gWcd.swr1.va) {
        rc = mapHardware();
        if (rc) {
            pipa_wcd9380_error = rc;
            updateRow("map-fail");
            IOLog("PipaWcd9380: MMIO map failed (%d)\n", rc);
            return;
        }
    }

    // When stage >= 2 and re-probing after ADSP LPASS vote, gate on VA/TX macro clocks before reading SWR2.
    if (stage >= 2u && pipa_wcd9380_stage_done >= 1u) {
        enableMacroClocks();
        IOSleep(2);
    }

    // Stage 1: snapshot of GPIO 32, LPI pins 0..5, and SWR1/SWR2 HW versions & params.
    uint32_t rstIo = rd32(gWcd.tlmmSouth.va, WCD_GPIO_RESET * WCD_TLMM_STRIDE + 4u);
    gWcd.swr1Ver = rd32(gWcd.swr1.va, SWRM_COMP_HW_VERSION);
    gWcd.swr2Ver = rd32(gWcd.swr2.va, SWRM_COMP_HW_VERSION);
    pipa_wcd9380_swr1_ver = gWcd.swr1Ver;
    pipa_wcd9380_swr2_ver = gWcd.swr2Ver;
    uint32_t p1 = rd32(gWcd.swr1.va, SWRM_COMP_PARAMS);
    uint32_t p2 = rd32(gWcd.swr2.va, SWRM_COMP_PARAMS);
    IOLog("PipaWcd9380: stage1 rst=%x swr1=%08x(dout=%u) swr2=%08x(din=%u)\n",
          rstIo & 3u, gWcd.swr1Ver, swrm_params_dout_ports(p1),
          gWcd.swr2Ver, swrm_params_din_ports(p2));
    pipa_wcd9380_stage_done = 1u;
    updateRow("snap");
    if (stage < 2u) return;

    // Stage 2: configure LPI SWR pins, pulse WCD9380 reset, start SWR2 v1.5.1 master, and enumerate WCD9380 TX slave.
    if (gWcd.swr2Ver != SWRM_VERSION_1_5_1) {
        pipa_wcd9380_error = -15;
        if (gWcd.swr1Ver == 0u && gWcd.swr2Ver == 0u) {
            updateRow("swr-deferred");
            IOLog("PipaWcd9380: LPASS/SWRM not powered yet (swr1=0 swr2=0), deferring stage2\n");
        } else {
            updateRow("swr-ver-mismatch");
            IOLog("PipaWcd9380: expected SWRM v1.5.1 (0x%08x), got swr1=0x%08x swr2=0x%08x\n",
                  SWRM_VERSION_1_5_1, gWcd.swr1Ver, gWcd.swr2Ver);
        }
        return;
    }

    configureLpiSwrPins();
    pulseWcdResetGpio();
    initSwrMaster(gWcd.swr2.va);
    if (gWcd.swr1Ver == SWRM_VERSION_1_5_1) initSwrMaster(gWcd.swr1.va);

    for (unsigned wait = 0u; wait < 100u && !gWcd.txDevNum; ++wait) {
        IOSleep(5);
        gWcd.txDevNum = findWcdSlave(gWcd.swr2.va, WCD_SDW_TX_INSTANCE);
        if (gWcd.swr1Ver == SWRM_VERSION_1_5_1 && !gWcd.rxDevNum) {
            gWcd.rxDevNum = findWcdSlave(gWcd.swr1.va, WCD_SDW_RX_INSTANCE);
        }
    }
    if (!gWcd.txDevNum) {
        pipa_wcd9380_error = -16;
        updateRow("sdw-not-enum");
        IOLog("PipaWcd9380: WCD9380 SoundWire TX slave not enumerated (rx=%u tx=%u slv=%08x)\n",
              gWcd.rxDevNum, gWcd.txDevNum, rd32(gWcd.swr2.va, SWRM_MCP_SLV_STATUS));
        return;
    }
    pipa_wcd9380_stage_done = 2u;
    updateRow("sdw-enum");
    if (stage < 3u) return;

    // Stage 3: probe WCD9380 CHIP_ID0..3 & EFUSE_REG_0 over SWR2 FIFO; program MICBIAS1..4 (2750 mV).
    IOLockLock(gWcd.lock);
    for (unsigned i = 0; i < 4u; ++i) {
        rc = swrmRead8Locked(gWcd.swr2.va, gWcd.txDevNum, static_cast<uint16_t>(WCD_REG_DIGITAL_CHIP_ID0 + i),
                             &gWcd.chipId[i]);
        if (rc) break;
    }
    if (!rc) {
        rc = swrmRead8Locked(gWcd.swr2.va, gWcd.txDevNum, WCD_REG_DIGITAL_EFUSE_REG_0, &gWcd.efuse0);
    }
    if (!rc) {
        pipa_wcd9380_variant = wcd_decode_variant(gWcd.efuse0);
        gWcd.hwReady = true;
        // Pre-program VOUT = 2750 mV on MICBIAS1..4 (all disabled until capture or headset attach).
        rc = applyMicbiasMaskLocked(0u);
    }
    IOLockUnlock(gWcd.lock);
    if (rc) {
        pipa_wcd9380_error = rc;
        updateRow("codec-fail");
        IOLog("PipaWcd9380: stage3 codec-fail rc=%d fifo_st=%08x\n", rc, rd32(gWcd.swr2.va, SWRM_CMD_FIFO_STATUS));
        return;
    }
    pipa_wcd9380_stage_done = 3u;
    updateRow("codec-ok");
    IOLog("PipaWcd9380: chipId=%02x%02x%02x%02x efuse0=%02x variant=%u\n",
          gWcd.chipId[0], gWcd.chipId[1], gWcd.chipId[2], gWcd.chipId[3],
          gWcd.efuse0, pipa_wcd9380_variant);
    if (stage < 4u) return;

    // Stage 4: publish IOKit PipaWcd9380 service.
    PipaWcd9380 *svc = new PipaWcd9380;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gService = svc;
        gService->publishTelemetry();
        pipa_wcd9380_stage_done = 4u;
        updateRow("published");
        IOLog("PipaWcd9380: IOKit service published (rx=%u tx=%u var=%u)\n",
              gWcd.rxDevNum, gWcd.txDevNum, pipa_wcd9380_variant);
    } else {
        if (svc) svc->release();
        pipa_wcd9380_error = -40;
        updateRow("iokit-fail");
    }
}

extern "C" int pipa_wcd9380_capture_set(int active) {
    pipa_wcd9380_capture_active = active ? 1u : 0u;
    if (!gWcd.lock || !gWcd.hwReady) return active ? -19 : 0;
    IOLockLock(gWcd.lock);
    int rc = configureMicCapturePathLocked(active != 0);
    updateRow(active ? "mic-on" : "mic-off");
    IOLockUnlock(gWcd.lock);
    if (gService) gService->publishTelemetry();
    IOLog("PipaWcd9380: [mic] capture=%d micbias=0x%x rc=%d\n", active ? 1 : 0, gWcd.micbiasMask, rc);
    return rc;
}