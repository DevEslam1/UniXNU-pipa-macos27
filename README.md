# UniXNU-pipa-macos27

Dual-OS **UniXNU** device repository (Format 2) for the **Xiaomi Pad 6 (`pipa`, Qualcomm SM8250-AC / Snapdragon 870)** supporting:

- **iPadOS 17.7.11 (`21H461`, `arm64`, `xnu-10063.141.1`)** — default profile (`pipa_defconfig`), seeded from [`xVanTuring/UniXNU-pipa`](https://github.com/xVanTuring/UniXNU-pipa)
- **macOS 27.3 (`26C5035r`, `arm64e`, `xnu-12377.121.6`)** — `--os macos-27` (`pipa_macos_defconfig`)

> **Build-tested vs Hardware-untested Status**
> - **Proven on hardware (upstream `xVanTuring/UniXNU-pipa`, iPadOS 17.7.11):** Mu-Silicium `uefi-pipa` menu, 8-core SMP (4× Cortex-A55 E-cluster + 4× Cortex-A77 P-cluster), UFS 3.1 root, Adreno 650 GPU + Metal/Turnip, Novatek NT36532 touch, PM8150 side buttons, ramoops log capture.
> - **Verified statically / by host tests in this repository (NOT yet hardware-booted on tablet):**
>   - Format 2 SoC/board profile resolution (`./unixnu status --json`, `./unixnu defconfig` for both `ipados-17.7.11-21H461` and `macos-27.3-26C5035r`)
>   - `uefi-pipa` preflight (`scripts/check-pipa.py`: 42 descriptors, 97 vendor inputs, splash region in `Display Reserved`)
>   - Standalone ADT generation (`scripts/make-pipa-adt.py`) for both `--ipad-identity` and `--macos-identity`
>   - `NativeBattery` (PM8150B gen4 fuel gauge + SMB5 charger) formulas, SPMI PPIDs, `TransportType`/`Type`/`FullyCharged` fixes, and build/probe/log hooks (`package/NativeBatteryReview.md`)
>   - All 12 new SM8250 peripheral drivers (Batch 1 + Batch 2) integrated and host-verified (**16/16 C11 host unit tests** compiled & executed natively with GCC 15 `-std=c11 -O2 -Wall -Wextra -Werror`, 0 warnings, exit 0; hardware-untested on tablet):
>     - **Batch 1:** `PipaUsbHost`, `PipaThermal`, `PipaWifiPcie` + `drivers/PipaAth11kWifi`, `PipaBacklight`, `PipaBluetooth`, `PipaAudio`
>     - **Batch 2:** `PipaUsbC` (PM8150B Type-C/PD + FSA4480), `PipaFastCharge` (BQ25970/SC8551/NU2105 33W), `PipaKeyboard` (`nanosic,803`), `PipaPenCharger` (`nuvolta,rx1665` + NT36532 WGP stylus), `PipaWcd9380` (SoundWire v1.5.1 mics & analog USB-C audio), `PipaSensorsSleep` (SLPI/Hall sensors + PSCI 1.0 deep sleep/idle)
> - **CRITICAL ARCHITECTURAL CAVEAT FOR macOS 27 ON SM8250:**
>   SM8250 Kryo 585 (Cortex-A55 + Cortex-A77) implements **ARMv8.2-A** and **does NOT have hardware FEAT_PAuth (Pointer Authentication / PAC)** (`ID_AA64ISAR1_EL1.{APA,API,GPA,GPI} == 0`). Upstream UniXNU's `macos-27.3-26C5035r` profile targets `arch = "arm64e"` (`native-pac-keys.patch`). While HINT-space PAC instructions (`PACIASP`/`AUTIASP`) are architecturally NOPs on ARMv8.2-A, non-HINT PAC instructions and PAC key MSRs (`APIAKey*`, `BLRAA`, etc.) will trap on bare SM8250 silicon without a PAC-capable CPU or software PAC emulation layer. Additionally, `scripts/build-gop-legacy-display.py` currently binds iPadOS 17.7.11 (`arm64-apple-ios17.0` / `0xfffffff0...`) display/HID/PMGR symbols; full macOS 27.3 (`26C5035r`, `xnu-12377` / `arm64e`) display linking requires generating `26C5035r` class fixtures from a macOS 27.3 kernelcache reference (analogous to `UniXNU-sheng`'s `build-gop-legacy-display-27.py`). This repository prepares the complete macOS 27.3 boot configuration, timebase reconciliation, ADT, and SM8250 drivers cleanly without masking those constraints.

---

## Repository Layout

| Path | Purpose |
| --- | --- |
| `board.toml` | Format 2 board definition (`ipados-17.7.11-21H461` default + `[os_overrides."macos-27.3-26C5035r"]`) |
| `feeds.toml` | Local SM8250 SoC feed (`socs/sm8250`) |
| `socs/sm8250/` | SM8250 SoC profile (`soc.toml`, `configs/sm8250.config`, `dts/sm8250.dtsi`, `patches/xnu/series`) |
| `dts/pipa.dts` | Board hardware DTS (`xiaomi,pipa`, DRAM `0x80000000+0x980000000`, includes `sm8250.dtsi`) |
| `configs/pipa_defconfig` | Kernel defconfig for iPadOS 17.7.11 (`arm64`) |
| `configs/pipa_macos_defconfig` | Kernel defconfig for macOS 27.3 (`26C5035r`, `xnu-12377.121.6`) |
| `scripts/make-pipa-adt.py` | Standalone Apple Device Tree generator (`--ipad-identity` and `--macos-identity`) |
| `scripts/check-pipa.py` | Preflight verifier for `uefi-pipa`, `board.toml`, macOS 27 timebase/userdata checks, and `NativeBattery` |
| `scripts/package.sh` | Standard UniXNU Format 2 packaging entrypoint (`--os 17` or `--os macos-27`) |
| `scripts/kernel-round.sh` | Automated build + `fastboot boot` + ramoops log capture (`--os 17` or `--os macos-27`) |
| `scripts/uefi-round.sh` | Automated `uefi-pipa` firmware build + menu `fastboot boot` round |
| `package/` | Board probes, `NativeBattery`, `TouchProbe`, `Buttons`, `GpuProbe`, `BootRamoops`, and host unit tests |

---

## SM8250 19.2 MHz vs macOS 27 24 MHz Timebase Reconciliation

SM8250's architectural generic timer (`CNTFRQ_EL0`) ticks at **19.2 MHz (`19200000` Hz)** (`sm8250.dtsi` `timer@17c20000`). macOS 27 userspace (CoreAudio, Swift clocks, QuartzCore) expects Apple Silicon's **24 MHz (`24000000` Hz)** timebase.

- Both `socs/sm8250/dts/sm8250.dtsi` and `scripts/make-pipa-adt.py` keep the **real hardware `timebase-frequency = 19200000`** so the kernel's hardware counter frequency is truthful.
- `[os_overrides."macos-27.3-26C5035r".payload].kernel_args` passes `timebase-hz=24000000` and `timebase-user=1`.
- UniXNU's `profiles/os/macos-27.3-26C5035r/patches/xnu-12377/macos-droidvm-k27-parity.patch` (`native_virtual_timebase()`) reads the hardware 19.2 MHz frequency from ADT and computes the exact rational scale factor **`5/4` (`24000000 / 19200000`)**, scaling counter reads and decrementer writes cleanly.

---

## Verified Hardware Parameters (Xiaomi Pad 6 `pipa`)

| Subsystem | Verified Value | Source |
| --- | --- | --- |
| SoC & CPUs | SM8250-AC: `cpu0..3` Cortex-A55 (`0x000..0x300`, E), `cpu4..7` Cortex-A77 (`0x400..0x700`, P) | `sm8250.dtsi` |
| GICv3 | GICD `0x17a00000` (`0x10000`), GICR `0x17a60000` (`0x100000`, stride `0x20000`) | `sm8250.dtsi` |
| Arch Timer | 19.2 MHz (`19200000` Hz), PSCI `smc` | `sm8250.dtsi` |
| UFS 3.1 | `ufshc@1d84000` (`0x3000`), SPI 265, SMMU streams `0x0e0`/`0x4e0` | `sm8250.dtsi` |
| Userdata (`sda34`) | LBA `0x293000..0x1d387fa` @ 4096 B/LBA = **106.59 GiB** (`data_gib = 84` for macOS 27) | Tablet GPT |
| DRAM | Base `0x80000000`, span `0x980000000` (16 GB upgrade); `owned_memory_size = 0x170000000` (5.75 GiB) | Android `/memory` |
| UEFI FD | Base `0x9FC00000`, size `0x300000` (3 MiB); `cont_splash_region@9c000000+0x2300000` inside `Display Reserved` | `uefi-pipa` |
| Battery | PM8150B (SPMI USID 2): FG SOC `0x240`, FG Info `0x241`, FG MEMIF `0x243`, SMB5 `0x210..0x216`, 8840 mAh | `pipa.dts`, `NativeBatteryBoard.h` |
| Touch | Novatek NT36532 on QUPv3 wrap0 SE4 (`0x00990000`), TLMM GPIO 8..11 + IRQ GPIO 39 | `TouchBoard.h` |
| Display / GPU | Dual-DSI 1800×2880 (`mdss_dsi_m82_36_02_0a`), Adreno 650 (`0x06050002`) | `GpuPowerBoard.h` |

---

## Host Requirements & Build Commands

### Required Host Tools

| Step | Required Tools | Notes |
| --- | --- | --- |
| Preflight & ADT scripts | `python3` (>= 3.11), `git` | Works on Linux or macOS |
| UEFI firmware (`uefi-pipa`) & UniXNU `.efi` package | `clang`, `lld-link`, `llvm-lib`, `llvm-rc` (LLVM/LLD 22 via `CLANG_BIN`), `make`, `python3` | `CLANGPDB` EDK II build |
| Format 2 DTS -> DTB & FAT payload | `dtc`, `mtools` (`mformat`, `mcopy`) | |
| iPadOS 17.7.11 kernel on Linux | `sudo scripts/linux/setup-toolchain.py` (`cmake`, `ninja`, `make`, `unifdef`, `lzfse`, LLVM, migcom, iig) | See `UniXNU/docs/building.md` |
| macOS 27.3 (`26C5035r`) kernel & Data seed | macOS host with **Xcode 26.6** (`xcrun --sdk macosx`), `hdiutil`/`diskutil` (or GitHub `macos-26` runner) | Also requires `UniversalMac_27.3_26C5035r_Restore.ipsw` |

### Preflight & Profile Inspection

```sh
# 1. Static firmware + board + macOS 27 + NativeBattery preflight
UNIXNU_UEFI=../unixnu-deps/uefi-pipa python3 scripts/check-pipa.py

# 2. Standalone ADT generation (macOS 27 and iPadOS 17)
python3 scripts/make-pipa-adt.py --macos-identity --dram-size 0x980000000 \
  --owned-memory-size 0x170000000 --owned-memory-excluded-ranges 64 --loader-inputs \
  --packed-data-ramdisk --trust-cache --gpu-addon --root-policies \
  --unique-chip-id 0123456789abcdef --chip-id 6050 \
  --output build/pipa/boot/macos27.adt

# 3. Resolve profiles via UniXNU
cd ../unixnu-deps/UniXNU
./unixnu defconfig pipa_defconfig -D ../../unixnu-pipa-macos27
./unixnu status --json -D ../../unixnu-pipa-macos27

./unixnu defconfig pipa_macos_defconfig -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu status --json -D ../../unixnu-pipa-macos27 --os macos-27
```

### Full Build (on a host with LLVM 22 + Xcode 26.6 / Linux toolchain)

```sh
# Firmware & UniXNU UEFI package
./unixnu build package -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build firmware -D ../../unixnu-pipa-macos27 --uefi ../uefi-pipa --os macos-27

# macOS 27 kernel, Data seed, userdata, payload, and boot.img
./unixnu fetch -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu ipsw fetch -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build kernel payload -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build userdata -D ../../unixnu-pipa-macos27 --os macos-27 --dry-run
./unixnu bootimg -D ../../unixnu-pipa-macos27 --uefi ../uefi-pipa --dtb ../uefi-pipa/Resources/DTBs/pipa.dtb --os macos-27
```

### Integrated Peripheral Drivers (`package/` & `drivers/`)

| Subsystem | Files | Boot Arg | Host / Build Status | Hardware Status |
| --- | --- | --- | --- | --- |
| USB Host (DWC3/xHCI) | `PipaUsbHost.{h,cpp}`, `UsbHostBoard.h`, `UsbHostTests.c` | `pipa-usb=<0..5>` | `UsbHostTests.c` PASS | Untested on hardware |
| Thermal & EPSS CPUFreq | `PipaThermal.{h,cpp}`, `ThermalBoard.h`, `ThermalTests.c` | `pipa-thermal=<0..2>` | `ThermalTests.c` PASS | Untested on hardware |
| Battery (PM8150B FG/SMB5) | `NativeBattery.cpp`, `NativeBatteryBoard.h`, `NativeBatteryTests.c`, `NativeBatteryReview.md` | `pipa-battery=<0..2>` | `NativeBatteryTests.c` PASS | Untested on hardware |
| Wi-Fi (QCA6390 + PCIe0) | `PipaWifiPcie.{h,cpp}`, `WifiPcieBoard.h`, `WifiPcieTests.c`, `drivers/PipaAth11kWifi/` | `pipa-wifi=<1..5>` | `WifiPcieTests.c`, `PipaAth11kTests.c`, `build-pipa-ath11k.py --check`, `extract-wifi-firmware.py --verify` PASS | Untested on hardware |
| Display Backlight (KTZ8866) | `PipaBacklight.{h,cpp}`, `BacklightBoard.h`, `BacklightTests.c` | `pipa-backlight=<0..4>` | `BacklightTests.c` PASS | Untested on hardware |
| Bluetooth (QCA6390 H4) | `PipaBluetooth.{h,cpp}`, `BluetoothBoard.h`, `BluetoothTests.c` | `pipa-bt=<0..4>` | `BluetoothTests.c`, `extract-bt-audio-firmware.py --check` PASS | Untested on hardware |
| Internal Audio (Quad AW88261) | `PipaAudio.{h,cpp}`, `AudioBoard.h`, `AudioTests.c` | `pipa-audio=<0..5>` | `AudioTests.c`, `extract-bt-audio-firmware.py --check` PASS | Untested on hardware |
| WCD9380 Mics & Analog USB-C Audio | `PipaWcd9380.{h,cpp}`, `Wcd9380Board.h`, `Wcd9380Tests.c` | `pipa-wcd9380=<0..4>` | `Wcd9380Tests.c` PASS | Untested on hardware |
| Sensors (SLPI/Hall) & PSCI Sleep | `PipaSensorsSleep.{h,cpp}`, `SensorsSleepBoard.h`, `SensorsSleepTests.c` | `pipa-sensors=<0..3>`, `pipa-sleep=<0..3>` | `SensorsSleepTests.c` PASS | Untested on hardware |
| USB-C Role Switch & FSA4480 Mux | `PipaUsbC.{h,cpp}`, `UsbCBoard.h`, `UsbCTests.c` | `pipa-usbc=<0..4>` | `UsbCTests.c` PASS | Untested on hardware |
| 33W Fast Charging (BQ2597x/SC8551) | `PipaFastCharge.{h,cpp}`, `FastChargeBoard.h`, `FastChargeTests.c` | `pipa-fastcharge=<0..4>` | `FastChargeTests.c` PASS | Untested on hardware |
| Official Magnetic Keyboard (`nanosic,803`) | `PipaKeyboard.{h,cpp}`, `KeyboardBoard.h`, `KeyboardTests.c` | `pipa-kbd=<0..4>` | `KeyboardTests.c` PASS | Untested on hardware |
| Smart Pen Charger (`rx1665`) & WGP Stylus | `PipaPenCharger.{h,cpp}`, `PenChargerBoard.h`, `PenChargerTests.c` | `pipa-pen=<0..4>` | `PenChargerTests.c` PASS | Untested on hardware |

### Proprietary Firmware Handling

**No proprietary firmware blobs, IPSWs, DMGs, or secrets are ever committed to this repository.** All firmware binaries (`a650_gmu.bin`, `a650_sqe.fw`, `a650_zap.elf`, `novatek_nt36532_m82_fw_tm.bin`, QCA6390 Wi-Fi/BT firmware, AW88261 ACF, ADSP ELF) are extracted locally into `.cache/firmware/` (gitignored):

```sh
python3 scripts/extract-wifi-firmware.py --verify
python3 scripts/extract-bt-audio-firmware.py --check
```

---

## License

BSD-2-Clause-Patent. See [LICENSE](LICENSE).
