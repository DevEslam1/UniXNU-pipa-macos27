#!/usr/bin/env bash
# Compile and execute all pure C11 driver host tests with -Werror plus Python board/tooling checks.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

TMP_BIN="$(mktemp -d /tmp/pipa-host-tests.XXXXXX)"
trap 'rm -rf "$TMP_BIN"' EXIT

C11_TESTS=(
  AudioTests
  BacklightTests
  BluetoothTests
  ButtonsTests
  CameraTests
  DisplayPortTests
  DisplayTests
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
  gcc -std=c11 -O2 -Wall -Wextra -Werror "$src" -o "$TMP_BIN/$t"
  "$TMP_BIN/$t"
  pass=$((pass + 1))
done

echo "=== Python board & post-process tests ==="
python3 scripts/check-pipa.py --board-only
[ -f scripts/test-patch-xhci-single-ir.py ] && python3 scripts/test-patch-xhci-single-ir.py
[ -f scripts/test-rewrite-arm64e-pac.py ] && python3 scripts/test-rewrite-arm64e-pac.py

echo "=== ALL HOST TESTS PASSED ($pass C11 suites + board/script checks) ==="
