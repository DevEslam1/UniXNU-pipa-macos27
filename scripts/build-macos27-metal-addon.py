#!/usr/bin/env python3
"""Cross-build NativeAdrenoMetal.bundle (arm64e-apple-macos27.0), 4 KiB-sign it,
and pack macos-27.3-with-metal.gpuaddon (NGPUADD2) + macos-27.3-with-metal.trustcache on Linux."""
import argparse
import hashlib
import json
import os
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
SIGNER = REPO_ROOT / "scripts/codesign-adhoc.py"

PAC_RENAMES = {
    "_pthread_create": "_nmb_pac_pthread_create",
    "__tlv_atexit": "_nmb_pac_tlv_atexit",
    "_atexit": "_nmb_pac_atexit",
    "___cxa_atexit": "_nmb_pac_cxa_atexit",
    "__dyld_register_func_for_add_image": "_nmb_pac_dyld_register_func_for_add_image",
    "__Unwind_Backtrace": "_nmb_pac_Unwind_Backtrace",
    "_dlsym": "_nmb_pac_dlsym",
}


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


def valid_trustcache_bundle(data: bytes) -> bool:
    count = struct.unpack_from("<I", data, 0)[0]
    if not 0 < count <= 128:
        return False
    for index in range(count):
        start = struct.unpack_from("<I", data, 4 + 4 * index)[0]
        end = struct.unpack_from("<I", data, 8 + 4 * index)[0] if index + 1 < count else len(data)
        if start < 4 + 4 * count or (start & 3) or end > len(data) or end - start < 24:
            return False
        if struct.unpack_from("<I", data, start)[0] != 2:
            return False
        entries = struct.unpack_from("<I", data, start + 20)[0]
        if end - start != 24 + entries * 24:
            return False
        for entry in range(entries):
            at = start + 24 + entry * 24
            if not 1 <= data[at + 20] <= 4:
                return False
            if entry and data[at - 24 : at - 4] >= data[at : at + 20]:
                return False
    return True


def build_trustcache(base_tc: Path, extra_cdhashes: list[str], out_tc: Path):
    raw = base_tc.read_bytes()
    orig_count = struct.unpack_from("<I", raw, 0)[0]
    offs = struct.unpack_from(f"<{orig_count}I", raw, 4)
    modules = []
    for i in range(orig_count):
        s = offs[i]
        e = offs[i + 1] if i + 1 < orig_count else len(raw)
        modules.append(raw[s:e])

    hashes = sorted({bytes.fromhex(h) for h in extra_cdhashes})
    ident = uuid.uuid5(uuid.NAMESPACE_URL, "org.pipa.macos27.owner:" + "".join(h.hex() for h in hashes))
    own_mod = struct.pack("<I16sI", 2, ident.bytes, len(hashes)) + b"".join(h + bytes([2, 0, 0, 0]) for h in hashes)
    modules.append(own_mod)

    n = len(modules)
    cursor = 4 + 4 * n
    starts = []
    for m in modules:
        starts.append(cursor)
        cursor += len(m)
    bundle = struct.pack(f"<{1 + n}I", n, *starts) + b"".join(modules)
    if not valid_trustcache_bundle(bundle):
        raise SystemExit("Generated TrustCache bundle failed loader validation!")
    out_tc.write_bytes(bundle)
    print(f"PASS: TrustCache {out_tc} ({len(bundle)} B, {n} modules, owner module has {len(hashes)} CDHashes)")


def generate_smoke_shaders(unixnu_core: Path, glslang: str, out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    lines = ["// Generated from drivers/AdrenoMetal/shaders; do not edit.", "#pragma once", "#include <stdint.h>"]
    with tempfile.TemporaryDirectory() as td:
        for src in sorted((unixnu_core / "drivers/AdrenoMetal/shaders").glob("smoke_*")):
            spv = Path(td) / (src.name + ".spv")
            run([glslang, "-V", "--target-env", "vulkan1.1", "-o", spv, src], stdout=subprocess.DEVNULL)
            data = spv.read_bytes()
            words = struct.unpack(f"<{len(data) // 4}I", data)
            name = "kSpv_" + src.name.replace(".", "_")
            lines.append(f"static const uint32_t {name}[] = {{")
            for i in range(0, len(words), 8):
                lines.append("    " + ", ".join(f"0x{w:08x}" for w in words[i : i + 8]) + ",")
            lines.append("};")
    (out_dir / "NativeTurnipShaders.h").write_text("\n".join(lines) + "\n")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--turnip", type=Path, required=True, help="Path to arm64e libvulkan_freedreno.dylib")
    p.add_argument("--bridge", type=Path, required=True, help="Path to arm64e libadreno_metal_bridge.a")
    p.add_argument("--pac-bridge", type=Path, help="Optional pre-renamed & cctools-repacked libadreno_metal_bridge_pac.a")
    p.add_argument("--turnip-profile", type=Path, help="Optional builtin-build-profile.json for gpu-build.json")
    p.add_argument("--vulkan-include", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/metal-build/mesa-work/include"))
    p.add_argument("--sdk", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/MacOSX27.0.sdk"))
    p.add_argument("--cross-bin", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/tools/cross-bin"))
    p.add_argument("--glslang", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/tools/bin/glslangValidator"))
    p.add_argument("--rcodesign", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/tools/bin/rcodesign"))
    p.add_argument("--unixnu-core", type=Path, default=Path(os.environ.get("UNIXNU_CORE", "/run/media/eslam/linux/mac/unixnu-deps/UniXNU")))
    p.add_argument("--out", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/plugin-macos27"))
    p.add_argument("--bootshim-addon", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-bootshim.gpuaddon"))
    p.add_argument("--bootshim-cdhash", default="a0e5acf7405dd7b11b25b386f686497adc2cd4ac")
    p.add_argument("--base-trustcache", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3.trustcache"))
    p.add_argument("--addon-out", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.gpuaddon"))
    p.add_argument("--trustcache-out", type=Path, default=Path("/run/media/eslam/Data/unixnu-macos27-rootfs/macos-27.3-with-metal.trustcache"))
    args = p.parse_args()

    for req in (args.turnip, args.bridge, args.vulkan_include, args.sdk, args.bootshim_addon, args.base_trustcache):
        if not req.exists():
            raise SystemExit(f"Missing required input: {req}")

    clang = args.cross_bin / "arm64e-macos27-clang"
    clangxx = args.cross_bin / "arm64e-macos27-clang++"
    objcopy = args.cross_bin / "llvm-objcopy"
    dwarfdump = args.cross_bin / "llvm-dwarfdump"
    strip = args.cross_bin / "strip"

    out = args.out
    if out.exists():
        shutil.rmtree(out)
    bundle = out / "NativeAdrenoMetal.bundle"
    contents = bundle / "Contents"
    code_dir = contents / "MacOS"
    resources = contents / "Resources"
    code_dir.mkdir(parents=True)
    resources.mkdir(parents=True)

    # 1. Source hash + gpu-build.json
    src_root = args.unixnu_core / "drivers/AdrenoMetal"
    source_hash = hashlib.sha256()
    for path in sorted(src_root.rglob("*")):
        if path.is_file() and ".git" not in path.parts and path.relative_to(src_root).parts[0] != "tools" and path.suffix in (".h", ".mm", ".cpp", ".rs", ".patch"):
            source_hash.update(str(path.relative_to(src_root)).encode())
            source_hash.update(path.read_bytes())
    metal_build_id = source_hash.hexdigest()

    uuid_text = subprocess.check_output([str(dwarfdump), "--uuid", str(args.turnip)], text=True)
    m_uuid = re.search(r"UUID:\s+([0-9a-fA-F-]{36})", uuid_text)
    if not m_uuid:
        raise SystemExit(f"Turnip dylib missing LC_UUID:\n{uuid_text}")
    turnip_uuid = m_uuid.group(1).replace("-", "").lower()

    component_id = subprocess.check_output(["git", "-C", str(src_root), "rev-parse", "HEAD"], text=True).strip()
    bridge_meta = args.bridge.with_suffix(".a.json")
    if bridge_meta.is_file():
        b_ident = json.loads(bridge_meta.read_text())["identity"]
        bridge_component = b_ident.get("component", component_id)
        runtime_id = b_ident["runtime"]
    else:
        bridge_component = component_id
        runtime_id = hashlib.sha256(args.bridge.read_bytes()).hexdigest()[:32]

    manifest = {
        "metal_source_sha256": metal_build_id,
        "target": "macos27",
        "component": component_id,
        "bridge_component": bridge_component,
        "runtime_draw_checks": False,
        "runtime": runtime_id,
        "turnip_uuid": turnip_uuid,
        "cache_build": f"{runtime_id}-{turnip_uuid}",
    }
    turnip_profile = args.turnip_profile or (args.turnip.parents[3] / "builtin-build-profile.json" if len(args.turnip.parents) > 3 else None)
    if turnip_profile and turnip_profile.is_file():
        manifest["turnip"] = json.loads(turnip_profile.read_text())
    (resources / "gpu-build.json").write_text(json.dumps(manifest, indent=2) + "\n")

    # 2. Smoke shaders
    smoke_dir = out / "turnip-smoke"
    generate_smoke_shaders(args.unixnu_core, str(args.glslang), smoke_dir)

    # 3. Redefine PAC callback symbols in Rust bridge archive (repack with Apple libtool -static for ld64)
    pac_bridge = out / "libadreno_metal_bridge_pac.a"
    if args.pac_bridge:
        shutil.copyfile(args.pac_bridge, pac_bridge)
    else:
        raw_pac = out / "libadreno_metal_bridge_pac_raw.a"
        run([objcopy, *[f"--redefine-sym={a}={b}" for a, b in PAC_RENAMES.items()], args.bridge, raw_pac])
        libtool = Path(os.environ.get("UNIXNU_TOOLCHAIN", "/run/media/eslam/linux/mac/unixnu-linux-toolchain")) / "CommandLineTools/usr/bin/libtool"
        with tempfile.TemporaryDirectory() as td:
            run([args.cross_bin / "ar", "x", raw_pac], cwd=td)
            members = sorted(Path(td).glob("*.o"))
            run([libtool, "-static", "-o", pac_bridge, *members])
        raw_pac.unlink(missing_ok=True)

    # 4. Compile C & ObjC++ sources
    c_common = [
        "-O2", "-g", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-but-set-global", "-fstack-protector-strong",
        f'-DNATIVE_METAL_BUILD_ID="{metal_build_id}"',
    ]
    boundary = out / "RustPacBoundary.o"
    run([clang, *c_common, "-std=c11", "-I", args.vulkan_include, "-c", src_root / "bridge/RustPacBoundary.c", "-o", boundary])
    pm4 = out / "AdrenoPM4.o"
    run([clang, *c_common, "-std=c11", "-c", args.unixnu_core / "kits/AdrenoPM4/AdrenoPM4.c", "-o", pm4])

    objs = []
    patched_src = out / "src"
    patched_src.mkdir(parents=True, exist_ok=True)
    for mm in ("NativeAdrenoMetalPlugin.mm", "NativeBridgeMetalFrontend.mm"):
        src_mm = src_root / mm
        if mm == "NativeAdrenoMetalPlugin.mm":
            text = src_mm.read_text()
            old_line = 'snprintf(text, sizeof text, "PUB no device: %.40s", nmb_last_error());'
            new_line = 'snprintf(text, sizeof text, "PUB: %.56s", nmb_last_error());'
            if old_line not in text:
                raise SystemExit(f"Expected refusal log line not found in {src_mm}")
            src_mm = patched_src / mm
            src_mm.write_text(text.replace(old_line, new_line, 1))
        elif mm == "NativeBridgeMetalFrontend.mm":
            staged_mm = patched_src / "drivers/AdrenoMetal" / mm
            staged_mm.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src_mm, staged_mm)
            frontend_patch = REPO_ROOT / "patches/metal/0017-frontend-stderr-texture-refusal.patch"
            if not frontend_patch.is_file():
                raise SystemExit(f"Missing frontend patch: {frontend_patch}")
            run(["patch", "-p1", "--no-backup-if-mismatch", "-d", patched_src, "-i", frontend_patch])
            src_mm = staged_mm
        obj = out / (mm + ".o")
        run([
            clangxx, *c_common, "-std=c++17", "-fobjc-arc", "-Wno-deprecated-declarations",
            "-I", src_root,
            "-I", args.unixnu_core / "drivers/Adreno740",
            "-I", args.unixnu_core / "kits/AdrenoPM4",
            "-I", args.vulkan_include,
            "-I", smoke_dir,
            "-x", "objective-c++", "-c", src_mm, "-o", obj,
        ])
        objs.append(obj)

    # 5. Link NativeAdrenoMetal bundle executable (explicit -Wl,-fixup_chains for arm64e macOS 27 dyld!)
    exe = code_dir / "NativeAdrenoMetal"
    link_map = out / "NativeAdrenoMetal.map"
    run([
        clangxx, "-O2", "-g", "-bundle",
        *objs, pm4, pac_bridge, boundary,
        "-Wl,-fixup_chains", f"-Wl,-map,{link_map}", "-Wl,-dead_strip",
        "-lobjc", "-framework", "Foundation", "-framework", "Metal",
        "-framework", "IOSurface", "-framework", "IOKit",
        "-F", f"{args.sdk}/System/Library/PrivateFrameworks", "-framework", "IOGPU",
        "-o", exe,
    ])

    # 6. Route Rust indirect branches through PAC stripping trampolines, then strip
    run([sys.executable, args.unixnu_core / "scripts/rust-pac-rewrite.py", exe, link_map, "libadreno_metal_bridge_pac.a"])
    run([strip, "-x", exe])

    # 7. Prepare, strip, self-bind weak imports, and 4K-sign Turnip dylib
    turnip_lib = code_dir / "libvulkan_freedreno.dylib"
    shutil.copyfile(args.turnip, turnip_lib)
    run([strip, "-x", turnip_lib])
    run([sys.executable, args.unixnu_core / "scripts/macho-self-bind-weak-imports.py", turnip_lib])
    t_out = subprocess.check_output([sys.executable, str(SIGNER), "--identifier", "org.blu-sharky.turnip", str(turnip_lib)], text=True)
    turnip_cdhash = parse_cdhash(t_out)

    # 8. Write Info.plist and 4K-sign NativeAdrenoMetal.bundle
    (contents / "Info.plist").write_bytes(plistlib.dumps({
        "CFBundleDevelopmentRegion": "English",
        "CFBundleIdentifier": "org.blu-sharky.NativeAdrenoMetal",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "NativeAdrenoMetal",
        "CFBundleExecutable": "NativeAdrenoMetal",
        "CFBundlePackageType": "BNDL",
        "CFBundleSignature": "????",
        "CFBundleSupportedPlatforms": ["MacOSX"],
        "CFBundleVersion": "1",
        "CFBundleShortVersionString": "1",
        "DTPlatformName": "macosx",
        "DTPlatformVersion": "27.3",
        "NSPrincipalClass": "NativeAdrenoMetalDevice",
        "LSMinimumSystemVersion": "27.0",
    }, fmt=plistlib.FMT_XML))
    b_out = subprocess.check_output([sys.executable, str(SIGNER), "--identifier", "org.blu-sharky.NativeAdrenoMetal", str(bundle)], text=True)
    bundle_cdhash = parse_cdhash(b_out)

    cr_check = plistlib.loads((contents / "_CodeSignature/CodeResources").read_bytes())
    assert "MacOS/libvulkan_freedreno.dylib" not in cr_check.get("files", {}), "Turnip dylib leaked into v1 CodeResources files!"
    assert cr_check["files2"]["MacOS/libvulkan_freedreno.dylib"] == {
        "cdhash": bytes.fromhex(turnip_cdhash),
        "requirement": f'cdhash H"{turnip_cdhash}"',
    }, "Turnip dylib nested seal mismatch in v2 CodeResources files2!"

    # Verify arm64e Mach-O header on both binaries
    for label, binpath in (("NativeAdrenoMetal", exe), ("libvulkan_freedreno.dylib", turnip_lib)):
        hdr = binpath.read_bytes()[:16]
        magic, cputype, subtype = struct.unpack_from("<III", hdr, 0)
        if (magic, cputype, subtype & 0xFFFFFF) != (0xFEEDFACF, 0x0100000C, 2):
            raise SystemExit(f"{label} is not arm64e Mach-O ({magic:#x}, {cputype:#x}, {subtype:#x})")
        run([sys.executable, SIGNER, "--verify", binpath], stdout=subprocess.DEVNULL)
    run([sys.executable, SIGNER, "--verify", bundle], stdout=subprocess.DEVNULL)

    if args.rcodesign and args.rcodesign.is_file():
        for label, binpath, want_cdhash in (
            ("NativeAdrenoMetal", exe, bundle_cdhash),
            ("libvulkan_freedreno.dylib", turnip_lib, turnip_cdhash),
        ):
            rc_info = subprocess.check_output([str(args.rcodesign), "print-signature-info", str(binpath)], text=True)
            m_sz = re.search(r"signed_entity_size:\s+(\d+)", rc_info)
            m_cnt = re.search(r"code_digests_count:\s+(\d+)", rc_info)
            assert m_sz and m_cnt, f"rcodesign missing size/count for {label}"
            entity_sz, digest_cnt = int(m_sz.group(1)), int(m_cnt.group(1))
            assert (entity_sz + 4095) // 4096 == digest_cnt, (
                f"rcodesign confirmed non-4K page size on {label} ({entity_sz} / {digest_cnt})"
            )
            assert f"sha256: {want_cdhash}" in rc_info or want_cdhash in rc_info, (
                f"rcodesign CDHash mismatch on {label} (want {want_cdhash})"
            )
            assert "RequirementSet (2):" in rc_info, f"rcodesign missing RequirementSet (2) slot digest on {label}"
        print(f"PASS: rcodesign validated 4096-byte pages + slot digests on NativeAdrenoMetal & Turnip")

    # 8b. Cross-build & 4K-sign PipaAudio.driver (macOS CoreAudio HAL plug-in) on Linux
    sys.path.insert(0, str(REPO_ROOT / "scripts"))
    from importlib.machinery import SourceFileLoader
    audio_mod = SourceFileLoader("add_audio_hal_linux", str(REPO_ROOT / "scripts/add-audio-hal-linux.py")).load_module()
    audio_bundle, audio_cdhash = audio_mod.build_audio_driver_bundle(args.cross_bin, out, args.rcodesign)

    # 9. Pack NGPUADD2 (preserving bootshim/apfs_boot_util + GPUBundles/NativeAdrenoMetal.bundle + PipaAudio.driver)
    addon_entries = extract_ngpuadd2(args.bootshim_addon)
    for path in sorted(p for p in bundle.rglob("*") if p.is_file()):
        mode = 0o755 if path.name in ("NativeAdrenoMetal", "libvulkan_freedreno.dylib") else 0o644
        rel = "GPUBundles/NativeAdrenoMetal.bundle/" + path.relative_to(bundle).as_posix()
        addon_entries.append((rel, mode, path.read_bytes()))
    addon_entries.append(("GPUBundles/NativeAdrenoMetal.publish", 0o644, b"1\n"))
    for path in sorted(p for p in audio_bundle.rglob("*") if p.is_file()):
        mode = 0o755 if path.name == "PipaAudio" else 0o644
        rel = "Library/Audio/Plug-Ins/HAL/PipaAudio.driver/" + path.relative_to(audio_bundle).as_posix()
        addon_entries.append((rel, mode, path.read_bytes()))

    addon_blob = pack_ngpuadd2(addon_entries)
    args.addon_out.write_bytes(addon_blob)
    for name, mode, data in addon_entries:
        print(f"  {mode:o} {len(data):>10} {name}")
    print(f"PASS: GPU addon {args.addon_out}: {len(addon_entries)} files, {len(addon_blob):,} bytes ({len(addon_blob)/1048576:.2f} MiB)")

    # 10. Build TrustCache #4
    build_trustcache(
        args.base_trustcache,
        [args.bootshim_cdhash, bundle_cdhash, turnip_cdhash, audio_cdhash],
        args.trustcache_out,
    )

    trust_info = {
        "bundle_cdhash": bundle_cdhash,
        "turnip_cdhash": turnip_cdhash,
        "bootshim_cdhash": args.bootshim_cdhash,
        "audio_cdhash": audio_cdhash,
        "native_adreno_metal_bytes": exe.stat().st_size,
        "turnip_bytes": turnip_lib.stat().st_size,
        "addon_bytes": len(addon_blob),
        "turnip_uuid": turnip_uuid,
        "runtime_id": runtime_id,
    }
    (out / "trust.json").write_text(json.dumps(trust_info, indent=2) + "\n")
    print(f"PASS: NativeAdrenoMetal={bundle_cdhash} Turnip={turnip_cdhash} Bootshim={args.bootshim_cdhash}")


if __name__ == "__main__":
    main()
