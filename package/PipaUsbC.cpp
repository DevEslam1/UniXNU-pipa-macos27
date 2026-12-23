// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged USB-C Role Switch (PM8150B Type-C + PD PHY) and FSA4480 Orientation/SBU/Audio Mux driver
// for Xiaomi Pad 6 (pipa, SM8250) under UniXNU (macOS 27 / iPadOS).
// Boot arguments:
//   pipa-usbc=<0..4>  0 = disabled (default);
//                     1 = read-only snapshot of GCC wrap2/s1 clocks, TLMM 44/45 pins, and PM8150B Type-C/PDPHY;
//                     2 = enable QUP2 SE1 (i2c15 @ 0x00884000, 400 kHz), probe FSA4480 @ 0x42, read DEVICE_ID;
//                     3 = initialize FSA4480 safe defaults and sync orientation/mode from PM8150B CC state;
//                     4 = enable PM8150B PD PHY (PPID 0x217) + live role/orientation/audio-accessory monitor
//                         and publish `PipaUsbC` IOService telemetry.
//
// Hardware constants & pure break-before-make mux / PD logic live in UsbCBoard.h (host-tested by UsbCTests.c).
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaUsbC.h"
extern "C" {
#include "UsbCBoard.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_usbc_static_init(void) __asm__("__GLOBAL__sub_I_PipaUsbC.cpp");
extern void pipa_usb_host_notify_vbus(int vbus_present) __attribute__((weak_import));
extern void pipa_fastcharge_notify_vbus(int vbus_present, uint32_t advertised_ma) __attribute__((weak_import));
extern int pipa_wcd9380_notify_usb_audio(int mode) __attribute__((weak_import));

char native_usbc_row[160];
volatile uint32_t native_usbc_stats[16];
volatile int native_usbc_error;
volatile uint32_t native_usbc_stage_done;
}

class PipaUsbCService : public IOService {
    OSDeclareDefaultStructors(PipaUsbCService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    void publish(const struct usbc_port_state &st, const struct fsa4480_id &id,
                 enum usbc_mux_mode mode, uint8_t fsaEn, uint8_t pdEn);
private:
    void setU32(const char *key, uint32_t val);
};

OSDefineMetaClassAndStructors(PipaUsbCService, IOService)

void PipaUsbCService::setU32(const char *key, uint32_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaUsbCService::publish(const struct usbc_port_state &st, const struct fsa4480_id &id,
                              enum usbc_mux_mode mode, uint8_t fsaEn, uint8_t pdEn) {
    setU32("Attached", static_cast<uint32_t>(st.attached));
    setU32("Orientation", static_cast<uint32_t>(st.orientation));
    setU32("DataRole", static_cast<uint32_t>(st.data_role));
    setU32("VbusPresent", static_cast<uint32_t>(st.vbus_present));
    setU32("AdvertisedSinkMA", st.advertised_sink_ma);
    setU32("MuxMode", static_cast<uint32_t>(mode));
    setU32("Fsa4480DeviceId", id.raw);
    setU32("Fsa4480SwitchEnable", fsaEn);
    setU32("PdPhyEnabled", pdEn & 1u);
}

namespace {

constexpr uint64_t kSpmiCore = 0x0c440000ULL;
constexpr uint64_t kSpmiChnls = 0x0c600000ULL;
constexpr uint64_t kSpmiObsrvr = 0x0e600000ULL;
constexpr uint64_t kSpmiCnfg = 0x0c40a000ULL;
constexpr uint32_t kSpmiApidMap = 0x900u;
constexpr uint32_t kSpmiCnfgOwner = 0x700u;
constexpr uint32_t kSpmiMaxApids = 512u;
constexpr uint64_t kSpmiObsStride = 0x80ULL;
constexpr uint64_t kSpmiChnlStride = 0x10000ULL;

struct Region {
    OSSharedPtr<IOMemoryMap> map;
    uintptr_t va = 0;
};

static inline void dsbBarrier() { __asm__ volatile("dsb sy" ::: "memory"); }

bool mapRegion(uint64_t phys, uint64_t len, Region &out) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, len);
    if (!mem) return false;
    out.map = OSSharedPtr<IOMemoryMap>(mem->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    mem->release();
    out.va = out.map ? static_cast<uintptr_t>(out.map->getVirtualAddress()) : 0;
    return out.va != 0;
}

uint32_t rd32(uintptr_t base, uint32_t off) { return *reinterpret_cast<volatile uint32_t *>(base + off); }
void wr32(uintptr_t base, uint32_t off, uint32_t v) {
    *reinterpret_cast<volatile uint32_t *>(base + off) = v;
    dsbBarrier();
}

volatile uint32_t *mapPage(uint64_t phys) {
    uint64_t page = ml_io_map(phys & ~0xFFFULL, 0x1000ULL);
    return page ? reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(page + (phys & 0xFFFULL))) : nullptr;
}

struct SpmiBus {
    volatile uint32_t *core = nullptr, *cnfg = nullptr;
    uint32_t apids = 0;
    volatile uint32_t *obsTypec = nullptr, *chTypec = nullptr;
    volatile uint32_t *obsPdphy = nullptr, *chPdphy = nullptr;
    volatile uint32_t *obsDcdc = nullptr, *obsUsbin = nullptr;
    bool ready = false;

    int findApid(uint16_t ppid, uint32_t *out) const {
        int found = -1;
        for (uint32_t i = 0; i < apids; ++i) {
            uint32_t m = core[(kSpmiApidMap + 4u * i) / 4u];
            if (!m || ((m >> 8) & 0xFFFu) != ppid) continue;
            if (found < 0 || (cnfg[(kSpmiCnfgOwner + 4u * i) / 4u] & 7u) == 0u) found = static_cast<int>(i);
        }
        if (found < 0) return -1;
        *out = static_cast<uint32_t>(found);
        return 0;
    }

    bool init() {
        core = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCore, 0x2000ULL)));
        cnfg = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kSpmiCnfg, 0x1000ULL)));
        if (!core || !cnfg) return false;
        apids = core[1] & 0x7FFu;
        if (core[0] < 0x50000000u || core[0] >= 0x70000000u || !apids || apids > kSpmiMaxApids) return false;
        uint32_t a = 0;
        if (findApid(USBC_SPMI_PPID_TYPEC, &a) == 0) {
            obsTypec = mapPage(kSpmiObsrvr + kSpmiObsStride * a);
            chTypec = mapPage(kSpmiChnls + kSpmiChnlStride * a);
        }
        if (findApid(USBC_SPMI_PPID_PDPHY, &a) == 0) {
            obsPdphy = mapPage(kSpmiObsrvr + kSpmiObsStride * a);
            chPdphy = mapPage(kSpmiChnls + kSpmiChnlStride * a);
        }
        if (findApid(USBC_SPMI_PPID_DCDC, &a) == 0) obsDcdc = mapPage(kSpmiObsrvr + kSpmiObsStride * a);
        if (findApid(USBC_SPMI_PPID_USBIN, &a) == 0) obsUsbin = mapPage(kSpmiObsrvr + kSpmiObsStride * a);
        ready = (obsTypec != nullptr && obsPdphy != nullptr && obsDcdc != nullptr && obsUsbin != nullptr);
        return ready;
    }

    static int waitDone(volatile uint32_t *e) {
        for (uint32_t i = 0; i < 100000u; ++i) {
            uint32_t s = e[2];  // SPMI_STATUS +0x08
            if (s & 1u) return (s & 0xEu) ? 2 : 0;
        }
        return 1;
    }

    int read8(uint16_t ppid, uint8_t reg, uint8_t *val) const {
        volatile uint32_t *obs = (ppid == USBC_SPMI_PPID_TYPEC) ? obsTypec :
                                 (ppid == USBC_SPMI_PPID_PDPHY) ? obsPdphy :
                                 (ppid == USBC_SPMI_PPID_DCDC)  ? obsDcdc :
                                 (ppid == USBC_SPMI_PPID_USBIN) ? obsUsbin : nullptr;
        if (!obs) return -1;
        int rc = -1;
        for (unsigned attempt = 0; attempt < 4u; ++attempt) {
            obs[0] = (1u << 27) | (static_cast<uint32_t>(reg) << 4);
            dsbBarrier();
            rc = waitDone(obs);
            if (rc == 0) {
                *val = static_cast<uint8_t>(obs[6]);  // RDATA0 +0x18
                return 0;
            }
            IODelay(100);
        }
        return rc;
    }

    int write8(uint16_t ppid, uint8_t reg, uint8_t val) const {
        volatile uint32_t *ch = (ppid == USBC_SPMI_PPID_TYPEC) ? chTypec :
                                (ppid == USBC_SPMI_PPID_PDPHY) ? chPdphy : nullptr;
        if (!ch) return -1;
        int rc = -1;
        for (unsigned attempt = 0; attempt < 4u; ++attempt) {
            ch[4] = val;  // WDATA0 +0x10
            ch[0] = static_cast<uint32_t>(reg) << 4;
            dsbBarrier();
            rc = waitDone(ch);
            if (rc == 0) return 0;
            IODelay(100);
        }
        return rc;
    }
};

struct UsbCState {
    Region gccVote, gccWrap2, gccCore, tlmmPins, i2c15;
    SpmiBus spmi;
    IOLock *lock = nullptr;
    unsigned stageReq = 0;
    bool i2cReady = false;
    bool fsaReady = false;
    uint8_t fsaCurEnable = 0;
    struct fsa4480_id fsaId = {};
    struct usbc_port_state port = {};
    enum usbc_mux_mode muxMode = USBC_MUX_SAFE;
    bool audioOverride = false;
    bool dpOverride = false;
    uint8_t pdEnReg = 0;
    PipaUsbCService *svc = nullptr;
};

UsbCState gUsbC;

// Minimal FIFO-mode GENI I2C15 master transactions (same proven register protocol as PipaBacklight):
int geniI2cWaitDone(uintptr_t se) {
    for (unsigned i = 0; i < 5000u; ++i) {
        uint32_t st = rd32(se, USBC_GENI_M_IRQ_STATUS);
        if (st & USBC_GENI_M_I2C_ERR_MASK) {
            wr32(se, USBC_GENI_M_IRQ_CLEAR, st);
            return -2;
        }
        if (st & USBC_GENI_M_CMD_DONE) {
            wr32(se, USBC_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(2);
    }
    wr32(se, USBC_GENI_M_CMD_CTRL, 1u << 1);  // M_GENI_CMD_ABORT
    return -1;
}

int geniI2cWriteReg(uintptr_t se, uint8_t addr, uint8_t reg, uint8_t val) {
    wr32(se, USBC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, USBC_I2C_TX_TRANS_LEN, 2u);
    wr32(se, USBC_GENI_M_CMD0, usbc_geni_i2c_m_cmd(USBC_GENI_I2C_CMD_WRITE, addr, 0u));
    wr32(se, USBC_GENI_TX_FIFO0, static_cast<uint32_t>(reg) | (static_cast<uint32_t>(val) << 8));
    return geniI2cWaitDone(se);
}

int geniI2cReadReg(uintptr_t se, uint8_t addr, uint8_t reg, uint8_t *out) {
    wr32(se, USBC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, USBC_I2C_TX_TRANS_LEN, 1u);
    wr32(se, USBC_GENI_M_CMD0, usbc_geni_i2c_m_cmd(USBC_GENI_I2C_CMD_WRITE, addr, USBC_GENI_I2C_STOP_STRETCH));
    wr32(se, USBC_GENI_TX_FIFO0, static_cast<uint32_t>(reg));
    int rc = geniI2cWaitDone(se);
    if (rc) return rc;

    wr32(se, USBC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, USBC_I2C_RX_TRANS_LEN, 1u);
    wr32(se, USBC_GENI_M_CMD0, usbc_geni_i2c_m_cmd(USBC_GENI_I2C_CMD_READ, addr, 0u));
    rc = geniI2cWaitDone(se);
    if (rc) return rc;
    *out = static_cast<uint8_t>(rd32(se, USBC_GENI_RX_FIFO0) & 0xFFu);
    return 0;
}

int cbI2cRead8(void *c, uint8_t addr, uint8_t reg, uint8_t *out) {
    UsbCState *s = static_cast<UsbCState *>(c);
    return s->i2cReady ? geniI2cReadReg(s->i2c15.va, addr, reg, out) : -1;
}

int cbI2cWrite8(void *c, uint8_t addr, uint8_t reg, uint8_t val) {
    UsbCState *s = static_cast<UsbCState *>(c);
    return s->i2cReady ? geniI2cWriteReg(s->i2c15.va, addr, reg, val) : -1;
}

int cbSpmiRead8(void *c, uint16_t ppid, uint8_t reg, uint8_t *out) {
    UsbCState *s = static_cast<UsbCState *>(c);
    return s->spmi.ready ? s->spmi.read8(ppid, reg, out) : -1;
}

int cbSpmiWrite8(void *c, uint16_t ppid, uint8_t reg, uint8_t val) {
    UsbCState *s = static_cast<UsbCState *>(c);
    return s->spmi.ready ? s->spmi.write8(ppid, reg, val) : -1;
}

void cbDelayUs(void *, unsigned us) {
    if (us >= 1000u) IOSleep(us / 1000u);
    else IODelay(us);
}

bool enableI2c15Hardware() {
    uint32_t vote = rd32(gUsbC.gccVote.va, 0x010u);  // GCC + 0x52010
    wr32(gUsbC.gccVote.va, 0x010u, vote | USBC_VOTE_I2C15_ALL);
    for (unsigned i = 0; i < 200u; ++i) {
        if (!(rd32(gUsbC.gccWrap2.va, USBC_HALT_WRAP2_M_AHB - 0x1e000u) & USBC_CBCR_CLK_OFF) &&
            !(rd32(gUsbC.gccWrap2.va, USBC_HALT_WRAP2_S1 - 0x1e000u) & USBC_CBCR_CLK_OFF) &&
            !(rd32(gUsbC.gccCore.va, USBC_HALT_WRAP2_CORE - 0x23000u) & USBC_CBCR_CLK_OFF)) {
            break;
        }
        IODelay(5);
    }

    // Configure TLMM GPIO 44 (SDA) & GPIO 45 (SCL) on SOUTH tile: func 1 (qup15), 2 mA, bias-disable.
    uint32_t pinCfg = usbc_pin_cfg(USBC_FUNC_QUP15, USBC_DRIVE_2MA, 0u, 0u);
    wr32(gUsbC.tlmmPins.va, 0x0000u, pinCfg);
    wr32(gUsbC.tlmmPins.va, 0x1000u, pinCfg);

    uintptr_t se = gUsbC.i2c15.va;
    uint32_t proto = (rd32(se, USBC_GENI_FW_REVISION_RO) >> 8) & 0xFFu;
    if (proto != USBC_GENI_PROTO_I2C) {
        IOLog("PipaUsbC: i2c15 GENI proto=%u (expected %u)\n", proto, USBC_GENI_PROTO_I2C);
        return false;
    }

    // FIFO mode, 4x8-bit packing (geni_se_config_packing(se, 8, 4, true)), 400 kHz at 19.2 MHz TCXO:
    wr32(se, USBC_GENI_BYTE_GRAN, 0u);
    wr32(se, USBC_GENI_DMA_MODE_EN, 0u);
    wr32(se, USBC_GENI_CLK_SEL, 0u);
    wr32(se, USBC_GENI_TX_PACKING_CFG0, USBC_GENI_PACKING_CFG0);
    wr32(se, USBC_GENI_TX_PACKING_CFG1, USBC_GENI_PACKING_CFG1);
    wr32(se, USBC_GENI_RX_PACKING_CFG0, USBC_GENI_PACKING_CFG0);
    wr32(se, USBC_GENI_RX_PACKING_CFG1, USBC_GENI_PACKING_CFG1);
    wr32(se, USBC_GENI_SER_M_CLK_CFG, usbc_geni_ser_clk_cfg(USBC_GENI_I2C_400K_DIV));
    wr32(se, USBC_I2C_SCL_COUNTERS, usbc_geni_scl_counters(
        USBC_GENI_I2C_400K_THIGH, USBC_GENI_I2C_400K_TLOW, USBC_GENI_I2C_400K_TCYCLE));
    gUsbC.i2cReady = true;
    return true;
}

void readTypecPort(struct usbc_port_state &out) {
    uint8_t misc = 0, src = 0, snk = 0, usbin = 0, otg = 0;
    if (gUsbC.spmi.ready) {
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_TYPEC, USBC_TC_MISC_STATUS, &misc);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_TYPEC, USBC_TC_SRC_STATUS, &src);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_TYPEC, USBC_TC_SNK_STATUS, &snk);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_USBIN, USBC_USBIN_RT_STS, &usbin);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_DCDC, USBC_DCDC_CMD_OTG, &otg);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_PDPHY, USBC_PD_EN_CONTROL, &gUsbC.pdEnReg);
    }
    out = usbc_decode_port_state(misc, src, snk, usbin, otg);
}

enum usbc_mux_mode resolveMuxMode() {
    if (gUsbC.audioOverride || gUsbC.port.data_role == USBC_DATA_AUDIO_ACC) return USBC_MUX_AUDIO_ACC;
    if (gUsbC.dpOverride) return USBC_MUX_DP_ALT;
    return gUsbC.port.attached ? USBC_MUX_USB : USBC_MUX_SAFE;
}

int syncFsa4480Locked() {
    if (!gUsbC.fsaReady) return -1;
    static int lastWcdMode = -1;
    enum usbc_mux_mode target = resolveMuxMode();
    struct usbc_io io = { &gUsbC, cbI2cRead8, cbI2cWrite8, cbSpmiRead8, cbSpmiWrite8, cbDelayUs };
    int rc = fsa4480_apply_mode(&io, &gUsbC.fsaCurEnable, target, gUsbC.port.orientation);
    if (rc == 0) {
        gUsbC.muxMode = target;
        int wcdMode = (target == USBC_MUX_AUDIO_ACC)
                          ? (gUsbC.port.orientation == USBC_ORIENT_REVERSE ? 2 : 1)
                          : 0;
        if (pipa_wcd9380_notify_usb_audio && wcdMode != lastWcdMode) {
            lastWcdMode = wcdMode;
            (void)pipa_wcd9380_notify_usb_audio(wcdMode);
        }
    }
    return rc;
}

void updateRow() {
    native_usbc_stats[0] = native_usbc_stage_done;
    native_usbc_stats[1] = gUsbC.fsaId.raw;
    native_usbc_stats[2] = gUsbC.port.misc_sts | (static_cast<uint32_t>(gUsbC.port.src_sts) << 8) |
                           (static_cast<uint32_t>(gUsbC.port.snk_sts) << 16);
    native_usbc_stats[3] = static_cast<uint32_t>(gUsbC.port.orientation);
    native_usbc_stats[4] = static_cast<uint32_t>(gUsbC.port.data_role);
    native_usbc_stats[5] = static_cast<uint32_t>(gUsbC.muxMode);
    native_usbc_stats[6] = gUsbC.fsaCurEnable;
    native_usbc_stats[7] = gUsbC.pdEnReg;

    snprintf(native_usbc_row, sizeof(native_usbc_row),
             "stg%u/%u err%d fsa=%02x en=%02x cc=%02x ori=%u role=%u mux=%u snk=%umA pd=%u",
             native_usbc_stage_done, gUsbC.stageReq, native_usbc_error,
             gUsbC.fsaId.raw, gUsbC.fsaCurEnable, gUsbC.port.misc_sts,
             static_cast<unsigned>(gUsbC.port.orientation), static_cast<unsigned>(gUsbC.port.data_role),
             static_cast<unsigned>(gUsbC.muxMode), gUsbC.port.advertised_sink_ma, gUsbC.pdEnReg & 1u);
}

void attachService() {
    static int classLoaded = 0;
    if (!classLoaded) {
        void *h = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (!h) return;
        pipa_usbc_static_init();
        if (OSMetaClass::postModLoad(h)) return;
        classLoaded = 1;
    }
    PipaUsbCService *svc = OSTypeAlloc(PipaUsbCService);
    IOService *platform = IOService::getPlatform();
    if (!svc || !platform) { OSSafeReleaseNULL(svc); return; }
    if (!svc->init() || !svc->attach(platform) || !svc->start(platform)) { svc->release(); return; }
    svc->setName("PipaUsbC");
    svc->registerService();
    gUsbC.svc = svc;
}

void usbcThread(void *, wait_result_t) {
    if (!mapRegion(USBC_GCC_BASE + 0x52000ULL, 0x1000ULL, gUsbC.gccVote) ||
        !mapRegion(USBC_GCC_BASE + 0x1e000ULL, 0x1000ULL, gUsbC.gccWrap2) ||
        !mapRegion(USBC_GCC_BASE + 0x23000ULL, 0x1000ULL, gUsbC.gccCore) ||
        !mapRegion(USBC_TLMM_BASE + usbc_tlmm_ctl(USBC_GPIO_I2C15_SDA), 0x2000ULL, gUsbC.tlmmPins) ||
        !mapRegion(USBC_I2C15_BASE, USBC_I2C15_SIZE, gUsbC.i2c15)) {
        native_usbc_error = -10;
        updateRow();
        IOLog("PipaUsbC: mmio map failed: %s\n", native_usbc_row);
        return;
    }

    (void)gUsbC.spmi.init();

    // Stage 1: Read-only snapshot
    readTypecPort(gUsbC.port);
    native_usbc_stage_done = 1u;
    updateRow();
    if (gUsbC.stageReq < 2u) {
        IOLog("PipaUsbC: stage 1 snapshot: %s\n", native_usbc_row);
        return;
    }

    // Stage 2: I2C15 bring-up & FSA4480 identification
    if (!enableI2c15Hardware()) {
        native_usbc_error = -20;
        updateRow();
        IOLog("PipaUsbC: i2c15 init failed: %s\n", native_usbc_row);
        return;
    }
    uint8_t rawId = 0;
    int idRc = -1;
    // pipa-mainline/linux commit b402ceb7: FSA4480 can NACK initial DEVICE_ID reads; retry up to 5 times.
    for (unsigned attempt = 0; attempt < 5u; ++attempt) {
        idRc = geniI2cReadReg(gUsbC.i2c15.va, FSA4480_I2C_ADDR, FSA4480_REG_DEVICE_ID, &rawId);
        if (idRc == 0) break;
        IOSleep(2u);
    }
    if (idRc) {
        native_usbc_error = -21;
        updateRow();
        IOLog("PipaUsbC: FSA4480 @ 0x%02x did not answer on i2c15 after 5 retries\n", FSA4480_I2C_ADDR);
        return;
    }
    gUsbC.fsaId = fsa4480_decode_id(rawId);
    native_usbc_stage_done = 2u;
    updateRow();
    if (gUsbC.stageReq < 3u) {
        IOLog("PipaUsbC: stage 2 probe: %s\n", native_usbc_row);
        return;
    }

    // Stage 3: FSA4480 default safe config + CC orientation/mode sync
    struct usbc_io io = { &gUsbC, cbI2cRead8, cbI2cWrite8, cbSpmiRead8, cbSpmiWrite8, cbDelayUs };
    if (fsa4480_init_defaults(&io, &gUsbC.fsaCurEnable)) {
        native_usbc_error = -30;
        updateRow();
        IOLog("PipaUsbC: fsa4480 init failed: %s\n", native_usbc_row);
        return;
    }
    gUsbC.fsaReady = true;
    IOLockLock(gUsbC.lock);
    int rc = syncFsa4480Locked();
    IOLockUnlock(gUsbC.lock);
    if (rc) {
        native_usbc_error = -31;
        updateRow();
        IOLog("PipaUsbC: fsa4480 sync failed: %s\n", native_usbc_row);
        return;
    }
    native_usbc_stage_done = 3u;
    updateRow();
    if (gUsbC.stageReq < 4u) {
        IOLog("PipaUsbC: stage 3 mux ready: %s\n", native_usbc_row);
        return;
    }

    // Stage 4: Enable PM8150B PD PHY + live role/orientation polling
    if (gUsbC.spmi.ready) {
        (void)usbc_pdphy_enable(&io, gUsbC.port.data_role);
        (void)gUsbC.spmi.read8(USBC_SPMI_PPID_PDPHY, USBC_PD_EN_CONTROL, &gUsbC.pdEnReg);
    }
    attachService();
    native_usbc_stage_done = 4u;
    updateRow();
    IOLog("PipaUsbC: stage 4 active: %s\n", native_usbc_row);

    int lastVbus = -1;
    uint8_t lastMisc = 0xFFu;
    int latchedAttached = gUsbC.port.attached ? 1 : 0;
    unsigned detachStreak = 0u;
    static constexpr unsigned kDetachGlitchPolls = 6u; // 3.0 s absorbs ~2 s PM8150B CC transient glitches
    for (;;) {
        IOLockLock(gUsbC.lock);
        readTypecPort(gUsbC.port);
        if (usbc_absorb_detach_glitch(latchedAttached, &gUsbC.port, &detachStreak, kDetachGlitchPolls)) {
            if (detachStreak == 1u) {
                IOLog("PipaUsbC: transient cc=%02x detach glitch ignored (streak %u/%u)\n",
                      gUsbC.port.misc_sts, detachStreak, kDetachGlitchPolls);
            }
            IOLockUnlock(gUsbC.lock);
            IOSleep(500u);
            continue;
        }
        latchedAttached = gUsbC.port.attached ? 1 : 0;
        if (gUsbC.port.misc_sts != lastMisc) {
            lastMisc = gUsbC.port.misc_sts;
            (void)syncFsa4480Locked();
            if (gUsbC.spmi.ready) (void)usbc_pdphy_enable(&io, gUsbC.port.data_role);
        }
        int curVbus = gUsbC.port.vbus_present;
        updateRow();
        if (gUsbC.svc) gUsbC.svc->publish(gUsbC.port, gUsbC.fsaId, gUsbC.muxMode, gUsbC.fsaCurEnable, gUsbC.pdEnReg);
        IOLockUnlock(gUsbC.lock);

        if (curVbus != lastVbus) {
            lastVbus = curVbus;
            if (pipa_usb_host_notify_vbus) pipa_usb_host_notify_vbus(curVbus);
            if (pipa_fastcharge_notify_vbus) pipa_fastcharge_notify_vbus(curVbus, gUsbC.port.advertised_sink_ma);
        }
        IOSleep(500u);
    }
}

}  // namespace

extern "C" int pipa_usbc_set_audio_accessory(int enable) {
    if (!gUsbC.lock || !gUsbC.fsaReady) return -1;
    IOLockLock(gUsbC.lock);
    gUsbC.audioOverride = (enable != 0);
    int rc = syncFsa4480Locked();
    updateRow();
    IOLockUnlock(gUsbC.lock);
    return rc;
}

extern "C" int pipa_usbc_set_dp_altmode(int enable) {
    if (!gUsbC.lock || !gUsbC.fsaReady) return -1;
    IOLockLock(gUsbC.lock);
    gUsbC.dpOverride = (enable != 0);
    // 0197-typec-complete-mux-before-reporting-HPD.patch: apply FSA4480 mux before publishing/HPD.
    int rc = syncFsa4480Locked();
    updateRow();
    if (rc == 0 && gUsbC.svc) {
        gUsbC.svc->publish(gUsbC.port, gUsbC.fsaId, gUsbC.muxMode, gUsbC.fsaCurEnable, gUsbC.pdEnReg);
    }
    IOLockUnlock(gUsbC.lock);
    return rc;
}

extern "C" int pipa_usbc_get_orientation(void) {
    return static_cast<int>(gUsbC.port.orientation);
}

extern "C" int pipa_usbc_get_role(void) {
    return static_cast<int>(gUsbC.port.data_role);
}

extern "C" int pipa_usbc_recheck_port(void) {
    if (!gUsbC.lock || !gUsbC.spmi.ready) return -1;
    IOLockLock(gUsbC.lock);
    readTypecPort(gUsbC.port);
    struct usbc_io io = { &gUsbC, cbI2cRead8, cbI2cWrite8, cbSpmiRead8, cbSpmiWrite8, cbDelayUs };
    if (gUsbC.port.attached) {
        // 0182: program CC mode explicitly for active role changes.
        (void)usbc_set_cc_mode(&io, gUsbC.port.data_role);
        // 0204: drive PM8150B VBUS boost when sourcing power (host role).
        const int wantSrc = (gUsbC.port.data_role == USBC_DATA_HOST) ? 1 : 0;
        if (wantSrc && !gUsbC.port.vbus_present) {
            (void)usbc_vbus_source_enable(&io, 1);
        } else if (!wantSrc && !usbc_should_defer_vsafe0v(1, 1)) {
            (void)usbc_vbus_source_enable(&io, 0);
        }
    }
    int rc = gUsbC.fsaReady ? syncFsa4480Locked() : 0;
    (void)usbc_pdphy_enable(&io, gUsbC.port.data_role);
    int curVbus = gUsbC.port.vbus_present;
    int sinkMa = gUsbC.port.advertised_sink_ma;
    updateRow();
    if (gUsbC.svc) gUsbC.svc->publish(gUsbC.port, gUsbC.fsaId, gUsbC.muxMode, gUsbC.fsaCurEnable, gUsbC.pdEnReg);
    IOLockUnlock(gUsbC.lock);
    if (pipa_usb_host_notify_vbus) pipa_usb_host_notify_vbus(curVbus);
    if (pipa_fastcharge_notify_vbus) pipa_fastcharge_notify_vbus(curVbus, sinkMa);
    return rc;
}

extern "C" __attribute__((minsize)) void pipa_usbc_probe(void) {
    static int started = 0;
    if (started) return;

    uint32_t explicitStage = 0u;
    int hasExplicit = (PE_parse_boot_argn("pipa-usbc", &explicitStage, sizeof(explicitStage)) != 0);
    uint32_t stage = usbc_default_stage(hasExplicit, explicitStage);
    if (stage == 0u) {
        IOLog("PipaUsbC: disabled (pipa-usbc=0)\n");
        return;
    }
    started = 1;

    gUsbC.stageReq = stage;
    gUsbC.lock = IOLockAlloc();
    IOLog("PipaUsbC: starting stage=%u (%s)\n", stage, hasExplicit ? "explicit" : "default");

    thread_t th = nullptr;
    if (kernel_thread_start(usbcThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    } else {
        native_usbc_error = -1;
        IOLog("PipaUsbC: thread start failed err=-1\n");
    }
}
