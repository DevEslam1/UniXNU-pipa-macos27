# NativeMetal Migration Roadmap for Xiaomi Pad 6 (`pipa`, Adreno 650)

Upstream `UniXNU` has deprecated `AdrenoMetal` (`metal2vulkan` + Mesa Turnip) in favor of `UniXNU/NativeMetal` (direct Apple AIR 2.4–2.9 -> Mesa NIR -> IR3 -> PM4, zero Vulkan/Turnip/`libLLVM`).

## Directly Reusable from `UniXNU/NativeMetal`
- `cpp/air-to-nir/` (MTLB parser, C++20 LLVM bitcode reader, AIR->NIR->IR3 compiler, atomic disk cache)
- `rust/metal-plan/` (O(1) hazard tracker, GMEM tile planner, fence/retirement state machine)
- `rust/backend-xnu-adreno/` (`NativeAdrenoABI` v2, Method 21 `SubmitManifestFlex`, RO `StatusPage`)
- `objc/NativeAdrenoMetalV2/` (`IOGPUMetalDevice` bundle + `RustPacBoundary.c` + `tools/rust_arm64e_pac.cpp`)

## Adreno 650 (SM8250-AC, `chip_id = 0x06050002`) Porting Deltas
1. **IR3 target & cache key:** Set `chip_id = 0x06050002` in `ir3_shader_get_variant()`, `air_cache`, and `NativeAdrenoAbiDeviceInfo` (`gmem_bytes = 0x120000`, `highest_bank_bit = 16`, `ubwc_swizzle = 6`, `macrotile_mode = 1`, `ubwc_version = 4`).
2. **PM4 emitter (`cpp/pm4-a650/`):** Fork `cpp/pm4-a740/` using Mesa `a6xx.xml` (pinned `85fda3b36405`), dropping A7xx-only `CP_BV_*` / `SP_CS_CNTL_0/1` (`0xa9c2/0xa9c3`) packets and using A6xx `HLSQ_CS_CNTL_0/1` + `CP_SET_DRAW_STATE`. Validate offline with Mesa `cffdump`.
3. **Kernel `Adreno650` ABI:** Add `Method 21 (SubmitManifestFlex)` and `IOConnectMapMemory64('STAT')` RO status page while keeping `pipa`'s proven `A650Gmu.c`, `a650_hwcg`, `a650_protect`, `CP_APRIV_CNTL=0x6e`, and `gpuRestart` auto-recovery.
4. **SM8250 Safety Rule:** Do **not** enable `NativeAdrenoParamsOwnedCoherent` (hardware IO-coherency) on SM8250 without full validation — it caused 30 s kernel hangs on `UniXNU-elish` and zero-IB hangs (`int-147`) on `UniXNU-tb371fc`.

## Current `NativeAdrenoMetal` + Turnip Track (Status)
- **Asymmetric client VM windows** (`NativeAdrenoMaxClients = 25`: slot 0 = `768 MiB`, slots 1..8 = `80 MiB`, slots 9..24 = `8 MiB`) resolved `ERROR_OUT_OF_DEVICE_MEMORY` and userland `Adreno650: ref` errors in `LOG.BIN v26`.
- **Shader cache sandbox fallback** (`SharedShaderCache.h` + `NativeAdrenoMetalPlugin.mm`) uses `sandbox_check` before `mkdir` and falls back to `/private/var/tmp/NativeAdrenoMetal.cache-<uid>/ir3`.
- **No `llvm-strip -x`** on `NativeAdrenoMetal`: always assert `LC_SYMTAB.symoff % 8 == 0 && stroff % 8 == 0` after signing with `CommandLineTools/usr/bin/ld` (`arm64e`).
- **No `/private/var/ngpu/tu_debug` file read**: removed to prevent split-brain `TU_DEBUG` between unsandboxed `WindowServer` and sandboxed apps (`tu-debug=` boot arg remains available for uniform overrides).
- **Always pass `-DNM_AIR_HAS_MESA=1`** when compiling `cpp/air-to-nir/src/*.cpp` for `NativeAdrenoMetal` (and `nm_air_precompile`); otherwise `-dead_strip` removes Mesa IR3 and shrinks the bundle from `~17.26 MiB` to `~5.0 MiB`.
- **SM8250 DPU v6.0 4-layer Dual-LM scanout (`GopFramebuffer` `06b3fbf` ABI v2)** is implemented and host-tested in `package/Dpu6BackendBoard.h` (8 SMMU slots / 256 MiB), `package/Dpu6MultiLayerBoard.h`, `package/Dpu6BackendTests.c`, and `package/Dpu6MultiLayerTests.c` (`CTL0_FLUSH=0x01018`, Apps SMMU CB4 `SID=0x820`, mask `0x402`). Keep `supportsExtendedXR10Formats = 0` until 10-bit scanout is verified on hardware.
- **`NativeMetal V2` A650 patch (`patches/nativemetal/0001-a650-pipa-support.patch`)** is rebased cleanly onto `UniXNU/NativeMetal` `9a01f21` with Layer 3 complete: `A6XX_TPL1_DBG_ECO_CNTL1=0x00000724u`, `supportsIndirectDrawAndDispatch`, `supportsBGR10A2` (gated by `ca-fb-8bit=1`), A740-parity MSAA 2x/4x (`NATIVE_METAL_SINGLE_SAMPLE=0` for native), **native A6xx LRZ** (`NATIVE_METAL_A650_LRZ=0` kill-switch), **A650 precompiled PSO SDS IB2s** (`NATIVE_METAL_A650_NO_PSO_SDS=1` kill-switch), and **Tier 2 Argument Buffers default-ON** (Gen6 LSU mode 3, `NATIVE_METAL_TIER2_ARGBUF=0` kill-switch).
- See [docs/STATUS-PATCHES-01-51.md](STATUS-PATCHES-01-51.md) for the full verified Patch 01–51 summary and benchmark table, and [docs/LESSONS-LEARNED.md](LESSONS-LEARNED.md) for the root-cause log.
