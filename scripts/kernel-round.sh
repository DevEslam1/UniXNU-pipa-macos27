#!/bin/bash
# One kernel round on a pipa in fastboot: build the kernel, payload and boot image (unless --no-build), `fastboot boot` it, wait
# for the tablet to come back to fastboot by itself (package/BootRamoops.c restarts into fastboot with a warm reset 10 s after a
# panic and pipa-restart-after seconds after boot), fetch the log with the log reader and print the kernel's own lines and the end.
#
# usage: scripts/kernel-round.sh [--os 17|macos-27] [--no-build | --build-only] [--twice] [--arg NAME=VALUE]... [TAIL_LINES]
# Supports both ../UniXNU + ../uefi-pipa and ../unixnu-deps/UniXNU + ../unixnu-deps/uefi-pipa layouts.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
if [ -d "$here/../unixnu-deps/UniXNU" ]; then
  unixnu=$(cd "$here/../unixnu-deps/UniXNU" && pwd)
else
  unixnu=$(cd "$here/../UniXNU" && pwd)
fi
if [ -d "$here/../unixnu-deps/uefi-pipa" ]; then
  uefi=$(cd "$here/../unixnu-deps/uefi-pipa" && pwd)
else
  uefi=$(cd "$here/../uefi-pipa" && pwd)
fi
serial=${PIPA_SERIAL:-68b7676d}
os_mode="17"
build=1
build_only=0
twice=0
extra_args=""
while [ $# -gt 0 ]; do
  case $1 in
    --os) os_mode="$2"; shift 2 ;;
    --no-build) build=0; shift ;;
    --build-only) build_only=1; shift ;;
    --twice) twice=1; shift ;;
    --arg) extra_args="$extra_args --kernel-arg $2"; shift 2 ;;
    *) break ;;
  esac
done
lines=${1:-20}
if [ $build = 0 ] && [ -n "$extra_args" ]; then echo "--arg needs a build (it goes into the payload); drop --no-build"; exit 1; fi

if [ "$os_mode" = "macos-27" ] || [ "$os_mode" = "macos-27.3-26C5035r" ]; then
  os_flags="--os macos-27"
  defconfig="pipa_macos_defconfig"
  out_sub="pipa/macos-27.3-26C5035r/pipa_macos"
  ipsw=${UNIXNU_IPSW:-$unixnu/out/ipsw/UniversalMac_27.3_26C5035r_Restore.ipsw}
  data_seed=${PIPA_DATA_SEED:-$unixnu/out/$out_sub/runtime/data.dbr}
  skip_setup_flag=""
elif [ "$os_mode" = "27" ] || [ "$os_mode" = "ipados-27" ] || [ "$os_mode" = "ipados-27.0.1-24A446" ]; then
  os_flags="--os 27"
  defconfig="pipa_ipados27_defconfig"
  out_sub="pipa/ipados-27.0.1-24A446/pipa_ipados27"
  ipsw=${UNIXNU_IPSW:-$unixnu/out/ipsw/iPad17,1,iPad17,2,iPad17,3,iPad17,4_27.0.1_24A446_Restore.ipsw}
  data_seed=${PIPA_DATA_SEED:-build/owner-data-fixture/owner-data-8g.dbr}
  skip_setup_flag="--skip-setup"
elif [ "$os_mode" = "26" ] || [ "$os_mode" = "ipados-26" ] || [ "$os_mode" = "ipados-26.5.2-23F84" ]; then
  os_flags="--os 26"
  defconfig="pipa_ipados26_defconfig"
  out_sub="pipa/ipados-26.5.2-23F84/pipa_ipados26"
  ipsw=${UNIXNU_IPSW:-$unixnu/out/ipsw/iPad17,1,iPad17,2,iPad17,3,iPad17,4_26.5.2_23F84_Restore.ipsw}
  data_seed=${PIPA_DATA_SEED:-build/owner-data-fixture/owner-data-8g.dbr}
  skip_setup_flag="--skip-setup"
else
  os_flags=""
  defconfig="pipa_defconfig"
  out_sub="pipa/ipados-17.7.11-21H461/pipa"
  ipsw=${UNIXNU_IPSW:-$unixnu/out/ipsw/iPad_Pro_HFR_17.7.11_21H461_Restore.ipsw}
  data_seed=${PIPA_DATA_SEED:-build/owner-data-fixture/owner-data-8g.dbr}
  skip_setup_flag="--skip-setup"
fi

image=$unixnu/out/$out_sub/boot/boot-kernel-round.img
gpu=${PIPA_GPU_USERSPACE-}
trust="--trust-cache build/original-static-system-trust/original-static-system.bundle"
gpu_addon=""
if [ -n "$gpu" ]; then
  [ -f "$gpu/gpu-addon-clients.bin" ] && [ -f "$gpu/owner-trust.bundle" ] || { echo "no GPU addon and trust bundle in $gpu"; exit 1; }
  trust="--owner-trust-cache $gpu/owner-trust.bundle"
  gpu_addon="--gpu-addon $gpu/gpu-addon-clients.bin"
fi

if [ $build = 1 ]; then
  [ -f "$ipsw" ] || { echo "the local IPSW $ipsw is missing (set UNIXNU_IPSW)"; exit 1; }
  while pgrep -f "unixnu (build|bootimg|fetch|defconfig)" > /dev/null; do echo "another unixnu is running, waiting"; sleep 10; done
  state=$(cat "$unixnu/out/state.json" 2>/dev/null)
  mkdir -p "$unixnu/out/$out_sub/logs"
  log=$unixnu/out/$out_sub/logs/kernel-round-build.log
  # shellcheck disable=SC2086
  (
    cd "$unixnu" || exit 1
    export UNIXNU_UEFI=$uefi UNIXNU_IPSW=$ipsw
    ./unixnu defconfig "$defconfig" -D "$here" $os_flags > "$log" 2>&1 &&
      ./unixnu build kernel -D "$here" $os_flags >> "$log" 2>&1 &&
      { [ $twice = 0 ] || ./unixnu build kernel -D "$here" $os_flags >> "$log" 2>&1; } &&
      ./unixnu build payload -D "$here" $os_flags --unique-chip-id "$(cat "$here/.cache/platform-seed")" $extra_args $gpu_addon \
        --data-ramdisk "$data_seed" $skip_setup_flag $trust >> "$log" 2>&1 &&
      ./unixnu bootimg -D "$here" $os_flags --dtb "$uefi/Resources/DTBs/pipa.dtb" -o "$image" >> "$log" 2>&1
  )
  rc=$?
  [ -n "$state" ] && printf '%s\n' "$state" > "$unixnu/out/state.json"
  if [ $rc != 0 ]; then
    grep -E "error|Error|failed" "$log" | head -20
    echo "BUILD FAILED, see $log"
    exit 1
  fi
fi
if [ $build_only = 1 ]; then
  echo "built $image ($(sha256sum "$image" | cut -c1-16))"
  exit 0
fi

fastboot devices | grep -q "^$serial" || { echo "pipa ($serial) is not in fastboot"; exit 2; }
[ "$(timeout 20 fastboot -s "$serial" getvar product 2>&1 | head -1)" = "product: pipa" ] || { echo "$serial is not a pipa"; exit 2; }
echo "image $(sha256sum "$image" | cut -c1-16)"
start=$(date +%s)
fastboot -s "$serial" boot "$image" > /dev/null 2>&1
while fastboot devices | grep -q "^$serial"; do sleep 1; done
for _ in $(seq 1 480); do fastboot devices | grep -q "^$serial" && break; sleep 1; done
if ! fastboot devices | grep -q "^$serial"; then
  echo "NOT back in fastboot after $(( $(date +%s) - start )) s: a hang or a hard reset; hold power + volume down"
  for _ in $(seq 1 1800); do fastboot devices | grep -q "^$serial" && break; sleep 1; done
  fastboot devices | grep -q "^$serial" || exit 3
fi
echo "back in fastboot after $(( $(date +%s) - start )) s"
cd "$unixnu" || exit 1
PIPA_SERIAL=$serial timeout 300 python3 "$here/scripts/read-pipa-log.py" 2>&1 | grep -E "Power-o|saved|no PIPALOG"
# shellcheck disable=SC2012
run=$(ls -td "$unixnu"/out/pipa/device-logs/2* | head -1)
console=$run/pstore/console-ramoops-0
[ -f "$console" ] || { echo "no console-ramoops-0 in $run"; exit 4; }
echo "== $console ($(wc -l < "$console") lines)"
grep -a -o -E "\[xnu\] (restart|panic|boot cpu|cpufreq).*|NATIVE_UFS.*" "$console" | cut -c1-300
grep -a -o "\[xnu\] display: .*" "$console" | tail -3
grep -a -o "\[xnu\] cpus: .*" "$console" | tail -1
echo "processes started: $(grep -a -c 'exec process signature accepted' "$console")"
echo "failed exits (count, name, status):"
grep -a "^\[xnu\] exit " "$console" | grep -v "status 0x0 " | awk '{print $4, $6}' | sort | uniq -c | sort -rn | head -8
echo "== end"
tail -n "$lines" "$console" | cut -c1-300
