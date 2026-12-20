#!/usr/bin/env python3
"""Unit tests for scripts/patch-xhci-single-ir.py."""
from __future__ import annotations

import importlib.util
import plistlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_PATH = Path(__file__).with_name("patch-xhci-single-ir.py")

spec = importlib.util.spec_from_file_location("patch_xhci_single_ir", SCRIPT_PATH)
assert spec and spec.loader
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)


def _pad(buf: bytearray, align: int = 16) -> None:
    rem = len(buf) % align
    if rem:
        buf.extend(b"\x00" * (align - rem))


def build_synthetic_fileset(
    *,
    drop_one_prepare_movz: bool = False,
    add_extra_prepare_movk: bool = False,
    include_preexisting_nops: bool = True,
) -> tuple[bytearray, dict[str, tuple[int, list[int]]], int, int]:
    """Build a minimal MH_FILESET Mach-O containing a fake AppleUSBXHCI kext.

    Returns (data, func_info, decoy_fo, decoy_insn).
    func_info maps symbol -> (file_offset_start, instruction_words).
    """
    base_va = 0xFFFFFFF00B400000
    decoy_insn = 0x52A00808  # movz w8, #0x40, lsl #16 (outside target functions)

    # Function instruction payloads (all 4-byte aligned).
    prepare_insns = [
        0xD503201F if include_preexisting_nops else 0xAA0003E0,  # pre-existing nop / mov
        0x72A00808,  # movk w8, #0x40, lsl #16 -> nop
        0x320A0108,  # orr w8, w8, #0x400000 -> nop
        0x52A00809,  # movz w9, #0x40, lsl #16 -> movz w9, #0
        0x52A00808,  # movz w8, #0x40, lsl #16 -> movz w8, #0 (#1)
        0x52A0080A,  # movz w10, #0x40, lsl #16 -> movz w10, #0
        0xD65F03C0,  # ret
    ]
    if not drop_one_prepare_movz:
        prepare_insns.insert(5, 0x52A00808)  # movz w8, #0x40, lsl #16 -> movz w8, #0 (#2)
    if add_extra_prepare_movk:
        prepare_insns.insert(2, 0x72A00808)

    addtd_insns = [
        0x530A26C8,  # lsl w8, w22, #22 -> movz w8, #0
        0xD65F03C0,
    ]
    sparse_insns = [
        0x52A0080B,  # movz w11, #0x40, lsl #16 -> movz w11, #0
        0xD65F03C0,
    ]
    isoch_insns = [
        0x52A0100B,  # movz w11, #0x80, lsl #16 -> movz w11, #0
        0x32090129,  # orr w9, w9, #0x800000 -> nop
        0x52A01009,  # movz w9, #0x80, lsl #16 -> movz w9, #0
        0xD65F03C0,
    ]
    suspend_insns = [
        0xD503201F,
        0x36080940,  # tbz w0, #1, tail -> b tail
        0xD65F03C0,
    ]
    lpm_insns = [
        0x52805855,  # mov w21, #0x2c2 -> mov w21, #0
        0x72BC0015,  # movk w21, #0xe000, lsl #16 -> b epilogue
        0xD65F03C0,
    ]
    msd_power_insns = [
        0x37000328,  # tbnz w8, #0, epilogue -> b epilogue
        0xD65F03C0,
    ]
    decoy_insns = [
        decoy_insn,
        0x530A26C8,
        0x52A0100B,
        0xD65F03C0,
    ]

    # Layout:
    # 0x0000: outer header + LC_SEGMENT_64 + LC_FILESET_ENTRY
    # 0x0200: inner AppleUSBXHCI header + LC_SEGMENT_64(__TEXT_EXEC + __text) + LC_SYMTAB
    # 0x0400: __text bytes
    # 0x0800: symtab + strtab
    inner_fo = 0x200
    text_fo = 0x400
    text_va = base_va + text_fo

    funcs = [
        ("__ZN19AppleUSBXHCIRequest7prepareEv", prepare_insns),
        ("__ZN19AppleUSBXHCIRequest5addTDEP14AppleUSBXHCITDjjj", addtd_insns),
        ("__ZN25AppleUSBXHCISparseRequest7prepareEv", sparse_insns),
        ("__ZN30AppleUSBXHCIIsochronousRequest7prepareEv", isoch_insns),
        ("__ZN16AppleUSBXHCIPort7suspendEv", suspend_insns),
        ("__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj", lpm_insns),
        ("__ZN22IOUSBMassStorageDriver13HandlePowerOnEv", msd_power_insns),
        ("__ZN12AppleUSBXHCI5decoyEv", decoy_insns),
    ]

    text_bytes = bytearray()
    sym_entries: list[tuple[str, int]] = []
    func_info: dict[str, tuple[int, list[int]]] = {}
    for name, insns in funcs:
        fo = text_fo + len(text_bytes)
        va = base_va + fo
        sym_entries.append((name, va))
        func_info[name] = (fo, list(insns))
        for word in insns:
            text_bytes.extend(struct.pack("<I", word))

    decoy_fo = func_info["__ZN12AppleUSBXHCI5decoyEv"][0]
    text_sz = len(text_bytes)

    symoff = 0x800
    strtab = bytearray(b"\x00")
    symtab_bytes = bytearray()
    for name, va in sym_entries:
        strx = len(strtab)
        strtab.extend(name.encode("latin1") + b"\x00")
        symtab_bytes.extend(struct.pack("<IBBHQ", strx, 0x0F, 1, 0, va))
    stroff = symoff + len(symtab_bytes)
    prelink_fo = 0xC00
    prelink_sz = 0x4000
    prelink_xml = plistlib.dumps(
        {
            "_PrelinkInfoDictionary": [
                {
                    "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                    "IOKitPersonalities": {
                        "Generic Keyboard": {
                            "CFBundleIdentifier": "com.apple.driver.usb.IOUSBHostHIDDevice",
                            "IOClass": "IOUSBHostHIDDevice",
                            "IOMatchDefer": True,
                            "IOProviderClass": "IOUSBHostInterface",
                        }
                    },
                },
                {
                    "CFBundleIdentifier": "com.apple.iokit.IOHIDFamily",
                    "IOKitPersonalities": {
                        "HID Game Controller Pointing Driver": {
                            "CFBundleIdentifier": "com.apple.iokit.IOHIDFamily",
                            "IOClass": "IOHIDEventDriver",
                            "IOMatchDefer": True,
                            "IOProviderClass": "IOHIDInterface",
                        }
                    },
                },
            ]
        },
        fmt=plistlib.FMT_XML,
    )
    assert len(prelink_xml) + 1 <= prelink_sz
    total_size = prelink_fo + prelink_sz

    buf = bytearray(total_size)

    # Outer Mach-O header + LC_SEGMENT_64(__TEXT_EXEC) + LC_SEGMENT_64(__PRELINK_INFO.__info) + LC_FILESET_ENTRY.
    outer_seg_cmd = struct.pack(
        "<II16sQQQQIIII",
        mod.LC_SEGMENT_64,
        72,
        b"__TEXT_EXEC",
        base_va,
        prelink_fo,
        0,
        prelink_fo,
        7,
        5,
        0,
        0,
    )
    prelink_sect = struct.pack(
        "<16s16sQQIIIIIIII",
        b"__info",
        b"__PRELINK_INFO",
        base_va + prelink_fo,
        prelink_sz,
        prelink_fo,
        0,
        0,
        0,
        0,
        0,
        0,
        0,
    )
    prelink_seg_cmd = (
        struct.pack(
            "<II16sQQQQIIII",
            mod.LC_SEGMENT_64,
            72 + len(prelink_sect),
            b"__PRELINK_INFO",
            base_va + prelink_fo,
            prelink_sz,
            prelink_fo,
            prelink_sz,
            1,
            1,
            1,
            0,
        )
        + prelink_sect
    )
    bundle_bytes = mod.XHCI_BUNDLE_ID.encode("latin1") + b"\x00"
    entry_cmd_size = 32 + len(bundle_bytes)
    if entry_cmd_size % 8:
        entry_cmd_size += 8 - (entry_cmd_size % 8)
    padded_bundle = bundle_bytes.ljust(entry_cmd_size - 32, b"\x00")
    fileset_cmd = (
        struct.pack("<IIQQII", mod.LC_FILESET_ENTRY, entry_cmd_size, base_va + inner_fo, inner_fo, 32, 0)
        + padded_bundle
    )
    outer_cmds = outer_seg_cmd + prelink_seg_cmd + fileset_cmd
    assert 32 + len(outer_cmds) <= inner_fo
    struct.pack_into(
        "<IIIIIIII", buf, 0, mod.MH_MAGIC_64, 0x0100000C, 0x80000002, mod.MH_FILESET, 3, len(outer_cmds), 0, 0
    )
    buf[32 : 32 + len(outer_cmds)] = outer_cmds
    buf[prelink_fo : prelink_fo + len(prelink_xml)] = prelink_xml

    # Inner AppleUSBXHCI Mach-O header + LC_SEGMENT_64(__TEXT_EXEC.__text) + LC_SYMTAB.
    inner_sect = struct.pack(
        "<16s16sQQIIIIIIII",
        b"__text",
        b"__TEXT_EXEC",
        text_va,
        text_sz,
        text_fo,
        2,
        0,
        0,
        0x80000400,
        0,
        0,
        0,
    )
    inner_seg = (
        struct.pack(
            "<II16sQQQQIIII",
            mod.LC_SEGMENT_64,
            72 + len(inner_sect),
            b"__TEXT_EXEC",
            text_va,
            text_sz,
            text_fo,
            text_sz,
            7,
            5,
            1,
            0,
        )
        + inner_sect
    )
    inner_sym = struct.pack(
        "<IIIIII", mod.LC_SYMTAB, 24, symoff, len(sym_entries), stroff, len(strtab)
    )
    inner_cmds = inner_seg + inner_sym
    assert inner_fo + 32 + len(inner_cmds) <= text_fo
    struct.pack_into(
        "<IIIIIIII", buf, inner_fo, mod.MH_MAGIC_64, 0x0100000C, 0x80000002, 0xB, 2, len(inner_cmds), 0, 0
    )
    buf[inner_fo + 32 : inner_fo + 32 + len(inner_cmds)] = inner_cmds

    buf[text_fo : text_fo + len(text_bytes)] = text_bytes
    buf[symoff : symoff + len(symtab_bytes)] = symtab_bytes
    buf[stroff : stroff + len(strtab)] = strtab

    return buf, func_info, decoy_fo, decoy_insn


def test_patch_and_decoy_preservation() -> None:
    buf, func_info, decoy_fo, decoy_insn = build_synthetic_fileset()
    entries, already_patched = mod.apply_patches(buf)
    assert not already_patched
    assert len(entries) == 15, f"expected 15 entries, got {len(entries)}"

    expected_prepare = [
        0xD503201F,  # pre-existing nop untouched
        0xD503201F,  # movk -> nop
        0xD503201F,  # orr -> nop
        0x52800009,  # movz w9 -> 0
        0x52800008,  # movz w8 -> 0 (#1)
        0x52800008,  # movz w8 -> 0 (#2)
        0x5280000A,  # movz w10 -> 0
        0xD65F03C0,  # ret untouched
    ]
    prep_fo = func_info["__ZN19AppleUSBXHCIRequest7prepareEv"][0]
    got_prepare = list(struct.unpack_from(f"<{len(expected_prepare)}I", buf, prep_fo))
    assert got_prepare == expected_prepare, f"prepare mismatch: {got_prepare} != {expected_prepare}"

    addtd_fo = func_info["__ZN19AppleUSBXHCIRequest5addTDEP14AppleUSBXHCITDjjj"][0]
    assert struct.unpack_from("<I", buf, addtd_fo)[0] == 0x52800008

    sparse_fo = func_info["__ZN25AppleUSBXHCISparseRequest7prepareEv"][0]
    assert struct.unpack_from("<I", buf, sparse_fo)[0] == 0x5280000B

    isoch_fo = func_info["__ZN30AppleUSBXHCIIsochronousRequest7prepareEv"][0]
    got_isoch = list(struct.unpack_from("<4I", buf, isoch_fo))
    assert got_isoch == [0x5280000B, 0xD503201F, 0x52800009, 0xD65F03C0]

    sus_fo = func_info["__ZN16AppleUSBXHCIPort7suspendEv"][0]
    assert list(struct.unpack_from("<3I", buf, sus_fo)) == [0xD503201F, 0x1400004A, 0xD65F03C0]
    lpm_fo = func_info["__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj"][0]
    assert list(struct.unpack_from("<3I", buf, lpm_fo)) == [0x52800015, 0x1400003E, 0xD65F03C0]

    msd_fo = func_info["__ZN22IOUSBMassStorageDriver13HandlePowerOnEv"][0]
    assert list(struct.unpack_from("<2I", buf, msd_fo)) == [0x14000019, 0xD65F03C0]

    # Decoy instructions outside the 7 target functions must remain untouched.
    got_decoy = list(struct.unpack_from("<4I", buf, decoy_fo))
    assert got_decoy == [decoy_insn, 0x530A26C8, 0x52A0100B, 0xD65F03C0]

    # --check and --allow-already-patched succeed on already-patched binary (even with pre-existing nop).
    entries2, already2 = mod.apply_patches(buf, check_only=True)
    assert already2 and len(entries2) == 15
    entries3, already3 = mod.apply_patches(buf, allow_already_patched=True)
    assert already3 and len(entries3) == 15

    # Re-patching without --allow-already-patched fails.
    try:
        mod.apply_patches(buf)
        raise AssertionError("expected ValueError when re-patching without --allow-already-patched")
    except ValueError:
        pass

    # __PRELINK_INFO USB HID personality patch + idempotency.
    hid_entries, present, hid_already = mod.apply_prelink_hid_patches(buf)
    assert present and not hid_already and len(hid_entries) == 1
    loc = mod.find_prelink_info_section(buf)
    assert loc is not None
    raw_xml = bytes(buf[loc[0] : loc[0] + loc[1]]).split(b"\x00", 1)[0]
    pl = plistlib.loads(raw_xml)
    by_bid = {d["CFBundleIdentifier"]: d for d in pl["_PrelinkInfoDictionary"]}
    usb_pers = by_bid["com.apple.driver.usb.IOUSBHostHIDDevice"]["IOKitPersonalities"]
    hid_pers = by_bid["com.apple.iokit.IOHIDFamily"]["IOKitPersonalities"]
    assert usb_pers["Generic Keyboard"].get("IOMatchDefer") is True
    assert hid_pers["Pipa USB HID Event Driver"]["Transport"] == "USB"
    assert hid_pers["Pipa USB HID Event Driver"]["IOProbeScore"] == 100000
    assert "IOMatchDefer" not in hid_pers["Pipa USB HID Event Driver"]
    assert "HID Game Controller Pointing Driver" in hid_pers
    hid_entries2, present2, hid_already2 = mod.apply_prelink_hid_patches(buf, check_only=True)
    assert present2 and hid_already2 and len(hid_entries2) == 1


def test_mismatch_fails_cli() -> None:
    with tempfile.TemporaryDirectory() as td:
        missing_path = Path(td) / "missing.macho"
        extra_path = Path(td) / "extra.macho"
        out_path = Path(td) / "out.macho"
        missing_path.write_bytes(build_synthetic_fileset(drop_one_prepare_movz=True)[0])
        extra_path.write_bytes(build_synthetic_fileset(add_extra_prepare_movk=True)[0])

        for bad in (missing_path, extra_path):
            res = subprocess.run(
                [sys.executable, str(SCRIPT_PATH), str(bad), str(out_path)],
                capture_output=True,
                text=True,
            )
            assert res.returncode != 0, f"expected non-zero exit for {bad.name}"
            assert not out_path.exists(), "output file must not be written on failure"


def main() -> int:
    test_patch_and_decoy_preservation()
    test_mismatch_fails_cli()
    print("PASS: test-patch-xhci-single-ir (15/15 patches, decoy preserved, idempotency & mismatch checks)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
