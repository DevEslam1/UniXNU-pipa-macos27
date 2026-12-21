#!/usr/bin/env bash
# Build macOS 27.3 Direct Metal GPUBundle (`NativeAdrenoMetal.bundle`) targeting MacOSX27.0.sdk.
# Optional: set ENABLE_MESA_IR3=1 with MESA_SRC_DIR, MESA_BUILD_DIR, and LLVM_CONFIG to compile
# and link drivers/PipaHakiosMetal/air_to_nir_ir3_bridge.cpp (real AIR -> NIR -> Adreno 650 IR3).
# Enforces LC_SYMTAB.stroff % 8 == 0 (never runs llvm-strip -x if it misaligns stroff),
# runs SW-PAC rewrite (scripts/rewrite-arm64e-pac.py), and 4 KiB ad-hoc signs (scripts/codesign-adhoc.py).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${MACOSX27_SDK:-$(xcrun --sdk macosx --show-sdk-path)}"
OUT_BUNDLE="${1:-$ROOT/out/macos-27.3/NativeAdrenoMetal.bundle}"
MACOS_DIR="$OUT_BUNDLE/Contents/MacOS"
BIN="$MACOS_DIR/NativeAdrenoMetal"
ENABLE_MESA_IR3="${ENABLE_MESA_IR3:-0}"

mkdir -p "$MACOS_DIR"
cp "$ROOT/drivers/PipaHakiosMetal/plugin/Info.plist" "$OUT_BUNDLE/Contents/Info.plist"

EXTRA_CFLAGS=()
EXTRA_SRCS=()
EXTRA_LDFLAGS=()

if [ "$ENABLE_MESA_IR3" = "1" ]; then
  MESA_SRC_DIR="${MESA_SRC_DIR:?Set MESA_SRC_DIR when ENABLE_MESA_IR3=1}"
  MESA_BUILD_DIR="${MESA_BUILD_DIR:?Set MESA_BUILD_DIR when ENABLE_MESA_IR3=1}"
  LLVM_CONFIG="${LLVM_CONFIG:-llvm-config}"

  if ! command -v "$LLVM_CONFIG" >/dev/null 2>&1; then
    echo "FATAL: LLVM_CONFIG ($LLVM_CONFIG) not found" >&2
    exit 1
  fi

  LLVM_INC="$("$LLVM_CONFIG" --includedir)"
  # shellcheck disable=SC2207
  LLVM_LIBS=($("$LLVM_CONFIG" --ldflags --libs bitreader core irreader support --system-libs))

  EXTRA_CFLAGS+=(
    -DPIPA_HAVE_MESA_IR3=1
    -DNDEBUG
    -DHAVE_PTHREAD=1
    -DHAVE_STRUCT_TIMESPEC=1
    -I"$MESA_SRC_DIR/include"
    -I"$MESA_SRC_DIR/src"
    -I"$MESA_SRC_DIR/src/compiler"
    -I"$MESA_SRC_DIR/src/compiler/nir"
    -I"$MESA_SRC_DIR/src/freedreno"
    -I"$MESA_SRC_DIR/src/freedreno/common"
    -I"$MESA_SRC_DIR/src/freedreno/ir3"
    -I"$MESA_SRC_DIR/src/freedreno/isa"
    -I"$MESA_BUILD_DIR/src"
    -I"$MESA_BUILD_DIR/src/compiler"
    -I"$MESA_BUILD_DIR/src/util/format"
    -I"$MESA_BUILD_DIR/src/compiler/nir"
    -I"$MESA_BUILD_DIR/src/freedreno"
    -I"$MESA_BUILD_DIR/src/freedreno/common"
    -I"$MESA_BUILD_DIR/src/freedreno/ir3"
    -I"$MESA_BUILD_DIR/src/freedreno/isa"
    -I"$LLVM_INC"
  )
  EXTRA_SRCS+=("$ROOT/drivers/PipaHakiosMetal/air_to_nir_ir3_bridge.cpp")
  EXTRA_SRCS+=("$ROOT/drivers/PipaHakiosMetal/A650AirSpecialize.cpp")
  EXTRA_LDFLAGS+=(
    "$MESA_BUILD_DIR/src/freedreno/ir3/libfreedreno_ir3.a"
    "$MESA_BUILD_DIR/src/freedreno/common/libfreedreno_common.a"
    "$MESA_BUILD_DIR/src/compiler/nir/libnir.a"
    "$MESA_BUILD_DIR/src/compiler/libcompiler.a"
    "$MESA_BUILD_DIR/src/util/libmesa_util.a"
  )
  for opt_lib in \
    "$MESA_BUILD_DIR/src/freedreno/isa/libir3encode.a" \
    "$MESA_BUILD_DIR/src/freedreno/isa/libir3decode.a" \
    "$MESA_BUILD_DIR/src/compiler/isaspec/libisaspec.a" \
    "$MESA_BUILD_DIR/src/util/blake3/libblake3.a" \
    "$MESA_BUILD_DIR/src/util/libmesa_util_blake3.a" \
    "$MESA_BUILD_DIR/src/c11/impl/libmesa_util_c11.a"; do
    if [ -f "$opt_lib" ]; then
      EXTRA_LDFLAGS+=("$opt_lib")
    fi
  done
  EXTRA_LDFLAGS+=("${LLVM_LIBS[@]}")
  echo "INFO: ENABLE_MESA_IR3=1 (linking libfreedreno_ir3 + libnir + LLVM)"
fi

OBJ_DIR="$(mktemp -d "${TMPDIR:-/tmp}/pipa-hakios-metal.XXXXXX")"
trap 'rm -rf "$OBJ_DIR"' EXIT

C_FLAGS=(-arch arm64e -isysroot "$SDK" -mmacosx-version-min=27.0 -std=c11 -O2 -Wall -Wextra -I"$ROOT/drivers/PipaHakiosMetal")
CXX_FLAGS=(-arch arm64e -isysroot "$SDK" -mmacosx-version-min=27.0 -std=c++17 -O2 -Wall -Wextra -I"$ROOT/drivers/PipaHakiosMetal")
if [ "$ENABLE_MESA_IR3" = "1" ]; then
  C_FLAGS+=(-DPIPA_HAVE_MESA_IR3=1)
fi

OBJS=()
for csrc in \
  "$ROOT/drivers/PipaHakiosMetal/PipaHakiosMetal.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650AirCompiler.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650ShaderCache.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650SubAlloc.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650HazardTracker.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650FunctionConstants.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650UbwcScanout.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650GmemPlanner.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650StatusPage.c" \
  "$ROOT/drivers/PipaHakiosMetal/A650Ir3PerfPolicy.c"; do
  obj="$OBJ_DIR/$(basename "$csrc").o"
  clang "${C_FLAGS[@]}" -c "$csrc" -o "$obj"
  OBJS+=("$obj")
done

plugin_obj="$OBJ_DIR/PipaHakiosMetalPlugin.mm.o"
clang++ "${CXX_FLAGS[@]}" -fobjc-arc "${EXTRA_CFLAGS[@]}" \
  -c "$ROOT/drivers/PipaHakiosMetal/plugin/PipaHakiosMetalPlugin.mm" -o "$plugin_obj"
OBJS+=("$plugin_obj")

for xsrc in "${EXTRA_SRCS[@]}"; do
  xobj="$OBJ_DIR/$(basename "$xsrc").o"
  clang++ "${CXX_FLAGS[@]}" "${EXTRA_CFLAGS[@]}" -c "$xsrc" -o "$xobj"
  OBJS+=("$xobj")
done

clang++ -arch arm64e -isysroot "$SDK" -mmacosx-version-min=27.0 -bundle -fobjc-arc \
  "${OBJS[@]}" \
  "${EXTRA_LDFLAGS[@]}" \
  -framework Foundation -framework Metal -framework IOSurface -framework IOKit \
  -F"$SDK/System/Library/PrivateFrameworks" -framework IOGPU \
  -o "$BIN"

# Enforce macOS 27.3 dyld invariant: LC_SYMTAB.stroff % 8 == 0
python3 - "$BIN" << 'EOF'
import struct, sys
data = open(sys.argv[1], 'rb').read()
magic, _, _, _, ncmds, _, _, _ = struct.unpack_from('<IIIIIIII', data, 0)
assert magic == 0xFEEDFACF, f'Not 64-bit Mach-O: {magic:#x}'
off = 32
for _ in range(ncmds):
    cmd, cmdsize = struct.unpack_from('<II', data, off)
    if cmd == 0x2:  # LC_SYMTAB
        _, _, stroff, strsize = struct.unpack_from('<IIII', data, off + 8)
        assert (stroff % 8) == 0, f'FATAL: LC_SYMTAB.stroff={stroff:#x} is NOT 8-byte aligned!'
        print(f'OK: LC_SYMTAB.stroff={stroff:#x} (8-byte aligned, strsize={strsize})')
    off += cmdsize
EOF

if [ -f "$ROOT/scripts/rewrite-arm64e-pac.py" ]; then
  python3 "$ROOT/scripts/rewrite-arm64e-pac.py" "$BIN" --in-place
fi
if [ -f "$ROOT/scripts/codesign-adhoc.py" ]; then
  python3 "$ROOT/scripts/codesign-adhoc.py" "$BIN"
else
  codesign -f -s - "$BIN"
fi
echo "BUILT: $OUT_BUNDLE"
