// SPDX-License-Identifier: BSD-2-Clause-Patent
// Default-off staged bring-up of pipa's Sensors (SLPI/SSC + direct HLOS Hall lid GPIOs) and PSCI 1.0 Deep Sleep / Idle.
//
// Boot argument `pipa-sensors=<stage>`:
//   0  disabled (default)
//   1  read-only snapshot of Hall GPIOs (110/121 NORTH, 136/138 WEST), SLPI remoteproc (0x05c00000), and IPCC (0x00408000)
//   2  configure Hall lid GPIOs 110 & 121 as pull-up inputs and start bounded debounced clamshell/lid polling thread
//   3  publish IOKit `PipaSensors` service with live Hall lid/folio state + verified SLPI/SSC QMI transport descriptor
//      (PAS ID 12, `slpi_mem@88c00000`, `SNS_CLIENT_SVC` 0x190; IMU/ALS sit behind SLPI, not direct HLOS I2C)
//
// Boot argument `pipa-sleep=<stage>`:
//   0  disabled (default)
//   1  read-only PSCI 1.0 SMC probe (`PSCI_VERSION`, `PSCI_FEATURES` for CPU_SUSPEND/SYSTEM_SUSPEND/STAT_RESIDENCY/COUNT)
//      + `qcom,rpmh-stats` (0x0c3f0000) AOSD/CXSD sleep residency snapshot
//   2  enable shallow WFI standby idle hook (`0x00000000`) + publish IOKit `PipaSleep` telemetry service
//   3  enable full SM8250 CPU/cluster power-collapse idle policy (`0x40000004` core / `0x4100c244` cluster with DTS
//      residency thresholds 3934 / 4488 / 9987 us) via `pipa_sleep_enter_cpu_idle()`
//
// Boot argument `pipa-sleep-perf=<0|1>` (strictly opt-in, default 0; also enabled by `pipa-perf=1` unless overridden):
//   0  balanced DTS residency thresholds (3934 / 4488 / 9987 us)
//   1  low-latency interactive idle governor: selects fast shallow CPU sleep (`0x40000004`) under interactive load
//      and reserves deep cluster sleep (`0x4100c244`) for sustained long idle windows (>= 50 ms, streak >= 4)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSSharedPtr.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "QcomScm.h"
#include "SensorsSleepBoard.h"
#include "PipaAlsHidCore.h"
#include "ExtraDriversPolicy.h"
#include "PipaSensorsSleep.h"

extern "C" {
int snprintf(char *, unsigned long, const char *, ...);
int PE_parse_boot_argn(const char *arg_string, void *arg_ptr, int max_arg);
void IOSleep(unsigned milliseconds);
IOReturn armcpu_spi_attach(uint32_t intid, bool edge, void (*handler)(void *), void *context,
                           uint32_t *readback, uint64_t *router) __attribute__((weak_import));
IOReturn armcpu_spi_mask(uint32_t intid, bool mask) __attribute__((weak_import));
int pipa_touch_on_tlmm_irq(void) __attribute__((weak_import));
const uint8_t *pipa_addon_firmware(const char *name, size_t *size) __attribute__((weak_import));
__attribute__((weak)) void pipa_als_update_lux(uint32_t mlux) { (void)mlux; }
int pipa_wifi_suspend(void) __attribute__((weak_import));
int pipa_wifi_resume(void) __attribute__((weak_import));
int pipa_bt_suspend(void) __attribute__((weak_import));
int pipa_bt_resume(void) __attribute__((weak_import));
int pipa_usbc_recheck_port(void) __attribute__((weak_import));
void pipa_display_set_power(int on) __attribute__((weak_import));
int pipa_backlight_set_power(int on) __attribute__((weak_import));
#ifdef PIPA_SENSORS_HAVE_MACOS27_ABI
#include <mach/kmod.h>
extern kmod_info_t g_kernel_kmod_info;
void pipa_sensors_static_init(void) __asm__("__GLOBAL__sub_I_PipaSensorsSleep.cpp");
#endif
}

char pipa_sensors_row[128];
char pipa_sleep_row[128];
volatile uint32_t pipa_sensors_stage_req;
volatile uint32_t pipa_sensors_stage_done;
volatile uint32_t pipa_hall_lid_closed;
volatile uint32_t pipa_hall_folio_closed;
volatile int pipa_sensors_error;

volatile uint32_t pipa_sleep_stage_req;
volatile uint32_t pipa_sleep_stage_done;
volatile uint32_t pipa_psci_version;
volatile uint32_t pipa_psci_features_mask;
volatile uint32_t pipa_sleep_idle_entries;
volatile uint32_t pipa_sleep_perf_mode;
volatile uint32_t pipa_sleep_shallow_picks;
volatile uint32_t pipa_sleep_cluster_picks;
volatile uint32_t pipa_sleep_cluster_suppressed;
volatile int pipa_sleep_error;

namespace {


struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

struct SensorsState {
    Region tlmmNorth, tlmmWest, slpi, ipcc;
    int lidClosed = 0;
    int folioClosed = 0;
    unsigned lidCount = 0;
    unsigned folioCount = 0;
    uint32_t penHallRaw = 0;
    uint32_t mapMask = 0;
    bool hallIrqAttached = false;
    bool slpiIpccArmed = false;
    bool slpiFwPresent = false;
    uint32_t slpiFwBytes = 0;
    volatile uint32_t hallIrqCount = 0;
    volatile uint32_t hallWake = 0;
};

struct SleepState {
    Region rpmhStats, aossQmp;
    uint32_t psciVer = 0;
    uint32_t featMask = 0;
    bool powerdownAllowed = false;
    bool perfMode = false;
    volatile uint32_t interactiveHold = 0;
    struct psci_idle_gov_state gov[SM8250_CPU_COUNT] = {};
    struct sleep_rpmh_stat aosd = {};
    struct sleep_rpmh_stat cxsd = {};
    bool haveAosd = false;
    bool haveCxsd = false;
};

SensorsState gSens;
SleepState gSleep;
struct sens_telemetry_cache gSensTelCache = {};
struct sleep_telemetry_cache gSleepTelCache = {};
struct sleep_wakeup_stats gWakeStats = {};
struct sleep_hook_registry gHooks = {};
struct pipa_pm_state gPmState = {};
IONotifier *gPmNotifier = nullptr;
volatile uint64_t gWarmResumePa = 0ULL;
struct sleep_rpmh_stat gAosdBefore = {};
struct sleep_rpmh_stat gCxsdBefore = {};
struct sleep_rpmh_delta gAosdDelta = {};
struct sleep_rpmh_delta gCxsdDelta = {};
bool gHaveAosdBefore = false;
bool gHaveCxsdBefore = false;
struct sens_slpi_glink_state gSlpiGlink = {};
PipaSensors *gSensSvc = nullptr;
PipaSleep *gSleepSvc = nullptr;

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

int64_t psciSmc(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
#if defined(__aarch64__)
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) :: "memory");
    return static_cast<int64_t>(x0);
#else
    (void)fn; (void)a1; (void)a2; (void)a3;
    return PSCI_RET_NOT_SUPPORTED;
#endif
}

void updateSensorsRow(const char *note) {
    snprintf(pipa_sensors_row, sizeof pipa_sensors_row,
             "sens stg=%u/%u err=%d lid=%u folio=%u pen=%x map=%x %s",
             pipa_sensors_stage_done, pipa_sensors_stage_req, pipa_sensors_error,
             pipa_hall_lid_closed, pipa_hall_folio_closed, gSens.penHallRaw, gSens.mapMask,
             note ? note : "");
}

void updateSleepRow(const char *note) {
    snprintf(pipa_sleep_row, sizeof pipa_sleep_row,
             "slp stg=%u/%u err=%d psci=%u.%u feat=%x aosd=%u cxsd=%u idle=%u gov=%s %s",
             pipa_sleep_stage_done, pipa_sleep_stage_req, pipa_sleep_error,
             psci_version_major(gSleep.psciVer), psci_version_minor(gSleep.psciVer),
             gSleep.featMask, gSleep.haveAosd ? gSleep.aosd.count : 0u,
             gSleep.haveCxsd ? gSleep.cxsd.count : 0u,
             __atomic_load_n(&pipa_sleep_idle_entries, __ATOMIC_RELAXED),
             gSleep.perfMode ? "perf" : "bal",
             note ? note : "");
}

int hallCheckTlmmIrq(void) {
    if (!gSens.tlmmNorth.va) return 0;
    const uint32_t lidSt = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF);
    const uint32_t folSt = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF);
    if (lidSt & 1u) wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF, 0u);
    if (folSt & 1u) wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF, 0u);
    if ((lidSt | folSt) & 1u) {
        uint32_t wakeSrc = SLEEP_WAKE_NONE;
        if (lidSt & 1u) wakeSrc |= SLEEP_WAKE_LID_HALL;
        if (folSt & 1u) wakeSrc |= SLEEP_WAKE_FOLIO_HALL;
        (void)sleep_wakeup_record(&gWakeStats, wakeSrc);
        __atomic_fetch_add(&gSens.hallIrqCount, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&gSens.hallWake, 1u, __ATOMIC_RELEASE);
        thread_wakeup((event_t)&gSens.hallWake);
        return 1;
    }
    return 0;
}

void hallTlmmSpiHandler(void *) {
    (void)hallCheckTlmmIrq();
    if (&pipa_touch_on_tlmm_irq != nullptr) {
        (void)pipa_touch_on_tlmm_irq();
    }
}

void notifyRootDomainClamshell(bool closed) {
    IOPMrootDomain *domain = IOService::getPMRootDomain();
    if (!domain) return;
    domain->setProperty("AppleClamshellState", closed);
#ifdef kIOPMSetClamshellState
    domain->receivePowerNotification(kIOPMSetClamshellState | (closed ? kIOPMSetValue : 0));
#elif defined(kIOPMSetClamshellStateOnWake)
    domain->receivePowerNotification(kIOPMSetClamshellStateOnWake | (closed ? kIOPMSetValue : 0));
#endif
}

void hallPollThread(void *arg, int waitResult) {
    (void)arg;
    (void)waitResult;
    for (;;) {
        uint32_t lidIo   = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + 4u);
        uint32_t folioIo = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + 4u);
        int ch1 = sens_hall_debounce(sens_hall_is_closed(lidIo), &gSens.lidClosed, &gSens.lidCount);
        int ch2 = sens_hall_debounce(sens_hall_is_closed(folioIo), &gSens.folioClosed, &gSens.folioCount);
        if (ch1 || ch2) {
            pipa_hall_lid_closed = static_cast<uint32_t>(gSens.lidClosed);
            pipa_hall_folio_closed = static_cast<uint32_t>(gSens.folioClosed);
            updateSensorsRow("hall-chg");
            if (gSensSvc) gSensSvc->publishTelemetry();
            if (ch1) notifyRootDomainClamshell(pipa_hall_lid_closed != 0u);
            IOLog("PipaSensors: hall change lid=%u folio=%u irq=%u\n",
                  pipa_hall_lid_closed, pipa_hall_folio_closed,
                  __atomic_load_n(&gSens.hallIrqCount, __ATOMIC_RELAXED));
        }
        uint64_t deadline;
        unsigned ms = sens_hall_poll_interval_ms(gSens.lidCount, gSens.folioCount);
        if (gSens.hallIrqAttached && gSens.lidCount == 0u && gSens.folioCount == 0u) ms = 1000u;
        clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
        assert_wait_deadline((event_t)&gSens.hallWake, THREAD_UNINT, deadline);
        if (__atomic_exchange_n(&gSens.hallWake, 0u, __ATOMIC_ACQ_REL)) clear_wait(current_thread(), THREAD_AWAKENED);
        thread_block(THREAD_CONTINUE_NULL);
    }
}

void readRpmhStats(void) {
    if (!gSleep.rpmhStats.va) return;
    // qcom,rpmh-stats holds up to 4 48-byte records starting at offset 0.
    for (unsigned i = 0; i < 4u; ++i) {
        uint8_t buf[SLEEP_RPMH_REC_SIZE];
        for (unsigned w = 0; w < SLEEP_RPMH_REC_SIZE / 4u; ++w) {
            uint32_t v = rd32(gSleep.rpmhStats.va, i * SLEEP_RPMH_REC_SIZE + w * 4u);
            buf[w * 4u + 0u] = static_cast<uint8_t>(v & 0xFFu);
            buf[w * 4u + 1u] = static_cast<uint8_t>((v >> 8) & 0xFFu);
            buf[w * 4u + 2u] = static_cast<uint8_t>((v >> 16) & 0xFFu);
            buf[w * 4u + 3u] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        }
        struct sleep_rpmh_stat st = {};
        if (sleep_parse_rpmh_stat(buf, sizeof buf, &st) == 0) {
            if (st.stat_type == SLEEP_STAT_TYPE_AOSD) { gSleep.aosd = st; gSleep.haveAosd = true; }
            if (st.stat_type == SLEEP_STAT_TYPE_CXSD) { gSleep.cxsd = st; gSleep.haveCxsd = true; }
        }
    }
}

} // namespace

OSDefineMetaClassAndStructors(PipaSensors, IOService)
OSDefineMetaClassAndStructors(PipaSleep, IOService)

bool PipaSensors::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaSensors");
    setProperty("compatible", "xiaomi,pipa-sensors");
    setProperty("MotionSensorBackend", "qcom,sm8250-slpi-pas");
    setProperty("SLPIFirmware", "qcom/sm8250/xiaomi/pipa/slpi.mbn");
    setProperty("SLPIPasId", static_cast<uint64_t>(SENS_SLPI_PAS_ID), 32);
    setProperty("QMISensorServiceID", static_cast<uint64_t>(SENS_QMI_SNS_CLIENT_SVC), 32);
    setProperty("HallDebounceMs", static_cast<uint64_t>(SENS_HALL_DEBOUNCE_MS), 32);
    setProperty("HallWakeSourceGpio", static_cast<uint64_t>(SENS_GPIO_HALL_LID), 32);
    setProperty("HallIrqAttached", gSens.hallIrqAttached);
    setProperty("HallPollingMode", gSens.hallIrqAttached ? "tlmm-irq-15ms-debounce" : "adaptive-5ms-active-250ms-idle");
    setProperty("SlpiIpccArmed", gSens.slpiIpccArmed);
    setProperty("SlpiFwPresent", gSens.slpiFwPresent);
    setProperty("SlpiFwBytes", static_cast<uint64_t>(gSens.slpiFwBytes), 32);
    setProperty("GlkChannel", SENS_GLINK_CH_NAME_SNS);
    setProperty("SlpiLive", gSlpiGlink.slpi_live != 0u);
    publishTelemetry();
    registerService();
    return true;
}

void PipaSensors::stop(IOService *provider) {
    IOService::stop(provider);
}

void PipaSensors::publishTelemetry(void) {
    if (!sens_telemetry_is_dirty(&gSensTelCache, pipa_hall_lid_closed, pipa_hall_folio_closed, gSens.penHallRaw)) {
        return;
    }
    setProperty("AppleClamshellState", pipa_hall_lid_closed != 0u);
    setProperty("HallLidClosed", static_cast<uint64_t>(pipa_hall_lid_closed), 32);
    setProperty("HallFolioClosed", static_cast<uint64_t>(pipa_hall_folio_closed), 32);
    setProperty("PenHallRaw", static_cast<uint64_t>(gSens.penHallRaw), 32);
}

int pmDisplaySetPower(int on) { if (&pipa_display_set_power != nullptr) { pipa_display_set_power(on); } return 0; }
int pmBacklightSetSuspended(int suspended) { return (&pipa_backlight_set_power != nullptr) ? pipa_backlight_set_power(suspended ? 0 : 1) : 0; }
int pmWifiSuspend(void) { return (&pipa_wifi_suspend != nullptr) ? pipa_wifi_suspend() : 0; }
int pmWifiResume(void) { return (&pipa_wifi_resume != nullptr) ? pipa_wifi_resume() : 0; }
int pmBtSuspend(void) { return (&pipa_bt_suspend != nullptr) ? pipa_bt_suspend() : 0; }
int pmBtResume(void) { return (&pipa_bt_resume != nullptr) ? pipa_bt_resume() : 0; }
int pmUsbcRecheckPort(void) { return (&pipa_usbc_recheck_port != nullptr) ? pipa_usbc_recheck_port() : 0; }

int pmLpassLpiSuspend(void) {
    // linux-pipa-patches 0212: invoke registered audio/LPASS suspend hook if present.
    if (gHooks.entries[SLEEP_SUBSYS_AUDIO].registered && gHooks.entries[SLEEP_SUBSYS_AUDIO].suspend) {
        return gHooks.entries[SLEEP_SUBSYS_AUDIO].suspend(gHooks.entries[SLEEP_SUBSYS_AUDIO].ctx);
    }
    return 0;
}

int pmLpassLpiResume(void) {
    if (gHooks.entries[SLEEP_SUBSYS_AUDIO].registered && gHooks.entries[SLEEP_SUBSYS_AUDIO].resume) {
        return gHooks.entries[SLEEP_SUBSYS_AUDIO].resume(gHooks.entries[SLEEP_SUBSYS_AUDIO].ctx);
    }
    return 0;
}

int pmPsciEnterSuspend(void) {
    if (pipa_sleep_stage_done < 2u) return 0;
    uint64_t warmPa = __atomic_load_n(&gWarmResumePa, __ATOMIC_ACQUIRE);
    if (psci_can_enter_powerdown(gSleep.powerdownAllowed ? 1 : 0, warmPa) &&
        (gSleep.featMask & (1u << 1)) != 0u) {
        return static_cast<int>(psciSmc(PSCI_FN64_SYSTEM_SUSPEND, warmPa, 0, 0));
    }
    // Safe fallback when warm-resume PA or SYSTEM_SUSPEND is unavailable: s2idle WFI standby.
    return pipa_sleep_enter_cpu_idle(0u, SM8250_CLUSTER_MIN_RES_US, 0);
}

const struct pipa_pm_ops kPlatformPmOps = {
    pmDisplaySetPower,
    pmBacklightSetSuspended,
    pmWifiSuspend,
    pmWifiResume,
    pmBtSuspend,
    pmBtResume,
    pmLpassLpiSuspend,
    pmLpassLpiResume,
    pmPsciEnterSuspend,
    pmUsbcRecheckPort,
};

extern "C" __attribute__((minsize))
int pipa_platform_suspend(void) {
    readRpmhStats();
    gHaveAosdBefore = gSleep.haveAosd;
    gHaveCxsdBefore = gSleep.haveCxsd;
    if (gHaveAosdBefore) gAosdBefore = gSleep.aosd;
    if (gHaveCxsdBefore) gCxsdBefore = gSleep.cxsd;
    return pipa_pm_execute_suspend(&gPmState, &kPlatformPmOps);
}

extern "C" __attribute__((minsize))
int pipa_platform_resume(void) {
    int rc = pipa_pm_execute_resume(&gPmState, &kPlatformPmOps);
    readRpmhStats();
    if (gHaveAosdBefore && gSleep.haveAosd) {
        (void)sleep_rpmh_stat_delta(&gAosdBefore, &gSleep.aosd, &gAosdDelta);
    }
    if (gHaveCxsdBefore && gSleep.haveCxsd) {
        (void)sleep_rpmh_stat_delta(&gCxsdBefore, &gSleep.cxsd, &gCxsdDelta);
    }
    if (gSleepSvc) gSleepSvc->publishTelemetry();
    updateSleepRow("pm-resume");
    return rc;
}

IOReturn pipaRootDomainPowerInterest(void *target, void *refCon, UInt32 messageType,
                                     IOService *provider, void *messageArgument, vm_size_t argSize) {
    (void)target; (void)refCon; (void)provider; (void)messageArgument; (void)argSize;
#ifdef kIOMessageSystemWillSleep
    if (messageType == kIOMessageSystemWillSleep) {
        (void)pipa_platform_suspend();
        return kIOReturnSuccess;
    }
#endif
#ifdef kIOMessageSystemHasPoweredOn
    if (messageType == kIOMessageSystemHasPoweredOn) {
        (void)pipa_platform_resume();
        return kIOReturnSuccess;
    }
#endif
    (void)messageType;
    return kIOReturnSuccess;
}

bool PipaSleep::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setName("PipaSleep");
    setProperty("compatible", "arm,psci-1.0");
    setProperty("Method", "smc");
    setProperty("CpuPowerCollapseParam", static_cast<uint64_t>(SM8250_PSCI_CPU_PC), 32);
    setProperty("ClusterPowerCollapseParam", static_cast<uint64_t>(SM8250_PSCI_CLUSTER_PC), 32);
    pipa_pm_state_init(&gPmState);
    if (!gPmNotifier) {
        IOPMrootDomain *domain = IOService::getPMRootDomain();
        if (domain) {
            gPmNotifier = domain->registerInterest(gIOPriorityPowerStateInterest,
                                                   pipaRootDomainPowerInterest, this, nullptr);
        }
    }
    publishTelemetry();
    registerService();
    return true;
}

void PipaSleep::stop(IOService *provider) {
    if (gPmNotifier) {
        gPmNotifier->remove();
        gPmNotifier = nullptr;
    }
    IOService::stop(provider);
}

void PipaSleep::publishTelemetry(void) {
    uint32_t aosdCnt = gSleep.haveAosd ? gSleep.aosd.count : 0u;
    uint32_t cxsdCnt = gSleep.haveCxsd ? gSleep.cxsd.count : 0u;
    uint32_t idleEnt = __atomic_load_n(&pipa_sleep_idle_entries, __ATOMIC_RELAXED);
    uint32_t shPicks = __atomic_load_n(&pipa_sleep_shallow_picks, __ATOMIC_RELAXED);
    uint32_t clPicks = __atomic_load_n(&pipa_sleep_cluster_picks, __ATOMIC_RELAXED);
    uint32_t clSupp  = __atomic_load_n(&pipa_sleep_cluster_suppressed, __ATOMIC_RELAXED);
    if (!sleep_telemetry_is_dirty(&gSleepTelCache, gSleep.psciVer, gSleep.featMask,
                                  gSleep.powerdownAllowed ? 1 : 0, gSleep.perfMode ? 1 : 0,
                                  aosdCnt, cxsdCnt, idleEnt, shPicks, clPicks, clSupp)) {
        return;
    }
    setProperty("PSCIVersion", static_cast<uint64_t>(gSleep.psciVer), 32);
    setProperty("PSCIFeaturesMask", static_cast<uint64_t>(gSleep.featMask), 32);
    setProperty("PowerCollapseEnabled", gSleep.powerdownAllowed);
    setProperty("WarmResumeRegistered", __atomic_load_n(&gWarmResumePa, __ATOMIC_ACQUIRE) != 0ULL);
    setProperty("IdleGovernorProfile", gSleep.perfMode ? "perf" : "balanced");
    setProperty("AOSDCount", static_cast<uint64_t>(aosdCnt), 32);
    setProperty("CXSDCount", static_cast<uint64_t>(cxsdCnt), 32);
    setProperty("AOSDDeltaCount", static_cast<uint64_t>(gAosdDelta.count_delta), 32);
    setProperty("CXSDDeltaCount", static_cast<uint64_t>(gCxsdDelta.count_delta), 32);
    setProperty("AOSDDeltaUs", static_cast<uint64_t>(gAosdDelta.us_delta), 64);
    setProperty("CXSDDeltaUs", static_cast<uint64_t>(gCxsdDelta.us_delta), 64);
    setProperty("WakeupMask", static_cast<uint64_t>(gWakeStats.enabled_mask), 32);
    setProperty("LastWakeSource", static_cast<uint64_t>(gWakeStats.last_source), 32);
    setProperty("WakeupCount", static_cast<uint64_t>(gWakeStats.total_wakes), 32);
    setProperty("HooksRegistered", static_cast<uint64_t>(gHooks.registered_count), 32);
    setProperty("IdleEntries", static_cast<uint64_t>(idleEnt), 32);
    setProperty("ShallowPicks", static_cast<uint64_t>(shPicks), 32);
    setProperty("ClusterPicks", static_cast<uint64_t>(clPicks), 32);
    setProperty("ClusterSuppressed", static_cast<uint64_t>(clSupp), 32);
}

extern "C" void pipa_sensors_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;

    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-sensors", &rawStage, sizeof rawStage) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof extraArg);
    uint32_t stage = pipa_extra_resolve_stage(PIPA_EXTRA_SENSORS, hasExplicit, rawStage, extraArg);
    pipa_sensors_stage_req = stage;
    if (stage == 0u) return;

    if (!mapRegion(SENS_TLMM_BASE + SENS_TILE_NORTH, 0x80000ULL, gSens.tlmmNorth)) {
        pipa_sensors_error = -1;
        updateSensorsRow("map-north-fail");
        return;
    }
    gSens.mapMask |= (1u << 0);
    if (mapRegion(SENS_TLMM_BASE + SENS_TILE_WEST, 0x90000ULL, gSens.tlmmWest)) gSens.mapMask |= (1u << 1);
    if (mapRegion(SENS_SLPI_BASE, SENS_SLPI_SIZE, gSens.slpi)) gSens.mapMask |= (1u << 2);
    if (mapRegion(SENS_IPCC_BASE, SENS_IPCC_SIZE, gSens.ipcc)) gSens.mapMask |= (1u << 3);

    // Stage 1: read-only snapshot of Hall GPIOs + SLPI/IPCC mappings.
    uint32_t lidIo   = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + 4u);
    uint32_t folioIo = rd32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + 4u);
    gSens.lidClosed   = sens_hall_is_closed(lidIo);
    gSens.folioClosed = sens_hall_is_closed(folioIo);
    pipa_hall_lid_closed   = static_cast<uint32_t>(gSens.lidClosed);
    pipa_hall_folio_closed = static_cast<uint32_t>(gSens.folioClosed);
    if (gSens.tlmmWest.va) {
        uint32_t p3 = rd32(gSens.tlmmWest.va, SENS_GPIO_HALL_PEN_3 * SENS_GPIO_STRIDE + 4u) & 1u;
        uint32_t p4 = rd32(gSens.tlmmWest.va, SENS_GPIO_HALL_PEN_4 * SENS_GPIO_STRIDE + 4u) & 1u;
        gSens.penHallRaw = p3 | (p4 << 1);
    }
    IOLog("PipaSensors: stage1 lid=%u folio=%u pen=%x map=%x (IMU/ALS behind SLPI PAS %u)\n",
          pipa_hall_lid_closed, pipa_hall_folio_closed, gSens.penHallRaw, gSens.mapMask, SENS_SLPI_PAS_ID);
    pipa_sensors_stage_done = 1u;
    updateSensorsRow("snap");
    if (stage < 2u) return;

    // Stage 2: configure Hall lid/folio pins as pull-up inputs + dual-edge TLMM IRQ wake (Linux 0052 parity).
    uint32_t inCfg = sens_pin_input_pullup();
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE, inCfg);
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE, inCfg);
    uint32_t intrCfg = sens_tlmm_intr_cfg_both_edges();
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF, 0u);
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + SENS_GPIO_INTR_STATUS_OFF, 0u);
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_LID * SENS_GPIO_STRIDE + SENS_GPIO_INTR_CFG_OFF, intrCfg);
    wr32(gSens.tlmmNorth.va, SENS_GPIO_HALL_FOLIO * SENS_GPIO_STRIDE + SENS_GPIO_INTR_CFG_OFF, intrCfg);
    uint32_t touchArg = 1u;
    uint32_t touchIrqArg = 1u;
    (void)PE_parse_boot_argn("pipa-touch", &touchArg, sizeof touchArg);
    (void)PE_parse_boot_argn("pipa-touch-irq", &touchIrqArg, sizeof touchIrqArg);
    const bool touchOwnsTlmmIrq = ((touchArg & 0xffu) != 0u) && (touchIrqArg != 0u);
    if (touchOwnsTlmmIrq) {
        // TouchProbe owns INTID 240 exclusively and fans out to pipa_sensors_on_tlmm_irq().
        gSens.hallIrqAttached = true;
        IOLog("PipaSensors: deferring INTID %u to TouchProbe (shared via TouchProbe)\n",
              SENS_TLMM_SUMMARY_INTID);
    } else if (&armcpu_spi_attach != nullptr) {
        uint32_t rb = 0;
        uint64_t router = 0;
        IOReturn irc = armcpu_spi_attach(SENS_TLMM_SUMMARY_INTID, false, hallTlmmSpiHandler, nullptr, &rb, &router);
        // kIOReturnExclusiveAccess means TouchProbe owns INTID 240 and fans out to pipa_sensors_on_tlmm_irq().
        if (irc == kIOReturnSuccess || irc == kIOReturnExclusiveAccess) {
            gSens.hallIrqAttached = true;
            if (irc == kIOReturnSuccess && &armcpu_spi_mask != nullptr) {
                (void)armcpu_spi_mask(SENS_TLMM_SUMMARY_INTID, false);
            } else if (irc == kIOReturnExclusiveAccess) {
                IOLog("PipaSensors: INTID %u already owned (shared via TouchProbe)\n",
                      SENS_TLMM_SUMMARY_INTID);
            }
        }
    }
    if (gSens.ipcc.va) {
        wr32(gSens.ipcc.va, QCOM_IPCC_RECV_ENABLE, sens_ipcc_send_word(SENS_IPCC_CLIENT_SLPI, QCOM_IPCC_SIGNAL_GLINK_QMP));
        wr32(gSens.ipcc.va, QCOM_IPCC_RECV_ENABLE, sens_ipcc_send_word(SENS_IPCC_CLIENT_SLPI, QCOM_IPCC_SIGNAL_SMP2P));
        gSens.slpiIpccArmed = true;
        sens_slpi_glink_init(&gSlpiGlink, 1);
    }
    if (&pipa_addon_firmware != nullptr) {
        size_t fwSz = 0;
        if (pipa_addon_firmware("slpi.mbn", &fwSz) != nullptr && fwSz > 0) {
            gSens.slpiFwPresent = true;
            gSens.slpiFwBytes = static_cast<uint32_t>(fwSz);
        }
    }
    thread_t th = nullptr;
    if (kernel_thread_start(hallPollThread, nullptr, &th) == kIOReturnSuccess) {
        thread_deallocate(th);
    } else {
        pipa_sensors_error = -10;
        updateSensorsRow("thread-fail");
        return;
    }
    pipa_sensors_stage_done = 2u;
    updateSensorsRow("hall-poll");
    if (stage < 3u) return;

    // Stage 3: publish IOKit PipaSensors service (run macOS 27 static init if present, then guard OSMetaClass registration).
#ifdef PIPA_SENSORS_HAVE_MACOS27_ABI
    void *modHandle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (modHandle) {
        pipa_sensors_static_init();
        (void)OSMetaClass::postModLoad(modHandle);
    }
#endif
    const OSSymbol *sensName = OSSymbol::withCStringNoCopy("PipaSensors");
    const OSMetaClass *sensMeta = sensName ? OSMetaClass::getMetaClassWithName(sensName) : nullptr;
    if (sensName) sensName->release();
    if (!sensMeta) {
        pipa_sensors_error = -41;
        updateSensorsRow("meta-missing");
        return;
    }
    PipaSensors *svc = new PipaSensors;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gSensSvc = svc;
        gSensSvc->publishTelemetry();
        pipa_sensors_stage_done = 3u;
        updateSensorsRow("published");
    } else {
        if (svc) svc->release();
        pipa_sensors_error = -40;
        updateSensorsRow("iokit-fail");
    }
}

extern "C" void pipa_sleep_notify_interactive(uint32_t hold_entries) {
    __atomic_store_n(&gSleep.interactiveHold, hold_entries, __ATOMIC_RELAXED);
}

extern "C" int pipa_sleep_enter_cpu_idle(unsigned cpu_id, uint32_t expected_idle_us, int allow_cluster) {
    if (pipa_sleep_stage_done < 2u || cpu_id >= SM8250_CPU_COUNT) return PSCI_RET_NOT_SUPPORTED;

    int interactiveHint = 0;
    uint32_t hold = __atomic_load_n(&gSleep.interactiveHold, __ATOMIC_RELAXED);
    while (hold > 0u) {
        if (__atomic_compare_exchange_n(&gSleep.interactiveHold, &hold, hold - 1u,
                                        true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            interactiveHint = 1;
            break;
        }
    }

    uint32_t prevSuppressed = gSleep.gov[cpu_id].cluster_suppressed;
    struct psci_idle_decision dec = {};
    psci_gov_select_sm8250_idle(cpu_id, expected_idle_us,
                                gSleep.powerdownAllowed ? 1 : 0, allow_cluster,
                                gSleep.perfMode ? PSCI_IDLE_PROFILE_PERF : PSCI_IDLE_PROFILE_BALANCED,
                                interactiveHint, &gSleep.gov[cpu_id], &dec);

    __atomic_fetch_add(&pipa_sleep_idle_entries, 1u, __ATOMIC_RELAXED);
    if (gSleep.gov[cpu_id].cluster_suppressed != prevSuppressed) {
        __atomic_fetch_add(&pipa_sleep_cluster_suppressed, 1u, __ATOMIC_RELAXED);
    }
    if (dec.is_cluster) {
        __atomic_fetch_add(&pipa_sleep_cluster_picks, 1u, __ATOMIC_RELAXED);
    } else if (dec.is_powerdown) {
        __atomic_fetch_add(&pipa_sleep_shallow_picks, 1u, __ATOMIC_RELAXED);
    }

    if (!dec.is_powerdown) {
        // Shallow WFI standby (retention, no warm-boot entry point needed).
#if defined(__aarch64__)
        __asm__ volatile("dsb sy; wfi" ::: "memory");
#endif
        return PSCI_RET_SUCCESS;
    }
    // Deep CPU/cluster power-collapse (0x40000004 / 0x4100c244) is strictly gated behind a verified
    // non-zero, 4-byte-aligned physical warm-resume entry point; otherwise stay in safe PSCI retention standby.
    uint64_t warmPa = __atomic_load_n(&gWarmResumePa, __ATOMIC_ACQUIRE);
    uint32_t safeState = psci_select_safe_suspend_state(dec.power_state,
                                                        gSleep.powerdownAllowed ? 1 : 0,
                                                        warmPa);
    uint64_t entryArg = psci_ext_is_powerdown(safeState) ? warmPa : 0ULL;
    int64_t r = psciSmc(PSCI_FN64_CPU_SUSPEND, safeState, entryArg, 0);
    return static_cast<int>(r);
}

extern "C" __attribute__((minsize)) void pipa_sleep_probe(void) {
    static int started = 0;
    if (started) return;
    started = 1;

    sleep_wakeup_init(&gWakeStats, SLEEP_WAKE_DEFAULT_MASK);
    sleep_hooks_init(&gHooks);

    uint32_t rawStage = 0u, extraArg = 0u;
    int hasExplicit = PE_parse_boot_argn("pipa-sleep", &rawStage, sizeof rawStage) != 0;
    PE_parse_boot_argn("pipa-extra", &extraArg, sizeof extraArg);
    uint32_t stage = pipa_extra_resolve_stage(PIPA_EXTRA_SLEEP, hasExplicit, rawStage, extraArg);
    pipa_sleep_stage_req = stage;
    if (stage == 0u) return;

    // Strictly opt-in low-latency idle governor (`pipa-sleep-perf=1`, or `pipa-perf=1` unless explicitly overridden).
    uint32_t sleepPerf = 0u;
    uint32_t globalPerf = 0u;
    bool haveSleepPerf = (PE_parse_boot_argn("pipa-sleep-perf", &sleepPerf, sizeof sleepPerf) != 0);
    PE_parse_boot_argn("pipa-perf", &globalPerf, sizeof globalPerf);
    gSleep.perfMode = haveSleepPerf ? (sleepPerf != 0u) : (globalPerf != 0u);
    pipa_sleep_perf_mode = gSleep.perfMode ? 1u : 0u;
    for (unsigned c = 0u; c < SM8250_CPU_COUNT; ++c) {
        psci_gov_init(&gSleep.gov[c]);
    }

    // Stage 1: read-only PSCI 1.0 SMC version & features probe + rpmh-stats SRAM snapshot.
    int64_t ver = psciSmc(PSCI_FN_VERSION, 0, 0, 0);
    if (ver < 0) {
        pipa_sleep_error = static_cast<int>(ver);
        updateSleepRow("psci-fail");
        return;
    }
    gSleep.psciVer = static_cast<uint32_t>(ver);
    pipa_psci_version = gSleep.psciVer;

    static const uint32_t kQueryFns[5] = {
        PSCI_FN64_CPU_SUSPEND,
        PSCI_FN64_SYSTEM_SUSPEND,
        PSCI_FN_SET_SUSPEND_MODE,
        PSCI_FN64_STAT_RESIDENCY,
        PSCI_FN64_STAT_COUNT,
    };
    uint32_t fmask = 0u;
    for (unsigned i = 0; i < 5u; ++i) {
        if (psciSmc(PSCI_FN_FEATURES, kQueryFns[i], 0, 0) >= 0) {
            fmask |= (1u << i);
        }
    }
    gSleep.featMask = fmask;
    pipa_psci_features_mask = fmask;

    if (mapRegion(SLEEP_RPMH_STATS_BASE, SLEEP_RPMH_STATS_SIZE, gSleep.rpmhStats)) {
        readRpmhStats();
    }
    (void)mapRegion(SLEEP_AOSS_QMP_BASE, SLEEP_AOSS_QMP_SIZE, gSleep.aossQmp);

    IOLog("PipaSleep: stage1 PSCI %u.%u feat=0x%x aosd=%u(%llu us) cxsd=%u(%llu us)\n",
          psci_version_major(gSleep.psciVer), psci_version_minor(gSleep.psciVer), fmask,
          gSleep.haveAosd ? gSleep.aosd.count : 0u, gSleep.haveAosd ? gSleep.aosd.accumulated_us : 0ULL,
          gSleep.haveCxsd ? gSleep.cxsd.count : 0u, gSleep.haveCxsd ? gSleep.cxsd.accumulated_us : 0ULL);
    pipa_sleep_stage_done = 1u;
    updateSleepRow("snap");
    if (stage < 2u) return;

    // Stage 2 / 3: enable shallow standby (stage 2) or power-collapse policy (stage 3) and publish IOKit PipaSleep.
    gSleep.powerdownAllowed = (stage >= 3u) && ((fmask & (1u << 0)) != 0u);
    const OSSymbol *sleepName = OSSymbol::withCStringNoCopy("PipaSleep");
    const OSMetaClass *sleepMeta = sleepName ? OSMetaClass::getMetaClassWithName(sleepName) : nullptr;
    if (sleepName) sleepName->release();
    if (!sleepMeta) {
        pipa_sleep_error = -41;
        updateSleepRow("meta-missing");
        return;
    }
    PipaSleep *svc = new PipaSleep;
    IOService *parent = IOService::getResourceService();
    if (svc && parent && svc->init() && svc->attach(parent) && svc->start(parent)) {
        gSleepSvc = svc;
        gSleepSvc->publishTelemetry();
        pipa_sleep_stage_done = (stage >= 3u) ? 3u : 2u;
        updateSleepRow(gSleep.powerdownAllowed ? "pc-policy" : "wfi-standby");
    } else {
        if (svc) svc->release();
        pipa_sleep_error = -40;
        updateSleepRow("iokit-fail");
    }
}

extern "C" __attribute__((minsize))
int pipa_sleep_register_hook(enum sleep_subsys_id id, const char *name,
                             sleep_hook_fn suspend, sleep_hook_fn resume, void *ctx) {
    int rc = sleep_hooks_register(&gHooks, id, name, suspend, resume, ctx);
    if (rc == 0 && gSleepSvc) gSleepSvc->publishTelemetry();
    return rc;
}

extern "C" __attribute__((minsize))
void pipa_sleep_set_warm_resume_pa(uint64_t phys_addr) {
    __atomic_store_n(&gWarmResumePa, (phys_addr & 3ULL) == 0ULL ? phys_addr : 0ULL, __ATOMIC_RELEASE);
    if (gSleepSvc) gSleepSvc->publishTelemetry();
}

extern "C" __attribute__((minsize))
void pipa_sleep_record_wakeup(uint32_t wake_src) {
    (void)sleep_wakeup_record(&gWakeStats, wake_src);
    if (gSleepSvc) gSleepSvc->publishTelemetry();
}

extern "C" __attribute__((minsize))
int pipa_sleep_prepare_suspend(void) {
    readRpmhStats();
    gHaveAosdBefore = gSleep.haveAosd;
    gHaveCxsdBefore = gSleep.haveCxsd;
    if (gHaveAosdBefore) gAosdBefore = gSleep.aosd;
    if (gHaveCxsdBefore) gCxsdBefore = gSleep.cxsd;

    int rc = sleep_hooks_suspend_all(&gHooks);
    if (rc != 0) {
        (void)sleep_hooks_resume_all(&gHooks);
        return rc;
    }
    return 0;
}

extern "C" __attribute__((minsize))
int pipa_sleep_complete_resume(uint32_t wake_src) {
    int rc = sleep_hooks_resume_all(&gHooks);
    readRpmhStats();
    if (gHaveAosdBefore && gSleep.haveAosd) {
        (void)sleep_rpmh_stat_delta(&gAosdBefore, &gSleep.aosd, &gAosdDelta);
    }
    if (gHaveCxsdBefore && gSleep.haveCxsd) {
        (void)sleep_rpmh_stat_delta(&gCxsdBefore, &gSleep.cxsd, &gCxsdDelta);
    }
    if (wake_src != SLEEP_WAKE_NONE) {
        (void)sleep_wakeup_record(&gWakeStats, wake_src);
    }
    if (gSleepSvc) gSleepSvc->publishTelemetry();
    updateSleepRow("resume");
    return rc;
}

static struct sens_imu_als_sample gLiveImuAls = {};

extern "C" int pipa_sensors_on_tlmm_irq(void) {
    return hallCheckTlmmIrq();
}

extern "C" __attribute__((minsize))
int pipa_sensors_slpi_subscribe(uint8_t sensor_type, uint16_t rate_hz) {
    uint8_t req[32];
    size_t n = sens_slpi_build_subscribe_req(&gSlpiGlink, sensor_type, rate_hz, req, sizeof req);
    if (n == 0u) return -1;
    if (gSens.ipcc.va) {
        wr32(gSens.ipcc.va, SENS_IPCC_SEND_DATA_OFF,
             sens_ipcc_send_word(SENS_IPCC_CLIENT_SLPI, QCOM_IPCC_SIGNAL_GLINK_QMP));
    }
    return 0;
}

extern "C" int pipa_sensors_feed_qmi_ind(const uint8_t *pkt, size_t len) {
    const uint8_t *pb = nullptr;
    size_t pbLen = 0;
    int rc = sens_qmi_parse_ind(pkt, len, &pb, &pbLen);
    if (rc != 0) {
        gSlpiGlink.rx_errors++;
        return rc;
    }
    uint8_t kind = 0u;
    rc = sens_decode_slpi_sample_kind(pb, pbLen, &gLiveImuAls, &kind);
    if (rc != 0) {
        gSlpiGlink.rx_errors++;
        return rc;
    }
    gSlpiGlink.rx_inds++;
    gSlpiGlink.slpi_live = 1u;
    if (kind == 3u) {
        pipa_als_update_lux(pipa_als_lux_to_mlux(gLiveImuAls.als_lux));
    }
    if (gSensSvc) {
        gSensSvc->setProperty("SlpiLive", true);
        if (kind == 1u) {
            gSensSvc->setProperty("AccelXMg", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.accel_mg[0])), 32);
            gSensSvc->setProperty("AccelYMg", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.accel_mg[1])), 32);
            gSensSvc->setProperty("AccelZMg", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.accel_mg[2])), 32);
            gSensSvc->setProperty("Orientation", static_cast<unsigned long long>(gLiveImuAls.orient), 32);
        } else if (kind == 2u) {
            gSensSvc->setProperty("GyroXMdps", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.gyro_mdps[0])), 32);
            gSensSvc->setProperty("GyroYMdps", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.gyro_mdps[1])), 32);
            gSensSvc->setProperty("GyroZMdps", static_cast<unsigned long long>(static_cast<int64_t>(gLiveImuAls.gyro_mdps[2])), 32);
        } else if (kind == 3u) {
            gSensSvc->setProperty("AmbientLightLux", static_cast<unsigned long long>(gLiveImuAls.als_lux), 32);
        }
        gSensSvc->setProperty("ImuSeq", static_cast<unsigned long long>(gLiveImuAls.seq), 32);
    }
    return 0;
}
