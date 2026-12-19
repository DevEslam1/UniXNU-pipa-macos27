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
    wr32(swrBase, SWRM_CMD_FIFO_CMD, SWRM_CMD_FIFO_FLUSH);

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(swrBase, SWRM_CMD_FIFO_STATUS);
        uint32_t rdCnt = (st >> 16) & 0x1Fu;
        if (rdCnt > 0u) {
            uint32_t word = rd32(swrBase, SWRM_CMD_FIFO_RD_FIFO_ADDR);
            if (((word >> 8) & 0xFu) == id) {
                *outVal = static_cast<uint8_t>(word & 0xFFu);
                return 0;
            }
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
    wr32(swrBase, SWRM_CMD_FIFO_CMD, SWRM_CMD_FIFO_FLUSH);

    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t st = rd32(swrBase, SWRM_CMD_FIFO_STATUS);
        uint32_t wrCnt = (st >> 8) & 0x1Fu;
        if (wrCnt == 0u) return 0;
        IODelay(5);
    }
    return -22;
}

// Scan SoundWire master enumerator slots (1..11) for WCD9380 `sdw20217010d00` with expected unique_id.
uint8_t findWcdSlave(uintptr_t swrBase, uint8_t expectedInstance) {
    uint32_t slvStat = rd32(swrBase, SWRM_MCP_SLV_STATUS);
    for (unsigned slot = 1u; slot <= 11u; ++slot) {
        if (swrm_slave_status(slvStat, slot) != SWRM_SLV_STATUS_ATTACHED) continue;
        uint32_t id1 = rd32(swrBase, SWRM_ENUMERATOR_SLV_DEV_ID1(slot - 1u));
        uint32_t id2 = rd32(swrBase, SWRM_ENUMERATOR_SLV_DEV_ID2(slot - 1u));
        struct wcd_sdw_dev_id devId = {};
        swrm_decode_dev_id(id1, id2, &devId);
        if (wcd_is_wcd9380_dev_id(&devId) && devId.unique_id == expectedInstance) {
            return static_cast<uint8_t>(slot);
        }
    }
    return 0u;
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
    PE_parse_boot_argn("pipa-wcd9380", &stage, sizeof stage);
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

    // Stage 1: read-only snapshot of GPIO 32, LPI pins 0..5, and SWR1/SWR2 HW versions & params.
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

    // Stage 2: configure LPI SWR pins, pulse WCD9380 reset, verify SWR1/SWR2 v1.5.1 and DevID enumeration.
    if (gWcd.swr1Ver != SWRM_VERSION_1_5_1 || gWcd.swr2Ver != SWRM_VERSION_1_5_1) {
        pipa_wcd9380_error = -15;
        updateRow("swr-ver-mismatch");
        IOLog("PipaWcd9380: expected SWRM v1.5.1 (0x%08x), got swr1=0x%08x swr2=0x%08x\n",
              SWRM_VERSION_1_5_1, gWcd.swr1Ver, gWcd.swr2Ver);
        return;
    }

    configureLpiSwrPins();
    pulseWcdResetGpio();

    gWcd.rxDevNum = findWcdSlave(gWcd.swr1.va, WCD_SDW_RX_INSTANCE);
    gWcd.txDevNum = findWcdSlave(gWcd.swr2.va, WCD_SDW_TX_INSTANCE);
    if (!gWcd.rxDevNum || !gWcd.txDevNum) {
        pipa_wcd9380_error = -16;
        updateRow("sdw-not-enum");
        IOLog("PipaWcd9380: WCD9380 SoundWire slaves not enumerated (rx=%u tx=%u)\n",
              gWcd.rxDevNum, gWcd.txDevNum);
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
    if (!gWcd.hwReady) return active ? -19 : 0;
    // Enable MICBIAS1 + MICBIAS3 (bits 0 and 2 -> internal primary/front AMICs) during capture.
    const uint32_t mask = active ? ((1u << 0) | (1u << 2)) : 0u;
    int rc = pipa_wcd9380_set_micbias(mask);
    if (gService) gService->publishTelemetry();
    IOLog("PipaWcd9380: [mic] capture=%d micbias=0x%x rc=%d\n", active ? 1 : 0, mask, rc);
    return rc;
}
