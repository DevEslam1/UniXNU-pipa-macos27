#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build & verify PipaHakiosMetal (Direct Adreno 650 Metal backend, opt-in via pipa-metal=hakios).

Modes:
  --check   Host validation mode:
            1. Verifies drivers/PipaHakiosMetal/component.toml schema & Mesa a650 constants.
            2. Verifies MIT/Mesa/HakiOS license & attribution files are intact.
            3. Compiles & runs PipaHakiosMetalTests.c and package/HakiosMetalBridgeTests.c
               with -std=c11 -O2 -Wall -Wextra -Werror (0 warnings) and checks C++17 header hygiene.
  (default) Runs --check and builds build/pipa-hakios-metal/libPipaHakiosMetal.a matching the
            active XNU target compiler recipe (or xcrun).
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import tomllib
from pathlib import Path
from xnu_obj_config import xnu_recipe_path

ROOT = Path(__file__).resolve().parents[1]
DRIVER_DIR = ROOT / "drivers/PipaHakiosMetal"
PACKAGE_DIR = ROOT / "package"

EXPECTED_A650 = {
    "chip_id": "0x06050002",
    "gpu_id": 650,
    "a6xx_gen": 3,
    "gmem_size": "0x00120000",
    "num_ccu": 3,
    "num_sp_cores": 3,
    "tile_align_w": 96,
    "tile_align_h": 16,
    "tile_max_w": 1024,
    "tile_max_h": 1024,
    "num_vsc_pipes": 32,
    "cs_shared_mem_size": 32768,
    "wave_granularity": 2,
    "fibers_per_sp": 4096,
    "reg_size_vec4": 64,
    "instr_cache_size": 127,
    "has_lpac": False,
    "highest_bank_bit": 16,
    "ubwc_swizzle": 6,
    "macrotile_mode": 1,
    "ubwc_version": 4,
    "max_freq_hz": 670000000,
    "default_backend": "turnip",
    "opt_in_boot_arg": "pipa-metal=hakios",
}


def find_host_cc(cxx=False):
    names = ("g++", "clang++", "c++") if cxx else ("gcc", "clang", "cc")
    extra = [Path("/run/media/eslam/linux/mac/toolchain/bin")]
    for d in extra:
        for n in names:
            p = d / n
            if p.is_file() and os.access(p, os.X_OK):
                return str(p)
    for n in names:
        p = shutil.which(n)
        if p:
            return p
    sys.exit(f"build-hakios-metal: no host {'C++' if cxx else 'C'} compiler found")


def run_check():
    manifest_path = DRIVER_DIR / "component.toml"
    if not manifest_path.is_file():
        sys.exit(f"missing {manifest_path}")
    manifest = tomllib.loads(manifest_path.read_text(encoding="utf-8"))
    comp = manifest.get("component", {})
    a650 = manifest.get("adreno650", {})
    if comp.get("id") != "PipaHakiosMetal":
        sys.exit(f"unexpected component.id: {comp.get('id')!r}")

    for k, expected in EXPECTED_A650.items():
        actual = a650.get(k)
        if actual != expected:
            sys.exit(f"component.toml [adreno650].{k}: expected {expected!r}, got {actual!r}")

    # Verify all listed source files and license/attribution notices exist:
    for rel in comp.get("source_files", []):
        p = DRIVER_DIR / rel
        if not p.is_file():
            sys.exit(f"missing driver source file: {p}")
    lic_text = (DRIVER_DIR / "LICENSE").read_text(encoding="utf-8")
    for required_credit in ("HakiOS authors", "Rob Clark", "MIT License"):
        if required_credit not in lic_text:
            sys.exit(f"LICENSE missing required attribution: {required_credit!r}")

    for pkg_file in (
        "HakiosMetalBridgeBoard.h",
        "PipaHakiosMetalBridge.h",
        "PipaHakiosMetalBridge.cpp",
        "HakiosMetalBridgeTests.c",
    ):
        if not (PACKAGE_DIR / pkg_file).is_file():
            sys.exit(f"missing package file: {PACKAGE_DIR / pkg_file}")

    # Compile & run both standalone C11 host test suites with -Werror:
    cc = find_host_cc(cxx=False)
    cxx = find_host_cc(cxx=True)
    with tempfile.TemporaryDirectory(prefix="pipa-hm-check-") as td:
        tmp = Path(td)
        hm_bin = tmp / "PipaHakiosMetalTests"
        subprocess.run(
            [
                cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", str(DRIVER_DIR), "-I", str(PACKAGE_DIR),
                str(DRIVER_DIR / "PipaHakiosMetal.c"),
                str(DRIVER_DIR / "PipaHakiosMetalTests.c"),
                "-o", str(hm_bin),
            ],
            check=True,
        )
        subprocess.run([str(hm_bin)], check=True)

        br_bin = tmp / "HakiosMetalBridgeTests"
        subprocess.run(
            [
                cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", str(PACKAGE_DIR),
                str(PACKAGE_DIR / "HakiosMetalBridgeTests.c"),
                "-o", str(br_bin),
            ],
            check=True,
        )
        subprocess.run([str(br_bin)], check=True)

        # Verify C++17 header hygiene across both driver & bridge headers:
        probe_cpp = tmp / "headers_probe.cpp"
        probe_cpp.write_text(
            '#include "A650MetalBoard.h"\n'
            '#include "PipaHakiosMetal.h"\n'
            '#include "PipaHakiosMetalBridge.h"\n'
            '#include "HakiosMetalBridgeBoard.h"\n'
            "int main() { return 0; }\n",
            encoding="utf-8",
        )
        subprocess.run(
            [
                cxx, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
                "-I", str(DRIVER_DIR), "-I", str(PACKAGE_DIR),
                "-fsyntax-only", str(probe_cpp),
            ],
            check=True,
        )

    print("PASS: build-hakios-metal --check (manifest, MIT/Mesa attribution, A650 constants, C11 tests, C++17 headers)")


def build_archive():
    run_check()
    out_dir = ROOT / "build/pipa-hakios-metal"
    out_dir.mkdir(parents=True, exist_ok=True)
    src = DRIVER_DIR / "PipaHakiosMetal.c"
    obj = out_dir / "PipaHakiosMetal.o"
    archive = out_dir / "libPipaHakiosMetal.a"

    c_recipe = xnu_recipe_path(ROOT, "bsd", "bsd_init.o.json")
    if c_recipe.is_file():
        rec = json.loads(c_recipe.read_text(encoding="utf-8").strip().rstrip(","))
        cmd, args, idx = [], rec["arguments"], 0
        while idx < len(args):
            v = args[idx]
            if v == rec["file"]:
                cmd.append(str(src))
            elif v in ("-o", "-MF", "-MT", "-MJ"):
                if v == "-o":
                    cmd.extend(["-o", str(obj)])
                idx += 1
            elif v == "-Xclang" and idx + 1 < len(args) and args[idx + 1].startswith("-W"):
                idx += 1
            elif not v.startswith("-W") and v not in ("-MD", "-MP"):
                cmd.append(v)
            idx += 1
        cmd.extend(["-I", str(DRIVER_DIR), "-I", str(PACKAGE_DIR), "-Wall", "-Wextra", "-Werror"])
        subprocess.run(cmd, cwd=rec["directory"], check=True)
    else:
        subprocess.run(
            [
                "xcrun", "--sdk", "iphoneos", "clang", "-arch", "arm64", "-mkernel", "-Os",
                "-I", str(DRIVER_DIR), "-I", str(PACKAGE_DIR),
                "-c", str(src), "-o", str(obj),
            ],
            check=True,
        )

    archive.unlink(missing_ok=True)
    subprocess.run(["xcrun", "ar", "rcs", str(archive), str(obj)], check=True)
    print(f"PASS: PipaHakiosMetal archived {archive}")


def main():
    if "--check" in sys.argv[1:]:
        run_check()
        return
    build_archive()


if __name__ == "__main__":
    main()
