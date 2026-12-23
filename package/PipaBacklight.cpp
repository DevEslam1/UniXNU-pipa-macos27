// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's Kinetic KTZ8866 display backlight on QUPv3 wrapper 1 SE3 (i2c11, addr 0x11).
//
// Boot argument `pipa-backlight=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of GCC wrap1/s3 clocks, TLMM pins 60/61/130/131/139, and GENI SE3 revision/status
//   2  vote GCC wrap1 + s3 clocks, configure I2C11 pins (GPIO 60/61 SOUTH func 1), verify GENI_SE_I2C, program 400 kHz SCL
//   3  read-only I2C register dump of KTZ8866 @ 0x11 (DEVICE_ID, BL_CFG1/2, BRT_LSB/MSB, BL_EN, LCD_BIAS_CFG1, FLAG)
//   4  full brightness/blank control + publish IOKit `PipaBacklight` display backlight service for macOS/iPadOS
//
// Hardware safety:
//   - Never modifies KTZ_REG_LCD_BIAS_CFG1 (0x09) or bl_vddpos/bl_vddneg (GPIO 130/131) so UEFI LCD bias rails and the
//     Novatek NT36532 in-cell touch controller remain undisturbed across brightness changes and screen blanking.
//   - Always writes BRT_LSB (0x04) and BRT_MSB (0x05) before asserting BL_EN (0x08 bit 6) to avoid wake flash.
//   - Every MMIO/I2C poll is strictly bounded.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include "BacklightBoard.h"
#include "PipaBacklight.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
}

char pipa_backlight_row[128];
volatile uint32_t pipa_backlight_stage_req;
volatile uint32_t pipa_backlight_stage_done;
volatile uint32_t pipa_backlight_current;
volatile uint32_t pipa_backlight_enabled;
volatile int pipa_backlight_error;

namespace {

constexpr uint32_t kPollLimit = 50000u;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct BacklightState {
    Region gccVote, gccWrap1, gccCore1, tlmmSouth, tlmmWest, se;
    IOLock *lock = nullptr;
    bool hwReady = false;
    bool blanked = false;
    bool dimmed = false;
    uint8_t deviceId = 0;
    uint8_t blSinks = 0x1Fu;
    uint8_t biasCfg1 = 0;
    uint8_t flagReg = 0;
    uint32_t activeBrightness = KTZ_DEFAULT_BRIGHTNESS;
    uint32_t currentBrightness = KTZ_DEFAULT_BRIGHTNESS;
    uint32_t fwRev = 0;
};

BacklightState gBl;
PipaBacklight *gService = nullptr;
const OSMetaClass *gAppleBacklightMetaClass = nullptr;
bool gBacklightImpersonating = false;

// CoreBrightness macOS 27.3 calibration & marketing table (aligned with Kinetic KTZ8866
// hardware exponential mode BLED_MAP=0, 1.003040572^code, DBV 100..2047, 1.355..500 nits).
constexpr uint32_t kMacMinNits = 1u;
constexpr uint32_t kMacMinMilliNits = 1355u;
constexpr uint32_t kMacMidNits = 114u;
constexpr uint32_t kMacMaxNits = 500u;
constexpr uint32_t kMacMinLevel = 100u;

static const int32_t kMacMarketingTable[17] = {
    0x00015ae1, 0x0001f646, 0x0002d53f, 0x00041a5e,  // DBV 100, 222, 343, 465
    0x0005f127, 0x0008947b, 0x000c6d50, 0x0011ff3b,  // DBV 587, 708, 830, 952
    0x001a10e5, 0x0025a2d1, 0x0036824e, 0x004ef1aa,  // DBV 1074, 1195, 1317, 1439
    0x0071fcee, 0x00a516c9, 0x00ef18d5, 0x01593ba6,  // DBV 1560, 1682, 1804, 1925
    static_cast<int32_t>(kMacMaxNits << 16),          // DBV 2047 (500 nits)
};

uint32_t milliNitsForLevel(uint32_t value) {
    if (value == 0u) return 0u;
    if (value <= kMacMinLevel) return kMacMinMilliNits;
    if (value >= KTZ_MAX_BRIGHTNESS) return kMacMaxNits * 1000u;
    static const uint64_t kExpBitQ24[11] = {
        16828228ull, 16879396ull, 16982198ull, 17189684ull, 17612293ull, 18488935ull,
        20375295ull, 24745026ull, 36496897ull, 79394785ull, 375719779ull
    };
    uint64_t acc = 1ull << 24;
    for (unsigned bit = 0u; bit < 11u; ++bit) {
        if ((value >> bit) & 1u) acc = (acc * kExpBitQ24[bit] + (1ull << 23)) >> 24;
    }
    const uint32_t milli = static_cast<uint32_t>((acc * 1000ull + (1ull << 23)) >> 24);
    if (milli < kMacMinMilliNits) return kMacMinMilliNits;
    if (milli > kMacMaxNits * 1000u) return kMacMaxNits * 1000u;
    return milli;
}

uint32_t levelForNitsQ16(int32_t fixed) {
    if (fixed <= 0) return 0u;
    if (fixed <= kMacMarketingTable[0]) return kMacMinLevel;
    const uint32_t targetMilli = static_cast<uint32_t>((static_cast<uint64_t>(fixed) * 1000ull + 32768ull) >> 16);
    if (targetMilli >= kMacMaxNits * 1000u) return KTZ_MAX_BRIGHTNESS;
    uint32_t lo = kMacMinLevel, hi = KTZ_MAX_BRIGHTNESS;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (milliNitsForLevel(mid) < targetMilli) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
}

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
    snprintf(pipa_backlight_row, sizeof pipa_backlight_row,
             "bl stg=%u/%u err=%d id=%02x brt=%u en=%u sinks=%02x bias=%02x flg=%02x %s",
             pipa_backlight_stage_done, pipa_backlight_stage_req, pipa_backlight_error,
             gBl.deviceId, gBl.currentBrightness, pipa_backlight_enabled,
             gBl.blSinks, gBl.biasCfg1, gBl.flagReg, note ? note : "");
}

int waitClkReady(uintptr_t base, uint32_t offset, bool allowHwcg) {
    uint32_t last = 0;
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        last = rd32(base, offset);
        if ((last & BL_CBCR_CLK_OFF) == 0u || (allowHwcg && (last & 2u) != 0u)) return 0;
        IODelay(2);
    }
    IOLog("PipaBacklight: clk timeout off=0x%x val=%08x\n", offset, last);
    return -10;
}

int geniCancelCmd(uintptr_t se) {
    wr32(se, BL_GENI_M_CMD_CTRL, BL_GENI_M_CMD_CANCEL);
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t irq = rd32(se, BL_GENI_M_IRQ_STATUS);
        if (irq & (1u << 4)) {
            wr32(se, BL_GENI_M_IRQ_CLEAR, irq);
            return 0;
        }
        IODelay(2);
    }
    wr32(se, BL_GENI_M_CMD_CTRL, BL_GENI_M_CMD_ABORT);
    IODelay(20);
    wr32(se, BL_GENI_M_IRQ_CLEAR, rd32(se, BL_GENI_M_IRQ_STATUS));
    return -11;
}

int geniI2cInitBus(uintptr_t se) {
    if (rd32(se, BL_GENI_STATUS) & BL_GENI_M_CMD_ACTIVE) {
        geniCancelCmd(se);
    }
    wr32(se, BL_GENI_DMA_MODE_EN, 0); // FIFO mode
    wr32(se, BL_GENI_BYTE_GRAN, 0);   // 8-bit packing granularity
    // Pack 4 bytes/word little-endian for FIFO mode (verified SM8250 8-bit I2C packing vector, matching AudioBoard.h).
    wr32(se, BL_GENI_TX_PACKING_CFG0, 0x0007f8feu);
    wr32(se, BL_GENI_TX_PACKING_CFG1, 0x000ffefeu);
    wr32(se, BL_GENI_RX_PACKING_CFG0, 0x0007f8feu);
    wr32(se, BL_GENI_RX_PACKING_CFG1, 0x000ffefeu);
    wr32(se, BL_GENI_SER_M_CLK_CFG, bl_geni_ser_m_clk_cfg(BL_I2C_400K_CLK_DIV));
    wr32(se, BL_I2C_SCL_COUNTERS,
         bl_geni_i2c_scl_counters(BL_I2C_400K_T_HIGH, BL_I2C_400K_T_LOW, BL_I2C_400K_T_CYCLE));
    wr32(se, BL_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    return 0;
}

int geniI2cWaitDone(uintptr_t se, uint32_t *outIrq) {
    for (uint32_t i = 0; i < kPollLimit; ++i) {
        uint32_t irq = rd32(se, BL_GENI_M_IRQ_STATUS);
        if (irq & BL_GENI_M_I2C_ERR_MASK) {
            if (outIrq) *outIrq = irq;
            wr32(se, BL_GENI_M_IRQ_CLEAR, irq);
            geniCancelCmd(se);
            return -20;
        }
        if (irq & BL_GENI_M_CMD_DONE) {
            if (outIrq) *outIrq = irq;
            wr32(se, BL_GENI_M_IRQ_CLEAR, irq);
            return 0;
        }
        IODelay(5);
    }
    geniCancelCmd(se);
    return -21;
}

int ktzWriteRegLocked(uint8_t reg, uint8_t val) {
    if (!gBl.se.va) return -30;
    uintptr_t se = gBl.se.va;
    wr32(se, BL_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BL_I2C_TX_TRANS_LEN, 2u);
    wr32(se, BL_GENI_M_CMD0, bl_geni_i2c_m_cmd(BL_I2C_CMD_WRITE, KTZ_I2C_ADDR, 0u));
    wr32(se, BL_GENI_TX_FIFO0, static_cast<uint32_t>(reg) | (static_cast<uint32_t>(val) << 8));
    return geniI2cWaitDone(se, nullptr);
}

int ktzReadRegLocked(uint8_t reg, uint8_t *outVal) {
    if (!gBl.se.va || !outVal) return -30;
    uintptr_t se = gBl.se.va;
    // Phase 1: write 1-byte register address with STOP_STRETCH for repeated START.
    wr32(se, BL_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BL_I2C_TX_TRANS_LEN, 1u);
    wr32(se, BL_GENI_M_CMD0, bl_geni_i2c_m_cmd(BL_I2C_CMD_WRITE, KTZ_I2C_ADDR, BL_I2C_PARAM_STOP_STR));
    wr32(se, BL_GENI_TX_FIFO0, static_cast<uint32_t>(reg));
    int rc = geniI2cWaitDone(se, nullptr);
    if (rc) return rc;

    // Phase 2: read 1 byte.
    wr32(se, BL_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, BL_I2C_RX_TRANS_LEN, 1u);
    wr32(se, BL_GENI_M_CMD0, bl_geni_i2c_m_cmd(BL_I2C_CMD_READ, KTZ_I2C_ADDR, 0u));
    rc = geniI2cWaitDone(se, nullptr);
    if (rc) return rc;

    for (uint32_t i = 0; i < 1000u && !(rd32(se, BL_GENI_RX_FIFO_STATUS) & 0x7Fu); ++i) {
        IODelay(2);
    }
    if (!(rd32(se, BL_GENI_RX_FIFO_STATUS) & 0x7Fu)) return -22;
    uint32_t word = rd32(se, BL_GENI_RX_FIFO0);
    *outVal = static_cast<uint8_t>(word & 0xFFu);
    return 0;
}

int applyHardwareLocked(uint32_t brightness, bool enable) {
    if (!gBl.hwReady) return -31;
    brightness = ktz_clamp_brightness(brightness);
    int rc;
    if (enable && brightness > 0) {
        // Re-assert KTZ8866 HWEN (GPIO 139 WEST) on wake if suspend/firmware dropped it.
        if (gBl.tlmmWest.va) {
            uint32_t hwenIo = rd32(gBl.tlmmWest.va, 4u);
            if (ktz_hwen_needs_reassert(hwenIo)) {
                uint32_t hwenCfg = rd32(gBl.tlmmWest.va, 0u);
                wr32(gBl.tlmmWest.va, 0u, hwenCfg | (1u << 9));   // GPIO_OE
                wr32(gBl.tlmmWest.va, 4u, hwenIo | (1u << 1));    // GPIO_OUT=1
                IODelay(2000u);
            }
        }
        // Write 11-bit brightness before asserting BL_EN bit 6 to avoid a brightness flash on wake.
        rc = ktzWriteRegLocked(KTZ_REG_BRT_LSB, ktz_encode_lsb(brightness));
        if (rc) return rc;
        rc = ktzWriteRegLocked(KTZ_REG_BRT_MSB, ktz_encode_msb(brightness));
        if (rc) return rc;
        rc = ktzWriteRegLocked(KTZ_REG_BL_EN, ktz_bl_en_value(gBl.blSinks, 1));
        if (rc) return rc;
        gBl.currentBrightness = brightness;
        pipa_backlight_current = brightness;
        pipa_backlight_enabled = 1u;
    } else {
        rc = ktzWriteRegLocked(KTZ_REG_BRT_LSB, 0u);
        if (rc) return rc;
        rc = ktzWriteRegLocked(KTZ_REG_BRT_MSB, 0u);
        if (rc) return rc;
        rc = ktzWriteRegLocked(KTZ_REG_BL_EN, ktz_bl_en_value(gBl.blSinks, 0));
        if (rc) return rc;
        gBl.currentBrightness = 0u;
        pipa_backlight_current = 0u;
        pipa_backlight_enabled = 0u;
    }
    return 0;
}

int applyDisplayStateLocked(void) {
    if (gBl.blanked) {
        return applyHardwareLocked(0u, false);
    }
    if (gBl.dimmed) {
        uint32_t target = ktz_dim_brightness(gBl.activeBrightness);
        return applyHardwareLocked(target, target > 0u);
    }
    uint32_t target = gBl.activeBrightness ? gBl.activeBrightness : KTZ_DEFAULT_BRIGHTNESS;
    return applyHardwareLocked(target, true);
}

int mapHardware(void) {
    if (!mapRegion(BL_GCC_BASE + (BL_GCC_VOTE_ENABLE & ~0xFFFu), 0x1000, gBl.gccVote)) return -1;
    if (!mapRegion(BL_GCC_BASE + 0x18000ULL, 0x1000, gBl.gccWrap1)) return -2;
    if (!mapRegion(BL_GCC_BASE + 0x23000ULL, 0x1000, gBl.gccCore1)) return -3;
    if (!mapRegion(BL_TLMM_BASE + BL_TILE_SOUTH, 0x90000ULL, gBl.tlmmSouth)) return -4;
    if (!mapRegion(BL_TLMM_BASE + BL_TILE_WEST + (BL_GPIO_HWEN * BL_GPIO_STRIDE), 0x1000, gBl.tlmmWest)) return -5;
    if (!mapRegion(BL_SE_BASE, BL_SE_SIZE, gBl.se)) return -6;
    return 0;
}

} // namespace

OSDefineMetaClassAndStructors(PipaBacklight, IOService)

bool PipaBacklight::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaBacklight");
    setProperty("compatible", "kinetic,ktz8866");
    setProperty("I2CAddress", static_cast<uint64_t>(KTZ_I2C_ADDR), 32);
    setProperty("I2CBus", "i2c11");
    setProperty("MaxBrightness", static_cast<uint64_t>(KTZ_MAX_BRIGHTNESS), 32);

    // Impersonate AppleARMBacklight on macOS/iPadOS so CoreBrightness & WindowServer
    // recognize the built-in display backlight and allow brightness / auto-brightness control.
    uint32_t control = 1u;
    PE_parse_boot_argn("backlight-control", &control, sizeof(control));
    if (control == 1u) {
        const OSSymbol *sym = OSSymbol::withCString("AppleARMBacklight");
        const OSMetaClass *appleCls = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
        OSSafeReleaseNULL(sym);
        if (appleCls) {
            gAppleBacklightMetaClass = appleCls;
            __atomic_store_n(&gBacklightImpersonating, true, __ATOMIC_RELEASE);
            setProperty("NativeSandboxGrantProcess", "backboardd,WindowServer,corebrightnessd");
            setProperty("backlight-control", kOSBooleanTrue);
            const uint8_t force = 1u;
            if (OSData *d = OSData::withBytes(&force, sizeof(force))) {
                setProperty("force-brightness-control", d);
                d->release();
            }
        } else {
            setProperty("backlight-control", kOSBooleanTrue);
        }
    }

    // Publish CoreBrightness marketing & calibration tables (required for macOS 27.3 slider & auto-brightness).
    if (OSData *marketing = OSData::withBytes(kMacMarketingTable, sizeof(kMacMarketingTable))) {
        setProperty("backlight-marketing-table", marketing);
        marketing->release();
    }
    if (OSData *lmax = OSData::withBytes(&kMacMarketingTable[16], sizeof(kMacMarketingTable[16]))) {
        setProperty("LmaxProduct", lmax);
        lmax->release();
    }
    setProperty("LminProduct", static_cast<uint64_t>(kMacMinNits), 32);
    setProperty("LmidProduct", static_cast<uint64_t>(kMacMidNits), 32);
    if (OSDictionary *cal = OSDictionary::withCapacity(6)) {
        const struct { const char *key; uint32_t val; } fields[] = {
            {"lMinProduct", static_cast<uint32_t>(kMacMarketingTable[0])},
            {"lMidProduct", static_cast<uint32_t>(kMacMarketingTable[12])},
            {"lMaxProduct", static_cast<uint32_t>(kMacMarketingTable[16])},
            {"lMinPanel",   static_cast<uint32_t>(kMacMarketingTable[0])},
            {"lMidPanel",   static_cast<uint32_t>(kMacMarketingTable[12])},
            {"lMaxPanel",   static_cast<uint32_t>(kMacMarketingTable[16])},
        };
        for (const auto &f : fields) {
            if (OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(f.val), 32)) {
                cal->setObject(f.key, n);
                n->release();
            }
        }
        setProperty("backlight-calibration-parameters", cal);
        cal->release();
    }

    publishTelemetry();
    registerService();
    return true;
}

void PipaBacklight::stop(IOService *provider) {
    IOService::stop(provider);
}

void PipaBacklight::publishTelemetry(void) {
    setProperty("DeviceID", static_cast<uint64_t>(gBl.deviceId), 32);
    setProperty("Brightness", static_cast<uint64_t>(gBl.currentBrightness), 32);
    setProperty("BrightnessPercent", static_cast<uint64_t>(ktz_raw_to_percent(gBl.currentBrightness)), 32);
    setProperty("BacklightEnabled", gBl.currentBrightness > 0 && !gBl.blanked);
    setProperty("SinksMask", static_cast<uint64_t>(gBl.blSinks), 32);

    // Publish standard macOS IODisplayParameters (including BrightnessMilliNits for CoreBrightness).
    OSDictionary *params = OSDictionary::withCapacity(3);
    if (params) {
        auto addRange = [](OSDictionary *dst, const char *key, uint32_t minVal, uint32_t maxVal, uint32_t curVal) {
            OSDictionary *entry = OSDictionary::withCapacity(3);
            if (!entry) return;
            OSPtr<OSNumber> nMin = OSNumber::withNumber(static_cast<unsigned long long>(minVal), 32);
            OSPtr<OSNumber> nMax = OSNumber::withNumber(static_cast<unsigned long long>(maxVal), 32);
            OSPtr<OSNumber> nVal = OSNumber::withNumber(static_cast<unsigned long long>(curVal), 32);
            if (nMin) { entry->setObject("min", nMin); nMin->release(); }
            if (nMax) { entry->setObject("max", nMax); nMax->release(); }
            if (nVal) { entry->setObject("value", nVal); nVal->release(); }
            dst->setObject(key, entry);
            entry->release();
        };
        const uint32_t cur = ktz_clamp_brightness(gBl.currentBrightness);
        const uint32_t lin = (cur * 65536u + (KTZ_MAX_BRIGHTNESS / 2u)) / KTZ_MAX_BRIGHTNESS;
        addRange(params, "brightness", 0u, KTZ_MAX_BRIGHTNESS, cur);
        addRange(params, "linear-brightness", 0u, 65536u, lin);
        addRange(params, "BrightnessMilliNits", kMacMinMilliNits, kMacMaxNits * 1000u, milliNitsForLevel(cur));
        setProperty("IODisplayParameters", params);
        params->release();
    }
}

IOReturn PipaBacklight::setBrightnessRaw(uint32_t raw) {
    int rc = pipa_backlight_set_brightness(raw);
    if (!rc) publishTelemetry();
    return rc ? kIOReturnIOError : kIOReturnSuccess;
}

uint32_t PipaBacklight::getBrightnessRaw(void) const {
    return gBl.currentBrightness;
}

IOReturn PipaBacklight::setBlanked(bool blanked) {
    int rc = pipa_backlight_set_power(blanked ? 0 : 1);
    if (!rc) publishTelemetry();
    return rc ? kIOReturnIOError : kIOReturnSuccess;
}

IOReturn PipaBacklight::setDimmed(bool dimmed) {
    int rc = pipa_backlight_set_dim(dimmed ? 1 : 0);
    if (!rc) publishTelemetry();
    return rc ? kIOReturnIOError : kIOReturnSuccess;
}

IOReturn PipaBacklight::setProperties(OSObject *properties) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    if (!dict) return kIOReturnBadArgument;

    if (OSBoolean *blankObj = OSDynamicCast(OSBoolean, dict->getObject("blank"))) {
        IOReturn r = setBlanked(blankObj->isTrue());
        if (r != kIOReturnSuccess) return r;
    }
    if (OSBoolean *dimObj = OSDynamicCast(OSBoolean, dict->getObject("dim"))) {
        IOReturn r = setDimmed(dimObj->isTrue());
        if (r != kIOReturnSuccess) return r;
    }
    if (OSNumber *nitsObj = OSDynamicCast(OSNumber, dict->getObject("brightness-nits"))) {
        const int32_t fixed = static_cast<int32_t>(nitsObj->unsigned32BitValue());
        return setBrightnessRaw(levelForNitsQ16(fixed));
    }
    if (OSNumber *brtObj = OSDynamicCast(OSNumber, dict->getObject("brightness"))) {
        return setBrightnessRaw(brtObj->unsigned32BitValue());
    }
    if (OSNumber *linObj = OSDynamicCast(OSNumber, dict->getObject("linear-brightness"))) {
        uint32_t lin = linObj->unsigned32BitValue();
        if (lin > 65536u) lin = 65536u;
        uint32_t raw = (lin * KTZ_MAX_BRIGHTNESS + 32768u) / 65536u;
        return setBrightnessRaw(raw);
    }
    if (OSDictionary *dp = OSDynamicCast(OSDictionary, dict->getObject("IODisplayParameters"))) {
        auto extractNum = [](OSObject *obj, uint32_t *outVal) -> bool {
            if (OSNumber *n = OSDynamicCast(OSNumber, obj)) { *outVal = n->unsigned32BitValue(); return true; }
            if (OSDictionary *d = OSDynamicCast(OSDictionary, obj)) {
                if (OSNumber *v = OSDynamicCast(OSNumber, d->getObject("value"))) {
                    *outVal = v->unsigned32BitValue();
                    return true;
                }
            }
            return false;
        };
        uint32_t val = 0;
        if (extractNum(dp->getObject("brightness"), &val)) {
            return setBrightnessRaw(val);
        }
        if (extractNum(dp->getObject("linear-brightness"), &val)) {
            if (val > 65536u) val = 65536u;
            return setBrightnessRaw((val * KTZ_MAX_BRIGHTNESS + 32768u) / 65536u);
        }
    }
    if (OSNumber *pctObj = OSDynamicCast(OSNumber, dict->getObject("brightness-percent"))) {
        int rc = pipa_backlight_set_percent(pctObj->unsigned32BitValue());
        if (!rc) publishTelemetry();
        return rc ? kIOReturnIOError : kIOReturnSuccess;
    }
    return kIOReturnSuccess;
}

extern "C" int pipa_backlight_set_brightness(uint32_t brightness) {
    if (!gBl.lock || !gBl.hwReady) return -31;
    IOLockLock(gBl.lock);
    uint32_t clamped = ktz_clamp_visible_brightness(brightness, 0);
    int rc;
    gBl.blanked = false;
    gBl.dimmed = false;
    gBl.activeBrightness = clamped;
    rc = applyDisplayStateLocked();
    updateRow("set");
    IOLockUnlock(gBl.lock);
    if (!rc && gService) gService->publishTelemetry();
    return rc;
}

extern "C" int pipa_backlight_set_percent(unsigned percent) {
    return pipa_backlight_set_brightness(ktz_percent_to_raw(percent));
}

extern "C" int pipa_backlight_set_power(int on) {
    if (!gBl.lock || !gBl.hwReady) return -31;
    IOLockLock(gBl.lock);
    gBl.blanked = (on == 0);
    int rc = applyDisplayStateLocked();
    updateRow(on ? "on" : "off");
    IOLockUnlock(gBl.lock);
    if (!rc && gService) gService->publishTelemetry();
    return rc;
}

extern "C" int pipa_backlight_set_dim(int dim) {
    if (!gBl.lock || !gBl.hwReady) return -31;
    IOLockLock(gBl.lock);
    gBl.dimmed = (dim != 0);
    int rc = applyDisplayStateLocked();
    updateRow(dim ? "dim" : "undim");
    IOLockUnlock(gBl.lock);
    if (!rc && gService) gService->publishTelemetry();
    return rc;
}

extern "C" void pipa_backlight_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;

    uint32_t stage = 0u;
    PE_parse_boot_argn("pipa-backlight", &stage, sizeof stage);
    pipa_backlight_stage_req = stage;
    if (stage == 0u) return;

    gBl.lock = IOLockAlloc();
    if (!gBl.lock) {
        pipa_backlight_error = -1;
        updateRow("lock-fail");
        return;
    }

    int rc = mapHardware();
    if (rc) {
        pipa_backlight_error = rc;
        updateRow("map-fail");
        IOLog("PipaBacklight: MMIO map failed (%d)\n", rc);
        return;
    }

    // Stage 1: read-only snapshot of GCC clocks, TLMM pins, and GENI identity.
    uint32_t vote = rd32(gBl.gccVote.va, BL_GCC_VOTE_ENABLE & 0xFFFu);
    uint32_t s3Cbcr = rd32(gBl.gccWrap1.va, BL_HALT_S3 & 0xFFFu);
    uint32_t sdaCtl = rd32(gBl.tlmmSouth.va, BL_GPIO_I2C_SDA * BL_GPIO_STRIDE);
    uint32_t sclCtl = rd32(gBl.tlmmSouth.va, BL_GPIO_I2C_SCL * BL_GPIO_STRIDE);
    uint32_t enpIo  = rd32(gBl.tlmmSouth.va, BL_GPIO_VDDPOS * BL_GPIO_STRIDE + 4u);
    uint32_t ennIo  = rd32(gBl.tlmmSouth.va, BL_GPIO_VDDNEG * BL_GPIO_STRIDE + 4u);
    uint32_t hwenIo = rd32(gBl.tlmmWest.va, 4u);
    IOLog("PipaBacklight: stage1 vote=%08x s3=%08x sda=%08x scl=%08x enp=%x enn=%x hwen=%x\n",
          vote, s3Cbcr, sdaCtl, sclCtl, enpIo & 3u, ennIo & 3u, hwenIo & 3u);
    pipa_backlight_stage_done = 1u;
    updateRow("snap");
    if (stage < 2u) return;

    // Stage 2: vote GCC wrap1 + SE3 clocks, mux GPIO 60/61 to qup11, verify GENI_SE_I2C, init 400 kHz.
    wr32(gBl.gccVote.va, BL_GCC_VOTE_ENABLE & 0xFFFu, vote | BL_VOTE_ALL);
    (void)rd32(gBl.gccVote.va, BL_GCC_VOTE_ENABLE & 0xFFFu);
    if ((rc = waitClkReady(gBl.gccWrap1.va, BL_HALT_M_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gBl.gccWrap1.va, BL_HALT_S_AHB & 0xFFFu, true)) != 0 ||
        (rc = waitClkReady(gBl.gccCore1.va, BL_HALT_CORE & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gBl.gccCore1.va, BL_HALT_CORE_2X & 0xFFFu, false)) != 0 ||
        (rc = waitClkReady(gBl.gccWrap1.va, BL_HALT_S3 & 0xFFFu, false)) != 0) {
        pipa_backlight_error = rc;
        updateRow("clk-fail");
        IOLog("PipaBacklight: QUP1/SE3 clock wait failed (%d)\n", rc);
        return;
    }

    uint32_t i2cPinCfg = bl_pin_cfg(BL_FUNC_QUP11, BL_DRIVE_2MA, 0u, 0u);
    wr32(gBl.tlmmSouth.va, BL_GPIO_I2C_SDA * BL_GPIO_STRIDE, i2cPinCfg);
    wr32(gBl.tlmmSouth.va, BL_GPIO_I2C_SCL * BL_GPIO_STRIDE, i2cPinCfg);

    gBl.fwRev = rd32(gBl.se.va, BL_GENI_FW_REVISION_RO);
    if (bl_geni_proto(gBl.fwRev) != BL_GENI_PROTO_I2C) {
        pipa_backlight_error = -15;
        updateRow("proto-mismatch");
        IOLog("PipaBacklight: SE3 fwRev=%08x proto=%u (expected I2C=3)\n", gBl.fwRev, bl_geni_proto(gBl.fwRev));
        return;
    }

    geniI2cInitBus(gBl.se.va);
    pipa_backlight_stage_done = 2u;
    updateRow("i2c-ready");
    if (stage < 3u) return;

    // Stage 3: read-only KTZ8866 probe over I2C11 @ 0x11.
    uint8_t lsb = 0, msb = 0, blEn = 0, cfg1 = 0, cfg2 = 0;
    IOLockLock(gBl.lock);
    rc = ktzReadRegLocked(KTZ_REG_DEVICE_ID, &gBl.deviceId);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_BL_CFG1, &cfg1);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_BL_CFG2, &cfg2);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_BRT_LSB, &lsb);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_BRT_MSB, &msb);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_BL_EN, &blEn);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_LCD_BIAS_CFG1, &gBl.biasCfg1);
    if (!rc) rc = ktzReadRegLocked(KTZ_REG_FLAG, &gBl.flagReg);
    IOLockUnlock(gBl.lock);
    if (rc) {
        pipa_backlight_error = rc;
        updateRow("probe-fail");
        IOLog("PipaBacklight: KTZ8866 read failed (%d)\n", rc);
        return;
    }

    uint32_t bootBrt = ktz_decode_brightness(lsb, msb);
    uint8_t bootSinks = static_cast<uint8_t>(blEn & KTZ_BL_SINKS_MASK);
    gBl.blSinks = bootSinks ? bootSinks : ktz_sinks_mask(KTZ_PIPA_NUM_SINKS);
    gBl.currentBrightness = bootBrt;
    gBl.activeBrightness = bootBrt ? bootBrt : KTZ_DEFAULT_BRIGHTNESS;
    pipa_backlight_current = bootBrt;
    pipa_backlight_enabled = (blEn & KTZ_BL_EN_BIT) ? 1u : 0u;
    pipa_backlight_stage_done = 3u;
    updateRow("probed");
    IOLog("PipaBacklight: KTZ8866 id=%02x cfg1=%02x cfg2=%02x brt=%u en=%02x bias=%02x flag=%02x\n",
          gBl.deviceId, cfg1, cfg2, bootBrt, blEn, gBl.biasCfg1, gBl.flagReg);
    if (stage < 4u) return;

    // Stage 4: enable control and publish IOKit PipaBacklight service (leaving LCD bias untouched).
    IOLockLock(gBl.lock);
    gBl.hwReady = true;
    // Apply pipa DTS ramp/dimming configuration (128 ms current ramp, 1 ms LED enable ramp) without touching bias.
    (void)ktzWriteRegLocked(KTZ_REG_BL_CFG2, ktz_ramp_cfg2(KTZ_PIPA_RAMP_DELAY_MS));
    (void)ktzWriteRegLocked(KTZ_REG_BL_DIMMING, ktz_dimming_reg(KTZ_PIPA_LED_EN_RAMP_MS));
    IOLockUnlock(gBl.lock);

    PipaBacklight *svc = new PipaBacklight;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gService = svc;
        pipa_backlight_stage_done = 4u;
        updateRow("published");
        IOLog("PipaBacklight: IOKit service published (brt=%u/%u)\n", gBl.currentBrightness, KTZ_MAX_BRIGHTNESS);
    } else {
        if (svc) svc->release();
        pipa_backlight_error = -40;
        updateRow("iokit-fail");
    }
}
