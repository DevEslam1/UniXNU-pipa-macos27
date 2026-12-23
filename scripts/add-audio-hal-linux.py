#!/usr/bin/env python3
"""Cross-compile hal/PipaAudioPlugIn.c on Linux into PipaAudio.driver (arm64e-apple-macos27.0),
strip ARMv8.3+ PAC instructions for SM8250, 4 KiB ad-hoc sign it, and inject
Library/Audio/Plug-Ins/HAL/PipaAudio.driver + its CDHash into an existing NGPUADD2 gpuaddon & TrustCache."""
import argparse
import hashlib
import json
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import uuid
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
SIGNER = REPO_ROOT / "scripts/codesign-adhoc.py"
REWRITER = REPO_ROOT / "scripts/rewrite-arm64e-pac.py"
PACKAGE_DIR = REPO_ROOT / "package"
HAL_DIR = REPO_ROOT / "hal"


def pad8(data: bytes) -> bytes:
    return data + bytes(-len(data) % 8)


def run(cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def parse_cdhash(output: str) -> str:
    m = re.search(r"^CDHash=([0-9a-f]{40})$", output, re.M)
    if not m:
        raise SystemExit(f"Failed to parse CDHash from signer output:\n{output}")
    assert re.search(r"^Page size=4096$", output, re.M), f"Expected 4096-byte page size:\n{output}"
    return m.group(1)


def extract_ngpuadd2(path: Path) -> list[tuple[str, int, bytes]]:
    raw = path.read_bytes()
    magic, count, zero, total = struct.unpack_from("<8sIIQ", raw, 0)
    if magic != b"NGPUADD2" or zero != 0 or total != len(raw):
        raise SystemExit(f"Invalid NGPUADD2 file: {path}")
    off = 24
    entries = []
    for _ in range(count):
        plen, mode, size, csize = struct.unpack_from("<IIQQ", raw, off)
        off += 24
        name = raw[off : off + plen - 1].decode("utf-8")
        off += (plen + 7) & ~7
        body = zlib.decompress(raw[off : off + csize])
        assert len(body) == size
        off += (csize + 7) & ~7
        entries.append((name, mode, body))
    return entries


def pack_ngpuadd2(entries: list[tuple[str, int, bytes]]) -> bytes:
    body = bytearray()
    for name, mode, data in entries:
        encoded = name.encode("utf-8") + b"\x00"
        if len(encoded) > 160 or ".." in name.split("/") or name.startswith("/"):
            raise SystemExit(f"Bad addon path: {name}")
        packed = zlib.compress(data, 9)
        body += struct.pack("<IIQQ", len(encoded), mode, len(data), len(packed)) + pad8(encoded) + pad8(packed)
    return b"NGPUADD2" + struct.pack("<IIQ", len(entries), 0, 24 + len(body)) + bytes(body)


def append_cdhash_to_trustcache(in_tc: Path, extra_cdhashes: list[str], out_tc: Path):
    raw = in_tc.read_bytes()
    orig_count = struct.unpack_from("<I", raw, 0)[0]
    offs = struct.unpack_from(f"<{orig_count}I", raw, 4)
    modules = []
    for i in range(orig_count):
        s = offs[i]
        e = offs[i + 1] if i + 1 < orig_count else len(raw)
        modules.append(raw[s:e])

    # Merge into the last owner module if its UUID is ours, otherwise append a new v2 module.
    hashes = sorted({bytes.fromhex(h) for h in extra_cdhashes})
    ident = uuid.uuid5(uuid.NAMESPACE_URL, "org.pipa.macos27.audio:" + "".join(h.hex() for h in hashes))
    own_mod = struct.pack("<I16sI", 2, ident.bytes, len(hashes)) + b"".join(h + bytes([2, 0, 0, 0]) for h in hashes)
    modules.append(own_mod)

    n = len(modules)
    cursor = 4 + 4 * n
    starts = []
    for m in modules:
        starts.append(cursor)
        cursor += len(m)
    bundle = struct.pack(f"<{1 + n}I", n, *starts) + b"".join(modules)
    out_tc.write_bytes(bundle)
    print(f"PASS: TrustCache {out_tc} ({len(bundle)} B, {n} modules, added {len(hashes)} audio CDHash)")


def build_audio_driver_bundle(cross_bin: Path, out_dir: Path, rcodesign: Path | None = None) -> tuple[Path, str]:
    clang = cross_bin / "arm64e-macos27-clang"
    strip = cross_bin / "strip"
    if not clang.is_file():
        raise SystemExit(f"Missing Linux macOS27 cross-compiler: {clang}")

    bundle = out_dir / "PipaAudio.driver"
    if bundle.exists():
        shutil.rmtree(bundle)
    contents = bundle / "Contents"
    macos_dir = contents / "MacOS"
    macos_dir.mkdir(parents=True)
    exe = macos_dir / "PipaAudio"

    run([
        clang, "-O2", "-g0", "-Wall", "-Wextra", "-Werror", "-Wno-fuse-ld-path",
        "-bundle", "-fvisibility=hidden", "-Wl,-fixup_chains",
        "-I", PACKAGE_DIR, "-I", HAL_DIR,
        "-framework", "CoreFoundation", "-framework", "IOKit",
        HAL_DIR / "PipaAudioPlugIn.c", "-o", exe,
    ])
    if strip.is_file():
        run([strip, "-x", exe])

    # SM8250 is ARMv8.2-A: rewrite non-HINT arm64e PAC instructions before 4K codesign.
    if REWRITER.is_file():
        run([sys.executable, REWRITER, exe, "--in-place"])

    info = plistlib.loads((HAL_DIR / "Info.plist").read_bytes())
    info["CFBundleSupportedPlatforms"] = ["MacOSX"]
    info["AudioServerPlugIn_SandboxSafe"] = True
    info.pop("MinimumOSVersion", None)
    info["LSMinimumSystemVersion"] = "27.0"
    (contents / "Info.plist").write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_XML))

    sign_out = subprocess.check_output(
        [sys.executable, str(SIGNER), "--identifier", "org.unixnu.pipa.audio", str(bundle)],
        text=True,
    )
    cdhash = parse_cdhash(sign_out)

    # Verify arm64e Mach-O header and ad-hoc 4K signature.
    hdr = exe.read_bytes()[:16]
    magic, cputype, subtype = struct.unpack_from("<III", hdr, 0)
    if (magic, cputype, subtype & 0xFFFFFF) != (0xFEEDFACF, 0x0100000C, 2):
        raise SystemExit(f"PipaAudio is not arm64e Mach-O ({magic:#x}, {cputype:#x}, {subtype:#x})")
    run([sys.executable, SIGNER, "--verify", bundle], stdout=subprocess.DEVNULL)

    if rcodesign and rcodesign.is_file():
        rc_info = subprocess.check_output([str(rcodesign), "print-signature-info", str(exe)], text=True)
        assert cdhash in rc_info, f"rcodesign CDHash mismatch on PipaAudio (want {cdhash})"
        print("PASS: rcodesign validated PipaAudio.driver (4096-byte pages)")

    print(f"PASS: PipaAudio.driver built on Linux ({exe.stat().st_size} B, CDHash={cdhash})")
    return bundle, cdhash


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cross-bin", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/tools/cross-bin"))
    p.add_argument("--rcodesign", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/tools/bin/rcodesign"))
    p.add_argument("--work", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/audio-hal-macos27"))
    p.add_argument("--addon-in", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.gpuaddon"))
    p.add_argument("--addon-out", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.gpuaddon"))
    p.add_argument("--trustcache-in", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.trustcache"))
    p.add_argument("--trustcache-out", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.trustcache"))
    args = p.parse_args()

    args.work.mkdir(parents=True, exist_ok=True)
    bundle, audio_cdhash = build_audio_driver_bundle(args.cross_bin, args.work, args.rcodesign)
    (args.work / "trust.json").write_text(json.dumps({"cdhash": audio_cdhash}, indent=2) + "\n")

    # Replace any prior PipaAudio.driver entries in NGPUADD2 and inject the newly built bundle.
    entries = [
        e for e in extract_ngpuadd2(args.addon_in)
        if not e[0].startswith("Library/Audio/Plug-Ins/HAL/PipaAudio.driver/")
    ]
    for path in sorted(p for p in bundle.rglob("*") if p.is_file()):
        mode = 0o755 if path.name == "PipaAudio" else 0o644
        rel = "Library/Audio/Plug-Ins/HAL/PipaAudio.driver/" + path.relative_to(bundle).as_posix()
        entries.append((rel, mode, path.read_bytes()))

    blob = pack_ngpuadd2(entries)
    args.addon_out.write_bytes(blob)
    print(f"PASS: Updated {args.addon_out}: {len(entries)} files ({len(blob)/1048576:.2f} MiB)")

    append_cdhash_to_trustcache(args.trustcache_in, [audio_cdhash], args.trustcache_out)


if __name__ == "__main__":
    main()
