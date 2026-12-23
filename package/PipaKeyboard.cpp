// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of Xiaomi Pad 6 (pipa, SM8250) Official Magnetic Keyboard (nanosic,803 on i2c2 @ 0x4c).
// Boot argument: `pipa-kbd=<1..4>`:
//   1  read-only GCC/TLMM/Hall snapshot
//   2  RPMh ldoc4/ldoc10 + GCC wrap0/s2 clocks + TLMM pinmux + Nanosic reset/wakeup + GENI I2C init
//   3  Nanosic 803 read-version handshake (66-byte cmd -> 68-byte response)
//   4  live keyboard + touchpad event loop publishing standard HID reports via PipaKeyboardHid (IOHIDDevice) and sink
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#ifdef PIPA_KBD_HAVE_MACOS27_HID_ABI
#include "OriginalHidDeviceMacABI.h"
#include <mach/kmod.h>
#else
#include <IOKit/hid/IOHIDDevice.h>
#endif
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "GpuPowerBoard.h"
#include "KeyboardBoard.h"
#include "PipaKeyboard.h"

extern uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router) __attribute__((weak_import));
IOReturn armcpu_spi_mask(uint32_t intid, bool mask) __attribute__((weak_import));
#ifdef PIPA_KBD_HAVE_MACOS27_HID_ABI
extern kmod_info_t g_kernel_kmod_info;
kern_return_t OSKextLoadKextWithIdentifier(const char *identifier);
void pipa_keyboard_static_init(void) __asm__("__GLOBAL__sub_I_PipaKeyboard.cpp");
#endif

char native_kbd_rows[4][120];
volatile uint32_t native_kbd_stage_req;
volatile uint32_t native_kbd_stage_done;
volatile int native_kbd_error;
volatile uint32_t native_kbd_packets;
volatile uint32_t native_kbd_key_reports;
volatile uint32_t native_kbd_tp_reports;
volatile uint32_t native_kbd_status_wakes;
}

namespace {

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

bool mapRegion(uint64_t phys, uint64_t len, Region &r) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    r.keep = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    r.va = r.keep ? static_cast<uintptr_t>(r.keep->getVirtualAddress()) : 0;
    return r.va != 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
    return *reinterpret_cast<volatile uint32_t *>(base + off);
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

uint64_t nowMs() {
    uint64_t absT = 0, ns = 0;
    clock_get_uptime(&absT);
    absolutetime_to_nanoseconds(absT, &ns);
    return ns / 1000000ULL;
}

} // namespace

// UniXNU-compliant HID descriptor (unixnu.com/porting/input §6):
//   Report ID 1: Boot Keyboard (8B) + Output LEDs (Caps Lock)
//   Report ID 2: Keyboard Power (0x07/0x66) Input + Feature (1B) -> sets KeyboardEnabled on fold/close
//   Report ID 3: Consumer Control (0x0C/0x01, 2B) -> Nanosic media/brightness/volume keys
//   Report ID 4: Relative Mouse + Scroll Wheel (4B) -> macOS pointer/scroll
//   Report ID 5: HID Touch Pad (0x0D/0x05) + 3x Finger (0x0D/0x22) in cm (Unit 0x11) -> iPadOS SmartCoverServiceFilter
#define PIPA_KBD_TP_FINGER_DESC \
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x00, \
    0x09, 0x42, 0x09, 0x47, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02, \
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03, \
    0x09, 0x51, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, \
    0x05, 0x01, 0x55, 0x0e, 0x65, 0x11, \
    0x09, 0x30, 0x35, 0x00, 0x46, 0xe8, 0x03, 0x15, 0x00, 0x26, 0x3f, 0x0b, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02, \
    0x09, 0x31, 0x35, 0x00, 0x46, 0x71, 0x02, 0x15, 0x00, 0x26, 0x07, 0x07, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02, \
    0x55, 0x00, 0x65, 0x00, 0x35, 0x00, 0x45, 0x00, \
    0xc0

static const uint8_t kKbdHidDescriptor[] = {
    // Report ID 1: Keyboard (matches ShengHidInput/NativeHidInput.cpp)
    0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x03,
    0x19, 0x00, 0x29, 0x65, 0x15, 0x00, 0x25, 0x65,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
    // Output LED report (Caps Lock = bit 1)
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x91, 0x03,
    // Report ID 2: Keyboard Power (0x07/0x66) Input + Feature for KeyboardEnabled
    0x85, 0x02,
    0x05, 0x07, 0x09, 0x66, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x75, 0x07, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x07, 0x09, 0x66, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0xb1, 0x02,
    0x75, 0x07, 0x95, 0x01, 0xb1, 0x03,
    0xc0,
    // Report ID 3: Consumer Control (16-bit usage)
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x03,
    0x19, 0x00, 0x2a, 0xff, 0x03, 0x15, 0x00, 0x26, 0xff, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xc0,
    // Report ID 4: Relative Mouse + Scroll Wheel (macOS pointer/scroll)
    0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x04,
    0x09, 0x01, 0xa1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0x05, 0x0c, 0x0a, 0x38, 0x02,
    0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xc0, 0xc0,
    // Report ID 5: HID Touch Pad (0x0D/0x05) + 3x Finger (0x0D/0x22) in centimetres (Unit 0x11)
    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x05,
    PIPA_KBD_TP_FINGER_DESC,
    PIPA_KBD_TP_FINGER_DESC,
    PIPA_KBD_TP_FINGER_DESC,
    0x05, 0x0d, 0x09, 0x54, 0x15, 0x00, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x56, 0x15, 0x00, 0x27, 0xff, 0xff, 0x00, 0x00, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0xc0,
};
#undef PIPA_KBD_TP_FINGER_DESC

class PipaKeyboardHid : public IOHIDDevice {
    OSDeclareDefaultStructors(PipaKeyboardHid)
public:
    OSString *newTransportString() const override { return OSString::withCString("I2C"); }
    OSString *newManufacturerString() const override { return OSString::withCString("Xiaomi/Nanosic"); }
    OSString *newProductString() const override { return OSString::withCString("Xiaomi Pad 6 Magnetic Keyboard"); }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(0x2717u, 32); }
    OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(0x0803u, 32); }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kKbdHidDescriptor, sizeof kKbdHidDescriptor, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
#ifndef PIPA_KBD_HAVE_MACOS27_HID_ABI
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override {
        const uint8_t reportID = static_cast<uint8_t>(options & 0xffu);
        if (report && reportType == kIOHIDReportTypeFeature && (reportID == 2u || reportID == 0u)) {
            kbd_hid_power_report pr = { 2u, coverEnabled ? 1u : 0u };
            const size_t n = report->getLength() < sizeof pr ? report->getLength() : sizeof pr;
            report->writeBytes(0, &pr, n);
            return kIOReturnSuccess;
        }
        return kIOReturnUnsupported;
    }
#endif
    volatile uint8_t coverEnabled = 1u;
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits options) override {
        (void)options;
        if (reportType == kIOHIDReportTypeOutput && report && report->getLength() >= 1u) {
            uint8_t leds[2] = {};
            report->readBytes(0, leds, report->getLength() >= 2u ? 2u : 1u);
            uint8_t ledByte = (report->getLength() >= 2u && leds[0] == 1u) ? leds[1] : leds[0];
            pipa_keyboard_set_caps_led((ledByte & 0x02u) != 0u);
        }
        return kIOReturnSuccess;
    }
    void dispatchReport(const uint8_t *bytes, size_t len) {
        IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withBytes(bytes, len, kIODirectionNone);
        if (!buf) return;
        handleReport(buf, kIOHIDReportTypeInput, 0);
        buf->release();
    }
};

OSDefineMetaClassAndStructors(PipaKeyboardHid, IOHIDDevice)

namespace {

struct KbdState {
    Region gcc, tlmm, se;
    PipaKeyboardHid *hid = nullptr;
    IOLock *i2cLock = nullptr;
    uint32_t gccVote = 0, s2Cbcr = 0, fwRev = 0;
    uint32_t hallN = 0, hallS = 0, statusPin = 0;
    uint8_t verRsp[16] = {};
    uint32_t vregsVoted = 0;
    bool busReady = false;
    bool irqAttached = false;
    volatile bool powerOn = true;
    bool mcuAsleep = false;
    uint8_t coverEnabled = 1u;
    volatile uint32_t irqWake = 0;
    volatile uint32_t statusWake = 0;
    volatile uint32_t irqCount = 0;
    uint64_t lastActivityMs = 0;
    kbd_tp_tracker tp = {};
};

KbdState gKbd;
pipa_kbd_report_sink_fn volatile gSink = nullptr;
void *volatile gSinkCtx = nullptr;

// Vote RPMh VRM regulator via CMD-DB + apps_rsc DRV2 (same sequence verified on pipa in GpuProbe.cpp).
int rpmhVoteVreg(volatile uint32_t *drv, uint32_t baseAddr, uint32_t mv) {
    auto r = [&](uint32_t off) -> uint32_t { return drv[off / 4u]; };
    auto w = [&](uint32_t off, uint32_t v) { drv[off / 4u] = v; __asm__ volatile("dsb sy" ::: "memory"); };
    constexpr uint32_t kTcsBase = 0xd00u, kTcsStride = 672u, kCmdStride = 20u;
    auto tcs = [&](unsigned id, uint32_t reg) -> uint32_t { return kTcsBase + kTcsStride * id + reg; };
    unsigned id = 0;
    for (; id < 2u; ++id) if (r(tcs(id, 0x18u))) break;
    if (id == 2u) return -1;
    const uint32_t addrs[3] = { baseAddr + 0x0u, baseAddr + 0x8u, baseAddr + 0x4u };
    const uint32_t datas[3] = { mv & 0x1fffu, 7u, 1u }; // PMIC5 HPM = 7, enable = 1
    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) | (1u << id));
    for (unsigned c = 0; c < 3u; ++c) {
        w(tcs(id, 0x30u) + kCmdStride * c, 8u | (1u << 16) | (1u << 8));
        w(tcs(id, 0x34u) + kCmdStride * c, addrs[c]);
        w(tcs(id, 0x38u) + kCmdStride * c, datas[c]);
    }
    w(tcs(id, 0x1cu), 0x7u);
    uint32_t ctrl = r(tcs(id, 0x14u));
    ctrl &= ~(1u << 24); w(tcs(id, 0x14u), ctrl);
    ctrl &= ~(1u << 16); w(tcs(id, 0x14u), ctrl);
    w(tcs(id, 0x14u), 1u << 16);
    w(tcs(id, 0x14u), (1u << 16) | (1u << 24));
    unsigned polls = 0;
    for (; polls < 2000u && !(r(kTcsBase + 0x04u) & (1u << id)); ++polls) IODelay(5u);
    w(kTcsBase + 0x08u, 1u << id);
    w(tcs(id, 0x1cu), 0u);
    w(kTcsBase + 0x00u, r(kTcsBase + 0x00u) & ~(1u << id));
    return polls < 2000u ? 0 : -2;
}

unsigned enableKbdRegulators() {
    uint64_t dbVa = ml_io_map(KBD_CMD_DB_BASE, KBD_CMD_DB_SIZE);
    uint64_t rscVa = ml_io_map(KBD_RPMH_RSC_DRV2_BASE, KBD_RPMH_RSC_DRV2_SIZE);
    if (!dbVa || !rscVa) return 0u;
    const uint8_t *db = reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(dbVa));
    volatile uint32_t *drv = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(rscVa));
    struct { const char *name; uint32_t mv; } rails[2] = {
        { KBD_VREG_1V8_NAME, KBD_VREG_1V8_MV },
        { KBD_VREG_3V3_NAME, KBD_VREG_3V3_MV },
    };
    unsigned ok = 0;
    for (unsigned i = 0; i < 2u; ++i) {
        gpb_cmd_db_entry e = {};
        if (gpb_cmd_db_find(db, KBD_CMD_DB_SIZE, rails[i].name, &e) == 0 && e.address) {
            if (rpmhVoteVreg(drv, e.address, rails[i].mv) == 0) ++ok;
        }
    }
    return ok;
}

void geniI2cInit(uintptr_t se) {
    wr32(se, KBD_GENI_FORCE_DEFAULT, 1u);
    wr32(se, KBD_GENI_DMA_MODE_EN, 0u);          // FIFO mode
    wr32(se, KBD_GENI_BYTE_GRAN, 0u);
    wr32(se, KBD_GENI_TX_PACKING_CFG0, KBD_GENI_PACKING_CFG0);
    wr32(se, KBD_GENI_TX_PACKING_CFG1, KBD_GENI_PACKING_CFG1);
    wr32(se, KBD_GENI_RX_PACKING_CFG0, KBD_GENI_PACKING_CFG0);
    wr32(se, KBD_GENI_RX_PACKING_CFG1, KBD_GENI_PACKING_CFG1);
    wr32(se, KBD_GENI_CLK_SEL, 0u);
    wr32(se, KBD_GENI_SER_M_CLK_CFG, KBD_GENI_SER_CLK_EN | (KBD_I2C_400K_CLK_DIV << 4));
    wr32(se, KBD_I2C_SCL_COUNTERS, KBD_I2C_400K_SCL_COUNTERS);
    wr32(se, KBD_GENI_OUTPUT_CTRL, 0x7fu);
    wr32(se, KBD_GENI_M_IRQ_CLEAR, 0xffffffffu);
}

int geniWaitDone(uintptr_t se) {
    for (unsigned i = 0; i < 10000u; ++i) {
        uint32_t st = rd32(se, KBD_GENI_M_IRQ_STATUS);
        if (st & KBD_GENI_M_I2C_ERR_MASK) {
            wr32(se, KBD_GENI_M_IRQ_CLEAR, st);
            wr32(se, KBD_GENI_M_CMD_CTRL, KBD_GENI_M_CMD_ABORT);
            return -5;
        }
        if (st & KBD_GENI_M_CMD_DONE) {
            wr32(se, KBD_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(5u);
    }
    wr32(se, KBD_GENI_M_CMD_CTRL, KBD_GENI_M_CMD_CANCEL);
    return -110;
}

int geniI2cWrite(uintptr_t se, uint8_t addr7, const uint8_t *tx, size_t len, int stretch) {
    wr32(se, KBD_GENI_M_IRQ_CLEAR, 0xffffffffu);
    wr32(se, KBD_I2C_TX_TRANS_LEN, static_cast<uint32_t>(len));
    wr32(se, KBD_GENI_M_CMD0, kbd_geni_i2c_m_cmd(KBD_I2C_CMD_WRITE, addr7, stretch));
    size_t pos = 0;
    while (pos < len) {
        uint32_t w = 0;
        for (unsigned b = 0; b < 4u && pos < len; ++b, ++pos) w |= static_cast<uint32_t>(tx[pos]) << (b * 8u);
        unsigned guard = 0;
        while ((rd32(se, KBD_GENI_TX_FIFO_STATUS) & 0x0fffffffu) >= 14u && ++guard < 2000u) IODelay(2u);
        wr32(se, KBD_GENI_TX_FIFO0, w);
    }
    return geniWaitDone(se);
}

int geniI2cRead(uintptr_t se, uint8_t addr7, uint8_t *rx, size_t len) {
    wr32(se, KBD_GENI_M_IRQ_CLEAR, 0xffffffffu);
    wr32(se, KBD_I2C_RX_TRANS_LEN, static_cast<uint32_t>(len));
    wr32(se, KBD_GENI_M_CMD0, kbd_geni_i2c_m_cmd(KBD_I2C_CMD_READ, addr7, 0));
    size_t pos = 0;
    for (unsigned polls = 0; polls < 20000u; ++polls) {
        while (pos < len && (rd32(se, KBD_GENI_RX_FIFO_STATUS) & 0x0fffffffu) > 0u) {
            uint32_t w = rd32(se, KBD_GENI_RX_FIFO0);
            for (unsigned b = 0; b < 4u && pos < len; ++b, ++pos) rx[pos] = static_cast<uint8_t>((w >> (b * 8u)) & 0xffu);
        }
        uint32_t st = rd32(se, KBD_GENI_M_IRQ_STATUS);
        if (st & KBD_GENI_M_I2C_ERR_MASK) {
            wr32(se, KBD_GENI_M_IRQ_CLEAR, st);
            return -5;
        }
        if ((st & KBD_GENI_M_CMD_DONE) && pos >= len) {
            wr32(se, KBD_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(5u);
    }
    return -110;
}

// Nanosic 803 I2C wire format (nanosic_803.c:201-257): reg prefix byte (0x00 for regmap version, or 0x4c for packets).
int nanosicWritePacket(uint8_t prefix, const uint8_t data[KBD_NANOSIC_WRITE_LEN]) {
    if (!gKbd.busReady || !gKbd.i2cLock) return -19;
    uint8_t frame[1u + KBD_NANOSIC_WRITE_LEN];
    frame[0] = prefix;
    memcpy(frame + 1u, data, KBD_NANOSIC_WRITE_LEN);
    IOLockLock(gKbd.i2cLock);
    int rc = geniI2cWrite(gKbd.se.va, KBD_I2C_ADDR, frame, sizeof frame, 0);
    IOLockUnlock(gKbd.i2cLock);
    return rc;
}

int nanosicReadPacket(uint8_t prefix, uint8_t out[KBD_NANOSIC_READ_LEN]) {
    if (!gKbd.busReady || !gKbd.i2cLock) return -19;
    IOLockLock(gKbd.i2cLock);
    int rc = geniI2cWrite(gKbd.se.va, KBD_I2C_ADDR, &prefix, 1u, 1);
    if (rc == 0) rc = geniI2cRead(gKbd.se.va, KBD_I2C_ADDR, out, KBD_NANOSIC_READ_LEN);
    IOLockUnlock(gKbd.i2cLock);
    return rc;
}

void resetAndWakeNanosic(uintptr_t tlmm) {
    // Verified against pipa-mainline/linux commits 44dbf525 & c7aa5a82:
    //   reset-gpios (141) = GPIO_ACTIVE_LOW (LOW = assert reset, HIGH = release)
    //   sleep-gpios (155) = GPIO_ACTIVE_LOW (LOW = assert sleep, HIGH = awake)
    //   vdd-gpios   (127) = GPIO_ACTIVE_HIGH
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_RESET), 0u);
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_SLEEP), 0u);
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_VDD), 0u);
    IOSleep(100u);
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_VDD), KBD_TLMM_IO_OUT);
    IOSleep(2u);
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_RESET), KBD_TLMM_IO_OUT);
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_SLEEP), KBD_TLMM_IO_OUT);
    IOSleep(25u);

    // Wakeup check (pipa-mainline/linux c7aa5a82): chip is asleep while IRQ stays HIGH;
    // retry twice waiting for IRQ LOW, otherwise pulse active-low reset for 100 ms + 500 ms settle.
    if (rd32(tlmm, kbd_tlmm_io_off(KBD_GPIO_IRQ)) & KBD_TLMM_IO_IN) {
        bool awake = false;
        for (unsigned retry = 0; retry < 2u; ++retry) {
            if (!(rd32(tlmm, kbd_tlmm_io_off(KBD_GPIO_IRQ)) & KBD_TLMM_IO_IN)) {
                awake = true;
                break;
            }
            IOSleep(1u);
        }
        if (!awake) {
            wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_RESET), 0u);
            IOSleep(100u);
            wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_RESET), KBD_TLMM_IO_OUT);
            IOSleep(500u);
        }
    }
}

void wakeNanosicIfNeeded(uintptr_t tlmm) {
    if (!gKbd.mcuAsleep || !tlmm) return;
    // Patch 0240: keep regulators powered across suspend; toggle active-low sleep GPIO (155) HIGH to wake.
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_SLEEP), KBD_TLMM_IO_OUT);
    IOSleep(25u);
    gKbd.mcuAsleep = false;
    gKbd.lastActivityMs = nowMs();
}

void sleepNanosic(uintptr_t tlmm) {
    if (gKbd.mcuAsleep || !tlmm) return;
    // Patch 0240: park MCU via active-low sleep GPIO (155 = LOW) without cutting pogo/LDO rails.
    wr32(tlmm, kbd_tlmm_io_off(KBD_GPIO_SLEEP), 0u);
    gKbd.mcuAsleep = true;
}

int kbdCheckTlmmIrq(void) {
    if (!gKbd.tlmm.va) return 0;
    const uint32_t irqOff = kbd_tlmm_ctl_off(KBD_GPIO_IRQ) + KBD_GPIO_INTR_STATUS_OFF;
    const uint32_t stOff  = kbd_tlmm_ctl_off(KBD_GPIO_STATUS) + KBD_GPIO_INTR_STATUS_OFF;
    const uint32_t irqSt  = rd32(gKbd.tlmm.va, irqOff);
    const uint32_t stSt   = rd32(gKbd.tlmm.va, stOff);
    if (irqSt & 1u) wr32(gKbd.tlmm.va, irqOff, 0u);
    if (stSt & 1u) {
        wr32(gKbd.tlmm.va, stOff, 0u);
        if (!gKbd.powerOn) __atomic_store_n(&gKbd.statusWake, 1u, __ATOMIC_RELEASE);
    }
    if ((irqSt | stSt) & 1u) {
        __atomic_fetch_add(&gKbd.irqCount, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&gKbd.irqWake, 1u, __ATOMIC_RELEASE);
        thread_wakeup((event_t)&gKbd.irqWake);
        return 1;
    }
    return 0;
}

void kbdTlmmSpiHandler(void *) {
    (void)kbdCheckTlmmIrq();
}

void emitReport(const uint8_t *bytes, size_t len) {
    if (gKbd.hid) gKbd.hid->dispatchReport(bytes, len);
    pipa_kbd_report_sink_fn sink = gSink;
    __asm__ volatile("dmb ish" ::: "memory");
    if (sink) sink(gSinkCtx, bytes, len);
}

void formatRows(const char *status) {
    snprintf(native_kbd_rows[0], sizeof native_kbd_rows[0],
             "kbd req=%u done=%u err=%d %s | vote=%08x s2=%08x fw=%08x vregs=%u/2",
             native_kbd_stage_req, native_kbd_stage_done, native_kbd_error, status ? status : "",
             gKbd.gccVote, gKbd.s2Cbcr, gKbd.fwRev, gKbd.vregsVoted);
    snprintf(native_kbd_rows[1], sizeof native_kbd_rows[1],
             "kbd pins hallN=%u hallS=%u status=%u busReady=%d",
             gKbd.hallN, gKbd.hallS, gKbd.statusPin, gKbd.busReady ? 1 : 0);
    snprintf(native_kbd_rows[2], sizeof native_kbd_rows[2],
             "kbd ver %02x %02x %02x %02x %02x %02x %02x %02x",
             gKbd.verRsp[0], gKbd.verRsp[1], gKbd.verRsp[2], gKbd.verRsp[3],
             gKbd.verRsp[4], gKbd.verRsp[5], gKbd.verRsp[6], gKbd.verRsp[7]);
    snprintf(native_kbd_rows[3], sizeof native_kbd_rows[3],
             "kbd pkts=%u key_rep=%u tp_rep=%u hid=%d",
             native_kbd_packets, native_kbd_key_reports, native_kbd_tp_reports, gKbd.hid ? 1 : 0);
    IOLog("PipaKeyboard: %s | %s | %s\n", native_kbd_rows[0], native_kbd_rows[1], native_kbd_rows[2]);
}

void kbdThread(void *, wait_result_t) {
    const unsigned req = native_kbd_stage_req;
    if (!mapRegion(KBD_GCC_BASE, KBD_GCC_SIZE, gKbd.gcc) ||
        !mapRegion(KBD_TLMM_BASE, 0x00c00000ULL, gKbd.tlmm) ||
        !mapRegion(KBD_SE_BASE, KBD_SE_SIZE, gKbd.se)) {
        native_kbd_error = -1;
        formatRows("mmio-map-failed");
        return;
    }

    // Stage 1: read-only snapshot.
    gKbd.gccVote   = rd32(gKbd.gcc.va, KBD_GCC_VOTE_ENABLE);
    gKbd.s2Cbcr    = rd32(gKbd.gcc.va, KBD_HALT_S2);
    gKbd.hallN     = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_N)) & KBD_TLMM_IO_IN;
    gKbd.hallS     = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_S)) & KBD_TLMM_IO_IN;
    gKbd.statusPin = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_STATUS)) & KBD_TLMM_IO_IN;
    native_kbd_stage_done = KBD_STAGE_SNAPSHOT;
    formatRows("stage1-snapshot");
    if (req < KBD_STAGE_POWER_BUS) return;

    // Stage 2: RPMh regulators + GCC wrap0/s2 clocks + TLMM pinmux + Nanosic reset/wakeup + GENI I2C init.
    gKbd.vregsVoted = enableKbdRegulators();
    wr32(gKbd.gcc.va, KBD_GCC_VOTE_ENABLE, rd32(gKbd.gcc.va, KBD_GCC_VOTE_ENABLE) | KBD_VOTE_ALL);
    for (unsigned i = 0; i < 1000u; ++i) {
        if ((rd32(gKbd.gcc.va, KBD_HALT_S2) & KBD_CBCR_CLK_OFF) == 0u) break;
        IODelay(1u);
    }
    gKbd.gccVote = rd32(gKbd.gcc.va, KBD_GCC_VOTE_ENABLE);
    gKbd.s2Cbcr  = rd32(gKbd.gcc.va, KBD_HALT_S2);
    if (gKbd.s2Cbcr & KBD_CBCR_CLK_OFF) {
        native_kbd_error = -2;
        formatRows("stage2-s2-clk-halted");
        return;
    }

    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_I2C_SDA), kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_QUP2, KBD_DRIVE_2MA, 0));
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_I2C_SCL), kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_QUP2, KBD_DRIVE_2MA, 0));
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_IRQ),     kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 0));
    wr32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_RESET), 0u);
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_RESET), kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 1));
    wr32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_SLEEP), 0u);
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_SLEEP), kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 1));
    wr32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_VDD),   0u);
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_VDD),   kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 1));

    gKbd.fwRev = rd32(gKbd.se.va, KBD_GENI_FW_REVISION_RO);
    geniI2cInit(gKbd.se.va);
    gKbd.i2cLock = IOLockAlloc();
    if (!gKbd.i2cLock) {
        native_kbd_error = -12;
        formatRows("stage2-lock-failed");
        return;
    }
    resetAndWakeNanosic(gKbd.tlmm.va);
    gKbd.busReady = true;
    native_kbd_stage_done = KBD_STAGE_POWER_BUS;
    formatRows("stage2-bus-ready");
    if (req < KBD_STAGE_IDENTIFY) return;

    // Stage 3: Nanosic 803 read-version probe (nanosic_803.c:166-197).
    uint8_t cmd[KBD_NANOSIC_WRITE_LEN];
    uint8_t rsp[KBD_NANOSIC_READ_LEN];
    kbd_build_version_cmd(cmd);
    int rc = -1;
    for (unsigned attempt = 0; attempt < 5u; ++attempt) {
        rc = nanosicWritePacket(0x00u, cmd);
        if (rc == 0) {
            IOSleep(2u);
            rc = nanosicReadPacket(0x00u, rsp);
            if (rc == 0) break;
        }
        IOSleep(50u);
    }
    if (rc != 0) {
        native_kbd_error = rc;
        formatRows("stage3-no-keyboard-attached");
        return;
    }
    memcpy(gKbd.verRsp, rsp, sizeof gKbd.verRsp);
    native_kbd_stage_done = KBD_STAGE_IDENTIFY;
    formatRows("stage3-nanosic-ok");
    if (req < KBD_STAGE_ACTIVE) return;

    // Stage 4: publish PipaKeyboardHid IOHIDDevice and run IRQ-polled packet loop with 75 ms touchpad release timer.
#ifdef PIPA_KBD_HAVE_MACOS27_HID_ABI
    (void)OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily");
    void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (modHandle) {
        pipa_keyboard_static_init();
        (void)OSMetaClass::postModLoad(modHandle);
    }
#endif
    PipaKeyboardHid *hid = new PipaKeyboardHid;
    if (hid && hid->init()) {
        IOService *plat = IOService::getPlatform();
        if (plat && hid->attach(plat) && hid->start(plat)) {
            hid->registerService();
            gKbd.hid = hid;
        } else {
            hid->release();
        }
    } else if (hid) {
        hid->release();
    }
    native_kbd_stage_done = KBD_STAGE_ACTIVE;
    formatRows("stage4-running");

    // Configure TLMM rising-edge IRQ on KBD_GPIO_IRQ (100 NORTH) and KBD_GPIO_STATUS (46 SOUTH, patch 0241).
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_STATUS), kbd_pin_cfg(KBD_PULL_NONE, KBD_FUNC_GPIO, KBD_DRIVE_2MA, 0));
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_IRQ) + KBD_GPIO_INTR_STATUS_OFF, 0u);
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_STATUS) + KBD_GPIO_INTR_STATUS_OFF, 0u);
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_IRQ) + KBD_GPIO_INTR_CFG_OFF, kbd_tlmm_intr_cfg_rising());
    wr32(gKbd.tlmm.va, kbd_tlmm_ctl_off(KBD_GPIO_STATUS) + KBD_GPIO_INTR_CFG_OFF, kbd_tlmm_intr_cfg_rising());
    uint32_t kbdTouchArg = 0u, kbdTouchIrqArg = 1u;
    (void)PE_parse_boot_argn("pipa-touch", &kbdTouchArg, sizeof kbdTouchArg);
    (void)PE_parse_boot_argn("pipa-touch-irq", &kbdTouchIrqArg, sizeof kbdTouchIrqArg);
    const bool touchOwnsTlmmIrq = ((kbdTouchArg & 0xffu) != 0u) && (kbdTouchIrqArg != 0u);
    if (touchOwnsTlmmIrq) {
        // TouchProbe owns INTID 240 exclusively and fans out to pipa_kbd_on_tlmm_irq().
        gKbd.irqAttached = true;
        IOLog("PipaKeyboard: deferring INTID %u to TouchProbe (shared via TouchProbe)\n",
              KBD_TLMM_SUMMARY_INTID);
    } else if (&armcpu_spi_attach != nullptr) {
        uint32_t rb = 0;
        uint64_t router = 0;
        IOReturn irc = armcpu_spi_attach(KBD_TLMM_SUMMARY_INTID, false, kbdTlmmSpiHandler, nullptr, &rb, &router);
        // kIOReturnExclusiveAccess means TouchProbe owns INTID 240 and fans out to pipa_kbd_on_tlmm_irq().
        if (irc == kIOReturnSuccess || irc == kIOReturnExclusiveAccess) {
            gKbd.irqAttached = true;
            if (irc == kIOReturnSuccess && &armcpu_spi_mask != nullptr) (void)armcpu_spi_mask(KBD_TLMM_SUMMARY_INTID, false);
        }
    }

    // Publish initial Keyboard Power (0x07/0x66) state from Hall sensors (unixnu.com/porting/input §6).
    gKbd.hallN = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_N)) & KBD_TLMM_IO_IN;
    gKbd.hallS = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_S)) & KBD_TLMM_IO_IN;
    gKbd.statusPin = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_STATUS)) & KBD_TLMM_IO_IN;
    gKbd.coverEnabled = static_cast<uint8_t>(kbd_cover_enabled(gKbd.hallN, gKbd.hallS));
    if (gKbd.hid) gKbd.hid->coverEnabled = gKbd.coverEnabled;
    {
        kbd_hid_power_report pr = { 2u, gKbd.coverEnabled };
        emitReport(reinterpret_cast<const uint8_t *>(&pr), sizeof pr);
    }

    uint64_t lastTpMs = 0;
    gKbd.lastActivityMs = nowMs();
    bool tpActive = false;
    uint32_t prevIrq = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_IRQ)) & KBD_TLMM_IO_IN;
    uint32_t prevStatus = gKbd.statusPin;
    for (;;) {
        // Patch 0240/0241: KBD_GPIO_STATUS (GPIO 46 SOUTH, IRQ_TYPE_EDGE_RISING) is a wake IRQ while panel is off.
        uint32_t statusNow = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_STATUS)) & KBD_TLMM_IO_IN;
        bool statusRising = (statusNow && !prevStatus);
        prevStatus = statusNow;
        gKbd.statusPin = statusNow;
        if (__atomic_exchange_n(&gKbd.statusWake, 0u, __ATOMIC_ACQ_REL) || (statusRising && !gKbd.powerOn)) {
            native_kbd_status_wakes = native_kbd_status_wakes + 1u;
            // Report wake activity via Keyboard Power / Consumer wake pulse (matches 0240 KEY_WAKEUP).
            kbd_hid_power_report pr = { 2u, gKbd.coverEnabled };
            emitReport(reinterpret_cast<const uint8_t *>(&pr), sizeof pr);
        }

        // Gate keyboard & touchpad input on Hall lid/folio sensors and notify KeyboardEnabled changes.
        uint32_t hallN = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_N)) & KBD_TLMM_IO_IN;
        uint32_t hallS = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_HALL_S)) & KBD_TLMM_IO_IN;
        uint8_t coverNow = static_cast<uint8_t>(kbd_cover_enabled(hallN, hallS));
        if (coverNow != gKbd.coverEnabled) {
            gKbd.hallN = hallN;
            gKbd.hallS = hallS;
            gKbd.coverEnabled = coverNow;
            if (gKbd.hid) gKbd.hid->coverEnabled = coverNow;
            if (!coverNow) {
                // Cover folded/closed: release any held keys and lift touchpad contacts cleanly.
                kbd_hid_keyboard_report emptyKey = { 1u, 0u, 0u, {} };
                emitReport(reinterpret_cast<const uint8_t *>(&emptyKey), sizeof emptyKey);
                if (tpActive || gKbd.tp.tracking) {
                    kbd_touchpad_frame emptyTp = {};
#ifndef PIPA_KBD_HAVE_MACOS27_HID_ABI
                    kbd_hid_touchpad_report tr;
                    kbd_tp_to_hid_touchpad(&emptyTp, static_cast<uint16_t>((nowMs() * 10u) & 0xffffu), &tr);
                    emitReport(reinterpret_cast<const uint8_t *>(&tr), sizeof tr);
#else
                    kbd_hid_mouse_report mr;
                    if (kbd_tp_to_mouse(&gKbd.tp, &emptyTp, &mr)) {
                        emitReport(reinterpret_cast<const uint8_t *>(&mr), sizeof mr);
                    }
#endif
                    tpActive = false;
                }
            }
            kbd_hid_power_report pr = { 2u, coverNow };
            emitReport(reinterpret_cast<const uint8_t *>(&pr), sizeof pr);
        }

        uint32_t irqNow = rd32(gKbd.tlmm.va, kbd_tlmm_io_off(KBD_GPIO_IRQ)) & KBD_TLMM_IO_IN;
        if (gKbd.powerOn && irqNow && !prevIrq) {
            wakeNanosicIfNeeded(gKbd.tlmm.va);
            gKbd.lastActivityMs = nowMs();
            uint8_t pkt[KBD_NANOSIC_READ_LEN] = {};
            if (nanosicReadPacket(KBD_I2C_ADDR, pkt) == 0) {
                native_kbd_packets = native_kbd_packets + 1u;
                if (gKbd.coverEnabled) {
                    kbd_parsed_packet ev;
                    enum kbd_event_kind kind = kbd_parse_packet(pkt, sizeof pkt, &ev);
                    if (kind == KBD_EVT_KEYBOARD) {
                        emitReport(reinterpret_cast<const uint8_t *>(&ev.kbd), sizeof ev.kbd);
                        native_kbd_key_reports = native_kbd_key_reports + 1u;
                    } else if (kind == KBD_EVT_CONSUMER) {
                        kbd_hid_consumer_report cr = { 3u, ev.consumer_usage };
                        emitReport(reinterpret_cast<const uint8_t *>(&cr), sizeof cr);
                        native_kbd_key_reports = native_kbd_key_reports + 1u;
                    } else if (kind == KBD_EVT_TOUCHPAD) {
                        lastTpMs = nowMs();
                        tpActive = (ev.tp.count != 0u || ev.tp.buttons != 0u);
#ifndef PIPA_KBD_HAVE_MACOS27_HID_ABI
                        kbd_hid_touchpad_report tr;
                        kbd_tp_to_hid_touchpad(&ev.tp, static_cast<uint16_t>((lastTpMs * 10u) & 0xffffu), &tr);
                        emitReport(reinterpret_cast<const uint8_t *>(&tr), sizeof tr);
                        native_kbd_tp_reports = native_kbd_tp_reports + 1u;
#else
                        kbd_hid_mouse_report mr;
                        if (kbd_tp_to_mouse(&gKbd.tp, &ev.tp, &mr)) {
                            emitReport(reinterpret_cast<const uint8_t *>(&mr), sizeof mr);
                            native_kbd_tp_reports = native_kbd_tp_reports + 1u;
                        }
#endif
                    }
                }
            }
        }
        prevIrq = irqNow;

        // Touchpad inactivity release after 75 ms (nanosic_803.c:27, 318-330).
        if ((tpActive || gKbd.tp.tracking) && (nowMs() - lastTpMs) >= KBD_NANOSIC_TP_TIMEOUT_MS) {
            kbd_touchpad_frame empty = {};
#ifndef PIPA_KBD_HAVE_MACOS27_HID_ABI
            kbd_hid_touchpad_report tr;
            kbd_tp_to_hid_touchpad(&empty, static_cast<uint16_t>((nowMs() * 10u) & 0xffffu), &tr);
            emitReport(reinterpret_cast<const uint8_t *>(&tr), sizeof tr);
#else
            kbd_hid_mouse_report mr;
            if (kbd_tp_to_mouse(&gKbd.tp, &empty, &mr)) {
                emitReport(reinterpret_cast<const uint8_t *>(&mr), sizeof mr);
            }
#endif
            tpActive = false;
        }

        // Patch 0240: park MCU after 20s inactivity without cutting regulators.
        if (gKbd.powerOn && !gKbd.mcuAsleep && !tpActive && (nowMs() - gKbd.lastActivityMs) >= KBD_SLEEP_TIMEOUT_MS) {
            sleepNanosic(gKbd.tlmm.va);
        }

        if (gKbd.irqAttached) {
            uint64_t deadline;
            unsigned waitMs = tpActive ? 4u : 50u;
            clock_interval_to_deadline(waitMs, kMillisecondScale, &deadline);
            assert_wait_deadline((event_t)&gKbd.irqWake, THREAD_UNINT, deadline);
            if (__atomic_exchange_n(&gKbd.irqWake, 0u, __ATOMIC_ACQ_REL)) clear_wait(current_thread(), THREAD_AWAKENED);
            thread_block(THREAD_CONTINUE_NULL);
        } else {
            IOSleep(4u);
        }
    }
}

} // namespace

extern "C" __attribute__((minsize)) void pipa_keyboard_probe(void) {
    uint32_t explicitStage = 0u;
    int hasExplicit = (PE_parse_boot_argn("pipa-kbd", &explicitStage, sizeof explicitStage) != 0);
    uint32_t stage = kbd_default_stage(hasExplicit, explicitStage);
    if (stage < KBD_STAGE_SNAPSHOT || native_kbd_stage_req) {
        if (!native_kbd_stage_req && hasExplicit && stage == KBD_STAGE_OFF) {
            IOLog("PipaKeyboard: disabled (pipa-kbd=0)\n");
        }
        return;
    }
    native_kbd_stage_req = stage;
    thread_t thread = nullptr;
    if (kernel_thread_start(kbdThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
        IOLog("PipaKeyboard: starting stage=%u (%s)\n", stage, hasExplicit ? "explicit" : "default");
    } else {
        native_kbd_error = -12;
        IOLog("PipaKeyboard: thread start failed err=-12\n");
    }
}

extern "C" void native_keyboard_set_sink(pipa_kbd_report_sink_fn sink, void *ctx) {
    gSink = nullptr;
    __asm__ volatile("dmb ish" ::: "memory");
    gSinkCtx = ctx;
    __asm__ volatile("dmb ish" ::: "memory");
    gSink = sink;
}

extern "C" int pipa_keyboard_set_caps_led(int enable) {
    if (!gKbd.busReady) return -19;
    wakeNanosicIfNeeded(gKbd.tlmm.va);
    uint8_t cmd[KBD_NANOSIC_WRITE_LEN];
    kbd_build_caps_led_cmd(cmd, enable);
    return nanosicWritePacket(KBD_I2C_ADDR, cmd);
}

extern "C" int pipa_kbd_on_tlmm_irq(void) {
    return kbdCheckTlmmIrq();
}

extern "C" int pipa_kbd_set_power(int on) {
    gKbd.powerOn = (on != 0);
    if (!gKbd.busReady) return 0;
    if (on) {
        wakeNanosicIfNeeded(gKbd.tlmm.va);
        uint8_t cmd[KBD_NANOSIC_WRITE_LEN];
        kbd_build_screen_state_cmd(cmd, 1);
        return nanosicWritePacket(KBD_I2C_ADDR, cmd);
    } else {
        uint8_t cmd[KBD_NANOSIC_WRITE_LEN];
        kbd_build_screen_state_cmd(cmd, 0);
        int rc = nanosicWritePacket(KBD_I2C_ADDR, cmd);
        sleepNanosic(gKbd.tlmm.va);
        return rc;
    }
}
