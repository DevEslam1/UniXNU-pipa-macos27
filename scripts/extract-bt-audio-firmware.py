#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract and validate Xiaomi Pad 6 (pipa, SM8250) Bluetooth & Audio firmware into .cache/firmware/.

Reads proprietary firmware blobs from a local read-only directory (default:
/run/media/eslam/linux/woa/pipa_firmware) and stages validated payloads into
<repo>/.cache/firmware/{bt,audio}/ (gitignored; never committed to git):

  1. QCA6390 Bluetooth rampatch & NVM TLV files:
       bt/htbtfw10.tlv, bt/htbtfw20.tlv, bt/htnv10.bin, bt/htnv20.bin
     Validates QCA TLV header (type 1=rampatch, 2=NVM; 24-bit LE length == size - 4).
  2. Quad AW88261 smart speaker amplifier ACF tuning:
       misc/aw882xx_acf.bin -> audio/aw882xx_acf.bin
     Validates AW_ACF_MAGIC_ID (0x0A15F908), DDE table bounds, CRC-8 (poly 0x8C) on
     every DDE chunk, and BIN_HDR byte-sum checksum on every register table chunk.
  3. Qualcomm ADSP PIL firmware (Xiaomi-signed):
       adsp/adsp.mdt + adsp/adsp.b00..bNN -> audio/adsp.mbn (squashed ELF32)
       adsp/adspr.jsn, adsp/adspua.jsn -> audio/
     Validates ELF program headers and JSON protection-domain manifests.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SRC = Path("/run/media/eslam/linux/woa/pipa_firmware")
DEFAULT_OUT = ROOT / ".cache" / "firmware"

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFCLASS64 = 2
QCOM_SEG_HASH = 2

AW_ACF_MAGIC_ID = 0x0A15F908
AW_ACF_HDR_SIZE = 80
AW_ACF_DDE_SIZE = 64
AW_ACF_BIN_HDR_SIZE = 64
AW_ACF_DATA_TYPE_REG = 4


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def validate_qca_tlv(data: bytes, expected_type: int, name: str) -> dict:
    if len(data) < 4:
        raise ValueError(f"{name}: truncated QCA TLV ({len(data)} bytes)")
    tlv_type = data[0]
    payload_len = data[1] | (data[2] << 8) | (data[3] << 16)
    if tlv_type != expected_type:
        raise ValueError(f"{name}: expected TLV type {expected_type}, got {tlv_type}")
    if payload_len + 4 != len(data):
        raise ValueError(
            f"{name}: TLV length mismatch (hdr={payload_len} + 4 != file={len(data)})"
        )
    segments = (len(data) + 242) // 243
    return {
        "name": name,
        "size": len(data),
        "tlv_type": tlv_type,
        "payload_len": payload_len,
        "edl_segments_243b": segments,
        "sha256": sha256_bytes(data),
    }


def aw_crc8(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0x8C
            else:
                crc >>= 1
    return crc


def validate_aw_acf(data: bytes, name: str) -> dict:
    if len(data) < AW_ACF_HDR_SIZE:
        raise ValueError(f"{name}: truncated ACF header ({len(data)} bytes)")
    magic, proj, cust, ver, _author, _ddt_sz, dde_num, hdr_sz, hdr_ver = struct.unpack_from(
        "<I24s16s4sIIIII", data, 0
    )
    if magic != AW_ACF_MAGIC_ID:
        raise ValueError(f"{name}: bad ACF magic {magic:#x} (expected {AW_ACF_MAGIC_ID:#x})")
    if hdr_sz < AW_ACF_HDR_SIZE or dde_num == 0 or hdr_sz + dde_num * AW_ACF_DDE_SIZE > len(data):
        raise ValueError(f"{name}: invalid ACF DDE table (hdr_sz={hdr_sz}, dde_num={dde_num})")

    reg_tables = 0
    devices = set()
    profiles = set()
    for i in range(dde_num):
        off = hdr_sz + i * AW_ACF_DDE_SIZE
        _t, _dname, dev_idx, _bus, _addr, prof, dtype, dsz, doff, dcrc = struct.unpack_from(
            "<I16sHHHHIIII", data, off
        )
        if doff + dsz > len(data):
            raise ValueError(f"{name}: DDE[{i}] out of bounds ({doff}+{dsz} > {len(data)})")
        chunk = data[doff : doff + dsz]
        calc_crc = aw_crc8(chunk)
        if calc_crc != (dcrc & 0xFF):
            raise ValueError(
                f"{name}: DDE[{i}] CRC-8 mismatch (calc={calc_crc:#04x} != hdr={dcrc:#04x})"
            )
        devices.add(dev_idx)
        profiles.add(prof)
        if dtype == AW_ACF_DATA_TYPE_REG:
            if dsz < AW_ACF_BIN_HDR_SIZE:
                raise ValueError(f"{name}: DDE[{i}] truncated BIN_HDR")
            expected_sum = struct.unpack_from("<I", chunk, 0)[0]
            calc_sum = sum(chunk[4:]) & 0xFFFFFFFF
            if calc_sum != expected_sum:
                raise ValueError(
                    f"{name}: DDE[{i}] BIN_HDR checksum mismatch ({calc_sum:#x} != {expected_sum:#x})"
                )
            reg_num = struct.unpack_from("<I", chunk, 60)[0]
            if AW_ACF_BIN_HDR_SIZE + reg_num * 4 > dsz:
                raise ValueError(f"{name}: DDE[{i}] reg_num={reg_num} exceeds chunk size {dsz}")
            reg_tables += 1

    return {
        "name": name,
        "size": len(data),
        "project": proj.split(b"\x00", 1)[0].decode("ascii", "replace"),
        "customer": cust.split(b"\x00", 1)[0].decode("ascii", "replace"),
        "hdr_version": hdr_ver,
        "dde_count": dde_num,
        "reg_table_count": reg_tables,
        "device_indices": sorted(devices),
        "profiles": sorted(profiles),
        "sha256": sha256_bytes(data),
    }


def parse_elf_ehdr(data: bytes):
    if len(data) < 52 or data[:4] != ELF_MAGIC:
        raise ValueError("Not an ELF file")
    e_class, e_data = data[4], data[5]
    if e_data != 1:
        raise ValueError(f"Unsupported ELF endianness: {e_data}")
    if e_class == ELFCLASS32:
        fmt = "<16s2H5I6H"
        fields = struct.unpack_from(fmt, data, 0)
        return False, struct.calcsize(fmt), fields[5], fields[9], fields[10]
    if e_class == ELFCLASS64:
        fmt = "<16s2HI3QI6H"
        fields = struct.unpack_from(fmt, data, 0)
        return True, struct.calcsize(fmt), fields[5], fields[9], fields[10]
    raise ValueError(f"Unsupported ELF class: {e_class}")


def parse_elf_phdr(data: bytes, offset: int, is_64: bool):
    if is_64:
        p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, _ = struct.unpack_from(
            "<2I6Q", data, offset
        )
    else:
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, _ = struct.unpack_from(
            "<8I", data, offset
        )
    return p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz


def squash_pil_mdt(mdt_path: Path) -> tuple[bytes, dict]:
    mdt_data = mdt_path.read_bytes()
    prefix = str(mdt_path)[:-4]
    is_64, ehdr_sz, phoff, phentsize, phnum = parse_elf_ehdr(mdt_data)
    if phnum == 0:
        raise ValueError(f"{mdt_path}: 0 program headers")

    phdrs = [parse_elf_phdr(mdt_data, phoff + i * phentsize, is_64) for i in range(phnum)]
    hash_offset = phdrs[0][5]
    max_end = max(
        [ehdr_sz, phoff + phnum * phentsize]
        + [p_offset + p_filesz for (_, _, p_offset, _, _, p_filesz, _) in phdrs if p_filesz > 0]
    )

    out = bytearray(max_end)
    out[:ehdr_sz] = mdt_data[:ehdr_sz]
    out[phoff : phoff + phnum * phentsize] = mdt_data[phoff : phoff + phnum * phentsize]

    loaded_segs = 0
    for i, (_p_type, p_flags, p_offset, _vaddr, _paddr, p_filesz, _memsz) in enumerate(phdrs):
        if p_filesz == 0:
            continue
        seg_type = (p_flags >> 24) & 7
        seg = b""
        if seg_type == QCOM_SEG_HASH and hash_offset + p_filesz <= len(mdt_data):
            seg = mdt_data[hash_offset : hash_offset + p_filesz]
            hash_offset += p_filesz
        else:
            bxx = Path(f"{prefix}.b{i:02d}")
            if not bxx.is_file():
                raise FileNotFoundError(f"Missing PIL segment file: {bxx}")
            seg = bxx.read_bytes()
            if len(seg) < p_filesz:
                raise ValueError(f"{bxx}: smaller than p_filesz ({len(seg)} < {p_filesz})")
            seg = seg[:p_filesz]
        out[p_offset : p_offset + p_filesz] = seg
        loaded_segs += 1

    blob = bytes(out)
    # Re-validate squashed ELF segment bounds.
    v64, _, vphoff, vphent, vphnum = parse_elf_ehdr(blob)
    for i in range(vphnum):
        _, _, poff, _, _, pfsz, _ = parse_elf_phdr(blob, vphoff + i * vphent, v64)
        if pfsz > 0 and poff + pfsz > len(blob):
            raise ValueError(f"Squashed ELF segment {i} out of bounds")

    return blob, {
        "name": "adsp.mbn",
        "elf_class": 64 if is_64 else 32,
        "program_headers": phnum,
        "loaded_segments": loaded_segs,
        "size": len(blob),
        "sha256": sha256_bytes(blob),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--source", type=Path, default=DEFAULT_SRC, help="Read-only pipa_firmware directory")
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Destination .cache/firmware directory")
    ap.add_argument("--check", action="store_true", help="Validate source blobs without writing output files")
    ap.add_argument("--json", action="store_true", help="Print JSON manifest to stdout")
    args = ap.parse_args()

    src = args.source.resolve()
    out = args.out.resolve()
    if not src.is_dir():
        raise SystemExit(f"Source firmware directory not found: {src}")

    bt_specs = [
        ("htbtfw10.tlv", 1),
        ("htbtfw20.tlv", 1),
        ("htnv10.bin", 2),
        ("htnv20.bin", 2),
    ]
    manifest = {"source": str(src), "output": str(out), "bt": [], "audio": {}}

    # 1. QCA6390 Bluetooth rampatch + NVM TLV blobs.
    bt_out = out / "bt"
    if not args.check:
        bt_out.mkdir(parents=True, exist_ok=True)
    for fname, tlv_type in bt_specs:
        fpath = src / "bt" / fname
        if not fpath.is_file():
            raise SystemExit(f"Missing QCA6390 BT firmware file: {fpath}")
        data = fpath.read_bytes()
        info = validate_qca_tlv(data, tlv_type, fname)
        manifest["bt"].append(info)
        if not args.check:
            shutil.copy2(fpath, bt_out / fname)

    # 2. Quad AW88261 smart amp ACF tuning payload.
    aud_out = out / "audio"
    if not args.check:
        aud_out.mkdir(parents=True, exist_ok=True)
    acf_path = src / "misc" / "aw882xx_acf.bin"
    if not acf_path.is_file():
        raise SystemExit(f"Missing AW88261 ACF file: {acf_path}")
    acf_data = acf_path.read_bytes()
    manifest["audio"]["aw882xx_acf"] = validate_aw_acf(acf_data, "aw882xx_acf.bin")
    if not args.check:
        shutil.copy2(acf_path, aud_out / "aw882xx_acf.bin")

    # 3. Xiaomi-signed ADSP PIL firmware (squash adsp.mdt + adsp.b00..b18 -> adsp.mbn) + PD JSONs.
    adsp_mdt = src / "adsp" / "adsp.mdt"
    if not adsp_mdt.is_file():
        raise SystemExit(f"Missing ADSP MDT header: {adsp_mdt}")
    adsp_blob, adsp_info = squash_pil_mdt(adsp_mdt)
    manifest["audio"]["adsp_mbn"] = adsp_info
    if not args.check:
        (aud_out / "adsp.mbn").write_bytes(adsp_blob)

    pd_jsons = []
    for jname in ("adspr.jsn", "adspua.jsn"):
        jpath = src / "adsp" / jname
        if not jpath.is_file():
            raise SystemExit(f"Missing ADSP PD JSON: {jpath}")
        raw = jpath.read_bytes()
        parsed = json.loads(raw.decode("utf-8"))
        pd_jsons.append({
            "name": jname,
            "size": len(raw),
            "domain": parsed.get("sr_domain", {}),
            "sha256": sha256_bytes(raw),
        })
        if not args.check:
            shutil.copy2(jpath, aud_out / jname)
    manifest["audio"]["adsp_pd_jsons"] = pd_jsons

    if not args.check:
        (out / "bt-audio-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    if args.json:
        print(json.dumps(manifest, indent=2))
    else:
        mode = "CHECK" if args.check else "EXTRACTED"
        print(f"PASS ({mode}): QCA6390 BT ({len(manifest['bt'])} TLV files), "
              f"AW88261 ACF ({manifest['audio']['aw882xx_acf']['dde_count']} DDEs, "
              f"{manifest['audio']['aw882xx_acf']['reg_table_count']} reg tables CRC-8 OK), "
              f"ADSP ELF{adsp_info['elf_class']} ({adsp_info['size']} bytes, "
              f"{adsp_info['loaded_segments']}/{adsp_info['program_headers']} segs, "
              f"sha256={adsp_info['sha256'][:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
