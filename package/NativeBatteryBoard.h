// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa's battery: the PM8150B's gen4 fuel gauge and SMB5 charger, and the pure decoding around them for NativeBattery.cpp;
// host-tested by NativeBatteryTests.c. Sources: the tablet's device tree (uefi-pipa Resources/DTBs/pipa.dts, qcom,pm8150b@2
// with qpnp,fg@4000..4300 and qcom,qpnp-smb5@1000..1700) and Linux's qpnp-fg-gen4.c, fg-reg.h, fg-memif.c, fg-util.c and
// smb5-lib.c, smb5-reg.h (LineageOS android_kernel_xiaomi_sm8250, lineage-20).
// SPMI PPID = (USID << 8) | (peripheral address >> 8); the gauge and the charger are both on PM8150B, USID 2.
//   SOC       0x240 fg-batt-soc   0x09 MSOC and 0x0A its copy: 0..255, 255 = full
//   VBATT     0x241 fg-batt-info  0xA0/0xA1 and 0xA6/0xA7 (copy): uV = raw * 122070 / 1000
//   IBATT     0x241 fg-batt-info  0xA2/0xA3 and 0xA8/0xA9 (copy): uA = sign15(raw) * 488281 / 1000
//   BATT_TEMP 0x241 fg-batt-info  0x50/0x51 (10-bit, 0.25 C) — the fallback; the gauge proper keeps it in SRAM word 328
//   stage     0x210 SMB5 CHGR    0x06 bits 2:0 (1 trickle, 2 pre, 3 full-on, 4 taper, 5 terminate, 7 disabled)
//   chg_en    0x210 SMB5 CHGR    0x42 bit 0
//   external  0x213 SMB5 USBIN   0x10 bit 4, VBUS present (smblib_get_prop_usb_present)
//   present   0x212 SMB5 BATIF   0x10 bits 5:4, battery terminal or therm/ID missing
//   wd config 0x216 SMB5 MISC    0x53 bark/bite timeouts, read only (nothing is petted)
#ifndef PIPA_NATIVE_BATTERY_BOARD_H
#define PIPA_NATIVE_BATTERY_BOARD_H
#include <stdint.h>

#define BAT_PPID_FG_SOC 0x240u
#define BAT_PPID_FG_INFO 0x241u
#define BAT_PPID_FG_RRADC 0x242u
#define BAT_PPID_FG_MEMIF 0x243u
#define BAT_PPID_SMB_CHGR 0x210u
#define BAT_PPID_SMB_DCDC 0x211u
#define BAT_PPID_SMB_BATIF 0x212u
#define BAT_PPID_SMB_USBIN 0x213u
#define BAT_PPID_SMB_MISC 0x216u

#define BAT_FG_MSOC 0x09u
#define BAT_FG_MSOC_CP 0x0Au
#define BAT_FG_VBATT_LSB 0xA0u
#define BAT_FG_VBATT_LSB_CP 0xA6u
#define BAT_FG_IBATT_LSB 0xA2u
#define BAT_FG_IBATT_LSB_CP 0xA8u
#define BAT_FG_BATT_TEMP_LSB 0x50u
#define BAT_FG_TEMP_SRAM_WORD 328u
#define BAT_FG_SRAM_RD_DATA0 0x67u
#define BAT_FG_MEM_INTF_CFG 0x50u
#define BAT_FG_IMA_CTL 0x51u
#define BAT_FG_IMA_OPR_STS 0x54u
#define BAT_FG_IMA_EXP_STS 0x55u
#define BAT_FG_IMA_HW_STS 0x56u
#define BAT_FG_IMA_ERR_STS 0x5Fu
#define BAT_FG_ADDR_LSB 0x61u
#define BAT_FG_MEM_GNT 0x80u
#define BAT_FG_MEM_IACS_SLCT 0x20u
#define BAT_FG_IACS_RDY 0x02u

#define BAT_SMB_CHG_STAGE 0x06u
#define BAT_SMB_CHG_ENABLE 0x42u
#define BAT_SMB_USBIN_RT_STS 0x10u
#define BAT_SMB_BATIF_RT_STS 0x10u
#define BAT_SMB_WDOG_PET 0x43u
#define BAT_SMB_WDOG_PET_BIT (1u << 0)
#define BAT_SMB_WD_CFG 0x51u
#define BAT_SMB_WD_EN_ON_PLUGIN (1u << 1)
#define BAT_SMB_WD_BITE_DIS_CHG (1u << 7)
#define BAT_SMB_WDOG_CFG 0x53u
#define BAT_SMB_STAGE_TRICKLE 1u
#define BAT_SMB_STAGE_TAPER 4u
#define BAT_SMB_STAGE_TERMINATE 5u
#define BAT_SMB_USBIN_PLUGIN (1u << 4)
#define BAT_SMB_BATT_MISSING ((1u << 5) | (1u << 4))

// The gauge's full-scale SOC and the pack's design capacity (Android's /sys/class/power_supply/bms:
// CHARGE_FULL_DESIGN = 8840000 uAh, battery type M82_sunwoda_8840mah).
#define BAT_SOC_FULL 255u
#define BAT_DESIGN_MAH 8840u
// Safe pack max voltage verified in pipa-mainline/linux commit e7892414 (4.37 V).
#define BAT_MAX_VOLTAGE_MV 4370u
// IOPMPowerSource TimeRemaining is in minutes; 0xFFFF means unknown.
#define BAT_TIME_UNKNOWN 0xFFFFu

static inline unsigned battery_percent(unsigned raw) {
    if (raw >= BAT_SOC_FULL) return 100;
    if (!raw) return 0;
    return ((raw - 1) * 98 + 126) / 253 + 1;
}

// Clamp reported SOC to 2% when fuel gauge reads 0-1% but pack voltage is still above 3700 mV
// (matches linux-pipa-patches 0092 to avoid spurious 0%/1% emergency shutdowns).
static inline unsigned battery_effective_percent(unsigned percent, int voltage_mv) {
    if (percent <= 1u && voltage_mv > 3700) return 2u;
    return percent;
}

static inline int battery_voltage_uv(unsigned raw) {
    return (int)((uint64_t)raw * 122070u / 1000u);
}

static inline int battery_current_ua(unsigned raw) {
    int v = (int)(raw & 0x7FFFu);
    if (raw & 0x8000u) v -= 0x8000;
    return (int)(((int64_t)v * 488281) / 1000);
}

// The gauge's 10-bit battery temperature: signed, 0.25 C per LSB (fg_gen4_get_battery_temp's sign_extend32(buf, 9)
// * 100 / 40 deci-degrees; the SRAM word is 16 bits with the field in bits 9:0).
static inline int battery_temp_millic(unsigned raw) {
    int v = (int)(raw & 0x3FFu);
    if (raw & 0x200u) v -= 0x400;
    return v * 250;
}

// The charger's own state machine is charging in trickle, pre, full-on and taper; terminate, pause, inhibit and disable are not.
// (CHARGING_ENABLE_CMD is a command register that the vendor driver only writes, so the stage, not its read-back, decides.)
static inline int battery_charging(unsigned stage) {
    return stage >= BAT_SMB_STAGE_TRICKLE && stage <= BAT_SMB_STAGE_TAPER;
}

// Convert centi-Celsius to deci-Kelvin for macOS IOPMPowerSource (25.00 C -> 2981 dK).
// Accept two consecutive FG IMA SRAM temperature reads when they agree within 1 LSB (0.25 C),
// preventing false tear rejections from normal single-count ADC jitter while still rejecting real tears.
static inline int battery_temp_raw_stable(uint16_t a, uint16_t b) {
    uint16_t diff = a >= b ? (uint16_t)(a - b) : (uint16_t)(b - a);
    return diff <= 1u ? 1 : 0;
}

static inline int battery_temp_deci_kelvin(int centi_c) {
    return (centi_c + (centi_c >= 0 ? 5 : -5)) / 10 + 2731;
}

// Normalize SMB5 USBIN_RT_STS plugin bit to boolean 0/1 (matches linux-pipa-patches 0207).
static inline int battery_online(uint8_t usbin_rt_sts) {
    return (usbin_rt_sts & BAT_SMB_USBIN_PLUGIN) ? 1 : 0;
}

// Plausible learned full-charge capacity (mAh) with safe fallback to BAT_DESIGN_MAH (8840 mAh).
// Matches linux-pipa-patches 0206 (qcom_fg reports CHARGE_FULL and CHARGE_NOW from design capacity when
// SRAM learned capacity is unavailable or in read-only mode).
static inline unsigned battery_charge_full_mah(unsigned learned_mah, int learned_valid) {
    if (learned_valid && learned_mah >= 4000u && learned_mah <= 12000u) return learned_mah;
    return BAT_DESIGN_MAH;
}

static inline unsigned battery_charge_now_mah(unsigned charge_full_mah, unsigned percent) {
    if (percent > 100u) percent = 100u;
    return (unsigned)(((unsigned long long)charge_full_mah * (unsigned long long)percent) / 100ULL);
}

// Preserve last-known-good telemetry on transient sample_now() failures; report gauge failure only
// after BAT_CONSECUTIVE_FAIL_LIMIT consecutive misses (or if no valid sample has ever been read).
#define BAT_CONSECUTIVE_FAIL_LIMIT 3u

static inline int battery_should_report_failure(unsigned consecutive_failures, int has_valid_sample) {
    if (!has_valid_sample) return 1;
    return consecutive_failures >= BAT_CONSECUTIVE_FAIL_LIMIT ? 1 : 0;
}

// True when SMB5 watchdog is armed on USB plugin and external VBUS is present (requires 0x216:0x43 pet).
static inline int battery_wdog_needs_pet(uint8_t wd51, int external) {
    return (external && (wd51 & BAT_SMB_WD_EN_ON_PLUGIN)) ? 1 : 0;
}

static inline uint16_t battery_u16(const uint8_t *bytes) {
    return (uint16_t)(bytes[0] | bytes[1] << 8);
}

// 4-sample exponential moving average (alpha = 1/4) for battery current (mA) so macOS AvgTimeToEmpty/Full
// stays smooth instead of jumping on transient CPU/GPU spikes. Resets immediately when `initialized == 0`.
static inline int battery_ema_update_ma(int prev_ema_ma, int sample_ma, int initialized) {
    if (!initialized) return sample_ma;
    return (prev_ema_ma * 3 + sample_ma) / 4;
}

// Compute remaining minutes to full (charging) or empty (discharging) from design capacity (mAh) and current (mA).
static inline unsigned battery_estimate_minutes(unsigned percent, int charging, int current_ma) {
    if (percent > 100u) percent = 100u;
    int mag = current_ma < 0 ? -current_ma : current_ma;
    if (mag <= 20) return BAT_TIME_UNKNOWN;
    unsigned long long rem_mah = (unsigned long long)(charging ? (100u - percent) : percent) * (unsigned long long)BAT_DESIGN_MAH / 100ULL;
    unsigned long long mins = (rem_mah * 60ULL) / (unsigned long long)mag;
    return mins < 0x7FFFull ? (unsigned)mins : BAT_TIME_UNKNOWN;
}

// Estimate USB-C adapter power in Watts for macOS IOPMPowerSource `AdapterDetails` (5 W floor when plugged in).
static inline unsigned battery_adapter_watts(int external, int voltage_mv, int current_ma) {
    if (!external) return 0u;
    int mag_ma = current_ma < 0 ? -current_ma : current_ma;
    if (voltage_mv <= 0) voltage_mv = 5000;
    unsigned long long mw = ((unsigned long long)voltage_mv * (unsigned long long)mag_ma) / 1000ULL;
    unsigned watts = (unsigned)((mw + 500ULL) / 1000ULL);
    if (watts < 5u) watts = 5u;
    if (watts > 33u) watts = 33u;
    return watts;
}

// Compute real AdapterDetails.Watts from measured VBUS (mV) and IBUS (mA) when available (e.g. BQ25970/SC8551 ADC),
// falling back to battery_adapter_watts(vbat, ibat) otherwise. Never hard-forces 33 W.
static inline unsigned battery_adapter_watts_measured(int external, int vbus_mv, int ibus_ma,
                                                      int fallback_vbat_mv, int fallback_ibat_ma) {
    if (!external) return 0u;
    if (vbus_mv > 0 && ibus_ma > 0) {
        unsigned long long mw = ((unsigned long long)vbus_mv * (unsigned long long)ibus_ma) / 1000ULL;
        unsigned watts = (unsigned)((mw + 500ULL) / 1000ULL);
        if (watts < 5u) watts = 5u;
        if (watts > 33u) watts = 33u;
        return watts;
    }
    return battery_adapter_watts(external, fallback_vbat_mv, fallback_ibat_ma);
}

// Change-gated IORegistry telemetry cache for NativeBattery (avoids repeated OSNumber/OSDictionary
// allocations when SOC, charger state, voltage (5 mV), current (15 mA), and temp (0.25 C) are steady).
struct bat_telemetry_cache {
    int valid;
    unsigned percent;
    int charging;
    int external;
    unsigned stage;
    int present;
    int temp_valid;
    int voltage_mv;
    int current_ma;
    int temp_centi_c;
};

static inline int bat_telemetry_is_dirty(struct bat_telemetry_cache *c,
                                         unsigned percent, int charging, int external,
                                         unsigned stage, int present, int temp_valid,
                                         int voltage_mv, int current_ma, int temp_centi_c) {
    if (!c) return 1;
    int dirty = !c->valid || c->percent != percent || c->charging != charging ||
                c->external != external || c->stage != stage ||
                c->present != present || c->temp_valid != temp_valid;
    if (!dirty) {
        int dv = voltage_mv - c->voltage_mv;
        int di = current_ma - c->current_ma;
        int dt = temp_centi_c - c->temp_centi_c;
        if (dv < 0) dv = -dv;
        if (di < 0) di = -di;
        if (dt < 0) dt = -dt;
        if (dv >= 5 || di >= 15 || (temp_valid && dt >= 25)) dirty = 1;
    }
    if (dirty) {
        c->valid = 1;
        c->percent = percent;
        c->charging = charging;
        c->external = external;
        c->stage = stage;
        c->present = present;
        c->temp_valid = temp_valid;
        c->voltage_mv = voltage_mv;
        c->current_ma = current_ma;
        c->temp_centi_c = temp_centi_c;
    }
    return dirty;
}

#endif
