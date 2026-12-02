#!/usr/bin/env python3
"""Pure-Python 4 KiB-page ad-hoc Mach-O and macOS bundle signer/verifier for Linux cross-builds.

Produces AMFI + TrustCache-compatible LC_CODE_SIGNATURE blobs (CS_SuperBlob + CS_CodeDirectory
version 0x20400, CS_ADHOC, SHA-256, 4096-byte pages) and macOS bundle Contents/_CodeSignature/CodeResources.
"""
import argparse
import hashlib
import math
import os
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D
MH_EXECUTE = 2

CSMAGIC_REQUIREMENT = 0xFADE0C00
CSMAGIC_REQUIREMENTS = 0xFADE0C01
CSMAGIC_CODEDIRECTORY = 0xFADE0C02
CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_EMBEDDED_ENTITLEMENTS = 0xFADE7171
CSMAGIC_EMBEDDED_DER_ENTITLEMENTS = 0xFADE7172
CSMAGIC_BLOBWRAPPER = 0xFADE0B01

CSSLOT_CODEDIRECTORY = 0
CSSLOT_INFOSLOT = 1
CSSLOT_REQUIREMENTS = 2
CSSLOT_RESOURCEDIR = 3
CSSLOT_ENTITLEMENTS = 5
CSSLOT_DER_ENTITLEMENTS = 7
CSSLOT_SIGNATURESLOT = 0x10000

CS_ADHOC = 0x00000002
CS_HASHTYPE_SHA256 = 2
CS_EXECSEG_MAIN_BINARY = 0x1
CD_VERSION = 0x20400
PAGE_SHIFT_4K = 12
PAGE_SIZE_4K = 1 << PAGE_SHIFT_4K


def find_codesign_allocate() -> str:
    env_tc = os.environ.get("UNIXNU_TOOLCHAIN", "")
    candidates = [
        os.path.join(env_tc, "CommandLineTools/usr/bin/codesign_allocate") if env_tc else "",
        "/run/media/eslam/linux/mac/unixnu-linux-toolchain/CommandLineTools/usr/bin/codesign_allocate",
        "/run/media/eslam/Data/unixnu-macos27-rootfs/tools/cross-bin/codesign_allocate",
        shutil.which("codesign_allocate") or "",
    ]
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise SystemExit("codesign_allocate not found")


def parse_macho64(data: bytes):
    if len(data) < 32:
        raise ValueError("Mach-O file too small")
    magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, _ = struct.unpack_from("<IIIIIIII", data, 0)
    if magic != MH_MAGIC_64:
        raise ValueError(f"not a 64-bit thin Mach-O (magic={magic:#x})")
    pos = 32
    text_seg = None
    linkedit_seg = None
    cs_cmd = None
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, pos)
        if cmd == LC_SEGMENT_64:
            segname = data[pos + 8 : pos + 24].rstrip(b"\x00").decode("ascii", "replace")
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from("<QQQQ", data, pos + 24)
            if segname == "__TEXT":
                text_seg = (vmaddr, vmsize, fileoff, filesize)
            elif segname == "__LINKEDIT":
                linkedit_seg = (vmaddr, vmsize, fileoff, filesize)
        elif cmd == LC_CODE_SIGNATURE:
            dataoff, datasize = struct.unpack_from("<II", data, pos + 8)
            cs_cmd = (dataoff, datasize)
        pos += cmdsize
    if text_seg is None:
        raise ValueError("missing __TEXT segment")
    return {
        "cputype": cputype,
        "cpusubtype": cpusubtype,
        "filetype": filetype,
        "ncmds": ncmds,
        "text": text_seg,
        "linkedit": linkedit_seg,
        "cs": cs_cmd,
    }


def arch_name(cputype: int, cpusubtype: int) -> str:
    if cputype == 0x0100000C:  # CPU_TYPE_ARM64
        sub = cpusubtype & 0x00FFFFFF
        return "arm64e" if sub == 2 else "arm64"
    if cputype == 0x01000007:  # CPU_TYPE_X86_64
        return "x86_64"
    raise ValueError(f"unsupported cputype {cputype:#x} subtype {cpusubtype:#x}")


def encode_der_length(n: int) -> bytes:
    if n < 0x80:
        return bytes([n])
    enc = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(enc)]) + enc


def encode_der_tlv(tag: int, payload: bytes) -> bytes:
    return bytes([tag]) + encode_der_length(len(payload)) + payload


def plist_value_to_der(val) -> bytes:
    if isinstance(val, bool):
        return encode_der_tlv(0x01, b"\x01" if val else b"\x00")
    if isinstance(val, int):
        if val == 0:
            raw = b"\x00"
        else:
            blen = (val.bit_length() + 8) // 8
            raw = val.to_bytes(blen, "big", signed=True)
        return encode_der_tlv(0x02, raw)
    if isinstance(val, str):
        return encode_der_tlv(0x0C, val.encode("utf-8"))
    if isinstance(val, bytes):
        return encode_der_tlv(0x04, val)
    if isinstance(val, list):
        return encode_der_tlv(0x30, b"".join(plist_value_to_der(x) for x in val))
    if isinstance(val, dict):
        items = []
        for k in sorted(val.keys()):
            pair = encode_der_tlv(0x0C, str(k).encode("utf-8")) + plist_value_to_der(val[k])
            items.append(encode_der_tlv(0x30, pair))
        return encode_der_tlv(0x31, b"".join(items))
    raise TypeError(f"unsupported entitlement value type: {type(val)}")


def encode_der_entitlements(ent_dict: dict) -> bytes:
    # Apple DER entitlements: APPLICATION [16] CONSTRUCTED { INTEGER 1, SET OF { SEQUENCE { UTF8String key, value } } }
    body = encode_der_tlv(0x02, b"\x01") + plist_value_to_der(ent_dict)
    return encode_der_tlv(0x70, body)


NESTED_CODE_RE = re.compile(
    r"^(Frameworks|SharedFrameworks|PlugIns|Plug-ins|XPCServices|Helpers|MacOS|Library/(Automator|Spotlight|LoginItems))/"
)


def extract_macho_cdhash(macho_path: Path) -> bytes:
    data = macho_path.read_bytes()
    info = parse_macho64(data)
    if not info["cs"]:
        raise ValueError(f"Nested code binary {macho_path} is unsigned (missing LC_CODE_SIGNATURE)")
    cs_off, cs_size = info["cs"]
    sb = data[cs_off : cs_off + cs_size]
    sb_magic, sb_len, sb_count = struct.unpack_from(">III", sb, 0)
    if sb_magic != CSMAGIC_EMBEDDED_SIGNATURE or sb_len > cs_size:
        raise ValueError(f"Nested code binary {macho_path} has invalid CS_SuperBlob")
    for i in range(sb_count):
        stype, soff = struct.unpack_from(">II", sb, 12 + i * 8)
        if stype == CSSLOT_CODEDIRECTORY:
            bmagic, blen = struct.unpack_from(">II", sb, soff)
            if bmagic != CSMAGIC_CODEDIRECTORY:
                raise ValueError(f"Nested code binary {macho_path} has bad CodeDirectory magic {bmagic:#x}")
            cd = sb[soff : soff + blen]
            return hashlib.sha256(cd).digest()[:20]
    raise ValueError(f"Nested code binary {macho_path} missing CSSLOT_CODEDIRECTORY")


def build_code_resources(bundle_dir: Path, main_rel_from_contents: str) -> bytes:
    """Build standard macOS Contents/_CodeSignature/CodeResources plist sealing nested code in files2 and data in Resources/."""
    contents = bundle_dir / "Contents"
    files_v1 = {}
    files_v2 = {}

    for p in sorted(contents.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(contents).as_posix()
        if (
            rel in ("Info.plist", "PkgInfo", main_rel_from_contents)
            or rel.startswith("_CodeSignature/")
            or p.name == ".DS_Store"
        ):
            continue
        is_nested = bool(NESTED_CODE_RE.match(rel)) or (
            "/" not in rel and rel not in ("version.plist", "embedded.provisionprofile")
        )
        if is_nested:
            cdhash_bytes = extract_macho_cdhash(p)
            files_v2[rel] = {
                "cdhash": cdhash_bytes,
                "requirement": f'cdhash H"{cdhash_bytes.hex()}"',
            }
            continue
        raw = p.read_bytes()
        sha1 = hashlib.sha1(raw).digest()
        sha256 = hashlib.sha256(raw).digest()
        if rel.startswith("Resources/") or rel == "version.plist":
            files_v1[rel] = sha1
        files_v2[rel] = {"hash2": sha256}

    plist_obj = {
        "files": files_v1,
        "files2": files_v2,
        "rules": {
            "^Resources/": True,
            "^Resources/.*\\.lproj/": {"optional": True, "weight": 1000.0},
            "^Resources/.*\\.lproj/locversion.plist$": {"omit": True, "weight": 1100.0},
            "^Resources/Base\\.lproj/": {"weight": 1010.0},
            "^version.plist$": True,
        },
        "rules2": {
            ".*\\.dSYM($|/)": {"weight": 11.0},
            "^(.*/)?\\.DS_Store$": {"omit": True, "weight": 2000.0},
            "^(Frameworks|SharedFrameworks|PlugIns|Plug-ins|XPCServices|Helpers|MacOS|Library/(Automator|Spotlight|LoginItems))/": {
                "nested": True,
                "weight": 10.0,
            },
            "^.*": True,
            "^Info\\.plist$": {"omit": True, "weight": 20.0},
            "^PkgInfo$": {"omit": True, "weight": 20.0},
            "^Resources/": {"weight": 20.0},
            "^Resources/.*\\.lproj/": {"optional": True, "weight": 1000.0},
            "^Resources/.*\\.lproj/locversion.plist$": {"omit": True, "weight": 1100.0},
            "^Resources/Base\\.lproj/": {"weight": 1010.0},
            "^[^/]+$": {"nested": True, "weight": 10.0},
            "^embedded\\.provisionprofile$": {"weight": 20.0},
            "^version\\.plist$": {"weight": 20.0},
        },
    }
    return plistlib.dumps(plist_obj, fmt=plistlib.FMT_XML, sort_keys=True)


def build_superblob(
    macho_bytes: bytes,
    code_limit: int,
    identifier: str,
    info_plist_bytes: bytes | None = None,
    code_resources_bytes: bytes | None = None,
    entitlements_bytes: bytes | None = None,
) -> tuple[bytes, str]:
    info = parse_macho64(macho_bytes)
    _, _, text_off, text_size = info["text"]
    exec_seg_flags = CS_EXECSEG_MAIN_BINARY if info["filetype"] == MH_EXECUTE else 0

    req_blob = struct.pack(">III", CSMAGIC_REQUIREMENTS, 12, 0)
    cms_blob = struct.pack(">II", CSMAGIC_BLOBWRAPPER, 8)

    ent_xml_blob = None
    ent_der_blob = None
    if entitlements_bytes is not None:
        ent_dict = plistlib.loads(entitlements_bytes)
        # Canonical XML plist
        xml_canon = plistlib.dumps(ent_dict, fmt=plistlib.FMT_XML, sort_keys=True)
        ent_xml_blob = struct.pack(">II", CSMAGIC_EMBEDDED_ENTITLEMENTS, 8 + len(xml_canon)) + xml_canon
        der_payload = encode_der_entitlements(ent_dict)
        ent_der_blob = struct.pack(">II", CSMAGIC_EMBEDDED_DER_ENTITLEMENTS, 8 + len(der_payload)) + der_payload

    special_map: dict[int, bytes] = {}
    if info_plist_bytes is not None:
        special_map[CSSLOT_INFOSLOT] = hashlib.sha256(info_plist_bytes).digest()
    special_map[CSSLOT_REQUIREMENTS] = hashlib.sha256(req_blob).digest()
    if code_resources_bytes is not None:
        special_map[CSSLOT_RESOURCEDIR] = hashlib.sha256(code_resources_bytes).digest()
    if ent_xml_blob is not None:
        special_map[CSSLOT_ENTITLEMENTS] = hashlib.sha256(ent_xml_blob).digest()
    if ent_der_blob is not None:
        special_map[CSSLOT_DER_ENTITLEMENTS] = hashlib.sha256(ent_der_blob).digest()

    n_special = max(special_map.keys()) if special_map else 0
    n_code = math.ceil(code_limit / PAGE_SIZE_4K)

    ident_bytes = identifier.encode("utf-8") + b"\x00"
    header_size = 88  # CS_CodeDirectory v0x20400
    ident_offset = header_size
    special_start = ident_offset + len(ident_bytes)
    hash_offset = special_start + n_special * 32

    special_hashes = bytearray()
    for slot in range(n_special, 0, -1):
        special_hashes += special_map.get(slot, b"\x00" * 32)

    code_hashes = bytearray()
    for i in range(n_code):
        start = i * PAGE_SIZE_4K
        end = min(start + PAGE_SIZE_4K, code_limit)
        code_hashes += hashlib.sha256(macho_bytes[start:end]).digest()

    cd_len = hash_offset + len(code_hashes)
    cd_header = struct.pack(
        ">IIIIIIIIIBBBBI",
        CSMAGIC_CODEDIRECTORY,
        cd_len,
        CD_VERSION,
        CS_ADHOC,
        hash_offset,
        ident_offset,
        n_special,
        n_code,
        code_limit if code_limit < 0x100000000 else 0,
        32,
        CS_HASHTYPE_SHA256,
        0,
        PAGE_SHIFT_4K,
        0,
    ) + struct.pack(
        ">IIIQQQQ",
        0,  # scatterOffset
        0,  # teamOffset
        0,  # spare3
        code_limit if code_limit >= 0x100000000 else 0,  # codeLimit64
        text_off,
        text_size,
        exec_seg_flags,
    )
    assert len(cd_header) == header_size
    cd_blob = cd_header + ident_bytes + bytes(special_hashes) + bytes(code_hashes)
    assert len(cd_blob) == cd_len

    cdhash = hashlib.sha256(cd_blob).hexdigest()[:40]

    blobs = [(CSSLOT_CODEDIRECTORY, cd_blob), (CSSLOT_REQUIREMENTS, req_blob)]
    if ent_xml_blob is not None:
        blobs.append((CSSLOT_ENTITLEMENTS, ent_xml_blob))
    if ent_der_blob is not None:
        blobs.append((CSSLOT_DER_ENTITLEMENTS, ent_der_blob))
    blobs.append((CSSLOT_SIGNATURESLOT, cms_blob))

    index_size = 12 + len(blobs) * 8
    total_len = index_size + sum(len(b) for _, b in blobs)
    sb = bytearray(struct.pack(">III", CSMAGIC_EMBEDDED_SIGNATURE, total_len, len(blobs)))
    cursor = index_size
    for stype, blob in blobs:
        sb += struct.pack(">II", stype, cursor)
        cursor += len(blob)
    for _, blob in blobs:
        sb += blob
    assert len(sb) == total_len
    return bytes(sb), cdhash


def allocate_and_embed(macho_path: Path, superblob_size_est: int, builder_fn):
    alloc = find_codesign_allocate()
    orig = macho_path.read_bytes()
    info = parse_macho64(orig)
    arch = arch_name(info["cputype"], info["cpusubtype"])
    # Round reserved size up to a 16-byte boundary with generous headroom, then re-size exact if needed
    alloc_size = ((superblob_size_est + 15) // 16) * 16
    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td) / macho_path.name
        subprocess.run(
            [alloc, "-i", str(macho_path), "-a", arch, str(alloc_size), "-o", str(tmp)],
            check=True,
        )
        allocated = bytearray(tmp.read_bytes())
        ainfo = parse_macho64(bytes(allocated))
        assert ainfo["cs"] is not None, "codesign_allocate did not create LC_CODE_SIGNATURE"
        cs_off, cs_size = ainfo["cs"]
        assert cs_size == alloc_size, f"unexpected cs_size {cs_size} != {alloc_size}"
        assert cs_off + cs_size == len(allocated), f"signature not at EOF ({cs_off}+{cs_size} != {len(allocated)})"

        sb, cdhash = builder_fn(bytes(allocated), cs_off)
        if len(sb) > cs_size:
            raise RuntimeError(f"SuperBlob grew past allocated space ({len(sb)} > {cs_size})")
        allocated[cs_off : cs_off + len(sb)] = sb
        allocated[cs_off + len(sb) : cs_off + cs_size] = b"\x00" * (cs_size - len(sb))
        mode = macho_path.stat().st_mode
        macho_path.write_bytes(bytes(allocated))
        os.chmod(macho_path, mode)
    return cdhash


def sign_macho(
    macho_path: Path,
    identifier: str,
    info_plist_bytes: bytes | None = None,
    code_resources_bytes: bytes | None = None,
    entitlements_bytes: bytes | None = None,
) -> str:
    raw = macho_path.read_bytes()
    info = parse_macho64(raw)
    # Estimate codeLimit (might shift by up to 1 page if LC_CODE_SIGNATURE is newly added)
    est_limit = (info["cs"][0] if info["cs"] else len(raw)) + 4096
    est_sb, _ = build_superblob(
        raw + b"\x00" * max(0, est_limit - len(raw)),
        est_limit,
        identifier,
        info_plist_bytes,
        code_resources_bytes,
        entitlements_bytes,
    )
    # Allocate exact size rounded up to 16 bytes (plus 64 bytes margin for 1 extra code page if needed)
    est_size = ((len(est_sb) + 64 + 15) // 16) * 16
    return allocate_and_embed(
        macho_path,
        est_size,
        lambda buf, off: build_superblob(
            buf, off, identifier, info_plist_bytes, code_resources_bytes, entitlements_bytes
        ),
    )


def sign_bundle(bundle_dir: Path, identifier: str | None, entitlements_bytes: bytes | None = None) -> str:
    contents = bundle_dir / "Contents"
    info_plist_path = contents / "Info.plist"
    if not info_plist_path.is_file():
        raise SystemExit(f"Missing {info_plist_path}")
    info_plist_bytes = info_plist_path.read_bytes()
    plist_obj = plistlib.loads(info_plist_bytes)
    exe_name = plist_obj["CFBundleExecutable"]
    ident = identifier or plist_obj["CFBundleIdentifier"]
    exe_path = contents / "MacOS" / exe_name
    if not exe_path.is_file():
        raise SystemExit(f"Missing bundle executable {exe_path}")

    code_resources_bytes = build_code_resources(bundle_dir, f"MacOS/{exe_name}")
    cs_dir = contents / "_CodeSignature"
    cs_dir.mkdir(parents=True, exist_ok=True)
    (cs_dir / "CodeResources").write_bytes(code_resources_bytes)

    return sign_macho(
        exe_path,
        ident,
        info_plist_bytes=info_plist_bytes,
        code_resources_bytes=code_resources_bytes,
        entitlements_bytes=entitlements_bytes,
    )


def verify_target(target: Path) -> tuple[str, int, str]:
    info_plist_bytes = None
    code_resources_bytes = None
    if target.is_dir():
        contents = target / "Contents"
        info_plist_bytes = (contents / "Info.plist").read_bytes()
        plist_obj = plistlib.loads(info_plist_bytes)
        macho_path = contents / "MacOS" / plist_obj["CFBundleExecutable"]
        cr_path = contents / "_CodeSignature/CodeResources"
        if not cr_path.is_file():
            raise SystemExit(f"VERIFY FAIL: missing {cr_path}")
        code_resources_bytes = cr_path.read_bytes()
    else:
        macho_path = target

    data = macho_path.read_bytes()
    info = parse_macho64(data)
    if not info["cs"]:
        raise SystemExit(f"VERIFY FAIL: {macho_path} has no LC_CODE_SIGNATURE")
    cs_off, cs_size = info["cs"]
    if cs_off + cs_size != len(data):
        raise SystemExit(f"VERIFY FAIL: LC_CODE_SIGNATURE not at EOF ({cs_off}+{cs_size} != {len(data)})")
    sb = data[cs_off : cs_off + cs_size]
    sb_magic, sb_len, sb_count = struct.unpack_from(">III", sb, 0)
    if sb_magic != CSMAGIC_EMBEDDED_SIGNATURE or sb_len > cs_size:
        raise SystemExit(f"VERIFY FAIL: bad SuperBlob header ({sb_magic:#x}, len={sb_len})")

    blobs = {}
    for i in range(sb_count):
        stype, soff = struct.unpack_from(">II", sb, 12 + i * 8)
        bmagic, blen = struct.unpack_from(">II", sb, soff)
        blobs[stype] = sb[soff : soff + blen]

    cd = blobs.get(CSSLOT_CODEDIRECTORY)
    if not cd:
        raise SystemExit("VERIFY FAIL: missing CodeDirectory")
    (magic, length, version, flags, hoff, ioff, nspec, ncode, cl, hsize, htype, plat, pshift, sp2) = struct.unpack_from(
        ">IIIIIIIIIBBBBI", cd, 0
    )
    if magic != CSMAGIC_CODEDIRECTORY or length != len(cd):
        raise SystemExit("VERIFY FAIL: bad CodeDirectory magic/length")
    if htype != CS_HASHTYPE_SHA256 or hsize != 32:
        raise SystemExit(f"VERIFY FAIL: unexpected hash type/size ({htype}/{hsize})")
    page_size = 1 << pshift
    if cl != cs_off:
        raise SystemExit(f"VERIFY FAIL: codeLimit {cl} != LC_CODE_SIGNATURE offset {cs_off}")
    expected_pages = math.ceil(cs_off / page_size)
    if ncode != expected_pages:
        raise SystemExit(f"VERIFY FAIL: nCodeSlots {ncode} != {expected_pages}")
    for i in range(ncode):
        start = i * page_size
        end = min(start + page_size, cs_off)
        got = cd[hoff + i * 32 : hoff + (i + 1) * 32]
        want = hashlib.sha256(data[start:end]).digest()
        if got != want:
            raise SystemExit(f"VERIFY FAIL: code page {i} hash mismatch")
    # Check special slots
    def special_slot(slot_num: int) -> bytes | None:
        if slot_num > nspec:
            return None
        off = hoff - slot_num * 32
        return cd[off : off + 32]

    if info_plist_bytes is not None:
        got = special_slot(CSSLOT_INFOSLOT)
        want = hashlib.sha256(info_plist_bytes).digest()
        if got != want:
            raise SystemExit("VERIFY FAIL: Info.plist slot hash mismatch")
    if code_resources_bytes is not None:
        got = special_slot(CSSLOT_RESOURCEDIR)
        want = hashlib.sha256(code_resources_bytes).digest()
        if got != want:
            raise SystemExit("VERIFY FAIL: CodeResources slot hash mismatch")
        # Also verify every file listed in CodeResources
        cr = plistlib.loads(code_resources_bytes)
        contents = target / "Contents"
        files_v1 = cr.get("files", {})
        for rel, entry in cr.get("files2", {}).items():
            fp = contents / rel
            if not fp.is_file():
                raise SystemExit(f"VERIFY FAIL: sealed file missing: {rel}")
            if "cdhash" in entry:
                if rel in files_v1:
                    raise SystemExit(f"VERIFY FAIL: nested code {rel} must not appear in v1 files")
                got_cdhash = extract_macho_cdhash(fp)
                if got_cdhash != entry["cdhash"]:
                    raise SystemExit(f"VERIFY FAIL: nested code CDHash mismatch: {rel}")
                want_req = f'cdhash H"{got_cdhash.hex()}"'
                if entry.get("requirement") != want_req:
                    raise SystemExit(f"VERIFY FAIL: nested code requirement mismatch: {rel}")
            else:
                raw = fp.read_bytes()
                if hashlib.sha256(raw).digest() != entry["hash2"]:
                    raise SystemExit(f"VERIFY FAIL: sealed file SHA-256 mismatch: {rel}")
                if "hash" in entry and hashlib.sha1(raw).digest() != entry["hash"]:
                    raise SystemExit(f"VERIFY FAIL: sealed file SHA-1 mismatch: {rel}")
    if CSSLOT_REQUIREMENTS in blobs and nspec >= CSSLOT_REQUIREMENTS:
        if special_slot(CSSLOT_REQUIREMENTS) != hashlib.sha256(blobs[CSSLOT_REQUIREMENTS]).digest():
            raise SystemExit("VERIFY FAIL: Requirements slot hash mismatch")
    elif CSSLOT_REQUIREMENTS in blobs:
        raise SystemExit("VERIFY FAIL: Requirements blob present in SuperBlob without specialSlot[-2] digest")
    if CSSLOT_ENTITLEMENTS in blobs and nspec >= CSSLOT_ENTITLEMENTS:
        if special_slot(CSSLOT_ENTITLEMENTS) != hashlib.sha256(blobs[CSSLOT_ENTITLEMENTS]).digest():
            raise SystemExit("VERIFY FAIL: Entitlements slot hash mismatch")
    if CSSLOT_DER_ENTITLEMENTS in blobs and nspec >= CSSLOT_DER_ENTITLEMENTS:
        if special_slot(CSSLOT_DER_ENTITLEMENTS) != hashlib.sha256(blobs[CSSLOT_DER_ENTITLEMENTS]).digest():
            raise SystemExit("VERIFY FAIL: DER Entitlements slot hash mismatch")

    ident = cd[ioff : cd.index(b"\x00", ioff)].decode("utf-8")
    cdhash = hashlib.sha256(cd).hexdigest()[:40]
    return cdhash, page_size, ident


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("target", type=Path, help="Mach-O binary or macOS .bundle/.app directory")
    p.add_argument("--identifier", help="Code signing identifier (defaults to CFBundleIdentifier for bundles)")
    p.add_argument("--entitlements", type=Path, help="Optional XML entitlements plist")
    p.add_argument("--verify", action="store_true", help="Verify existing signature instead of signing")
    args = p.parse_args()

    if args.verify:
        cdhash, page_size, ident = verify_target(args.target)
        print(f"Identifier={ident}")
        print(f"Page size={page_size}")
        print(f"CDHash={cdhash}")
        return

    ent_bytes = args.entitlements.read_bytes() if args.entitlements else None
    if args.target.is_dir():
        cdhash = sign_bundle(args.target, args.identifier, ent_bytes)
    else:
        ident = args.identifier or args.target.name
        cdhash = sign_macho(args.target, ident, entitlements_bytes=ent_bytes)
    v_cdhash, page_size, ident = verify_target(args.target)
    assert v_cdhash == cdhash and page_size == PAGE_SIZE_4K
    print(f"Identifier={ident}")
    print(f"Page size={page_size}")
    print(f"CDHash={cdhash}")


if __name__ == "__main__":
    main()
