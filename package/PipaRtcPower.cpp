// SPDX-License-Identifier: BSD-2-Clause-Patent
// PM8150 SPMI RTC + PSCI 1.0 clean shutdown/reboot driver for Xiaomi Pad 6 (pipa, SM8250-AC).
//
// Boot arguments (default ON — zero extra board.toml bytes required):
//   pipa-rtcpower=<0|1>   0 = disabled; 1 = probe PM8150 RTC + install PSCI halt/restart (default)
//   pipa-psci-power=<0|1> 0 = read-only RTC (do not install PE_halt_restart hook); 1 = install (default)
#include "PipaRtcPower.h"
#include "RtcPowerBoard.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <pexpert/pexpert.h>
#include <libkern/OSAtomic.h>

extern "C" {
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern int (*PE_halt_restart)(unsigned int type);
}

char native_rtcpower_row[160];
volatile uint32_t native_rtcpower_epoch = 0;
volatile int native_rtcpower_error = 0;

namespace {

volatile uint32_t *gSpmiCore = nullptr;
volatile uint32_t *gSpmiCnfg = nullptr;
volatile uint32_t *gRtcObs = nullptr;
volatile uint32_t *gSdam2Obs = nullptr;
volatile uint32_t *gSdam2Chnl = nullptr;
volatile uint32_t *gAlarmObs = nullptr;
volatile uint32_t *gAlarmChnl = nullptr;
uint32_t gSdamRtcOffset = 0u;
uint32_t gApidCount = 0;
int gHasReset2 = 0;
int gHasSystemOff = 0;
int gHasSystemReset = 0;
int (*gPrevHaltRestart)(unsigned int) = nullptr;

inline int64_t psciSmc(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                     :
                     : "x4", "x5", "x6", "x7", "memory");
    return static_cast<int64_t>(x0);
}

__attribute__((minsize))
volatile uint32_t *mapPageOffset(uint64_t phys) {
    uint64_t page = phys & ~0xFFFULL;
    uint64_t off = phys & 0xFFFULL;
    vm_offset_t va = ml_io_map(static_cast<vm_offset_t>(page), 0x1000);
    if (!va) return nullptr;
    return reinterpret_cast<volatile uint32_t *>(va + off);
}

__attribute__((minsize))
int spmiFindApid(uint16_t ppid) {
    if (!gSpmiCore || !gSpmiCnfg) return -1;
    int found = -1;
    for (uint32_t i = 0; i < gApidCount; ++i) {
        uint32_t entry = gSpmiCore[(RTCP_SPMI_APID_MAP + 4u * i) / 4u];
        if (((entry >> 8) & 0xFFFU) != ppid) continue;
        if (found < 0 || (gSpmiCnfg[(RTCP_SPMI_CNFG_OWNER + 4u * i) / 4u] & 7u) == 0u) {
            found = static_cast<int>(i);
        }
    }
    return found;
}

__attribute__((minsize))
int spmiApidOwnedByEe0(int apid) {
    if (!gSpmiCnfg || apid < 0 || static_cast<uint32_t>(apid) >= gApidCount) return 0;
    return (gSpmiCnfg[(RTCP_SPMI_CNFG_OWNER + 4u * static_cast<uint32_t>(apid)) / 4u] & 7u) == 0u ? 1 : 0;
}

int spmiReadByte(volatile uint32_t *obs, uint8_t reg, uint8_t *outVal) {
    if (!obs || !outVal) return -1;
    obs[RTCP_SPMI_CMD / 4u] = (1u << 27) | (static_cast<uint32_t>(reg) << 4);
    for (uint32_t poll = 0; poll < 50000u; ++poll) {
        uint32_t st = obs[RTCP_SPMI_STATUS / 4u];
        if (st & 1u) {
            if (st & 0xFF00u) return -2;
            *outVal = static_cast<uint8_t>(obs[RTCP_SPMI_RDATA0 / 4u] & 0xFFu);
            return 0;
        }
    }
    return -3;
}

__attribute__((minsize))
int spmiWriteByte(volatile uint32_t *chnl, uint8_t reg, uint8_t val) {
    if (!chnl) return -1;
    chnl[RTCP_SPMI_WDATA0 / 4u] = val;
    chnl[RTCP_SPMI_CMD / 4u] = static_cast<uint32_t>(reg) << 4;
    for (uint32_t poll = 0; poll < 50000u; ++poll) {
        uint32_t st = chnl[RTCP_SPMI_STATUS / 4u];
        if (st & 1u) {
            if (st & 0xFF00u) return -2;
            return 0;
        }
    }
    return -3;
}

int spmiReadU32(volatile uint32_t *obs, uint8_t baseReg, uint32_t *outVal) {
    uint8_t b[4] = {};
    for (uint8_t i = 0; i < 4u; ++i) {
        int rc = spmiReadByte(obs, static_cast<uint8_t>(baseReg + i), &b[i]);
        if (rc != 0) return rc;
    }
    *outVal = rtcp_decode_u32_le(b);
    return 0;
}

__attribute__((minsize))
int spmiWriteU32(volatile uint32_t *chnl, uint8_t baseReg, uint32_t val) {
    uint8_t b[4] = {};
    rtcp_encode_u32_le(val, b);
    for (uint8_t i = 0; i < 4u; ++i) {
        int rc = spmiWriteByte(chnl, static_cast<uint8_t>(baseReg + i), b[i]);
        if (rc != 0) return rc;
    }
    return 0;
}

// Write and readback-verify PM8150 SDAM2 `rtc_offset@bc` (4 bytes LE) so wall-clock updates persist across reboots.
__attribute__((minsize))
int rtc_sdam2_write_offset(uint32_t rawRtc, uint32_t newOffset) {
    if (!gSdam2Chnl || !gSdam2Obs) return -1;
    if (!rtcp_validate_sdam2_write(rawRtc, newOffset)) return -2;
    int rc = spmiWriteU32(gSdam2Chnl, RTCP_SDAM2_RTC_OFFSET_REG, newOffset);
    if (rc != 0) return rc;
    uint32_t readback = 0u;
    rc = spmiReadU32(gSdam2Obs, RTCP_SDAM2_RTC_OFFSET_REG, &readback);
    if (rc != 0) return rc;
    if (readback != newOffset) return -4;
    gSdamRtcOffset = newOffset;
    return 0;
}

__attribute__((minsize))
int pipaPsciHaltRestart(unsigned int type) {
    uint32_t fn = rtcp_select_halt_fn(type, gHasReset2);
    if (fn == RTCP_PSCI_SYSTEM_OFF && gHasSystemOff) {
        IOLog("PipaRtcPower: PSCI SYSTEM_OFF (type=%u)\n", type);
        (void)psciSmc(RTCP_PSCI_SYSTEM_OFF, 0, 0, 0);
    } else if (fn == RTCP_PSCI_SYSTEM_RESET2_64 && gHasReset2) {
        IOLog("PipaRtcPower: PSCI SYSTEM_RESET2 warm/cold (type=%u)\n", type);
        (void)psciSmc(RTCP_PSCI_SYSTEM_RESET2_64, 0, 0, 0);
        if (gHasSystemReset) (void)psciSmc(RTCP_PSCI_SYSTEM_RESET, 0, 0, 0);
    } else if (fn == RTCP_PSCI_SYSTEM_RESET && gHasSystemReset) {
        IOLog("PipaRtcPower: PSCI SYSTEM_RESET (type=%u)\n", type);
        (void)psciSmc(RTCP_PSCI_SYSTEM_RESET, 0, 0, 0);
    }
    if (gPrevHaltRestart) return gPrevHaltRestart(type);
    return -1;
}

__attribute__((minsize))
void publishTelemetry(uint32_t epoch, int rtcEn, const char *note) {
    snprintf(native_rtcpower_row, sizeof(native_rtcpower_row),
             "RTCP ep=%u en=%d sdam=%d alm=%d psci=off:%d/rst:%d/rst2:%d err=%d %s",
             epoch, rtcEn, gSdam2Chnl ? 2 : (gSdam2Obs ? 1 : 0),
             gAlarmChnl ? 2 : (gAlarmObs ? 1 : 0),
             gHasSystemOff, gHasSystemReset, gHasReset2,
             native_rtcpower_error, note ? note : "");
    IOService *root = IOService::getPlatform();
    if (!root) return;
    IOService *svc = OSTypeAlloc(IOService);
    if (!svc) return;
    if (svc->init()) {
        svc->setName("PipaRtcPower");
        svc->setProperty("RtcEpochSec", static_cast<unsigned long long>(epoch), 32);
        svc->setProperty("RtcEnabled", rtcEn ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("Sdam2Writable", gSdam2Chnl ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("RtcAlarmPresent", gAlarmObs ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("PsciSystemOffSupported", gHasSystemOff ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("PsciSystemResetSupported", gHasSystemReset ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("PsciSystemReset2Supported", gHasReset2 ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("Status", native_rtcpower_row);
        if (svc->attach(root)) svc->registerService();
    }
    svc->release();
}

}  // namespace

extern "C" int pipa_rtc_read_epoch(uint32_t *out_sec) {
    if (!out_sec || !gRtcObs) return -1;
    uint32_t a = 0, b = 0;
    for (unsigned tries = 0; tries < 4u; ++tries) {
        int rc = spmiReadU32(gRtcObs, RTCP_RTC_READ_DATA0, &a);
        if (rc != 0) return rc;
        rc = spmiReadU32(gRtcObs, RTCP_RTC_READ_DATA0, &b);
        if (rc != 0) return rc;
        if (rtcp_stable_read_match(a, b)) {
            uint32_t eff = rtcp_effective_epoch(b, gSdamRtcOffset);
            *out_sec = eff;
            native_rtcpower_epoch = eff;
            return 0;
        }
    }
    return -4;
}

extern "C" __attribute__((minsize)) int pipa_rtc_set_epoch(uint32_t epoch_sec) {
    if (!gRtcObs || !gSdam2Chnl || !gSdam2Obs) return -1;
    uint32_t rawRtc = 0u;
    int rc = spmiReadU32(gRtcObs, RTCP_RTC_READ_DATA0, &rawRtc);
    if (rc != 0) return rc;
    uint32_t newOff = 0u;
    if (rtcp_compute_sdam2_offset(rawRtc, epoch_sec, &newOff) != 0) return -2;
    rc = rtc_sdam2_write_offset(rawRtc, newOff);
    if (rc == 0) native_rtcpower_epoch = rtcp_effective_epoch(rawRtc, newOff);
    return rc;
}

extern "C" __attribute__((minsize)) int pipa_rtc_alarm_program(uint32_t alarm_epoch_sec) {
    if (!gAlarmChnl || !gAlarmObs || !rtcp_epoch_plausible(alarm_epoch_sec)) return -1;
    // Convert desired Unix epoch back to raw PM8150 RTC counter space using SDAM2 offset.
    uint32_t rawAlarm = alarm_epoch_sec - gSdamRtcOffset;
    int rc = spmiWriteByte(gAlarmChnl, RTCP_RTC_ALARM_CTRL, 0u);
    if (rc != 0) return rc;
    rc = spmiWriteU32(gAlarmChnl, RTCP_RTC_ALARM_DATA0, rawAlarm);
    if (rc != 0) return rc;
    return spmiWriteByte(gAlarmChnl, RTCP_RTC_ALARM_CTRL, RTCP_RTC_ALARM_CTRL_ENABLE);
}

extern "C" __attribute__((minsize)) void pipa_rtcpower_probe(void) {
    unsigned explicitVal = 1u;
    int hasExplicit = (PE_parse_boot_argn("pipa-rtcpower", &explicitVal, sizeof(explicitVal)) != 0);
    if (!rtcp_default_enabled(hasExplicit, explicitVal)) return;

    // 1. Probe PSCI 1.0 shutdown/reset features via SMC.
    int64_t ver = psciSmc(RTCP_PSCI_VERSION, 0, 0, 0);
    if (ver >= 0x00010000LL) {
        gHasSystemOff = (psciSmc(RTCP_PSCI_FEATURES, RTCP_PSCI_SYSTEM_OFF, 0, 0) >= 0) ? 1 : 0;
        gHasSystemReset = (psciSmc(RTCP_PSCI_FEATURES, RTCP_PSCI_SYSTEM_RESET, 0, 0) >= 0) ? 1 : 0;
        gHasReset2 = (psciSmc(RTCP_PSCI_FEATURES, RTCP_PSCI_SYSTEM_RESET2_64, 0, 0) >= 0) ? 1 : 0;
    }

    unsigned psciPower = 1u;
    PE_parse_boot_argn("pipa-psci-power", &psciPower, sizeof(psciPower));
    if (psciPower && (gHasSystemOff || gHasSystemReset)) {
        gPrevHaltRestart = PE_halt_restart;
        PE_halt_restart = pipaPsciHaltRestart;
    }

    // 2. Map SM8250 SPMI PMIC Arbiter and locate PM8150 RTC_RW (USID 0, PPID 0x0060).
    gSpmiCore = reinterpret_cast<volatile uint32_t *>(ml_io_map(RTCP_SPMI_CORE, 0x2000));
    gSpmiCnfg = reinterpret_cast<volatile uint32_t *>(ml_io_map(RTCP_SPMI_CNFG, 0x1000));
    if (!gSpmiCore || !gSpmiCnfg) {
        native_rtcpower_error = -10;
        publishTelemetry(0, 0, "spmi-map-fail");
        return;
    }
    uint32_t hwVer = gSpmiCore[0];
    gApidCount = (hwVer >= 0x50000000u && hwVer < 0x70000000u) ? RTCP_SPMI_MAX_APIDS : 0u;
    int apid = spmiFindApid(RTCP_PM8150_RTC_PPID);
    if (apid < 0) {
        native_rtcpower_error = -11;
        publishTelemetry(0, 0, "rtc-apid-miss");
        return;
    }
    gRtcObs = mapPageOffset(RTCP_SPMI_OBSRVR + RTCP_SPMI_OBS_STRIDE * static_cast<uint64_t>(apid));
    if (!gRtcObs) {
        native_rtcpower_error = -12;
        publishTelemetry(0, 0, "rtc-obs-fail");
        return;
    }

    uint8_t ctrl = 0;
    int rtcEn = (spmiReadByte(gRtcObs, RTCP_RTC_CTRL, &ctrl) == 0 && (ctrl & RTCP_RTC_CTRL_ENABLE)) ? 1 : 0;

    // 2b. PM8150 SDAM2 rtc_offset@bc (read/write channel only when owned by EE 0; linux-pipa-patches 0205).
    int sdamApid = spmiFindApid(RTCP_PM8150_SDAM2_PPID);
    if (sdamApid >= 0) {
        gSdam2Obs = mapPageOffset(RTCP_SPMI_OBSRVR + RTCP_SPMI_OBS_STRIDE * static_cast<uint64_t>(sdamApid));
        if (spmiApidOwnedByEe0(sdamApid)) {
            gSdam2Chnl = mapPageOffset(RTCP_SPMI_CHNLS + RTCP_SPMI_CHNL_STRIDE * static_cast<uint64_t>(sdamApid));
        }
        if (gSdam2Obs) {
            uint32_t off = 0u;
            if (spmiReadU32(gSdam2Obs, RTCP_SDAM2_RTC_OFFSET_REG, &off) == 0) {
                gSdamRtcOffset = off;
            }
        }
    }

    // 2c. Optional PM8150 RTC_ALARM (PPID 0x0061, pm8941_rtc_regs).
    int almApid = spmiFindApid(RTCP_PM8150_RTC_ALARM_PPID);
    if (almApid >= 0) {
        gAlarmObs = mapPageOffset(RTCP_SPMI_OBSRVR + RTCP_SPMI_OBS_STRIDE * static_cast<uint64_t>(almApid));
        if (spmiApidOwnedByEe0(almApid)) {
            gAlarmChnl = mapPageOffset(RTCP_SPMI_CHNLS + RTCP_SPMI_CHNL_STRIDE * static_cast<uint64_t>(almApid));
        }
    }

    uint32_t epoch = 0;
    int rc = pipa_rtc_read_epoch(&epoch);
    if (rc != 0) {
        native_rtcpower_error = rc;
        publishTelemetry(0, rtcEn, "rtc-read-fail");
        return;
    }

    const char *note = rtcp_epoch_plausible(epoch)
        ? (gSdamRtcOffset ? "ok+sdam2" : "ok")
        : "epoch-uninitialized";
    publishTelemetry(epoch, rtcEn, note);
    IOLog("PipaRtcPower: %s\n", native_rtcpower_row);
}
