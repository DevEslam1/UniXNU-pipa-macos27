#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Unit tests for scripts/setup-multiboot.py (Xiaomi Pad 6 Multi-OS GPT planner & safety validator)."""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "setup-multiboot.py"
SPEC = importlib.util.spec_from_file_location("setup_multiboot", SCRIPT)
assert SPEC and SPEC.loader
MB = importlib.util.module_from_spec(SPEC)
sys.modules["setup_multiboot"] = MB
SPEC.loader.exec_module(MB)


class TestSetupMultiboot(unittest.TestCase):
    def test_all_presets_128gb_and_256gb_valid(self) -> None:
        for storage in ("128gb", "256gb"):
            for preset in ("dual-android-unixnu", "dual-woa-unixnu", "triple-android-woa-unixnu", "quad-all", "macos-80gb"):
                for os_ver in ("17", "26", "27", "macos-27"):
                    plan = MB.build_multiboot_plan(storage=storage, preset=preset, unixnu_os=os_ver)
                    self.assertEqual(MB.validate_plan(plan), [])
                    self.assertEqual(plan.lba_bytes, 4096)
                    self.assertGreaterEqual(plan.region_first_lba, 0x293000)
                    # Every partition 1 MiB aligned & strictly non-overlapping
                    prev = plan.region_first_lba - 1
                    for part in plan.partitions:
                        self.assertEqual(part.first_lba % MB.SECTORS_PER_MIB, 0)
                        self.assertGreater(part.first_lba, prev)
                        self.assertLessEqual(part.last_lba, plan.region_last_lba)
                        self.assertGreaterEqual(part.part_num, 34)
                        prev = part.last_lba

    def test_128gb_matches_board_toml_geometry(self) -> None:
        plan = MB.build_multiboot_plan(storage="128gb", preset="dual-android-unixnu", unixnu_os="27")
        self.assertEqual(plan.region_first_lba, 0x293000)
        self.assertEqual(plan.region_last_lba, 0x1D387FA)
        self.assertAlmostEqual(plan.region_gib, 106.586, places=2)
        self.assertEqual(plan.partitions[0].label, "PIPAESP")
        self.assertEqual(plan.partitions[1].label, "userdata")
        self.assertEqual(plan.partitions[2].label, "unixnu")
        self.assertIn("first_lba =", plan.board_toml_userdata_snippet)
        self.assertIn("lba_bytes = 4096", plan.board_toml_userdata_snippet)

    def test_256gb_matches_test3h_hardware_geometry(self) -> None:
        plan = MB.build_multiboot_plan(storage="256gb", preset="quad-all", unixnu_os="macos-27")
        self.assertEqual(plan.region_first_lba, 0x293000)
        self.assertEqual(plan.region_last_lba, 0x3B037FA)
        self.assertEqual(plan.region_sectors, 59_181_051)
        self.assertAlmostEqual(plan.region_gib, 225.758, places=2)
        roles = [p.role for p in plan.partitions]
        self.assertEqual(roles, ["esp", "android", "windows", "linux", "unixnu"])
        self.assertEqual(len(plan.boot_entries), 4)

    def test_256gb_macos_80gb_in_place_exact_lbas_and_commands(self) -> None:
        plan = MB.build_multiboot_plan(storage="256gb", preset="macos-80gb", unixnu_os="macos-27")
        self.assertEqual(MB.validate_plan(plan), [])
        self.assertEqual(len(plan.partitions), 2)

        userdata, unixnu = plan.partitions
        # Exact Test 3h 256 GB non-destructive split keeping HyperOS intact on sda34
        self.assertEqual(userdata.part_num, 34)
        self.assertEqual(userdata.label, "userdata")
        self.assertEqual(userdata.first_lba, 0x293000)
        self.assertEqual(userdata.last_lba, 0x27036FF)
        self.assertEqual(userdata.sectors, 38_209_280)
        self.assertAlmostEqual(userdata.size_gib, 145.7568, places=3)

        self.assertEqual(unixnu.part_num, 35)
        self.assertEqual(unixnu.label, "unixnu")
        self.assertEqual(unixnu.first_lba, 0x2703700)
        self.assertEqual(unixnu.last_lba, 0x3B036FF)
        self.assertEqual(unixnu.sectors, 20_971_520)
        self.assertEqual(unixnu.size_gib, 80.0)
        self.assertEqual(unixnu.sgdisk_code, "8300")
        self.assertEqual(unixnu.type_guid, "0FC63DAF-8483-4772-8E79-3D69D8477DE4")
        self.assertEqual(plan.free_tail_sectors, 251)
        self.assertEqual(userdata.sectors + unixnu.sectors + plan.free_tail_sectors, plan.region_sectors)

        # Board snippet points strictly at sda35 unixnu with 60 GiB suggested Data volume (matching board.toml data_gib = 60)
        self.assertIn("first_lba = 0x2703700", plan.board_toml_userdata_snippet)
        self.assertIn("last_lba = 0x3b036ff", plan.board_toml_userdata_snippet)
        self.assertIn("Suggested data_gib for macos-27.3-26C5035r: 60", plan.board_toml_userdata_snippet)

        # TWRP command plan shrinks F2FS/ext4 before GPT edit, never formats PIPAESP onto sda34
        sg_text = "\n".join(plan.sgdisk_commands)
        self.assertIn("resize.f2fs -t 38209280 /dev/block/sda34", sg_text)
        self.assertIn("resize2fs /dev/block/sda34 38209280", sg_text)
        self.assertIn("--new=35:40908544:61880063", sg_text)
        self.assertIn("fastboot flash unixnu", sg_text)
        self.assertNotIn("mkfs.fat", sg_text)

    def test_refuses_intruding_into_android_sda1_33(self) -> None:
        with self.assertRaises(ValueError):
            MB.build_multiboot_plan(storage="128gb", first_lba_override=0x292000)

    def test_refuses_overflow_and_undersized_partitions(self) -> None:
        with self.assertRaises(ValueError):
            MB.build_multiboot_plan(storage="128gb", preset="dual-android-unixnu", custom_mib={"android": 200 * 1024})
        with self.assertRaises(ValueError):
            MB.build_multiboot_plan(storage="128gb", preset="dual-android-unixnu", custom_mib={"esp": 64})
        with self.assertRaises(ValueError):
            MB.build_multiboot_plan(storage="128gb", preset="dual-android-unixnu", custom_mib={"android": 4 * 1024})

    def test_refuses_writing_inside_woa_others_or_dev(self) -> None:
        plan = MB.build_multiboot_plan(storage="128gb", preset="dual-android-unixnu")
        with self.assertRaises(PermissionError):
            MB.write_plan_bundle(plan, Path("/run/media/eslam/linux/woa/evil-plan"))
        with self.assertRaises(PermissionError):
            MB.write_plan_bundle(plan, Path("/run/media/eslam/linux/Others/evil-plan"))
        with self.assertRaises(PermissionError):
            MB.write_plan_bundle(plan, Path("/dev/null-plan"))

    def test_write_plan_bundle_and_cli_json(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td) / "plan_out"
            res = subprocess.run(
                [
                    sys.executable,
                    str(SCRIPT),
                    "--storage", "256gb",
                    "--preset", "triple-android-woa-unixnu",
                    "--unixnu-os", "27",
                    "--json",
                    "--write-plan", str(out_dir),
                ],
                check=True,
                capture_output=True,
                text=True,
            )
            data = json.loads(res.stdout)
            self.assertEqual(data["storage_profile"], "256gb")
            self.assertEqual(data["preset"], "triple-android-woa-unixnu")
            self.assertEqual(len(data["partitions"]), 4)
            self.assertTrue((out_dir / "multiboot-plan.json").is_file())
            self.assertTrue((out_dir / "apply-sgdisk-plan.sh").is_file())
            self.assertTrue((out_dir / "board-userdata-override.toml").is_file())
            self.assertTrue((out_dir / "uefi-boot-entries.json").is_file())
            sgdisk_text = (out_dir / "apply-sgdisk-plan.sh").read_text(encoding="utf-8")
            self.assertIn("sgdisk --backup=", sgdisk_text)
            self.assertIn("mkfs.fat -F32 -S 4096 -n PIPAESP", sgdisk_text)


if __name__ == "__main__":
    unittest.main()
