# Lessons Learned & Known Pitfalls (`pipa`, SM8250-AC, macOS 27.3)

A concise engineering log of every major root cause hit during `UniXNU-pipa-macos27` bring-up and the exact verified fix so we never repeat the same mistake.

---

## 1. Kernel Boot Hangs

### 1.1 `pipa-extra=1` hangs boot at `t=18.095s`
- **Symptom:** Boot stops immediately after `nx_mount` / `swpac-rw: en=1`.
- **Log signature (`LOG.BIN`):**
  ```text
  OSMetaClass: preModLoad() wasn't called for class PipaDisplayPortService (runtime internal error).
  ```
- **Root cause:** `board.toml` had `"pipa-extra=1"`, which started `PipaDisplayPort`, `PipaVenus`, and `PipaPenCharger`. When synced into `unixnu.toml`, `PipaDisplayPortService` failed `OSMetaClass` registration and the boot hung.
- **Fix:** Keep **`pipa-extra=0`** in both `board.toml` and `unixnu.toml` until `PipaDisplayPortService` `preModLoad()` is fixed.

### 1.2 `__NATIVE_RODATA` unmapped fault (early hang before `ramoops`)
- **Symptom:** Kernel > `144,000,000` B hung right after switching to `TTBR1` with no `ramoops` output.
- **Root cause:** `arm_vm_init.c` (`arm_vm_prot_init()`) never mapped `__NATIVE_RODATA`.
- **Fix:** `patches/xnu-12377/15-map-native-rodata.patch` (hardware-verified booting at `145,145,856` B).

### 1.3 `unixnu.toml` out of sync with `board.toml`
- **Symptom:** Flags added to `board.toml` (e.g. `ramoops-quiet=0`, `phase1-obs=1`, `lite=2`, `m2v-pass-fusion=1`, `m2v-fb-inpass=1`) never appeared in `LOG.BIN`.
- **Root cause:** Repacking `payload.img` reused `/tmp/pipa_repack_fix/payload_src/EFI/UniXNU/unixnu.toml`, which still held an older `args = "..."` string (`983/1000` B, `confirm_args[0]` = `996/1000` B).
- **Rule:** Always check the `args = "..."` string inside `unixnu.toml` (not just `board.toml`), and keep the combined `confirm_args[0]` length `<= 1000` bytes. Note: appending new flags to the full `983` B `v26` string pushes it over `1000` B (`1046` B) — free space first before adding flags.

---

## 2. GPU (`NativeAdrenoMetal` + Mesa Turnip + Adreno 650)

### 2.1 `WindowServer` crash: `mis-aligned LINKEDIT string pool`
- **Symptom:** `WindowServer` crashed with `SIGABRT` (`diag=mis-aligned LINKEDIT string pool, fileOffset=0x00BCA99C`).
- **Root cause:** Running `llvm-strip -x` on `NativeAdrenoMetal` left `LC_SYMTAB.stroff % 8 == 4`.
- **Fix:** **Never** run `llvm-strip -x` on `NativeAdrenoMetal`. Link with `CommandLineTools/usr/bin/ld` (`arm64e`), run `rust-pac-rewrite.py`, sign with `scripts/codesign-adhoc.py`, and assert:
  ```text
  symoff % 8 == 0 && stroff % 8 == 0
  ```
- **Latest verified bundle:** `CDHash=39aad86318fb27cbaedec0a64df97738cdd8441b` (`symoff=0xbc6748 mod8=0`, `stroff=0xcca418 mod8=0`), `libvulkan_freedreno.dylib` `CDHash=4ccc55da6dcdb5d78ee0a3161b30dfd3c4626b76`.

### 2.2 Split-brain `TU_DEBUG` from stale `/private/var/ngpu/tu_debug`
- **Symptom:** Black square tiles, dark diagonal triangles, white rectangles with cyan/magenta edge fringes, partial black lock screen.
- **Log signature (`LOG.BIN v26`):**
  ```text
  Sandbox: MenuBarAgent(260) deny(1) file-read-data /private/var/ngpu/tu_debug
  Sandbox: talagentd(481) deny(1) file-read-data /private/var/ngpu/tu_debug
  Sandbox: GeneralSettings(565) deny(1) file-read-data /private/var/ngpu/tu_debug
  ```
- **Root cause:** A leftover `/private/var/ngpu/tu_debug` file on the Data volume was readable by unsandboxed `WindowServer` but denied to sandboxed apps, causing mismatched tiling/UBWC/GMEM modes between compositor and clients.
- **Fix:** Removed `fopen("/private/var/ngpu/tu_debug", "r")` from `NativeAdrenoMetalPlugin.mm` and added `unsetenv("TU_DEBUG")` so all processes share identical defaults (`tu_allow_concurrent_binning=false`, `tu_enable_fast_border_color_for_undefined_formats=false`; only explicit `tu-debug=` kernel boot arg overrides globally).
- **Status note:** On the flashed image (`86b6563b33...`), `Terminal` still appeared blank on device — keep investigating from fresh `LOG.BIN` (not yet diagnosed).

### 2.3 `Terminal` shader cache permission error
- **Symptom:** `Terminal(518) Failed to create /var/root/Library for shader cache (Permission denied)`.
- **Fix:** Check `sandbox_check(getpid(), "file-write-create", ...)` before `mkdir` in `SharedShaderCache.h` and fall back to per-UID `/private/var/tmp/NativeAdrenoMetal.cache-<uid>/ir3` in `NativeAdrenoMetalPlugin.mm`. Verified **gone** in `LOG.BIN v25` & `v26`.

### 2.4 `ERROR_OUT_OF_DEVICE_MEMORY` in `Terminal`
- **Symptom:** `Terminal(567) ERROR_OUT_OF_DEVICE_MEMORY` when `NativeAdrenoMaxClients = 32` used equal 24 MiB windows.
- **Fix:** `NativeAdrenoMaxClients = 25` with asymmetric windows in `drivers/Adreno650/NativeAdrenoPublish.cpp`:
  - Slot `0`: `768 MiB` (`0x20000000..0x50000000`)
  - Slots `1..8`: `80 MiB` each (`0x50000000..0x78000000`)
  - Slots `9..24`: `8 MiB` each (`0x78000000..0x80000000`)
- Verified **gone** in `LOG.BIN v26` (zero `OUT_OF_DEVICE_MEMORY` and zero userland `Adreno650: ref` errors).

### 2.5 Why XR10 (`b3a8`) stays gated for now
- `NativeBridgeMetalFrontend.mm` intentionally withholds `supportsExtendedXR10Formats = 0` because the current scanout path presents **8-bit BGRX** only. Enabling XR10 before `DPU v6.0` 10-bit scanout (`package/Dpu6BackendBoard.h` + `pipa_disp_pack_nt36532_pps_10bpc()`) breaks colors.

---

## 3. CPU / Power / Scheduler (`pipa-cpu-power-perf-opt.patch`)

Reviewed `/home/eslam/Downloads/pipa-cpu-power-perf-opt.patch` (`19` files, `+327 / -34`, `git apply --check` = `0`, zero new boot args). Key notes for applying it next:
- Fixes SM8550 leftovers in `patches/xnu-12377/13-pipa-edge-prime-cpu.patch` (`rec_cpus <= 3`, `WindowServer` steered to Gold `cpu4-5`, `role >= 2u` for waking Prime).
- **Remaining bug to fix when applying:** two lines still test `(rec_mask & (1ULL << 6))` instead of `(1ULL << 7)`. On SM8250 (`4E [0..3] + 3G [4..6] + 1P [7]`), `cpu6` is Gold and **`cpu7` is Prime**.
- Adds adaptive idle polling (`Buttons.c` 10→40 ms, `PipaSensorsSleep.cpp`, `PipaThermal.cpp` 250/1000/1500 ms + `thm_telemetry_cache`), `FEAT_SB` + `MRS/MSR DIT, SSBS` parity in Tier-1/Tier-2 SW-PAC, and `scripts/bench-pipa-cpu-power.sh`.

---

## 4. Build Toolchain Gotchas

- **Linker for `NativeAdrenoMetal` (`arm64e`):** Do **not** use system `ld64.lld-21` (fails with `must specify -platform_version`, `-fixup_chains is only supported on x86_64 and arm64`). Use **`/run/media/eslam/linux/mac/unixnu-linux-toolchain/CommandLineTools/usr/bin/ld`** via `-fuse-ld=...`.
- **`rcodesign` path:** Located at `/run/media/eslam/Data/unixnu-macos27-rootfs/tools/bin/rcodesign`.
- **`mformat` / `mcopy`:** Prepend `/run/media/eslam/linux/mac/toolchain/bin` to `PATH`.
- **Workspace CWD:** Use `/run/media/eslam/linux/mac/unixnu-pipa-macos27` (not `/run/media/eslam/linux/woa`).
