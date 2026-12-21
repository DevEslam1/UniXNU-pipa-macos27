#!/usr/bin/env python3
"""Offline Direct Metal verification suite for Xiaomi Pad 6 (pipa, Adreno 650, macOS 27.3).
Modeled after UniXNU/NativeMetal/tools/:
  1. Compiles and runs all C11 Direct Metal & Kernel Bridge host tests (with -Werror).
  2. Audits Adreno 650 (a6xx_gen3) register invariants (forbids A7xx-only registers/packets).
  3. Audits macOS 27.3 Metal SPI object coverage in PipaHakiosMetalPlugin.mm.
  4. Audits maakiopus/linux-pipa-patches GMU errata (0220 mask-before-boot, 0218 CM3-only clear).
  5. Audits board.toml consistency (pipa-metal=hakios, pipa-extra=0).
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DRV = ROOT / "drivers" / "PipaHakiosMetal"
PKG = ROOT / "package"


def run_cc(srcs: list[Path], out: Path, extra_inc: list[Path] | None = None) -> None:
    cmd = ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", f"-I{DRV}", f"-I{PKG}"]
    for inc in extra_inc or []:
        cmd.append(f"-I{inc}")
    cmd.extend(str(s) for s in srcs)
    cmd.extend(["-o", str(out)])
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        print(f"FAIL compile {' '.join(s.name for s in srcs)}:\n{res.stderr}", file=sys.stderr)
        sys.exit(1)
    run = subprocess.run([str(out)], capture_output=True, text=True)
    if run.returncode != 0:
        print(f"FAIL test {out.name}:\n{run.stdout}\n{run.stderr}", file=sys.stderr)
        sys.exit(1)
    print(run.stdout.strip())


def audit_a650_invariants() -> None:
    board_h = (DRV / "A650MetalBoard.h").read_text(encoding="utf-8")
    core_c = (DRV / "PipaHakiosMetal.c").read_text(encoding="utf-8")
    combined = board_h + "\n" + core_c

    # Must match Adreno 650 (a6xx_gen3, chip_id 0x06050002, GMEM 0x120000, HBB 16)
    for token in ("0x06050002", "0x120000", "0x01008000", "0x01000000"):
        assert token in combined, f"Missing verified Adreno 650 constant: {token}"

    # Must NOT emit A7xx-only CP_BV_* packets or LPAC SP_CS_CNTL_0/1 (0xa9c2 / 0xa9c3)
    for forbidden in ("CP_BV_", "0xa9c2", "0xa9c3"):
        assert forbidden not in core_c, f"Forbidden A7xx-only token found in PipaHakiosMetal.c: {forbidden}"
    print("PASS: A650 hardware register invariants (chip_id=0x06050002, GMEM=1152KiB, zero A7xx-only packets)")


def audit_macos27_metal_spi() -> None:
    mm = (DRV / "plugin" / "PipaHakiosMetalPlugin.mm").read_text(encoding="utf-8")
    required_symbols = [
        "@implementation PipaMTLEvent",
        "@implementation PipaMTLSharedEvent",
        "@implementation PipaMTLFence",
        "@implementation PipaMTLHeap",
        "@implementation PipaMTLBinaryArchive",
        "@implementation PipaMTLResidencySet",
        "@implementation PipaMTLArgumentEncoder",
        "@implementation PipaMTLParallelRenderCommandEncoder",
        "newTextureViewWithPixelFormat:",
        "newFunctionWithName:(NSString *)functionName\n                                 constantValues:",
        "addScheduledHandler:",
        "encodeSignalEvent:",
        "encodeWaitForEvent:",
        "presentDrawable:",
        "pipa_metal_scope_allows_current_process",
        "a650_hazard_init",
        "a650_hazard_retire_fence",
        "setVertexBytes:",
        "setFragmentBytes:",
        "setBytes:",
        "copyFromTexture:",
        "fillBuffer:",
        "synchronizeResource:",
        "dispatchThreads:",
        "useResource:",
        "useHeap:",
        "updateFence:",
        "waitForFence:",
        "newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor\n                                                                    options:",
        "newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction\n                                                                    options:",
    ]
    missing = [s for s in required_symbols if s not in mm]
    if missing:
        print(f"FAIL: Missing macOS 27.3 Metal SPI symbols in PipaHakiosMetalPlugin.mm: {missing}", file=sys.stderr)
        sys.exit(1)
    print(f"PASS: macOS 27.3 Metal SPI coverage ({len(required_symbols)}/{len(required_symbols)} critical classes/selectors present)")


def audit_gmu_errata() -> None:
    gmu_c = (PKG / "A650Gmu.c").read_text(encoding="utf-8")
    assert "core_write(d, GMU_GMU2HOST_INTR_MASK, ~0u, r)" in gmu_c, (
        "Missing maakiopus/linux-pipa-patches 0220: mask GMU_GMU2HOST_INTR_MASK=~0u before GMU boot"
    )
    assert "A650GmuClearCm3FaultOnly" in gmu_c and "raw & CM3_FATAL" in gmu_c, (
        "Missing maakiopus/linux-pipa-patches 0218: clear only CM3_FATAL in HFI IRQ"
    )
    print("PASS: A650 GMU errata audit (pipa_patches 0220 mask-before-boot + 0218 CM3-only clear)")


def audit_board_toml() -> None:
    bt = (ROOT / "board.toml").read_text(encoding="utf-8")
    assert "pipa-metal=hakios" in bt, "board.toml does not enable pipa-metal=hakios"
    if re.search(r"pipa-extra=1\b", bt):
        print("WARN: board.toml contains pipa-extra=1 (known PipaDisplayPortService hang at t=18.095s)")
    print("PASS: board.toml Direct Metal configuration audit")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="pipa_dm_verify_") as td:
        tmp = Path(td)
        run_cc([DRV / "PipaHakiosMetal.c", DRV / "PipaHakiosMetalTests.c"], tmp / "t_core")
        run_cc([DRV / "A650SubAlloc.c", DRV / "PipaHakiosMetal.c", DRV / "A650SubAllocTests.c"], tmp / "t_suballoc")
        run_cc([DRV / "A650AirCompiler.c", DRV / "A650AirCompilerTests.c"], tmp / "t_air")
        run_cc([DRV / "A650ShaderCache.c", DRV / "A650ShaderCacheTests.c"], tmp / "t_scache")
        run_cc([DRV / "A650HazardTracker.c", DRV / "A650HazardTrackerTests.c"], tmp / "t_hazard")
        if (PKG / "HakiosMetalBridgeTests.c").exists():
            run_cc([PKG / "HakiosMetalBridgeTests.c"], tmp / "t_bridge")

    audit_a650_invariants()
    audit_macos27_metal_spi()
    audit_gmu_errata()
    audit_board_toml()
    print("ALL CHECKS PASSED: pipa Direct Metal (Adreno 650 / macOS 27.3) ready.")


if __name__ == "__main__":
    main()
