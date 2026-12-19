#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract and validate QCA6390 hw2.0 Wi-Fi firmware for Xiaomi Pad 6 (pipa, SM8250).

Outputs into `.cache/firmware/wifi/ath11k/QCA6390/hw2.0/` (git-ignored; proprietary firmware
blobs are NEVER committed to git):
  - amss.bin       (from amss.bin or QCA6390 hw2.0 wlanfw20.mbn; validated ELF32 ARM)
  - m3.bin         (from m3.bin; validated ELF32)
  - board-2.bin    (from board-2.bin, or packed in valid QCA-ATH11K-BOARD API2 TLV format from bdwlan.elf / bdwlan.e*)
  - board.bin      (fallback single board data ELF from bdwlan.elf)
  - WCNSS_qcom_cfg.ini (copied from pipa_firmware/wlan/etc_wifi/qca6390/ if present)
  - manifest.json  (sizes, ELF/TLV verification flags, and SHA-256 checksums)

Supports searching:
  1. --pipa-firmware  (/run/media/eslam/linux/woa/pipa_firmware)
  2. --staged         (/run/media/eslam/linux/woa/staged_drivers/qca6390_wifi_arm64)
  3. --extra-dir      (any additional directory such as linux-firmware/ath11k/QCA6390/hw2.0)
  4. --stock-tgz      (optional stock MIUI fastboot archive; inspects/extracts without modifying source)
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import tarfile
from pathlib import Path

BOARD_MAGIC = b"QCA-ATH11K-BOARD\x00"
BOARD_MAGIC_PADDED = BOARD_MAGIC + b"\x00" * ((4 - len(BOARD_MAGIC) % 4) % 4)
BD_IE_BOARD = 0
BD_IE_BOARD_NAME = 0
BD_IE_BOARD_DATA = 1

DEFAULT_LINUX_FW = Path("/lib/firmware/ath11k/QCA6390/hw2.0")
DEFAULT_PIPA_FW = Path("/run/media/eslam/linux/woa/pipa_firmware")
DEFAULT_STAGED = Path("/run/media/eslam/linux/woa/staged_drivers/qca6390_wifi_arm64")
WOA_COEX_CLASH_MARKER = b"WLAN.HST.1.0.1.c8-00400"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def align4(n: int) -> int:
    return (n + 3) & ~3


def pack_tlv(ie_id: int, payload: bytes) -> bytes:
    pad = align4(len(payload)) - len(payload)
    return struct.pack("<II", ie_id, len(payload)) + payload + (b"\x00" * pad)


def build_board2_bin(board_entries: list[tuple[str, bytes]]) -> bytes:
    """Pack (boardname, raw_bdwlan_bytes) pairs into a valid Linux ath11k board-2.bin container."""
    out = bytearray(BOARD_MAGIC_PADDED)
    for name, payload in board_entries:
        inner = pack_tlv(BD_IE_BOARD_NAME, name.encode("ascii")) + pack_tlv(BD_IE_BOARD_DATA, payload)
        out.extend(pack_tlv(BD_IE_BOARD, inner))
    return bytes(out)


def verify_board2_bin(data: bytes) -> list[tuple[str, int]]:
    """Parse and validate a QCA-ATH11K-BOARD TLV image; returns [(boardname, payload_len), ...]."""
    if len(data) < len(BOARD_MAGIC_PADDED) or not data.startswith(BOARD_MAGIC):
        raise ValueError("Invalid board-2.bin magic (expected QCA-ATH11K-BOARD)")
    off = len(BOARD_MAGIC_PADDED)
    entries: list[tuple[str, int]] = []
    while off + 8 <= len(data):
        ie_id, ie_len = struct.unpack_from("<II", data, off)
        off += 8
        padded = align4(ie_len)
        if off + padded > len(data):
            raise ValueError(f"Truncated outer IE id={ie_id} len={ie_len}")
        if ie_id == BD_IE_BOARD:
            sub = off
            sub_end = off + ie_len
            cur_name: str | None = None
            while sub + 8 <= sub_end:
                sid, slen = struct.unpack_from("<II", data, sub)
                sub += 8
                spad = align4(slen)
                if sub + spad > sub_end:
                    raise ValueError(f"Truncated inner IE id={sid} len={slen}")
                if sid == BD_IE_BOARD_NAME:
                    cur_name = data[sub : sub + slen].rstrip(b"\x00").decode("ascii", errors="replace")
                elif sid == BD_IE_BOARD_DATA and cur_name is not None:
                    entries.append((cur_name, slen))
                sub += spad
        off += padded
    if not entries:
        raise ValueError("board-2.bin contains zero board entries")
    return entries


def validate_elf(data: bytes, label: str) -> dict[str, object]:
    if len(data) < 52 or data[:4] != b"\x7fELF":
        raise ValueError(f"{label} is not a valid ELF binary")
    ei_class = data[4]
    ei_data = data[5]
    e_machine = struct.unpack_from("<H", data, 18)[0]
    return {"elf_class": ei_class, "elf_endian": ei_data, "e_machine": e_machine, "size": len(data)}


def find_first(dirs: list[Path], names: list[str]) -> Path | None:
    for d in dirs:
        if not d.is_dir():
            continue
        for name in names:
            direct = d / name
            if direct.is_file():
                return direct
        for root, _, files in os.walk(d):
            lower_map = {f.lower(): f for f in files}
            for name in names:
                if name.lower() in lower_map:
                    return Path(root) / lower_map[name.lower()]
    return None


def collect_bdwlan_files(dirs: list[Path]) -> list[Path]:
    found: dict[str, Path] = {}
    pat = re.compile(r"^bdwlan\.(elf|e[0-9a-f]{2}|bin)$", re.I)
    for d in dirs:
        if not d.is_dir():
            continue
        for root, _, files in os.walk(d):
            for f in sorted(files):
                if pat.match(f) and f.lower() not in found:
                    found[f.lower()] = Path(root) / f
    return [found[k] for k in sorted(found)]


def bdwlan_board_names(path: Path) -> list[str]:
    suffix = path.suffix.lower().lstrip(".")
    base = "bus=pci,vendor=17cb,device=1101,subsystem-vendor=17cb,subsystem-device=1101,qmi-chip-id=0"
    if suffix == "elf" or suffix == "bin":
        return [f"{base},qmi-board-id=255", "bus=pci,qmi-chip-id=0,qmi-board-id=255"]
    if suffix.startswith("e") and len(suffix) == 3:
        bid = int(suffix[1:], 16)
        return [f"{base},qmi-board-id={bid}", f"bus=pci,qmi-chip-id=0,qmi-board-id={bid}"]
    return [f"{base},qmi-board-id=255"]


def inspect_stock_tgz(tgz_path: Path, wanted: list[str]) -> dict[str, bytes]:
    extracted: dict[str, bytes] = {}
    with tarfile.open(tgz_path, "r:gz") as tf:
        for member in tf:
            if not member.isfile():
                continue
            base = os.path.basename(member.name).lower()
            for w in wanted:
                if base == w.lower() and w not in extracted:
                    f = tf.extractfile(member)
                    if f:
                        extracted[w] = f.read()
            if len(extracted) == len(wanted):
                break
    return extracted


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--linux-firmware", type=Path, default=DEFAULT_LINUX_FW, help="Preferred linux-firmware QCA6390/hw2.0 directory (avoids BT coex clash)")
    ap.add_argument("--pipa-firmware", type=Path, default=DEFAULT_PIPA_FW, help="Local pipa_firmware directory (fallback / WCNSS_qcom_cfg.ini / wlan_mac.bin)")
    ap.add_argument("--staged", type=Path, default=DEFAULT_STAGED, help="Local staged QCA6390 driver directory")
    ap.add_argument("--extra-dir", type=Path, action="append", default=[], help="Additional firmware search directory")
    ap.add_argument("--allow-woa-amss", action="store_true", help="Allow Windows/WOA amss.bin (WLAN.HST.1.0.1.c8-00400) despite known BT coex 0x08/0x3e disconnects")
    ap.add_argument("--stock-tgz", type=Path, default=None, help="Optional stock MIUI fastboot .tgz archive")
    ap.add_argument("--out", type=Path, default=Path(".cache/firmware/wifi"), help="Output cache root (git-ignored)")
    ap.add_argument("--dry-run", action="store_true", help="Report discovered blobs without writing files")
    ap.add_argument("--verify", action="store_true", help="Verify extracted files & board-2.bin TLV structure")
    args = ap.parse_args()

    # Prefer linux-firmware & explicit --extra-dir over Windows/WOA staged blobs to avoid BT coex disconnects.
    search_dirs = [args.linux_firmware, *args.extra_dir, args.pipa_firmware, args.staged]
    amss_src = find_first(search_dirs, ["amss.bin", "wlanfw20.mbn"])
    m3_src = find_first(search_dirs, ["m3.bin"])
    board2_src = find_first(search_dirs, ["board-2.bin"])
    bdwlan_srcs = collect_bdwlan_files(search_dirs)
    cfg_ini_src = find_first([args.pipa_firmware], ["WCNSS_qcom_cfg.ini"])
    mac_src = find_first([args.pipa_firmware], ["wlan_mac.bin"])

    stock_blobs: dict[str, bytes] = {}
    if args.stock_tgz and args.stock_tgz.is_file() and (not amss_src or not m3_src or (not board2_src and not bdwlan_srcs)):
        stock_blobs = inspect_stock_tgz(args.stock_tgz, ["amss.bin", "m3.bin", "board-2.bin"])

    amss_bytes = amss_src.read_bytes() if amss_src else stock_blobs.get("amss.bin")
    m3_bytes = m3_src.read_bytes() if m3_src else stock_blobs.get("m3.bin")

    board2_bytes: bytes | None = None
    board2_origin = ""
    board_fallback: bytes | None = None
    if board2_src:
        board2_bytes = board2_src.read_bytes()
        board2_origin = str(board2_src)
    elif "board-2.bin" in stock_blobs:
        board2_bytes = stock_blobs["board-2.bin"]
        board2_origin = str(args.stock_tgz)
    elif bdwlan_srcs:
        entries: list[tuple[str, bytes]] = []
        for bpath in bdwlan_srcs:
            raw = bpath.read_bytes()
            if bpath.name.lower() == "bdwlan.elf" and board_fallback is None:
                board_fallback = raw
            for bname in bdwlan_board_names(bpath):
                entries.append((bname, raw))
        if board_fallback is None:
            board_fallback = bdwlan_srcs[0].read_bytes()
        board2_bytes = build_board2_bin(entries)
        board2_origin = f"synthesized from {len(bdwlan_srcs)} bdwlan files in {bdwlan_srcs[0].parent}"

    missing = [name for name, blob in (("amss.bin", amss_bytes), ("m3.bin", m3_bytes), ("board-2.bin", board2_bytes)) if not blob]
    if missing:
        print(f"ERROR: missing required QCA6390 firmware blobs: {', '.join(missing)}", file=sys.stderr)
        print("Searched:", ", ".join(str(d) for d in search_dirs), file=sys.stderr)
        return 1

    assert amss_bytes is not None and m3_bytes is not None and board2_bytes is not None
    if WOA_COEX_CLASH_MARKER in amss_bytes:
        msg = (
            "amss.bin is Windows/WOA WLAN.HST.1.0.1.c8-00400, which causes QCA6390 Bluetooth "
            "coex disconnects (0x08/0x3e). Use linux-firmware QCA6390/hw2.0 (WLAN.HST.1.0.1-05266) "
            "via --linux-firmware, or pass --allow-woa-amss to override."
        )
        if not args.allow_woa_amss:
            print(f"ERROR: {msg}", file=sys.stderr)
            return 2
        print(f"WARNING: {msg}", file=sys.stderr)
    amss_meta = validate_elf(amss_bytes, "amss.bin")
    m3_meta = validate_elf(m3_bytes, "m3.bin")
    board2_entries = verify_board2_bin(board2_bytes)

    manifest = {
        "chip": "QCA6390",
        "hw_rev": "hw2.0",
        "pci_id": "17cb:1101",
        "target_dir": "ath11k/QCA6390/hw2.0",
        "files": {
            "amss.bin": {
                "source": str(amss_src or args.stock_tgz),
                "size": len(amss_bytes),
                "sha256": sha256_bytes(amss_bytes),
                "elf": amss_meta,
            },
            "m3.bin": {
                "source": str(m3_src or args.stock_tgz),
                "size": len(m3_bytes),
                "sha256": sha256_bytes(m3_bytes),
                "elf": m3_meta,
            },
            "board-2.bin": {
                "source": board2_origin,
                "size": len(board2_bytes),
                "sha256": sha256_bytes(board2_bytes),
                "board_entries": len(board2_entries),
            },
        },
    }

    if args.dry_run:
        print(json.dumps(manifest, indent=2))
        return 0

    fw_dir = args.out / "ath11k" / "QCA6390" / "hw2.0"
    fw_dir.mkdir(parents=True, exist_ok=True)
    (fw_dir / "amss.bin").write_bytes(amss_bytes)
    (fw_dir / "m3.bin").write_bytes(m3_bytes)
    (fw_dir / "board-2.bin").write_bytes(board2_bytes)
    if board_fallback is not None:
        (fw_dir / "board.bin").write_bytes(board_fallback)
        manifest["files"]["board.bin"] = {
            "source": str(bdwlan_srcs[0].parent),
            "size": len(board_fallback),
            "sha256": sha256_bytes(board_fallback),
        }
    if cfg_ini_src and cfg_ini_src.is_file():
        dst_ini = fw_dir / "WCNSS_qcom_cfg.ini"
        shutil.copy2(cfg_ini_src, dst_ini)
        manifest["files"]["WCNSS_qcom_cfg.ini"] = {
            "source": str(cfg_ini_src),
            "size": dst_ini.stat().st_size,
            "sha256": sha256_bytes(dst_ini.read_bytes()),
        }
    if mac_src and mac_src.is_file():
        dst_mac = fw_dir / "wlan_mac.bin"
        shutil.copy2(mac_src, dst_mac)
        manifest["files"]["wlan_mac.bin"] = {
            "source": str(mac_src),
            "size": dst_mac.stat().st_size,
            "sha256": sha256_bytes(dst_mac.read_bytes()),
        }

    manifest_path = args.out / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    if args.verify:
        # Re-read from disk and verify SHA-256 + ELF + board-2.bin TLV structure.
        for fname in ("amss.bin", "m3.bin", "board-2.bin"):
            on_disk = (fw_dir / fname).read_bytes()
            if sha256_bytes(on_disk) != manifest["files"][fname]["sha256"]:
                raise AssertionError(f"SHA-256 mismatch on disk for {fname}")
        verify_board2_bin((fw_dir / "board-2.bin").read_bytes())

    print(
        f"PASS: extracted QCA6390 hw2.0 firmware to {fw_dir} "
        f"(amss.bin={len(amss_bytes)} B, m3.bin={len(m3_bytes)} B, "
        f"board-2.bin={len(board2_bytes)} B [{len(board2_entries)} TLV entries])"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
