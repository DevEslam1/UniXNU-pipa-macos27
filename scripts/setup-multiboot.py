#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Safe --dry-run-default Multi-OS GPT partition planner & validator for Xiaomi Pad 6 (pipa, SM8250).

Plans non-overlapping, 1 MiB-aligned GPT layouts inside Android's `sda34` (`userdata`) region on
UFS 3.1 LUN 0 (`/dev/block/sda`, 4096-byte logical sectors) so HyperOS (Android), Windows on ARM,
Linux, and UniXNU (iPadOS 17 / 26 / 27 or macOS 27) can coexist safely without touching partitions
`sda1..sda33` (`super`, `persist`, `metadata`, `misc`, etc.).

Safety guarantees:
  - Strictly read-only / planning-only: NEVER opens or writes any block device (`/dev/*`).
  - Hard PermissionError guard refusing any file output inside `/run/media/eslam/linux/woa/` or `/dev/`.
  - Defaults to `--dry-run`; `--write-plan <dir>` emits JSON + `sgdisk`/`parted` scripts + `board.toml`
    `[userdata]` snippet + UEFI/DarwinBoot menu configuration into a user-chosen staging directory.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

LBA_BYTES = 4096
MIB_BYTES = 1024 * 1024
GIB_BYTES = 1024 * 1024 * 1024
SECTORS_PER_MIB = MIB_BYTES // LBA_BYTES        # 256 sectors (1 MiB alignment)
SECTORS_PER_GIB = GIB_BYTES // LBA_BYTES        # 262,144 sectors

# Verified Xiaomi Pad 6 (pipa) UFS 3.1 LUN 0 (/dev/block/sda) userdata (p34) geometry:
# - 128 GB: exact tablet GPT recorded in board.toml (0x293000..0x1d387fa = 27,940,859 sectors = 106.59 GiB)
# - 256 GB: exact hardware-measured Test 3h tablet GPT (0x293000..0x3b037fa = 59,181,051 sectors = 225.76 GiB)
STORAGE_PROFILES: Dict[str, Dict[str, int]] = {
    "128gb": {
        "first_lba": 0x293000,
        "last_lba": 0x1D387FA,
        "lba_bytes": LBA_BYTES,
        "base_part_num": 34,
    },
    "256gb": {
        "first_lba": 0x293000,
        "last_lba": 0x3B037FA,
        "lba_bytes": LBA_BYTES,
        "base_part_num": 34,
    },
}

# Standard GPT Partition Type GUIDs & sgdisk short codes
TYPE_GUIDS: Dict[str, Tuple[str, str]] = {
    "esp":          ("C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "EF00"),
    "android":      ("0FC63DAF-8483-4772-8E79-3D69D8477DE4", "8300"),
    "windows":      ("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "0700"),
    "linux":        ("B921B045-1DF0-41C3-AF44-4C6F280D3FAE", "8305"),
    "unixnu":       ("7C3457EF-0000-11AA-AA11-00306543ECAC", "AF0A"),
    # Linux filesystem data GUID (matches UniXNU/scripts/dual_sys/gpt.py LINUX_DATA for fastboot flash unixnu)
    "unixnu_linux": ("0FC63DAF-8483-4772-8E79-3D69D8477DE4", "8300"),
}

MIN_SIZES_MIB: Dict[str, int] = {
    "esp": 256,
    "android": 16 * 1024,
    "windows": 32 * 1024,
    "linux": 16 * 1024,
    "unixnu": 24 * 1024,
}

# In-place non-destructive presets keep Android `userdata` at sda34 (shrunk in place, no PIPAESP wipe)
# and append `unixnu` at sda35 (fastboot-flashable LINUX_DATA GUID, booted via `fastboot boot boot.img`).
IN_PLACE_PRESETS = frozenset({"macos-80gb"})

# Default preset allocations (MiB; 0 means "take remaining usable space")
PRESETS: Dict[str, Dict[str, Dict[str, int]]] = {
    "128gb": {
        "dual-android-unixnu":       {"esp": 512,  "android": 40 * 1024, "unixnu": 0},
        "dual-woa-unixnu":           {"esp": 1024, "windows": 52 * 1024, "unixnu": 0},
        "triple-android-woa-unixnu": {"esp": 1024, "android": 24 * 1024, "windows": 40 * 1024, "unixnu": 0},
        "quad-all":                  {"esp": 1024, "android": 20 * 1024, "windows": 36 * 1024, "linux": 16 * 1024, "unixnu": 0},
        "macos-80gb":                {"android": 0, "unixnu": 80 * 1024},
    },
    "256gb": {
        "dual-android-unixnu":       {"esp": 1024, "android": 96 * 1024, "unixnu": 0},
        "dual-woa-unixnu":           {"esp": 1024, "windows": 120 * 1024, "unixnu": 0},
        "triple-android-woa-unixnu": {"esp": 1024, "android": 64 * 1024, "windows": 80 * 1024, "unixnu": 0},
        "quad-all":                  {"esp": 1024, "android": 48 * 1024, "windows": 72 * 1024, "linux": 32 * 1024, "unixnu": 0},
        "macos-80gb":                {"android": 0, "unixnu": 80 * 1024},
    },
}

UNIXNU_OS_MAP: Dict[str, Dict[str, str]] = {
    "17":       {"profile": "ipados-17.7.11-21H461", "title": "Xiaomi Pad 6: iPadOS 17.7.11", "esp_dir": "\\EFI\\UniXNU\\ipados17"},
    "26":       {"profile": "ipados-26.5.2-23F84",   "title": "Xiaomi Pad 6: iPadOS 26.5.2",  "esp_dir": "\\EFI\\UniXNU\\ipados26"},
    "27":       {"profile": "ipados-27.0.1-24A446",  "title": "Xiaomi Pad 6: iPadOS 27.0.1",  "esp_dir": "\\EFI\\UniXNU\\ipados27"},
    "macos-27": {"profile": "macos-27.3-26C5035r",   "title": "Xiaomi Pad 6: macOS 27.3",     "esp_dir": "\\EFI\\UniXNU\\macos27"},
}

FORBIDDEN_WRITE_PREFIXES = (
    "/run/media/eslam/linux/woa",
    "/run/media/eslam/linux/Others",
    "/dev",
)


@dataclass
class PartitionEntry:
    part_num: int
    role: str
    label: str
    type_guid: str
    sgdisk_code: str
    filesystem: str
    first_lba: int
    last_lba: int
    sectors: int
    size_mib: float
    size_gib: float


@dataclass
class BootMenuEntry:
    id: str
    title: str
    loader_path: str
    partition_label: str
    notes: str


@dataclass
class MultibootPlan:
    storage_profile: str
    preset: str
    unixnu_os: str
    lba_bytes: int
    region_first_lba: int
    region_last_lba: int
    region_sectors: int
    region_gib: float
    partitions: List[PartitionEntry]
    free_tail_sectors: int
    boot_entries: List[BootMenuEntry]
    board_toml_userdata_snippet: str
    sgdisk_commands: List[str]
    parted_commands: List[str]


def _align_up(lba: int, align: int = SECTORS_PER_MIB) -> int:
    return ((lba + align - 1) // align) * align


def _align_down(lba: int, align: int = SECTORS_PER_MIB) -> int:
    return (lba // align) * align


def _guard_output_path(path: Path) -> Path:
    resolved = path.resolve()
    s = str(resolved)
    for prefix in FORBIDDEN_WRITE_PREFIXES:
        if s == prefix or s.startswith(prefix + "/"):
            raise PermissionError(f"Refusing to write inside protected path: {resolved}")
    return resolved


def validate_plan(plan: MultibootPlan) -> List[str]:
    """Validate strict GPT alignment, non-overlap, bounds, label, and minimum-size invariants."""
    errors: List[str] = []
    if plan.lba_bytes != LBA_BYTES:
        errors.append(f"Expected 4096-byte UFS sectors, got {plan.lba_bytes}")
    if plan.region_first_lba < 0x293000:
        errors.append(f"region_first_lba {hex(plan.region_first_lba)} intrudes into Android sda1..sda33 (< 0x293000)")
    if not plan.partitions:
        errors.append("Plan contains zero partitions")
        return errors

    seen_nums = set()
    seen_labels = set()
    prev_last = plan.region_first_lba - 1
    for p in plan.partitions:
        if p.part_num < 34:
            errors.append(f"Partition {p.label} number {p.part_num} < 34 (would overwrite Android sda1..sda33)")
        if p.part_num in seen_nums:
            errors.append(f"Duplicate partition number {p.part_num}")
        seen_nums.add(p.part_num)

        if not p.label or len(p.label) > 36:
            errors.append(f"Invalid GPT label length for '{p.label}'")
        if p.label in seen_labels:
            errors.append(f"Duplicate GPT label '{p.label}'")
        seen_labels.add(p.label)

        if p.first_lba < plan.region_first_lba:
            errors.append(f"{p.label} first_lba {hex(p.first_lba)} < region start {hex(plan.region_first_lba)}")
        if p.last_lba > plan.region_last_lba:
            errors.append(f"{p.label} last_lba {hex(p.last_lba)} > region end {hex(plan.region_last_lba)}")
        if p.first_lba <= prev_last:
            errors.append(f"{p.label} overlaps previous partition ({hex(p.first_lba)} <= {hex(prev_last)})")
        if p.first_lba % SECTORS_PER_MIB != 0:
            errors.append(f"{p.label} first_lba {hex(p.first_lba)} is not 1 MiB (256-sector) aligned")
        if p.sectors != (p.last_lba - p.first_lba + 1) or p.sectors <= 0:
            errors.append(f"{p.label} invalid sector count {p.sectors}")

        min_mib = MIN_SIZES_MIB.get(p.role, 64)
        if p.size_mib + 1e-6 < min_mib:
            errors.append(f"{p.label} ({p.size_mib:.1f} MiB) is below minimum {min_mib} MiB for role '{p.role}'")
        prev_last = p.last_lba

    return errors


def build_multiboot_plan(
    storage: str = "128gb",
    preset: str = "dual-android-unixnu",
    unixnu_os: str = "27",
    first_lba_override: Optional[int] = None,
    last_lba_override: Optional[int] = None,
    custom_mib: Optional[Dict[str, int]] = None,
) -> MultibootPlan:
    if storage not in STORAGE_PROFILES:
        raise ValueError(f"Unknown storage profile '{storage}' (expected: {', '.join(STORAGE_PROFILES)})")
    if preset not in PRESETS[storage]:
        raise ValueError(f"Unknown preset '{preset}' (expected: {', '.join(PRESETS[storage])})")
    if unixnu_os not in UNIXNU_OS_MAP:
        raise ValueError(f"Unknown unixnu_os '{unixnu_os}' (expected: {', '.join(UNIXNU_OS_MAP)})")

    prof = STORAGE_PROFILES[storage]
    region_first = first_lba_override if first_lba_override is not None else prof["first_lba"]
    region_last = last_lba_override if last_lba_override is not None else prof["last_lba"]
    if region_first < 0x293000:
        raise ValueError(f"Refusing first_lba {hex(region_first)} < 0x293000 (protects Android sda1..sda33)")
    if region_last <= region_first:
        raise ValueError(f"Invalid LBA window {hex(region_first)}..{hex(region_last)}")

    region_sectors = region_last - region_first + 1
    region_gib = (region_sectors * LBA_BYTES) / GIB_BYTES

    in_place = preset in IN_PLACE_PRESETS
    # Determine role allocation order (ESP first when present, then Android userdata, Windows, Linux, UniXNU last).
    alloc = dict(PRESETS[storage][preset])
    if custom_mib:
        for role, mib in custom_mib.items():
            if mib is not None:
                if mib == 0 and role != "unixnu" and not (in_place and role == "android"):
                    alloc.pop(role, None)
                else:
                    alloc[role] = mib

    ordered_roles = [r for r in ("esp", "android", "windows", "linux", "unixnu") if r in alloc]
    if not in_place and "esp" not in ordered_roles:
        raise ValueError("Layout must include an 'esp' partition")
    if in_place and (ordered_roles != ["android", "unixnu"]):
        raise ValueError(f"In-place preset '{preset}' requires exactly ['android', 'unixnu'], got {ordered_roles}")

    role_meta = {
        "esp":     ("PIPAESP",    "FAT32 (4096B sector)"),
        "android": ("userdata",   "f2fs / ext4 (HyperOS — shrunk in place)" if in_place else "f2fs / ext4 (HyperOS)"),
        "windows": ("win",        "NTFS (Windows on ARM)"),
        "linux":   ("linux_root", "ext4 / btrfs (ARM64 Linux)"),
        "unixnu":  (
            "unixnu",
            f"UniXNU SHNGROOT / APFS ({UNIXNU_OS_MAP[unixnu_os]['profile']}, fastboot-flashable 8300)"
            if in_place
            else f"APFS / UniXNU ({UNIXNU_OS_MAP[unixnu_os]['profile']})",
        ),
    }

    # Align usable window start up to 1 MiB and end down to 1 MiB boundary (-1 for inclusive last_lba)
    cursor = _align_up(region_first)
    usable_end = _align_down(region_last + 1) - 1

    # Compute fixed-size sum so any single role with alloc == 0 takes the exact remaining aligned sectors
    remainder_roles = [r for r in ordered_roles if alloc[r] == 0]
    if len(remainder_roles) > 1:
        raise ValueError(f"At most one partition may use remainder sizing (0), got {remainder_roles}")

    fixed_sectors = sum(alloc[r] * SECTORS_PER_MIB for r in ordered_roles if alloc[r] > 0)
    total_usable_sectors = usable_end - cursor + 1
    if fixed_sectors > total_usable_sectors:
        raise ValueError(
            f"Requested fixed partitions ({fixed_sectors / SECTORS_PER_GIB:.2f} GiB) exceed "
            f"usable region ({total_usable_sectors / SECTORS_PER_GIB:.2f} GiB)"
        )
    remainder_sectors = total_usable_sectors - fixed_sectors

    partitions: List[PartitionEntry] = []
    part_num = prof["base_part_num"]
    for role in ordered_roles:
        req_mib = alloc[role]
        if req_mib == 0:
            sectors = remainder_sectors
        else:
            sectors = req_mib * SECTORS_PER_MIB
        p_first = cursor
        p_last = cursor + sectors - 1
        if p_last > region_last:
            raise ValueError(f"Partition '{role}' overflows region_last {hex(region_last)}")
        label, fs = role_meta[role]
        guid, code = TYPE_GUIDS["unixnu_linux"] if (in_place and role == "unixnu") else TYPE_GUIDS[role]
        partitions.append(
            PartitionEntry(
                part_num=part_num,
                role=role,
                label=label,
                type_guid=guid,
                sgdisk_code=code,
                filesystem=fs,
                first_lba=p_first,
                last_lba=p_last,
                sectors=sectors,
                size_mib=(sectors * LBA_BYTES) / MIB_BYTES,
                size_gib=(sectors * LBA_BYTES) / GIB_BYTES,
            )
        )
        cursor = p_last + 1
        part_num += 1

    free_tail = region_last - (partitions[-1].last_lba)

    # Generate sgdisk & parted command plans (for manual execution inside TWRP/Linux recovery ONLY)
    if in_place:
        android_p = partitions[0]
        unixnu_p = partitions[1]
        sgdisk_cmds = [
            "# DRY-RUN PLAN ONLY — In-place HyperOS + UniXNU split (keeps HyperOS intact on sda34; NO PIPAESP wipe!).",
            "# Run inside TWRP / recovery shell AFTER verifying `sgdisk --print /dev/block/sda` and unmounting /data!",
            "sgdisk --backup=/tmp/pipa-sda-gpt-backup.bin /dev/block/sda",
            "# Verify partition 34 is `userdata` spanning your expected LBA window before shrinking:",
            "sgdisk --info=34 /dev/block/sda",
            "umount /data 2>/dev/null || true",
            f"# STEP 1 (MANDATORY BEFORE GPT EDIT): Shrink the existing HyperOS filesystem to {android_p.sectors} x 4K blocks ({android_p.size_gib:.2f} GiB).",
            "#   - If HyperOS /data is F2FS (default on Xiaomi Pad 6): run fsck + resize.f2fs (or UniXNU/scripts/dual_sys/partition.py f2fs-shrink):",
            f"fsck.f2fs -f /dev/block/sda34 && resize.f2fs -t {android_p.sectors} /dev/block/sda34",
            f"#   - Alternatively, if /data is ext4: e2fsck -f /dev/block/sda34 && resize2fs /dev/block/sda34 {android_p.sectors}",
            "# STEP 2: Shrink GPT entry 34 in place (preserving exact start LBA) and append 80 GiB `unixnu` at sda35:",
            "sgdisk --delete=34 /dev/block/sda",
            (
                f"sgdisk --new={android_p.part_num}:{android_p.first_lba}:{android_p.last_lba} "
                f"--typecode={android_p.part_num}:{android_p.sgdisk_code} "
                f"--change-name={android_p.part_num}:'{android_p.label}' /dev/block/sda"
            ),
            (
                f"sgdisk --new={unixnu_p.part_num}:{unixnu_p.first_lba}:{unixnu_p.last_lba} "
                f"--typecode={unixnu_p.part_num}:{unixnu_p.sgdisk_code} "
                f"--change-name={unixnu_p.part_num}:'{unixnu_p.label}' /dev/block/sda"
            ),
            "sgdisk --verify /dev/block/sda && sgdisk --print /dev/block/sda",
            "# STEP 3 (HOST PC in fastboot mode after `adb reboot bootloader` — DO NOT format sda34!):",
            "# fastboot flash unixnu /run/media/eslam/Data/unixnu-macos27-rootfs/userdata-root.sparse.img",
            "# fastboot boot /run/media/eslam/linux/mac/out/macos-27.3/boot.img",
        ]
        parted_cmds = [
            "# DRY-RUN PLAN ONLY — Equivalent parted commands AFTER shrinking HyperOS filesystem on sda34:",
            "parted -s /dev/block/sda unit s print",
            f"parted -s /dev/block/sda unit s resizepart 34 {android_p.last_lba}s",
            f"parted -s /dev/block/sda unit s mkpart '{unixnu_p.label}' {unixnu_p.first_lba}s {unixnu_p.last_lba}s",
        ]
    else:
        sgdisk_cmds = [
            "# DRY-RUN PLAN ONLY — Run from TWRP / recovery shell after verifying `sgdisk -p /dev/block/sda`!",
            "sgdisk --backup=/tmp/pipa-sda-gpt-backup.bin /dev/block/sda",
            "# Verify partition 34 is `userdata` before removing:",
            "sgdisk --info=34 /dev/block/sda",
            "sgdisk --delete=34 /dev/block/sda",
        ]
        parted_cmds = [
            "# DRY-RUN PLAN ONLY — Equivalent parted commands (unit s, 4096-byte UFS sectors):",
            "parted -s /dev/block/sda unit s print",
            "parted -s /dev/block/sda rm 34",
        ]
        for p in partitions:
            sgdisk_cmds.append(
                f"sgdisk --new={p.part_num}:{p.first_lba}:{p.last_lba} "
                f"--typecode={p.part_num}:{p.sgdisk_code} "
                f"--change-name={p.part_num}:'{p.label}' /dev/block/sda"
            )
            parted_cmds.append(
                f"parted -s /dev/block/sda unit s mkpart '{p.label}' {p.first_lba}s {p.last_lba}s"
            )
        sgdisk_cmds.append("sgdisk --verify /dev/block/sda && sgdisk --print /dev/block/sda")
        sgdisk_cmds.append("mkfs.fat -F32 -S 4096 -n PIPAESP /dev/block/sda34")

    # Board.toml [userdata] snippet pointing strictly at the UniXNU partition
    unixnu_part = next((p for p in partitions if p.role == "unixnu"), None)
    if unixnu_part is not None:
        os_info = UNIXNU_OS_MAP[unixnu_os]
        reserve_gib = 20 if unixnu_os == "macos-27" else 16
        data_gib = max(12, int(unixnu_part.size_gib) - reserve_gib)
        board_snippet = (
            f"# Dedicated Multi-OS UniXNU slice ({unixnu_part.label}, sda{unixnu_part.part_num}, "
            f"{unixnu_part.size_gib:.2f} GiB) — {os_info['profile']}\n"
            f"[userdata]\n"
            f"first_lba = {hex(unixnu_part.first_lba)}\n"
            f"last_lba = {hex(unixnu_part.last_lba)}\n"
            f"lba_bytes = {LBA_BYTES}\n"
            f"# Suggested data_gib for {os_info['profile']}: {data_gib}\n"
        )
    else:
        board_snippet = "# No UniXNU partition in this layout.\n"

    # UEFI / Mu-Silicium + DarwinBoot menu entries
    boot_entries: List[BootMenuEntry] = []
    for p in partitions:
        if p.role == "android":
            boot_entries.append(
                BootMenuEntry(
                    id="hyperos",
                    title="Xiaomi HyperOS (Android)",
                    loader_path="boot_a/boot_b (stock ABL fastboot slot)",
                    partition_label=p.label,
                    notes=(
                        "HyperOS stays untouched on sda34; normal power-on boots Android as usual."
                        if in_place
                        else "Reboot without flashing uefi-pipa, or select Android slot in ABL/boot switcher."
                    ),
                )
            )
        elif p.role == "windows":
            boot_entries.append(
                BootMenuEntry(
                    id="woa",
                    title="Windows 11 on ARM (woa-pipa)",
                    loader_path="\\EFI\\Microsoft\\Boot\\bootaa64.efi",
                    partition_label=p.label,
                    notes="Booted from Mu-Silicium uefi-pipa menu via PIPAESP FAT32 (4096B sector).",
                )
            )
        elif p.role == "linux":
            boot_entries.append(
                BootMenuEntry(
                    id="linux",
                    title="Mainline Linux ARM64 (sm8250-xiaomi-pipa)",
                    loader_path="\\EFI\\Linux\\grubaa64.efi",
                    partition_label=p.label,
                    notes="Booted via GRUB/systemd-boot on PIPAESP with sm8250-xiaomi-pipa.dtb.",
                )
            )
        elif p.role == "unixnu":
            os_info = UNIXNU_OS_MAP[unixnu_os]
            boot_entries.append(
                BootMenuEntry(
                    id=f"unixnu-{unixnu_os}",
                    title=os_info["title"],
                    loader_path=(
                        "fastboot boot boot.img (DarwinBoot + payload.img)"
                        if in_place
                        else f"{os_info['esp_dir']}\\DarwinBoot.efi"
                    ),
                    partition_label=p.label,
                    notes=f"Profile {os_info['profile']}; reads [userdata] LBA {hex(p.first_lba)}..{hex(p.last_lba)}.",
                )
            )

    plan = MultibootPlan(
        storage_profile=storage,
        preset=preset,
        unixnu_os=unixnu_os,
        lba_bytes=LBA_BYTES,
        region_first_lba=region_first,
        region_last_lba=region_last,
        region_sectors=region_sectors,
        region_gib=round(region_gib, 3),
        partitions=partitions,
        free_tail_sectors=free_tail,
        boot_entries=boot_entries,
        board_toml_userdata_snippet=board_snippet,
        sgdisk_commands=sgdisk_cmds,
        parted_commands=parted_cmds,
    )
    errs = validate_plan(plan)
    if errs:
        raise ValueError("Invalid multiboot plan: " + "; ".join(errs))
    return plan


def write_plan_bundle(plan: MultibootPlan, out_dir: Path) -> List[Path]:
    safe_dir = _guard_output_path(out_dir)
    safe_dir.mkdir(parents=True, exist_ok=True)
    written: List[Path] = []

    p_json = safe_dir / "multiboot-plan.json"
    p_json.write_text(json.dumps(asdict(plan), indent=2) + "\n", encoding="utf-8")
    written.append(p_json)

    p_sg = safe_dir / "apply-sgdisk-plan.sh"
    p_sg.write_text("#!/bin/sh\nset -eu\n" + "\n".join(plan.sgdisk_commands) + "\n", encoding="utf-8")
    written.append(p_sg)

    p_toml = safe_dir / "board-userdata-override.toml"
    p_toml.write_text(plan.board_toml_userdata_snippet, encoding="utf-8")
    written.append(p_toml)

    p_menu = safe_dir / "uefi-boot-entries.json"
    p_menu.write_text(json.dumps([asdict(e) for e in plan.boot_entries], indent=2) + "\n", encoding="utf-8")
    written.append(p_menu)

    return written


def format_human_report(plan: MultibootPlan) -> str:
    lines = [
        f"Xiaomi Pad 6 (pipa) Multi-OS GPT Plan [DRY-RUN — NO DISK WRITTEN]",
        f"  Storage: {plan.storage_profile} | Preset: {plan.preset} | UniXNU OS: {plan.unixnu_os} ({UNIXNU_OS_MAP[plan.unixnu_os]['profile']})",
        f"  UFS LUN0 (/dev/block/sda) p34 window: {hex(plan.region_first_lba)}..{hex(plan.region_last_lba)} "
        f"({plan.region_sectors} x {plan.lba_bytes}B = {plan.region_gib:.2f} GiB)",
        "",
        f"  {'Part':<6} {'Label':<12} {'Code':<5} {'First LBA':<12} {'Last LBA':<12} {'Size GiB':>9}  Filesystem",
        f"  {'-'*6} {'-'*12} {'-'*5} {'-'*12} {'-'*12} {'-'*9}  {'-'*28}",
    ]
    for p in plan.partitions:
        lines.append(
            f"  sda{p.part_num:<3} {p.label:<12} {p.sgdisk_code:<5} {hex(p.first_lba):<12} "
            f"{hex(p.last_lba):<12} {p.size_gib:9.2f}  {p.filesystem}"
        )
    lines.append(f"\n  Free unallocated tail: {plan.free_tail_sectors} sectors ({plan.free_tail_sectors * LBA_BYTES / MIB_BYTES:.2f} MiB)")
    lines.append("\n  board.toml [userdata] override:\n" + "\n".join("    " + l for l in plan.board_toml_userdata_snippet.splitlines()))
    lines.append("\n  UEFI / Boot Menu Entries:")
    for e in plan.boot_entries:
        lines.append(f"    - [{e.id}] {e.title} -> {e.loader_path} (part: {e.partition_label})")
    return "\n".join(lines)


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Safe --dry-run-default Multi-OS GPT planner for Xiaomi Pad 6 (pipa).")
    ap.add_argument("--storage", choices=sorted(STORAGE_PROFILES), default="128gb", help="UFS storage SKU (default: 128gb)")
    ap.add_argument("--preset", choices=sorted(PRESETS["128gb"]), default="dual-android-unixnu", help="Multi-OS partition preset")
    ap.add_argument("--unixnu-os", choices=sorted(UNIXNU_OS_MAP), default="27", help="Target UniXNU OS profile")
    ap.add_argument("--first-lba", type=lambda s: int(s, 0), default=None, help="Override sda34 first LBA (hex/dec, >= 0x293000)")
    ap.add_argument("--last-lba", type=lambda s: int(s, 0), default=None, help="Override sda34 last LBA (hex/dec)")
    ap.add_argument("--esp-mib", type=int, default=None, help="Override ESP size in MiB")
    ap.add_argument("--android-gib", type=int, default=None, help="Override Android userdata size in GiB (0 removes)")
    ap.add_argument("--windows-gib", type=int, default=None, help="Override Windows NTFS size in GiB (0 removes)")
    ap.add_argument("--linux-gib", type=int, default=None, help="Override Linux root size in GiB (0 removes)")
    ap.add_argument("--unixnu-gib", type=int, default=None, help="Override UniXNU size in GiB (0 = remainder)")
    ap.add_argument("--dry-run", action="store_true", default=True, help="Plan & validate only (always default; never writes disks)")
    ap.add_argument("--json", action="store_true", help="Emit JSON plan to stdout")
    ap.add_argument("--write-plan", type=Path, default=None, help="Write JSON/sgdisk/board.toml plan files to directory (never /dev or /woa)")
    args = ap.parse_args(argv)

    custom_mib: Dict[str, int] = {}
    if args.esp_mib is not None:
        custom_mib["esp"] = args.esp_mib
    if args.android_gib is not None:
        custom_mib["android"] = args.android_gib * 1024
    if args.windows_gib is not None:
        custom_mib["windows"] = args.windows_gib * 1024
    if args.linux_gib is not None:
        custom_mib["linux"] = args.linux_gib * 1024
    if args.unixnu_gib is not None:
        custom_mib["unixnu"] = args.unixnu_gib * 1024

    try:
        plan = build_multiboot_plan(
            storage=args.storage,
            preset=args.preset,
            unixnu_os=args.unixnu_os,
            first_lba_override=args.first_lba,
            last_lba_override=args.last_lba,
            custom_mib=custom_mib or None,
        )
    except ValueError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    if args.write_plan is not None:
        written = write_plan_bundle(plan, args.write_plan)
        if not args.json:
            print("Wrote plan bundle:")
            for p in written:
                print(f"  {p}")

    if args.json:
        print(json.dumps(asdict(plan), indent=2))
    else:
        print(format_human_report(plan))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
