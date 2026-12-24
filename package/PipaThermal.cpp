// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250 TSENS v2 thermal sensor monitor and safe EPSS dynamic CPUFreq governor for Xiaomi Pad 6 (pipa).
// Boot arguments:
//   pipa-thermal=<0|1|2>      0 = disabled;
//                             1 = read-only TSENS0 (16 sensors) + TSENS1 (9 sensors) + EPSS/LMh monitor (default);
//                             2 = active thermal-capped EPSS frequency scaling across all 3 CPU domains
//                                 (Silver 0x18591000, Gold 0x18592000, Prime 0x18593000) so the tablet cannot
//                                 overheat stuck at top clocks after BootRamoops.c's `pipa-cpufreq=1`.
//   pipa-thermal-perf=<0|1>   0 = Balanced 65/75/85/95 C curve (default, strictly opt-in);
//                             1 = Turbo EPSS profile (full 3.19 GHz Prime / 2.42 GHz Gold < 75 C,
//                                 smooth multi-step ramp 75..92 C, hard safety clamp >= 95 C).
//   pipa-perf=<0|1>           0 = default; 1 = opt-in global perf preset (activates Turbo unless overridden).
//
// Hardware constants and pure policy live in ThermalBoard.h (host-tested by ThermalTests.c).
// Publishes an IOService (`PipaThermal`) in IORegistry with live temperatures, active tier, and EPSS MHz.
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOLib.h>
#include <IOKit/pwr_mgt/IOPMPrivate.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <string.h>

#include "PipaThermal.h"
extern "C" {
#include "ThermalBoard.h"
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
uint64_t ml_io_map(uint64_t phys_addr, uint64_t size);
void IOSleep(unsigned milliseconds);
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void pipa_thermal_static_init(void) __asm__("__GLOBAL__sub_I_PipaThermal.cpp");

extern volatile int32_t native_battery_temp_mc __attribute__((weak_import));
extern volatile uint32_t pipa_cpu_active_mask __attribute__((weak_import));
volatile uint32_t pipa_thermal_idle_dropped_mask = 0u;
void pipa_thermal_wake_cpu(uint32_t cpu_id);

char native_thermal_row[160];
volatile int32_t native_thermal_stats[16];
volatile int native_thermal_error;
}

namespace {
struct thm_overtemp_state gOvertemp;
struct thm_telemetry_cache gTelCache;
struct thm_l3_gov_state gL3Gov;
struct thm_util_gov_state gUtilGov;
volatile uint32_t gUtilResumeRow[THM_EPSS_DOMAINS] = {0u, 0u, 0u};
struct thm_epss_lut gL3Lut;
struct thm_aux_therms gAuxTherms;
volatile uint32_t *gEpssL3 = nullptr;
int gL3Valid = 0;
int gL3WriteEnabled = 1;
int gUtilDvfsEnabled = 1;
int gLmhFeedbackEnabled = 1;
volatile uint32_t *gSpmiCore = nullptr;
volatile uint32_t *gSpmiCnfg = nullptr;
uint64_t gSpmiObsBase = 0ULL;
uint64_t gSpmiChnlBase = 0ULL;
int gPm8150AdcApid = -1;
int gPm8150BAdcApid = -1;
int gPm8150AdcOwned = 0;
int gPm8150BAdcOwned = 0;
}

class PipaThermalService : public IOService {
    OSDeclareDefaultStructors(PipaThermalService)
public:
    bool start(IOService *provider) override { return IOService::start(provider); }
    void publishTelemetry(const struct thm_snapshot &snap, const struct thm_governor_state &gov, unsigned mode);
private:
    void setU32(const char *key, int64_t value);
};

OSDefineMetaClassAndStructors(PipaThermalService, IOService)

void PipaThermalService::setU32(const char *key, int64_t value) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned long long>(value), 32);
    if (!n) return;
    setProperty(key, n);
    n->release();
}

void PipaThermalService::publishTelemetry(const struct thm_snapshot &snap,
                                          const struct thm_governor_state &gov,
                                          unsigned mode) {
    setU32("ThermalMode", static_cast<int64_t>(mode));
    setU32("ThermalProfile", static_cast<int64_t>(gov.profile));
    setU32("ThermalTier", static_cast<int64_t>(gov.tier));
    setU32("ValidSensors", snap.valid_count);
    setU32("CpuMaxMilliC", snap.max_cpu_mc);
    setU32("SilverMaxMilliC", snap.max_silver_mc);
    setU32("GoldMaxMilliC", snap.max_gold_mc);
    setU32("PrimeMaxMilliC", snap.max_prime_mc);
    setU32("GpuMaxMilliC", snap.max_gpu_mc);
    setU32("SocMaxMilliC", snap.max_soc_mc);
    setU32("SilverTargetMHz", static_cast<int64_t>(gov.target_khz[0] / 1000u));
    setU32("GoldTargetMHz", static_cast<int64_t>(gov.target_khz[1] / 1000u));
    setU32("PrimeTargetMHz", static_cast<int64_t>(gov.target_khz[2] / 1000u));
    setU32("SilverActualMHz", static_cast<int64_t>(gov.actual_khz[0] / 1000u));
    setU32("GoldActualMHz", static_cast<int64_t>(gov.actual_khz[1] / 1000u));
    setU32("PrimeActualMHz", static_cast<int64_t>(gov.actual_khz[2] / 1000u));
    setU32("EFirstShed", static_cast<int64_t>(gov.e_first_shed));
    setU32("OverTempActive", static_cast<int64_t>(gOvertemp.active));
    if (gAuxTherms.pmic_die_valid) {
        setU32("PmicDieMilliC", gAuxTherms.pmic_die_mc);
    }
    if (gAuxTherms.skin_valid) {
        setU32("BoardSkinMilliC", gAuxTherms.skin_mc);
    }
    if (gL3Valid && gL3Lut.count > 0u && gL3Gov.cur_row < gL3Lut.count) {
        setU32("L3TargetMHz", static_cast<int64_t>(gL3Lut.freq_khz[gL3Gov.cur_row] / 1000u));
    }
}

namespace {

volatile uint32_t *gTsens0Tm = nullptr;
volatile uint32_t *gTsens0Srot = nullptr;
volatile uint32_t *gTsens1Tm = nullptr;
volatile uint32_t *gTsens1Srot = nullptr;
volatile uint32_t *gEpss[THM_EPSS_DOMAINS] = {nullptr, nullptr, nullptr};

struct thm_epss_lut gLuts[THM_EPSS_DOMAINS];
struct thm_governor_state gGov;
unsigned gMode = 1u;
enum thm_profile gProfile = THM_PROFILE_BALANCED;
PipaThermalService *gService = nullptr;

static inline void dsbBarrier() {
    __asm__ volatile("dsb sy" ::: "memory");
}

uint32_t mmioRd32(void *ctx, uint32_t off) {
    volatile uint32_t *base = static_cast<volatile uint32_t *>(ctx);
    return base[off / 4u];
}

int loadThermalClass() {
    static int state = 0;
    if (state) return state > 0 ? 0 : state;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { state = -1; return state; }
    pipa_thermal_static_init();
    state = OSMetaClass::postModLoad(handle) ? -2 : 1;
    return state > 0 ? 0 : state;
}

void attachThermalService() {
    if (gService || loadThermalClass() != 0) return;
    PipaThermalService *svc = OSTypeAlloc(PipaThermalService);
    IOService *platform = IOService::getPlatform();
    if (!svc || !platform) {
        OSSafeReleaseNULL(svc);
        return;
    }
    if (!svc->init() || !svc->attach(platform) || !svc->start(platform)) {
        svc->release();
        return;
    }
    svc->setName("PipaThermal");
    svc->registerService();
    gService = svc;
}

bool mapHardware() {
    gTsens0Tm = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_TSENS0_TM_BASE, THM_TSENS_MAP_SIZE)));
    gTsens0Srot = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_TSENS0_SROT_BASE, THM_TSENS_MAP_SIZE)));
    gTsens1Tm = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_TSENS1_TM_BASE, THM_TSENS_MAP_SIZE)));
    gTsens1Srot = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_TSENS1_SROT_BASE, THM_TSENS_MAP_SIZE)));

    static const uint64_t kEpssPhys[THM_EPSS_DOMAINS] = {
        THM_EPSS_DOM0_BASE, THM_EPSS_DOM1_BASE, THM_EPSS_DOM2_BASE
    };
    for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
        gEpss[d] = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(kEpssPhys[d], THM_EPSS_DOMAIN_SIZE)));
    }
    gEpssL3 = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_EPSS_L3_BASE, THM_EPSS_DOMAIN_SIZE)));
    return gTsens0Tm != nullptr && gTsens1Tm != nullptr && gEpss[0] != nullptr && gEpss[1] != nullptr && gEpss[2] != nullptr;
}

__attribute__((minsize)) int findSpmiAdcApid(uint16_t ppid, int *outOwned) {
    if (!gSpmiCore || !gSpmiCnfg) return -1;
    for (unsigned apid = 0u; apid < THM_SPMI_MAX_APIDS; ++apid) {
        uint32_t entry = gSpmiCore[(THM_SPMI_APID_MAP_OFF + apid * 4u) / 4u];
        if (((entry >> 8) & 0xFFFu) == ppid) {
            uint32_t own = gSpmiCnfg[(THM_SPMI_CNFG_OWNER_OFF + apid * 4u) / 4u];
            if (outOwned) *outOwned = thm_spmi_apid_is_ee0(own);
            return static_cast<int>(apid);
        }
    }
    if (outOwned) *outOwned = 0;
    return -1;
}

__attribute__((minsize)) int spmiReadByte(int apid, uint8_t reg, uint8_t *outVal) {
    if (apid < 0 || !gSpmiObsBase || !outVal) return -1;
    volatile uint32_t *obs = reinterpret_cast<volatile uint32_t *>(
        static_cast<uintptr_t>(gSpmiObsBase + static_cast<uint64_t>(apid) * THM_SPMI_OBS_STRIDE));
    obs[THM_SPMI_CMD_OFF / 4u] = thm_spmi_read_cmd(reg);
    dsbBarrier();
    for (unsigned i = 0u; i < 1000u; ++i) {
        uint32_t st = obs[THM_SPMI_STATUS_OFF / 4u];
        if (st & THM_SPMI_STATUS_DONE) {
            if (st & THM_SPMI_STATUS_ERR_MASK) return -2;
            *outVal = static_cast<uint8_t>(obs[THM_SPMI_RDATA0_OFF / 4u] & 0xFFu);
            return 0;
        }
    }
    return -3;
}

__attribute__((minsize)) int spmiWriteByte(int apid, uint8_t reg, uint8_t val) {
    if (apid < 0 || !gSpmiChnlBase) return -1;
    volatile uint32_t *ch = reinterpret_cast<volatile uint32_t *>(
        static_cast<uintptr_t>(gSpmiChnlBase + static_cast<uint64_t>(apid) * THM_SPMI_CHNL_STRIDE));
    ch[THM_SPMI_WDATA0_OFF / 4u] = static_cast<uint32_t>(val);
    ch[THM_SPMI_CMD_OFF / 4u] = thm_spmi_write_cmd(reg);
    dsbBarrier();
    for (unsigned i = 0u; i < 1000u; ++i) {
        uint32_t st = ch[THM_SPMI_STATUS_OFF / 4u];
        if (st & THM_SPMI_STATUS_DONE) {
            return (st & THM_SPMI_STATUS_ERR_MASK) ? -2 : 0;
        }
    }
    return -3;
}

__attribute__((minsize)) int readAdc5ChannelRaw(int apid, int owned, uint8_t ch, uint16_t *outRaw) {
    if (apid < 0 || !owned || !outRaw) return -1;
    if (spmiWriteByte(apid, THM_ADC5_REG_EN_CTL1, THM_ADC5_EN_CTL1_EN) != 0) return -2;
    if (spmiWriteByte(apid, THM_ADC5_REG_CH_SEL_CTL, ch) != 0) return -3;
    if (spmiWriteByte(apid, THM_ADC5_REG_CONV_REQ, THM_ADC5_CONV_REQ_REQ) != 0) return -4;
    for (unsigned i = 0u; i < 200u; ++i) {
        uint8_t st = 0u;
        if (spmiReadByte(apid, THM_ADC5_REG_STATUS1, &st) == 0 && (st & THM_ADC5_STATUS1_EOC)) {
            uint8_t d0 = 0u, d1 = 0u;
            if (spmiReadByte(apid, THM_ADC5_REG_DATA0, &d0) != 0) return -5;
            if (spmiReadByte(apid, THM_ADC5_REG_DATA1, &d1) != 0) return -6;
            *outRaw = static_cast<uint16_t>(static_cast<uint16_t>(d0) | (static_cast<uint16_t>(d1) << 8));
            return 0;
        }
    }
    return -7;
}

__attribute__((minsize)) void probeSpmiAdc5() {
    gSpmiCore = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_SPMI_CORE_BASE, THM_SPMI_CORE_SIZE)));
    gSpmiCnfg = reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(ml_io_map(THM_SPMI_CNFG_BASE, THM_SPMI_CNFG_SIZE)));
    if (!gSpmiCore || !gSpmiCnfg) return;
    gPm8150AdcApid = findSpmiAdcApid(THM_ADC5_PPID_PM8150, &gPm8150AdcOwned);
    gPm8150BAdcApid = findSpmiAdcApid(THM_ADC5_PPID_PM8150B, &gPm8150BAdcOwned);
    if (gPm8150AdcApid >= 0 && gPm8150AdcOwned) {
        gSpmiObsBase = ml_io_map(THM_SPMI_OBSRVR_BASE, static_cast<uint64_t>(THM_SPMI_MAX_APIDS) * THM_SPMI_OBS_STRIDE);
        gSpmiChnlBase = ml_io_map(THM_SPMI_CHNLS_BASE, static_cast<uint64_t>(THM_SPMI_MAX_APIDS) * THM_SPMI_CHNL_STRIDE);
    } else if (gPm8150BAdcApid >= 0 && gPm8150BAdcOwned) {
        gSpmiObsBase = ml_io_map(THM_SPMI_OBSRVR_BASE, static_cast<uint64_t>(THM_SPMI_MAX_APIDS) * THM_SPMI_OBS_STRIDE);
        gSpmiChnlBase = ml_io_map(THM_SPMI_CHNLS_BASE, static_cast<uint64_t>(THM_SPMI_MAX_APIDS) * THM_SPMI_CHNL_STRIDE);
    }
    IOLog("PipaThermal: ADC5 pm8150(apid=%d own=%d) pm8150b(apid=%d own=%d)\n",
          gPm8150AdcApid, gPm8150AdcOwned, gPm8150BAdcApid, gPm8150BAdcOwned);
}

void readEpssLuts() {
    for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
        if (!gEpss[d]) continue;
        uint32_t rawFreq[THM_EPSS_LUT_MAX_ROWS];
        uint32_t rawVolt[THM_EPSS_LUT_MAX_ROWS];
        for (unsigned i = 0; i < THM_EPSS_LUT_MAX_ROWS; ++i) {
            rawFreq[i] = gEpss[d][(THM_EPSS_REG_FREQ_LUT + i * THM_EPSS_LUT_ROW_SIZE) / 4u];
            rawVolt[i] = gEpss[d][(THM_EPSS_REG_VOLT_LUT + i * THM_EPSS_LUT_ROW_SIZE) / 4u];
        }
        thm_epss_parse_lut(rawFreq, rawVolt, THM_EPSS_LUT_MAX_ROWS, &gLuts[d]);
        IOLog("PipaThermal: EPSS d%u enable=%u rows=%u range=%u..%u MHz\n",
              d, gEpss[d][THM_EPSS_REG_ENABLE / 4u] & 1u, gLuts[d].count,
              gLuts[d].min_khz / 1000u, gLuts[d].max_khz / 1000u);
    }
    if (gEpssL3) {
        uint32_t rawFreq[THM_EPSS_LUT_MAX_ROWS];
        uint32_t rawVolt[THM_EPSS_LUT_MAX_ROWS];
        for (unsigned i = 0; i < THM_EPSS_LUT_MAX_ROWS; ++i) {
            rawFreq[i] = gEpssL3[(THM_EPSS_REG_FREQ_LUT + i * THM_EPSS_LUT_ROW_SIZE) / 4u];
            rawVolt[i] = gEpssL3[(THM_EPSS_REG_VOLT_LUT + i * THM_EPSS_LUT_ROW_SIZE) / 4u];
        }
        thm_epss_parse_lut(rawFreq, rawVolt, THM_EPSS_LUT_MAX_ROWS, &gL3Lut);
        uint32_t l3En = gEpssL3[THM_EPSS_REG_ENABLE / 4u];
        gL3Valid = thm_epss_l3_lut_is_valid(&gL3Lut, l3En);
        IOLog("PipaThermal: EPSS L3 enable=%u valid=%d rows=%u range=%u..%u MHz (write=%d)\n",
              l3En & 1u, gL3Valid, gL3Lut.count,
              gL3Lut.min_khz / 1000u, gL3Lut.max_khz / 1000u, gL3WriteEnabled);
    }
}

void sampleSensors(struct thm_snapshot *snap) {
    static int loggedFallback = 0;
    memset(snap, 0, sizeof(*snap));
    int fb0 = 0, fb1 = 0;
    uint32_t s0En = gTsens0Srot ? thm_tsens_srot_en_resolve(gTsens0Srot[THM_SROT_CTRL_OFF / 4u], 0xFFFFu, &fb0) : 0xFFFFu;
    uint32_t s1En = gTsens1Srot ? thm_tsens_srot_en_resolve(gTsens1Srot[THM_SROT_CTRL_OFF / 4u], 0x01FFu, &fb1) : 0x01FFu;
    if ((fb0 || fb1) && !loggedFallback) {
        loggedFallback = 1;
        IOLog("PipaThermal: SROT sensor enable mask read 0 (fb0=%d fb1=%d), using fallback 0x%04x/0x%04x\n",
              fb0, fb1, s0En, s1En);
    }

    for (unsigned i = 0; i < THM_TSENS0_SENSORS; ++i) {
        if (!(s0En & (1u << i))) continue;
        int mc = 0;
        if (thm_tsens_read_sensor_mc(mmioRd32, const_cast<uint32_t *>(gTsens0Tm), i, &mc, nullptr) == 0) {
            snap->tsens0_mc[i] = mc;
            snap->tsens0_valid_mask |= (1u << i);
        }
    }
    for (unsigned i = 0; i < THM_TSENS1_SENSORS; ++i) {
        if (!(s1En & (1u << i))) continue;
        int mc = 0;
        if (thm_tsens_read_sensor_mc(mmioRd32, const_cast<uint32_t *>(gTsens1Tm), i, &mc, nullptr) == 0) {
            snap->tsens1_mc[i] = mc;
            snap->tsens1_valid_mask |= (1u << i);
        }
    }
    thm_summarize_snapshot(snap);
}

__attribute__((minsize)) void checkTsensIrqReadiness() {
    if (!gTsens0Tm || !gTsens1Tm) return;
    int r0 = thm_tsens_irq_ready(gTsens0Tm[THM_TM_INT_EN_OFF / 4u],
                                 gTsens0Tm[THM_TM_UPLOW_INT_MASK_OFF / 4u],
                                 gTsens0Tm[THM_TM_CRIT_INT_MASK_OFF / 4u],
                                 0xFFFFu);
    int r1 = thm_tsens_irq_ready(gTsens1Tm[THM_TM_INT_EN_OFF / 4u],
                                 gTsens1Tm[THM_TM_UPLOW_INT_MASK_OFF / 4u],
                                 gTsens1Tm[THM_TM_CRIT_INT_MASK_OFF / 4u],
                                 0x01FFu);
    IOLog("PipaThermal: TSENS IRQ readiness tsens0(INTID %u/%u)=%d tsens1(INTID %u/%u)=%d\n",
          THM_TSENS0_IRQ_UPLOW_INTID, THM_TSENS0_IRQ_CRIT_INTID, r0,
          THM_TSENS1_IRQ_UPLOW_INTID, THM_TSENS1_IRQ_CRIT_INTID, r1);
}

void writeEpssDomainOpp(void *vctx, unsigned row) {
    volatile uint32_t *epss = static_cast<volatile uint32_t *>(vctx);
    if (epss[THM_EPSS_REG_PERF_STATE / 4u] != row) {
        epss[THM_EPSS_REG_PERF_STATE / 4u] = row;
        dsbBarrier();
    }
}

void applyEpssTargets(struct thm_governor_state &gov) {
    if (gMode < 2u) return;
    const volatile uint32_t *activeMaskPtr =
        (&pipa_cpu_active_mask != nullptr) ? &pipa_cpu_active_mask : nullptr;
    for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
        if (!gEpss[d] || gLuts[d].count == 0u) continue;
        unsigned resumeRow = __atomic_load_n(&gUtilResumeRow[d], __ATOMIC_ACQUIRE);
        thm_util_commit_domain_opp(
            d,
            gUtilDvfsEnabled ? &gUtilGov : nullptr,
            &gov,
            &gLuts[d],
            resumeRow,
            &pipa_thermal_idle_dropped_mask,
            activeMaskPtr,
            writeEpssDomainOpp,
            const_cast<uint32_t *>(gEpss[d]));
    }
    // Demand-proportional L3 EPSS (0x18590000) scaling with step hysteresis (pipa-l3-epss=<0|1>, default 1).
    if (gEpssL3 && gL3Valid && gL3WriteEnabled && gL3Lut.count > 0u) {
        unsigned l3Row = thm_epss_l3_step_hyst(&gL3Gov, &gL3Lut,
                                               gov.target_khz[1], gLuts[1].max_khz,
                                               gov.target_khz[2], gLuts[2].max_khz,
                                               gov.tier);
        if (l3Row >= gL3Lut.count) l3Row = gL3Lut.count - 1u;
        uint32_t curL3 = gEpssL3[THM_EPSS_REG_PERF_STATE / 4u];
        if (curL3 != l3Row) {
            gEpssL3[THM_EPSS_REG_PERF_STATE / 4u] = l3Row;
            dsbBarrier();
        }
    }
}

void thermalThread(void *, wait_result_t) {
    if (gTsens0Srot && gTsens1Srot) {
        unsigned maj0 = 0, min0 = 0, stp0 = 0, maj1 = 0, min1 = 0, stp1 = 0;
        thm_tsens_decode_ver(gTsens0Srot[THM_SROT_HW_VER_OFF / 4u], &maj0, &min0, &stp0);
        thm_tsens_decode_ver(gTsens1Srot[THM_SROT_HW_VER_OFF / 4u], &maj1, &min1, &stp1);
        IOLog("PipaThermal: TSENS0 v%u.%u.%u (ctrl=0x%08x), TSENS1 v%u.%u.%u (ctrl=0x%08x)\n",
              maj0, min0, stp0, gTsens0Srot[THM_SROT_CTRL_OFF / 4u],
              maj1, min1, stp1, gTsens1Srot[THM_SROT_CTRL_OFF / 4u]);
    }
    checkTsensIrqReadiness();
    probeSpmiAdc5();
    readEpssLuts();
    if (gLmhFeedbackEnabled) {
        thm_lmh_seed_initial_caps(&gGov, gLuts);
    }
    attachThermalService();
    IOLog("PipaThermal: util-dvfs enabled=%d mask_sym=%d\n",
          gUtilDvfsEnabled, (&pipa_cpu_active_mask != nullptr) ? 1 : 0);
    IOLog("PipaThermal: lmh-fb enabled=%d rel=%u max_bo=%u reprobe_max=%dC\n",
          gLmhFeedbackEnabled, THM_LMH_RELEASE_SAMPLES,
          THM_LMH_BACKOFF_MAX_POLLS, THM_LMH_REPROBE_MAX_MC / 1000);

    enum thm_tier lastLoggedTier = THM_TIER_NOMINAL;
    uint32_t prevTargetKhz[THM_EPSS_DOMAINS] = {0u, 0u, 0u};
    uint8_t prevReprobing[THM_EPSS_DOMAINS] = {0u, 0u, 0u};
    bool hasPrevTarget = false;
    uint32_t lastActiveMask = 0xFFu;
    for (;;) {
        struct thm_snapshot snap;
        sampleSensors(&snap);

        uint32_t domState[THM_EPSS_DOMAINS] = {0, 0, 0};
        for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
            if (gEpss[d]) domState[d] = gEpss[d][THM_EPSS_REG_DOMAIN_STATE / 4u];
        }

        thm_governor_step_profile(&gGov, &snap, gLuts, domState, gProfile);
        for (unsigned d = 0u; d < THM_EPSS_DOMAINS; ++d) {
            unsigned r = gGov.target_row[d];
            if (gLuts[d].count > 0u && r >= gLuts[d].count) r = gLuts[d].count - 1u;
            __atomic_store_n(&gUtilResumeRow[d], r, __ATOMIC_RELEASE);
        }
        if (gUtilDvfsEnabled) {
            lastActiveMask = (&pipa_cpu_active_mask != nullptr)
                ? __atomic_load_n(&pipa_cpu_active_mask, __ATOMIC_RELAXED)
                : 0xFFu;
            thm_util_governor_step(&gUtilGov, &gGov, gLuts, lastActiveMask);
        } else {
            __atomic_store_n(&pipa_thermal_idle_dropped_mask, 0u, __ATOMIC_RELEASE);
        }
        // Compare settled DOMAIN_STATE against the prior cycle's requested OPP
        // (eliminates false lmh=7 spikes on tier 1 -> 0 transitions and post-util-DVFS updates).
        uint32_t cmpTargets[THM_EPSS_DOMAINS];
        for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
            cmpTargets[d] = hasPrevTarget ? prevTargetKhz[d] : gGov.target_khz[d];
            if (!hasPrevTarget && gLmhFeedbackEnabled &&
                gGov.lmh_cap_khz[d] > 0u && cmpTargets[d] > gGov.lmh_cap_khz[d]) {
                cmpTargets[d] = gGov.lmh_cap_khz[d];
            }
            gGov.lmh_throttled[d] = (!prevReprobing[d] &&
                                     gGov.actual_khz[d] > 0u &&
                                     gGov.actual_khz[d] + 50000u < cmpTargets[d]) ? 1 : 0;
        }
        if (gLmhFeedbackEnabled) {
            thm_lmh_feedback_step_ex(&gGov, gLuts, cmpTargets, snap.max_soc_mc);
        }
        applyEpssTargets(gGov);
        for (unsigned d = 0; d < THM_EPSS_DOMAINS; ++d) {
            prevTargetKhz[d] = gGov.target_khz[d];
            prevReprobing[d] = gGov.lmh_reprobing[d];
        }
        hasPrevTarget = true;

        native_thermal_stats[0] = static_cast<int32_t>(gGov.tier);
        native_thermal_stats[1] = snap.max_cpu_mc;
        native_thermal_stats[2] = snap.max_gpu_mc;
        native_thermal_stats[3] = snap.max_soc_mc;
        native_thermal_stats[4] = snap.valid_count;
        native_thermal_stats[5] = static_cast<int32_t>(gGov.target_khz[0] / 1000u);
        native_thermal_stats[6] = static_cast<int32_t>(gGov.target_khz[1] / 1000u);
        native_thermal_stats[7] = static_cast<int32_t>(gGov.target_khz[2] / 1000u);
        native_thermal_stats[8] = static_cast<int32_t>(gGov.actual_khz[0] / 1000u);
        native_thermal_stats[9] = static_cast<int32_t>(gGov.actual_khz[1] / 1000u);
        native_thermal_stats[10] = static_cast<int32_t>(gGov.actual_khz[2] / 1000u);
        native_thermal_stats[11] = (gGov.lmh_throttled[0] ? 1 : 0) |
                                   (gGov.lmh_throttled[1] ? 2 : 0) |
                                   (gGov.lmh_throttled[2] ? 4 : 0);
        native_thermal_stats[12] = static_cast<int32_t>(gProfile);

        snprintf(native_thermal_row, sizeof(native_thermal_row),
                 "m%u p%u t%u cpu=%d.%dC gpu=%d.%dC soc=%d.%dC(s%d) n=%d req=%u/%u/%u act=%u/%u/%uMHz lmh=%x am=%02x lcap=%u",
                 gMode, static_cast<unsigned>(gProfile), static_cast<unsigned>(gGov.tier),
                 snap.max_cpu_mc / 1000, (snap.max_cpu_mc >= 0 ? snap.max_cpu_mc : -snap.max_cpu_mc) % 1000 / 100,
                 snap.max_gpu_mc / 1000, (snap.max_gpu_mc >= 0 ? snap.max_gpu_mc : -snap.max_gpu_mc) % 1000 / 100,
                 snap.max_soc_mc / 1000, (snap.max_soc_mc >= 0 ? snap.max_soc_mc : -snap.max_soc_mc) % 1000 / 100,
                 snap.hottest_sensor_id, snap.valid_count,
                 gGov.target_khz[0] / 1000u, gGov.target_khz[1] / 1000u, gGov.target_khz[2] / 1000u,
                 gGov.actual_khz[0] / 1000u, gGov.actual_khz[1] / 1000u, gGov.actual_khz[2] / 1000u,
                 static_cast<unsigned>(native_thermal_stats[11]),
                 lastActiveMask & 0xFFu,
                 gGov.lmh_cap_khz[2] / 1000u);

        if (gGov.tier != lastLoggedTier) {
            IOLog("PipaThermal: tier %u -> %u (%s)\n",
                  static_cast<unsigned>(lastLoggedTier), static_cast<unsigned>(gGov.tier), native_thermal_row);
            lastLoggedTier = gGov.tier;
        }
        // Adaptive poll: 1500 ms when cool Nominal (< 62 C Turbo / < 55 C Balanced),
        // 1000 ms approaching trip, 250 ms when Warm+ or near 75 C Turbo threshold.
        uint32_t pollMs = thm_poll_interval_ms(gProfile, gGov.tier, snap.max_soc_mc);

        int32_t battMc = (&native_battery_temp_mc) ? native_battery_temp_mc : 0;
        int dieOk = 0;
        int32_t dieMc = 0;
        if (gPm8150BAdcApid >= 0 && gPm8150BAdcOwned) {
            uint16_t raw = 0u;
            if (readAdc5ChannelRaw(gPm8150BAdcApid, gPm8150BAdcOwned, THM_ADC5_CH_DIE_TEMP, &raw) == 0) {
                dieMc = thm_adc5_die_temp_mc(raw);
                dieOk = 1;
            }
        } else if (gPm8150AdcApid >= 0 && gPm8150AdcOwned) {
            uint16_t raw = 0u;
            if (readAdc5ChannelRaw(gPm8150AdcApid, gPm8150AdcOwned, THM_ADC5_CH_DIE_TEMP, &raw) == 0) {
                dieMc = thm_adc5_die_temp_mc(raw);
                dieOk = 1;
            }
        }
        thm_aux_update_pmic_die(&gAuxTherms, dieOk, dieMc);

        int skinOk = 0;
        int32_t skinMc = 0;
        if (gPm8150AdcApid >= 0 && gPm8150AdcOwned) {
            uint16_t raw = 0u;
            if (readAdc5ChannelRaw(gPm8150AdcApid, gPm8150AdcOwned, THM_ADC5_CH_QUIET_THERM, &raw) == 0) {
                int32_t mc = thm_adc5_ntc_temp_mc(raw);
                if (thm_aux_plausible_mc(mc)) {
                    skinMc = mc;
                    skinOk = 1;
                }
            }
        }
        if (skinOk) {
            thm_aux_update_skin(&gAuxTherms, 1, skinMc);
        } else {
            thm_aux_update_skin(&gAuxTherms, battMc != 0 ? 1 : 0, battMc);
        }
        if (thm_overtemp_step(&gOvertemp, snap.max_soc_mc, battMc, pollMs)) {
            IOLog("PipaThermal: SUSTAINED OVERTEMP (soc=%d.%dC batt=%d.%dC) -> signaling kIOPMOverTemp\n",
                  snap.max_soc_mc / 1000, (snap.max_soc_mc >= 0 ? snap.max_soc_mc : -snap.max_soc_mc) % 1000 / 100,
                  battMc / 1000, (battMc >= 0 ? battMc : -battMc) % 1000 / 100);
            IOPMrootDomain *domain = IOService::getPMRootDomain();
            if (domain) domain->receivePowerNotification(kIOPMOverTemp);
        }

        if (gService && thm_telemetry_is_dirty(&gTelCache, snap.max_cpu_mc, snap.max_gpu_mc,
                                               gGov.tier, gGov.target_khz, gGov.actual_khz,
                                               static_cast<uint32_t>(native_thermal_stats[11]))) {
            gService->publishTelemetry(snap, gGov, gMode);
        }
        IOSleep(pollMs);
    }
}

}  // namespace


// Lock-free, scheduler-safe fast-path called from processor_state_update_from_thread()
// (under pset_lock with interrupts disabled) when a core leaves idle while its cluster
// is idle-dropped by util-DVFS. Restores the cluster's thermal-approved EPSS OPP
// immediately (< 1 us) instead of waiting up to 1.5 s for the next thermal poll.
extern "C" void pipa_thermal_wake_cpu(uint32_t cpu_id) {
    if (gMode < 2u || !gUtilDvfsEnabled) return;
    int dom = thm_util_cpu_to_domain(cpu_id);
    if (dom < 0) return;
    const uint32_t bit = 1u << static_cast<unsigned>(dom);
    const uint32_t prev = __atomic_fetch_and(&pipa_thermal_idle_dropped_mask, ~bit, __ATOMIC_ACQ_REL);
    if ((prev & bit) == 0u) return;
    volatile uint32_t *epss = gEpss[dom];
    if (!epss || gLuts[dom].count == 0u) return;
    uint32_t row = __atomic_load_n(&gUtilResumeRow[dom], __ATOMIC_ACQUIRE);
    if (row >= gLuts[dom].count) row = gLuts[dom].count - 1u;
    if (epss[THM_EPSS_REG_PERF_STATE / 4u] != row) {
        epss[THM_EPSS_REG_PERF_STATE / 4u] = row;
        dsbBarrier();
    }
}

extern "C" int32_t pipa_thermal_max_temp_mc(void) {
    int32_t cpu_mc = __atomic_load_n(&native_thermal_stats[1], __ATOMIC_ACQUIRE);
    int32_t gpu_mc = __atomic_load_n(&native_thermal_stats[2], __ATOMIC_ACQUIRE);
    int32_t soc_mc = __atomic_load_n(&native_thermal_stats[3], __ATOMIC_ACQUIRE);
    return thm_max_temp_mc(cpu_mc, gpu_mc, soc_mc);
}

extern "C" void pipa_thermal_probe(void) {
    static int started = 0;
    if (started) return;

    unsigned modeArg = 1u;
    unsigned perfArg = 0u;
    unsigned globalPerf = 1u;
    unsigned eshedArg = 1u;
    unsigned l3EpssArg = 1u;
    unsigned utilDvfsArg = 1u;
    unsigned lmhFbArg = 1u;
    int hasMode = PE_parse_boot_argn("pipa-thermal", &modeArg, sizeof(modeArg)) != 0;
    int hasPerf = PE_parse_boot_argn("pipa-thermal-perf", &perfArg, sizeof(perfArg)) != 0;
    PE_parse_boot_argn("pipa-perf", &globalPerf, sizeof(globalPerf));
    PE_parse_boot_argn("cpufreq-e-shed", &eshedArg, sizeof(eshedArg));
    PE_parse_boot_argn("pipa-l3-epss", &l3EpssArg, sizeof(l3EpssArg));
    PE_parse_boot_argn("pipa-util-dvfs", &utilDvfsArg, sizeof(utilDvfsArg));
    PE_parse_boot_argn("pipa-lmh-fb", &lmhFbArg, sizeof(lmhFbArg));
    gL3WriteEnabled = (l3EpssArg != 0u) ? 1 : 0;
    gUtilDvfsEnabled = (utilDvfsArg != 0u) ? 1 : 0;
    gLmhFeedbackEnabled = (lmhFbArg != 0u) ? 1 : 0;

    thm_resolve_boot_config(modeArg, hasMode, perfArg, hasPerf, globalPerf, &gMode, &gProfile);
    if (gMode == 0u || gMode > 2u) return;
    gGov.e_first_shed = (gProfile == THM_PROFILE_TURBO && eshedArg != 0u) ? 1 : 0;
    // Require 4 consecutive cool samples (~1.0 s at 250 ms poll) before stepping down a tier
    // (escalation remains immediate); prevents 250 ms tier 0<->1 EPSS thrashing on real silicon.
    gGov.min_cool_samples = 4u;
    started = 1;

    IOLog("PipaThermal: probe mode %u profile %u (%s)\n",
          gMode, static_cast<unsigned>(gProfile),
          gProfile == THM_PROFILE_TURBO ? "turbo" : "balanced");
    if (!mapHardware()) {
        native_thermal_error = -1;
        IOLog("PipaThermal: TSENS/EPSS MMIO map failed\n");
        return;
    }
    thread_t thread = nullptr;
    if (kernel_thread_start(thermalThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    } else {
        native_thermal_error = -2;
        IOLog("PipaThermal: failed to start monitor thread\n");
    }
}
