#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""UniXNU tree scripts/ wrapper invoking drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py.

When invoked with --check, delegates directly to the driver manifest/ABI verifier.
When invoked by `unixnu build kernel`, runs the full driver build when pinned Linux ath11k
sources are staged under Ath12kWifi/deps/linux/, or validates manifest+ABI and archives a
first-pass stub `build/pipa-ath11k-wifi/libPipaAth11kWifi.a` so CI kernel builds link cleanly
without external Linux source tarballs.
"""
import json
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]
CANDIDATES = []
if os.environ.get("UNIXNU_DEVICE"):
    CANDIDATES.append(Path(os.environ["UNIXNU_DEVICE"]).expanduser() / "drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py")
CANDIDATES.append(HERE / "drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py")

target = next((p for p in CANDIDATES if p.is_file()), None)
if target is None:
    sys.exit("build-pipa-ath11k: drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py not found")

if "--check" in sys.argv[1:]:
    raise SystemExit(subprocess.call([sys.executable, str(target), *sys.argv[1:]]))

out_dir = HERE / "build/pipa-ath11k-wifi"
out_dir.mkdir(parents=True, exist_ok=True)
archive = out_dir / "libPipaAth11kWifi.a"

# Always verify manifest & ABI parity first.
check_rc = subprocess.call([sys.executable, str(target), "--check"])
if check_rc != 0:
    raise SystemExit(check_rc)

# Attempt real driver build if pinned Linux ath11k sources are present.
ath12k_env = os.environ.get("UNIXNU_ATH12K_DIR")
ath12k_candidates = [Path(ath12k_env)] if ath12k_env else []
ath12k_candidates.extend([HERE.parent / "unixnu-deps/Ath12kWifi", HERE / "drivers/Ath12kWifi"])
has_linux_ath11k = any(
    (c / "deps/linux/drivers/net/wireless/ath/ath11k").is_dir() for c in ath12k_candidates
)
if has_linux_ath11k:
    raise SystemExit(subprocess.call([sys.executable, str(target), "--out", str(out_dir), *sys.argv[1:]]))

# First-pass / CI stub archive matching active XNU target architecture.
stub_c = out_dir / "PipaAth11kStub.c"
stub_c.write_text(
    "// SPDX-License-Identifier: BSD-2-Clause-Patent\n"
    "// First-pass archive when Ath12kWifi/deps/linux ath11k sources are not fetched.\n"
    "int pipa_ath11k_stub_present(void);\n"
    "int pipa_ath11k_stub_present(void) { return 0; }\n"
)
stub_o = out_dir / "PipaAth11kStub.o"
c_recipe = HERE / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/bsd_init.o.json"
if c_recipe.is_file():
    rec = json.loads(c_recipe.read_text().strip().rstrip(","))
    cmd, a, j = [], rec["arguments"], 0
    while j < len(a):
        v = a[j]
        if v == rec["file"]:
            cmd.append(str(stub_c))
        elif v in ("-o", "-MF", "-MT", "-MJ"):
            if v == "-o":
                cmd.extend(["-o", str(stub_o)])
            j += 1
        elif v == "-Xclang" and j + 1 < len(a) and a[j + 1].startswith("-W"):
            j += 1
        elif not v.startswith("-W") and v not in ("-MD", "-MP"):
            cmd.append(v)
        j += 1
    subprocess.run(cmd, cwd=rec["directory"], check=True)
else:
    subprocess.run(["xcrun", "--sdk", "iphoneos", "clang", "-arch", "arm64", "-mkernel", "-Os", "-c", str(stub_c), "-o", str(stub_o)], check=True)

archive.unlink(missing_ok=True)
subprocess.run(["xcrun", "ar", "rcs", str(archive), str(stub_o)], check=True)
print(f"PipaAth11kWifi: manifest/ABI verified; archived first-pass stub {archive}")
