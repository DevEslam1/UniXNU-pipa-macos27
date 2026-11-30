// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure-C11 StatusBar & NativeBattery (IOPMPowerSource) telemetry/layout policy for Xiaomi Pad 6 (pipa).
//
// Wires Darwin's status bar (UIKit _UIStatusBarVisualProvider_* & Darwin 27 StatusKitUI
// STUIStatusBarVisualProvider_*) and battery indicator directly to NativeBattery's IOPMPowerSource
// properties (`package/NativeBattery.cpp` / `NativeBatteryBoard.h`: CurrentCapacity, MaxCapacity,
// IsCharging, ExternalConnected, Voltage, InstantAmperage, Temperature, TimeRemaining, DesignCapacity=8840).
//
// Hardware note for Xiaomi Pad 6 (`pipa`):
//   pipa has a bezel-mounted front camera (NO display notch or hole-punch cutout), so default
//   `PIPA_STATUSBAR_DEFAULT_LEADING_SHIFT_PT` is 0.0 pt (preserving native layout unless overridden).
//
// Attribution:
//   Darwin 26/27 STUIStatusBarVisualProvider / _UIStatusBarVisualProvider leadingCenteringOffset &
//   IOPMPowerSource charger-family conventions informed by oosexgang/hakios-xnu-kernel
//   (components/statusbar/inject_statusbar.c & drivers/iokit/BoardBattery.cpp, APSL-2.0).
//   Clean-room BSD-2-Clause-Patent implementation.
#ifndef PIPA_USERLAND_STATUSBAR_CORE_H
#define PIPA_USERLAND_STATUSBAR_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PIPA_SB_IOPM_CLASS                  "IOPMPowerSource"
#define PIPA_SB_DESIGN_CAPACITY_MAH         8840u
#define PIPA_SB_TIME_UNKNOWN                0xFFFFu
#define PIPA_SB_DEFAULT_LEADING_SHIFT_PT    0.0
#define PIPA_SB_MAX_LEADING_SHIFT_PT        96.0

// Darwin IOPSKeysPrivate charger family codes (matching BoardBattery.cpp / IOKit USB sub-family).
#define PIPA_IOPS_FAMILY_USB_HOST           0xE0004000u // SDP
#define PIPA_IOPS_FAMILY_USB_DCP            0xE0004004u // Dedicated wall charger
#define PIPA_IOPS_FAMILY_USB_CDP            0xE0004005u // Charging downstream port
#define PIPA_IOPS_FAMILY_USB_UNKNOWN        0xE0004007u
#define PIPA_IOPS_FAMILY_USB_TYPEC          0xE0004009u // USB-C
#define PIPA_IOPS_FAMILY_USB_PD             0xE000400Au // USB Power Delivery (pipa 33W PD)

enum pipa_sb_batt_state {
    PIPA_SB_BATT_UNKNOWN       = 0,
    PIPA_SB_BATT_DISCHARGING   = 1,
    PIPA_SB_BATT_CHARGING      = 2,
    PIPA_SB_BATT_FULL          = 3,
    PIPA_SB_BATT_AC_NOT_CHG    = 4,
    PIPA_SB_BATT_LOW           = 5, // <= 20% discharging
    PIPA_SB_BATT_CRITICAL      = 6, // <= 5% discharging
};

// Snapshot of NativeBattery IOPMPowerSource telemetry read from IORegistry.
struct pipa_sb_battery_info {
    uint32_t current_capacity;   // 0..100 (or mAh if max_capacity > 100)
    uint32_t max_capacity;       // 100 (or design mAh)
    int32_t  voltage_mv;         // e.g. 4180 mV
    int32_t  current_ma;         // positive = charging, negative = discharging
    int32_t  temp_decidegc;      // e.g. 315 = 31.5 C
    uint32_t time_remaining_min; // minutes or 0xFFFF unknown
    uint8_t  battery_installed;
    uint8_t  external_connected;
    uint8_t  is_charging;
    uint8_t  fully_charged;
};

// Normalize IOPMPowerSource CurrentCapacity/MaxCapacity into 0..100%.
static inline uint32_t pipa_sb_battery_pct(const struct pipa_sb_battery_info *b) {
    if (!b || !b->battery_installed || b->max_capacity == 0u) return 0u;
    if (b->current_capacity >= b->max_capacity) return 100u;
    return (uint32_t)(((uint64_t)b->current_capacity * 100ULL + (b->max_capacity / 2u)) / b->max_capacity);
}

// Classify status-bar battery badge state from NativeBattery IOPMPowerSource snapshot.
static inline enum pipa_sb_batt_state pipa_sb_classify_battery(const struct pipa_sb_battery_info *b) {
    if (!b || !b->battery_installed) return PIPA_SB_BATT_UNKNOWN;
    uint32_t pct = pipa_sb_battery_pct(b);
    if (b->fully_charged || (b->external_connected && pct >= 100u)) return PIPA_SB_BATT_FULL;
    if (b->is_charging) return PIPA_SB_BATT_CHARGING;
    if (b->external_connected) return PIPA_SB_BATT_AC_NOT_CHG;
    if (pct <= 5u) return PIPA_SB_BATT_CRITICAL;
    if (pct <= 20u) return PIPA_SB_BATT_LOW;
    return PIPA_SB_BATT_DISCHARGING;
}

// Map Linux/QCOM USB supply type (1=SDP, 2=DCP, 3=CDP, 5=TypeC, 6..8=PD) to Darwin IOPSFamilyCode.
static inline uint32_t pipa_sb_usb_family_code(int usb_type) {
    switch (usb_type) {
    case 1: return PIPA_IOPS_FAMILY_USB_HOST;
    case 2: return PIPA_IOPS_FAMILY_USB_DCP;
    case 3: return PIPA_IOPS_FAMILY_USB_CDP;
    case 5: return PIPA_IOPS_FAMILY_USB_TYPEC;
    case 6:
    case 7:
    case 8: return PIPA_IOPS_FAMILY_USB_PD;
    default: return PIPA_IOPS_FAMILY_USB_UNKNOWN;
    }
}

// Format a compact status-bar telemetry string (e.g. "87% CHG 4.18V" or "14% LOW 3.72V").
static inline int pipa_sb_format_summary(const struct pipa_sb_battery_info *b, char *buf, size_t cap) {
    if (!b || !buf || cap < 16u) return -1;
    uint32_t pct = pipa_sb_battery_pct(b);
    enum pipa_sb_batt_state st = pipa_sb_classify_battery(b);
    const char *tag = "BAT";
    switch (st) {
    case PIPA_SB_BATT_CHARGING:    tag = "CHG";  break;
    case PIPA_SB_BATT_FULL:        tag = "FULL"; break;
    case PIPA_SB_BATT_AC_NOT_CHG:  tag = "AC";   break;
    case PIPA_SB_BATT_LOW:         tag = "LOW";  break;
    case PIPA_SB_BATT_CRITICAL:    tag = "CRIT"; break;
    case PIPA_SB_BATT_DISCHARGING: tag = "BAT";  break;
    default:                       tag = "NONE"; break;
    }
    int32_t mv = (b->voltage_mv < 0) ? 0 : b->voltage_mv;
    int32_t volts = mv / 1000;
    int32_t centivolts = (mv % 1000) / 10;
    return snprintf(buf, cap, "%u%% %s %d.%02dV", pct, tag, volts, centivolts);
}

// Clamp optional status-bar leading-offset shift (points) safely to [0.0, 96.0], rejecting NaN.
static inline double pipa_sb_clamp_leading_shift(double pt) {
    if (!(pt == pt) || pt <= 0.0) return 0.0;
    if (pt > PIPA_SB_MAX_LEADING_SHIFT_PT) return PIPA_SB_MAX_LEADING_SHIFT_PT;
    return pt;
}

// Apply status-bar leading offset once across superclass calls using a nesting depth counter.
static inline double pipa_sb_apply_offset_once(double base_offset, double shift_pt, int depth_after_dec) {
    return (depth_after_dec == 0) ? (base_offset + pipa_sb_clamp_leading_shift(shift_pt)) : base_offset;
}

// Darwin 17..27 UIKit & StatusKitUI visual provider class names that expose `leadingCenteringOffset`.
static const char *const kPipaStatusBarProviders[] = {
    "STUIStatusBarVisualProvider_FixedSplit",
    "STUIStatusBarVisualProvider_Split1080",
    "STUIStatusBarVisualProvider_Split1080_Wide",
    "STUIStatusBarVisualProvider_Split1125",
    "STUIStatusBarVisualProvider_Split1170_Wide",
    "STUIStatusBarVisualProvider_Split1284_Wide",
    "STUIStatusBarVisualProvider_Split828",
    "_UIStatusBarVisualProvider_FixedSplit",
    "_UIStatusBarVisualProvider_Split",
    "_UIStatusBarVisualProvider_Split1080",
    "_UIStatusBarVisualProvider_Split1080_Wide",
    "_UIStatusBarVisualProvider_Split1125",
    "_UIStatusBarVisualProvider_Split1170",
    "_UIStatusBarVisualProvider_Split1284",
};

#define PIPA_SB_PROVIDER_COUNT (sizeof(kPipaStatusBarProviders) / sizeof(kPipaStatusBarProviders[0]))

#ifdef __cplusplus
}
#endif

#endif // PIPA_USERLAND_STATUSBAR_CORE_H
