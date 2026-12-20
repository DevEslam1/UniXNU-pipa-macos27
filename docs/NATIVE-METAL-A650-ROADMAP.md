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
