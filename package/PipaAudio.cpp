// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's internal audio subsystem:
//   - Quad Awinic AW88261 smart speaker amplifiers on i2c1 (0x36, 0x37) and i2c3 (0x34, 0x35)
//   - LPASS Tertiary TDM pinmux (TLMM WEST GPIOs 133/134/135 func 1, GPIO 137 func 3 = mi2s2_data1)
//   - LPASS / ADSP / SoundWire / WCD9380 readiness survey (adsp@17300000, adsp_mem@8bb00000, rx/tx/va macros, swr1/2)
//   - Hardware control layer for AW88261 amps (`pipa_audio_amps`, `pipa_audio_line`, `pipa_audio_line_poll`);
//     active macOS 27 PCM streaming is owned exclusively by `PipaSound.cpp` + `PipaSoundService.cpp` + `hal/PipaAudioPlugIn.c`.
//   - Optional stage-5 `PipaAudioDevice` / `PipaAudioEngine` IOKit bridge is legacy telemetry/iOS shim only.
//
// Boot argument `pipa-audio=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of GCC wrap0/s1/s3 clocks, TLMM pins, GENI I2C1/I2C3 revisions, and LPASS/ADSP windows
//   2  vote QUP0 + SE1 + SE3 clocks, configure I2C1/I2C3 and Tertiary TDM pins, verify GENI_SE_I2C on both buses
//   3  pulse active-high reset on all 4 AW88261 amps, probe 16-bit big-endian CHIP_ID (0x2113/0x2013), read SYSST/SYSCTRL,
//      keep amps muted/powered down
//   4  validate & load AW88261 ACF tuning (`aw882xx_acf.bin`, CRC-8 poly 0x8C + byte-sum) or safe Linux TDM fallback,
//      enforce safe initial -12.0 dB attenuation cap (0x0080), verify LPASS/ADSP windows
//   5  publish `PipaAudioDevice` + `PipaAudioEngine` IOKit CoreAudio bridge with hardware volume & mute controls
//
// Safety:
//   - Amps default to hard-muted (`AW_SYSCTRL_HMUTE = BIT(8)`) with -12.0 dB floor (`AW_VOL_SAFE_CAP_STEPS = 96`)
//     until CoreAudio explicitly unmutes/starts a stream.
//   - All MMIO/I2C polls are strictly bounded.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include "AudioBoard.h"
#include "PipaAudio.h"
#include "PipaAdsp.h"
#include "PipaApr.h"
#include "PipaSound.h"
#include <sys/errno.h>

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
}

char pipa_audio_row[128];
char pipa_audio_tune_row[192];
volatile uint32_t pipa_audio_stage_req;
volatile uint32_t pipa_audio_stage_done;
volatile uint32_t pipa_audio_amps_probed;
volatile uint32_t pipa_audio_amps_active;
volatile uint32_t pipa_audio_volume_pct = 50u;
volatile int32_t  pipa_audio_volume_db_tenths = -240;
volatile uint32_t pipa_audio_muted = 1u;
volatile uint32_t pipa_audio_silence_automute = 1u;
volatile uint32_t pipa_audio_peak_sample;
volatile uint32_t pipa_audio_iv2ch_active;
volatile int pipa_audio_error;

namespace {

constexpr uint32_t kPollLimit = 50000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct AmpRuntime {
    bool probed = false;
    bool configured = false;
    bool acfLoaded = false;
    uint16_t chipId = 0;
    uint16_t sysSt = 0;
    uint16_t sysCtrl = AW_SYSCTRL_ACTIVE_DEF;
};

struct AudioState {
    Region gccVote, gccWrap0, gccCore0;
    Region tlmmWest, tlmmSouth, tlmmNorth;
    Region i2c1, i2c3;
    Region adsp, rxMacro, txMacro, vaMacro, swr1, swr2;
    IOLock *lock = nullptr;
    AmpRuntime amps[AUD_AMP_COUNT];
    bool hwReady = false;
    bool streaming = false;
    bool iv2chActive = false;
    bool allowFullScale = false;
    unsigned volumePct = 50u;
    int32_t volumeDbTenths = -240;
    bool useDbCurve = false;
    bool muted = true;
    struct aud_pcm_guard_state pcmGuard = { 0ULL, 0ULL, 0ULL, 0u, 1u };
    uint32_t fwRev1 = 0;
    uint32_t fwRev3 = 0;
    uint32_t lpassMask = 0;
};

AudioState gAud;
PipaAudioDevice *gAudioDev = nullptr;

// Safe fallback AW88261 register table for TERTIARY_TDM_RX_0 (derived from Linux aw88261.c & pipa aw882xx_acf.bin).
struct AwRegPair {
    uint8_t reg;
    uint16_t val;
};

constexpr AwRegPair kFallbackRegs[] = {
    { AW_REG_SYSINTM,  0xFFFFu },
    { AW_REG_SYSCTRL2, 0x0080u }, // -12.0 dB safe attenuation cap
    { AW_REG_I2SCTRL1, 0x34E8u }, // 48 kHz TDM/I2S format
    { AW_REG_I2SCTRL2, 0x3000u },
    { AW_REG_I2SCTRL3, 0x00F6u },
};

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

uintptr_t tileBaseForGpio(unsigned gpio) {
    uint32_t tile = aud_tlmm_tile(gpio);
    if (tile == AUD_TILE_WEST) return gAud.tlmmWest.va;
    if (tile == AUD_TILE_SOUTH) return gAud.tlmmSouth.va;
    return gAud.tlmmNorth.va;
}

void writeGpioCfg(unsigned gpio, uint32_t cfg) {
    uintptr_t base = tileBaseForGpio(gpio);
    if (base) wr32(base, gpio * AUD_GPIO_STRIDE, cfg);
}

void writeGpioOut(unsigned gpio, bool high) {
    uintptr_t base = tileBaseForGpio(gpio);
    if (base) wr32(base, gpio * AUD_GPIO_STRIDE + 4u, high ? 2u : 0u);
}

void updateRow(const char *note) {
    snprintf(pipa_audio_row, sizeof pipa_audio_row,
             "aud stg=%u/%u err=%d amps=%u/%u vol=%u mute=%u lpass=%x %s",
             pipa_audio_stage_done, pipa_audio_stage_req, pipa_audio_error,
             pipa_audio_amps_probed, pipa_audio_amps_active,
             pipa_audio_volume_pct, pipa_audio_muted, gAud.lpassMask, note ? note : "");
}

int waitClkReady(uintptr_t base, uint32_t offset, bool allowHwcg) {
    uint32_t last = 0;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        last = rd32(base, offset);
        if ((last & AUD_CBCR_CLK_OFF) == 0u || (allowHwcg && (last & 2u) != 0u)) return 0;
        IODelay(2);
    }
    IOLog("PipaAudio: clk timeout off=0x%x val=%08x\n", offset, last);
    return -10;
}

void geniCancelCmd(uintptr_t se) {
    wr32(se, AUD_GENI_M_CMD_CTRL, (1u << 2));
    for (uint32_t i = 0; i < 5000u; ++i) {
        uint32_t irq = rd32(se, AUD_GENI_M_IRQ_STATUS);
        if (irq & (1u << 4)) {
            wr32(se, AUD_GENI_M_IRQ_CLEAR, irq);
            return;
        }
        IODelay(2);
    }
    wr32(se, AUD_GENI_M_CMD_CTRL, (1u << 1));
    IODelay(20);
    wr32(se, AUD_GENI_M_IRQ_CLEAR, rd32(se, AUD_GENI_M_IRQ_STATUS));
}

void geniI2cInit(uintptr_t se) {
    if (rd32(se, AUD_GENI_STATUS) & 1u) geniCancelCmd(se);
    wr32(se, AUD_GENI_DMA_MODE_EN, 0u);
    wr32(se, AUD_GENI_BYTE_GRAN, 0u);
    wr32(se, AUD_GENI_TX_PACK0, AUD_GENI_I2C_PACK_0);
    wr32(se, AUD_GENI_TX_PACK1, AUD_GENI_I2C_PACK_1);
    wr32(se, AUD_GENI_RX_PACK0, AUD_GENI_I2C_PACK_0);
    wr32(se, AUD_GENI_RX_PACK1, AUD_GENI_I2C_PACK_1);
    wr32(se, AUD_GENI_SER_M_CLK_CFG, 1u | (AUD_I2C_400K_CLK_DIV << 4));
    wr32(se, AUD_I2C_SCL_COUNTERS, AUD_I2C_400K_SCL_CNT);
    wr32(se, AUD_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
}

int geniI2cWait(uintptr_t se) {
    constexpr uint32_t kErrMask = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 10) | (1u << 12) | (1u << 13);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t irq = rd32(se, AUD_GENI_M_IRQ_STATUS);
        if (irq & kErrMask) {
            wr32(se, AUD_GENI_M_IRQ_CLEAR, irq);
            geniCancelCmd(se);
            return -20;
        }
        if (irq & 1u) {
            wr32(se, AUD_GENI_M_IRQ_CLEAR, irq);
            return 0;
        }
        IODelay(5);
    }
    geniCancelCmd(se);
    return -21;
}

uintptr_t i2cBaseForAmp(const struct aud_amp_desc &d) {
    return (d.i2c_bus == 1u) ? gAud.i2c1.va : gAud.i2c3.va;
}

// AW88261 uses 8-bit register address + 16-bit big-endian data over I2C.
int awWriteReg16Locked(const struct aud_amp_desc &d, uint8_t reg, uint16_t val) {
    uintptr_t se = i2cBaseForAmp(d);
    if (!se) return -30;
    uint32_t word = static_cast<uint32_t>(reg) |
                    (static_cast<uint32_t>((val >> 8) & 0xFFu) << 8) |
                    (static_cast<uint32_t>(val & 0xFFu) << 16);
    uint32_t cmd = (1u << 27) | (static_cast<uint32_t>(d.i2c_addr & 0x7Fu) << 9);
    wr32(se, AUD_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, AUD_I2C_TX_TRANS_LEN, 3u);
    wr32(se, AUD_GENI_M_CMD0, cmd);
    wr32(se, AUD_GENI_TX_FIFO0, word);
    return geniI2cWait(se);
}

int awReadReg16Locked(const struct aud_amp_desc &d, uint8_t reg, uint16_t *outVal) {
    uintptr_t se = i2cBaseForAmp(d);
    if (!se || !outVal) return -30;
    // Phase 1: write 1-byte reg with STOP_STRETCH (bit 2).
    uint32_t wrCmd = (1u << 27) | (static_cast<uint32_t>(d.i2c_addr & 0x7Fu) << 9) | (1u << 2);
    wr32(se, AUD_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, AUD_I2C_TX_TRANS_LEN, 1u);
    wr32(se, AUD_GENI_M_CMD0, wrCmd);
    wr32(se, AUD_GENI_TX_FIFO0, static_cast<uint32_t>(reg));
    int rc = geniI2cWait(se);
    if (rc) return rc;

    // Phase 2: read 2 bytes (MSB first).
    uint32_t rdCmd = (2u << 27) | (static_cast<uint32_t>(d.i2c_addr & 0x7Fu) << 9);
    wr32(se, AUD_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, AUD_I2C_RX_TRANS_LEN, 2u);
    wr32(se, AUD_GENI_M_CMD0, rdCmd);
    rc = geniI2cWait(se);
    if (rc) return rc;

    if (!(rd32(se, AUD_GENI_RX_FIFO_STATUS) & AUD_GENI_RX_FIFO_WORDS)) return -22;
    uint32_t word = rd32(se, AUD_GENI_RX_FIFO0);
    uint8_t msb = static_cast<uint8_t>(word & 0xFFu);
    uint8_t lsb = static_cast<uint8_t>((word >> 8) & 0xFFu);
    *outVal = static_cast<uint16_t>((static_cast<uint16_t>(msb) << 8) | lsb);
    return 0;
}

void resetAmpGpio(const struct aud_amp_desc &d) {
    writeGpioCfg(d.reset_gpio, aud_pin_cfg(AUD_FUNC_GPIO, AUD_DRIVE_2MA, 0u, 1u));
    writeGpioOut(d.reset_gpio, false);
    IOSleep(2);
    writeGpioOut(d.reset_gpio, true);
    IOSleep(3);
}

int configureAmpLocked(unsigned idx) {
    const struct aud_amp_desc &d = kPipaAmps[idx];
    AmpRuntime &rt = gAud.amps[idx];
    if (!rt.probed) return -32;

    // Soft reset and keep muted/powered-down while programming registers.
    (void)awWriteReg16Locked(d, AW_REG_ID, AW_SOFT_RESET_VAL);
    IOSleep(2);

    uint32_t minCap = aw_safe_cap_steps(gAud.iv2chActive ? 1 : 0, gAud.allowFullScale ? 1 : 0);
    uint16_t safeVol = aw_percent_to_vol_reg(gAud.volumePct, minCap);
    bool usedAcf = false;

    if (&pipa_audio_acf_fw != nullptr && &pipa_audio_acf_size != nullptr && pipa_audio_acf_size >= AW_ACF_HDR_SIZE) {
        struct aw_acf_dde_summary dde = {};
        if (aw_acf_find_reg_dde(pipa_audio_acf_fw, pipa_audio_acf_size, d.index, AW_ACF_PROFILE_MUSIC, &dde) == 0) {
            const uint8_t *regTable = pipa_audio_acf_fw + dde.data_offset + AW_ACF_BIN_HDR_SIZE;
            for (uint32_t r = 0; r < dde.reg_count; ++r) {
                uint16_t addr = aud_le16(regTable + r * 4u);
                uint16_t val  = aud_le16(regTable + r * 4u + 2u);
                if (addr > AW_REG_MAX || addr == AW_REG_ID || addr == AW_REG_SYSST || addr == AW_REG_SYSINT) continue;
                if (addr == AW_REG_SYSCTRL) {
                    rt.sysCtrl = val;
                    val = static_cast<uint16_t>(val | AW_SYSCTRL_HMUTE | AW_SYSCTRL_PWDN | AW_SYSCTRL_AMPPD);
                } else if (addr == AW_REG_SYSCTRL2) {
                    val = static_cast<uint16_t>((val & ~AW_VOL_MASK) | safeVol);
                } else if (gAud.iv2chActive && addr == AW_REG_I2SCTRL1) {
                    val = aw_iv2ch_i2sctrl1(d.channel);
                } else if (gAud.iv2chActive && addr == AW_REG_I2SCTRL2) {
                    val = aw_iv2ch_i2sctrl2(d.channel);
                } else if (gAud.iv2chActive && addr == AW_REG_I2SCTRL3) {
                    val = aw_iv2ch_i2sctrl3(d.channel);
                }
                int rc = awWriteReg16Locked(d, static_cast<uint8_t>(addr), val);
                if (rc) return rc;
            }
            usedAcf = true;
        }
    }

    if (!usedAcf) {
        for (size_t i = 0; i < sizeof(kFallbackRegs) / sizeof(kFallbackRegs[0]); ++i) {
            uint16_t val = kFallbackRegs[i].val;
            if (kFallbackRegs[i].reg == AW_REG_SYSCTRL2) {
                val = safeVol;
            } else if (kFallbackRegs[i].reg >= AW_REG_I2SCTRL1 && kFallbackRegs[i].reg <= AW_REG_I2SCTRL3 && d.index < 4u) {
                unsigned k = kFallbackRegs[i].reg - AW_REG_I2SCTRL1;
                val = gAud.iv2chActive ? kAwIv2chI2sCtrl[d.index][k] : kAwStockI2sCtrl[d.index][k];
            }
            int rc = awWriteReg16Locked(d, kFallbackRegs[i].reg, val);
            if (rc) return rc;
        }
        rt.sysCtrl = AW_SYSCTRL_ACTIVE_DEF;
    }

    // Program SYSCTRL muted initially until stream/unmute is explicitly requested.
    uint16_t ctrl = static_cast<uint16_t>((rt.sysCtrl & ~(AW_SYSCTRL_PWDN | AW_SYSCTRL_AMPPD)) | AW_SYSCTRL_HMUTE);
    if (gAud.muted) {
        ctrl = static_cast<uint16_t>(ctrl | AW_SYSCTRL_PWDN | AW_SYSCTRL_AMPPD);
    }
    int rc = awWriteReg16Locked(d, AW_REG_SYSCTRL, ctrl);
    if (rc) return rc;

    rt.acfLoaded = usedAcf;
    rt.configured = true;
    return 0;
}

int applyGainAndMuteAllLocked(void) {
    uint32_t minCap = aw_safe_cap_steps(gAud.iv2chActive ? 1 : 0, gAud.allowFullScale ? 1 : 0);
    uint16_t volReg = gAud.useDbCurve
        ? aw_db_tenths_to_vol_reg(gAud.volumeDbTenths, minCap)
        : aw_percent_to_vol_reg(gAud.volumePct, minCap);
    int lastErr = 0;
    uint32_t activeCount = 0u;
    bool silentMute = gAud.streaming && (gAud.pcmGuard.auto_muted != 0u);
    bool effMuted = gAud.muted || silentMute ||
                    (gAud.useDbCurve ? (gAud.volumeDbTenths <= AUD_HAL_VOLUME_MIN_DB_TENTH) : (gAud.volumePct == 0u));
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        if (!gAud.amps[i].configured) continue;
        int rc = awWriteReg16Locked(kPipaAmps[i], AW_REG_SYSCTRL2, volReg);
        if (rc) lastErr = rc;
        uint16_t ctrl = gAud.amps[i].sysCtrl;
        if (effMuted) {
            ctrl = static_cast<uint16_t>(ctrl | AW_SYSCTRL_HMUTE | AW_SYSCTRL_AMPPD);
        } else {
            ctrl = static_cast<uint16_t>((ctrl & ~(AW_SYSCTRL_HMUTE | AW_SYSCTRL_PWDN | AW_SYSCTRL_AMPPD)) | AW_SYSCTRL_I2SEN);
            ++activeCount;
        }
        rc = awWriteReg16Locked(kPipaAmps[i], AW_REG_SYSCTRL, ctrl);
        if (rc) lastErr = rc;
    }
    pipa_audio_amps_active = activeCount;
    pipa_audio_volume_pct = gAud.volumePct;
    pipa_audio_volume_db_tenths = gAud.volumeDbTenths;
    pipa_audio_muted = gAud.muted ? 1u : 0u;
    pipa_audio_silence_automute = gAud.pcmGuard.auto_muted;
    pipa_audio_peak_sample = gAud.pcmGuard.peak_abs;
    pipa_audio_iv2ch_active = gAud.iv2chActive ? 1u : 0u;
    return lastErr;
}

int mapHardware(void) {
    if (!mapRegion(AUD_GCC_BASE + (AUD_GCC_VOTE_ENABLE & ~0xFFFu), 0x1000, gAud.gccVote)) return -1;
    if (!mapRegion(AUD_GCC_BASE + 0x17000ULL, 0x1000, gAud.gccWrap0)) return -2;
    if (!mapRegion(AUD_GCC_BASE + 0x23000ULL, 0x1000, gAud.gccCore0)) return -3;
    if (!mapRegion(AUD_TLMM_BASE + AUD_TILE_WEST,  0xA0000ULL, gAud.tlmmWest)) return -4;
    if (!mapRegion(AUD_TLMM_BASE + AUD_TILE_SOUTH, 0x90000ULL, gAud.tlmmSouth)) return -5;
    if (!mapRegion(AUD_TLMM_BASE + AUD_TILE_NORTH, 0x80000ULL, gAud.tlmmNorth)) return -6;
    if (!mapRegion(AUD_I2C1_BASE, AUD_I2C1_SIZE, gAud.i2c1)) return -7;
    if (!mapRegion(AUD_I2C3_BASE, AUD_I2C3_SIZE, gAud.i2c3)) return -8;

    // Optional LPASS/ADSP window mappings for telemetry (non-fatal if restricted by firmware).
    if (mapRegion(AUD_ADSP_BASE, 0x1000, gAud.adsp)) gAud.lpassMask |= (1u << 0);
    if (mapRegion(AUD_RXMACRO_BASE, AUD_RXMACRO_SIZE, gAud.rxMacro)) gAud.lpassMask |= (1u << 1);
    if (mapRegion(AUD_TXMACRO_BASE, AUD_TXMACRO_SIZE, gAud.txMacro)) gAud.lpassMask |= (1u << 2);
    if (mapRegion(AUD_VAMACRO_BASE, AUD_VAMACRO_SIZE, gAud.vaMacro)) gAud.lpassMask |= (1u << 3);
    if (mapRegion(AUD_SWR1_BASE, AUD_SWR1_SIZE, gAud.swr1)) gAud.lpassMask |= (1u << 4);
    if (mapRegion(AUD_SWR2_BASE, AUD_SWR2_SIZE, gAud.swr2)) gAud.lpassMask |= (1u << 5);
    return 0;
}

} // namespace

#if defined(PIPA_HAVE_IOAUDIO_FAMILY)
OSDefineMetaClassAndStructors(PipaAudioEngine, IOAudioEngine)
OSDefineMetaClassAndStructors(PipaAudioDevice, IOAudioDevice)

bool PipaAudioEngine::initHardware(IOService *provider) {
    if (!IOAudioEngine::initHardware(provider)) return false;
    setDescription("Xiaomi Pad 6 Quad AW88261 Speakers (TERTIARY_TDM_RX_0)");
    IOAudioSampleRate initialRate = { AUD_DEFAULT_RATE_HZ, 0 };
    setSampleRate(&initialRate);
    setNumSampleFramesPerBuffer(4096);
    setSampleOffsetPad(0);

    sampleBufBytes = 4096u * AUD_DEFAULT_CHANNELS * (AUD_DEFAULT_BIT_DEPTH / 8u);
    sampleBuf = IOMalloc(sampleBufBytes);
    if (!sampleBuf) return false;

    IOAudioStream *stream = new IOAudioStream;
    if (!stream || !stream->initWithAudioEngine(this, kIOAudioStreamDirectionOutput, 1)) {
        if (stream) stream->release();
        return false;
    }
    IOAudioStreamFormat fmt = {
        AUD_DEFAULT_CHANNELS,
        kIOAudioStreamSampleFormatLinearPCM,
        kIOAudioStreamNumericRepresentationSignedInt,
        AUD_DEFAULT_BIT_DEPTH,
        AUD_DEFAULT_BIT_DEPTH,
        kIOAudioStreamAlignmentHighByte,
        kIOAudioStreamByteOrderLittleEndian,
        true,
        0
    };
    stream->setSampleBuffer(sampleBuf, sampleBufBytes);
    stream->addAvailableFormat(&fmt, &initialRate, &initialRate);
    stream->setFormat(&fmt);
    addAudioStream(stream);
    stream->release();
    return true;
}

void PipaAudioEngine::free(void) {
    if (sampleBuf) {
        IOFree(sampleBuf, sampleBufBytes);
        sampleBuf = nullptr;
    }
    IOAudioEngine::free();
}

IOReturn PipaAudioEngine::performAudioEngineStart(void) {
    gAud.streaming = true;
    return kIOReturnSuccess;
}

IOReturn PipaAudioEngine::performAudioEngineStop(void) {
    gAud.streaming = false;
    return kIOReturnSuccess;
}

UInt32 PipaAudioEngine::getCurrentSampleFrame(void) {
    return 0;
}

IOReturn PipaAudioEngine::performFormatChange(IOAudioStream *audioStream, const IOAudioStreamFormat *newFormat,
                                              const IOAudioSampleRate *newSampleRate) {
    (void)audioStream;
    (void)newFormat;
    (void)newSampleRate;
    return kIOReturnSuccess;
}

bool PipaAudioDevice::initHardware(IOService *provider) {
    if (!IOAudioDevice::initHardware(provider)) return false;
    setDeviceName("Xiaomi Pad 6 Internal Speakers");
    setDeviceShortName("Pad 6 Speakers");
    setManufacturerName("Xiaomi / Awinic AW88261");

    PipaAudioEngine *engine = new PipaAudioEngine;
    if (!engine || !engine->init(nullptr)) {
        if (engine) engine->release();
        return false;
    }
    IOAudioControl *volCtl = IOAudioLevelControl::createVolumeControl(
        50, 0, 100, (-90 << 16), (-12 << 16),
        kIOAudioControlChannelIDAll, kIOAudioControlChannelNameAll,
        0, kIOAudioControlUsageOutput);
    if (volCtl) {
        volCtl->setValueChangeHandler(volumeChangeHandler, this);
        engine->addDefaultAudioControl(volCtl);
        volCtl->release();
    }
    IOAudioControl *muteCtl = IOAudioToggleControl::createMuteControl(
        true, kIOAudioControlChannelIDAll, kIOAudioControlChannelNameAll,
        0, kIOAudioControlUsageOutput);
    if (muteCtl) {
        muteCtl->setValueChangeHandler(muteChangeHandler, this);
        engine->addDefaultAudioControl(muteCtl);
        muteCtl->release();
    }
    activateAudioEngine(engine);
    engine->release();
    return true;
}

IOReturn PipaAudioDevice::volumeChangeHandler(OSObject *target, IOAudioControl *volumeControl,
                                              SInt32 oldValue, SInt32 newValue) {
    (void)target; (void)volumeControl; (void)oldValue;
    int pct = (newValue < 0) ? 0 : (newValue > 100 ? 100 : static_cast<int>(newValue));
    return pipa_audio_set_volume_percent(static_cast<unsigned>(pct)) ? kIOReturnIOError : kIOReturnSuccess;
}

IOReturn PipaAudioDevice::muteChangeHandler(OSObject *target, IOAudioControl *muteControl,
                                            SInt32 oldValue, SInt32 newValue) {
    (void)target; (void)muteControl; (void)oldValue;
    return pipa_audio_set_mute(newValue ? 1 : 0) ? kIOReturnIOError : kIOReturnSuccess;
}
#else
OSDefineMetaClassAndStructors(PipaAudioEngine, IOService)
OSDefineMetaClassAndStructors(PipaAudioDevice, IOService)

bool PipaAudioEngine::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaAudioEngine");
    setProperty("SampleRate", static_cast<uint64_t>(AUD_DEFAULT_RATE_HZ), 32);
    setProperty("Channels", static_cast<uint64_t>(AUD_QUAD_CHANNELS), 32);
    setProperty("BitDepth", static_cast<uint64_t>(AUD_DEFAULT_BIT_DEPTH), 32);
    setProperty("TDMPort", "TERTIARY_TDM_RX_0");
    registerService();
    return true;
}

void PipaAudioEngine::stop(IOService *provider) {
    gAud.streaming = false;
    IOService::stop(provider);
}

IOReturn PipaAudioEngine::setStreaming(bool active) {
    gAud.streaming = active;
    setProperty("Streaming", active);
    return kIOReturnSuccess;
}

bool PipaAudioDevice::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaAudioDevice");
    setProperty("compatible", "xiaomi,pipa-audio");
    setProperty("DeviceName", "Xiaomi Pad 6 Internal Speakers (4x AW88261)");
    setProperty("AudioDeviceUID", "Speaker");
    setProperty("CompanionUID", "Hawking");
    setProperty("TransportType", static_cast<uint64_t>(AUD_HAL_TRANSPORT_BUILTIN), 32);
    setProperty("VolumeRangeDB", static_cast<uint64_t>(AUD_HAL_VOLUME_RANGE_DB), 32);
    setProperty("ZeroTimestampPeriod", static_cast<uint64_t>(AUD_HAL_TIMESTAMP_PERIOD), 32);
    setProperty("MaxOutputChannelCount", static_cast<uint64_t>(AUD_QUAD_CHANNELS), 32);
    setProperty("Codec", "qcom,wcd9380-codec");
    setProperty("ADSPFirmware", "qcom/sm8250/xiaomi/pipa/adsp.mbn");
    publishTelemetry();

    PipaAudioEngine *eng = new PipaAudioEngine;
    if (eng && eng->init() && eng->attach(this) && eng->start(this)) {
        eng->release();
    } else if (eng) {
        eng->release();
    }
    registerService();
    return true;
}

void PipaAudioDevice::stop(IOService *provider) {
    IOService::stop(provider);
}

void PipaAudioDevice::publishTelemetry(void) {
    setProperty("AmpsProbed", static_cast<uint64_t>(pipa_audio_amps_probed), 32);
    setProperty("AmpsActive", static_cast<uint64_t>(pipa_audio_amps_active), 32);
    setProperty("VolumePercent", static_cast<uint64_t>(gAud.volumePct), 32);
    setProperty("VolumeDbTenths", static_cast<uint64_t>(static_cast<uint32_t>(gAud.volumeDbTenths)), 32);
    setProperty("Muted", gAud.muted);
    setProperty("SilenceAutoMute", gAud.pcmGuard.auto_muted != 0u);
    setProperty("PeakSample", static_cast<uint64_t>(gAud.pcmGuard.peak_abs), 32);
    setProperty("SoundFrames", gAud.pcmGuard.sound_frames, 64);
    setProperty("LPASSWindows", static_cast<uint64_t>(gAud.lpassMask), 32);
}

IOReturn PipaAudioDevice::setProperties(OSObject *properties) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict) return kIOReturnBadArgument;
    if (OSBoolean *muteObj = OSDynamicCast(OSBoolean, dict->getObject("mute"))) {
        if (pipa_audio_set_mute(muteObj->isTrue() ? 1 : 0)) return kIOReturnIOError;
    }
    if (OSNumber *volObj = OSDynamicCast(OSNumber, dict->getObject("volume-percent"))) {
        if (pipa_audio_set_volume_percent(volObj->unsigned32BitValue())) return kIOReturnIOError;
    }
    if (OSNumber *dbObj = OSDynamicCast(OSNumber, dict->getObject("volume-db-tenths"))) {
        if (pipa_audio_set_volume_db_tenths(static_cast<int32_t>(dbObj->unsigned32BitValue()))) {
            return kIOReturnIOError;
        }
    }
    publishTelemetry();
    return kIOReturnSuccess;
}
#endif

extern "C" int pipa_audio_set_volume_percent(unsigned percent) {
    if (!gAud.lock || !gAud.hwReady) return -31;
    IOLockLock(gAud.lock);
    gAud.volumePct = (percent > 100u) ? 100u : percent;
    gAud.volumeDbTenths = aud_hal_milli_scalar_to_db_tenths(gAud.volumePct * 10u);
    gAud.useDbCurve = false;
    int rc = applyGainAndMuteAllLocked();
    updateRow("vol");
    IOLockUnlock(gAud.lock);
    return rc;
}

extern "C" int pipa_audio_set_volume_db_tenths(int32_t db_tenths) {
    if (!gAud.lock || !gAud.hwReady) return -31;
    IOLockLock(gAud.lock);
    if (db_tenths < AUD_HAL_VOLUME_MIN_DB_TENTH) db_tenths = AUD_HAL_VOLUME_MIN_DB_TENTH;
    if (db_tenths > AUD_HAL_VOLUME_MAX_DB_TENTH) db_tenths = AUD_HAL_VOLUME_MAX_DB_TENTH;
    gAud.volumeDbTenths = db_tenths;
    gAud.volumePct = (db_tenths <= AUD_HAL_VOLUME_MIN_DB_TENTH)
        ? 0u
        : static_cast<unsigned>((db_tenths - AUD_HAL_VOLUME_MIN_DB_TENTH) * 100 /
                                (AUD_HAL_VOLUME_MAX_DB_TENTH - AUD_HAL_VOLUME_MIN_DB_TENTH));
    gAud.useDbCurve = true;
    int rc = applyGainAndMuteAllLocked();
    updateRow("vol-db");
    IOLockUnlock(gAud.lock);
    return rc;
}

extern "C" int pipa_audio_set_mute(int muted) {
    if (!gAud.lock || !gAud.hwReady) return -31;
    IOLockLock(gAud.lock);
    gAud.muted = (muted != 0);
    int rc = applyGainAndMuteAllLocked();
    updateRow(muted ? "mute" : "unmute");
    IOLockUnlock(gAud.lock);
    return rc;
}

extern "C" int pipa_audio_observe_pcm16(const int16_t *samples, size_t frames, unsigned channels) {
    if (!gAud.lock || !gAud.hwReady) return -31;
    IOLockLock(gAud.lock);
    uint8_t prevAutoMute = gAud.pcmGuard.auto_muted;
    int hasSound = aud_pcm_guard_observe(&gAud.pcmGuard, samples, frames, channels);
    pipa_audio_peak_sample = gAud.pcmGuard.peak_abs;
    pipa_audio_silence_automute = gAud.pcmGuard.auto_muted;
    int rc = 0;
    if (gAud.pcmGuard.auto_muted != prevAutoMute) {
        rc = applyGainAndMuteAllLocked();
    }
    IOLockUnlock(gAud.lock);
    return rc ? rc : hasSound;
}

static void amplifierStages(uint32_t stage);
extern "C" void pipa_audio_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;

    // The audio DSP (adsp=1 survey, adsp=2 start) does not depend on the amplifier stages below.
    pipa_adsp_probe();
    const int dsp = pipa_adsp_running_requested();
    uint32_t audioStage = 0u;
    (void)PE_parse_boot_argn("audio", &audioStage, sizeof audioStage);
    if (dsp) pipa_apr_start();
    if (dsp >= 3 || (dsp >= 2 && audioStage >= 4u)) (void)pipa_sound_start();

    uint32_t stage = 0u;
    PE_parse_boot_argn("pipa-audio", &stage, sizeof stage);
    if (stage) amplifierStages(stage);
}

// ---- amplifiers by command (kern.pipa_apr "amp ..."), so that they can be brought up after the line works ----
// setup: stages 1 to 4, the line's pins and the tuning; amplifiers stay powered down and hard-muted.
// clock: powered up, output stage off, hard mute on: shows in SYSST whether the amplifier locks to the line's clock.
// on N:  output on at N eighths of a dB below full scale, at least AW_VOL_SAFE_CAP_STEPS (-12 dB). Owner's approval needed.
// off:   hard mute, output stage off, powered down. status: registers to the log only.
static uint32_t gAmpSteps;      // attenuation while armed; 0: the amplifiers do not follow the line
enum { kAmpIdle, kAmpLocking, kAmpOn };
static uint32_t gAmpPhase;
static uint64_t gAmpSince, gAmpPolled;
static int amplifiersLocked(const char *what, uint16_t clear, uint16_t set, int steps) {
    int error = 0;
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        if (!gAud.amps[i].configured) continue;
        const struct aud_amp_desc &d = kPipaAmps[i];
        uint16_t ctl = 0, vol = 0, st = 0;
        int rc = 0;
        if (steps >= 0) {
            rc = awReadReg16Locked(d, AW_REG_SYSCTRL2, &vol);
            if (!rc) rc = awWriteReg16Locked(d, AW_REG_SYSCTRL2, (uint16_t)((vol & ~AW_VOL_MASK) | aw_atten_steps_to_reg((uint32_t)steps)));
        }
        if (!rc && (clear | set)) rc = awWriteReg16Locked(d, AW_REG_SYSCTRL, (uint16_t)((gAud.amps[i].sysCtrl & ~clear) | set));
        if (clear & AW_SYSCTRL_PWDN) IOSleep(5);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_SYSCTRL, &ctl);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_SYSCTRL2, &vol);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_SYSST, &st);
        IOLog("PipaAudio: amp %s %s rc=%d sysctrl=%04x sysctrl2=%04x sysst=%04x%s%s\n", what, d.label, rc, ctl, vol, st,
              (st & AW_SYSST_PLL_CHECK) == AW_SYSST_PLL_CHECK ? " locked" : "", st & (AW_SYSST_OTHS | AW_SYSST_OCDS | AW_SYSST_BSTOCS) ? " FAULT" : "");
        if (rc) error = rc;
        else if ((clear & AW_SYSCTRL_PWDN) && (st & AW_SYSST_PLL_CHECK) != AW_SYSST_PLL_CHECK) error = -41;
        // A fault on any amplifier: never leave its output on.
        if (!rc && (st & (AW_SYSST_OTHS | AW_SYSST_OCDS | AW_SYSST_BSTOCS)) && !(ctl & AW_SYSCTRL_AMPPD)) {
            (void)awWriteReg16Locked(d, AW_REG_SYSCTRL, (uint16_t)(gAud.amps[i].sysCtrl | AW_SYSCTRL_HMUTE | AW_SYSCTRL_AMPPD | AW_SYSCTRL_PWDN));
            error = -40;
        }
    }
    return error;
}
constexpr uint16_t kAmpOff = AW_SYSCTRL_HMUTE | AW_SYSCTRL_AMPPD | AW_SYSCTRL_PWDN;
// Reads the stock tuning back from every amplifier (the control and volume registers are ours). Returns how many registers differ.
static int amplifiersCheck(void) {
    int bad = 0;
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        const struct aud_amp_desc &d = kPipaAmps[i];
        struct aw_acf_dde_summary dde = {};
        if (!gAud.amps[i].configured) {IOLog("PipaAudio: amp check %s: not set up\n", d.label); ++bad; continue;}
        if (!gAud.amps[i].acfLoaded || aw_acf_find_reg_dde(pipa_audio_acf_fw, pipa_audio_acf_size, d.index, AW_ACF_PROFILE_MUSIC, &dde)) continue;
        const uint8_t *table = pipa_audio_acf_fw + dde.data_offset + AW_ACF_BIN_HDR_SIZE;
        unsigned differ = 0, read = 0;
        for (uint32_t r = 0; r < dde.reg_count; ++r) {
            const uint16_t reg = aud_le16(table + r * 4u), want = aud_le16(table + r * 4u + 2u);
            if (reg > AW_REG_MAX || reg <= AW_REG_SYSINT || reg == AW_REG_SYSCTRL || reg == AW_REG_SYSCTRL2) continue;
            uint16_t got = 0;
            const int rc = awReadReg16Locked(d, (uint8_t)reg, &got);
            ++read;
            if (!rc && got == want) continue;
            if (++differ <= 8) IOLog("PipaAudio: amp check %s reg %02x want %04x got %04x rc=%d\n", d.label, reg, want, got, rc);
        }
        IOLog("PipaAudio: amp check %s: %u of %u registers differ\n", d.label, differ, read);
        bad += (int)differ;
    }
    return bad;
}
extern "C" int pipa_audio_amps(const char *verb, uint32_t steps) {
    if (!strncmp(verb, "setup", 5)) {
        if (!gAud.lock) amplifierStages(4);
        return gAud.hwReady ? 0 : EIO;
    }
    if (!gAud.lock || !gAud.hwReady) return ENXIO;
    int rc = EINVAL;
    IOLockLock(gAud.lock);
    if (!strncmp(verb, "check", 5)) {(void)amplifiersCheck(); rc = 0;}
    else if (!strncmp(verb, "tune", 4)) {       // reset and set up again, powered down; only while nothing plays
        rc = gAmpPhase != kAmpIdle ? EBUSY : 0;
        for (unsigned i = 0; !rc && i < AUD_AMP_COUNT; ++i) {
            if (!gAud.amps[i].probed) continue;
            resetAmpGpio(kPipaAmps[i]);
            if (configureAmpLocked(i)) rc = EIO;
        }
        if (!rc) (void)amplifiersCheck();
    }
    else if (!strncmp(verb, "status", 6)) rc = amplifiersLocked("status", 0, 0, -1);
    else if (!strncmp(verb, "off", 3)) {gAmpSteps = 0; gAmpPhase = kAmpIdle; rc = amplifiersLocked("off", 0, kAmpOff, AW_VOL_MUTE_STEPS);}
    else if (!strncmp(verb, "clock", 5)) {gAmpSteps = 0; gAmpPhase = kAmpIdle; rc = amplifiersLocked("clock", AW_SYSCTRL_PWDN, AW_SYSCTRL_HMUTE | AW_SYSCTRL_AMPPD, AW_VOL_MUTE_STEPS);}
    else if (!strncmp(verb, "on", 2) &&
             steps >= aw_safe_cap_steps(gAud.iv2chActive ? 1 : 0, gAud.allowFullScale ? 1 : 0) &&
             steps <= AW_VOL_MUTE_STEPS) {
        gAmpSteps = steps;      // takes effect when the line starts (pipa_audio_line)
        rc = 0;
    }
    IOLockUnlock(gAud.lock);
    return rc > 0 ? rc : rc ? EIO : 0;
}

extern "C" int pipa_audio_set_iv2ch_active(int active) {
    if (!gAud.lock || !gAud.hwReady) {
        pipa_audio_iv2ch_active = active ? 1u : 0u;
        return 0;
    }
    IOLockLock(gAud.lock);
    const bool want = (active != 0);
    int rc = 0;
    if (gAud.iv2chActive != want) {
        gAud.iv2chActive = want;
        for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
            if (!gAud.amps[i].configured) continue;
            const struct aud_amp_desc &d = kPipaAmps[i];
            if (d.index >= 4u) continue;
            const uint16_t r1 = want ? aw_iv2ch_i2sctrl1(d.channel) : kAwStockI2sCtrl[d.index][0];
            const uint16_t r2 = want ? aw_iv2ch_i2sctrl2(d.channel) : kAwStockI2sCtrl[d.index][1];
            const uint16_t r3 = want ? aw_iv2ch_i2sctrl3(d.channel) : kAwStockI2sCtrl[d.index][2];
            int wrc = awWriteReg16Locked(d, AW_REG_I2SCTRL1, r1);
            if (!wrc) wrc = awWriteReg16Locked(d, AW_REG_I2SCTRL2, r2);
            if (!wrc) wrc = awWriteReg16Locked(d, AW_REG_I2SCTRL3, r3);
            if (wrc) rc = wrc;
        }
        int grc = applyGainAndMuteAllLocked();
        if (!rc) rc = grc;
    } else {
        pipa_audio_iv2ch_active = want ? 1u : 0u;
    }
    IOLockUnlock(gAud.lock);
    return rc;
}
// From PipaSound: after the line's clock started, and before it stops. Does nothing until "amp on".
// Two of the four amplifiers lock only 0.6 to 1.9 s after the line starts (perf46), so the output is not switched on here:
// the amplifiers are powered with the output off, and the poll switches it on once all four have locked. No lock in 3 s: all off.
static void amplifiersShut(const char *why) {
    gAmpPhase = kAmpIdle;
    gAmpSteps = 0;              // not again until the next "amp on"
    IOLog("PipaAudio: amplifiers off: %s\n", why);
    (void)amplifiersLocked("off", 0, kAmpOff, AW_VOL_MUTE_STEPS);
}
extern "C" void pipa_audio_line(int running) {
    if (!gAud.lock || !gAud.hwReady) return;
    IOLockLock(gAud.lock);
    if (gAmpSteps && running) {
        const int rc = amplifiersLocked("clock", AW_SYSCTRL_PWDN, AW_SYSCTRL_HMUTE | AW_SYSCTRL_AMPPD, (int)gAmpSteps);
        if (rc && rc != -41) amplifiersShut("no answer");
        else {gAmpPhase = kAmpLocking; gAmpSince = gAmpPolled = 0;}
    } else if (gAmpSteps) {gAmpPhase = kAmpIdle; (void)amplifiersLocked("off", 0, kAmpOff, AW_VOL_MUTE_STEPS);}
    IOLockUnlock(gAud.lock);
}
extern "C" void pipa_audio_line_poll(uint64_t now) {
    if (!gAud.lock || !gAud.hwReady || !gAmpPhase || now - gAmpPolled < (gAmpPhase == kAmpOn ? 500u : 50u)) return;
    IOLockLock(gAud.lock);
    gAmpPolled = now;
    if (!gAmpSince) gAmpSince = now;
    unsigned locked = 0;
    bool fault = false;
    for (unsigned i = 0; gAmpPhase && i < AUD_AMP_COUNT; ++i) {
        uint16_t st = 0;
        if (!gAud.amps[i].configured || awReadReg16Locked(kPipaAmps[i], AW_REG_SYSST, &st)) continue;
        if ((st & AW_SYSST_PLL_CHECK) == AW_SYSST_PLL_CHECK) ++locked;
        if (st & (AW_SYSST_OTHS | AW_SYSST_OCDS | AW_SYSST_BSTOCS)) fault = true;
    }
    if (!gAmpPhase) {}
    else if (fault) amplifiersShut("fault");
    else if (gAmpPhase == kAmpOn) {if (locked != AUD_AMP_COUNT) amplifiersShut("lost the clock");}
    else if (locked == AUD_AMP_COUNT) {
        gAmpPhase = kAmpOn;
        IOLog("PipaAudio: all locked %llu ms after the first look\n", now - gAmpSince);
        if (amplifiersLocked("on", kAmpOff, 0, (int)gAmpSteps)) amplifiersShut("switching on failed");
    } else if (now - gAmpSince > 3000) amplifiersShut("no lock in 3 s");
    IOLockUnlock(gAud.lock);
}

static void amplifierStages(uint32_t stage) {
    pipa_audio_stage_req = stage;
    uint32_t iv2chArg = 0u, fullArg = 0u;
    (void)PE_parse_boot_argn("pipa-audio-iv2ch", &iv2chArg, sizeof iv2chArg);
    (void)PE_parse_boot_argn("pipa-audio-full", &fullArg, sizeof fullArg);
    gAud.iv2chActive = (iv2chArg != 0u);
    gAud.allowFullScale = (fullArg != 0u);
    pipa_audio_iv2ch_active = gAud.iv2chActive ? 1u : 0u;
    IOLog("PipaAudio: boot args stage=%u iv2ch=%u full=%u cap=%u steps\n",
          stage, iv2chArg, fullArg, aw_safe_cap_steps(gAud.iv2chActive ? 1 : 0, gAud.allowFullScale ? 1 : 0));
    gAud.lock = IOLockAlloc();
    if (!gAud.lock) {
        pipa_audio_error = -1;
        updateRow("lock-fail");
        return;
    }

    int rc = mapHardware();
    if (rc) {
        pipa_audio_error = rc;
        updateRow("map-fail");
        IOLog("PipaAudio: MMIO map failed (%d)\n", rc);
        return;
    }

    // Stage 1: read-only snapshot of GCC clocks, I2C1/I2C3, TDM pins, and LPASS windows.
    uint32_t vote = rd32(gAud.gccVote.va, AUD_GCC_VOTE_ENABLE & 0xFFFu);
    uint32_t s1Cbcr = rd32(gAud.gccWrap0.va, AUD_HALT_S1 & 0xFFFu);
    uint32_t s3Cbcr = rd32(gAud.gccWrap0.va, AUD_HALT_S3 & 0xFFFu);
    uint32_t tdmSck = rd32(gAud.tlmmWest.va, AUD_GPIO_TDM_SCK * AUD_GPIO_STRIDE);
    IOLog("PipaAudio: stage1 vote=%08x s1=%08x s3=%08x tdmSck=%08x lpassMask=%02x\n",
          vote, s1Cbcr, s3Cbcr, tdmSck, gAud.lpassMask);
    pipa_audio_stage_done = 1u;
    updateRow("snap");
    if (stage < 2u) return;

    // Stage 2: vote QUP0 + SE1 + SE3 clocks, mux I2C1/I2C3 and Tertiary TDM pins, verify GENI_SE_I2C.
    wr32(gAud.gccVote.va, AUD_GCC_VOTE_ENABLE & 0xFFFu, vote | AUD_VOTE_ALL);
    (void)rd32(gAud.gccVote.va, AUD_GCC_VOTE_ENABLE & 0xFFFu);
    if ((rc = waitClkReady(gAud.gccWrap0.va, AUD_HALT_M_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gAud.gccWrap0.va, AUD_HALT_S_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gAud.gccCore0.va, AUD_HALT_CORE & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gAud.gccCore0.va, AUD_HALT_CORE_2X & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gAud.gccWrap0.va, AUD_HALT_S1 & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gAud.gccWrap0.va, AUD_HALT_S3 & 0xFFFu, false)) != 0) {
        pipa_audio_error = rc;
        updateRow("clk-fail");
        IOLog("PipaAudio: QUP0/SE1/SE3 clock wait failed (%d)\n", rc);
        return;
    }

    // Configure I2C1 (GPIO 4/5 NORTH func 1) and I2C3 (GPIO 119/120 NORTH func 1).
    writeGpioCfg(AUD_GPIO_I2C1_SDA, aud_pin_cfg(AUD_FUNC_QUP1, AUD_DRIVE_2MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_I2C1_SCL, aud_pin_cfg(AUD_FUNC_QUP1, AUD_DRIVE_2MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_I2C3_SDA, aud_pin_cfg(AUD_FUNC_QUP3, AUD_DRIVE_2MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_I2C3_SCL, aud_pin_cfg(AUD_FUNC_QUP3, AUD_DRIVE_2MA, 0u, 0u));

    // Configure Tertiary TDM pins (WEST, 8 mA, bias-disable; GPIO 137 = func 3 mi2s2_data1).
    writeGpioCfg(AUD_GPIO_TDM_SCK,  aud_pin_cfg(AUD_FUNC_MI2S2_SCK,   AUD_DRIVE_8MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_TDM_DIN,  aud_pin_cfg(AUD_FUNC_MI2S2_DATA0, AUD_DRIVE_8MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_TDM_WS,   aud_pin_cfg(AUD_FUNC_MI2S2_WS,    AUD_DRIVE_8MA, 0u, 0u));
    writeGpioCfg(AUD_GPIO_TDM_DOUT, aud_pin_cfg(AUD_FUNC_MI2S2_DATA1, AUD_DRIVE_8MA, 0u, 0u));

    gAud.fwRev1 = rd32(gAud.i2c1.va, AUD_GENI_FW_REVISION_RO);
    gAud.fwRev3 = rd32(gAud.i2c3.va, AUD_GENI_FW_REVISION_RO);
    if (((gAud.fwRev1 >> 8) & 0xFFu) != AUD_GENI_PROTO_I2C ||
        ((gAud.fwRev3 >> 8) & 0xFFu) != AUD_GENI_PROTO_I2C) {
        pipa_audio_error = -15;
        updateRow("proto-mismatch");
        IOLog("PipaAudio: GENI proto mismatch i2c1=%08x i2c3=%08x\n", gAud.fwRev1, gAud.fwRev3);
        return;
    }

    geniI2cInit(gAud.i2c1.va);
    geniI2cInit(gAud.i2c3.va);
    pipa_audio_stage_done = 2u;
    updateRow("buses-ok");
    if (stage < 3u) return;

    // Stage 3: reset & probe all 4 AW88261 smart amps (read CHIP_ID & SYSST, keep muted).
    uint32_t probed = 0u;
    IOLockLock(gAud.lock);
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        const struct aud_amp_desc &d = kPipaAmps[i];
        resetAmpGpio(d);
        uint16_t id = 0, st = 0;
        const int readStatus = awReadReg16Locked(d, AW_REG_ID, &id);
        if (readStatus == 0 && aw_is_valid_chip_id(id)) {
            (void)awReadReg16Locked(d, AW_REG_SYSST, &st);
            gAud.amps[i].probed = true;
            gAud.amps[i].chipId = id;
            gAud.amps[i].sysSt = st;
            ++probed;
            IOLog("PipaAudio: %s i2c%u@0x%02x id=0x%04x sysst=0x%04x slot=%u\n",
                  d.label, d.i2c_bus, d.i2c_addr, id, st, d.rx_slot);
        } else {
            IOLog("PipaAudio: %s i2c%u@0x%02x probe failed (read=%d id=0x%04x)\n",
                  d.label, d.i2c_bus, d.i2c_addr, readStatus, id);
        }
    }
    IOLockUnlock(gAud.lock);
    pipa_audio_amps_probed = probed;
    if (probed == 0u) {
        pipa_audio_error = -33;
        updateRow("no-amps");
        return;
    }
    pipa_audio_stage_done = 3u;
    updateRow("probed");
    if (stage < 4u) return;

    // Stage 4: program ACF tuning or fallback TDM config with safe -12.0 dB floor (muted by default).
    IOLockLock(gAud.lock);
    uint32_t configured = 0u;
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        if (gAud.amps[i].probed && configureAmpLocked(i) == 0) {
            ++configured;
        }
    }
    gAud.hwReady = (configured > 0u);
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) {
        const struct aud_amp_desc &d = kPipaAmps[i];
        if (!gAud.amps[i].configured) {
            IOLog("PipaAudio: %s not configured\n", d.label);
            continue;
        }
        uint16_t ctl = 0, vol = 0, i2s1 = 0, i2s2 = 0, i2s3 = 0, st = 0;
        int rc = awReadReg16Locked(d, AW_REG_SYSCTRL, &ctl);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_SYSCTRL2, &vol);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_I2SCTRL1, &i2s1);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_I2SCTRL2, &i2s2);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_I2SCTRL3, &i2s3);
        if (!rc) rc = awReadReg16Locked(d, AW_REG_SYSST, &st);
        IOLog("PipaAudio: %s tuned acf=%u rc=%d sysctrl=0x%04x sysctrl2=0x%04x i2s=0x%04x/0x%04x/0x%04x sysst=0x%04x\n",
              d.label, gAud.amps[i].acfLoaded ? 1u : 0u, rc, ctl, vol, i2s1, i2s2, i2s3, st);
        // Compact copy for BootRamoops, which prints it again before the timed restart (the console ring can wrap past this).
        size_t used = 0;
        while (used < sizeof pipa_audio_tune_row && pipa_audio_tune_row[used]) ++used;
        if (used + 1u < sizeof pipa_audio_tune_row)
            snprintf(pipa_audio_tune_row + used, sizeof pipa_audio_tune_row - used, "%s%u:%d %04x %04x %04x %04x %04x %04x",
                     used ? " | " : "", i, rc, ctl, vol, i2s1, i2s2, i2s3, st);
    }
    IOLockUnlock(gAud.lock);
    if (!gAud.hwReady) {
        pipa_audio_error = -34;
        updateRow("cfg-fail");
        return;
    }
    pipa_audio_stage_done = 4u;
    updateRow("tuned");
    if (stage < 5u) return;

    // Stage 5: publish CoreAudio IOKit bridge (PipaAudioDevice + PipaAudioEngine).
    PipaAudioDevice *dev = new PipaAudioDevice;
    IOService *parent = IOService::getResourceService();
    if (dev && parent && dev->init() && dev->attach(parent) && dev->start(parent)) {
        gAudioDev = dev;
#if !defined(PIPA_HAVE_IOAUDIO_FAMILY)
        gAudioDev->publishTelemetry();
#else
        (void)gAudioDev;
#endif
        pipa_audio_stage_done = 5u;
        updateRow("published");
        IOLog("PipaAudio: CoreAudio IOKit device published (%u amps probed, %u configured)\n",
              probed, configured);
    } else {
        if (dev) dev->release();
        pipa_audio_error = -40;
        updateRow("iokit-fail");
    }
}
