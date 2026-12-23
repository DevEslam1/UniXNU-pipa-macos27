// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged 33W Fast Charging driver (TI BQ25970 / Southchip SC8551 / NuVolta NU2105 2:1 charge pump on
// QUPv3 wrapper 2 SE2 i2c16 @ 0x66) for Xiaomi Pad 6 (pipa, SM8250) under UniXNU (macOS 27 / iPadOS).
// Boot arguments:
//   pipa-fastcharge=<0..4>  0 = disabled (default);
//                           1 = read-only snapshot of GCC wrap2/s2 clocks and TLMM 48/49/68 pins;
//                           2 = bring up GENI i2c16 (0x00888000, 400 kHz), probe 0x66, read REG_13 ID + faults;
//                           3 = program pipa.dts protection thresholds + 30 s watchdog + continuous ADC (CHG_EN=0);
//                           4 = active safety-gated 2:1 charge-pump monitor (enables CHG_EN=1 ONLY when a valid
//                               PPS voltage window >= 2*VBAT+200mV and <= 11.5V is present with zero faults and
//                               die temp < 95 C; disables CHG_EN immediately on any fault or thermal limit).
//
// Hardware constants, threshold encoders, integer ADC decoders, and safety gate live in FastChargeBoard.h
// (host-tested by FastChargeTests.c).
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

#include "PipaFastCharge.h"
extern "C" {
#include "FastChargeBoard.h"
#include "ExtraDriversPolicy.h"
int32_t pipa_thermal_max_temp_mc(void) __attribute__((weak_import));
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_fastcharge_static_init(void) __asm__("__GLOBAL__sub_I_PipaFastCharge.cpp");

char native_fastcharge_row[160];
volatile int32_t native_fastcharge_stats[16];
volatile int native_fastcharge_error;
volatile uint32_t native_fastcharge_stage_done;
}

class PipaFastChargeService : public IOService {
    OSDeclareDefaultStructors(PipaFastChargeService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    void publish(enum fc_chip_vendor vendor, uint8_t reg13, const struct fc_telemetry &t, int pumpOn);
private:
    void setS32(const char *key, int64_t val);
};

OSDefineMetaClassAndStructors(PipaFastChargeService, IOService)

void PipaFastChargeService::setS32(const char *key, int64_t val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(val), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaFastChargeService::publish(enum fc_chip_vendor vendor, uint8_t reg13,
                                    const struct fc_telemetry &t, int pumpOn) {
    setS32("ChipVendor", static_cast<int64_t>(vendor));
    setS32("DeviceIdReg", reg13);
    setS32("PumpEnabled", pumpOn);
    setS32("ConverterSwitching", t.switching);
    setS32("FaultActive", t.fault_active);
    setS32("VbusMilliVolt", t.vbus_mv);
    setS32("IbusMilliAmp", t.ibus_ma);
    setS32("VbatMilliVolt", t.vbat_mv);
    setS32("IbatMilliAmp", t.ibat_ma);
    setS32("VoutMilliVolt", t.vout_mv);
    setS32("DieTempDeciC", t.tdie_deci_c);
    setS32("EffectiveIclMa", native_fastcharge_stats[15]);
    setS32("PdState", native_fastcharge_stats[10]);
    setS32("PdTargetMilliVolt", native_fastcharge_stats[11]);
    setS32("PdTargetMilliAmp", native_fastcharge_stats[12]);
    setS32("PdPowerMilliWatt", native_fastcharge_stats[13]);
}

namespace {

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

struct FastChargeCtx {
    Region gccVote, gccWrap2, gccCore, tlmmI2c, tlmmInt, i2c16;
    Region spmiCore, spmiCnfg, spmiChgrChnl, spmiUsbinChnl;
    int apidChgr = -1;
    int apidUsbin = -1;
    bool spmiReady = false;
    unsigned stageReq = 0;
    bool i2cReady = false;
    uint8_t devIdRaw = 0;
    enum fc_chip_vendor vendor = FC_VENDOR_UNKNOWN;
    struct fc_telemetry tel = {};
    struct fc_telemetry_cache telCache = {};
    struct fc_pd_caps pdCaps = {};
    struct fc_pd_contract pdContract = {};
    int pumpEnabled = 0;
    int vbusPresent = 0;
    uint32_t advertisedMa = 0u;
    uint32_t effectiveIclMa = 0u;
    uint32_t lastWrittenIclMa = 0xFFFFFFFFu;
    int inputSuspendMode = FC_SUSPEND_NONE;
    PipaFastChargeService *svc = nullptr;
};

FastChargeCtx gFc;

uint32_t geniSerClkCfg(unsigned div) { return 1u | (((uint32_t)div & 0xfffu) << 4); }
uint32_t geniSclCounters(unsigned hi, unsigned lo, unsigned cyc) {
    return (((uint32_t)hi & 0x3ffu) << 20) | (((uint32_t)lo & 0x3ffu) << 10) | ((uint32_t)cyc & 0x3ffu);
}
uint32_t geniI2cCmd(unsigned op, uint8_t addr7, uint32_t flags) {
    uint32_t params = (flags & 0x07ffffffu) | ((static_cast<uint32_t>(addr7) & 0x7fu) << 9);
    return ((static_cast<uint32_t>(op) & 0x1fu) << 27) | (params & 0x07ffffffu);
}

int geniWaitDone(uintptr_t se) {
    for (unsigned i = 0; i < 5000u; ++i) {
        uint32_t st = rd32(se, FC_GENI_M_IRQ_STATUS);
        if (st & FC_GENI_M_I2C_ERR_MASK) {
            wr32(se, FC_GENI_M_IRQ_CLEAR, st);
            return -2;
        }
        if (st & FC_GENI_M_CMD_DONE) {
            wr32(se, FC_GENI_M_IRQ_CLEAR, st);
            return 0;
        }
        IODelay(2);
    }
    wr32(se, FC_GENI_M_CMD_CTRL, 1u << 1);
    return -1;
}

int geniWrite8(uintptr_t se, uint8_t addr, uint8_t reg, uint8_t val) {
    wr32(se, FC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, FC_I2C_TX_TRANS_LEN, 2u);
    wr32(se, FC_GENI_M_CMD0, geniI2cCmd(FC_GENI_I2C_CMD_WRITE, addr, 0u));
    wr32(se, FC_GENI_TX_FIFO0, static_cast<uint32_t>(reg) | (static_cast<uint32_t>(val) << 8));
    return geniWaitDone(se);
}

int geniRead8(uintptr_t se, uint8_t addr, uint8_t reg, uint8_t *out) {
    wr32(se, FC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, FC_I2C_TX_TRANS_LEN, 1u);
    wr32(se, FC_GENI_M_CMD0, geniI2cCmd(FC_GENI_I2C_CMD_WRITE, addr, FC_GENI_I2C_STOP_STRETCH));
    wr32(se, FC_GENI_TX_FIFO0, static_cast<uint32_t>(reg));
    int rc = geniWaitDone(se);
    if (rc) return rc;

    wr32(se, FC_GENI_M_IRQ_CLEAR, 0xFFFFFFFFu);
    wr32(se, FC_I2C_RX_TRANS_LEN, 1u);
    wr32(se, FC_GENI_M_CMD0, geniI2cCmd(FC_GENI_I2C_CMD_READ, addr, 0u));
    rc = geniWaitDone(se);
    if (rc) return rc;
    *out = static_cast<uint8_t>(rd32(se, FC_GENI_RX_FIFO0) & 0xFFu);
    return 0;
}

int cbRead8(void *c, uint8_t addr, uint8_t reg, uint8_t *out) {
    FastChargeCtx *ctx = static_cast<FastChargeCtx *>(c);
    return ctx->i2cReady ? geniRead8(ctx->i2c16.va, addr, reg, out) : -1;
}

int cbWrite8(void *c, uint8_t addr, uint8_t reg, uint8_t val) {
    FastChargeCtx *ctx = static_cast<FastChargeCtx *>(c);
    return ctx->i2cReady ? geniWrite8(ctx->i2c16.va, addr, reg, val) : -1;
}

__attribute__((minsize))
int spmiFindApid(uint16_t ppid, int *outOwned) {
    if (!gFc.spmiCore.va || !gFc.spmiCnfg.va) return -1;
    int found = -1;
    int owned = 0;
    for (uint32_t apid = 0u; apid < FC_SPMI_MAX_APIDS; ++apid) {
        uint32_t entry = rd32(gFc.spmiCore.va, FC_SPMI_APID_MAP_OFF + apid * 4u);
        if (((entry >> 8) & 0xFFFu) != ppid) continue;
        uint32_t own = rd32(gFc.spmiCnfg.va, FC_SPMI_CNFG_OWNER_OFF + apid * 4u);
        int isEe0 = fc_spmi_apid_is_ee0(own);
        if (found < 0 || isEe0) {
            found = static_cast<int>(apid);
            owned = isEe0;
            if (isEe0) break;
        }
    }
    if (outOwned) *outOwned = owned;
    return found;
}

__attribute__((minsize))
int spmiWriteByte(uintptr_t chnlVa, uint8_t reg, uint8_t val) {
    if (!chnlVa) return -1;
    wr32(chnlVa, FC_SPMI_WDATA0_OFF, static_cast<uint32_t>(val));
    wr32(chnlVa, FC_SPMI_CMD_OFF, fc_spmi_write_cmd(reg));
    for (unsigned i = 0u; i < 2000u; ++i) {
        uint32_t st = rd32(chnlVa, FC_SPMI_STATUS_OFF);
        if (st & FC_SPMI_STATUS_DONE) {
            return (st & FC_SPMI_STATUS_ERR_MASK) ? -2 : 0;
        }
    }
    return -3;
}

__attribute__((minsize))
bool initSpmiSmb5() {
    if (gFc.spmiReady) return true;
    if (!mapRegion(FC_SPMI_CORE_BASE, FC_SPMI_CORE_SIZE, gFc.spmiCore) ||
        !mapRegion(FC_SPMI_CNFG_BASE, FC_SPMI_CNFG_SIZE, gFc.spmiCnfg)) {
        return false;
    }
    int chgrOwned = 0, usbinOwned = 0;
    gFc.apidChgr = spmiFindApid(FC_SMB_PPID_CHGR, &chgrOwned);
    gFc.apidUsbin = spmiFindApid(FC_SMB_PPID_USBIN, &usbinOwned);
    if (gFc.apidChgr < 0 || gFc.apidUsbin < 0) return false;
    if (!chgrOwned || !usbinOwned) {
        IOLog("PipaFastCharge: SMB5 APID ownership chgr=%d(%d) usbin=%d(%d)\n",
              gFc.apidChgr, chgrOwned, gFc.apidUsbin, usbinOwned);
        return false;
    }
    uint64_t chgrPhys = FC_SPMI_CHNLS_BASE + static_cast<uint64_t>(gFc.apidChgr) * FC_SPMI_CHNL_STRIDE;
    uint64_t usbinPhys = FC_SPMI_CHNLS_BASE + static_cast<uint64_t>(gFc.apidUsbin) * FC_SPMI_CHNL_STRIDE;
    if (!mapRegion(chgrPhys, 0x1000ULL, gFc.spmiChgrChnl) ||
        !mapRegion(usbinPhys, 0x1000ULL, gFc.spmiUsbinChnl)) {
        return false;
    }
    gFc.spmiReady = true;
    return true;
}

__attribute__((minsize))
int smb5WriteIclMa(uint32_t iclMa) {
    if (!gFc.spmiReady) return -19;
    uint8_t code = fc_smb_encode_icl_ma(iclMa);
    int rc = spmiWriteByte(gFc.spmiUsbinChnl.va, FC_SMB_USBIN_ICL_CFG, code);
    if (rc == 0) gFc.lastWrittenIclMa = iclMa;
    return rc;
}

bool enableI2c16Hardware() {
    uint32_t vote = rd32(gFc.gccVote.va, 0x010u);  // GCC + 0x52010
    wr32(gFc.gccVote.va, 0x010u, vote | FC_VOTE_I2C16_ALL);
    for (unsigned i = 0; i < 200u; ++i) {
        if (!(rd32(gFc.gccWrap2.va, FC_HALT_WRAP2_M_AHB - 0x1e000u) & FC_CBCR_CLK_OFF) &&
            !(rd32(gFc.gccWrap2.va, FC_HALT_WRAP2_S2 - 0x1e000u) & FC_CBCR_CLK_OFF) &&
            !(rd32(gFc.gccCore.va, FC_HALT_WRAP2_CORE - 0x23000u) & FC_CBCR_CLK_OFF)) {
            break;
        }
        IODelay(5);
    }

    // GPIO 48 (SDA) & GPIO 49 (SCL) on SOUTH tile: func 1 (qup16), 2 mA, bias-disable.
    uint32_t i2cPin = fc_pin_cfg(FC_FUNC_QUP16, FC_DRIVE_2MA, FC_PULL_NONE, 0u);
    wr32(gFc.tlmmI2c.va, 0x0000u, i2cPin);
    wr32(gFc.tlmmI2c.va, 0x1000u, i2cPin);
    // GPIO 68 (BQ2597x INT) on NORTH tile: func 0 (GPIO), 2 mA, pull-up, input.
    wr32(gFc.tlmmInt.va, 0x0000u, fc_pin_cfg(FC_FUNC_GPIO, FC_DRIVE_2MA, FC_PULL_UP, 0u));

    uintptr_t se = gFc.i2c16.va;
    uint32_t proto = (rd32(se, FC_GENI_FW_REVISION_RO) >> 8) & 0xFFu;
    if (proto != FC_GENI_PROTO_I2C) {
        IOLog("PipaFastCharge: i2c16 GENI proto=%u (expected %u)\n", proto, FC_GENI_PROTO_I2C);
        return false;
    }

    wr32(se, FC_GENI_BYTE_GRAN, 0u);
    wr32(se, FC_GENI_DMA_MODE_EN, 0u);
    wr32(se, FC_GENI_CLK_SEL, 0u);
    wr32(se, FC_GENI_TX_PACKING_CFG0, FC_GENI_PACKING_CFG0);
    wr32(se, FC_GENI_TX_PACKING_CFG1, FC_GENI_PACKING_CFG1);
    wr32(se, FC_GENI_RX_PACKING_CFG0, FC_GENI_PACKING_CFG0);
    wr32(se, FC_GENI_RX_PACKING_CFG1, FC_GENI_PACKING_CFG1);
    wr32(se, FC_GENI_SER_M_CLK_CFG, geniSerClkCfg(FC_GENI_I2C_400K_DIV));
    wr32(se, FC_I2C_SCL_COUNTERS, geniSclCounters(
        FC_GENI_I2C_400K_THIGH, FC_GENI_I2C_400K_TLOW, FC_GENI_I2C_400K_TCYCLE));
    gFc.i2cReady = true;
    return true;
}

void updateRow() {
    native_fastcharge_stats[0] = static_cast<int32_t>(native_fastcharge_stage_done);
    native_fastcharge_stats[1] = static_cast<int32_t>(gFc.vendor);
    native_fastcharge_stats[2] = gFc.devIdRaw;
    native_fastcharge_stats[3] = gFc.pumpEnabled;
    native_fastcharge_stats[4] = gFc.tel.vbus_mv;
    native_fastcharge_stats[5] = gFc.tel.ibus_ma;
    native_fastcharge_stats[6] = gFc.tel.vbat_mv;
    native_fastcharge_stats[7] = gFc.tel.ibat_ma;
    native_fastcharge_stats[8] = gFc.tel.tdie_deci_c;
    native_fastcharge_stats[9] = gFc.tel.conv_state | (gFc.tel.flt_stat << 8);

    snprintf(native_fastcharge_row, sizeof(native_fastcharge_row),
             "stg%u/%u err%d vnd=%u(0x%02x) en=%d sw=%d flt=%02x/%02x vbus=%dmV ibus=%dmA vbat=%dmV ibat=%dmA t=%d.%dC",
             native_fastcharge_stage_done, gFc.stageReq, native_fastcharge_error,
             static_cast<unsigned>(gFc.vendor), gFc.devIdRaw, gFc.pumpEnabled, gFc.tel.switching,
             gFc.tel.conv_state, gFc.tel.flt_stat, gFc.tel.vbus_mv, gFc.tel.ibus_ma,
             gFc.tel.vbat_mv, gFc.tel.ibat_ma, gFc.tel.tdie_deci_c / 10,
             (gFc.tel.tdie_deci_c >= 0 ? gFc.tel.tdie_deci_c : -gFc.tel.tdie_deci_c) % 10);
}

__attribute__((minsize)) void attachService() {
    static int loaded = 0;
    if (!loaded) {
        void *h = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (!h) return;
        pipa_fastcharge_static_init();
        if (OSMetaClass::postModLoad(h)) return;
        loaded = 1;
    }
    PipaFastChargeService *svc = OSTypeAlloc(PipaFastChargeService);
    IOService *platform = IOService::getPlatform();
    if (!svc || !platform) { OSSafeReleaseNULL(svc); return; }
    if (!svc->init() || !svc->attach(platform) || !svc->start(platform)) { svc->release(); return; }
    svc->setName("PipaFastCharge");
    svc->registerService();
    gFc.svc = svc;
}

void fastchargeThread(void *, wait_result_t) {
    if (!mapRegion(FC_GCC_BASE + 0x52000ULL, 0x1000ULL, gFc.gccVote) ||
        !mapRegion(FC_GCC_BASE + 0x1e000ULL, 0x1000ULL, gFc.gccWrap2) ||
        !mapRegion(FC_GCC_BASE + 0x23000ULL, 0x1000ULL, gFc.gccCore) ||
        !mapRegion(FC_TLMM_BASE + fc_tlmm_ctl(FC_GPIO_I2C16_SDA), 0x2000ULL, gFc.tlmmI2c) ||
        !mapRegion(FC_TLMM_BASE + fc_tlmm_ctl(FC_GPIO_INT), 0x1000ULL, gFc.tlmmInt) ||
        !mapRegion(FC_I2C16_BASE, FC_I2C16_SIZE, gFc.i2c16)) {
        native_fastcharge_error = -10;
        updateRow();
        return;
    }

    // Stage 1: Read-only snapshot
    native_fastcharge_stage_done = 1u;
    updateRow();
    if (gFc.stageReq < 2u) {
        IOLog("PipaFastCharge: stage 1 snapshot (gcc_vote=0x%08x)\n", rd32(gFc.gccVote.va, 0x010u));
        return;
    }

    // Stage 2: Bring up i2c16 & identify BQ25970 / SC8551 / NU2105 @ 0x66
    if (!enableI2c16Hardware()) {
        native_fastcharge_error = -20;
        updateRow();
        return;
    }
    if (geniRead8(gFc.i2c16.va, BQ_I2C_ADDR, BQ_REG_PART_INFO, &gFc.devIdRaw)) {
        native_fastcharge_error = -21;
        updateRow();
        IOLog("PipaFastCharge: charge pump @ 0x%02x did not answer on i2c16\n", BQ_I2C_ADDR);
        return;
    }
    gFc.vendor = fc_identify_vendor(gFc.devIdRaw);
    struct fc_io io = { &gFc, cbRead8, cbWrite8 };
    (void)fc_read_telemetry(&io, gFc.vendor, &gFc.tel);
    native_fastcharge_stage_done = 2u;
    updateRow();
    if (gFc.stageReq < 3u) {
        IOLog("PipaFastCharge: stage 2 probe: %s\n", native_fastcharge_row);
        return;
    }

    // Stage 3: Program pipa.dts safety thresholds, 30 s hardware watchdog, and continuous ADC (CHG_EN=0)
    int rc = fc_program_pipa_config(&io, gFc.vendor);
    if (rc) {
        native_fastcharge_error = -30 + rc;
        updateRow();
        return;
    }
    (void)initSpmiSmb5();
    attachService();
    native_fastcharge_stage_done = 3u;
    if (gFc.stageReq >= 4u) native_fastcharge_stage_done = 4u;

    int thermalBypass = 0;
    // Poll telemetry & enforce strict safety + PD/PPS thermal-derated envelope every 2 s (well under 30 s wdog):
    for (;;) {
        if (fc_read_telemetry(&io, gFc.vendor, &gFc.tel) == 0) {
            int socMc = (&pipa_thermal_max_temp_mc) ? pipa_thermal_max_temp_mc() : 0;
            thermalBypass = fc_thermal_charge_bypass(socMc, gFc.tel.tdie_deci_c, thermalBypass);
            native_fastcharge_stats[14] = thermalBypass;
            const int vbusOk = gFc.tel.adapter_present || gFc.vbusPresent;

            // Evaluate USB-PD / PPS contract & thermal-derated power envelope when adapter caps are present
            int pdAllowPump = 1;
            uint32_t iclMa = fc_effective_icl_ma(vbusOk, gFc.advertisedMa,
                                                 thermalBypass, gFc.inputSuspendMode);
            if (vbusOk && gFc.pdCaps.cap_mask != 0u) {
                (void)fc_pd_negotiate(&gFc.pdCaps, gFc.tel.vbat_mv, socMc, gFc.tel.tdie_deci_c,
                                      gFc.inputSuspendMode, gFc.tel.fault_active, &gFc.pdContract);
                native_fastcharge_stats[10] = static_cast<int32_t>(gFc.pdContract.state);
                native_fastcharge_stats[11] = static_cast<int32_t>(gFc.pdContract.target_mv);
                native_fastcharge_stats[12] = static_cast<int32_t>(gFc.pdContract.target_ma);
                native_fastcharge_stats[13] = static_cast<int32_t>(gFc.pdContract.neg_power_mw);
                if (gFc.pdContract.icl_ma > 0u) iclMa = gFc.pdContract.icl_ma;
                else if (gFc.pdContract.state == FC_PD_STATE_FAULT) iclMa = 0u;
                pdAllowPump = gFc.pdContract.allow_pump ? 1 : 0;
            } else {
                native_fastcharge_stats[10] = static_cast<int32_t>(FC_PD_STATE_DISCONNECTED);
                native_fastcharge_stats[11] = 0;
                native_fastcharge_stats[12] = 0;
                native_fastcharge_stats[13] = 0;
            }

            gFc.effectiveIclMa = iclMa;
            native_fastcharge_stats[15] = static_cast<int32_t>(gFc.effectiveIclMa);
            if (gFc.spmiReady && gFc.effectiveIclMa != gFc.lastWrittenIclMa) {
                (void)smb5WriteIclMa(gFc.effectiveIclMa);
            }

            int allow = (gFc.stageReq >= 4u && !thermalBypass && pdAllowPump &&
                         fc_advertised_allows_pump(gFc.advertisedMa, gFc.inputSuspendMode))
                            ? fc_safety_allow_pump(gFc.vendor, &gFc.tel)
                            : 0;
            if (allow != gFc.pumpEnabled) {
                if (fc_set_pump_enable(&io, allow) == 0) {
                    gFc.pumpEnabled = allow;
                    IOLog("PipaFastCharge: CHG_EN -> %d (%s)\n", allow, native_fastcharge_row);
                }
            }
        } else if (gFc.pumpEnabled) {
            // I2C read error while pumping -> fail-safe disable immediately
            (void)fc_set_pump_enable(&io, 0);
            gFc.pumpEnabled = 0;
        }
        // Pet 30 s hardware watchdog unconditionally whenever stage >= 3 is active (including stage 3 CHG_EN=0)
        // so the charge-pump controller never resets or latches off.
        if (fc_watchdog_needs_pet(native_fastcharge_stage_done)) {
            (void)cbWrite8(&gFc, BQ_I2C_ADDR, BQ_REG_CTRL1, BQ_CTRL1_FSW_500KHZ | BQ_CTRL1_WD_30S);
        }
        updateRow();
        if (gFc.svc && fc_telemetry_is_dirty(&gFc.telCache, &gFc.tel, gFc.pumpEnabled)) {
            gFc.svc->publish(gFc.vendor, gFc.devIdRaw, gFc.tel, gFc.pumpEnabled);
        }
        IOSleep(2000u);
    }
}

}  // namespace

extern "C" int pipa_fastcharge_pump_active(void) {
    return gFc.pumpEnabled ? 1 : 0;
}

extern "C" int pipa_fastcharge_get_vbus_ibus(int *vbus_mv, int *ibus_ma) {
    if (!gFc.i2cReady || native_fastcharge_stage_done < 2u) return -1;
    if (gFc.tel.vbus_mv <= 0) return -2;
    if (vbus_mv) *vbus_mv = gFc.tel.vbus_mv;
    if (ibus_ma) *ibus_ma = gFc.tel.ibus_ma;
    return 0;
}

extern "C" int pipa_fastcharge_set_input_suspend(int mode) {
    uint8_t cmdIl = 0u, chgEn = 0u;
    int rc = fc_compute_input_suspend_regs(mode, &cmdIl, &chgEn);
    if (rc != 0) return rc;
    gFc.inputSuspendMode = mode;

    // Immediately disable 2:1 charge pump before touching SMB5 rails.
    if (mode != FC_SUSPEND_NONE && gFc.pumpEnabled && gFc.i2c16.va) {
        struct fc_io io = { &gFc, cbRead8, cbWrite8 };
        (void)fc_set_pump_enable(&io, 0);
        gFc.pumpEnabled = 0;
        IOLog("PipaFastCharge: input_suspend=%d -> CHG_EN=0\n", mode);
    }

    uint32_t newIcl = fc_effective_icl_ma(gFc.vbusPresent || gFc.tel.adapter_present,
                                          gFc.advertisedMa, native_fastcharge_stats[14], mode);
    gFc.effectiveIclMa = newIcl;
    native_fastcharge_stats[15] = static_cast<int32_t>(newIcl);

    // Execute real SPMI writes to SMB5: 0x213:0x40 (CMD_IL), 0x210:0x42 (CHGR_CHARGING_ENABLE_CMD),
    // and 0x213:0x70 (USBIN_CURRENT_LIMIT_CFG).
    if (!gFc.spmiReady) {
        (void)initSpmiSmb5();
    }
    if (gFc.spmiReady) {
        int r1 = spmiWriteByte(gFc.spmiUsbinChnl.va, FC_SMB_USBIN_CMD_IL, cmdIl);
        int r2 = spmiWriteByte(gFc.spmiChgrChnl.va, FC_SMB_CHG_ENABLE_CMD, chgEn);
        int r3 = smb5WriteIclMa(newIcl);
        if (r1 != 0 || r2 != 0 || r3 != 0) {
            IOLog("PipaFastCharge: SMB5 SPMI write failed mode=%d rc=%d/%d/%d\n", mode, r1, r2, r3);
            return (r1 != 0) ? r1 : ((r2 != 0) ? r2 : r3);
        }
    }
    return 0;
}

extern "C" void pipa_fastcharge_notify_pd_caps(const struct fc_pd_caps *caps) {
    if (!caps) {
        __builtin_memset(&gFc.pdCaps, 0, sizeof gFc.pdCaps);
        return;
    }
    gFc.pdCaps = *caps;
}

extern "C" void pipa_fastcharge_notify_vbus(int vbus_present, uint32_t advertised_ma) {
    gFc.vbusPresent = vbus_present ? 1 : 0;
    gFc.advertisedMa = vbus_present ? advertised_ma : 0u;
    gFc.effectiveIclMa = fc_effective_icl_ma(gFc.vbusPresent, gFc.advertisedMa,
                                             native_fastcharge_stats[14], gFc.inputSuspendMode);
    native_fastcharge_stats[15] = static_cast<int32_t>(gFc.effectiveIclMa);
    const int dropPump = (!vbus_present || !fc_advertised_allows_pump(gFc.advertisedMa, gFc.inputSuspendMode));
    if (dropPump && gFc.pumpEnabled && gFc.i2c16.va) {
        struct fc_io io = { &gFc, cbRead8, cbWrite8 };
        (void)fc_set_pump_enable(&io, 0);
        gFc.pumpEnabled = 0;
        IOLog("PipaFastCharge: USB-C VBUS=%d adv=%umA -> immediate fail-safe CHG_EN=0\n",
              vbus_present, advertised_ma);
    }
}

extern "C" void pipa_fastcharge_probe(void) {
    static int started = 0;
    if (started) return;

    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-fastcharge", &rawStage, sizeof(rawStage)) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof(extraArg));
    unsigned stage = pipa_extra_resolve_stage(PIPA_EXTRA_FASTCHARGE, hasExplicit, rawStage, extraArg);
    if (stage == 0u) return;
    started = 1;

    gFc.stageReq = stage;
    IOLog("PipaFastCharge: starting stage=%u\n", stage);

    thread_t th = nullptr;
    if (kernel_thread_start(fastchargeThread, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    } else {
        native_fastcharge_error = -1;
    }
}
