# AGENTS.md — Xiaomi Pad 6 (`pipa`, SM8250) macOS 27.3 (`26C5035r`)

Concise onboarding guide for any AI agent working in this repository: exact paths, strict invariants, workflow, full file map, and current hardware status.

---

## 1. Key Paths & Environment

| Purpose | Exact Path |
| --- | --- |
| Device repo (this repo) | `/run/media/eslam/linux/mac/unixnu-pipa-macos27` |
| Upstream UniXNU checkout | `/run/media/eslam/linux/mac/unixnu-deps/UniXNU` |
| UEFI checkout | `/run/media/eslam/linux/mac/unixnu-deps/uefi-pipa` |
| Other deps (`Ath12kWifi`, `QcaBluetooth`, `hakios-xnu-kernel`) | `/run/media/eslam/linux/mac/unixnu-deps/` |
| Linux cross-toolchain (`llvm/bin`, `bin/{xcrun,codesign,plutil,lzfse}`) | `/run/media/eslam/linux/mac/unixnu-linux-toolchain` |
| Build out root (`UNIXNU_OUT`) | `/run/media/eslam/linux/mac/unixnu-out` |
| Final macOS 27.3 artifacts (`kernel.macho`, `payload.img`, `boot.img`) | `/run/media/eslam/linux/mac/out/macos-27.3/` |
| Log reader boot image (`PIPALOG`) | `/run/media/eslam/linux/mac/out/reader.img` |
| macOS 27.3 IPSW | `/run/media/eslam/Data/Others/UniversalMac_27.3_26C5035r_Restore.ipsw` |
| Decompressed kernelcache | `/run/media/eslam/linux/mac/unixnu-out/ipsw/26C5035r/kernelcache.decompressed` |
| Rootfs / addon assets | `/run/media/eslam/Data/unixnu-macos27-rootfs/` (`data.dbr`, `macos-27.3-with-metal.trustcache`, `macos-27.3-with-metal-wifi.gpuaddon`) |
| `GopFramebuffer` | deps default `53f49cd5` (stub `native_legacy_relbufinfo_notify_dispatch` in `build-gop-legacy-display.py`; UBWC scanout stays off via `native_dpu_ubwc_ready()==0`) |
| `IONetworkingFamily-188` headers | `/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/IONetworkingFamily-188` (`PIPA_IONETWORKING_FAMILY`) |
| Cached Wi-Fi/BT firmware (git-ignored) | `.cache/firmware/wifi/ath11k/QCA6390/hw2.0/` & `.cache/firmware/bt/` |
| Pre-`linux-firmware` backup | `/tmp/pipa-fw-backup-pre-linuxfw/` |
| Fastboot device serial / slot | `7be39ba8` / `boot_b` |

---

## 2. Strict Rules (Never Break)

1. **`boot.img` MUST be `<= 201,326,592` bytes (`192 MB`).** Always check `stat -c '%s' /run/media/eslam/linux/mac/out/macos-27.3/boot.img`.
   - Keep `payload.img` at the 184 MiB FAT image size when `/run/media/eslam/linux` is low on space or to stay inside 192 MB.
2. **NEVER modify** `scripts/make-macos-data-seed-linux.py` or `scripts/make-pipa-adt.py`.
3. **NEVER wipe `userdata` or `Data`** on the tablet.
4. **Always set these build env vars:**
   - `UNIXNU_GOP_FRAMEBUFFER=/tmp/gop_3b1ec23` (newer `GopFramebuffer` references undefined `_native_legacy_relbufinfo_notify_dispatch`).
   - `PIPA_IONETWORKING_FAMILY=/run/media/eslam/linux/mac/unixnu-pipa-macos27/.cache/IONetworkingFamily-188`
   - `UNIXNU_XNU_ARCH=arm64e` and `UNIXNU_IOS_VERSION=27.0` when running `seal-source-crypto-kernel.py` directly.
5. **Prelink size budget:** `__PRELINK_TEXT` largest free run in `com.apple.kernel` is `0x1db750` bytes. Keep cold/diagnostic helpers marked `__attribute__((minsize))`.
6. **Disk space:** `/run/media/eslam/linux` is nearly full (~100 MB free). Do large temporary repacks (`payload.img`, `boot.img`, `kernel.macho`) inside `/tmp` (tmpfs) before copying back.
7. **`kernel_args` length:** `board.toml` `kernel_args` must stay `<= 1000` bytes (enforced by `scripts/check-pipa.py --board-only`).
8. **Mixed QCA6390 firmware (critical for Bluetooth + Wi-Fi coexistence):**
   - **Wi-Fi:** `linux-firmware` (`amss.bin` `WLAN.HST.1.0.1-05266` `3,628,672` B, `board-2.bin` `231,980` B, `m3.bin` `266,684` B). Do **NOT** use Windows/WOA `WLAN.HST.1.0.1.c8-00400` (causes BT `0x08`/`0x3e` disconnects).
   - **Bluetooth:** stock Android (`htbtfw20.tlv` `0x27ed` `188,628` B, `htnv20.bin` `5,733` B). Do **NOT** use `linux-firmware` BT `0x3ac0` + `5857` B (fails `post-NVM HCI_Reset`).
9. **Never add a dummy `native_ufs_store_readv` stub returning `0`.** `NativeRamBlock` treats any resolved weak symbol as a working pipelined reader; returning `0` breaks every >256 KiB read on `disk7s1` with `EIO` (`apfs_vnop_read retval 5`) and causes a `WindowServer` `SIGBUS` (`sig10`) crash loop. The real sequential implementation is generated in `scripts/build-pipa-ufs.py`.
10. **Backup branches:** `backup-pre-sync-20261217` and `backup-pre-sync-20261219` exist in the main repo and `unixnu-deps/*`.

---

## 3. Standard Build, Repack, Flash & Log Workflow

### A. Fast Host Verification
```bash
python3 scripts/check-pipa.py --board-only
gcc -std=c11 -O2 -Wall -Wextra -Werror package/BluetoothTests.c -o /tmp/BluetoothTests && /tmp/BluetoothTests
gcc -std=c11 -O2 -Wall -Wextra -Werror package/WifiPcieTests.c -o /tmp/WifiPcieTests && /tmp/WifiPcieTests
gcc -std=c11 -O2 -Wall -Wextra -Werror package/PerfPolicyTests.c -o /tmp/PerfPolicyTests && /tmp/PerfPolicyTests
gcc -std=c11 -O2 -Wall -Wextra -Werror package/DisplayTests.c -o /tmp/DisplayTests && /tmp/DisplayTests
gcc -std=c11 -O2 -Wall -Wextra -Werror package/TouchBoardTests.c -o /tmp/TouchBoardTests && /tmp/TouchBoardTests
gcc -std=c11 -O2 -Wall -Wextra -Werror package/TouchScrollTests.c -o /tmp/TouchScrollTests && /tmp/TouchScrollTests
python3 scripts/test-patch-xhci-single-ir.py
```

### B. Build `kernel.macho`, Post-Process & Repack `boot.img`
```bash
set -e
export UNIXNU_TOOLCHAIN="/run/media/eslam/linux/mac/unixnu-linux-toolchain"
export UNIXNU_UEFI="/run/media/eslam/linux/mac/unixnu-deps/uefi-pipa"
export UNIXNU_DEVICE="/run/media/eslam/linux/mac/unixnu-pipa-macos27"
export UNIXNU_OUT="/run/media/eslam/linux/mac/unixnu-out"
export UNIXNU_GOP_FRAMEBUFFER="/tmp/gop_3b1ec23"
export PIPA_IONETWORKING_FAMILY="$UNIXNU_DEVICE/.cache/IONetworkingFamily-188"
export UNIXNU_XNU_ARCH=arm64e
export UNIXNU_IOS_VERSION=27.0
export PATH="$UNIXNU_TOOLCHAIN/llvm/bin:$UNIXNU_TOOLCHAIN/bin:/usr/bin:/bin:/run/media/eslam/linux/mac/toolchain/bin"

UNIXNU=/run/media/eslam/linux/mac/unixnu-deps/UniXNU/unixnu
BUILD_ROOT="$UNIXNU_OUT/pipa/macos-27.3-26C5035r/pipa_macos"
OUT=/run/media/eslam/linux/mac/out/macos-27.3
IPSW=/run/media/eslam/Data/Others/UniversalMac_27.3_26C5035r_Restore.ipsw
KC="$UNIXNU_OUT/ipsw/26C5035r/kernelcache.decompressed"

# 1. Build kernel
"$UNIXNU" build kernel -D "$UNIXNU_DEVICE" --os macos-27 --out "$UNIXNU_OUT" --kernelcache "$KC" --ipsw "$IPSW"

# 2. Post-process in /tmp (SW-PAC rewrite + xHCI IR0/HID patch + FIPS HMAC seal)
cp -f "$BUILD_ROOT/kernel/kernel.macho" /tmp/kernel.macho
python3 "$UNIXNU_DEVICE/scripts/rewrite-arm64e-pac.py" /tmp/kernel.macho -o /tmp/kernel.swpac.macho --verify --stats
python3 "$UNIXNU_DEVICE/scripts/patch-xhci-single-ir.py" --in-place /tmp/kernel.swpac.macho
python3 "$UNIXNU_DEVICE/scripts/seal-fileset-fips-hmacs.py" /tmp/kernel.swpac.macho

# 3. Entry probe + source crypto seal
python3 "$BUILD_ROOT/tree/scripts/patch-xnu-entry-probe.py" /tmp/kernel.swpac.macho --panic-screen --no-reset
python3 "$BUILD_ROOT/tree/scripts/seal-source-crypto-kernel.py" /tmp/kernel.swpac.macho --kernel-args "<exact kernel_args from unixnu.toml>"

# 4. Update existing 184 MiB payload.img in /tmp & repack boot.img
cp -f "$OUT/payload.img" /tmp/payload.img
mcopy -o -i /tmp/payload.img /tmp/kernel.swpac.macho ::/EFI/UniXNU/Payloads/kernel.macho
# Optionally edit unixnu.toml inside payload.img (e.g. ramoops-quiet=0, vsync=120, pipa-wifi=5, pipa-wifi-aj=1)
"$UNIXNU" bootimg -D "$UNIXNU_DEVICE" --os macos-27 --out "$UNIXNU_OUT" \
  --ramdisk /tmp/payload.img --dtb "$UNIXNU_UEFI/Resources/DTBs/pipa.dtb" -o /tmp/boot.img

test "$(stat -c '%s' /tmp/boot.img)" -le 201326592
cp -f /tmp/payload.img "$OUT/payload.img"
cp -f /tmp/boot.img "$OUT/boot.img"
```

### C. Flash `boot_b`
```bash
fastboot -s 7be39ba8 getvar product
fastboot -s 7be39ba8 flash boot_b /run/media/eslam/linux/mac/out/macos-27.3/boot.img
fastboot -s 7be39ba8 reboot
```

### D. Pull Logs via `reader.img` (`PIPALOG`)
```bash
# If already mounted as PIPALOG, skip fastboot boot.
fastboot -s 7be39ba8 boot /run/media/eslam/linux/mac/out/reader.img
# Wait for blkid -L PIPALOG (usually /dev/sda1), copy LOG.BIN to /tmp/pipa_log_<tag>/LOG.BIN, then unpack:
python3 -c '
import importlib.util
from pathlib import Path
spec = importlib.util.spec_from_file_location("rpl", "scripts/read-pipa-log.py")
rpl = importlib.util.module_from_spec(spec); spec.loader.exec_module(rpl)
out = Path("/tmp/pipa_log_<tag>")
rpl.unpack((out / "LOG.BIN").read_bytes(), out)
'
# Key output: /tmp/pipa_log_<tag>/pstore/console-ramoops-0
```

---

## 4. Complete File Map

### Root Config & Docs
- `board.toml` — OS profiles (`ipados-17`, `ipados-27`, `macos-27`, etc.), `kernel_args` (`<= 1000` B), `vsync=120`, `pipa-perf=1`, drivers wiring.
- `README.md` — Project overview and links.
- `docs/WIFI_BT_HANDOFF.md` — Detailed Wi-Fi/BT bring-up log, firmware hashes, and `State:/Network/Interface/en0/AirPort` handoff.
- `docs/MULTIBOOT.md` — Multiboot setup notes.

### `package/` — Kernel Drivers, Probes & Pure C11 Tests
- **Storage & Boot Policies:**
  - `BootRamoops.c` — Persistent pstore/ramoops logger, panic/crash dump, fastboot reset (`ramoops-quiet=0` overrides `pipa-perf=1`).
  - `BootWatchdogPolicy.c` — Boot-time LaunchDaemon policy writer, stale display/network plist reset (`.pipa-wifi-netreset-v3`), optional `pipa-wifi-diag=1` (`org.unixnu.airportdiag.plist` + `kern.pipa_klog`), and compatibility stubs for updated `ArmCpu`/`Ath12kWifi`.
  - `BootFaultProbe.c`, `BootProcessProbe.c`, `BootUiTrace*.{c,h}` — Fault, exec/exit, and UI trace probes.
  - `PerfPolicyTests.c` — Unit tests for `BootWatchdogPolicy`.
- **GPU & Display (Adreno 650 / DPU / 120 Hz):**
  - `GpuProbe.cpp` — Adreno 650 probe, ring/fence waiting, temp DCVS, touch/submit boost (`pipa_gpu_request_boost`).
  - `A650Gmu.{c,h}`, `A650GmuTests.c` — GMU cold-start, HFI perf votes, DCVS state machine (`A650GmuDcvsSetCalmThreshold`).
  - `GpuPowerBoard.{h,Tests.c}` — GPU power rail tables and tests.
  - `PipaHakiosMetalBridge.{cpp,h}`, `HakiosMetalBridgeBoard.h`, `HakiosMetalBridgeTests.c` — Userspace Metal bridge (`pipa_gpu_submit_ibs`/`pipa_gpu_wait_fence`, `< 4 GiB` contiguous scanout BOs).
  - `PipaDisplay.{cpp,h}`, `DisplayBoard.h`, `DisplayTests.c` — DPU/DSI display control, hardware VSync IRQ (`120 Hz`), scanout present.
  - `LegacyDisplayProbe.cpp`, `MdssProbe.cpp`, `FlipProbe.cpp` — `NativeLegacyDisplay` / `IOSurface` / `pipa-eth` bootstrap (`pipa-eth=1` default).
  - `PipaDisplayPort.{cpp,h}`, `DisplayPortBoard.h`, `DisplayPortTests.c` — DP output.
  - `PipaBacklight.{cpp,h}`, `BacklightBoard.h`, `BacklightTests.c` — Panel backlight control.
- **Wi-Fi (QCA6390 / `ath11k`):**
  - `PipaWifiPcie.{cpp,h}`, `WifiPcieBoard.h`, `WifiPcieTests.c` — PCIe0/SMMU/PMIC vregs (`vregs=7/7` incl. `ldoa16`/`vddasd`), MHI/`amss.bin` bring-up, `pipa-wifi-aj=1` scan loop.
  - `PipaAirport.{cpp,h}`, `WifiScan.h`, `WifiScanPolicy.h`, `WifiScanResult.h` — Apple80211 request handler (`kPower`, `kCountryCode`, `kSupportedChannels` incl. 2.4 GHz ch 12–13 & 5 GHz UNII-2/2e, `event 55` `1->0->1`, `64-hex PSK`).
  - `PipaEthernet.cpp` — `IOEthernetController` (`en0`, `IO80211Controller`, `NativeSandboxGrantProcess` incl. `configd,networksetup,wifip2pd,ControlCenter,SystemUIServer`, `IO80211RadioReady`).
- **Bluetooth (QCA6390 / UART6):**
  - `PipaBluetooth.{cpp,h}`, `PipaBluetoothTty.{c,h}`, `BluetoothBoard.h`, `BluetoothTests.c` — H4/IBS transport, NVM patching (Tag 2 BD_ADDR, Tag 27 IBS, Tag 28 LPO, Tags 161/162 coex `0x01->0x00`), `evt=0x13` ACK diagnostics.
- **Touch, Input & USB:**
  - `TouchProbe.cpp`, `TouchBoard.h`, `TouchBoardTests.c`, `TouchState.cpp` — NT36532 touch (`INTID 240` GPIO39 IRQ, calls `pipa_gpu_request_boost(500)`).
  - `PipaMacHidInput.cpp`, `TouchScrollCore.h`, `TouchScrollCurve.inc`, `TouchScrollTests.c` — HID reports (Y-flip, drag deadzone, scroll momentum).
  - `PipaUsbHost.{cpp,h}`, `UsbHostBoard.h`, `UsbHostTests.c` — DWC3 xHCI host + async native `IOUSBHostHIDDevice` binding.
  - `PipaUsbC.{cpp,h}`, `UsbCBoard.h`, `UsbCTests.c` — Type-C DRP/PD.
  - `PipaKeyboard.{cpp,h}`, `KeyboardBoard.h`, `KeyboardTests.c`, `Buttons*.{c,h}`, `Gestures*.{c,h}`, `HidInputProbe.cpp` — Pogo keyboard, hardware buttons, gestures.
- **SW-PAC (ARM64e on SM8250):**
  - `PipaSwPac.{cpp,h}`, `SwPacBoard.h`, `SwPacTests.c` — EL0/EL1 software PAC & ARMv8.3+/v8.4+ trap emulator (SMP I-cache race safe).
  - `PipaSwPacPatcher.{cpp,h}`, `SwPacPatcherBoard.h`, `SwPacPatcherTests.c` — Dynamic trap-once in-place patcher.
- **Audio, Power, Thermal, Misc:**
  - `PipaAudio.{cpp,h}`, `PipaAdsp.{cpp,h}`, `PipaAdspFirmware.c`, `PipaApr.{cpp,h}`, `PipaAprSysctl.c`, `PipaSound*.cpp`, `PipaWcd9380.{cpp,h}`, `Audio*.{h,c}`, `Wcd9380*.{h,c}`, `AprWindow.h`, `ShengAudioAbi.h` — ADSP/APR/WCD9380 audio stack.
  - `PipaThermal.{cpp,h}`, `ThermalBoard.h`, `ThermalTests.c` — TSENS/EPSS turbo governor.
  - `NativeBattery*.{cpp,h,c,md}`, `PipaFastCharge.{cpp,h}`, `FastCharge*.{h,c}`, `PipaPenCharger.{cpp,h}`, `PenCharger*.{h,c}` — Battery & charging.
  - `PipaCamera.{cpp,h}`, `Camera*.{h,c}`, `PipaVenus.{cpp,h}`, `Venus*.{h,c}`, `PipaSensorsSleep.{cpp,h}`, `SensorsSleep*.{h,c}`.
  - `Qcom{Glink,Mdt,Qmp,Rpmh,Scm,Smem,Smp2p}.{c,h}`, `SmmuBypass.h`, `ShengPlatformPower.cpp`, `KeyStoreProbe.cpp`, `SoftwareAesProbe.cpp`, `LinkStubs.c`, `FatVolume.{c,h}`.
  - `package/linux-log/{init.c,build-log-reader.py}` — Builds `reader.img` (`UXFILE01` `LOG.BIN`).

### `scripts/` — Build & Post-Processing Tools
- `check-pipa.py` — Validates `board.toml`, `kernel_args <= 1000` B, and all 19 wired drivers.
- `build-pipa-ufs.py` — Stages `NativeUfs.cpp` (includes real sequential `native_ufs_store_readv`).
- `build-pipa-armcpu.py` — Patches `ArmCpu.cpp` (`13a27d44`, 16-slot dynamic `armcpu_spi_ipi_base`: `944..959` on SM8250).
- `build-pipa-ath11k.py` — Builds `libPipaAth11kWifi.a` against `unixnu-deps/Ath12kWifi`.
- `build-adreno650.py`, `build-gop-legacy-display.py`, `build-hakios-metal.py`, `build-macos27-metal-addon.py`, `make-gpu-metal.sh` — GPU/Display/Metal build scripts.
- `rewrite-arm64e-pac.py` (+ `test-rewrite-arm64e-pac.py`) — Tier 1 static ARM64e PAC/LRCPC/PSTATE rewriter.
- `patch-xhci-single-ir.py` (+ `test-patch-xhci-single-ir.py`) — 11-site xHCI IR=0 patch + `Pipa USB HID Event Driver` personality.
- `seal-fileset-fips-hmacs.py`, `patch-xnu-entry-probe.py` — Post-link kernel sealing and panic screen.
- `extract-wifi-firmware.py` — Extracts QCA6390 Wi-Fi blobs (defaults to `linux-firmware` `05266`, blocks WOA `c8-00400`).
- `extract-bt-audio-firmware.py`, `extract-venus-firmware.py` — BT/audio/Venus extractors.
- `read-pipa-log.py` — Boots `reader.img` / unpacks `UXFILE01` `LOG.BIN`.
- **`make-macos-data-seed-linux.py`, `make-pipa-adt.py`** — **DO NOT MODIFY.**

### `patches/xnu-12377/` — Kernel Patches
- `01..03` — SW-PAC config, canonical pointers, `sleh_synchronous` hook.
- `04` — 4K / 512G user VA layout.
- `05` — Lockdown mode state public.
- `06` — SMP clean CPU TTEP.
- `07-trace-gpubundles-open-cs.patch` — Bounded GPU bundle VFS/mmap/munmap/CS trace (`[ws-iomfb]` hunk removed for `UniXNU 271650a`).
- `08` — `decmpfs` SW-PAC verify clean.
- `09` — Skip VMTC revalidate under SW-PAC.
- `10` — ARM64e IOKit `kactive` PTMF.
- `11` — `IODMACommand` non-coherent DMA.
- `12-gpu-addon-verify-recreate.patch` — 1 MiB chunked GPU addon write + `fsync` + readback verify + `unlink1` retry on `EIO`.

### `drivers/` & `userland-shims/`
- `drivers/PipaAth11kWifi/include/pipa_ath11k_abi.h` — ABI matching `Ath12kWifi b5c542a` (`phy_mode, mcs, nss, bw_code`).
- `drivers/{Adreno650,AdrenoMetal,GopFramebuffer,PipaNovatekTouch,PipaUfs,ShengHidInput}` — Submodule drivers.
- `userland-shims/wifi/{org.unixnu.wifi.supplicant.plist,wpa_supplicant.conf}` — `unixnu-wpa_supplicant` LaunchDaemon (auto-detects Wi-Fi interface name).
- `userland-shims/bluetooth/{org.unixnu.bluetooth.plist,start.sh}` — `bluetoothd` + `BlueTool` LaunchDaemon.
- `userland-shims/{audio,brightness,sep,statusbar}/` — macOS userspace shims.

---

## 5. Current Status & Next Steps

### Working & Verified on Hardware
- **USB Mouse + Display Black Screen Fix + SwPac** (`e0a4a45`).
- **Adreno 650 GPU + Touch (`INTID 240`, Y-flip)** (`usbfix58`).
- **Bluetooth (Classic + BLE encrypted) alongside Wi-Fi (`pipa-wifi=5`)** (`usbfix63`+ with mixed firmware).
- **Wi-Fi Radio (`ath11k` + `unixnu-wpa_supplicant`)** — captures 47–88 real BSS networks (`cc=EG`, `20+` channels).
- **120 Hz Display + Turbo Thermal** (`usbfix76`: `1800x2880@120(119)Hz`, EPSS turbo active).
- **Audio Kernel Side + 4× AW88261 Speakers** — `PipaApr` → `PipaSound: service 1 (ABI v2, full-duplex)`, `PipaAudio.driver` injected into `gpuaddon` (23 files) + `trustcache` (`451,540` B).

### Latest Build (`2026-12-20`, Flashed to `boot_b`)
- **Adreno 650 fault recovery + memory policy** (`drivers/Adreno650`, snapshot in [`patches/adreno650-pipa-local.patch`](patches/adreno650-pipa-local.patch)):
  - Full timeout-restart port (`NativeAdrenoRestart`, `native_adreno_set_restart`, `NativeAdrenoRing::busHalt/restart/idle/submitUnfenced`, `CpInit::run` 5-arg, `NativeAdrenoVm`/`Submit`/`Publish` + `tests/test_{cpinit,submit}.cpp`).
  - `patches/adreno650-explicit-contiguous-v129.patch` applied on `NativeAdrenoUserClient.cpp`.
  - Updated `package/GpuProbe.cpp`, `package/PipaHakiosMetalBridge.cpp`, `package/HakiosMetalBridgeBoard.h`, `package/HakiosMetalBridgeTests.c`.
  - Added reference patches for userspace `gpuaddon` rebuilds (macOS/CI): `patches/mesa/turnip-darwin-bo-retire-safe.patch`, `patches/metal/0018-gts7xlwifi-xr10-and-alignment.patch`, and [`docs/NATIVE-METAL-A650-ROADMAP.md`](docs/NATIVE-METAL-A650-ROADMAP.md).
- **USB / xHCI**:
  - `scripts/patch-xhci-single-ir.py` now runs `0/0` binary patches + `1/1` `__PRELINK_INFO` USB HID personality (using native `IR[0..2]` in `package/PipaUsbHost.cpp`).
  - `package/UsbHostBoard.h` updated with `vbus_in` / debounce hold fix (`cc=0xc8`).
- **Audio / Wi-Fi / Thermal / Battery**:
  - `package/PipaWcd9380.cpp` + `package/PipaSound.cpp`: v12 mic bring-up updates (plus `applyMicbiasMaskLocked` forward decl).
  - `package/PipaAirport.cpp` (AB-BA deadlock fix), `package/PipaEthernet.cpp`, `package/BootWatchdogPolicy.c` (`wdutil`/`cwscan`/`wifilog` diagnostics).
  - `package/A650Gmu.{c,h}`, `package/PipaThermal.cpp`, `package/ThermalBoard.h`, `package/NativeBattery.{cpp,Board.h}` synced from latest docs/improvements.
  - `board.toml`: `ca-triple-buffer=1`, `ca-free-wakeup=1` (`macos-27.3` `kernel_args` `970/1000` B, `install` `983/1000` B; `offline-hid-home=1`, `pipa-wcd9380=4`, `pipa-thermal=1` removed from `board.toml`).
- **Built & flashed artifacts (`boot_b` on `7be39ba8`):**
  - `libAdreno650.a`: `1,223,080` B — SHA256 `dc539d81b021653e3f4ca243fc115f6c409250b1207dc8bde6e39b1dcd3cd62a`
  - `kernel.macho` (raw): `143,163,392` B — SHA256 `9d7f89269418395971576808e3faabf6900ed349bd24efd3a3490016bd833f9b`
  - `kernel.macho` (final, packed): `143,163,392` B — SHA256 `2739226c8aa115276da9c43efc311467ea82772fc9381976f9ee6e081beb484e`
  - `payload.img`: `192,937,984` B — SHA256 `09e030521b1b6ceca240dde2bdc0e7b4ad6ea544cb1e244acaa34cf6779bdc05` (preserves 23-file `gpuaddon` `16,389,848` B + `trustcache` `451,540` B)
  - `boot.img`: `195,753,984` B (`≤ 192 MB`) — SHA256 `455530781d50aa30edad68688138762160765dab1bac7a9ec91811fa6f3a0f6e`

### Open Items to Check After Boot Test
1. Verify `Adreno650` timeout-restart recovery & `ca-triple-buffer=1` / `ca-free-wakeup=1` stability on hardware.
2. Verify USB Mass Storage (`SanDisk 3.2Gen1`) enumeration/mount with native `IR[0..2]`.
3. Check Wi-Fi diagnostics (`===WDUTIL===`, `===CWSCAN===`, `===WIFILOG===`) and `PipaAirport` AB-BA fix.
4. Check `PipaAudio.driver` + `WCD9380` v12 mic telemetry.
5. Rebuild `gpuaddon` on macOS/CI with `patches/mesa/turnip-darwin-bo-retire-safe.patch` and `patches/metal/0018-gts7xlwifi-xr10-and-alignment.patch` (or migrate toward [`docs/NATIVE-METAL-A650-ROADMAP.md`](docs/NATIVE-METAL-A650-ROADMAP.md)) to fix transparent/blank AppKit/Terminal windows.
