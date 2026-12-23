// Host test for NativeBatteryBoard.h. cc -std=c11 -Wall -Wextra -Werror NativeBatteryTests.c && ./a.out
// The reference values are Android's own gauge output on this tablet (/sys/class/power_supply/bms at 9 % and the boot log's
// "battery SOC:100 voltage: 4484607uV temp: 365"), decoded with the formulas of Linux qpnp-fg-gen4.c / fg-util.c.
#include "NativeBatteryBoard.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);exit(1);}}while(0)

int main(void) {
    // Endpoints and the 1..254 ramp of fg_get_msoc (255 = full, 0 = empty, (raw-1)*98/253+1 otherwise).
    CHECK(battery_percent(255) == 100);
    CHECK(battery_percent(254) == 99);
    CHECK(battery_percent(250) == 97);
    CHECK(battery_percent(128) == 50);
    CHECK(battery_percent(20) == 8);
    CHECK(battery_percent(1) == 1);
    CHECK(battery_percent(0) == 0);

    // Effective SOC floor when voltage > 3700 mV (linux-pipa-patches 0092).
    CHECK(battery_effective_percent(0u, 3800) == 2u);
    CHECK(battery_effective_percent(1u, 3701) == 2u);
    CHECK(battery_effective_percent(1u, 3700) == 1u);
    CHECK(battery_effective_percent(0u, 3600) == 0u);
    CHECK(battery_effective_percent(50u, 3900) == 50u);

    // VBATT: 4484607 uV on the tablet is 36739 counts of 122070/1000 uV.
    CHECK(battery_voltage_uv(36739) == 4484729);
    CHECK(battery_voltage_uv(0) == 0);
    CHECK(battery_voltage_uv(36303) == 4431507);
    // 4.4 V full-scale is 36045 counts; 3.0 V cutoff is about 24575.
    CHECK(battery_voltage_uv(36045) / 1000 == 4400);
    CHECK(battery_voltage_uv(24575) / 1000 == 2999);

    // IBATT: sign bit 15, 488281/1000 uA per count. The tablet's boot log had -68359 uA (charging) for -140 counts.
    CHECK(battery_current_ua(0xFF74) == -68359);
    CHECK(battery_current_ua(0x008C) == 68359);
    CHECK(battery_current_ua(0) == 0);
    CHECK(battery_current_ua(0x8000) == -15999991);
    CHECK(battery_current_ua(0x7FFF) == 15999503);

    // BATT_TEMP: 10-bit signed, 0.25 C. 365 deci-C is 146 counts; 35 C is 140 and UEFI's 37 C is 148.
    CHECK(battery_temp_millic(146) == 36500);
    CHECK(battery_temp_millic(140) == 35000);
    CHECK(battery_temp_millic(148) == 37000);
    // The field is bits 9:0: bit 10 and above are other data and must not turn 140 into a negative number.
    CHECK(battery_temp_millic(0x400 | 140) == 35000);
    CHECK(battery_temp_millic(0x8000 | 140) == 35000);
    CHECK(battery_temp_millic(0) == 0);
    CHECK(battery_temp_millic(0x3FF) == -250);
    CHECK(battery_temp_millic(0x200) == -128000);
    CHECK(battery_temp_millic(0x1FF) == 127750);

    // Charger stage (BATTERY_CHARGER_STATUS_1): only trickle..taper is charging; terminate, pause, inhibit and disable are not.
    CHECK(!battery_charging(0));
    CHECK(battery_charging(1));
    CHECK(battery_charging(2));
    CHECK(battery_charging(3));
    CHECK(battery_charging(4));
    CHECK(!battery_charging(5));
    CHECK(!battery_charging(6));
    CHECK(!battery_charging(7));

    // The gauge's copies are little-endian register pairs.
    const uint8_t sample[2] = {0x74, 0xFF};
    CHECK(battery_u16(sample) == 0xFF74);
    CHECK(battery_temp_raw_stable(0x0066u, 0x0066u) == 1);
    CHECK(battery_temp_raw_stable(0x0066u, 0x0067u) == 1);
    CHECK(battery_temp_raw_stable(0x0067u, 0x0066u) == 1);
    CHECK(battery_temp_raw_stable(0x0066u, 0x0068u) == 0);
    CHECK(battery_temp_raw_stable(0x0000u, 0xffffu) == 0);
    puts("PASS: pipa battery (SOC, voltage, current, temperature, charge stage)");
        // Verify macOS deci-Kelvin conversion and SMB5 watchdog pet gating (pipa-mainline/linux + NativeBatteryReview.md)
    CHECK(battery_temp_deci_kelvin(2500) == 2981);
    CHECK(battery_temp_deci_kelvin(2505) == 2982);   // +25.05 C rounds up to 298.2 K
    CHECK(battery_temp_deci_kelvin(2504) == 2981);   // +25.04 C rounds down to 298.1 K
    CHECK(battery_temp_deci_kelvin(-105) == 2720);   // -1.05 C rounds away from zero to 272.0 K
    CHECK(battery_temp_deci_kelvin(-104) == 2721);   // -1.04 C rounds to 272.1 K
    CHECK(battery_temp_deci_kelvin(0) == 2731);
    // Online 0/1 normalization (linux-pipa-patches 0207):
    CHECK(battery_online(0x00u) == 0);
    CHECK(battery_online(BAT_SMB_USBIN_PLUGIN) == 1);
    CHECK(battery_online(0xFFu) == 1);
    // CHARGE_FULL / CHARGE_NOW with safe fallback to BAT_DESIGN_MAH (linux-pipa-patches 0206):
    CHECK(battery_charge_full_mah(0u, 0) == BAT_DESIGN_MAH);
    CHECK(battery_charge_full_mah(1000u, 1) == BAT_DESIGN_MAH);    // implausible low -> fallback
    CHECK(battery_charge_full_mah(20000u, 1) == BAT_DESIGN_MAH);   // implausible high -> fallback
    CHECK(battery_charge_full_mah(8500u, 1) == 8500u);             // valid learned cap
    CHECK(battery_charge_now_mah(8840u, 50u) == 4420u);
    CHECK(battery_charge_now_mah(8840u, 100u) == 8840u);
    CHECK(battery_charge_now_mah(8840u, 120u) == 8840u);           // clamped
    // Consecutive-failure LKG preservation:
    CHECK(battery_should_report_failure(1u, 0) == 1);              // no valid sample yet -> report immediately
    CHECK(battery_should_report_failure(1u, 1) == 0);              // transient miss -> preserve LKG
    CHECK(battery_should_report_failure(2u, 1) == 0);
    CHECK(battery_should_report_failure(3u, 1) == 1);              // 3rd consecutive miss -> report failure
    CHECK(battery_wdog_needs_pet(BAT_SMB_WD_EN_ON_PLUGIN, 1) == 1);
    CHECK(battery_wdog_needs_pet(BAT_SMB_WD_EN_ON_PLUGIN, 0) == 0);
    CHECK(battery_wdog_needs_pet(0x00u, 1) == 0);
    CHECK(BAT_MAX_VOLTAGE_MV == 4370u);
    // EMA current smoother, AvgTimeToEmpty/Full, and USB-C AdapterDetails wattage:
    CHECK(battery_ema_update_ma(0, -1200, 0) == -1200);
    CHECK(battery_ema_update_ma(-1200, -2000, 1) == -1400);
    CHECK(battery_estimate_minutes(50u, 0, -2210) == 120u);  // 4420 mAh / 2210 mA = 2h = 120 min
    CHECK(battery_estimate_minutes(50u, 1,  2210) == 120u);
    CHECK(battery_estimate_minutes(50u, 0,    10) == BAT_TIME_UNKNOWN);
    CHECK(battery_adapter_watts(0, 4200, 2000) == 0u);
    CHECK(battery_adapter_watts(1, 4200,  500) == 5u);       // 5 W floor when plugged in
    CHECK(battery_adapter_watts(1, 4200, 3500) == 15u);      // 14.7 W -> 15 W
    CHECK(battery_adapter_watts(1, 9000, 4000) == 33u);      // clamped to 33 W max
    // Measured VBUS*IBUS AdapterDetails.Watts (no hard-forced 33 W):
    CHECK(battery_adapter_watts_measured(0, 9000, 3000, 4200, 2000) == 0u);
    CHECK(battery_adapter_watts_measured(1, 9000, 2000, 4200, 1000) == 18u);   // 9V * 2A = 18W
    CHECK(battery_adapter_watts_measured(1, 11000, 3000, 4200, 1000) == 33u);  // 11V * 3A = 33W
    CHECK(battery_adapter_watts_measured(1, 5000, 1500, 4200, 1000) == 8u);    // 5V * 1.5A = 7.5W -> 8W
    CHECK(battery_adapter_watts_measured(1, 0, 0, 4200, 3500) == 15u);         // fallback to vbat*ibat
    // Dirty-gated telemetry cache (hysteresis: 5 mV, 15 mA, 0.25 C; immediate on SOC/charger/stage change):
    {
        struct bat_telemetry_cache bc = {0};
        CHECK(bat_telemetry_is_dirty(&bc, 80u, 0, 0, 0u, 1, 1, 4120, -650, 3200) == 1);
        CHECK(bat_telemetry_is_dirty(&bc, 80u, 0, 0, 0u, 1, 1, 4123, -640, 3210) == 0); // within hysteresis -> skip
        CHECK(bat_telemetry_is_dirty(&bc, 80u, 0, 0, 0u, 1, 1, 4126, -640, 3210) == 1); // >= 5 mV delta -> dirty
        CHECK(bat_telemetry_is_dirty(&bc, 79u, 0, 0, 0u, 1, 1, 4126, -640, 3210) == 1); // SOC change -> dirty
        CHECK(bat_telemetry_is_dirty(&bc, 79u, 1, 1, 2u, 1, 1, 4126, -640, 3210) == 1); // charger plug -> dirty
    }
    return 0;
}
