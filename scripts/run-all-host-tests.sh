#!/usr/bin/env bash
# Compile and execute all pure C11 driver host tests with -Werror plus Python board/tooling checks.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

CC="${CC:-$(command -v gcc || command -v cc || command -v clang)}"
TMP_BIN="$(mktemp -d "${TMPDIR:-/tmp}/pipa-host-tests.XXXXXX")"
trap 'rm -rf "$TMP_BIN"' EXIT

C11_TESTS=(
  AudioTests
  BacklightTests
  PipaAlsHidTests
  BluetoothTests
  ButtonsTests
  CameraTests
  DisplayPortTests
  DisplayTests
  Dpu6BackendTests
  Dpu6MultiLayerTests
  ExtraDriversPolicyTests
  FastChargeTests
  GesturesTests
  GpuPowerBoardTests
  HakiosMetalBridgeTests
  KeyboardTests
  MediaShimsTests
  NativeBatteryTests
  PenChargerTests
  PerfPolicyTests
  RngTests
  RtcPowerTests
  SensorsSleepTests
  SepShimTests
  SwPacPatcherTests
  SwPacTests
  ThermalTests
  TouchBoardTests
  TouchScrollTests
  UfsWriteBoosterTests
  UsbCTests
  UsbHostTests
  VenusTests
  Wcd9380Tests
  WifiPcieTests
)

pass=0
for t in "${C11_TESTS[@]}"; do
  src="package/${t}.c"
  if [ ! -f "$src" ]; then
    echo "SKIP: $src (not found)"
    continue
  fi
  "$CC" -std=c11 -O2 -Wall -Wextra -Werror "$src" -o "$TMP_BIN/$t"
  "$TMP_BIN/$t"
  pass=$((pass + 1))
done


echo "=== Direct Adreno 650 Metal (PipaHakiosMetal) host tests ==="
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -DPIPA_HOST_TEST_MOCK_IR3 -Idrivers/PipaHakiosMetal \
  drivers/PipaHakiosMetal/A650AirCompiler.c drivers/PipaHakiosMetal/A650AirCompilerTests.c \
  -o "$TMP_BIN/A650AirCompilerTests"
"$TMP_BIN/A650AirCompilerTests"
pass=$((pass + 1))
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -Ipackage -Idrivers/PipaHakiosMetal \
  drivers/PipaHakiosMetal/A650ShaderCache.c drivers/PipaHakiosMetal/A650ShaderCacheTests.c \
  -o "$TMP_BIN/A650ShaderCacheTests"
"$TMP_BIN/A650ShaderCacheTests"
pass=$((pass + 1))
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -Ipackage -Idrivers/PipaHakiosMetal \
  drivers/PipaHakiosMetal/PipaHakiosMetal.c drivers/PipaHakiosMetal/PipaHakiosMetalTests.c \
  -o "$TMP_BIN/PipaHakiosMetalTests"
"$TMP_BIN/PipaHakiosMetalTests"
pass=$((pass + 1))

"$CC" -std=c11 -O2 -Wall -Wextra -Werror -Ipackage -Idrivers/PipaHakiosMetal \
  drivers/PipaHakiosMetal/A650SubAlloc.c drivers/PipaHakiosMetal/PipaHakiosMetal.c \
  drivers/PipaHakiosMetal/A650SubAllocTests.c -o "$TMP_BIN/A650SubAllocTests"
"$TMP_BIN/A650SubAllocTests"
pass=$((pass + 1))
echo "=== Python board & post-process tests ==="
python3 scripts/check-pipa.py --board-only
[ -f scripts/test-patch-xhci-single-ir.py ] && python3 scripts/test-patch-xhci-single-ir.py
[ -f scripts/test-rewrite-arm64e-pac.py ] && python3 scripts/test-rewrite-arm64e-pac.py

echo "=== ALL HOST TESTS PASSED ($pass C11 suites + board/script checks) ==="
