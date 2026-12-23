# NativeBattery Audit for Xiaomi Pad 6 (`pipa`, SM8250) under macOS 27 & iPadOS 17

Audit of `package/NativeBatteryBoard.h`, `package/NativeBattery.cpp`, and `package/NativeBatteryTests.c` against:
- `/run/media/eslam/linux/woa/ref_linux/sm8250.dtsi` (`spmi_bus: spmi@c440000`)
- `/run/media/eslam/linux/woa/ref_linux/sm8250-xiaomi-pipa-pipamainline.dts` & `sm8250-xiaomi-pipa-mainline.dts` (`battery`, `pm8150b_fg`, `pm8150b_charger`, `bq2597x-standalone@66`)
- `uefi-pipa/Resources/DTBs/pipa.dts` (`qcom,pm8150b@2`: `qcom,qpnp-smb5@1000..1600`, `qpnp,fg@4000..4300`)
- LineageOS `android_kernel_xiaomi_sm8250` `drivers/power/supply/qcom/{smb5-reg.h,qpnp-fg-gen4.c,fg-memif.c}`
- UniXNU `UniXNU-sheng/package/ShengBattery.cpp` (macOS 27 `IOPMPowerSource` reference)

---

## 1. Hardware Accuracy Verification (PASS)

Every hardware address, SPMI PPID, register offset, and unit conversion in `NativeBatteryBoard.h` and `NativeBattery.cpp` was cross-checked and **matches ground truth**:

| Item | Value in Driver | Ground-Truth Source | Verdict |
| --- | --- | --- | --- |
| SPMI Arbiter Core / Chnls / Obsrvr / Cnfg | `0x0C440000` / `0x0C600000` / `0x0E600000` / `0x0C40A000` | `sm8250.dtsi` L5116-5120 | PASS |
| PM8150B SPMI USID | `2` (`PPID = (2 << 8) \| (addr >> 8)`) | `pipa.dts` L4487 `qcom,pm8150b@2`, `pm8150b.dtsi` | PASS |
| FG Peripherals (`SOC`/`INFO`/`RRADC`/`MEMIF`) | `0x240`/`0x241`/`0x242`/`0x243` (`0x4000..0x4300`) | `pipa.dts` L4846-4872 (`qcom,fg-*@4000..4300`) | PASS |
| SMB5 Peripherals (`CHGR`/`DCDC`/`BATIF`/`USBIN`/`MISC`) | `0x210`/`0x211`/`0x212`/`0x213`/`0x216` (`0x1000..0x1600`) | `pipa.dts` L4723-4763 (`qcom,chgr@1000`..`qcom,misc@1600`) | PASS |
| Design Capacity | `8840 mAh` (`BAT_DESIGN_MAH`) | `pipamainline.dts` L63 `charge-full-design-microamp-hours = <8840000>` | PASS |
| FG `MSOC` / `VBATT` / `IBATT` / `TEMP` scaling | `255` full; `122.07 uV/LSB`; `sign15 * 488.281 uA/LSB`; `sign10 * 0.25 C` | `qpnp-fg-gen4.c`, `NativeBatteryTests.c` (passes GCC 15 C11 host test) | PASS |
| Current Sign Convention | `current_ma = -battery_current_ua(ibat) / 1000` | FG gen4 reports negative = charging; Apple `IOPMPowerSource::setAmperage()` expects positive = charging | PASS |

---

## 2. Findings & Recommended Fixes

### Finding 1 (HIGH — Bug): `Transport` and `Type` `setPSProperty()` Pass Value as Key
In `package/NativeBattery.cpp` lines 302–303 and 327–328:
```cpp
fTransport = OSSymbol::withCString("Internal");
fType      = OSSymbol::withCString("InternalBattery");
...
setPSProperty(fTransport, const_cast<OSSymbol *>(fTransport)); // sets "Internal" = "Internal"!
setPSProperty(fType, const_cast<OSSymbol *>(fType));           // sets "InternalBattery" = "InternalBattery"!
```
**Impact:** `IOPMPowerSource` never receives `"TransportType" = "Internal"` or `"Type" = "InternalBattery"`. Under macOS 27 `powerd` / `IOPSCopyPowerSourcesInfo`, `pmset -g batt` and the menu bar battery service inspect `"Type"` / `"TransportType"`.
**Fix:** Define separate key symbols (`"TransportType"` and `"Type"`) and value symbols (`"Internal"` and `"InternalBattery"`), and also publish `"FullyCharged"` as `kOSBooleanTrue`/`kOSBooleanFalse` (matching `UniXNU-sheng/package/ShengBattery.cpp` L155 `flag("FullyCharged", ...)` rather than an `OSNumber`).

---

### Finding 2 (HIGH — Hardware Hazard): SMB5 Charger Watchdog `wd53` / `WD_CFG_REG` (`0x1651`) & Petting (`0x1643`)
As noted in `README.md`, `NativeBattery.cpp` logs `0x216:0x53` (`wd53`) read-only and never pets the charger watchdog. Cross-checking `pipa.dts` L4681 (`qcom,wd-bark-time-secs = <0x10>;` = 16 s) and LineageOS `smb5-reg.h` L514–544 reveals the exact hardware registers on PM8150B `MISC` (`PPID 0x216`, `0x1600`):
- **`0x43` (`BARK_BITE_WDOG_PET_REG`)**: bit `0` (`BARK_BITE_WDOG_PET_BIT`) — writing `0x01` resets the bark/bite watchdog countdown.
- **`0x51` (`WD_CFG_REG`)**:
  - bit `7`: `WATCHDOG_TRIGGER_AFP_EN_BIT` (if set, watchdog bite triggers Auto-Factory-Power-off!)
  - bit `6`: `BARK_WDOG_INT_EN_BIT`
  - bit `1`: `WDOG_TIMER_EN_ON_PLUGIN_BIT` (arms the watchdog automatically whenever USB VBUS is plugged in)
- **`0x53` (`SNARL_BARK_BITE_WD_CFG_REG` — logged as `wd53`)**:
  - bit `7`: `BITE_WDOG_DISABLE_CHARGING_CFG_BIT` (if set, watchdog bite **disables charging**!)
  - bits `6:4`: `SNARL_WDOG_TIMEOUT` (`0=62.5ms`, `4=1s`, `7=8s`)
  - bits `3:2`: `BARK_WDOG_TIMEOUT` (`0=16s`, `1=32s`, `2=64s`, `3=128s`)
  - bits `1:0`: `BITE_WDOG_TIMEOUT` (`0=1s`, `1=2s`, `2=4s`, `3=8s`)

**Impact:** If UEFI/ABL leaves `WD_CFG_REG` bit `1` (`WDOG_TIMER_EN_ON_PLUGIN`) and `wd53` bit `7` (`BITE_WDOG_DISABLE_CHARGING`) enabled, charging will halt 16–24 seconds after plugging in a USB-C charger (and `BAT_POLL_MS = 10000` is safely below the 16 s minimum bark time `MIN_WD_BARK_TIME = 16`).
**Fix:**
1. Add `BAT_SMB_WDOG_PET (0x43u)`, `BAT_SMB_WDOG_PET_BIT (1u << 0)`, `BAT_SMB_WD_CFG (0x51u)`, `BAT_SMB_WD_EN_ON_PLUGIN (1u << 1)`, and `BAT_SMB_WD_BITE_DIS_CHG (1u << 7)` to `NativeBatteryBoard.h`.
2. Read `0x216:0x51` (`wd51`) alongside `0x216:0x53` (`wd53`) and log both in `native_battery_row`.
3. Map EE 0 write channel for `BAT_PPID_SMB_MISC` (`0x216`) when `pipa-battery-wdog-pet=1` (or mode 1 default when `wd51 & WDOG_TIMER_EN_ON_PLUGIN` and `s.external` are both true) and write `0x01` to `0x216:0x43` on each 10 s poll (strictly disabled in read-only mode `pipa-battery=2`).

---

### Finding 3 (MEDIUM — macOS 27 Compatibility): Missing macOS `IOPMPowerSource` Keys & `Temperature` Unit
Comparing `NativeBattery.cpp` against `UniXNU-sheng/package/ShengBattery.cpp` (which runs on macOS 27.3 `26C5035r`):
1. **Missing keys on macOS 27:** `InstantAmperage`, `AppleRawCurrentCapacity`, `AppleRawMaxCapacity`, `NominalChargeCapacity`, and `AdapterDetails` (`kIOPMPSAdapterDetailsKey`). Without `AppleRawCurrentCapacity` / `AppleRawMaxCapacity` / `NominalChargeCapacity` (e.g., `percent * 8840 / 100` and `8840`), macOS System Settings -> Battery Health can report missing capacity or show incorrect status.
2. **Temperature sign clamping:** Line 301 clamps negative temperatures (`s.temp_centi_c > 0 ? s.temp_centi_c : 0`). Also verify whether macOS 27's `AppleSmartBattery` consumers expect deci-Kelvin (`(temp_millic / 100) + 2731`) vs centi-Celsius; `ShengBattery.cpp` passes `qcom_battmgr`'s deci-Kelvin directly (`s.temperature`, ~`2980–3100`), whereas `NativeBattery.cpp` passes centi-Celsius (`3650`). For macOS 27 (`XNU_TARGET_OS_OSX`), publishing deci-Kelvin (`temp_centi_c / 10 + 2731`) matches Apple's macOS `IOPMPowerSource` convention.

---

### Finding 4 (MEDIUM — Reliability): First-Sample Row Skip & Unretried Dual-Read Tear
1. **First-sample log skip (`NativeBattery.cpp` L454–471):** When `attach_battery(sample)` succeeds on the first valid sample, the `else if (gBattery)` branch is skipped because it is chained with `else if`. As a result, `publish_row(sample)` and `native_battery_changes++` do not execute until 10 seconds later on the second poll. Changing `else if (gBattery)` to `if (gBattery)` ensures the initial battery state is logged immediately in `BootRamoops.c`.
2. **Dual-read tear (`NativeBattery.cpp` L224–226):** `sample_now()` reads `MSOC`/`MSOC_CP`, `VBATT`/`VBATT_CP`, and `IBATT`/`IBATT_CP` once and aborts for 10 seconds if the fuel gauge updated between the two SPMI reads. Retrying up to 3 times with a 2 ms delay eliminates transient tears.
3. **FullyCharged at 100% in INHIBIT/DISABLE stage (`NativeBattery.cpp` L241):** When external power is connected and SOC reaches 100%, SMB5 can transition from `TERMINATE` (stage 5) to `INHIBIT` (stage 6) or `DISABLE` (stage 7), causing `s.full` to drop back to `false`. Setting `s.full = (s.stage == BAT_SMB_STAGE_TERMINATE) || (s.external && s.percent >= 100u && !s.charging)` keeps `FullyCharged` accurate.

---

### Finding 5 (INFO — Hardware Note): Secondary TI BQ2597x Charge Pump
`sm8250-xiaomi-pipa-pipamainline.dts` L892 (`bq2597x-standalone@66`) and `pipa.dts` L4698 (`mi,use-bq-pump`) confirm Xiaomi Pad 6 uses a standalone TI BQ2597x 2:1 switched-capacitor charge pump for Xiaomi 33W PPS fast charging. Leaving BQ2597x untouched is **safe**: PM8150B SMB5 handles standard 5V/9V USB-PD and BC1.2 charging autonomously without requiring charge-pump programming.

---

## 3. Resolution Status (Section 4 Track A — Current HEAD)

All findings above plus `maakiopus/linux-pipa-patches` parity items have been **implemented and host-tested** in `package/NativeBatteryBoard.h`, `package/NativeBattery.cpp`, and `package/NativeBatteryTests.c`:

| Finding / Parity Item | Resolution in Current HEAD | Status |
| --- | --- | --- |
| Finding 1: `TransportType` / `Type` keys & boolean `FullyCharged` | Separate `fTransportKey`/`fTransport`, `fTypeKey`/`fType`, and `kOSBooleanTrue`/`kOSBooleanFalse` for `FullyCharged` | FIXED |
| Finding 2: SMB5 watchdog `0x216:0x51` & `0x216:0x43` pet | Reads `wd51` + `wd53`, pets `0x216:0x43` when armed on plugin in mode 1 (strictly read-only in `pipa-battery=2`) | FIXED |
| Finding 3: macOS 27 `IOPMPowerSource` keys & deci-Kelvin rounding | Publishes `InstantAmperage`, `AppleRawCurrentCapacity`, `AppleRawMaxCapacity`, `NominalChargeCapacity`, `AvgTimeToEmpty`, `AvgTimeToFull`, `InstantTimeToEmpty`, `CycleCount`, `AdapterDetails`; `battery_temp_deci_kelvin()` uses nearest-tenth rounding `(centi_c + (centi_c >= 0 ? 5 : -5)) / 10 + 2731` | FIXED |
| Finding 4: Dual-read tear, `FullyCharged` at 100%, LKG preservation | 3x dual-read tear retry; `s.full` handles `TERMINATE`/`INHIBIT`/`DISABLE` at 100%; consecutive-miss threshold (`BAT_CONSECUTIVE_FAIL_LIMIT = 3`) preserves last-known-good telemetry on transient `sample_now()` failures | FIXED |
| `0206`: `CHARGE_FULL` / `CHARGE_NOW` reporting | `battery_charge_full_mah()` & `battery_charge_now_mah()` with safe fallback to `BAT_DESIGN_MAH` (`8840 mAh`) when SRAM learned capacity is unavailable or in read-only mode | FIXED |
| `0207`: `online` boolean 0/1 | `battery_online(usbin_rt_sts)` normalizes `USBIN_PLUGIN_RT_STS` (`1 << 4`) to `0` or `1` | FIXED |
| `0092`: Stuck at 1% SOC | `battery_effective_percent()` clamps 0–1% to 2% when `voltage_mv > 3700` | FIXED |
| `0056`: Inverted charging current | `current_ma = -battery_current_ua(ibat) / 1000` (positive = charging for `IOPMPowerSource`) | FIXED |
| Real `AdapterDetails.Watts` | `battery_adapter_watts_measured()` computes real wattage from live `pipa_fastcharge_get_vbus_ibus()` (`vbus_mv * ibus_ma`) with fallback to `vbat * ibat`; removed hard-forced `>= 33u` floor | FIXED |
| Prelink size budget | Cold diagnostic helpers (`log_temp_raw`, `log_temp_failure`) marked `__attribute__((minsize))` | FIXED |
