#!/usr/bin/env python3
"""Patch SM8250 DWC3/xHCI and USB mass-storage workloop issues in kernel.macho.

Active patches:
  1. AppleUSBXHCIPort::suspend() / AppleUSB30XHCIPort::updateLPMPolicyGated():
     3 root-port U3/LPM sites (SM8250 DWC3/QMP cannot exit U3 reliably).
  2. IOUSBMassStorageDriverNub::start():
     1 instruction site replacing `this->getWorkLoop()` (which walks up to the
     shared AppleUSBXHCI workloop and deadlocks on `pmDriverCallout(0x2)`) with
     `IOWorkLoop::workLoop()` so mass storage gets its own dedicated workloop.
  3. __PRELINK_INFO.__info:
     1 in-kernel USB HID event driver personality (`Pipa USB HID Event Driver`).

Native 3-interrupter (IR[0..2]) support lives in PipaUsbHostNub (GICD_ISPENDR);
do NOT re-add the 11 IR=0 patches and do NOT patch HandlePowerOn.
"""
from __future__ import annotations

import argparse
import os
import plistlib
import struct
import sys
from pathlib import Path

MH_MAGIC_64 = 0xFEEDFACF
MH_FILESET = 0xC
LC_SYMTAB = 0x2
LC_SEGMENT_64 = 0x19
LC_FILESET_ENTRY = 0x80000035

XHCI_BUNDLE_ID = "com.apple.driver.usb.AppleUSBXHCI"
MSD_BUNDLE_ID = "com.apple.iokit.IOUSBMassStorageDriver"
KERNEL_BUNDLE_ID = "com.apple.kernel"
MSD_START_SYM = "__ZN25IOUSBMassStorageDriverNub5startEP9IOService"
WORKLOOP_SYM = "__ZN10IOWorkLoop8workLoopEv"
# IOUSBMassStorageDriverNub::start(): `blraa x8, x16` (this->getWorkLoop()) immediately
# followed by `str x0, [x20, #0x2d8]` (cache in fWorkLoop).
MSD_WORKLOOP_CALL_INSN = 0xD73F0910
MSD_WORKLOOP_STORE_INSN = 0xF9016E80

# High-priority, non-deferred in-kernel USB HID event driver personality injected
# into __PRELINK_INFO.__info so USB mice/keyboards use in-kernel IOHIDEventDriver
# instead of userland AppleUserHIDEventDriver. IOUSBHostHIDDevice is left deferred
# in __PRELINK_INFO and bound asynchronously by PipaUsbHost.cpp after
# AppleUSBHostCompositeDevice finishes publishing all interfaces.
PRELINK_HID_PERSONALITIES: list[tuple[str, str, dict[str, object]]] = [
    (
        "com.apple.iokit.IOHIDFamily",
        "Pipa USB HID Event Driver",
        {
            "CFBundleIdentifier": "com.apple.iokit.IOHIDFamily",
            "IOClass": "IOHIDEventDriver",
            "IOPersonalityPublisher": "com.apple.iokit.IOHIDFamily",
            "IOProviderClass": "IOHIDInterface",
            "IOProbeScore": 100000,
            "Transport": "USB",
            "DeviceUsagePairs": [
                {"DeviceUsagePage": 1, "DeviceUsage": 2},
                {"DeviceUsagePage": 1, "DeviceUsage": 1},
                {"DeviceUsagePage": 1, "DeviceUsage": 6},
                {"DeviceUsagePage": 12, "DeviceUsage": 1},
            ],
        },
    ),
]

# (symbol, old_insn, new_insn, expected_count, description)
# Native 3-interrupter (IR[0..2]) support is implemented in PipaUsbHostNub
# using GICD_ISPENDR software-pending kicks (matching limingerf/UniXNU-tb710fu).
# Do NOT patch AppleUSBXHCI Transfer TRB Interrupter Target to 0, and do NOT
# patch IOUSBMassStorageDriver::HandlePowerOn.
# Keep ONLY the 3 root-port U3/LPM sites (SM8250 DWC3/QMP cannot exit U3 reliably).
PATCH_RULES: list[tuple[str, int, int, int, str]] = [
    # AppleUSBXHCIPort::suspend() (shared by USB2 and USB3 root ports; there is no AppleUSB30XHCIPort::suspend):
    #   if (!(PORTSC & PED)) goto tail;  else { PLS in {U0,U1,U2} -> PORTSC |= LWS|PLS=3; poll PLS==U3 up to 1 s }
    #   tail: portsc_cache[+0x41c] = PORTSC; return kIOReturnSuccess;
    # Making the PED test an unconditional branch to the tail skips the PORTSC write AND the wait loop and still
    # returns 0 after refreshing the cached PORTSC, i.e. the port simply stays in U0.
    (
        "__ZN16AppleUSBXHCIPort7suspendEv",
        0x36080940,  # tbz w0, #1, tail (+0x128)
        0x1400004A,  # b tail (+0x128)
        1,
        "tbz w0,#1,tail -> b tail (never write PORTSC LWS|PLS=U3)",
    ),
    # AppleUSB30XHCIPort::updateLPMPolicyGated(): programs PORTPMSC U1/U2 timeouts (Linux: snps,dis-u1/u2-entry-quirk).
    # Prologue sets w21 = 0xe00002c2 (error base); return w21 = 0 via the shared epilogue at +0x120 instead.
    (
        "__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj",
        0x52805855,  # mov w21, #0x2c2
        0x52800015,  # mov w21, #0
        1,
        "mov w21,#0x2c2 -> mov w21,#0 (success return)",
    ),
    (
        "__ZN18AppleUSB30XHCIPort20updateLPMPolicyGatedE13tUSBLinkStateN16AppleUSBHostPort14tPortLPMPolicyEj",
        0x72BC0015,  # movk w21, #0xe000, lsl #16
        0x1400003E,  # b epilogue (+0x120)
        1,
        "movk w21,#0xe000,lsl#16 -> b epilogue (skip PORTPMSC U1/U2 write)",
    ),
]

TOTAL_EXPECTED = sum(rule[3] for rule in PATCH_RULES)


def parse_outer_fileset(data: bytes | bytearray) -> tuple[list[tuple[int, int, int]], int]:
    """Return (outer_segments[(vmaddr, fileoff, filesize)], xhci_header_fileoff)."""
    segs, entries = parse_outer_fileset_entries(data)
    xhci_fileoff = entries.get(XHCI_BUNDLE_ID)
    if xhci_fileoff is None:
        raise ValueError(f"fileset entry {XHCI_BUNDLE_ID!r} not found")
    return segs, xhci_fileoff


def parse_outer_fileset_entries(data: bytes | bytearray) -> tuple[list[tuple[int, int, int]], dict[str, int]]:
    """Return (outer_segments[(vmaddr, fileoff, filesize)], {bundle_id: fileoff})."""
    if len(data) < 32:
        raise ValueError("file too small to be a 64-bit Mach-O")
    magic, _cputype, _cpusubtype, filetype, ncmds, sizeofcmds, _flags, _res = struct.unpack_from(
        "<IIIIIIII", data, 0
    )
    if magic != MH_MAGIC_64:
        raise ValueError(f"unexpected Mach-O magic 0x{magic:08x} (expected 0x{MH_MAGIC_64:08x})")
    if filetype != MH_FILESET:
        raise ValueError(f"unexpected Mach-O filetype {filetype} (expected MH_FILESET={MH_FILESET})")
    if 32 + sizeofcmds > len(data):
        raise ValueError("outer load commands extend past end of file")

    segs: list[tuple[int, int, int]] = []
    entries: dict[str, int] = {}
    off = 32
    for _ in range(ncmds):
        if off + 8 > len(data):
            raise ValueError("truncated outer load command")
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmdsize < 8 or off + cmdsize > len(data):
            raise ValueError(f"invalid outer load command size {cmdsize} at 0x{off:x}")
        if cmd == LC_SEGMENT_64:
            if cmdsize < 72:
                raise ValueError("truncated outer LC_SEGMENT_64")
            _segname, vmaddr, _vmsize, fileoff, filesize = struct.unpack_from(
                "<16sQQQQ", data, off + 8
            )
            if filesize:
                segs.append((vmaddr, fileoff, filesize))
        elif cmd == LC_FILESET_ENTRY:
            if cmdsize < 32:
                raise ValueError("truncated LC_FILESET_ENTRY")
            _vmaddr, fileoff, entry_id_off, _reserved = struct.unpack_from("<QQII", data, off + 8)
            if entry_id_off >= cmdsize:
                raise ValueError("invalid LC_FILESET_ENTRY name offset")
            raw_name = data[off + entry_id_off : off + cmdsize]
            nul = raw_name.find(b"\0")
            entry_id = (raw_name[:nul] if nul != -1 else raw_name).decode("latin1")
            entries[entry_id] = fileoff
        off += cmdsize

    if not segs:
        raise ValueError("no LC_SEGMENT_64 segments with file data found in outer Mach-O")
    return segs, entries


def va_to_fileoff(segs: list[tuple[int, int, int]], va: int) -> int:
    for seg_va, seg_fo, seg_fs in segs:
        if seg_va <= va < seg_va + seg_fs:
            return seg_fo + (va - seg_va)
    raise ValueError(f"virtual address 0x{va:x} not mapped in outer segments")


def parse_kext_text_and_symbols(
    data: bytes | bytearray, kext_fo: int, bundle_id: str
) -> tuple[int, int, dict[str, tuple[int, int]]]:
    """Return (text_va, text_end_va, {sym_name: (start_va, end_va)})."""
    if kext_fo + 32 > len(data):
        raise ValueError(f"{bundle_id} header at 0x{kext_fo:x} extends past EOF")
    magic, _cputype, _cpusubtype, _filetype, ncmds, sizeofcmds, _flags, _res = struct.unpack_from(
        "<IIIIIIII", data, kext_fo
    )
    if magic != MH_MAGIC_64:
        raise ValueError(
            f"unexpected inner Mach-O magic 0x{magic:08x} at 0x{kext_fo:x} ({bundle_id})"
        )
    if kext_fo + 32 + sizeofcmds > len(data):
        raise ValueError(f"{bundle_id} inner load commands extend past EOF")

    text_va = 0
    text_sz = 0
    symtab: tuple[int, int, int, int] | None = None
    off = kext_fo + 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmdsize < 8 or off + cmdsize > len(data):
            raise ValueError(f"invalid inner load command size {cmdsize} at 0x{off:x} ({bundle_id})")
        if cmd == LC_SEGMENT_64:
            if cmdsize < 72:
                raise ValueError(f"truncated inner LC_SEGMENT_64 ({bundle_id})")
            segname, _vmaddr, _vmsize, _fileoff, _filesize, _maxp, _initp, nsects, _fl = (
                struct.unpack_from("<16sQQQQIIII", data, off + 8)
            )
            if segname.rstrip(b"\0") == b"__TEXT_EXEC":
                soff = off + 72
                for _ in range(nsects):
                    if soff + 80 > off + cmdsize:
                        raise ValueError(f"truncated inner section header ({bundle_id})")
                    sectname, _sname, sva, ssz = struct.unpack_from("<16s16sQQ", data, soff)
                    if sectname.rstrip(b"\0") == b"__text":
                        text_va = sva
                        text_sz = ssz
                    soff += 80
        elif cmd == LC_SYMTAB:
            if cmdsize < 24:
                raise ValueError(f"truncated inner LC_SYMTAB ({bundle_id})")
            symtab = struct.unpack_from("<IIII", data, off + 8)
        off += cmdsize

    if text_sz == 0:
        raise ValueError(f"__TEXT_EXEC.__text not found in {bundle_id}")
    if symtab is None:
        raise ValueError(f"LC_SYMTAB not found in {bundle_id}")

    text_end_va = text_va + text_sz
    symoff, nsyms, stroff, strsize = symtab
    if symoff + nsyms * 16 > len(data) or stroff + strsize > len(data):
        raise ValueError(f"{bundle_id} symbol/string table extends past EOF")

    syms: list[tuple[int, str]] = []
    for i in range(nsyms):
        n_strx, _n_type, _n_sect, _n_desc, n_value = struct.unpack_from(
            "<IBBHQ", data, symoff + i * 16
        )
        if text_va <= n_value < text_end_va:
            if n_strx >= strsize:
                raise ValueError(f"symbol string index {n_strx} out of bounds")
            end = data.find(b"\0", stroff + n_strx, stroff + strsize)
            if end == -1:
                end = stroff + strsize
            name = data[stroff + n_strx : end].decode("latin1")
            syms.append((n_value, name))

    # Deduplicate exact-address symbols while preserving deterministic ordering.
    syms.sort(key=lambda item: (item[0], item[1]))
    unique_addrs = sorted({va for va, _name in syms})
    next_addr_map: dict[int, int] = {}
    for idx, va in enumerate(unique_addrs):
        next_addr_map[va] = unique_addrs[idx + 1] if idx + 1 < len(unique_addrs) else text_end_va

    ranges: dict[str, tuple[int, int]] = {}
    duplicates: set[str] = set()
    for va, name in syms:
        if name in ranges:
            if ranges[name][0] != va:
                duplicates.add(name)
            continue
        ranges[name] = (va, next_addr_map[va])

    for name in duplicates:
        ranges.pop(name, None)

    return text_va, text_end_va, ranges


def parse_xhci_text_and_symbols(
    data: bytes | bytearray, xhci_fo: int
) -> tuple[int, int, dict[str, tuple[int, int]]]:
    return parse_kext_text_and_symbols(data, xhci_fo, XHCI_BUNDLE_ID)


def encode_bl(src_va: int, dst_va: int) -> int:
    """Encode an ARM64 `bl` instruction from src_va to dst_va."""
    diff = dst_va - src_va
    if diff % 4 != 0 or not (-(1 << 27) <= diff < (1 << 27)):
        raise ValueError(f"bl target 0x{dst_va:x} out of range from 0x{src_va:x} (diff=0x{diff:x})")
    return 0x94000000 | ((diff >> 2) & 0x03FFFFFF)


def apply_msd_workloop_patch(
    data: bytearray, *, check_only: bool = False, allow_already_patched: bool = False
) -> tuple[list[tuple[str, int, int, int, int, str]], bool, bool]:
    """Give IOUSBMassStorageDriverNub its own IOWorkLoop instead of AppleUSBXHCI's.

    Returns (entries, present, already_patched), where each entry is
    (symbol, va, func_offset, old_insn, new_insn, desc).
    """
    segs, entries = parse_outer_fileset_entries(data)
    msd_fo = entries.get(MSD_BUNDLE_ID)
    if msd_fo is None:
        return [], False, False
    kern_fo = entries.get(KERNEL_BUNDLE_ID)
    if kern_fo is None:
        raise ValueError(f"fileset entry {KERNEL_BUNDLE_ID!r} not found (needed for {WORKLOOP_SYM})")

    _m_va, _m_end, msd_ranges = parse_kext_text_and_symbols(data, msd_fo, MSD_BUNDLE_ID)
    _k_va, _k_end, kern_ranges = parse_kext_text_and_symbols(data, kern_fo, KERNEL_BUNDLE_ID)
    if MSD_START_SYM not in msd_ranges:
        raise ValueError(f"required symbol {MSD_START_SYM!r} not found in {MSD_BUNDLE_ID}")
    if WORKLOOP_SYM not in kern_ranges:
        raise ValueError(f"required symbol {WORKLOOP_SYM!r} not found in {KERNEL_BUNDLE_ID}")

    start_va, end_va = msd_ranges[MSD_START_SYM]
    workloop_va = kern_ranges[WORKLOOP_SYM][0]
    desc = "blraa x8,x16 -> bl IOWorkLoop::workLoop() (dedicated mass-storage workloop)"

    orig_hits: list[tuple[int, int]] = []
    patched_hits: list[tuple[int, int]] = []
    for va in range(start_va, end_va - 4, 4):
        fo = va_to_fileoff(segs, va)
        if fo + 8 > len(data):
            raise ValueError(f"instruction pair at VA 0x{va:x} (fo 0x{fo:x}) past EOF")
        insn0, insn1 = struct.unpack_from("<II", data, fo)
        if insn1 != MSD_WORKLOOP_STORE_INSN:
            continue
        bl_insn = encode_bl(va, workloop_va)
        if insn0 == MSD_WORKLOOP_CALL_INSN:
            orig_hits.append((va, bl_insn))
        elif insn0 == bl_insn:
            patched_hits.append((va, bl_insn))

    if len(orig_hits) == 1 and len(patched_hits) == 0:
        va, bl_insn = orig_hits[0]
        if not check_only:
            struct.pack_into("<I", data, va_to_fileoff(segs, va), bl_insn)
        return [(MSD_START_SYM, va, va - start_va, MSD_WORKLOOP_CALL_INSN, bl_insn, desc)], True, False

    if len(orig_hits) == 0 and len(patched_hits) == 1:
        va, bl_insn = patched_hits[0]
        if check_only or allow_already_patched:
            return [(MSD_START_SYM, va, va - start_va, MSD_WORKLOOP_CALL_INSN, bl_insn, desc)], True, True
        raise ValueError(
            f"{MSD_START_SYM} dedicated IOWorkLoop site is already patched "
            "(pass --allow-already-patched or --check)"
        )

    raise ValueError(
        f"{MSD_START_SYM} dedicated IOWorkLoop site mismatch: "
        f"found {len(orig_hits)} original and {len(patched_hits)} patched"
    )


def apply_patches(
    data: bytearray, *, check_only: bool = False, allow_already_patched: bool = False
) -> tuple[list[tuple[str, int, int, int, int, str]], bool]:
    """Locate and verify all 11 patch sites; patch unless check_only=True.

    Returns (entries, already_patched), where each entry is
    (symbol, va, func_offset, old_insn, new_insn, desc).
    """
    segs, xhci_fo = parse_outer_fileset(data)
    _text_va, _text_end_va, func_ranges = parse_xhci_text_and_symbols(data, xhci_fo)

    if not PATCH_RULES:
        return [], True
    required_syms = sorted({rule[0] for rule in PATCH_RULES})
    for sym in required_syms:
        if sym not in func_ranges:
            raise ValueError(f"required symbol {sym!r} not found in AppleUSBXHCI __text")

    found_orig: list[tuple[str, int, int, int, int, str]] = []
    found_patched: list[tuple[str, int, int, int, int, str]] = []
    mismatches: list[str] = []

    for sym, old_insn, new_insn, expected_count, desc in PATCH_RULES:
        start_va, end_va = func_ranges[sym]
        if (end_va - start_va) % 4 != 0:
            raise ValueError(f"function {sym!r} size {end_va - start_va} is not 4-byte aligned")

        orig_hits: list[int] = []
        patched_hits: list[int] = []
        for va in range(start_va, end_va, 4):
            fo = va_to_fileoff(segs, va)
            if fo + 4 > len(data):
                raise ValueError(f"instruction at VA 0x{va:x} (fo 0x{fo:x}) past EOF")
            insn = struct.unpack_from("<I", data, fo)[0]
            if insn == old_insn:
                orig_hits.append(va)
            elif insn == new_insn:
                patched_hits.append(va)

        if len(orig_hits) == expected_count:
            for va in orig_hits:
                found_orig.append((sym, va, va - start_va, old_insn, new_insn, desc))
        elif len(orig_hits) == 0 and len(patched_hits) >= expected_count:
            for va in patched_hits[:expected_count]:
                found_patched.append((sym, va, va - start_va, old_insn, new_insn, desc))
        else:
            mismatches.append(
                f"{sym} ({desc}): expected {expected_count} original (0x{old_insn:08x}), "
                f"found {len(orig_hits)} original and {len(patched_hits)} patched (0x{new_insn:08x})"
            )

    if mismatches:
        raise ValueError("patch site verification failed:\n  " + "\n  ".join(mismatches))

    if found_orig and found_patched:
        raise ValueError(
            f"mixed patch state: {len(found_orig)} original and {len(found_patched)} already patched"
        )

    if len(found_patched) == TOTAL_EXPECTED:
        if check_only or allow_already_patched:
            return found_patched, True
        raise ValueError(
            f"all {TOTAL_EXPECTED}/{TOTAL_EXPECTED} sites are already patched "
            "(pass --allow-already-patched or --check)"
        )

    if len(found_orig) != TOTAL_EXPECTED:
        raise ValueError(f"expected {TOTAL_EXPECTED} patch sites, matched {len(found_orig)}")

    if not check_only:
        for _sym, va, _foff, _old_insn, new_insn, _desc in found_orig:
            fo = va_to_fileoff(segs, va)
            struct.pack_into("<I", data, fo, new_insn)

    return found_orig, False


def find_prelink_info_section(data: bytes | bytearray) -> tuple[int, int] | None:
    """Return (fileoff, size) for outer __PRELINK_INFO.__info, or None if absent."""
    if len(data) < 32:
        raise ValueError("file too small to be a 64-bit Mach-O")
    magic, _cputype, _cpusubtype, filetype, ncmds, sizeofcmds, _flags, _res = struct.unpack_from(
        "<IIIIIIII", data, 0
    )
    if magic != MH_MAGIC_64 or filetype != MH_FILESET:
        raise ValueError("expected ARM64 MH_FILESET Mach-O")
    if 32 + sizeofcmds > len(data):
        raise ValueError("outer load commands extend past end of file")

    off = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmd == LC_SEGMENT_64 and cmdsize >= 72:
            segname, _va, _vs, _fo, _fs, _maxp, _initp, nsects, _fl = struct.unpack_from(
                "<16sQQQQIIII", data, off + 8
            )
            if segname.rstrip(b"\0") == b"__PRELINK_INFO":
                soff = off + 72
                for _ in range(nsects):
                    if soff + 80 > off + cmdsize:
                        raise ValueError("truncated __PRELINK_INFO section header")
                    sectname, _sname, _sva, ssz, sfo = struct.unpack_from("<16s16sQQI", data, soff)
                    if sectname.rstrip(b"\0") == b"__info":
                        if sfo + ssz > len(data):
                            raise ValueError("__PRELINK_INFO.__info extends past EOF")
                        return sfo, ssz
                    soff += 80
        off += cmdsize
    return None


def apply_prelink_hid_patches(
    data: bytearray, *, check_only: bool = False, allow_already_patched: bool = False
) -> tuple[list[tuple[str, str]], bool, bool]:
    """Inject in-kernel USB HID personalities into __PRELINK_INFO.__info if present.

    Returns (entries[(bundle_id, personality_name)], present, already_patched).
    """
    loc = find_prelink_info_section(data)
    if loc is None:
        return [], False, False

    prelink_fo, prelink_sz = loc
    raw = bytes(data[prelink_fo : prelink_fo + prelink_sz])
    nul = raw.find(b"\0")
    xml_bytes = raw[:nul] if nul != -1 else raw
    pl = plistlib.loads(xml_bytes)
    items = pl.get("_PrelinkInfoDictionary")
    if not isinstance(items, list):
        raise ValueError("__PRELINK_INFO.__info missing _PrelinkInfoDictionary list")

    by_bid = {d.get("CFBundleIdentifier"): d for d in items if isinstance(d, dict)}
    need_patch: list[tuple[str, str]] = []
    already: list[tuple[str, str]] = []

    for bid, pname, pdict in PRELINK_HID_PERSONALITIES:
        entry = by_bid.get(bid)
        if entry is None:
            raise ValueError(f"__PRELINK_INFO.__info missing bundle {bid!r}")
        pers = entry.setdefault("IOKitPersonalities", {})
        if not isinstance(pers, dict):
            raise ValueError(f"bundle {bid!r} IOKitPersonalities is not a dict")
        if pers.get(pname) == pdict:
            already.append((bid, pname))
        else:
            pers[pname] = pdict
            need_patch.append((bid, pname))

    if not need_patch:
        if check_only or allow_already_patched:
            return already, True, True
        raise ValueError(
            f"all {len(already)}/{len(PRELINK_HID_PERSONALITIES)} __PRELINK_INFO USB HID "
            "personalities are already patched (pass --allow-already-patched or --check)"
        )

    if already and need_patch and not allow_already_patched:
        raise ValueError(
            f"mixed __PRELINK_INFO USB HID state: {len(need_patch)} pending and {len(already)} already patched"
        )

    new_xml = plistlib.dumps(pl, fmt=plistlib.FMT_XML)
    if len(new_xml) + 1 > prelink_sz:
        raise ValueError(
            f"updated __PRELINK_INFO.__info ({len(new_xml) + 1} bytes) exceeds section size {prelink_sz}"
        )

    if not check_only:
        data[prelink_fo : prelink_fo + prelink_sz] = new_xml + b"\x00" * (prelink_sz - len(new_xml))

    return need_patch, True, False


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("input", type=Path, help="Input fileset kernel.macho")
    ap.add_argument("output", type=Path, nargs="?", help="Output kernel.macho (omit with --in-place or --check)")
    ap.add_argument("--in-place", action="store_true", help="Modify input file in place")
    ap.add_argument("--check", action="store_true", help="Verify patch sites without modifying the file")
    ap.add_argument(
        "--allow-already-patched",
        action="store_true",
        help="Succeed without rewriting if all sites and personalities are already patched",
    )
    args = ap.parse_args(argv)

    if args.check:
        if args.output is not None or args.in_place:
            ap.error("--check cannot be combined with output or --in-place")
        out_path = None
    elif args.in_place:
        if args.output is not None:
            ap.error("cannot pass both output path and --in-place")
        out_path = args.input
    else:
        if args.output is None:
            ap.error("specify an output path, --in-place, or --check")
        out_path = args.output

    buf = bytearray(args.input.read_bytes())
    try:
        entries, trb_already_patched = apply_patches(
            buf,
            check_only=args.check,
            allow_already_patched=args.allow_already_patched or args.check,
        )
        msd_entries, msd_present, msd_already_patched = apply_msd_workloop_patch(
            buf,
            check_only=args.check,
            allow_already_patched=args.allow_already_patched or args.check,
        )
        hid_entries, hid_present, hid_already_patched = apply_prelink_hid_patches(
            buf,
            check_only=args.check,
            allow_already_patched=args.allow_already_patched or args.check,
        )
        if not args.check and not args.allow_already_patched:
            if (
                trb_already_patched
                and (not msd_present or msd_already_patched)
                and (not hid_present or hid_already_patched)
            ):
                raise ValueError(
                    "all patch sites and __PRELINK_INFO USB HID personalities are already patched "
                    "(pass --allow-already-patched or --check)"
                )
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    action = "already-patched" if trb_already_patched else ("would-patch" if args.check else "patched")
    for sym, va, foff, old_insn, new_insn, desc in entries:
        print(f"{action}: 0x{va:x} ({sym}+0x{foff:x}) 0x{old_insn:08x} -> 0x{new_insn:08x}  [{desc}]")
    print(f"summary: {len(entries)}/{TOTAL_EXPECTED} sites ({action})")

    if msd_present:
        msd_action = "already-patched" if msd_already_patched else ("would-patch" if args.check else "patched")
        for sym, va, foff, old_insn, new_insn, desc in msd_entries:
            print(f"{msd_action}: 0x{va:x} ({sym}+0x{foff:x}) 0x{old_insn:08x} -> 0x{new_insn:08x}  [{desc}]")
        print(f"summary: {len(msd_entries)}/1 MSD workloop sites ({msd_action})")

    if hid_present:
        hid_action = "already-patched" if hid_already_patched else ("would-patch" if args.check else "patched")
        for bid, pname in hid_entries:
            print(f"{hid_action}: __PRELINK_INFO {bid} -> {pname!r}")
        print(f"summary: {len(hid_entries)}/{len(PRELINK_HID_PERSONALITIES)} USB HID personalities ({hid_action})")

    wrote = (
        (not trb_already_patched)
        or (msd_present and not msd_already_patched)
        or (hid_present and not hid_already_patched)
    )
    if out_path is not None and wrote:
        if out_path == args.input:
            tmp_path = out_path.with_name(f".{out_path.name}.tmp.{os.getpid()}")
            tmp_path.write_bytes(buf)
            os.replace(tmp_path, out_path)
        else:
            out_path.parent.mkdir(parents=True, exist_ok=True)
            out_path.write_bytes(buf)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())