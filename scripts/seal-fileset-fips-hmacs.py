#!/usr/bin/env python3
"""Re-seal 32-byte __fips_hmacs sections across all MH_FILESET members after Tier 1 SW-PAC rewriting.

Apple's prelinked com.apple.kec.corecrypto kext verifies HMAC-SHA256(key=b'\\x00', __TEXT_EXEC/__text)
against its 32-byte __TEXT/__fips_hmacs section during fipspost_post_integrity(). When Tier 1
SW-PAC (scripts/rewrite-arm64e-pac.py) rewrites arm64e PAC instructions inside com.apple.kec.corecrypto,
this script updates __fips_hmacs to match the rewritten __text so FIPSPOST integrity passes.
"""
import argparse
import hmac
import struct
from pathlib import Path


def seal_fileset_fips_hmacs(path: Path, dry_run: bool = False) -> list[dict]:
    data = bytearray(path.read_bytes())
    magic, cpu, top_sub, kind, ncmds = struct.unpack_from('<5I', data, 0)
    if (magic, cpu, kind) != (0xfeedfacf, 0x100000c, 12):
        raise SystemExit(f'{path}: expected ARM64 MH_FILESET (filetype 12), got {magic:#x}/{cpu:#x}/{kind}')

    results = []
    off = 32
    for _ in range(ncmds):
        cmd, clen = struct.unpack_from('<II', data, off)
        if cmd == 0x80000035:  # LC_FILESET_ENTRY
            _, hdr, nameoff = struct.unpack_from('<2QI', data, off + 8)
            name = data[off + nameoff:off + clen].split(b'\0', 1)[0].decode('utf-8', errors='replace')
            # Ensure com.apple.kernel member cpusubtype matches outer MH_FILESET header (DarwinBoot.c:257).
            if name == 'com.apple.kernel':
                cur_sub = struct.unpack_from('<I', data, hdr + 8)[0]
                if cur_sub != top_sub:
                    if not dry_run:
                        struct.pack_into('<I', data, hdr + 8, top_sub)
                    results.append({'member': name, 'action': 'cpusubtype', 'old': hex(cur_sub), 'new': hex(top_sub)})
            # Scan member's segments/sections for __text + 32-byte __fips_hmacs.
            m_ncmds = struct.unpack_from('<I', data, hdr + 16)[0]
            moff = hdr + 32
            text_sec = None
            hmac_off = None
            for _ in range(m_ncmds):
                mcmd, mlen = struct.unpack_from('<II', data, moff)
                if mcmd == 0x19:  # LC_SEGMENT_64
                    nsects = struct.unpack_from('<I', data, moff + 64)[0]
                    for i in range(nsects):
                        so = moff + 72 + i * 80
                        sn, sgn, _, sz, foff = struct.unpack_from('<16s16sQQI', data, so)
                        sn = sn.rstrip(b'\0')
                        sgn = sgn.rstrip(b'\0')
                        if sn == b'__text' and sgn in (b'__TEXT', b'__TEXT_EXEC') and text_sec is None:
                            text_sec = (foff, sz)
                        elif sn == b'__fips_hmacs' and sz == 32:
                            hmac_off = foff
                moff += mlen
            if text_sec is not None and hmac_off is not None and name != 'com.apple.kernel':
                old_mac = bytes(data[hmac_off:hmac_off + 32])
                new_mac = hmac.digest(b'\0', data[text_sec[0]:text_sec[0] + text_sec[1]], 'sha256')
                changed = (old_mac != new_mac)
                if changed and not dry_run:
                    data[hmac_off:hmac_off + 32] = new_mac
                results.append({
                    'member': name,
                    'action': 'fips_hmac',
                    'hmac_offset': hex(hmac_off),
                    'text_offset': hex(text_sec[0]),
                    'text_size': text_sec[1],
                    'old_hmac': old_mac.hex().upper(),
                    'new_hmac': new_mac.hex().upper(),
                    'changed': changed,
                })
        off += clen

    if not dry_run and any(r.get('changed') or r.get('action') == 'cpusubtype' for r in results):
        path.write_bytes(data)
    return results


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('kernel', type=Path, help='MH_FILESET kernel Mach-O to seal in place')
    ap.add_argument('--dry-run', action='store_true', help='report changes without modifying the file')
    args = ap.parse_args()
    results = seal_fileset_fips_hmacs(args.kernel, dry_run=args.dry_run)
    for r in results:
        print(r)


if __name__ == '__main__':
    main()
