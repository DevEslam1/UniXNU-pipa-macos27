#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract, squash, and validate Xiaomi Pad 6 (pipa, SM8250) Venus firmware into .cache/firmware/venus/.

Reads proprietary SM8250 Venus Iris2 (VPU 1.0 / Xtensa ELF32) PIL firmware from a local
read-only directory (default: /run/media/eslam/linux/woa/pipa_firmware/video) and stages
the validated squashed image into:
    <repo>/.cache/firmware/venus/qcom/sm8250/xiaomi/pipa/venus.mbn
matching `sm8250-xiaomi-pipa-pipamainline.dts` (`firmware-name = "qcom/sm8250/xiaomi/pipa/venus.mbn"`).

Proprietary firmware binaries are NEVER committed to git (`.cache/` is git-ignored).
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SRC = Path("/run/media/eslam/linux/woa/pipa_firmware/video")
DEFAULT_OUT = ROOT / ".cache" / "firmware" / "venus"
DTS_FW_RELPATH = Path("qcom/sm8250/xiaomi/pipa/venus.mbn")

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFDATA2LSB = 1
EM_XTENSA = 94
PT_LOAD = 1
QCOM_SEG_HASH = 2
QCOM_SEG_RELOCATABLE = 1 << 27

# sm8250.dtsi: video_mem: memory@86e00000 { reg = <0 0x86e00000 0 0x500000>; no-map; };
VENUS_MEM_PHYS = 0x86E00000
VENUS_MEM_SIZE = 0x500000  # 5 MiB
VENUS_PAS_ID = 9


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_elf32(data: bytes, label: str) -> dict:
    if len(data) < 52 or data[:4] != ELF_MAGIC:
        raise ValueError(f"{label}: not an ELF file (size={len(data)})")
    e_class, e_data = data[4], data[5]
    if e_class != ELFCLASS32 or e_data != ELFDATA2LSB:
        raise ValueError(f"{label}: expected ELF32 LE, got class={e_class} data={e_data}")

    (
        _ident,
        e_type,
        e_machine,
        e_version,
        e_entry,
        e_phoff,
        _e_shoff,
        _e_flags,
        e_ehsize,
        e_phentsize,
        e_phnum,
    ) = struct.unpack_from("<16sHHIIIIIHHH", data, 0)

    if e_machine != EM_XTENSA:
        raise ValueError(
            f"{label}: unexpected e_machine={e_machine} (expected Tensilica Xtensa {EM_XTENSA} for SM8250 Venus Iris2)"
        )
    if e_phentsize != 32 or e_phnum < 2 or e_phoff + e_phnum * e_phentsize > len(data):
        raise ValueError(
            f"{label}: invalid ELF32 program header table (phoff={e_phoff}, phentsize={e_phentsize}, phnum={e_phnum})"
        )

    phdrs = []
    hash_index = None
    min_pa = None
    max_pa = 0
    relocatable = False
    loadable_count = 0

    for i in range(e_phnum):
        p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = struct.unpack_from(
            "<8I", data, e_phoff + i * e_phentsize
        )
        seg_type = (p_flags >> 24) & 7
        if i > 0 and seg_type == QCOM_SEG_HASH and hash_index is None:
            hash_index = i
        if p_type == PT_LOAD and seg_type != QCOM_SEG_HASH and p_memsz > 0:
            loadable_count += 1
            if p_flags & QCOM_SEG_RELOCATABLE:
                relocatable = True
            if min_pa is None or p_paddr < min_pa:
                min_pa = p_paddr
            end_pa = (p_paddr + p_memsz + 0xFFF) & ~0xFFF
            if end_pa > max_pa:
                max_pa = end_pa
        phdrs.append(
            {
                "index": i,
                "type": p_type,
                "offset": p_offset,
                "vaddr": p_vaddr,
                "paddr": p_paddr,
                "filesz": p_filesz,
                "memsz": p_memsz,
                "flags": p_flags,
                "align": p_align,
                "qcom_seg_type": seg_type,
            }
        )

    if hash_index is None:
        raise ValueError(f"{label}: missing Qualcomm PIL hash segment (seg_type={QCOM_SEG_HASH})")
    if loadable_count == 0 or min_pa is None or max_pa <= min_pa:
        raise ValueError(f"{label}: no loadable PT_LOAD segments found")

    load_span = max_pa - min_pa
    if load_span > VENUS_MEM_SIZE:
        raise ValueError(
            f"{label}: loadable span {load_span:#x} exceeds SM8250 video_mem {VENUS_MEM_SIZE:#x}"
        )

    return {
        "e_type": e_type,
        "e_machine": e_machine,
        "e_version": e_version,
        "e_entry": e_entry,
        "e_ehsize": e_ehsize,
        "e_phoff": e_phoff,
        "e_phentsize": e_phentsize,
        "e_phnum": e_phnum,
        "hash_index": hash_index,
        "relocatable": relocatable,
        "loadable_segments": loadable_count,
        "load_min_paddr": min_pa,
        "load_max_paddr": max_pa,
        "load_span_bytes": load_span,
        "phdrs": phdrs,
    }


def squash_venus_mdt(mdt_path: Path) -> tuple[bytes, dict]:
    mdt_data = mdt_path.read_bytes()
    meta = parse_elf32(mdt_data, mdt_path.name)
    prefix = str(mdt_path)[:-4]
    phdrs = meta["phdrs"]

    max_end = max(
        [meta["e_ehsize"], meta["e_phoff"] + meta["e_phnum"] * meta["e_phentsize"]]
        + [p["offset"] + p["filesz"] for p in phdrs if p["filesz"] > 0]
    )
    out = bytearray(max_end)
    out[: meta["e_ehsize"]] = mdt_data[: meta["e_ehsize"]]
    pht_start = meta["e_phoff"]
    pht_end = pht_start + meta["e_phnum"] * meta["e_phentsize"]
    out[pht_start:pht_end] = mdt_data[pht_start:pht_end]

    hash_cursor = phdrs[0]["filesz"]
    segments_written = 0
    for p in phdrs:
        filesz = p["filesz"]
        if filesz == 0:
            continue
        i = p["index"]
        bxx = Path(f"{prefix}.b{i:02d}")
        if bxx.is_file():
            seg = bxx.read_bytes()
        elif p["qcom_seg_type"] == QCOM_SEG_HASH and hash_cursor + filesz <= len(mdt_data):
            seg = mdt_data[hash_cursor : hash_cursor + filesz]
            hash_cursor += filesz
        else:
            raise FileNotFoundError(f"Missing Venus PIL segment: {bxx}")
        if len(seg) != filesz:
            raise ValueError(f"{bxx.name}: size {len(seg)} != p_filesz {filesz}")
        out[p["offset"] : p["offset"] + filesz] = seg
        segments_written += 1

    squashed = bytes(out)
    validate_squashed_mbn(squashed, f"{mdt_path.name} (squashed)")
    meta["segments_written"] = segments_written
    meta["size"] = len(squashed)
    meta["sha256"] = sha256_bytes(squashed)
    meta["source_mode"] = "mdt+bXX"
    return squashed, meta


def validate_squashed_mbn(data: bytes, label: str) -> dict:
    meta = parse_elf32(data, label)
    for p in meta["phdrs"]:
        if p["filesz"] > 0 and p["offset"] + p["filesz"] > len(data):
            raise ValueError(
                f"{label}: phdr[{p['index']}] exceeds file size ({p['offset']:#x}+{p['filesz']:#x} > {len(data):#x})"
            )
    meta["size"] = len(data)
    meta["sha256"] = sha256_bytes(data)
    return meta


def main() -> int:
    ap = argparse.ArgumentParser(description="Extract and validate pipa SM8250 Venus Iris2 firmware.")
    ap.add_argument("--src", type=Path, default=DEFAULT_SRC, help="Read-only firmware source directory")
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help="Git-ignored output cache directory")
    ap.add_argument("--verify", action="store_true", help="Re-read and verify staged output after extraction")
    ap.add_argument("--check", action="store_true", help="Verify already-staged output without writing")
    args = ap.parse_args()

    out_mbn = args.out / DTS_FW_RELPATH
    manifest_path = args.out / "manifest.json"

    if args.check:
        if not out_mbn.is_file() or not manifest_path.is_file():
            print(f"[venus-fw] FAIL: missing staged firmware or manifest in {args.out}", file=sys.stderr)
            return 1
        data = out_mbn.read_bytes()
        meta = validate_squashed_mbn(data, str(out_mbn))
        manifest = json.loads(manifest_path.read_text())
        if manifest.get("sha256") != meta["sha256"] or manifest.get("size") != meta["size"]:
            print("[venus-fw] FAIL: staged venus.mbn does not match manifest.json", file=sys.stderr)
            return 1
        print(
            f"[venus-fw] CHECK OK: {out_mbn} ({meta['size']} B, Xtensa e_machine={meta['e_machine']}, "
            f"span={meta['load_span_bytes']:#x}/{VENUS_MEM_SIZE:#x}, sha256={meta['sha256'][:16]}...)"
        )
        return 0

    mdt_path = args.src / "venus.mdt"
    pre_mbn_path = args.src / "qcvss8250.mbn"
    cross_checked = False

    if mdt_path.is_file():
        mbn_bytes, meta = squash_venus_mdt(mdt_path)
        if pre_mbn_path.is_file():
            pre_bytes = pre_mbn_path.read_bytes()
            pre_sha = sha256_bytes(pre_bytes)
            if pre_bytes != mbn_bytes:
                raise ValueError(
                    f"Squashed venus.mdt ({meta['sha256'][:16]}) != {pre_mbn_path.name} ({pre_sha[:16]})"
                )
            cross_checked = True
    elif pre_mbn_path.is_file():
        mbn_bytes = pre_mbn_path.read_bytes()
        meta = validate_squashed_mbn(mbn_bytes, pre_mbn_path.name)
        meta["source_mode"] = "qcvss8250.mbn"
    else:
        print(
            f"[venus-fw] FAIL: neither {mdt_path} nor {pre_mbn_path} found in {args.src}",
            file=sys.stderr,
        )
        return 1

    out_mbn.parent.mkdir(parents=True, exist_ok=True)
    out_mbn.write_bytes(mbn_bytes)

    manifest = {
        "board": "xiaomi-pipa",
        "soc": "sm8250",
        "subsystem": "venus-iris2",
        "pas_id": VENUS_PAS_ID,
        "video_mem_phys": f"{VENUS_MEM_PHYS:#x}",
        "video_mem_size": f"{VENUS_MEM_SIZE:#x}",
        "dts_firmware_name": str(DTS_FW_RELPATH),
        "source_dir": str(args.src),
        "source_mode": meta["source_mode"],
        "cross_checked_qcvss8250_mbn": cross_checked,
        "e_machine": meta["e_machine"],
        "e_entry": f"{meta['e_entry']:#x}",
        "e_phnum": meta["e_phnum"],
        "hash_segment_index": meta["hash_index"],
        "relocatable": meta["relocatable"],
        "loadable_segments": meta["loadable_segments"],
        "load_min_paddr": f"{meta['load_min_paddr']:#x}",
        "load_max_paddr": f"{meta['load_max_paddr']:#x}",
        "load_span_bytes": meta["load_span_bytes"],
        "size": meta["size"],
        "sha256": meta["sha256"],
    }
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")

    if args.verify:
        verify_bytes = out_mbn.read_bytes()
        vmeta = validate_squashed_mbn(verify_bytes, str(out_mbn))
        if vmeta["sha256"] != meta["sha256"]:
            print("[venus-fw] FAIL: post-write SHA-256 verification failed", file=sys.stderr)
            return 1

    print(
        f"[venus-fw] OK: staged {out_mbn} ({meta['size']} B, Xtensa e_machine={meta['e_machine']}, "
        f"phdrs={meta['e_phnum']}, loadable={meta['loadable_segments']}, "
        f"span={meta['load_span_bytes']:#x}/{VENUS_MEM_SIZE:#x}, "
        f"qcvss8250_match={cross_checked}, sha256={meta['sha256'][:16]}...)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
