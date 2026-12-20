# UniXNU-pipa-macos27

Multi-OS **UniXNU** device repository (Format 2) for the **Xiaomi Pad 6 (`pipa`, Qualcomm SM8250-AC / Snapdragon 870)** supporting four Apple OS profiles:

| Profile (`board.toml`) | CLI Flag | Arch / XNU | Defconfig | `kernel_args` | Status |
| --- | --- | --- | --- | --- | --- |
| `ipados-17.7.11-21H461` (default) | `--os 17` | `arm64`, `xnu-10063.141.1` | `configs/pipa_defconfig` | 951 / 1000 B | Upstream baseline hardware-proven on `pipa`; new drivers host-verified only |
| `ipados-26.5.2-23F84` (`iPad17,3`) | `--os 26` | `arm64e`, `xnu-12377.121.6`, `HAS_SW_PAC` | `configs/pipa_ipados26_defconfig` | 772 / 1000 B | Host/static-verified only (untested on hardware) |
| `ipados-27.0.1-24A446` (`iPad17,3`) | `--os 27` | `arm64e`, `xnu-12377.121.6`, `HAS_SW_PAC` | `configs/pipa_ipados27_defconfig` | 892 / 1000 B | Host/static-verified only (untested on hardware) |
| `macos-27.3-26C5035r` (`Mac17,11`) | `--os macos-27` | `arm64e`, `xnu-12377.121.6`, `HAS_SW_PAC` | `configs/pipa_macos_defconfig` | 970 / 1000 B | Hardware-booted; GPU recovery, USB, Wi-Fi & Audio v12 active (see [`AGENTS.md`](AGENTS.md)) |

> **Honest Build-Tested vs Hardware-Untested Status**
> - **Proven on hardware (upstream `xVanTuring/UniXNU-pipa`, iPadOS 17.7.11):** Mu-Silicium `uefi-pipa` menu, 8-core SMP (4× Cortex-A55 E-cluster + 4× Cortex-A77 P-cluster), UFS 3.1 root, Adreno 650 GPU + Metal/Turnip, Novatek NT36532 touch, PM8150 side buttons, ramoops log capture.
> - **Verified statically / by host unit tests in this repository (NOT yet hardware-booted on tablet):**
>   - Format 2 SoC/board/component/archive/patch/payload resolution across all 4 OS profiles (`ipados-17.7.11-21H461`, `ipados-26.5.2-23F84`, `ipados-27.0.1-24A446`, `macos-27.3-26C5035r`)
>   - `uefi-pipa` preflight (`scripts/check-pipa.py`: 42 descriptors, 97/97 vendor inputs, splash region in `Display Reserved`, 18/18 integrated drivers wired, 3-tier SW-PAC stack, XNU 12377 patches, rootfs pipeline, multi-boot toolkit, and GitHub Actions CI workflow present)
>   - Standalone ADT generation (`scripts/make-pipa-adt.py`) for `--ipad-identity`, `--ipad27-identity`, and `--macos-identity` (all 8 CPUs at real SM8250 19.2 MHz hardware timebase)
>   - 3-tier **Software PAC + ARMv8.3/v8.4+ Compatibility Layer** (`HAS_SW_PAC`) for ARMv8.2-A SM8250:
>     - Tier 1 offline static ARM64e Mach-O / fileset / `dyld_shared_cache_arm64e` (incl. `.01`/`.02`/`.symbols` subcaches) rewriter (`scripts/rewrite-arm64e-pac.py`, 14/14 Python tests PASS) + one-command rootfs pipeline (`scripts/prepare-arm64e-rootfs.py`, 3/3 Python tests PASS)
>     - Tier 2 trap-once dynamic in-place code patcher (`PipaSwPacPatcher` — PAC/AUT/XPAC/BRAA/BLRAA/RETAA/LDRAA + `FEAT_LRCPC` `LDAPR*` + `MSR DIT/SSBS #imm`, `SwPacPatcherTests.c` PASS)
>     - Tier 3 EL0+EL1 trap emulator (`PipaSwPac` — PAC/QARMA-64 + `FJCVTZS` + `FEAT_LRCPC` + pure-integer `FEAT_FCMA` `FCADD`/`FCMLA` + `FEAT_FlagM` `CFINV`/`RMIF`/`SETF8`/`SETF16` + `DIT`/`SSBS`, `SwPacTests.c` PASS) + `patches/xnu-12377/{series,01..03}` (`git apply --stat` clean)
>   - All integrated SM8250 peripheral drivers (**100% DTS hardware coverage**: `NativeBattery` + Batch 1 + Batch 2 + Batch 3 `PipaVenus`, `PipaDisplay`, `PipaDisplayPort` + Track A `PipaCamera`): **24 standalone C11 host tests** (+ `A650GmuTests` in CI) compiled & executed cleanly under GCC 15 (`-std=c11 -O2 -Wall -Wextra -Werror`, 0 warnings), firmware extractors verified against local stock firmware (zero proprietary blobs tracked in Git).
>   - Safe `--dry-run`-default **Multi-OS Dual-Boot Toolkit** ([`docs/MULTIBOOT.md`](docs/MULTIBOOT.md), `scripts/setup-multiboot.py`, 7/7 Python tests PASS) and **GitHub Actions CI** (`.github/workflows/ci.yml`: `host-verify` + `uefi-build`).
> - **Known remaining build/hardware caveats (tracked transparently):**
>   - **Hardware untested:** Neither the 3-tier SW-PAC stack (`arm64e` on ARMv8.2-A SM8250) nor the new Batch 1/2/3 peripheral drivers have been booted on physical tablet silicon yet.
>   - **macOS build host required for full kernel/display/IPSW build:** The Linux host used to prepare this repo lacks LLVM/LLD 22 (`clang`/`lld-link`/`llvm-lib`/`llvm-rc`), `dtc`, `mtools`, Xcode 26.6, and Apple IPSWs.
>   - **`xnu-12377` display bindings & `sleh.c` patch context:** `scripts/build-gop-legacy-display.py` still carries iPadOS 17.7.11 (`arm64-apple-ios17.0` / `0xfffffff0...`) class bindings; linking the display stack against `xnu-12377` (`ipados-26/27` / `macos-27`) requires generating `26C5035r`/`24A446` class fixtures from the fetched kernelcache (analogous to `UniXNU-sheng`'s `build-gop-legacy-display-27.py`). Additionally, `patches/xnu-12377/03-sw-pac-sleh-synchronous.patch` should have its `sleh_synchronous` context refreshed against fetched `xnu-12377.121.6` `osfmk/arm64/sleh.c` on the macOS build host (especially for iPadOS 26/27 profiles that do not apply `xnuconfig-timebase-trap-count.patch`).

---

## 3-Tier Software PAC + ARMv8.3+ Layer (`HAS_SW_PAC` for SM8250 ARMv8.2-A)

Qualcomm SM8250 (Kryo 585: 4× Cortex-A55 + 4× Cortex-A77) implements **ARMv8.2-A** and lacks hardware `FEAT_PAuth` (`ID_AA64ISAR1_EL1.{APA,API,GPA,GPI} == 0`). Because iPadOS 26/27 and macOS 27 ship `arm64e` kernel/userspace binaries containing non-HINT ARMv8.3+ instructions (`PAC*`/`AUT*`/`XPAC*`/`PACGA`/`BRAA*`/`BLRAA*`/`RETAA/B`/`ERETAA/B`/`LDRAA/B`/`FJCVTZS`) and PAC key system registers (`AP*Key*_EL1`), all three `xnu-12377` defconfigs enable `CONFIG_XNU_SW_PAC=y` (`HAS_SW_PAC`) backed by three cooperating tiers:

| Tier | Component | Role | Boot / CLI Control |
| --- | --- | --- | --- |
| **Tier 1 (Offline Static + Rootfs Pipeline)** | `scripts/rewrite-arm64e-pac.py`, `scripts/prepare-arm64e-rootfs.py` (+ `test-*.py`) | Rewrites `arm64e` Mach-O, fileset kext, and `dyld_shared_cache_arm64e` (incl. split `.01`/`.02`/`.symbols` subcaches) `__text` sites offline (strictly skipping `LC_DATA_IN_CODE` ranges, `LDR`-literal pools, and out-of-range `LDRAA/B`) into native ARMv8.2-A instructions (`RET`, `BR`, `BLR`, `NOP`, `LDR`/`LDUR`, `LDARB`/`LDARH`/`LDAR`, `MSR DIT/SSBS #imm -> NOP`) while reporting exact Tier-3 fallback counts (`FCADD`/`FCMLA`/`FlagM`/`DIT`/`SSBS` sysregs). One-command rootfs pipeline walks an extracted IPSW/rootfs staging dir and emits a SHA-256 JSON manifest + `codesign`/`ldid`/`trustcache` recipe. | `python3 scripts/prepare-arm64e-rootfs.py <rootfs> --output-dir <out> --verify --stats --manifest manifest.json -j $(nproc)` |
| **Tier 2 (Trap-Once Dynamic)** | `package/SwPacPatcherBoard.h`, `package/PipaSwPacPatcher.{h,cpp}`, `package/SwPacPatcherTests.c` | Invoked lock-free from Tier 3 on eligible canonical-mode traps (`RETAA/B`, `BRAA*/BLRAA*`, non-HINT `PAC*/AUT*/XPAC*`, in-range `LDRAA/B`, `FEAT_LRCPC` `LDAPRB/H/32/64 -> LDARB/H/32/64`, `MSR DIT/SSBS #imm -> NOP`): resolves VA→PA via hardware `AT S1E0R/S1E1R` + `PAR_EL1`, validates Normal Cacheable DRAM bounds, atomically CAS-patches the kernel direct-map alias (`phystokv(pa)`), and synchronizes caches (`dsb ish; dc cvau; dsb ish; ic ivau; dsb ish; isb`). Strictly disabled in `sw-pac=qarma` mode or for `ERETAA/B`, `PACGA`, `FJCVTZS`, `FCMA`, `FlagM`, sysreg `DIT`/`SSBS`, and out-of-range `LDRAA/B`. | `sw-pac-rewrite=1` (enabled in arm64e overrides) |
| **Tier 3 (EL0+EL1 Trap Emulator + XNU 12377 Patches)** | `package/SwPacBoard.h`, `package/PipaSwPac.{h,cpp}`, `package/SwPacTests.c`, `patches/xnu-12377/{series,01..03}` | Suppresses `AP*Key*_EL1` MSR writes & `SCTLR_PAC_KEYS_ENABLED` while deriving boot-random `native_pac_keys` from `CNTPCT_EL0`; routes `vm_shared_region_slide_part_v5()` pointer signing through `pipa_swpac_sign_user_ptr()`; hooks `sleh_synchronous()` (EL0 + non-reentrant per-CPU EL1 guard) to emulate all ARMv8.3/v8.4+ PAC/AUT/XPAC/PACGA/BRAA/BLRAA/RETAA/ERETAA/LDRAA/B (canonical or 5-round software QARMA-64), pure-integer IEEE-754 `FJCVTZS`, `FEAT_LRCPC` (`LDAPR*`), pure-integer `FEAT_FCMA` (`FCADD`/`FCMLA` scalar/vector/indexed), `FEAT_FlagM` (`CFINV`/`RMIF`/`SETF8`/`SETF16`), and `DIT`/`SSBS` sysreg + PSTATE forms. | `sw-pac=canonical` (default) \| `sw-pac=qarma` \| `sw-pac=off` |

---

## Repository Layout

| Path | Purpose |
| --- | --- |
| `board.toml` | Format 2 board definition (`ipados-17.7.11-21H461` default + `ipados-26.5.2-23F84`, `ipados-27.0.1-24A446`, `macos-27.3-26C5035r`) |
| `feeds.toml` | Local SM8250 SoC feed (`socs/sm8250`) |
| `socs/sm8250/` | SM8250 SoC profile (`soc.toml`, `configs/sm8250.config`, `dts/sm8250.dtsi`, `patches/xnu/series`) |
| `dts/pipa.dts` | Board hardware DTS (`xiaomi,pipa`, DRAM `0x80000000+0x980000000`, includes `sm8250.dtsi`) |
| `configs/pipa_defconfig` | Kernel defconfig for iPadOS 17.7.11 (`arm64`) |
| `configs/pipa_ipados26_defconfig` | Kernel defconfig for iPadOS 26.5.2 (`arm64e`, `CONFIG_XNU_SW_PAC=y`) |
| `configs/pipa_ipados27_defconfig` | Kernel defconfig for iPadOS 27.0.1 (`arm64e`, `CONFIG_XNU_SW_PAC=y`) |
| `configs/pipa_macos_defconfig` | Kernel defconfig for macOS 27.3 (`arm64e`, `CONFIG_XNU_SW_PAC=y`) |
| `patches/xnu-12377/` | XNU 12377 `HAS_SW_PAC` patch series (`series`, `01-sw-pac-config-and-keys.patch`, `02-sw-pac-canonical-pointers.patch`, `03-sw-pac-sleh-synchronous.patch`) |
| `scripts/rewrite-arm64e-pac.py` | Tier 1 offline static ARM64e PAC/LRCPC/PSTATE rewriter (`scripts/test-rewrite-arm64e-pac.py`, 14 tests) |
| `scripts/prepare-arm64e-rootfs.py` | One-command Tier 1 rootfs / IPSW / `dyld_shared_cache` staging pipeline (`scripts/test-prepare-arm64e-rootfs.py`, 3 tests) |
| `scripts/setup-multiboot.py` | Safe `--dry-run`-default GPT multi-OS dual-boot planner (`docs/MULTIBOOT.md`, `scripts/test-multiboot.py`, 7 tests) |
| `docs/WIFI_BT_HANDOFF.md` | Current macOS 27.3 Wi-Fi, Bluetooth, GPU & Touch hardware status, temporary diagnostics, and next steps |
| `docs/NATIVE-METAL-A650-ROADMAP.md` | NativeMetal migration roadmap for Xiaomi Pad 6 (`pipa`, Adreno 650) |
| `.github/workflows/ci.yml` | GitHub Actions CI (`host-verify` + conditional `uefi-build`) |
| `.github/workflows/macos-build.yml` | GitHub Actions Apple Silicon (`macos-26`) workflow building `iPadOS 17.7.11`, `iPadOS 27.0.1`, and `macOS 27.3` with Tier 1 SW-PAC and `boot.img` packing via private release `uefi-pipa-v1` |
| `scripts/make-pipa-adt.py` | Standalone Apple Device Tree generator (`--ipad-identity`, `--ipad27-identity`, `--macos-identity`) |
| `scripts/check-pipa.py` | Preflight verifier for `uefi-pipa`, `board.toml` (all 4 OS profiles), timebase/userdata checks, `NativeBattery`, 18 integrated drivers, 3-tier SW-PAC, multi-boot & CI |
| `scripts/package.sh` | Standard UniXNU Format 2 packaging entrypoint (`--os 17`, `--os 26`, `--os 27`, or `--os macos-27`) |
| `scripts/kernel-round.sh` | Automated build + `fastboot boot` + ramoops log capture (`--os 17`, `--os 26`, `--os 27`, or `--os macos-27`) |
| `scripts/uefi-round.sh` | Automated `uefi-pipa` firmware build + menu `fastboot boot` round |
| `package/` | Board probes, `NativeBattery`, 17 integrated SM8250 peripheral + SW-PAC drivers, `BootRamoops`, and host C11 unit tests |
| `drivers/PipaAth11kWifi/` | Standalone QCA6390 hw2.0 (`ath11k_pci`) Wi-Fi driver kit (`scripts/build-pipa-ath11k.py`) |

---

## SM8250 19.2 MHz vs 24 MHz Timebase Reconciliation

SM8250's architectural generic timer (`CNTFRQ_EL0`) ticks at **19.2 MHz (`19200000` Hz)** (`sm8250.dtsi` `timer@17c20000`). macOS 27 and iPadOS 26/27 userspace (CoreAudio, Swift clocks, QuartzCore) expect Apple Silicon's **24 MHz (`24000000` Hz)** timebase.

- Both `socs/sm8250/dts/sm8250.dtsi` and `scripts/make-pipa-adt.py` keep the **real hardware `timebase-frequency = 19200000`** so the kernel's hardware counter frequency is truthful.
- All three `xnu-12377` overrides (`ipados-26.5.2-23F84`, `ipados-27.0.1-24A446`, `macos-27.3-26C5035r`) pass `timebase-hz=24000000` (with `timebase-user=1` on macOS 27).
- UniXNU's `native_virtual_timebase()` reads the 19.2 MHz hardware frequency from ADT and computes the exact rational scale factor **`5/4` (`24000000 / 19200000`)**.

---

## Verified Hardware Parameters (Xiaomi Pad 6 `pipa`)

| Subsystem | Verified Value | Source |
| --- | --- | --- |
| SoC & CPUs | SM8250-AC: `cpu0..3` Cortex-A55 (`0x000..0x300`, E), `cpu4..7` Cortex-A77 (`0x400..0x700`, P) | `sm8250.dtsi` |
| GICv3 | GICD `0x17a00000` (`0x10000`), GICR `0x17a60000` (`0x100000`, stride `0x20000`) | `sm8250.dtsi` |
| Arch Timer | 19.2 MHz (`19200000` Hz), PSCI `smc` | `sm8250.dtsi` |
| UFS 3.1 | `ufshc@1d84000` (`0x3000`), SPI 265, SMMU streams `0x0e0`/`0x4e0` | `sm8250.dtsi` |
| Userdata (`sda34`) | LBA `0x293000..0x1d387fa` @ 4096 B/LBA = **106.59 GiB** (`data_gib = 84` for macOS 27 / iPadOS 27) | Tablet GPT |
| DRAM | Base `0x80000000`, span `0x980000000` (16 GB upgrade); `owned_memory_size = 0x170000000` (5.75 GiB) | Android `/memory` |
| UEFI FD | Base `0x9FC00000`, size `0x300000` (3 MiB); `cont_splash_region@9c000000+0x2300000` inside `Display Reserved` | `uefi-pipa` |
| Battery | PM8150B (SPMI USID 2): FG SOC `0x240`, FG Info `0x241`, FG MEMIF `0x243`, SMB5 `0x210..0x216`, 8840 mAh | `pipa.dts`, `NativeBatteryBoard.h` |
| Touch & Stylus | Novatek NT36532 on QUPv3 wrap0 SE4 (`0x00990000`), TLMM GPIO 8..11 + IRQ GPIO 39; `nuvolta,rx1665` charger | `TouchBoard.h`, `PenChargerBoard.h` |
| Display / DP / GPU | Dual-DSI 1800×2880 (`mdss_dsi_m82_36_02_0a`, 60/90/120/144 Hz), MDSS DP `0x0ae90000` + QMP v4 Combo PHY `0x088e8000`, Adreno 650 (`0x06050002`) | `DisplayBoard.h`, `DisplayPortBoard.h`, `GpuPowerBoard.h` |
| Video Codec | SM8250 Venus Iris2 (`0x0aa00000`, HFI v6xx/v4, `venus.mbn` Xtensa ELF32) | `VenusBoard.h` |
| Cameras (CAMSS) | `camcc@0x0ad00000`, rear 13 MP `ovti,ov13b10` (`cci0_i2c0` @ `0x10`, CSIPHY1→CSID0→VFE0), front 8 MP DTBO `qcom,cam-sensor` / `hi846` (`cci1_i2c1` @ `0x20`/`0x21`, CSIPHY4→CSID2→VFE_LITE0) | `CameraBoard.h`, `dtbo_16.dts` |

---

## Host Requirements & Build Commands

### Required Host Tools

| Step | Required Tools | Notes |
| --- | --- | --- |
| Preflight, ADT & Tier 1 PAC rewriter | `python3` (>= 3.11), `git` | Works on Linux or macOS |
| UEFI firmware (`uefi-pipa`) & UniXNU `.efi` package | `clang`, `lld-link`, `llvm-lib`, `llvm-rc` (LLVM/LLD 22 via `CLANG_BIN`), `make`, `python3` | `CLANGPDB` EDK II build |
| Format 2 DTS → DTB & FAT payload | `dtc`, `mtools` (`mformat`, `mcopy`) | |
| iPadOS 17.7.11 kernel on Linux | `sudo scripts/linux/setup-toolchain.py` (`cmake`, `ninja`, `make`, `unifdef`, `lzfse`, LLVM, migcom, iig) | See `UniXNU/docs/building.md` |
| iPadOS 26/27 & macOS 27 (`xnu-12377`) kernel & Data seed | macOS host with **Xcode 26.6** (`xcrun --sdk macosx`), `hdiutil`/`diskutil` | Requires matching Apple IPSW (`23F84`, `24A446`, or `26C5035r`) |

### Preflight, Tier 1 Rewriter & Profile Inspection

```sh
# 1. Static firmware + all 4 OS profiles + NativeBattery + 17 drivers + 3-tier SW-PAC preflight
UNIXNU_UEFI=../unixnu-deps/uefi-pipa python3 scripts/check-pipa.py

# 2. Tier 1 offline ARM64e PAC rewriter, rootfs pipeline & multi-boot planner self-tests
python3 scripts/test-rewrite-arm64e-pac.py
python3 scripts/test-prepare-arm64e-rootfs.py
python3 scripts/test-multiboot.py

# 2b. Preview safe --dry-run multi-OS GPT dual-boot layout (see docs/MULTIBOOT.md)
python3 scripts/setup-multiboot.py --storage 128gb --preset dual-android-unixnu --unixnu-os 27

# 3. Standalone ADT generation (iPadOS 17, iPadOS 27, macOS 27)
python3 scripts/make-pipa-adt.py --ipad27-identity --dram-size 0x980000000 \
  --owned-memory-size 0x170000000 --owned-memory-excluded-ranges 64 --loader-inputs \
  --packed-data-ramdisk --trust-cache --gpu-addon --root-policies \
  --unique-chip-id 0123456789abcdef --chip-id 8142 --output build/pipa/boot/ipados27.adt

python3 scripts/make-pipa-adt.py --macos-identity --dram-size 0x980000000 \
  --owned-memory-size 0x170000000 --owned-memory-excluded-ranges 64 --loader-inputs \
  --packed-data-ramdisk --trust-cache --gpu-addon --root-policies \
  --unique-chip-id 0123456789abcdef --chip-id 6050 --output build/pipa/boot/macos27.adt

# 4. Resolve profiles via UniXNU
cd ../unixnu-deps/UniXNU
./unixnu defconfig pipa_defconfig -D ../../unixnu-pipa-macos27
./unixnu defconfig pipa_ipados26_defconfig -D ../../unixnu-pipa-macos27 --os 26
./unixnu defconfig pipa_ipados27_defconfig -D ../../unixnu-pipa-macos27 --os 27
./unixnu defconfig pipa_macos_defconfig -D ../../unixnu-pipa-macos27 --os macos-27
```

### GitHub Actions Apple Silicon macOS Build (`macos-build.yml`)

Private `DevEslam1/UniXNU-pipa-macos27` includes [`.github/workflows/macos-build.yml`](.github/workflows/macos-build.yml) to build `iPadOS 17.7.11`, `iPadOS 27.0.1`, and `macOS 27.3` on GitHub's `macos-26` (Apple Silicon) runner using verified `SILICIUM_UEFI.fd` and `pipa.dtb` stored on private GitHub Release `uefi-pipa-v1` (keeping git history 100% blob-free):

```sh
# Build all 3 OS profiles in parallel (iPadOS 17.7.11, iPadOS 27.0.1, macOS 27.3)
gh workflow run macos-build.yml -R DevEslam1/UniXNU-pipa-macos27 -f os_profile=all

# Or target a single profile with optional overrides:
gh workflow run macos-build.yml -R DevEslam1/UniXNU-pipa-macos27 \
  -f os_profile=ipados-27.0.1 \
  -f enable_swpac_tier1=true \
  -f uefi_release_tag=uefi-pipa-v1
```

### Full Build (on a host with LLVM 22 + Xcode 26.6 / Linux toolchain)

```sh
# Select --os 17, --os 26, --os 27, or --os macos-27
./unixnu build package -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build firmware -D ../../unixnu-pipa-macos27 --uefi ../uefi-pipa --os macos-27
./unixnu fetch -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu ipsw fetch -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build kernel payload -D ../../unixnu-pipa-macos27 --os macos-27
./unixnu build userdata -D ../../unixnu-pipa-macos27 --os macos-27 --dry-run
./unixnu bootimg -D ../../unixnu-pipa-macos27 --uefi ../uefi-pipa --dtb ../uefi-pipa/Resources/DTBs/pipa.dtb --os macos-27
```

---

## Integrated Drivers & SW-PAC Modules (`package/`, `drivers/`, `scripts/`)

| Subsystem | Files | Boot Arg | Host / Build Verification | Hardware Status |
| --- | --- | --- | --- | --- |
| Battery (PM8150B FG/SMB5) | `NativeBattery.cpp`, `NativeBatteryBoard.h`, `NativeBatteryTests.c`, `NativeBatteryReview.md` | `pipa-battery=<0..2>` | `NativeBatteryTests.c` PASS | Untested on hardware |
| USB Host (DWC3/xHCI) | `PipaUsbHost.{h,cpp}`, `UsbHostBoard.h`, `UsbHostTests.c` | `pipa-usb=<0..5>` | `UsbHostTests.c` PASS | Untested on hardware |
| Thermal & EPSS CPUFreq | `PipaThermal.{h,cpp}`, `ThermalBoard.h`, `ThermalTests.c` | `pipa-thermal=<0..2>` | `ThermalTests.c` PASS | Untested on hardware |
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
| Hardware Video Codec (Venus Iris2 / HFI) | `PipaVenus.{h,cpp}`, `VenusBoard.h`, `VenusTests.c`, `scripts/extract-venus-firmware.py` | `pipa-venus=<0..4>` | `VenusTests.c`, `extract-venus-firmware.py --check` PASS | Untested on hardware |
| Native MDSS/DPU + Dual-DSI Display (60–144 Hz) | `PipaDisplay.{h,cpp}`, `DisplayBoard.h`, `DisplayTests.c` | `pipa-display=<0..4>`, `pipa-display-hz=<60\|90\|120\|144>` | `DisplayTests.c` PASS | Untested on hardware |
| USB-C DisplayPort Alt Mode (DP 1.4) | `PipaDisplayPort.{h,cpp}`, `DisplayPortBoard.h`, `DisplayPortTests.c` | `pipa-dp=<0..4>`, `pipa-dp-orient=<1\|2>` | `DisplayPortTests.c` PASS | Untested on hardware |
| Rear & Front Cameras (CAMSS / OV13B10 + Hi-846 DTBO) | `PipaCamera.{h,cpp}`, `CameraBoard.h`, `CameraTests.c` | `pipa-camera=<0..4>` | `CameraTests.c` PASS | Untested on hardware |
| SW-PAC Tier 1 Rewriter & Rootfs Pipeline | `scripts/rewrite-arm64e-pac.py`, `scripts/prepare-arm64e-rootfs.py` (+ `test-*.py`) | Offline CLI | 14/14 + 3/3 Python `unittest` PASS | Untested on hardware |
| SW-PAC Tier 2 Dynamic In-Place Patcher | `PipaSwPacPatcher.{h,cpp}`, `SwPacPatcherBoard.h`, `SwPacPatcherTests.c` | `sw-pac-rewrite=<0\|1>` | `SwPacPatcherTests.c` PASS | Untested on hardware |
| SW-PAC Tier 3 EL0+EL1 Trap Emulator & XNU 12377 Patches | `PipaSwPac.{h,cpp}`, `SwPacBoard.h`, `SwPacTests.c`, `patches/xnu-12377/` | `sw-pac=<canonical\|qarma\|off>` | `SwPacTests.c` PASS, `git apply --stat` PASS | Untested on hardware |
| Multi-OS Partitioning / Dual-Boot Toolkit | `docs/MULTIBOOT.md`, `scripts/setup-multiboot.py`, `scripts/test-multiboot.py` | `--dry-run` CLI | 7/7 Python `unittest` PASS | Dry-run planner (host-verified) |
| Quiet Ramoops & Daemon-Trim Policy | `BootRamoops.c`, `BootWatchdogPolicy.c`, `PerfPolicyTests.c` | `ramoops-quiet=1`, `trim-daemons=1`, `pipa-perf=1` (opt-in) | `PerfPolicyTests.c` PASS | Untested on hardware |
| GitHub Actions CI (`host-verify` + `uefi-build`) | `.github/workflows/ci.yml` | GitHub Actions | YAML & local command parity PASS | Runs on `ubuntu-latest` |

### Max Performance Opt-In Boot-Arg Presets

Default `board.toml` `kernel_args` keep full bring-up diagnostics (100 ms `BootRamoops` flush, 10 s telemetry rows, and debug logs) **enabled by default** until real Xiaomi Pad 6 bring-up testing completes. Once verified on hardware, pass any combination of the opt-in performance boot args via `--kernel-arg`:

| Boot Arg (opt-in, default `0`) | Subsystem | Effect |
| --- | --- | --- |
| `pipa-perf=1` | Unified preset (`BootRamoops`, `BootWatchdogPolicy`) | Enables `ramoops-quiet=1` + `trim-daemons=1` in one flag while preserving 100% of crash/panic/fastboot dumps |
| `ramoops-quiet=1` | `BootRamoops.c` | Reduces periodic ramoops flush from `100 ms` to `2000 ms` (20× fewer wakeups) and suppresses 10 s periodic telemetry rows; crash/panic/Vol± fastboot dumps remain 100% active |
| `trim-daemons=1` | `BootWatchdogPolicy.c` | Suppresses 13 non-essential Apple background daemons that cannot function on non-Apple hardware (`mds`, `mds_stores`, `cloudd`, `bird`, `analyticsd`, `diagnosticd`, `spindump`, `suggestd`, `triald`, `photoanalysisd`, `mediaanalysisd`, `assistantd`, `siriactionsd`) via `disabled.plist` |
| `pipa-display-hz=120` | `PipaDisplay` | Selects 120 Hz panel refresh preset + DPU SSPP zero-copy physical scanout path (`pipa_display_present_phys`) |
| `pipa-thermal-perf=1` | `PipaThermal` | Turbo EPSS thermal profile: full 3.19 GHz Prime / 2.42 GHz Gold boost below 75 °C, smooth ramp 75–92 °C, hard safety clamp ≥ 95 °C |
| `pipa-sleep-perf=1` | `PipaSensorsSleep` | Low-latency PSCI idle governor: shallow CPU sleep (`0x40000004`) under interactive load, deeper cluster sleep (`0x4100c244`) only on extended idle |

Example max-performance payload build:

```sh
./unixnu build payload -D ../../unixnu-pipa-macos27 --os macos-27 \
  --kernel-arg pipa-perf=1 \
  --kernel-arg pipa-display-hz=120 \
  --kernel-arg pipa-thermal-perf=1 \
  --kernel-arg pipa-sleep-perf=1
```

**In-OS UI Smoothness Tip (iPadOS 27 / macOS 27):** On first boot, enabling **Settings → Accessibility → Display → Reduce Transparency** and **Settings → Accessibility → Motion → Reduce Motion** eliminates multi-pass backdrop blur compositing and spring animations, substantially reducing GPU/WindowServer frame times on Adreno 650.

### Proprietary Firmware Handling

**No proprietary firmware blobs, IPSWs, DMGs, or secrets are ever committed to this repository.** All vendor firmware binaries (`a650_gmu.bin`, `a650_sqe.fw`, `a650_zap.elf`, `novatek_nt36532_m82_fw_tm.bin`, QCA6390 Wi-Fi/BT firmware, AW88261 ACF, ADSP ELF, `venus.mbn`) are extracted locally into `.cache/firmware/` (gitignored):

```sh
python3 scripts/extract-wifi-firmware.py --verify
python3 scripts/extract-bt-audio-firmware.py --check
python3 scripts/extract-venus-firmware.py --check
```

---

## License

## HakiOS-Informed Shims & Opt-In Direct Adreno 650 Metal

- **Phase 1A — Wi-Fi / `IONetworkStack` & Userland SEP/KeyStore Shim:**
  - `package/PipaWifiPcie.{h,cpp}` + `package/WifiPcieBoard.h`: Darwin `IONetworkStack` (`configd`/`InterfaceNamer` `*QUIET*`) and `IO80211Controller` (`wifid`/`SystemConfiguration`) hardening (opt-in `pipa-netstack=1`, default-safe class names).
  - `userland-shims/sep/`: `AppleKeyStore` userland shim (`pipa_sep_shim.{h,c}`, `keychain_roundtrip.c`, `package/SepShimTests.c`) implementing all 20 Darwin AKS selectors (`0x00..0x73`), DER state/config encoding, and lock-state gating.
- **Phase 1B — Audio HAL Hardening & Userland Shims (`brightness`, `statusbar`, `audio`):**
  - `package/PipaAudio.{h,cpp}` & `package/PipaWcd9380.{h,cpp}`: Darwin 26/27 VirtualAudio descriptors (`Speaker`/`Hawking`/`Codec`), 48 dB linear-dB volume mapping with `-12.0 dB` safe cap + 500 ms PCM silence guard, and WCD9380 4-mic `'MCCs'` mapping (`MICBIAS1..4` @ `2750 mV`).
  - `userland-shims/{brightness,statusbar,audio}/` + `package/UserlandShimsTests.c`: CoreBrightness/BLS watchdog guard (`PipaBacklight`), `NativeBattery` statusbar telemetry & `StatusKitUI` policy, and CoreAudio `AudioServerPlugIn` HAL (`PipaAudioHAL.plist`).
- **Phase 2 — Opt-In Direct Adreno 650 Metal (`pipa-metal=hakios`):**
  - Default remains **`pipa-metal=turnip`** (Mesa Turnip / `AdrenoMetal`); pass `pipa-metal=hakios` to opt in.
  - `drivers/PipaHakiosMetal/` (`A650MetalBoard.h`, `PipaHakiosMetal.{h,c}`, `scripts/build-hakios-metal.py --check`): Adreno 650 (`a6xx_gen3`, `0x06050002`, 1152 KiB GMEM, 3 CCUs, `96x16` tile align, `has_lpac=0`, UBWC 4.0, 12 Mesa `a650` magic regs) PM4/GMEM/UBWC runtime.
  - `package/PipaHakiosMetalBridge.{h,cpp}`: kernel `IOUserClient` bridge implementing selectors `0x7e` (IOSurface import), `0x7d`/`0x7b` (userptr import), and `0x7f` (zero-copy `PipaDisplay` scanout via weak-imported `pipa_display_present_phys()`).

### Third-Party Attributions & Licenses

- Core board files: **BSD-2-Clause-Patent** (see [LICENSE](LICENSE)).
- HakiOS Darwin IOKit/daemon ABI conventions & `hakios-metal` architecture: informed by `oosexgang/hakios-xnu-kernel` (`NOTICE.md`; **MIT** for `components/metal/plugin`, **APSL-2.0** for `drivers/iokit` & `components/{audio,brightness,statusbar,sep}`).
- Adreno 650 (`a6xx_gen3`) hardware constants & magic registers: verified against Mesa Freedreno (`freedreno_devices.py` `a650`, `a6xx.xml`; **MIT**, see [drivers/PipaHakiosMetal/LICENSE](drivers/PipaHakiosMetal/LICENSE)).

BSD-2-Clause-Patent. See [LICENSE](LICENSE).
