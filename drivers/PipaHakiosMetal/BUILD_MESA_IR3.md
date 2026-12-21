# Building `NativeAdrenoMetal.bundle` with Real Mesa `libfreedreno_ir3` + LLVM

By default, `drivers/PipaHakiosMetal/A650AirCompiler.c` builds **without** `PIPA_HAVE_MESA_IR3` and returns `-38` (`-ENOSYS`) so placeholder opcodes can never be submitted to Adreno 650 (`chip_id=0x06050002`, `a6xx_gen3`) silicon.

To enable real Apple AIR (`.metallib`) → Mesa NIR → Adreno 650 IR3 compilation via `drivers/PipaHakiosMetal/air_to_nir_ir3_bridge.cpp`, build Mesa's `freedreno` IR3 static libraries alongside LLVM 18 or 19 and pass `ENABLE_MESA_IR3=1` to `scripts/build-hakios-metal-bundle.sh`.

## 1. Prerequisites

- **macOS host (arm64e)** with `MacOSX27.0.sdk` (or `MACOSX27_SDK` set).
- **LLVM 18 or 19** (`brew install llvm@19` or custom arm64e sysroot build) with `llvm-config` on `PATH`.
- **Mesa 24.3+ or 25.x** source tree (only `libfreedreno_ir3`, `libnir`, and `libmesa_util` are needed — no GLX/Vulkan/X11/Wayland).
- **Meson + Ninja + Python 3 (with `mako` and `pyyaml`)**.

## 2. Build Mesa `libfreedreno_ir3` + `libnir` + `libmesa_util`

```bash
git clone --depth 1 --branch mesa-25.0.0 https://gitlab.freedesktop.org/mesa/mesa.git /tmp/mesa-src

meson setup /tmp/mesa-build /tmp/mesa-src \
  -Dbuildtype=release \
  -Ddefault_library=static \
  -Dplatforms= \
  -Dgallium-drivers= \
  -Dvulkan-drivers=freedreno \
  -Dfreedreno-kmds= \
  -Dglx=disabled \
  -Degl=disabled \
  -Dgles1=disabled \
  -Dgles2=disabled \
  -Dllvm=disabled \
  -Dtools=freedreno \
  -Dc_args="-arch arm64e -mmacosx-version-min=27.0" \
  -Dcpp_args="-arch arm64e -mmacosx-version-min=27.0"

ninja -C /tmp/mesa-build \
  src/freedreno/ir3/libfreedreno_ir3.a \
  src/freedreno/common/libfreedreno_common.a \
  src/compiler/nir/libnir.a \
  src/compiler/libcompiler.a \
  src/util/libmesa_util.a
```

## 3. Build `NativeAdrenoMetal.bundle` with `ENABLE_MESA_IR3=1`

```bash
export MACOSX27_SDK="$(xcrun --sdk macosx --show-sdk-path)"
export MESA_SRC_DIR=/tmp/mesa-src
export MESA_BUILD_DIR=/tmp/mesa-build
export LLVM_CONFIG="$(brew --prefix llvm@19)/bin/llvm-config"

ENABLE_MESA_IR3=1 bash scripts/build-hakios-metal-bundle.sh
```

What `build-hakios-metal-bundle.sh` links when `ENABLE_MESA_IR3=1`:
- Compiles `A650AirCompiler.c` and `air_to_nir_ir3_bridge.cpp` with `-DPIPA_HAVE_MESA_IR3`.
- Includes `$MESA_SRC_DIR/include`, `$MESA_SRC_DIR/src`, `$MESA_SRC_DIR/src/compiler/nir`, `$MESA_BUILD_DIR/src/compiler/nir`, `$MESA_BUILD_DIR/src/freedreno/ir3`, and `$($LLVM_CONFIG --includedir)`.
- Links:
  - `$MESA_BUILD_DIR/src/freedreno/ir3/libfreedreno_ir3.a`
  - `$MESA_BUILD_DIR/src/freedreno/common/libfreedreno_common.a`
  - `$MESA_BUILD_DIR/src/compiler/nir/libnir.a`
  - `$MESA_BUILD_DIR/src/compiler/libcompiler.a`
  - `$MESA_BUILD_DIR/src/util/libmesa_util.a`
  - `$($LLVM_CONFIG --ldflags --libs bitreader core irreader support --system-libs)`
- Verifies `LC_SYMTAB.stroff % 8 == 0`, runs `scripts/rewrite-arm64e-pac.py` (SW-PAC for Kryo 585 without `FEAT_PAuth`), and ad-hoc signs with 4 KiB pages (`scripts/codesign-adhoc.py`).

## 4. CMake Snippet (Optional Standalone Integration)

```cmake
add_library(pipa_air_ir3 STATIC
  drivers/PipaHakiosMetal/A650AirCompiler.c
  drivers/PipaHakiosMetal/air_to_nir_ir3_bridge.cpp
)
target_compile_definitions(pipa_air_ir3 PUBLIC PIPA_HAVE_MESA_IR3=1)
target_include_directories(pipa_air_ir3 PRIVATE
  ${MESA_SRC_DIR}/include
  ${MESA_SRC_DIR}/src
  ${MESA_SRC_DIR}/src/compiler/nir
  ${MESA_BUILD_DIR}/src/compiler/nir
  ${MESA_BUILD_DIR}/src/freedreno/ir3
  ${LLVM_INCLUDE_DIRS}
)
target_link_libraries(pipa_air_ir3 PRIVATE
  ${MESA_BUILD_DIR}/src/freedreno/ir3/libfreedreno_ir3.a
  ${MESA_BUILD_DIR}/src/freedreno/common/libfreedreno_common.a
  ${MESA_BUILD_DIR}/src/compiler/nir/libnir.a
  ${MESA_BUILD_DIR}/src/compiler/libcompiler.a
  ${MESA_BUILD_DIR}/src/util/libmesa_util.a
  LLVMBitReader LLVMCore LLVMIRReader LLVMSupport
)
```

## 5. GitHub Actions macOS CI Step

```yaml
- name: Build NativeAdrenoMetal.bundle (Mesa IR3)
  env:
    ENABLE_MESA_IR3: "1"
    MESA_SRC_DIR: ${{ runner.temp }}/mesa-src
    MESA_BUILD_DIR: ${{ runner.temp }}/mesa-build
    LLVM_CONFIG: /opt/homebrew/opt/llvm@19/bin/llvm-config
    MACOSX27_SDK: ${{ env.MACOSX27_SDK }}
  run: |
    bash scripts/build-hakios-metal-bundle.sh out/macos-27.3/NativeAdrenoMetal.bundle
```

## 6. Hard Invariants Preserved

- Target GPU is strictly locked to Adreno 650 (`gpu_id=650`, `chip_id=0x06050002`, `a6xx_gen3`, single CP thread, no LPAC).
- Unhandled Apple AIR intrinsics return `-ENOSYS` (`-38`) cleanly instead of emitting broken machine code.
- `out->is_mock = 0` is set only after `ir3_shader_get_variant()` produces a valid non-empty `v->bin`.
