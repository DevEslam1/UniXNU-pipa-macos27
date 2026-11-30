# PipaHakiosMetal — Direct Adreno 650 Metal Backend for Xiaomi Pad 6 (`pipa`)

`PipaHakiosMetal` is an opt-in, direct Adreno 650 (`a6xx_gen3`, chip ID `0x06050002`) Metal command/PM4/GMEM/UBWC/IOSurface/userptr backend ported from HakiOS's [`hakios-metal`](https://github.com/oosexgang/hakios-xnu-kernel) (`components/metal/plugin/`, MIT) and paired with the UniXNU kernel user-client bridge (`package/PipaHakiosMetalBridge.{h,cpp}`).

> **Opt-in Safety Policy:** `pipa-metal=turnip` (`AdrenoMetal` / Mesa Turnip over `Adreno650`) remains the **default** GPU Metal backend until real-hardware testing of `PipaHakiosMetal` completes. Pass **`pipa-metal=hakios`** in `kernel_args` to activate `PipaHakiosMetal`.

## Adreno 635 (`hakios-metal` upstream) vs. Adreno 650 (`pipa`, SM8250)

Every hardware constant in `A650MetalBoard.h` is verified against Mesa `src/freedreno/common/freedreno_devices.py` (`a6xx_base`, `a6xx_gen3`, `GPUId(650)`), `src/freedreno/registers/adreno/a6xx.xml`, `package/GpuProbe.cpp`, `package/GpuPowerBoard.h`, `package/A650Gmu.h`, and `ref_linux/sm8250.dtsi`:

| Parameter | Upstream HakiOS `a635` (`a6xx_gen4`) | Xiaomi Pad 6 `a650` (`a6xx_gen3`) | Source |
|---|---|---|---|
| Chip ID / GPU ID | `0x06030500` (A635 / 7c+ Gen 3) | **`0x06050002`** (`GPUId(650)`) | `sm8250.dtsi`, `A650Gmu.h:21`, `GpuProbe.cpp:1037` |
| GMEM Size | `512 KiB` (`0x80000`) | **`1152 KiB`** (`0x120000`) | Mesa `freedreno_devices.py:524`, `GpuProbe.cpp:1037` |
| CCUs / SP Cores | `2` / `2` | **`3`** / **`3`** | Mesa `freedreno_devices.py:525` |
| Tile Alignment (`W x H`) | `32 x 16` | **`96 x 16`** (`3 * 32`) | Mesa `freedreno_devices.py:526-527` |
| `has_lpac` | `true` (writes `SP_CS_CNTL_0/1`) | **`false`** (`HLSQ_CS_CNTL_0/1` ONLY) | Mesa `freedreno_devices.py:183-210` |
| `highest_bank_bit` | `14` | **`16`** | Mesa `freedreno_devices.py:534`, `GpuProbe.cpp:1038` |
| UBWC Version / Swizzle / Macrotile | — | **UBWC 4.0**, swizzle `6` (L2+L3), 8-ch (`1`) | `GpuProbe.cpp:1034-1038` |
| `PC_POWER_CNTL` / `VFD_POWER_CNTL` | `1` / `1` | **`2`** / **`2`** (`num_ccu - 1`) | Mesa `freedreno_devices.py:537-538`, `a6xx.xml:3337,3622` |
| `TPL1_DBG_ECO_CNTL` (`0xb600`) | `0x05008000` | **`0x01008000`** (bit 24 cubic fix) | Mesa `freedreno_devices.py:540`, `a6xx.xml:4592` |
| `SP_DBG_ECO_CNTL` (`0xae00`) | `0x00000006` | **`0x01000000`** | Mesa `freedreno_devices.py:543`, `a6xx.xml:4371` |
| Max GPU OPP Clock | — | **`670 MHz`** (`305..670 MHz` table) | `A650Gmu.h:80,88` |

## Kernel User-Client Bridge Selectors (`package/HakiosMetalBridgeBoard.h`)

| Selector | Name | Purpose |
|---|---|---|
| `0x09` | `HMB_SEL_GEM_CLOSE` | Unmap GPU IOVA & release BO/imported reference |
| `0x40` | `HMB_SEL_GET_PARAM` | Query Adreno 650 GPU parameters (chip ID, GMEM, HBB, UBWC, faults, timestamp) |
| `0x42` | `HMB_SEL_GEM_NEW` | Allocate page-aligned write-combined GPU buffer |
| `0x43` | `HMB_SEL_GEM_INFO` | Query GPU IOVA (`GET_IOVA`), mmap offset, or flags |
| `0x44` | `HMB_SEL_GEM_CPU_PREP` | Synchronize CPU access against a BO's last GPU fence |
| `0x46` | `HMB_SEL_GEM_SUBMIT` | Validate IB words (`<= 0xfffff`), clean caches for IOSurface/userptr BOs, submit PM4 ring job |
| `0x47` | `HMB_SEL_WAIT_FENCE` | Wait for GPU fence completion (rejects unissued future fences) |
| `0x4a` / `0x4b` | `HMB_SEL_SUBMITQUEUE_NEW` / `CLOSE` | Per-client submission queue lifecycle |
| **`0x7d`** (`0x7b` compat) | **`HMB_SEL_USERPTR_IMPORT`** | Pin page-aligned caller virtual memory (`[addr, addr+size)`) as GPU BO with mandatory cache clean on submit |
| **`0x7e`** | **`HMB_SEL_IOSURFACE_IMPORT`** | Describe (`0xffffffff`) or import IOSurface by ID with per-client handle dedup, pitch/FourCC checks, and PA tracking |
| **`0x7f`** | **`HMB_SEL_PRESENT_SCANOUT`** | Zero-copy present hook calling weak-imported `pipa_display_present_phys()` after GPU fence completion |

## Host Verification

```sh
python3 scripts/build-hakios-metal.py --check
```

## Licensing & Attribution

- `drivers/PipaHakiosMetal/` carries the **MIT License** (see `LICENSE`), honoring `hakios-xnu-kernel/components/metal/plugin/LICENSE` (`Copyright (c) 2025-2026 the HakiOS authors`) and Mesa Freedreno (`Copyright (C) 2013-2026 Rob Clark and the Mesa contributors`).
- Kernel bridge files (`package/HakiosMetalBridgeBoard.h`, `package/PipaHakiosMetalBridge.{h,cpp}`) are clean BSD-2-Clause-Patent implementations written for UniXNU-pipa, crediting HakiOS `BoardGPU.cpp` (APSL-2.0) ABI conventions without copying APSL-2.0 source code verbatim.
