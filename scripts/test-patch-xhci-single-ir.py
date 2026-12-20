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


def _make_inner_kext(
    base_va: int, inner_fo: int, text_fo: int, symoff: int, funcs: list[tuple[str, list[int]]]
) -> tuple[bytes, bytes, bytes, bytes, dict[str, tuple[int, list[int]]]]:
    """Build inner Mach-O header + load cmds, __text, symtab, strtab, and func_info."""
    text_va = base_va + text_fo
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

    text_sz = len(text_bytes)
    strtab = bytearray(b"\x00")
    symtab_bytes = bytearray()
    for name, va in sym_entries:
        strx = len(strtab)
        strtab.extend(name.encode("latin1") + b"\x00")
        symtab_bytes.extend(struct.pack("<IBBHQ", strx, 0x0F, 1, 0, va))
    stroff = symoff + len(symtab_bytes)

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
    inner_hdr = (
        struct.pack(
            "<IIIIIIII",
            mod.MH_MAGIC_64,
            0x0100000C,
            0x80000002,
            0xB,
            2,
            len(inner_cmds),
            0,
            0,
        )
        + inner_cmds
    )
    return inner_hdr, bytes(text_bytes), bytes(symtab_bytes), bytes(strtab), func_info


def _make_fileset_entry(bundle_id: str, base_va: int, inner_fo: int) -> bytes:
    bundle_bytes = bundle_id.encode("latin1") + b"\x00"
    entry_cmd_size = 32 + len(bundle_bytes)
    if entry_cmd_size % 8:
        entry_cmd_size += 8 - (entry_cmd_size % 8)
    padded_bundle = bundle_bytes.ljust(entry_cmd_size - 32, b"\x00")
    return (
        struct.pack("<IIQQII", mod.LC_FILESET_ENTRY, entry_cmd_size, base_va + inner_fo, inner_fo, 32, 0)
        + padded_bundle
    )


def build_synthetic_fileset(
    *,
    drop_suspend_site: bool = False,
    add_extra_lpm_movk: bool = False,
    drop_msd_store: bool = False,
    add_extra_msd_pair: bool = False,
) -> tuple[bytearray, dict[str, tuple[int, list[int]]], int, int]:
    """Build a minimal MH_FILESET Mach-O with AppleUSBXHCI, IOUSBMassStorageDriver, and kernel."""
    base_va = 0xFFFFFFF00B400000
    decoy_insn = 0x52A00808  # movz w8, #0x40, lsl #16 (must remain untouched)

    suspend_insns = [0xD503201F, 0xD65F03C0]
    if not drop_suspend_site:
        suspend_insns.insert(1, 0x36080940)  # tbz w0, #1, tail -> b tail
    lpm_insns = [
        0x52805855,  # mov w21, #0x2c2 -> mov w21, #0
        0x72BC0015,  # movk w21, #0xe000, lsl #16 -> b epilogue
        0xD65F03C0,
    ]
    if add_extra_lpm_movk:
        lpm_insns.insert(2, 0x72BC0015)

    # Decoy functions containing the removed IR=0 and HandlePowerOn instructions.
    ir_decoy_insns = [
        decoy_insn,
        0x530A26C8,
        0x52A0100B,
        0xD65F03C0,
    ]
    msd_power_insns = [
        0x37000328,  # HandlePowerOn must remain untouched
        0xD65F03C0,
    ]

    msd_start_insns = [
        0xD73F0910,  # decoy blraa x8, x16 (not followed by str x0, [x20, #0x2d8])
        0xAA0003F3,
        0xD73F0910,  # target blraa x8, x16 -> bl IOWorkLoop::workLoop()
        0xF9016E80 if not drop_msd_store else 0xD503201F,  # str x0, [x20, #0x2d8]
        0xD65F03C0,
    ]
    if add_extra_msd_pair:
        msd_start_insns.extend([0xD73F0910, 0xF9016E80])

    kern_funcs = [
        (mod.WORKLOOP_SYM, [0xD503237F, 0xD65F03C0]),
    ]
    xhci_funcs = [
        ("__ZN16AppleUSBXHCIPort7suspendEv", suspend_insns),
        (
            "__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj",
            lpm_insns,
        ),
        ("__ZN12AppleUSBXHCI5decoyEv", ir_decoy_insns),
    ]
    msd_funcs = [
        (mod.MSD_START_SYM, msd_start_insns),
        ("__ZN22IOUSBMassStorageDriver13HandlePowerOnEv", msd_power_insns),
    ]

    # Layout:
    # 0x0000: outer header + segments + fileset entries
    # 0x0400..0x0C00: AppleUSBXHCI (hdr 0x400, text 0x600, sym 0x900)
    # 0x0C00..0x1400: IOUSBMassStorageDriver (hdr 0xC00, text 0xE00, sym 0x1100)
    # 0x1400..0x1C00: com.apple.kernel (hdr 0x1400, text 0x1600, sym 0x1900)
    # 0x1C00..0x5C00: __PRELINK_INFO.__info
    xhci_hdr, xhci_text, xhci_sym, xhci_str, xhci_info = _make_inner_kext(
        base_va, 0x400, 0x600, 0x900, xhci_funcs
    )
    msd_hdr, msd_text, msd_sym, msd_str, msd_info = _make_inner_kext(
        base_va, 0xC00, 0xE00, 0x1100, msd_funcs
    )
    kern_hdr, kern_text, kern_sym, kern_str, kern_info = _make_inner_kext(
        base_va, 0x1400, 0x1600, 0x1900, kern_funcs
    )

    func_info: dict[str, tuple[int, list[int]]] = {}
    func_info.update(xhci_info)
    func_info.update(msd_info)
    func_info.update(kern_info)
    decoy_fo = func_info["__ZN12AppleUSBXHCI5decoyEv"][0]

    prelink_fo = 0x1C00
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
    buf = bytearray(prelink_fo + prelink_sz)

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
    outer_cmds = (
        outer_seg_cmd
        + prelink_seg_cmd
        + _make_fileset_entry(mod.XHCI_BUNDLE_ID, base_va, 0x400)
        + _make_fileset_entry(mod.MSD_BUNDLE_ID, base_va, 0xC00)
        + _make_fileset_entry(mod.KERNEL_BUNDLE_ID, base_va, 0x1400)
    )
    assert 32 + len(outer_cmds) <= 0x400
    struct.pack_into(
        "<IIIIIIII", buf, 0, mod.MH_MAGIC_64, 0x0100000C, 0x80000002, mod.MH_FILESET, 5, len(outer_cmds), 0, 0
    )
    buf[32 : 32 + len(outer_cmds)] = outer_cmds
    buf[prelink_fo : prelink_fo + len(prelink_xml)] = prelink_xml

    for hdr_fo, text_fo, symoff, hdr, text, sym, st in (
        (0x400, 0x600, 0x900, xhci_hdr, xhci_text, xhci_sym, xhci_str),
        (0xC00, 0xE00, 0x1100, msd_hdr, msd_text, msd_sym, msd_str),
        (0x1400, 0x1600, 0x1900, kern_hdr, kern_text, kern_sym, kern_str),
    ):
        buf[hdr_fo : hdr_fo + len(hdr)] = hdr
        buf[text_fo : text_fo + len(text)] = text
        buf[symoff : symoff + len(sym)] = sym
        buf[symoff + len(sym) : symoff + len(sym) + len(st)] = st

    return buf, func_info, decoy_fo, decoy_insn


def test_patch_and_decoy_preservation() -> None:
    buf, func_info, decoy_fo, decoy_insn = build_synthetic_fileset()

    # 3/3 AppleUSBXHCI U3/LPM sites.
    entries, already_patched = mod.apply_patches(buf)
    assert not already_patched
    assert len(entries) == 3, f"expected 3 entries, got {len(entries)}"

    sus_fo = func_info["__ZN16AppleUSBXHCIPort7suspendEv"][0]
    assert list(struct.unpack_from("<3I", buf, sus_fo)) == [0xD503201F, 0x1400004A, 0xD65F03C0]
    lpm_fo = func_info[
        "__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj"
    ][0]
    assert list(struct.unpack_from("<3I", buf, lpm_fo)) == [0x52800015, 0x1400003E, 0xD65F03C0]

    # Decoy IR=0 instructions and HandlePowerOn must remain untouched.
    assert list(struct.unpack_from("<4I", buf, decoy_fo)) == [decoy_insn, 0x530A26C8, 0x52A0100B, 0xD65F03C0]
    msd_power_fo = func_info["__ZN22IOUSBMassStorageDriver13HandlePowerOnEv"][0]
    assert list(struct.unpack_from("<2I", buf, msd_power_fo)) == [0x37000328, 0xD65F03C0]

    # 1/1 IOUSBMassStorageDriverNub::start dedicated IOWorkLoop site.
    msd_entries, msd_present, msd_already = mod.apply_msd_workloop_patch(buf)
    assert msd_present and not msd_already and len(msd_entries) == 1
    msd_start_fo = func_info[mod.MSD_START_SYM][0]
    wl_fo = func_info[mod.WORKLOOP_SYM][0]
    expected_bl = mod.encode_bl(msd_start_fo + 8, wl_fo)
    got_msd_start = list(struct.unpack_from("<5I", buf, msd_start_fo))
    assert got_msd_start == [0xD73F0910, 0xAA0003F3, expected_bl, 0xF9016E80, 0xD65F03C0], got_msd_start

    # Idempotency checks.
    entries2, already2 = mod.apply_patches(buf, check_only=True)
    assert already2 and len(entries2) == 3
    entries3, already3 = mod.apply_patches(buf, allow_already_patched=True)
    assert already3 and len(entries3) == 3
    msd2, msd_p2, msd_a2 = mod.apply_msd_workloop_patch(buf, check_only=True)
    assert msd_p2 and msd_a2 and len(msd2) == 1
    msd3, msd_p3, msd_a3 = mod.apply_msd_workloop_patch(buf, allow_already_patched=True)
    assert msd_p3 and msd_a3 and len(msd3) == 1

    # Re-patching without --allow-already-patched fails.
    for fn in (mod.apply_patches, mod.apply_msd_workloop_patch):
        try:
            fn(buf)
            raise AssertionError(f"expected ValueError when re-patching with {fn.__name__}")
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
        cases = [
            ("missing_suspend.macho", build_synthetic_fileset(drop_suspend_site=True)[0]),
            ("extra_lpm.macho", build_synthetic_fileset(add_extra_lpm_movk=True)[0]),
            ("missing_msd.macho", build_synthetic_fileset(drop_msd_store=True)[0]),
            ("extra_msd.macho", build_synthetic_fileset(add_extra_msd_pair=True)[0]),
        ]
        out_path = Path(td) / "out.macho"
        for name, data in cases:
            bad = Path(td) / name
            bad.write_bytes(data)
            res = subprocess.run(
                [sys.executable, str(SCRIPT_PATH), str(bad), str(out_path)],
                capture_output=True,
                text=True,
            )
            assert res.returncode != 0, f"expected non-zero exit for {bad.name}"
            assert not out_path.exists(), f"output file must not be written on failure ({bad.name})"


def main() -> int:
    test_patch_and_decoy_preservation()
    test_mismatch_fails_cli()
    print(
        "PASS: test-patch-xhci-single-ir "
        "(3/3 U3/LPM + 1/1 MSD workloop + 1/1 HID personality, decoys preserved, idempotency & mismatch checks)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
