#!/usr/bin/env python3
"""Generate the pipa hardware Apple-format Device Tree (ADT) for iPadOS 17 or macOS 27.

Hardware values are verified against Linux mainline sm8250.dtsi and Xiaomi Pad 6 (pipa):
  - GICv3 distributor 0x17a00000/0x10000, redistributor 0x17a60000/0x100000
    for eight cores, stride 0x20000; arm-io child offsets under 0x17000000
  - Hardware CPU timebase 19200000 Hz (Qualcomm SM8250 architectural counter CNTFRQ_EL0).
    For macOS 27 (--macos-identity), this stays at the real hardware 19.2 MHz rate while
    kernel_args passes timebase-hz=24000000 so UniXNU's macos-droidvm-k27-parity.patch
    scales ticks by exact 5/4 (24 MHz / 19.2 MHz) for macOS userspace/CoreAudio/Swift.
  - Cores 0x000..0x300 Kryo 585 Silver (Cortex-A55, cluster-type E), 0x400..0x700 Kryo 585
    Gold/Prime (Cortex-A77, cluster-type P), numbered in Affinity1 (sm8250.dtsi)
  - DRAM base 0x80000000; size is passed in from board.toml.
"""
from pathlib import Path
import argparse
import os
import re
import struct
import uuid
import zlib

ROOT = Path(__file__).resolve().parents[1]

DRAM_BASE = 0x80000000
ARMIO_BASE = 0x17000000          # APSS peripheral block containing the GIC
ARMIO_SIZE = 0x08000000
GIC_DIST = 0x17a00000
GIC_DIST_SIZE = 0x10000
GIC_REDIST = 0x17a60000
GIC_REDIST_SIZE = 0x100000
GIC_REDIST_STRIDE = 0x20000      # GICv3 without virtual LPIs: two 64 KiB frames per core
TIMEBASE = 19200000              # Real SM8250 CNTFRQ_EL0 (19.2 MHz); macOS 27 scales via timebase-hz=24000000
LITTLE_CORES = 4                 # Affinity1 0..3 are the Cortex-A55 cluster
MACOS27_DEFAULT_BOOT_UUID = '84581E99-85BE-4957-AC53-2947E887B3E4'


def node(name, properties=(), children=()):
    properties = [('name', name.encode() + b'\0'), *properties]
    result = struct.pack('<II', len(properties), len(children))
    for key, data in properties:
        if len(key.encode()) > 31:
            raise ValueError(f'ADT property name exceeds 31 bytes: {key}')
        result += struct.pack('<32sI', key.encode(), len(data))
        result += data + bytes(-len(data) % 4)
    return result + b''.join(children)


def empty_nvram_proxy():
    """A fresh volatile CHRP bank for upstream IODTNVRAM, with no controller."""
    def header(name, size):
        raw = bytearray(struct.pack('<BBH12s', 0x70, 0, size // 16, name))
        checksum = sum(raw)
        while checksum > 255:
            checksum = (checksum & 255) + (checksum >> 8)
        raw[1] = checksum
        return raw

    image = bytearray(8192)
    image[:16] = header(b'nvram', 32)
    image[32:48] = header(b'common', 16 + 2048)
    free_at = 32 + 16 + 2048
    image[free_at:free_at + 16] = header(b'free', len(image) - free_at)
    struct.pack_into('<I', image, 16, zlib.adler32(image[20:]))
    return [('nvram-bank-size', struct.pack('<I', len(image))),
            ('nvram-bank-count', struct.pack('<I', 1)),
            ('nvram-current-bank', struct.pack('<I', 0)),
            ('nvram-proxy-data', bytes(image))]


def macos_product_properties():
    """Mac17,11 product properties matching UniXNU profiles/os/macos-27.3-26C5035r/profile.toml."""
    return [
        ('product-name', b'MacBook Pro (14-inch PROLED XDR Display)\0'),
        ('product-description', b'MacBook Pro (14-inch PROLED XDR Display)\0'),
        ('model', b'xiaomi,pipa\0'),
        ('fdr-product-type', b'Mac17,11\0'),
        ('sub-product-type', b'Mac17,11\0'),
        ('unique-model', b'K114cAP\0'),
        ('partition-style', b'macOS\0'),
        ('compatible-device-fallback', b'Mac17,7\0'),
        ('compatible-app-variant', b'MacFamily20,1\0'),
        ('app-macho-architecture', b'arm64\0'),
        ('artwork-device-idiom', b'mac\0'),
        ('artwork-display-gamut', b'Rec2020\0'),
        ('ideal-screen-colorspace', b'P3A\0'),
        ('artwork-dynamic-displaymode', b'0\0'),
        ('framebuffer-identifier', b'0\0'),
        ('chrome-identifier', b'0\0'),
        ('graphics-featureset-class', b'APPLE10\0'),
        ('graphics-featureset-fallbacks', b'APPLE9:APPLE8:APPLE7:APPLE6:APPLE5:APPLE4:APPLE3:APPLE3v1:APPLE2:APPLE1:GLES2,0\0'),
        ('mobiledevice-min-ver', b'1857\0'),
        ('udid-version', struct.pack('<I', 2)),
        ('artwork-scale-factor', struct.pack('<I', 2)),
        ('artwork-device-subtype', struct.pack('<I', 1986)),
        ('allow-32bit-apps', struct.pack('<I', 1)),
        ('oled-display', struct.pack('<I', 1)),
        ('has-round-cornered-mac-display', struct.pack('<I', 1)),
        ('partially-occluded-display', struct.pack('<I', 1)),
        ('supports-burnin-mitigation', struct.pack('<I', 1)),
        ('display-mirroring', struct.pack('<I', 1)),
        ('sandman-support', struct.pack('<I', 1)),
        ('lockdown-certtype', struct.pack('<I', 1)),
        ('has-virtualization', struct.pack('<I', 1)),
        ('upgradeable-memory', struct.pack('<I', 0)),
        ('single-stage-boot', struct.pack('<I', 1)),
        ('dual-iboot-support', struct.pack('<I', 1)),
        ('atomic-firmware-update-support', struct.pack('<I', 1)),
        ('ptp-large-files', struct.pack('<I', 1)),
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path,
                        default=ROOT / 'build/pipa/boot/kernel.macho.adt')
    parser.add_argument('--dram-size', type=lambda value: int(value, 0), required=True,
                        help='Actual observed DRAM size, e.g. 0x980000000')
    parser.add_argument('--owned-memory-size', type=lambda value: int(value, 0), default=None,
                        help='Explicit DarwinBoot contiguous window request, 256 MiB..8 GiB in 2 MiB steps')
    parser.add_argument('--owned-memory-excluded-ranges', type=int, default=0,
                        help='Reserve darwinboot-memory-excluded slots (1..4096) for xnu-12377 / macOS 27')
    parser.add_argument('--owned-memory-outside-ranges', type=int, default=0,
                        help='Reserve darwinboot-memory-outside slots (1..64) for adopting outside DRAM banks')
    parser.add_argument('--loader-inputs', action='store_true',
                        help='Reserve darwinboot-loader-inputs (64 bytes) for kern.boot_payload_memory')
    parser.add_argument('--root-match-volume-uuid', default=None,
                        help='/chosen/root-matching: select the root by the UUID of an IOMedia')
    parser.add_argument('--unique-chip-id', type=lambda value: int(value, 16), default=None,
                        help='/chosen/unique-chip-id (8 bytes) and --chip-id (4 bytes) seed XNU IOPlatformUUID')
    parser.add_argument('--chip-id', type=lambda value: int(value, 16), default=None)
    identity = parser.add_mutually_exclusive_group()
    identity.add_argument('--ipad-identity', action='store_true',
                          help='Emit iPad7,1 (J120) identity for iPadOS 17.7.11')
    identity.add_argument('--ipad27-identity', action='store_true',
                          help='Emit iPad17,3 (J820AP) identity and 256-byte seed for iPadOS 27.0.1 / 26.5.2')
    identity.add_argument('--macos-identity', action='store_true',
                          help='Emit Mac17,11 (K114cAP) identity, /chosen/asmb boot policy, and 256-byte seed for macOS 27.3')
    parser.add_argument('--cpu-regs', default='0,0x100,0x200,0x300,0x400,0x500,0x600,0x700',
                        help='Comma-separated CPU MPIDR affinity values (boot CPU 0 first; SM8250: 0x000..0x700)')
    parser.add_argument('--psci-method', choices=['smc', 'hvc'], default='smc',
                        help='/psci method used by secondary-CPU start (sm8250.dtsi declares smc)')
    parser.add_argument('--packed-data-ramdisk', action='store_true',
                        help='Hand off validated DBRDISK1 bytes to the native sparse block driver')
    parser.add_argument('--data-ramdisk', action='store_true',
                        help='/chosen/memory-map RAMDisk placeholder')
    parser.add_argument('--persistent-data', action='store_true',
                        help='Omit /chosen/ephemeral-storage when Data is persisted on userdata')
    parser.add_argument('--trust-cache', action='store_true', help='Zeroed TrustCache sidecar handoff placeholder')
    parser.add_argument('--gpu-addon', action='store_true', help='Zeroed GpuAddon sidecar handoff placeholder')
    parser.add_argument('--root-policies', action='store_true', help='Zeroed RootPolicies sidecar handoff placeholder')
    parser.add_argument('--text-fixup', action='append', default=[],
                        help='Signed-text fixup entry for /chosen/text-fixups (repeatable)')
    parser.add_argument('--wlan-node', action='store_true',
                        help='Publish /arm-io/wlan node for macOS/iPadOS wifid matching')
    args = parser.parse_args()

    if (args.unique_chip_id is None) != (args.chip_id is None):
        parser.error('--unique-chip-id and --chip-id must be supplied together')
    if args.unique_chip_id is not None and not (0 < args.unique_chip_id < 1 << 64 and 0 < args.chip_id < 1 << 32):
        parser.error('--unique-chip-id must fit 8 bytes and --chip-id 4 bytes, both nonzero')
    if args.owned_memory_size is not None and (
            not 0x10000000 <= args.owned_memory_size <= 0x200000000
            or args.owned_memory_size % 0x200000):
        parser.error('Owned memory must be 256 MiB to 8 GiB, aligned to 2 MiB')
    if args.owned_memory_excluded_ranges and not 1 <= args.owned_memory_excluded_ranges <= 4096:
        parser.error('--owned-memory-excluded-ranges must be 1..4096')
    if args.owned_memory_outside_ranges and not 1 <= args.owned_memory_outside_ranges <= 64:
        parser.error('--owned-memory-outside-ranges must be 1..64')
    for fixup in args.text_fixup:
        if not re.fullmatch(r'[A-Za-z0-9_.\-]{1,63},[0-9a-fA-F]{1,16},(?:[0-9a-fA-F]{2}){1,16},(?:[0-9a-fA-F]{2}){1,16}', fixup) or len(fixup) >= 160:
            parser.error(f'malformed --text-fixup: {fixup}')

    try:
        cpu_regs = [int(value, 0) for value in args.cpu_regs.split(',')]
    except ValueError:
        parser.error('--cpu-regs must be integers')
    if (not cpu_regs or cpu_regs[0] != 0 or len(set(cpu_regs)) != len(cpu_regs) or len(cpu_regs) > 8
            or any(reg < 0 or reg > 0x700 or reg & 0xff for reg in cpu_regs)):
        parser.error('--cpu-regs: up to eight distinct Affinity1-numbered cores 0x000..0x700, boot CPU 0 first')

    is_xnu12377 = args.macos_identity or args.ipad27_identity
    cpus = [node('cpu%d' % index, [
        ('state', b'running\0' if index == 0 else b'waiting\0'),
        ('reg', struct.pack('<I', reg)),
        ('device_type', b'cpu\0'),
        ('compatible', b'arm,cortex-a55\0' if reg >> 8 < LITTLE_CORES else b'arm,cortex-a77\0'),
        ('cluster-type', struct.pack('<I', ord('E' if reg >> 8 < LITTLE_CORES else 'P')) if is_xnu12377
         else (b'E\0' if reg >> 8 < LITTLE_CORES else b'P\0')),
        ('timebase-frequency', struct.pack('<I', TIMEBASE)),
    ]) for index, reg in enumerate(cpu_regs)]

    if args.macos_identity:
        root_props = [
            ('model', b'Mac17,11\0'),
            ('target-type', b'K114c\0'),
            ('target-sub-type', b'K114cAP\0'),
            ('manufacturer', b'Apple Inc.\0'),
            ('secure-root-prefix', b'md\0'),
            ('compatible', b'K114cAP\0xiaomi,pipa\0qcom,sm8250\0'),
            ('#address-cells', struct.pack('<I', 2)),
            ('#size-cells', struct.pack('<I', 2)),
        ]
    elif args.ipad27_identity:
        root_props = [
            ('model', b'iPad17,3\0'),
            ('target-type', b'J820\0'),
            ('compatible', b'J820AP\0xiaomi,pipa\0qcom,sm8250\0'),
            ('#address-cells', struct.pack('<I', 2)),
            ('#size-cells', struct.pack('<I', 2)),
        ]
    elif args.ipad_identity:
        root_props = [
            ('model', b'iPad7,1\0'),
            ('target-type', b'J120\0'),
            ('compatible', b'J120AP\0xiaomi,pipa\0qcom,sm8250\0'),
            ('#address-cells', struct.pack('<I', 2)),
            ('#size-cells', struct.pack('<I', 2)),
        ]
    else:
        root_props = [
            ('model', b'pipa-first-boot\0'),
            ('compatible', b'xiaomi,pipa\0qcom,sm8250\0'),
            ('#address-cells', struct.pack('<I', 2)),
            ('#size-cells', struct.pack('<I', 2)),
        ]

    # xnu-12377 (macOS 27 / iPadOS 27 / iPadOS 26) requires 256 bytes of random-seed; xnu-10063 reads 64.
    seed_bytes = 256 if is_xnu12377 else 64
    boot_uuid = (str(uuid.UUID(args.root_match_volume_uuid)).upper()
                 if args.root_match_volume_uuid else MACOS27_DEFAULT_BOOT_UUID)

    chosen_props = [
        ('random-seed', os.urandom(seed_bytes)),
        ('kernel-ctrr-to-be-enabled', struct.pack('<I', 0)),
        *([('unique-chip-id', struct.pack('<Q', args.unique_chip_id)),
           ('chip-id', struct.pack('<I', args.chip_id))] if args.unique_chip_id is not None else []),
        ('osenvironment', b'main\0'),
        ('crypto-hash-method', b'sha2-384\0'),
        *([('cryptex1-certificate-format', b'x509\0'),
           ('boot-uuid', boot_uuid.encode() + b'\0'),
           ('apfs-preboot-uuid', boot_uuid.encode() + b'\0'),
           ('board-id', struct.pack('<I', 4)),
           ('security-domain', struct.pack('<I', 1))] if args.macos_identity else []),
        *([('board-id', struct.pack('<I', 12)),
           ('security-domain', struct.pack('<I', 1))] if args.ipad27_identity else []),
        *([('certificate-production-status', struct.pack('<I', 0)),
           ('effective-production-status-ap', struct.pack('<I', 0)),
           ('certificate-security-mode', struct.pack('<I', 1)),
           ('effective-security-mode-sep', struct.pack('<I', 1))]
          if (args.ipad_identity or is_xnu12377) else []),
        *([('ephemeral-storage', struct.pack('<I', 1))]
          if ((args.data_ramdisk or args.packed_data_ramdisk) and not args.persistent_data) else []),
        *([('darwinboot-memory-size', struct.pack('<Q', args.owned_memory_size))]
          if args.owned_memory_size else []),
        *([('darwinboot-memory-excluded', bytes(16 * args.owned_memory_excluded_ranges))]
          if args.owned_memory_excluded_ranges else []),
        *([('darwinboot-loader-inputs', bytes(64))] if args.loader_inputs else []),
        *([('darwinboot-memory-outside', bytes(16 * args.owned_memory_outside_ranges))]
          if args.owned_memory_outside_ranges else []),
        ('dram-base', struct.pack('<Q', DRAM_BASE)),
        ('dram-size', struct.pack('<Q', args.dram_size)),
        *([('root-matching', ('<dict><key>IOProviderClass</key><string>IOMedia</string>'
                              '<key>IOPropertyMatch</key><dict><key>UUID</key><string>' +
                              str(uuid.UUID(args.root_match_volume_uuid)).upper() +
                              '</string></dict></dict>\0').encode())]
          if args.root_match_volume_uuid else []),
        *([('text-fixups', b''.join(item.encode() + b'\0' for item in args.text_fixup))]
          if args.text_fixup else []),
        ('amfi-only-platform-code', struct.pack('<I', 1)),
        *empty_nvram_proxy(),
    ]

    memory_map = (
        [('PackedRAMDisk' if args.packed_data_ramdisk else 'RAMDisk', bytes(16))]
        if (args.data_ramdisk or args.packed_data_ramdisk) else []
    )
    if args.trust_cache:
        memory_map.append(('TrustCache', bytes(16)))
    if args.gpu_addon:
        memory_map.append(('GpuAddon', bytes(16)))
    if args.root_policies:
        memory_map.append(('RootPolicies', bytes(16)))

    chosen_children = [node('memory-map', memory_map), node('manifest-properties')]
    if args.macos_identity:
        # Local boot policy (kern_csr.c): lp-sip0 keeps SIP on; lp-sip1 sets CSR_ALLOW_UNAUTHENTICATED_ROOT.
        chosen_children.append(node('asmb', [
            ('lp-sip0', struct.pack('<Q', 0)),
            ('lp-sip1', struct.pack('<I', 1)),
        ]))

    if args.macos_identity:
        product_props = macos_product_properties()
    elif args.ipad27_identity:
        product_props = [
            ('product-name', b'iPad Pro (13-inch)\0'),
            ('model', b'xiaomi,pipa\0'),
            ('product-description', b'iPad Pro (13-inch)\0'),
            ('artwork-device-idiom', b'pad\0'),
            ('artwork-scale-factor', struct.pack('<I', 2)),
            ('artwork-display-gamut', b'P3\0'),
            ('thin-bezel', struct.pack('<I', 1)),
        ]
    elif args.ipad_identity:
        product_props = [
            ('product-name', b'iPad Pro (12.9-inch) (2nd generation)\0'),
            ('model', b'xiaomi,pipa\0'),
            ('product-description', b'iPad Pro (12.9-inch) (2nd generation)\0'),
            ('artwork-device-idiom', b'pad\0'),
            ('artwork-device-subtype', struct.pack('<I', 2732)),
            ('artwork-scale-factor', struct.pack('<I', 2)),
            ('artwork-display-gamut', b'P3\0'),
            ('compatible-device-fallback', b'iPad6,7\0'),
            ('thin-bezel', struct.pack('<I', 1)),
        ]
    else:
        product_props = [('product-name', b'Xiaomi Pad 6\0'), ('model', b'xiaomi,pipa\0')]

    armio_children = [
        node('intc', [
            ('compatible', b'arm,gic-v3\0'),
            ('reg', struct.pack('<4Q',
                                GIC_DIST - ARMIO_BASE, GIC_DIST_SIZE,
                                GIC_REDIST - ARMIO_BASE, GIC_REDIST_SIZE)),
            ('redistributor-stride', struct.pack('<Q', GIC_REDIST_STRIDE)),
        ]),
        node('ufshc', [('compatible', b'qcom,sm8250-ufshc\0')]),
    ]
    if args.wlan_node:
        armio_children.append(node('wlan', [('compatible', b'qcom,qca6390-wlan\0')]))

    tree = node('device-tree', root_props, [
        node('chosen', chosen_props, chosen_children),
        node('cpus', children=cpus),
        *([node('psci', [('compatible', b'arm,psci-1.0\0'),
                         ('method', args.psci_method.encode() + b'\0')])] if len(cpus) > 1 else []),
        node('defaults', [('sleep-disabled', struct.pack('<I', 1))]),
        node('options', []),
        *([node('buttons', [('compatible', b'buttons\0'),
                            ('device_type', b'buttons\0'),
                            ('button-names', b'hold\0voldown\0volup\0'),
                            ('home-button-type', struct.pack('<I', 2))])] if (args.ipad_identity or args.ipad27_identity) else []),
        node('product', product_props),
        node('arm-io', [
            ('device_type', b'arm-io\0'),
            ('#address-cells', struct.pack('<I', 2)),
            ('#size-cells', struct.pack('<I', 2)),
            ('ranges', struct.pack('<QQQ', 0, ARMIO_BASE, ARMIO_SIZE)),
        ], armio_children),
    ])
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(tree)
    mode = ('macos-27' if args.macos_identity else
            'ipados-27' if args.ipad27_identity else
            'ipados-17' if args.ipad_identity else 'minimal')
    print(f'pipa ADT ({mode}): {len(tree)} bytes, dram {args.dram_size:#x}, cpus {len(cpus)}, hw_timebase {TIMEBASE}')


if __name__ == '__main__':
    main()
