# Xiaomi Pad 6 (`pipa` / SM8250-AC / Adreno 650) — macOS 27.3 Status (Patches 01–51)

Verified milestone summary across **Patch 01 → Patch 51** on **Xiaomi Pad 6 (`pipa`, SM8250-AC, Adreno 650 `0x06050002`, macOS 27.3 `26C5035r`, 4 KiB pages)**, backed by on-device `LOG.BIN` measurements.

## 1. NativeMetal V2 on Adreno 650 (Gen6 / A6XX)

- **Full GMEM (Tile-Based Rendering):**
  - Configured `1152 KiB` GMEM, `RB_CCU_CNTL` carveout, `gmem_base = 0`, and IB2 replay.
  - Corrected hardware tile limit to `tile_max_w/h = 1024x1024` (instead of A740's `2016x2032`).
- **Private UBWC 4.0 & A6XX CCU:**
  - Added per-MRT tracking in `A6XX_RB_RENDER_CNTL.FLAG_MRTS` (eliminated black/corrupted tiles).
  - Translated flush events to real A6XX `PC_CCU_FLUSH_COLOR_TS / DEPTH_TS / RESOLVE_TS`.
  - Disabled A7XX-only LRZ that wedged `LRZ_BUSY`.
- **Shader Compiler (`air-to-nir` / `ir3`):**
  - Always compile `air-to-nir` with **`-DNM_AIR_HAS_MESA=1`** (without it, `-dead_strip` drops Mesa IR3 and shrinks `NativeAdrenoMetal` from `~17.26 MiB` to `~5.0 MiB`).
  - Set `IR3_DBG_NOUBOOPT` **before** the first `ir3_compiler_create()` so `WindowServer`'s initial compiler observes it.
  - Enabled `safe_delay_nir` for large FP16 shaders in `WindowServer`.
  - Disabled `NM_AIR_FLAG_TIER2_ARGBUF` on A650 after proving Tier-2 ArgBuf promotion wedged `WindowServer` / caused the red bar in System Settings.
  - Rebuilt `air-cache.nmpack` (`283` `.nmir3` shaders, `1,121,499 B`) for `--chip 0x06050002 --fs-desc-set-1` with `NATIVE_METAL_TIER2_ARGBUF=0`, packed into `gpuaddon` at `GPUBundles/NativeAdrenoMetal.bundle/Contents/Resources/air-cache.nmpack`.
- **`PVT_MEM` Fix for A650:**
  - Sized for **3 SPs** (`24 MiB` instead of `48 MiB`), allocated GPU-private without CPU map (`gpu_access_mask = 0x33u`).
- **Result:** `PVT_MEM alloc failed` resolved, `Terminal.app` launches cleanly (`submit #1..#10 rc=0`), and GPU passed **6,380–6,585 submits** with zero SMMU faults (`cb0 fsr 400(ok)`).

## 2. Kernel `Adreno650` Driver (Performance, VM, SMMU)

- **Expanded Memory & SMMU:**
  - Raised GPU SMMU CB0 aperture to **`4 GiB`** (`32`-bit) and Client VA to **`1984 MiB`**.
  - Hardened GMU HFI IRQ handling and added idle DCVS downclock (`lv7` under load / `lv3` idle).
- **Submit & Cache Path Optimizations (Patch 46 + Patch 48):**
  - Eliminated `no-job` stalls (`no-job = 0`).
  - Added batch-span cache maintenance and `dc cvac` for read-only imports (while keeping `native_adreno_io_coherent = 0`).
- **Measured Results:**
  - `SUBT pub` dropped **2.3x–2.7x**: `144.0 µs` median (`152.9 µs` mean) → **`62.0 µs` median (`57.1 µs` mean)**.
  - Cache maintenance calls (`mt`) dropped **38x**: `1,061,666` → **`27,513`** (`3889 MB` in `191 ms`).

## 3. Display (`DPU6`), End-to-End UBWC 4.0 & VSync

- **Zero-Copy End-to-End UBWC 4.0 Scanout:**
  - Enabled hardware UBWC4 decompression on `SM8250 DPU6 SSPP` with `CDP (0x0000000f)`, QoS, atomic fast-flip, and descriptor-bound companion lifetime (`by_desc`, eliminating flicker).
- **One-Shot Hardware VBlank IRQ:**
  - Switched from polling to hardware IRQ (`hwvb arms=1692 / irqs=1693`, **`1.0006x`**).
- **Result:** **`4,000 / 4,000` UBWC4 frames** (`lin=0`), **`0` underruns**, **`0` errors**, `submit-to-retire` mean **`0 ms`**.

## 4. `SW-PAC` & ARMv8.5 Emulation

- Expanded shared-cache VA range and fixed discontiguous DRAM bounds checks.
- Added **ARMv8.5** emulation (`FRINTTS` / `FlagM2` / `LRCPC2`), lock-free diagnostics, and atomic EL0 reads (eliminated torn `sig4`).
- **Result:** **472M+ EL0 traps** handled stably (`0 sig4` in Patch 46, `ref(op=0 c=0 f=0)`).

## 5. Thermal, DVFS & LMh

- Fixed `L3 EPSS / DOMAIN_STATE` ordering and built closed-loop LMh feedback with exponential backoff and `eshed` smoothing.
- **Measured Results:**
  - **Silver** cluster average frequency rose **+359 MHz** (`1230.1 → 1589.0 MHz`), with Gold `2112.6 MHz` and Prime `2596.6 MHz`.
  - Time at peak tier (`t0`) more than **3x**: `8.8% → 29.3%`, with **`t2=0, t3=0`** and `lmh=0` in `422/423` samples.
  - Sustained temps: CPU `61–68°C`, GPU `44–48°C`.

## 6. Other `pipa` Hardware & Drivers

- Consolidated fixes across audio (`AW88261` + HAL sandbox plist), Bluetooth (`IBS wake spam` rate-limit), keyboard (`Nanosic 803`), pen charger (`RX1665`), touch (`NT36532`), `UFS WB` (QD=32 / SCSI UNMAP / `0214` / `0215`), `USB-C`, `Wi-Fi` (`QCA6390`), `PipaCamera` stage1 boot fix, `PipaDisplayPort`, sensors/PM orchestrator, fast charge, and `Venus`.
- **`PipaVirtualUvc`** (`scripts/build-pipa-uvc.py` + `scripts/usb-uvc-26C5035r.json`) is wired into `scripts/build-gop-legacy-display.py` with **385 HC + 343 Port PAC vtable slots** verified and deduplicated against `PipaUsbXhci`.

## Before vs. After Summary

| Metric | Before | After Patches 01–51 |
| --- | --- | --- |
| **GPU Publish (`SUBT pub` median)** | `144.0 µs` | **`62.0 µs`** (~2.3x faster) |
| **Cache Maintenance Calls (`mt`)** | `1,061,666` | **`27,513`** (38x fewer) |
| **DPU6 UBWC4 Scanout** | Linear / flicker | **`4,000/4,000` UBWC4 (`0` underrun)** |
| **VSync IRQ Efficiency** | Polling | **One-Shot HW VBlank (`1.0006x`)** |
| **Silver Cluster Avg Freq** | `1230.1 MHz` (`t0 = 8.8%`) | **`1589.0 MHz`** (`t0 = 29.3%`, `t2/t3 = 0`) |
| **`Terminal.app` (`PVT_MEM`)** | Crash (`PVT_MEM alloc failed`) | **Working (`submit #1..#10 rc=0`)** |

## Detailed Breakdown: Patches 49 → 51 (`patches/nativemetal/0001-a650-pipa-support.patch`)

All changes in Patches 49–51 were strictly inside `patches/nativemetal/0001-a650-pipa-support.patch` (on top of `2bd13cb`) with **no changes to kernel `Adreno650`**, targeting the **blurred/skewed Liquid Glass lockscreen clock** and **`Terminal.app` launch crash**.

| Patch | Key Changes | Device Log Result | Practical Outcome |
| --- | --- | --- | --- |
| **Patch 49** | Reordered `IR3_DBG_NOUBOOPT` + enabled `safe_delay_nir` for FP16 FS + fixed `TPL1_A2D_SRC_TEXTURE_PITCH` & `RB_DEPTH_BUFFER_INFO` masks | `sub 6585/6585`, **`t0 u0`**, `0` SMMU errors | Perfect GPU stability, but clock still glitched and `Terminal` still crashed (`PVT_MEM alloc failed`) |
| **Patch 50** | Fixed A650 `PVT_MEM` (`3 SPs` + `0x33u`) + enabled `NM_AIR_FLAG_TIER2_ARGBUF` + `tile_max 1024` + `TPL1_DBG_ECO_CNTL1 = 0x700` | `Terminal` passed `submit #1..#8 rc=0`, but `t41 u5` (`unstick`) appeared | **`Terminal.app` launched and worked**, but a **solid red bar** appeared in System Settings + `WindowServer` timeouts |
| **Patch 51** | Same as Patch 50 with **`NM_AIR_FLAG_TIER2_ARGBUF` disabled** on A650 | `sub 6380/6380`, `Terminal #1..#10 rc=0`, `4,000` UBWC4 frames (`0` underrun), GPU `44–48°C`, `t56 u7` | **`Terminal` 100% stable**, zero hangs/resets; pending UI/clock check and `7` `unstick` events |

### Proven Fixes Kept in Patch 51

- **A650 `PVT_MEM` (`NativeAdrenoMetalV2.mm`):**
  - Sized scratch buffer for **3 SPs** instead of 6 (`24 MiB` vs `48 MiB` at `perItem=2048`).
  - Allocated via `nm_v2_resource_alloc_ex` with `gpu_access_mask = 0x33u` (`RW | GPU-private | no_cpu_map`), avoiding `BoCpuMap` and CPU VA exhaustion.
  - Eliminated `PVT_MEM alloc failed`; `Terminal.app` completed 10 consecutive submits with zero crashes.
- **`IR3_DBG_NOUBOOPT` Ordering (`air_to_nir_cabi.cpp`):** Enabled before the first `ir3_compiler_create()` so `WindowServer`'s initial compiler instance sees it.
- **`safe_delay_nir` for FP16 FS (`ir3_pipeline.cpp`):** Removed `!compact_gen6` gate that blocked safe delay on large `WindowServer` FP16 fragment shaders.
- **GMEM Tile Bounds (`gmem_a740.cpp`):** Clamped `tile_max_w/h = 1024u` on A650 (instead of A740's `2016x2032`), fixing illegal tiles in passes such as `1800x60` and `1800x30` (`1824 -> 960`) while keeping `1800x2880` unchanged (`480x576`).

### Reverted or Flagged Items

- **Reverted — `NM_AIR_FLAG_TIER2_ARGBUF` on A650 (Patch 50 → removed in Patch 51):** Enabling it activated A7xx Tier-2 ArgBuf promotion paths (`FMT6_8_UINT`/`ISAM.V` and `ST6_UBO`), causing a solid red bar in System Settings and immediate `WindowServer` stalls.
- **Suspected cause of `t56 u7` — `A6XX_TPL1_DBG_ECO_CNTL1` (`ib_writer.cpp`):** Changing it from `0x00000724u` (Patch 49, which achieved **`t0 u0`**) to `0x00000700u` (Patches 50 & 51) is the only change affecting `WindowServer submit #4` (`1800x2880`), where the first `PipaGpu: unstick` started.

### Verified Clean

- `A6XX_TEX_SAMP`, `A6XX_TEX_MEMOBJ`, and register translations (`a650_translate_reg`, `a650_hlsq_mirror_reg`, `SP_UPDATE_CNTL -> HLSQ_UPDATE_CNTL`).
- **UBWC4 scanout** (`4,000/4,000` frames, `0` underruns, `0` errors), `0` SMMU faults, temps `cpu 61–68°C` / `gpu 44–48°C`.
- `PhotosReliveWidget` crash (`sig6`) is an unrelated framework crash outside Metal/GPU.

## Open Items

1. Confirm **System Settings red bar** is gone on Patch 51.
2. Confirm **lockscreen Liquid Glass clock** on Patch 51 after clearing `/private/var/tmp/NativeAdrenoMetal.cache` and booting with the rebuilt `air-cache.nmpack` (`283` `.nmir3` shaders, `NM_AIR_HAS_MESA=1`, `NATIVE_METAL_TIER2_ARGBUF=0`).
3. Revert `A6XX_TPL1_DBG_ECO_CNTL1` back to `0x00000724u` to restore `t0 u0` instead of `t56 u7`.
4. `PipaRtcPower`: PM8150 SDAM2 RTC offset reports `epoch-uninitialized` (`1970-01-08 UTC` in Linux).

## Latest Updates (2026-12-24)

- **Display & Touch Rotation (`0°` matching upstream `UniXNU`):**
  - Upstream `UniXNU` (`docs/devices/odin3.md`, `pipa-bxiidn.md`, `pipa-esaijj.md`) documents that `GopFramebuffer` / XNU never read `display-rotation` (`display-rotation=90` rejects swaps with `reason 3`; landscape requires `sheng-fb-rotate=1` CPU rotate-copy, disabling zero-copy).
  - Restored `desiredRotation = 0u` / `nubRot = 0u` in `package/LegacyDisplayProbe.cpp` and `TB_DEFAULT_ROTATION_MACOS 0u` in `package/TouchBoard.h` to keep **`120 Hz UBWC4 zero-copy scanout`** and 1:1 portrait touch alignment (`1800x2880`).
- **SW-PAC Tier-2 Allowlist & Truncation Fix (`package/PipaSwPacPatcher.cpp`):**
  - Added `MenuBarAgent`, `VTDecoderXPCSer`, and `unixnu-wpa_supp` to `isSafeStandaloneUiProcess()`.
  - Fixed `char comm[20]` → `char comm[16]` to match `noteBlockedVaLo()` (`proc_selfname` truncates at 15 chars, so truncated allowlist entries previously failed `commEq()`).
  - Verified on-device (`boot_id=9c4bd2c3`): `el0` traps dropped from **`1.95B` → `469M`** (prior to the `comm[16]` fix), `t0` sustained at `1804/2419/2841 MHz` (`lmh=0`), temps dropped from `79.9–81.8°C` → **`45.1–65.2°C` CPU / `40.9–46.7°C` GPU**, `0` crashes, `0` `CS_KILL`.
- **Upstream `UniXNU` synced to `6a8a363`** (`ArmDTPlatform` `8491e98`, `XnuPrelink` `0ac4483`), local 4 KiB patches re-applied cleanly via `--3way`, `GopFramebuffer` left untouched.
- **Latest `boot.img` flashed on `boot_b`:** `197,851,136 B` (headroom `3,475,456 B`, `sha256=02309570bd2e748952f0483770edb93b4a1c7ae423031440c8cba21494586e08`).

## GPU & Display Parity Update (2026-12-25, commits `b17b635`..`e41b99e`)

Closed the remaining software parity gaps between `UniXNU-pipa-macos27` (SM8250 / Adreno 650) and upstream `UniXNU` across Display, Kernel GPU, and Userland Metal:

### 1. Display (`DPU v6.0` 4-Layer Dual-LM + `GopFramebuffer` `06b3fbf` ABI v2)
- Expanded `package/Dpu6BackendBoard.h` SMMU table to **8 slots × 32 MiB (`256 MiB` / 133 pages)** and added `dpu6_ctl_flush_latched_mask` + ABI v2 capabilities.
- Added pure-C11 **`package/Dpu6MultiLayerBoard.h`** (4-layer Dual-LM hardware scanout) and **`package/Dpu6MultiLayerTests.c`** wired into `package/PipaDisplay.cpp` and `scripts/run-all-host-tests.sh`.
- Fixed all 5 ABI v2 signature mismatches in `package/PipaDisplay.cpp` against real `UniXNU/GopFramebuffer` `06b3fbf` (`NativeDpuBackend.h`) and bumped `.gitmodules` + `drivers/GopFramebuffer` from `xVanTuring` `14c7dff` to **`UniXNU/GopFramebuffer` `main` @ `06b3fbf`**.
- Updated `patches/gopframebuffer/0001-*.patch` & `0002-*.patch` to apply cleanly on `06b3fbf` and wired automatic staging into `build/gopframebuffer/src` inside `scripts/build-gop-legacy-display.py`.

### 2. Kernel `Adreno650` (`patches/adreno650-pipa-local.patch`, 36 files)
- **Locking & Reset Safety:** Fixed `AGXDeviceUserClient::mount()` `g.lock` self-deadlock by releasing `oldMailbox` outside the lock; fixed `forceReleaseAfterReset()` hung-BO `device_references_` reclaim and deferred-queue overflow / `clientRecord` tracking (reclaim runs via `submit->setPostReset` under the already-held `g.lock`, never re-locking inside `gpuRestart()`).
- **Upstream `Adreno740` Backports:**
  - `7bc4d61`: A6xx `CP_SET_MARKER(0x101)` IFPC disable at start of `emitPrologue` (`RingA6xxPrologueWords = 8`) and `CP_SET_MARKER(0x100)` at end of `emitFramedFence`.
  - `b3244e0` & `1b48524`: Exported `native_adreno_both_rings_fences()` and `native_adreno_submit_count()`.
  - `cecd849`: Ported `IOAccelSurface` & `IOSurfaceSendRight` GL drawable broker (open types `0` / `0x20`, selectors `2..22`, dedicated `gGlSurfaceLock`, pure-C++ `NativeAdrenoGlSurfaceTable.h` + `tests/test_gl_surface_host.cpp`).
  - `63d501e`: Skip diagnostic MACF probe when provider declares `NativeSandboxGrantProcess`.
  - `6093143`: Bounded transient `ArmSmmu4KStateMismatch` retry (`64 × 3 µs`) + `native_adreno_smmu_observe_diag[12]` in `NativeAdrenoVm.cpp`.
- **SM8250 Safety Invariant:** `native_adreno_owned_coherent` remains **`0`** (excluded `1a52bb3`).

### 3. Userland `NativeMetal V2` (`patches/nativemetal/0001-a650-pipa-support.patch` on `UniXNU/NativeMetal` `9a01f21`)
- Rebased cleanly onto upstream **`9a01f21`** (including PRs #111/#114/#115/#123/#124/#125 — `ca-triple-buffer` default, `air-cache` Seatbelt fix, bounded `ir3` retries, and bi-planar YCbCr → BGRA8 CSC shadow).
- Reverted `A6XX_TPL1_DBG_ECO_CNTL1` from `0x00000700u` back to **`0x00000724u`** (`ib_writer.cpp`) to restore `t0 u0`.
- Enabled **`supportsIndirectDrawAndDispatch`** (`CP_DRAW_INDIRECT_MULTI` `0x2a` & `CP_EXEC_CS_INDIRECT` `0x41` verified A6xx-compatible), **`supportsBGR10A2`** & **`isRGB10A2GammaSupported`** (still gated by `!nm_v2_ca_fb_8bit_enabled()`), and **A740-parity MSAA 2x/4x** (`supportsTextureSampleCount:` `1/2/4`, `supportsCombinedMSAAStoreAndResolveAction`, using `nm_v2_single_sample_enabled()` which defaults `YES` on A650/A740 and allows `NATIVE_METAL_SINGLE_SAMPLE=0` for native 2x/4x MSAA).
- Plumbed `gen6_conservative_argbuf` (`air_to_nir_cabi.cpp` → `air_to_nir.cpp`: routes `as=1` dynamic SSBOs to LSU mode `3`, blocks `FMT6_8_UINT` on A650) and enabled explicit opt-in **`NATIVE_METAL_TIER2_ARGBUF=1`** on A650 (default `OFF` for WindowServer boot safety).
- **Intentionally kept `OFF` on A650 HW:** `supportsNonUniformThreadgroupSize` (A6xx lacks `SP_CS_NDRANGE_7` `0xa9df` and early-return before `bar` deadlocks A6xx workgroup barriers), LRZ (A7xx registers), and precompiled PSO SDS IB2s.

### Verification
- **Host Suites:** `39/39` C11 suites + `4/4` `PipaHakiosMetal` suites + `15/15` Python SW-PAC/board checks (`scripts/run-all-host-tests.sh`) PASS; `8/8` `Adreno650` C++17 host tests (`-Wall -Wextra -Werror`, including `test_gl_surface_host`) PASS.
- **Patch Integrity:** `patches/adreno650-pipa-local.patch`, `patches/gopframebuffer/0001..0002`, and `patches/nativemetal/0001-a650-pipa-support.patch` all verified with `git apply --check` on their exact upstream bases.
- **Device Build Pull Command:** `git pull && git submodule sync -- drivers/GopFramebuffer && git submodule update --init --recursive drivers/GopFramebuffer` (build `NativeMetal` from upstream `9a01f21` + `0001-a650-pipa-support.patch` with `-DNM_AIR_HAS_MESA=1`).
