#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build/verify driver archive libPipaAth11kWifi.a for Xiaomi Pad 6 (pipa, SM8250 + QCA6390).

Combines UniXNU/Ath12kWifi's shared cfg80211/mac80211/nw_control/MHI/QMI/runtime sources with
PipaAth11kWifi's QCA6390 shims and Linux drivers/net/wireless/ath/ath11k/.

Supports `--check` to validate manifest integrity, source layout, and ABI parity with
UniXNU/Ath12kWifi on hosts without an arm64 kernel cross-compiler.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = ROOT.parents[1]
DEFAULT_ATH12K_CANDIDATES = [
    REPO_ROOT.parent / "unixnu-deps" / "Ath12kWifi",
    REPO_ROOT / "drivers" / "Ath12kWifi",
]


def find_ath12k(explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        return p if p.is_dir() else None
    env = os.environ.get("UNIXNU_ATH12K_DIR")
    if env:
        p = Path(env).expanduser().resolve()
        if p.is_dir():
            return p
    for cand in DEFAULT_ATH12K_CANDIDATES:
        if cand.is_dir():
            return cand
    return None


def parse_sources(path: Path) -> list[tuple[str, str]]:
    entries: list[tuple[str, str]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if ":" not in line:
            raise ValueError(f"Malformed manifest entry (expected prefix:relpath): {line}")
        prefix, rel = line.split(":", 1)
        entries.append((prefix.strip(), rel.strip()))
    return entries


def extract_struct_fields(header_text: str, struct_name: str) -> list[str]:
    m = re.search(rf"struct\s+{re.escape(struct_name)}\s*\{{(.*?)\}};", header_text, re.S)
    if not m:
        raise ValueError(f"struct {struct_name} not found")
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    body = re.sub(r"//[^\n]*", "", body)
    names: list[str] = []
    for stmt in body.split(";"):
        stmt = stmt.strip()
        if not stmt:
            continue
        # Function pointer: (*name)(...)
        fp = re.search(r"\(\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", stmt)
        if fp:
            names.append(fp.group(1))
            continue
        # Plain declaration(s), possibly comma-separated: type a, b;
        for part in stmt.split(","):
            part = part.strip()
            tok = re.findall(r"([A-Za-z_][A-Za-z0-9_]*)(?:\s*\[[^\]]*\])?\s*$", part)
            if tok:
                names.append(tok[-1])
    return names


def check_abi_parity(ath12k_dir: Path) -> None:
    up_abi = (ath12k_dir / "include" / "nw_abi.h").read_text(encoding="utf-8")
    local_abi = (ROOT / "include" / "pipa_ath11k_abi.h").read_text(encoding="utf-8")
    for struct_name in ("lx_platform", "nw_board", "nw_wifi_stats", "nw_wifi_status", "nw_wifi_events"):
        up_fields = extract_struct_fields(up_abi, struct_name)
        lo_fields = extract_struct_fields(local_abi, struct_name)
        if up_fields != lo_fields:
            raise AssertionError(
                f"ABI mismatch in struct {struct_name}:\n"
                f"  Ath12kWifi:     {up_fields}\n"
                f"  PipaAth11kWifi: {lo_fields}"
            )


def run_check(ath12k_dir: Path | None) -> int:
    sources = parse_sources(ROOT / "tools" / "sources.txt")
    pipa_files = [rel for prefix, rel in sources if prefix == "pipa"]
    ath12k_files = [rel for prefix, rel in sources if prefix == "ath12k"]
    ath11k_files = [rel for prefix, rel in sources if prefix == "ath11k"]

    missing: list[str] = []
    for rel in pipa_files:
        if not (ROOT / rel).is_file():
            missing.append(f"pipa:{rel}")
    if ath12k_dir:
        for rel in ath12k_files:
            if rel.startswith("deps/"):
                continue  # fetched by Ath12kWifi/tools/fetch-sources.sh
            if not (ath12k_dir / rel).is_file():
                missing.append(f"ath12k:{rel}")
        check_abi_parity(ath12k_dir)
    if missing:
        print("FAIL: missing manifest files:", ", ".join(missing), file=sys.stderr)
        return 1

    print(
        f"PASS: PipaAth11kWifi manifest valid "
        f"({len(pipa_files)} pipa shims, {len(ath12k_files)} shared Ath12kWifi files, "
        f"{len(ath11k_files)} ath11k files, {len(sources)} total)"
    )
    if ath12k_dir:
        print(f"PASS: ABI parity verified field-for-field against {ath12k_dir / 'include' / 'nw_abi.h'}")
    else:
        print("WARN: Ath12kWifi checkout not found; skipped upstream ABI parity check")
    return 0


def run_build(ath12k_dir: Path, out_dir: Path, cc: str, ar: str) -> int:
    if not shutil.which(cc) or not shutil.which(ar):
        print(f"ERROR: toolchain not found in PATH (cc={cc}, ar={ar})", file=sys.stderr)
        return 2
    linux_ath11k = ath12k_dir / "deps" / "linux" / "drivers" / "net" / "wireless" / "ath" / "ath11k"
    if not linux_ath11k.is_dir():
        print(
            f"ERROR: pinned Linux ath11k sources missing at {linux_ath11k}; "
            f"run {ath12k_dir / 'tools' / 'fetch-sources.sh'} first",
            file=sys.stderr,
        )
        return 2

    out_dir.mkdir(parents=True, exist_ok=True)
    sources = parse_sources(ROOT / "tools" / "sources.txt")
    prefix_map = {
        "pipa": ROOT,
        "ath12k": ath12k_dir,
        "ath11k": linux_ath11k,
        "mhi": ath12k_dir / "deps" / "linux" / "drivers" / "bus" / "mhi" / "host",
        "qmi": ath12k_dir / "deps" / "linux" / "drivers" / "soc" / "qcom",
        "mac80211": ath12k_dir / "deps" / "linux" / "net" / "mac80211",
        "cfg80211": ath12k_dir / "deps" / "linux" / "net" / "wireless",
        "crypto": ath12k_dir / "deps" / "crypto",
        "generated": ath12k_dir / "deps" / "generated",
    }
    includes = [
        f"-I{ROOT / 'include'}",
        f"-I{ath12k_dir / 'include'}",
        f"-I{ath12k_dir / 'src'}",
        f"-I{ath12k_dir / 'shim' / 'include'}",
        f"-I{ath12k_dir / 'shim' / 'libc'}",
        f"-I{ath12k_dir / 'shim' / 'mhi'}",
        f"-I{linux_ath11k}",
    ]
    objs: list[Path] = []
    for prefix, rel in sources:
        src = prefix_map[prefix] / rel
        if not src.is_file():
            print(f"ERROR: missing source {src}", file=sys.stderr)
            return 2
        obj = out_dir / f"{prefix}_{rel.replace('/', '_')}.o"
        cmd = [cc, "-std=gnu11", "-O2", "-ffreestanding", "-fno-common", "-DCONFIG_ATH11K_PCI=1", *includes, "-c", str(src), "-o", str(obj)]
        subprocess.run(cmd, check=True)
        objs.append(obj)

    archive = out_dir / "libPipaAth11kWifi.a"
    subprocess.run([ar, "rcs", str(archive), *(str(o) for o in objs)], check=True)
    print(f"BUILT: {archive} ({len(objs)} objects)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true", help="Validate manifest and ABI parity without compiling")
    ap.add_argument("--ath12k", help="Path to UniXNU/Ath12kWifi checkout")
    ap.add_argument("--out", default=str(REPO_ROOT / "build" / "pipa-ath11k-wifi"), help="Output build directory")
    ap.add_argument("--cc", default=os.environ.get("CC", "clang"), help="C compiler")
    ap.add_argument("--ar", default=os.environ.get("AR", "llvm-ar"), help="Archiver")
    args = ap.parse_args()

    ath12k_dir = find_ath12k(args.ath12k)
    rc = run_check(ath12k_dir)
    if rc != 0 or args.check:
        return rc
    if not ath12k_dir:
        print("ERROR: --ath12k directory required to compile", file=sys.stderr)
        return 2
    return run_build(ath12k_dir, Path(args.out), args.cc, args.ar)


if __name__ == "__main__":
    raise SystemExit(main())
