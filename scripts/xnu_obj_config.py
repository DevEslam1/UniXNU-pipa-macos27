#!/usr/bin/env python3
"""Resolve XNU build object directory (RELEASE_ARM64_BCM2837 vs DEVELOPMENT_ARM64_BCM2837)."""
import os
from pathlib import Path


def resolve_xnu_build_variant(root: Path) -> tuple[str, str]:
    """Return (obj_dir_name, flavor), e.g. ('RELEASE_ARM64_BCM2837', 'RELEASE')."""
    forced = os.environ.get("UNIXNU_KERNEL_CONFIG", "").strip().upper()
    if forced in ("RELEASE", "DEVELOPMENT"):
        return f"{forced}_ARM64_BCM2837", forced
    rel_probe = root / "build/xnu/ios-obj/RELEASE_ARM64_BCM2837/iokit/RELEASE/IOPlatformExpert.cpo.json"
    if rel_probe.is_file():
        return "RELEASE_ARM64_BCM2837", "RELEASE"
    return "DEVELOPMENT_ARM64_BCM2837", "DEVELOPMENT"


def xnu_recipe_path(root: Path, subsys: str, filename: str) -> Path:
    obj_dir, flavor = resolve_xnu_build_variant(root)
    return root / "build/xnu/ios-obj" / obj_dir / subsys / flavor / filename
