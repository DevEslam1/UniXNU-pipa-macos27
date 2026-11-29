#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""UniXNU tree scripts/ wrapper invoking drivers/PipaAth11kWifi/tools/build-pipa-ath11k.py."""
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
raise SystemExit(subprocess.call([sys.executable, str(target), *sys.argv[1:]]))
