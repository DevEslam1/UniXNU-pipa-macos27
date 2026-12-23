// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of Xiaomi Pad 6 (pipa, SM8250) Smart Pen Wireless Charger (nuvolta,rx1665 on i2c8 @ 0x41)
// and NT36532 WGP Active Stylus HID bridge (`pipa-pen=<1..4>`):
//   1  read-only GCC wrap1/s0, TLMM pins (24/25/113/136/138/47/22/145), and Hall3/Hall4 dock snapshot
//   2  vote GCC wrap1/s0 clocks, configure TLMM pinmux, initialize GENI I2C on i2c8@a80000 (400 kHz)
//   3  probe nuvolta,rx1665@41 (16-bit regmap: 0x0063 <- 0x02, read 7-byte FW status block at 0x0028)
//   4  publish PipaPenCharger IOService + PipaStylusHid IOHIDDevice (receiving NT36532 WGP stylus frames via
//      pipa_pen_handle_touch_frame) and run Hall3/Hall4 reverse-TX charging supervisor with SOC/Iout safety cutoffs
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#ifndef PIPA_PEN_NO_HID_DEVICE
#include <IOKit/hid/IOHIDDevice.h>
#endif
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

extern "C" {
#include "PenChargerBoard.h"
#include "ExtraDriversPolicy.h"
#include "PipaPenCharger.h"

IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router) __attribute__((weak_import));
IOReturn armcpu_spi_mask(uint32_t intid, bool mask) __attribute__((weak_import));
#ifdef PIPA_PEN_HAVE_MACOS27_ABI
#include <mach/kmod.h>
extern kmod_info_t g_kernel_kmod_info;
void pipa_pen_static_init(void) __asm__("__GLOBAL__sub_I_PipaPenCharger.cpp");
#endif

char native_pen_rows[4][120];
volatile uint32_t native_pen_stage_req;
volatile uint32_t native_pen_stage_done;
volatile int native_pen_error;
volatile uint32_t native_pen_attached;
volatile uint32_t native_pen_charging;
volatile uint32_t native_pen_soc = 0xffu;
volatile uint32_t native_stylus_reports;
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

#ifndef PIPA_PEN_NO_HID_DEVICE
// Standard HID Digitizer / Pen / Stylus descriptor (Report ID 5, 11-byte report matching struct nvt_hid_stylus_report).
static const uint8_t kStylusHidDescriptor[] = {
    0x05, 0x0d,             // Usage Page (Digitizers)
    0x09, 0x02,             // Usage (Pen)
    0xa1, 0x01,             // Collection (Application)
    0x85, 0x05,             //   Report ID (5)
    0x09, 0x20,             //   Usage (Stylus)
    0xa1, 0x00,             //   Collection (Physical)
    0x09, 0x42,             //     Usage (Tip Switch)
    0x09, 0x44,             //     Usage (Barrel Switch)
    0x09, 0x5a,             //     Usage (Secondary Barrel Switch)
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x03, 0x81, 0x02,
    0x75, 0x02, 0x95, 0x01, 0x81, 0x03, // 2-bit padding
    0x09, 0x32,             //     Usage (In Range)
    0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
    0x75, 0x02, 0x95, 0x01, 0x81, 0x03, // 2-bit padding
    0x05, 0x01,             //     Usage Page (Generic Desktop)
    0x09, 0x30,             //     Usage (X)
    0x09, 0x31,             //     Usage (Y)
    0x15, 0x00, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
    0x05, 0x0d,             //     Usage Page (Digitizers)
    0x09, 0x30,             //     Usage (Tip Pressure)
    0x15, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x3d,             //     Usage (X Tilt)
    0x09, 0x3e,             //     Usage (Y Tilt)
    0x15, 0xa6, 0x25, 0x5a, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
    0x06, 0x00, 0xff,       //     Usage Page (Vendor)
    0x09, 0x01,             //     Usage (Pen Battery)
    0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0xc0,                   //   End Collection
    0xc0,                   // End Collection
};

class PipaStylusHid : public IOHIDDevice {
    OSDeclareDefaultStructors(PipaStylusHid)
public:
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newManufacturerString() const override { return OSString::withCString("Xiaomi/Novatek"); }
    OSString *newProductString() const override { return OSString::withCString("Xiaomi Smart Pen (NT36532 WGP)"); }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(0x2717u, 32); }
    OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(0x6532u, 32); }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kStylusHidDescriptor, sizeof kStylusHidDescriptor, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    void dispatchStylus(const nvt_hid_stylus_report &rep) {
        IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withBytes(&rep, sizeof rep, kIODirectionNone);
        if (!buf) return;
        handleReport(buf, kIOHIDReportTypeInput, 0);
        buf->release();
    }
};

OSDefineMetaClassAndStructors(PipaStylusHid, IOHIDDevice)
#endif

class PipaPenChargerService : public IOService {
    OSDeclareDefaultStructors(PipaPenChargerService)
public:
    void publishTelemetry(bool attached, bool charging, const rx1665_tx_telemetry &t, const rx1665_fw_info &fw) {
        setProperty("PenAttached", attached);
        setProperty("ReverseCharging", charging);
        setProperty("PenBatteryPercent", static_cast<uint64_t>(t.ui_soc), 32);
        setProperty("ReverseVoutMilliVolts", static_cast<uint64_t>(t.vout_mv), 32);
        setProperty("ReverseIoutMilliAmps", static_cast<uint64_t>(t.iout_ma), 32);
        setProperty("Rx1665BootFwId", static_cast<uint64_t>(fw.boot_id), 32);
        setProperty("Rx1665TxFwId", static_cast<uint64_t>(fw.tx_id), 32);
    }
};

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#pragma clang diagnostic ignored "-Wunused-variable"
#endif
OSDefineMetaClassAndStructors(PipaPenChargerService, IOService)
#ifdef __clang__
#pragma clang diagnostic pop
#endif

struct PenState {
    Region gcc, tlmm, se;
    PipaPenChargerService *svc = nullptr;
    IOLock *i2cLock = nullptr;
#ifndef PIPA_PEN_NO_HID_DEVICE
    PipaStylusHid *volatile stylusHid = nullptr;
#endif
    uint32_t gccVote = 0, s0Cbcr = 0, fwRev = 0;
    int hall3 = 1, hall4 = 1, wpcDet = 0;
    rx1665_fw_info fw = {};
    rx1665_tx_telemetry telem = {};
    unsigned fullSocCnt = 0;
    unsigned misalignCnt = 0;
    bool stylusWasInRange = false;
    bool irqAttached = false;
    bool rx1665Ready = false;
    volatile uint32_t irqWake = 0;
    volatile uint32_t irqCount = 0;
};

PenState gPen;

void geniI2cInit(uintptr_t se) {
    wr32(se, PEN_GENI_FORCE_DEFAULT, 1u);
    wr32(se, PEN_GENI_DMA_MODE_EN, 0u);
    wr32(se, PEN_GENI_BYTE_GRAN, 0u);
    wr32(se, PEN_GENI_TX_PACKING_CFG0, PEN_GENI_PACKING_CFG0);
    wr32(se, PEN_GENI_TX_PACKING_CFG1, PEN_GENI_PACKING_CFG1);
    wr32(se, PEN_GENI_RX_PACKING_CFG0, PEN_GENI_PACKING_CFG0);
    wr32(se, PEN_GENI_RX_PACKING_CFG1, PEN_GENI_PACKING_CFG1);
    wr32(se, PEN_GENI_CLK_SEL, 0u);
    wr32(se, PEN_GENI_SER_M_CLK_CFG, PEN_GENI_SER_CLK_EN | (PEN_I2C_400K_CLK_DIV << 4));
    wr32(se, PEN_I2C_SCL_COUNTERS, PEN_I2C_400K_SCL_COUNTERS);
    wr32(se, PEN_GENI_OUTPUT_CTRL, 0x7fu);
    wr32(se, PEN_GENI_M_IRQ_CLEAR, 0xffffffffu);
}

int geniWaitDone(uintptr_t se) {
    for (unsigned i = 0; i < 10000u; ++i) {
        uint32_t st = rd32(se, PEN_GENI_M_IRQ_STATUS);
        if (st & PEN_GENI_M_I2C_ERR_MASK) {
            wr32(se, PEN_GENI_M_IRQ_CLEAR, st);
            wr32(se, PEN_GENI_M_CMD_CTRL, PEN_GENI_M_CMD_ABORT);
            return -5;
        }
        if (st & PEN_GENI_M_CMD_DONE) {
            wr32(se, PEN_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(5u);
    }
    wr32(se, PEN_GENI_M_CMD_CTRL, PEN_GENI_M_CMD_CANCEL);
    return -110;
}

int geniI2cWrite(uintptr_t se, uint8_t addr7, const uint8_t *tx, size_t len, int stretch) {
    wr32(se, PEN_GENI_M_IRQ_CLEAR, 0xffffffffu);
    wr32(se, PEN_I2C_TX_TRANS_LEN, static_cast<uint32_t>(len));
    wr32(se, PEN_GENI_M_CMD0, pen_geni_i2c_m_cmd(PEN_I2C_CMD_WRITE, addr7, stretch));
    size_t pos = 0;
    while (pos < len) {
        uint32_t w = 0;
        for (unsigned b = 0; b < 4u && pos < len; ++b, ++pos) w |= static_cast<uint32_t>(tx[pos]) << (b * 8u);
        unsigned guard = 0;
        while ((rd32(se, PEN_GENI_TX_FIFO_STATUS) & 0x0fffffffu) >= 14u && ++guard < 2000u) IODelay(2u);
        wr32(se, PEN_GENI_TX_FIFO0, w);
    }
    return geniWaitDone(se);
}

int geniI2cRead(uintptr_t se, uint8_t addr7, uint8_t *rx, size_t len) {
    wr32(se, PEN_GENI_M_IRQ_CLEAR, 0xffffffffu);
    wr32(se, PEN_I2C_RX_TRANS_LEN, static_cast<uint32_t>(len));
    wr32(se, PEN_GENI_M_CMD0, pen_geni_i2c_m_cmd(PEN_I2C_CMD_READ, addr7, 0));
    size_t pos = 0;
    for (unsigned polls = 0; polls < 20000u; ++polls) {
        while (pos < len && (rd32(se, PEN_GENI_RX_FIFO_STATUS) & 0x0fffffffu) > 0u) {
            uint32_t w = rd32(se, PEN_GENI_RX_FIFO0);
            for (unsigned b = 0; b < 4u && pos < len; ++b, ++pos) rx[pos] = static_cast<uint8_t>((w >> (b * 8u)) & 0xffu);
        }
        uint32_t st = rd32(se, PEN_GENI_M_IRQ_STATUS);
        if (st & PEN_GENI_M_I2C_ERR_MASK) {
            wr32(se, PEN_GENI_M_IRQ_CLEAR, st);
            return -5;
        }
        if ((st & PEN_GENI_M_CMD_DONE) && pos >= len) {
            wr32(se, PEN_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(5u);
    }
    return -110;
}

// NuVolta RX1665 uses 16-bit big-endian register addresses (nu1665.c:56-60 reg_bits=16, val_bits=8).
int rx1665WriteReg(uintptr_t se, uint16_t reg, uint8_t val) {
    uint8_t buf[3] = { static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg & 0xffu), val };
    if (gPen.i2cLock) IOLockLock(gPen.i2cLock);
    int rc = geniI2cWrite(se, PEN_I2C_ADDR, buf, sizeof buf, 0);
    if (gPen.i2cLock) IOLockUnlock(gPen.i2cLock);
    return rc;
}

int rx1665ReadBuf(uintptr_t se, uint16_t reg, uint8_t *out, size_t len) {
    uint8_t addr[2] = { static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg & 0xffu) };
    if (gPen.i2cLock) IOLockLock(gPen.i2cLock);
    int rc = geniI2cWrite(se, PEN_I2C_ADDR, addr, sizeof addr, 1);
    if (rc == 0) rc = geniI2cRead(se, PEN_I2C_ADDR, out, len);
    if (gPen.i2cLock) IOLockUnlock(gPen.i2cLock);
    return rc;
}

int penCheckTlmmIrq(void) {
    if (!gPen.tlmm.va) return 0;
    const uint32_t stOff = pen_tlmm_ctl_off(PEN_GPIO_RX_IRQ) + PEN_GPIO_INTR_STATUS_OFF;
    const uint32_t st = rd32(gPen.tlmm.va, stOff);
    if (st & 1u) {
        wr32(gPen.tlmm.va, stOff, 0u);
        __atomic_fetch_add(&gPen.irqCount, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&gPen.irqWake, 1u, __ATOMIC_RELEASE);
        thread_wakeup((event_t)&gPen.irqWake);
        return 1;
    }
    return 0;
}

void penTlmmSpiHandler(void *) {
    (void)penCheckTlmmIrq();
}

void setReverseChargeHw(uintptr_t tlmm, uintptr_t se, bool enable) {
    if (enable) {
        wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), PEN_TLMM_IO_OUT);
        wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), PEN_TLMM_IO_OUT);
        IOSleep(10u);
        int rc = rx1665WriteReg(se, RX1665_REG_TRX_MODE_EN, RX1665_TRX_ENABLE);
        if (rc != 0) {
            native_pen_error = rc;
            wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), 0u);
            wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), 0u);
            native_pen_charging = 0u;
            return;
        }
    } else {
        (void)rx1665WriteReg(se, RX1665_REG_TRX_MODE_EN, RX1665_TRX_DISABLE);
        wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), 0u);
        wr32(tlmm, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), 0u);
    }
    native_pen_charging = enable ? 1u : 0u;
}

__attribute__((minsize)) int probeRx1665Fw(uintptr_t se, rx1665_fw_info &fw) {
    int rc = rx1665WriteReg(se, RX1665_REG_TRX_MODE_EN, RX1665_TRX_FW_QUERY);
    if (rc == 0) {
        IOSleep(100u);
        uint8_t fwBuf[7] = {};
        rc = rx1665ReadBuf(se, RX1665_REG_FW_STATUS_BASE, fwBuf, sizeof fwBuf);
        if (rc == 0) rx1665_decode_fw_status(fwBuf, &fw);
    }
    return rc;
}

int pollTxTelemetry(uintptr_t se, rx1665_tx_telemetry &out) {
    // nu1665.c:1302-1322 tx_info_update: 0x0000 <- 0x88, 0x0060 <- 0x01, sleep 20 ms, read 64B from 0x1200.
    int rc = rx1665WriteReg(se, RX1665_REG_SRAM_PREP, RX1665_SRAM_PREP_MAGIC);
    if (rc != 0) return rc;
    rc = rx1665WriteReg(se, RX1665_REG_TX_INFO_LATCH, 0x01u);
    if (rc != 0) return rc;
    IOSleep(20u);
    uint8_t sram[64] = {};
    rc = rx1665ReadBuf(se, RX1665_REG_SRAM_DATA_INFO, sram, sizeof sram);
    if (rc != 0) return rc;
    return rx1665_decode_sram(sram, sizeof sram, &out);
}

void formatRows(const char *status) {
    snprintf(native_pen_rows[0], sizeof native_pen_rows[0],
             "pen req=%u done=%u err=%d %s | vote=%08x s0=%08x fw=%08x",
             native_pen_stage_req, native_pen_stage_done, native_pen_error, status ? status : "",
             gPen.gccVote, gPen.s0Cbcr, gPen.fwRev);
    snprintf(native_pen_rows[1], sizeof native_pen_rows[1],
             "pen hall3=%d hall4=%d wpc=%d attached=%u chg=%u",
             gPen.hall3, gPen.hall4, gPen.wpcDet, native_pen_attached, native_pen_charging);
    snprintf(native_pen_rows[2], sizeof native_pen_rows[2],
             "rx1665 boot=%02x(%u) rx=%02x(%u) tx=%02x(%u) | soc=%u v=%u i=%u",
             gPen.fw.boot_id, gPen.fw.boot_ok, gPen.fw.rx_id, gPen.fw.rx_ok, gPen.fw.tx_id, gPen.fw.tx_ok,
             native_pen_soc, gPen.telem.vout_mv, gPen.telem.iout_ma);
    snprintf(native_pen_rows[3], sizeof native_pen_rows[3],
             "pen mac=%02x:%02x:%02x:%02x:%02x:%02x stylus_reps=%u",
             gPen.telem.pen_mac[0], gPen.telem.pen_mac[1], gPen.telem.pen_mac[2],
             gPen.telem.pen_mac[3], gPen.telem.pen_mac[4], gPen.telem.pen_mac[5],
             native_stylus_reports);
    static char lastStatus[32];
    const char *cur = status ? status : "";
    if (strcmp(lastStatus, cur) != 0) {
        strlcpy(lastStatus, cur, sizeof lastStatus);
        IOLog("PipaPenCharger: %s | %s | %s\n", native_pen_rows[0], native_pen_rows[1], native_pen_rows[2]);
    }
}

void penThread(void *, wait_result_t) {
    const unsigned req = native_pen_stage_req;
    if (!mapRegion(PEN_GCC_BASE, PEN_GCC_SIZE, gPen.gcc) ||
        !mapRegion(PEN_TLMM_BASE, 0x00c00000ULL, gPen.tlmm) ||
        !mapRegion(PEN_SE_BASE, PEN_SE_SIZE, gPen.se)) {
        native_pen_error = -1;
        formatRows("mmio-map-failed");
        return;
    }

    // Stage 1: read-only snapshot.
    gPen.gccVote = rd32(gPen.gcc.va, PEN_GCC_VOTE_ENABLE);
    gPen.s0Cbcr  = rd32(gPen.gcc.va, PEN_HALT_S0);
    gPen.hall3   = static_cast<int>(rd32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_HALL3)) & PEN_TLMM_IO_IN);
    gPen.hall4   = static_cast<int>(rd32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_HALL4)) & PEN_TLMM_IO_IN);
    gPen.wpcDet  = static_cast<int>(rd32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_WPC_DET)) & PEN_TLMM_IO_IN);
    native_pen_attached = static_cast<uint32_t>(rx1665_pen_attached(gPen.hall3, gPen.hall4));
    native_pen_stage_done = PEN_STAGE_SNAPSHOT;
    formatRows("stage1-snapshot");
    if (req < PEN_STAGE_BUS_INIT) return;

    // Stage 2: vote GCC wrap1/s0 clocks, configure TLMM pins, initialize GENI I2C on i2c8@a80000.
    wr32(gPen.gcc.va, PEN_GCC_VOTE_ENABLE, rd32(gPen.gcc.va, PEN_GCC_VOTE_ENABLE) | PEN_VOTE_ALL);
    for (unsigned i = 0; i < 1000u; ++i) {
        if ((rd32(gPen.gcc.va, PEN_HALT_S0) & PEN_CBCR_CLK_OFF) == 0u) break;
        IODelay(1u);
    }
    gPen.gccVote = rd32(gPen.gcc.va, PEN_GCC_VOTE_ENABLE);
    gPen.s0Cbcr  = rd32(gPen.gcc.va, PEN_HALT_S0);
    if (gPen.s0Cbcr & PEN_CBCR_CLK_OFF) {
        native_pen_error = -2;
        formatRows("stage2-s0-clk-halted");
        return;
    }

    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_I2C_SDA), pen_pin_cfg(PEN_PULL_NONE, PEN_FUNC_QUP8, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_I2C_SCL), pen_pin_cfg(PEN_PULL_NONE, PEN_FUNC_QUP8, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_RX_IRQ),  pen_pin_cfg(PEN_PULL_UP,   PEN_FUNC_GPIO, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_HALL3),   pen_pin_cfg(PEN_PULL_UP,   PEN_FUNC_GPIO, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_HALL4),   pen_pin_cfg(PEN_PULL_UP,   PEN_FUNC_GPIO, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_WPC_DET), pen_pin_cfg(PEN_PULL_DOWN, PEN_FUNC_GPIO, PEN_DRIVE_2MA, 0));
    wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), 0u);
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_REV_CHG_OVP), pen_pin_cfg(PEN_PULL_DOWN, PEN_FUNC_GPIO, PEN_DRIVE_16MA, 1));
    wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), 0u);
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_REV_BOOST),   pen_pin_cfg(PEN_PULL_DOWN, PEN_FUNC_GPIO, PEN_DRIVE_16MA, 1));

    gPen.fwRev = rd32(gPen.se.va, PEN_GENI_FW_REVISION_RO);
    geniI2cInit(gPen.se.va);
    gPen.i2cLock = IOLockAlloc();
    if (!gPen.i2cLock) {
        native_pen_error = -12;
        formatRows("stage2-lock-failed");
        return;
    }
    native_pen_stage_done = PEN_STAGE_BUS_INIT;
    formatRows("stage2-i2c8-ready");
    if (req < PEN_STAGE_IDENTIFY) return;

    // Stage 3: probe NuVolta RX1665 FW status (nu1665.c:4053-4083).
    int rc = probeRx1665Fw(gPen.se.va, gPen.fw);
    if (rc == 0) {
        gPen.rx1665Ready = true;
        native_pen_error = 0;
        native_pen_stage_done = PEN_STAGE_IDENTIFY;
        formatRows("stage3-rx1665-ok");
    } else if (pen_nack_is_expected_standby(gPen.hall3, gPen.hall4, rc)) {
        gPen.rx1665Ready = false;
        native_pen_error = 0;
        native_pen_stage_done = PEN_STAGE_IDENTIFY;
        formatRows("stage3-rx1665-standby");
        IOLog("PipaPenCharger: stage3-rx1665-standby (no pen docked)\n");
    } else {
        native_pen_error = rc;
        formatRows("stage3-rx1665-nack");
        return;
    }
    if (req < PEN_STAGE_ACTIVE) return;

    // Stage 4: publish PipaPenChargerService + PipaStylusHid and run Hall3/Hall4 charging supervisor.
#ifdef PIPA_PEN_HAVE_MACOS27_ABI
    void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (modHandle) {
        pipa_pen_static_init();
        (void)OSMetaClass::postModLoad(modHandle);
    }
#endif
    IOService *plat = IOService::getPlatform();
    PipaPenChargerService *svc = new PipaPenChargerService;
    if (svc && svc->init() && plat && svc->attach(plat) && svc->start(plat)) {
        svc->registerService();
        gPen.svc = svc;
    } else if (svc) {
        svc->release();
    }

#ifndef PIPA_PEN_NO_HID_DEVICE
    PipaStylusHid *hid = new PipaStylusHid;
    if (hid && hid->init() && plat && hid->attach(plat) && hid->start(plat)) {
        hid->registerService();
        __asm__ volatile("dmb ish" ::: "memory");
        gPen.stylusHid = hid;
    } else if (hid) {
        hid->release();
    }
#endif

    // Configure falling-edge non-threaded TLMM IRQ on PEN_GPIO_RX_IRQ (GPIO 113 NORTH, Linux patch 0102).
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_RX_IRQ) + PEN_GPIO_INTR_STATUS_OFF, 0u);
    wr32(gPen.tlmm.va, pen_tlmm_ctl_off(PEN_GPIO_RX_IRQ) + PEN_GPIO_INTR_CFG_OFF, pen_tlmm_intr_cfg_falling());
    uint32_t penTouchArg = 0u, penTouchIrqArg = 1u;
    (void)PE_parse_boot_argn("pipa-touch", &penTouchArg, sizeof penTouchArg);
    (void)PE_parse_boot_argn("pipa-touch-irq", &penTouchIrqArg, sizeof penTouchIrqArg);
    const bool touchOwnsTlmmIrq = ((penTouchArg & 0xffu) != 0u) && (penTouchIrqArg != 0u);
    if (touchOwnsTlmmIrq) {
        // TouchProbe owns INTID 240 exclusively and fans out to pipa_pen_on_tlmm_irq().
        gPen.irqAttached = true;
        IOLog("PipaPenCharger: deferring INTID %u to TouchProbe (shared via TouchProbe)\n",
              PEN_TLMM_SUMMARY_INTID);
    } else if (&armcpu_spi_attach != nullptr) {
        uint32_t rb = 0;
        uint64_t router = 0;
        IOReturn irc = armcpu_spi_attach(PEN_TLMM_SUMMARY_INTID, false, penTlmmSpiHandler, nullptr, &rb, &router);
        // kIOReturnExclusiveAccess means TouchProbe owns INTID 240 and fans out to pipa_pen_on_tlmm_irq().
        if (irc == kIOReturnSuccess || irc == kIOReturnExclusiveAccess) {
            gPen.irqAttached = true;
            if (irc == kIOReturnSuccess && &armcpu_spi_mask != nullptr) (void)armcpu_spi_mask(PEN_TLMM_SUMMARY_INTID, false);
        }
    }

    native_pen_stage_done = PEN_STAGE_ACTIVE;
    formatRows("stage4-running");

    rx1665_chg_fsm fsm = { 0, 0u, 0u, 0xffu };
    for (;;) {
        gPen.hall3 = static_cast<int>(rd32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_HALL3)) & PEN_TLMM_IO_IN);
        gPen.hall4 = static_cast<int>(rd32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_HALL4)) & PEN_TLMM_IO_IN);
        bool attached = rx1665_pen_attached(gPen.hall3, gPen.hall4) != 0;
        native_pen_attached = attached ? 1u : 0u;

        int dockAction = rx1665_chg_fsm_dock_step(&fsm, attached ? 1 : 0);
        if (attached && !gPen.rx1665Ready) {
            wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), PEN_TLMM_IO_OUT);
            wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), PEN_TLMM_IO_OUT);
            IOSleep(10u);
            int prc = probeRx1665Fw(gPen.se.va, gPen.fw);
            if (prc == 0) {
                gPen.rx1665Ready = true;
                native_pen_error = 0;
                formatRows("stage4-rx1665-ok");
                if (fsm.chg_active) setReverseChargeHw(gPen.tlmm.va, gPen.se.va, true);
            } else {
                native_pen_error = prc;
                fsm.chg_active = 0;
                wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_CHG_OVP), 0u);
                wr32(gPen.tlmm.va, pen_tlmm_io_off(PEN_GPIO_REV_BOOST), 0u);
                native_pen_charging = 0u;
            }
        } else {
            if (dockAction > 0) setReverseChargeHw(gPen.tlmm.va, gPen.se.va, true);
            else if (dockAction < 0) setReverseChargeHw(gPen.tlmm.va, gPen.se.va, false);
        }
        if (!attached) native_pen_soc = 0xffu;

        if (gPen.rx1665Ready && fsm.chg_active && pollTxTelemetry(gPen.se.va, gPen.telem) == 0) {
            if (rx1665_chg_fsm_telem_step(&fsm, &gPen.telem) < 0) {
                setReverseChargeHw(gPen.tlmm.va, gPen.se.va, false);
            }
            native_pen_soc = fsm.ui_soc;
        }
        gPen.fullSocCnt = fsm.full_soc_cnt;
        gPen.misalignCnt = fsm.misalign_cnt;

        if (gPen.svc) gPen.svc->publishTelemetry(attached, fsm.chg_active != 0, gPen.telem, gPen.fw);
        formatRows(fsm.chg_active ? "stage4-charging" : (attached ? "stage4-docked" : "stage4-idle"));
        if (gPen.irqAttached) {
            uint64_t deadline;
            clock_interval_to_deadline(1000u, kMillisecondScale, &deadline);
            assert_wait_deadline((event_t)&gPen.irqWake, THREAD_UNINT, deadline);
            if (__atomic_exchange_n(&gPen.irqWake, 0u, __ATOMIC_ACQ_REL)) clear_wait(current_thread(), THREAD_AWAKENED);
            thread_block(THREAD_CONTINUE_NULL);
        } else {
            IOSleep(1000u);
        }
    }
}

} // namespace

extern "C" void pipa_pen_charger_probe(void) {
    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-pen", &rawStage, sizeof rawStage) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof extraArg);
    unsigned stage = pipa_extra_resolve_stage(PIPA_EXTRA_PEN, hasExplicit, rawStage, extraArg);
    if (stage < PEN_STAGE_SNAPSHOT || native_pen_stage_req)
        return;
    native_pen_stage_req = stage;
    thread_t thread = nullptr;
    if (kernel_thread_start(penThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else native_pen_error = -12;
}

extern "C" void pipa_pen_handle_touch_frame(const uint8_t *touch_data, size_t len, uint32_t abs_x_max, uint32_t abs_y_max) {
#ifdef PIPA_PEN_NO_HID_DEVICE
    (void)touch_data; (void)len; (void)abs_x_max; (void)abs_y_max;
    return;
#else
    PipaStylusHid *hid = gPen.stylusHid;
    if (!hid || !touch_data) return;
    nvt_stylus_report st;
    if (nvt_parse_stylus(touch_data, len, &st) != 0) return;

    if (st.format_id == NVT_PEN_FORMAT_ACTIVE && st.in_range) {
        nvt_hid_stylus_report rep;
        // Use 1:1 native bounds matching PipaMacHidInput.cpp native_pen_frame() (Linux patch 0016
        // switched wgp_stylus from *2-1 to *10-1; scaling on macOS traps the stylus in top-left quadrant).
        uint32_t sxMax = abs_x_max ? abs_x_max : (NVT_PEN_MAX_X_DOUBLE / 2u);
        uint32_t syMax = abs_y_max ? abs_y_max : (NVT_PEN_MAX_Y_DOUBLE / 2u);
        nvt_stylus_to_hid(&st, sxMax, syMax, &rep);
        hid->dispatchStylus(rep);
        gPen.stylusWasInRange = true;
        native_stylus_reports = native_stylus_reports + 1u;
    } else if (st.format_id == NVT_PEN_FORMAT_NONE && gPen.stylusWasInRange) {
        nvt_hid_stylus_report lift = {};
        lift.report_id = 5u;
        hid->dispatchStylus(lift);
        gPen.stylusWasInRange = false;
        native_stylus_reports = native_stylus_reports + 1u;
    }
#endif
}

extern "C" int pipa_pen_on_tlmm_irq(void) {
    return penCheckTlmmIrq();
}
