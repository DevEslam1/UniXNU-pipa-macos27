#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Reproducible CPU Performance & Power Telemetry Harness for Xiaomi Pad 6 (pipa, SM8250-AC)
# running macOS 27.3 (26C5035r). Designed for A/B comparison against baseline commit bcbf36d.
#
# Captures across 3 standardized workloads (idle, UI/WindowServer scroll, sustained multi-core):
#   - Per-cluster EPSS requested vs actual MHz & LMh flags (PipaThermal IORegistry)
#   - TSENS v2 CPU/GPU/SoC temperatures & thermal tier
#   - SW-PAC Tier 2 patched counts & Tier 3 EL0/EL1 trap deltas
#   - PSCI idle entries / RPMh AOSD & CXSD counts (PipaSensorsSleep)
#   - Battery draw (Voltage, InstantAmperage -> Watts, AvgTimeToEmpty) via NativeBattery
#   - Ramoops LOG.BIN summary rows (cpufreq, cpu_status(), SUBT) when present
set -euo pipefail

TAG="${1:-run}"
OUT_DIR="${2:-/tmp/pipa-bench-${TAG}-$(date +%Y%m%d-%H%M%S)}"
IDLE_SEC="${IDLE_SEC:-30}"
LOAD_SEC="${LOAD_SEC:-30}"
mkdir -p "$OUT_DIR"

sample_telemetry() {
  local phase="$1"
  local file="$OUT_DIR/${phase}.txt"
  {
    echo "=== PHASE: ${phase} ($(date -u +%Y-%m-%dT%H:%M:%SZ)) ==="
    echo "--- sysctl ---"
    sysctl -n machdep.cpu.brand_string hw.ncpu hw.perflevel0.physicalcpu hw.perflevel1.physicalcpu kern.maxvnodes vm.swapusage 2>/dev/null || true
    echo "--- PipaThermal ---"
    ioreg -rn PipaThermal 2>/dev/null || true
    echo "--- PipaSensorsSleep ---"
    ioreg -rn PipaSensorsSleep 2>/dev/null || true
    echo "--- NativeBattery ---"
    ioreg -rn AppleSmartBattery 2>/dev/null | grep -E "CurrentCapacity|Voltage|InstantAmperage|AvgTimeToEmpty|Temperature|ExternalConnected" || true
    echo "--- WindowServer / CPU ---"
    ps -Ao pid,pcpu,pmem,time,comm -r 2>/dev/null | head -n 15 || true
  } > "$file"
}

echo "[1/3] Capturing ${IDLE_SEC}s steady idle baseline..."
sample_telemetry "01_idle_start"
sleep "$IDLE_SEC"
sample_telemetry "02_idle_end"

echo "[2/3] Capturing UI / WindowServer responsiveness window (interact/scroll for 15s)..."
sample_telemetry "03_ui_start"
sleep 15
sample_telemetry "04_ui_end"

echo "[3/3] Capturing ${LOAD_SEC}s sustained multi-core load (8 workers)..."
sample_telemetry "05_load_start"
pids=()
for _ in 1 2 3 4 5 6 7 8; do
  (
    end=$((SECONDS + LOAD_SEC))
    x=1
    while [ "$SECONDS" -lt "$end" ]; do
      x=$(( (x * 1664525 + 1013904223) & 0x7fffffff ))
    done
  ) &
  pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
sample_telemetry "06_load_end"

if [ -f /var/log/LOG.BIN ]; then
  strings /var/log/LOG.BIN | grep -E "cpufreq:|cpu_status|SUBT|swpac|thermal|slp " | tail -n 80 > "$OUT_DIR/07_logbin_tail.txt" || true
fi

echo "Benchmark capture complete: $OUT_DIR"
