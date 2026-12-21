#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""UniXNU tree scripts/ wrapper invoking drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py.

When invoked with --check, delegates directly to the driver manifest/ABI verifier.
When invoked by `unixnu build kernel`, runs the real arm64e driver + __DATA firmware build
when pinned Linux ath11k sources are staged under Ath12kWifi/deps/linux/, or falls back to
validating manifest+ABI and archiving a first-pass stub `build/pipa-ath11k-wifi/libPipaAth11kWifi.a`
so CI kernel builds link cleanly without external Linux source tarballs.
"""
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from xnu_obj_config import xnu_recipe_path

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

# Locate Ath12kWifi checkout (works whether HERE is device repo or staged unixnu-out/.../tree).
ath12k_candidates = []
if os.environ.get("UNIXNU_ATH12K_DIR"):
    ath12k_candidates.append(Path(os.environ["UNIXNU_ATH12K_DIR"]).expanduser())
if os.environ.get("UNIXNU_DEVICE"):
    dev = Path(os.environ["UNIXNU_DEVICE"]).expanduser()
    ath12k_candidates.extend([dev.parent / "unixnu-deps/Ath12kWifi", dev / "drivers/Ath12kWifi"])
ath12k_candidates.extend([
    target.parents[3].parent / "unixnu-deps/Ath12kWifi",
    HERE.parent / "unixnu-deps/Ath12kWifi",
    HERE / "drivers/Ath12kWifi",
    Path("/run/media/eslam/linux/mac/unixnu-deps/Ath12kWifi"),
])
ath12k_dir = next((c for c in ath12k_candidates if (c / "deps/linux/drivers/net/wireless/ath/ath11k").is_dir()), None)

# Always verify manifest & ABI parity first.
check_cmd = [sys.executable, str(target), "--check"]
if ath12k_dir:
    check_cmd.extend(["--ath12k", str(ath12k_dir)])
check_rc = subprocess.call(check_cmd)
if check_rc != 0:
    raise SystemExit(check_rc)

# Build real arm64e libPipaAth11kWifi.a (+ __DATA firmware blobs) when pinned Linux ath11k sources are present.
if ath12k_dir is not None:
    build_cmd = [sys.executable, str(target), "--ath12k", str(ath12k_dir), "--out", str(out_dir), *sys.argv[1:]]
    raise SystemExit(subprocess.call(build_cmd))

# First-pass / CI stub archive matching active XNU target architecture.
stub_c = out_dir / "PipaAth11kStub.c"
stub_c.write_text(
    "// SPDX-License-Identifier: BSD-2-Clause-Patent\n"
    "// First-pass archive when Ath12kWifi/deps/linux ath11k sources are not fetched.\n"
    "int pipa_ath11k_stub_present(void);\n"
    "int pipa_ath11k_stub_present(void) { return 0; }\n"
)
stub_o = out_dir / "PipaAth11kStub.o"
c_recipe = xnu_recipe_path(HERE, "bsd", "bsd_init.o.json")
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
    tc_clang = Path(os.environ.get("UNIXNU_TOOLCHAIN", "/run/media/eslam/linux/mac/unixnu-linux-toolchain")) / "llvm/bin/clang"
    cc = str(tc_clang) if tc_clang.is_file() else (shutil.which("clang") or "clang")
    subprocess.run([cc, "--target=arm64e-apple-ios27.0", "-mkernel", "-Os", "-c", str(stub_c), "-o", str(stub_o)], check=True)

ar_cand = Path(os.environ.get("UNIXNU_TOOLCHAIN", "/run/media/eslam/linux/mac/unixnu-linux-toolchain")) / "CommandLineTools/usr/bin/ar"
ar = str(ar_cand) if ar_cand.is_file() else (shutil.which("llvm-ar") or shutil.which("ar") or "ar")
archive.unlink(missing_ok=True)
subprocess.run([ar, "rcs", str(archive), str(stub_o)], check=True)
print(f"PipaAth11kWifi: manifest/ABI verified; archived first-pass stub {archive}")
