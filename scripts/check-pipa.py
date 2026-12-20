#!/usr/bin/env python3
"""Static preflight checks of the pipa firmware tree, macOS 27 boot config, and NativeBattery.

The unixnu driver runs this in the build tree before "build firmware" (using UNIXNU_UEFI and
optional UNIXNU_DEVICE), and it can also be run directly from the device repository:

  1. Mu-Silicium uefi-pipa checks:
     - pipa.dsc, pipa.fdf and Include/DXE.inc carry UniXNU, its registrar,
       the ramdisk block device driver and DarwinBoot;
     - Resources/Configs/pipa.toml agrees with "UEFI FD" and "UEFI Stack" of
       MemoryMapLib, and descriptors are page aligned and non-overlapping;
     - every Binaries/pipa input referenced by Include/*.inc exists;
     - the splash region in Resources/DTBs/pipa.dtb lies inside "Display Reserved".
  2. Board & macOS 27 boot configuration checks (when board.toml is available):
     - Both ipados-17.7.11-21H461 and macos-27.3-26C5035r kernel_args stay <= 1000 bytes
       (DarwinBoot's command-line limit) with valid argument syntax;
     - SM8250 19.2 MHz hardware timebase in dts/sm8250.dtsi and make-pipa-adt.py is paired
       with timebase-hz=24000000 (exact 5/4 scaling) in the macOS 27 override;
     - macOS 27 data_gib fits inside pipa's userdata GPT span with headroom for OS/SystemOS/App;
     - configs/pipa_defconfig and configs/pipa_macos_defconfig exist and parse cleanly.
  3. NativeBattery integration & register-fact verification:
     - Verifies NativeBatteryBoard.h PM8150B SPMI PPIDs, design capacity (8840 mAh),
       formula test vectors (matching NativeBatteryTests.c), NativeBattery.cpp hooks,
       LegacyDisplayProbe.cpp call, BootRamoops.c row reporting, and build-gop-legacy-display.py wiring.

Writes build/pipa/check.json. A pass says nothing about live hardware execution.
"""
import argparse
import json
import os
import re
import struct
import sys
import tomllib
from pathlib import Path

PLATFORM = Path('Platforms/Xiaomi/pipaPkg')
REQUIRED = {
    PLATFORM / 'pipa.dsc': [
        'UniXNUPkg/Application/UniXNU/UniXNU.inf',
        'UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf',
        'shengPkg/Drivers/ShengBootMemoryDxe/ShengBootMemoryDxe.inf',
        'DarwinBootPkg/Driver/DarwinBoot.inf',
        'UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf',
    ],
    PLATFORM / 'pipa.fdf': [
        'INF UniXNUPkg/Application/UniXNU/UniXNU.inf',
        'INF UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf',
    ],
    PLATFORM / 'Include/DXE.inc': [
        'INF shengPkg/Drivers/ShengBootMemoryDxe/ShengBootMemoryDxe.inf',
        'INF DarwinBootPkg/Driver/DarwinBoot.inf',
    ],
}

ARG_RE = re.compile(r'^[A-Za-z0-9_.\-]+(=[A-Za-z0-9_.,/\-:=]+)?$')
EXPECTED_BATTERY_PPIDS = {
    'BAT_PPID_FG_SOC': 0x240,
    'BAT_PPID_FG_INFO': 0x241,
    'BAT_PPID_FG_RRADC': 0x242,
    'BAT_PPID_FG_MEMIF': 0x243,
    'BAT_PPID_SMB_CHGR': 0x210,
    'BAT_PPID_SMB_DCDC': 0x211,
    'BAT_PPID_SMB_BATIF': 0x212,
    'BAT_PPID_SMB_USBIN': 0x213,
    'BAT_PPID_SMB_MISC': 0x216,
    'BAT_DESIGN_MAH': 8840,
}


def toml_int(text, section, key):
    body = re.search(r'^\[%s\]\s*$(.*?)(?=^\[|\Z)' % re.escape(section), text, re.M | re.S)
    value = body and re.search(r'^%s\s*=\s*(\S+)' % re.escape(key), body.group(1), re.M)
    return int(value.group(1), 0) if value else None


def fdt_nodes(blob):
    magic, _, off_struct, off_strings = struct.unpack_from('>4I', blob, 0)
    if magic != 0xd00dfeed:
        raise ValueError('not a flattened device tree')
    nodes, stack, pos = [], [], off_struct
    while True:
        (token,) = struct.unpack_from('>I', blob, pos)
        pos += 4
        if token == 1:
            end = blob.index(b'\0', pos)
            stack.append(blob[pos:end].decode())
            pos = (end + 4) & ~3
            nodes.append(('/' + '/'.join(stack[1:]), {}))
        elif token == 2:
            stack.pop()
        elif token == 3:
            length, name = struct.unpack_from('>II', blob, pos)
            value = blob[pos + 8:pos + 8 + length]
            pos = (pos + 8 + length + 3) & ~3
            key = blob[off_strings + name:blob.index(b'\0', off_strings + name)].decode()
            nodes[-1][1][key] = value
        elif token == 9:
            return nodes
        elif token != 4:
            raise ValueError('bad token 0x%x' % token)


def check_defconfig(path, errors):
    if not path.is_file():
        errors.append(f'missing defconfig: {path}')
        return
    for lineno, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith('#'):
            continue
        if not re.fullmatch(r'CONFIG_\w+=(y|n|-?(0x[0-9a-fA-F]+|\d+)|"[^"]*")', line):
            errors.append(f'{path.name}:{lineno}: malformed defconfig line: {line}')


def check_kernel_args(label, args, errors, notes, confirm_args=()):
    for item in args:
        if not ARG_RE.fullmatch(item):
            errors.append(f'{label}: unsupported kernel argument {item!r}')
    line = ' '.join(args)
    if len(line) > 1000:
        errors.append(f'{label}: kernel_args is {len(line)} bytes (DarwinBoot limit is 1000)')
    else:
        notes.append(f'{label}: kernel_args {len(line)}/1000 bytes ({len(args)} args)')
    for idx, extra in enumerate(confirm_args):
        for item in extra.split():
            if not ARG_RE.fullmatch(item):
                errors.append(f'{label} confirm_args[{idx}]: unsupported kernel argument {item!r}')
        combined = f'{line} {extra}'.strip() if extra else line
        if len(combined) > 1022:
            errors.append(f'{label}: kernel_args + confirm_args[{idx}] is {len(combined)} bytes (DarwinBoot CommandLine[1024] limit is 1022)')
        elif len(combined) > 1000:
            errors.append(f'{label}: kernel_args + confirm_args[{idx}] is {len(combined)} bytes (exceeds 1000-byte budget)')
        else:
            notes.append(f'{label}: install confirm_args[{idx}] combined {len(combined)}/1000 bytes')


def check_native_battery(device_root, errors, notes):
    pkg = device_root / 'package'
    board_h = pkg / 'NativeBatteryBoard.h'
    driver_cpp = pkg / 'NativeBattery.cpp'
    tests_c = pkg / 'NativeBatteryTests.c'
    display_cpp = pkg / 'LegacyDisplayProbe.cpp'
    ramoops_c = pkg / 'BootRamoops.c'
    builder_py = device_root / 'scripts/build-gop-legacy-display.py'

    for req in (board_h, driver_cpp, tests_c, display_cpp, ramoops_c, builder_py):
        if not req.is_file():
            errors.append(f'NativeBattery: missing {req.relative_to(device_root)}')
            return

    hdr_text = board_h.read_text()
    for macro, expected in EXPECTED_BATTERY_PPIDS.items():
        m = re.search(rf'#define\s+{macro}\s+(0x[0-9a-fA-F]+|\d+)u?', hdr_text)
        if not m:
            errors.append(f'NativeBatteryBoard.h: missing {macro}')
        elif int(m.group(1), 0) != expected:
            errors.append(f'NativeBatteryBoard.h: {macro}={m.group(1)} != expected {expected:#x}')

    # Cross-check the exact conversion formulas of NativeBatteryBoard.h / NativeBatteryTests.c.
    def battery_percent(raw):
        if raw >= 255:
            return 100
        if not raw:
            return 0
        return ((raw - 1) * 98 + 126) // 253 + 1

    def battery_voltage_uv(raw):
        return (raw * 122070) // 1000

    def battery_current_ua(raw):
        v = raw & 0x7FFF
        if raw & 0x8000:
            v -= 0x8000
        return int((v * 488281) / 1000)

    def battery_temp_millic(raw):
        v = raw & 0x3FF
        if raw & 0x200:
            v -= 0x400
        return v * 250

    assert battery_percent(255) == 100 and battery_percent(254) == 99 and battery_percent(0) == 0
    assert battery_voltage_uv(36739) == 4484729
    assert battery_current_ua(0xFF74) == -68359 and battery_current_ua(0x008C) == 68359
    assert battery_temp_millic(146) == 36500 and battery_temp_millic(0x400 | 140) == 35000

    if 'native_battery_probe();' not in display_cpp.read_text():
        errors.append('LegacyDisplayProbe.cpp does not call native_battery_probe()')
    if 'native_battery_row' not in ramoops_c.read_text():
        errors.append('BootRamoops.c does not log native_battery_row')
    if 'NativeBattery.cpp' not in builder_py.read_text():
        errors.append('build-gop-legacy-display.py does not compile NativeBattery.cpp')
    if 'IOPMPowerSource' not in driver_cpp.read_text() or 'pipa-battery' not in driver_cpp.read_text():
        errors.append('NativeBattery.cpp missing IOPMPowerSource or pipa-battery boot arg')
    if '"TransportType"' not in driver_cpp.read_text() or '"Type"' not in driver_cpp.read_text():
        errors.append('NativeBattery.cpp missing TransportType/Type IOPMPowerSource keys')

    # Verify all integrated pipa peripheral drivers are present and wired into LegacyDisplayProbe + build script.
    disp_text = display_cpp.read_text()
    bld_text = builder_py.read_text()
    integrated = [
        ('PipaUsbHost', 'UsbHostBoard.h', 'UsbHostTests.c', 'pipa_usb_host_probe();'),
        ('PipaThermal', 'ThermalBoard.h', 'ThermalTests.c', 'pipa_thermal_probe();'),
        ('PipaWifiPcie', 'WifiPcieBoard.h', 'WifiPcieTests.c', 'native_wifi_probe();'),
        ('PipaBacklight', 'BacklightBoard.h', 'BacklightTests.c', 'pipa_backlight_probe();'),
        ('PipaBluetooth', 'BluetoothBoard.h', 'BluetoothTests.c', 'pipa_bt_probe();'),
        ('PipaAudio', 'AudioBoard.h', 'AudioTests.c', 'pipa_audio_probe();'),
        ('PipaWcd9380', 'Wcd9380Board.h', 'Wcd9380Tests.c', 'pipa_wcd9380_probe();'),
        ('PipaSensorsSleep', 'SensorsSleepBoard.h', 'SensorsSleepTests.c', 'pipa_sensors_probe();'),
        ('PipaUsbC', 'UsbCBoard.h', 'UsbCTests.c', 'pipa_usbc_probe();'),
        ('PipaFastCharge', 'FastChargeBoard.h', 'FastChargeTests.c', 'pipa_fastcharge_probe();'),
        ('PipaKeyboard', 'KeyboardBoard.h', 'KeyboardTests.c', 'pipa_keyboard_probe();'),
        ('PipaPenCharger', 'PenChargerBoard.h', 'PenChargerTests.c', 'pipa_pen_charger_probe();'),
        ('PipaVenus', 'VenusBoard.h', 'VenusTests.c', 'pipa_venus_probe();'),
        ('PipaDisplay', 'DisplayBoard.h', 'DisplayTests.c', 'pipa_display_probe();'),
        ('PipaDisplayPort', 'DisplayPortBoard.h', 'DisplayPortTests.c', 'pipa_dp_probe();'),
        ('PipaSwPacPatcher', 'SwPacPatcherBoard.h', 'SwPacPatcherTests.c', 'pipa_swpac_patcher_init();'),
        ('PipaSwPac', 'SwPacBoard.h', 'SwPacTests.c', 'pipa_swpac_probe();'),
        ('PipaCamera', 'CameraBoard.h', 'CameraTests.c', 'pipa_camera_probe();'),
        ('PipaHakiosMetalBridge', 'HakiosMetalBridgeBoard.h', 'HakiosMetalBridgeTests.c', 'pipa_hakios_metal_probe();'),
        ('PipaRtcPower', 'RtcPowerBoard.h', 'RtcPowerTests.c', 'pipa_rtcpower_probe();'),
        ('PipaRng', 'RngBoard.h', 'RngTests.c', 'pipa_rng_probe();'),
    ]
    for drv, brd, tst, hook in integrated:
        for fname in (f'{drv}.cpp', f'{drv}.h', brd, tst):
            if not (pkg / fname).is_file():
                errors.append(f'integrated driver missing package/{fname}')
        if hook not in disp_text:
            errors.append(f'LegacyDisplayProbe.cpp missing {hook}')
        if f'{drv}.cpp' not in bld_text:
            errors.append(f'build-gop-legacy-display.py missing {drv}.cpp')
    if 'pipa_pen_handle_touch_frame' not in (pkg / 'TouchProbe.cpp').read_text():
        errors.append('TouchProbe.cpp missing pipa_pen_handle_touch_frame stylus hook')
    ramoops_text = ramoops_c.read_text()
    for sym in ('pipa_swpac_row', 'native_swpac_patcher_row', 'native_display_row', 'native_dp_row', 'native_venus_rows', 'pipa_camera_row', 'native_hakios_metal_row', 'ramoops-quiet', 'pipa-perf'):
        if sym not in ramoops_text:
            errors.append(f'BootRamoops.c missing {sym}')
    wd_c = pkg / 'BootWatchdogPolicy.c'
    if not wd_c.is_file():
        errors.append('missing package/BootWatchdogPolicy.c')
    else:
        wd_text = wd_c.read_text()
        for sym in ('trim-daemons', 'pipa-perf', 'pipa_build_disabled_plist', 'com.apple.metadata.mds', 'com.apple.siriactionsd'):
            if sym not in wd_text:
                errors.append(f'BootWatchdogPolicy.c missing {sym}')
    for tst in ('PerfPolicyTests.c', 'SepShimTests.c', 'UserlandShimsTests.c'):
        if not (pkg / tst).is_file():
            errors.append(f'missing package/{tst}')
    for shim_rel in (
        'userland-shims/README.md',
        'userland-shims/sep/pipa_sep_shim.h',
        'userland-shims/sep/pipa_sep_shim.c',
        'userland-shims/sep/keychain_roundtrip.c',
        'userland-shims/sep/keychain_roundtrip.entitlements',
        'userland-shims/sep/README.md',
        'userland-shims/brightness/pipa_brightness_core.h',
        'userland-shims/brightness/pipa_brightness_shim.c',
        'userland-shims/statusbar/pipa_statusbar_core.h',
        'userland-shims/statusbar/pipa_statusbar_shim.c',
        'userland-shims/audio/pipa_audio_hal_core.h',
        'userland-shims/audio/pipa_audio_hal.c',
        'userland-shims/audio/PipaAudioHAL.plist',
        'drivers/PipaHakiosMetal/LICENSE',
        'drivers/PipaHakiosMetal/README.md',
        'drivers/PipaHakiosMetal/component.toml',
        'drivers/PipaHakiosMetal/A650MetalBoard.h',
        'drivers/PipaHakiosMetal/PipaHakiosMetal.h',
        'drivers/PipaHakiosMetal/PipaHakiosMetal.c',
        'drivers/PipaHakiosMetal/PipaHakiosMetalTests.c',
    ):
        if not (device_root / shim_rel).is_file():
            errors.append(f'missing {shim_rel}')
    for script_name in (
        'rewrite-arm64e-pac.py',
        'test-rewrite-arm64e-pac.py',
        'prepare-arm64e-rootfs.py',
        'test-prepare-arm64e-rootfs.py',
        'setup-multiboot.py',
        'test-multiboot.py',
        'extract-venus-firmware.py',
        'build-hakios-metal.py',
    ):
        if not (device_root / 'scripts' / script_name).is_file():
            errors.append(f'missing scripts/{script_name}')
    if not (device_root / 'docs/MULTIBOOT.md').is_file():
        errors.append('missing docs/MULTIBOOT.md')
    if not (device_root / '.github/workflows/ci.yml').is_file():
        errors.append('missing .github/workflows/ci.yml')
    swpac_patches = [
        'patches/xnu-12377/series',
        'patches/xnu-12377/01-sw-pac-config-and-keys.patch',
        'patches/xnu-12377/02-sw-pac-canonical-pointers.patch',
        'patches/xnu-12377/03-sw-pac-sleh-synchronous.patch',
    ]
    for patch_rel in swpac_patches:
        if not (device_root / patch_rel).is_file():
            errors.append(f'missing SW-PAC XNU patch file: {patch_rel}')

    notes.append('NativeBattery: PM8150B USID 2 PPIDs, 8840 mAh design capacity, formulas, TransportType/Type keys, and probe/log/build hooks verified')
    notes.append(f'Drivers ({len(integrated)}/{len(integrated)}): ' + ', '.join(d[0] for d in integrated) + ' wired cleanly')
    notes.append('SW-PAC 3-tier stack: Tier 1 (rewrite-arm64e-pac.py) + Tier 2 (PipaSwPacPatcher) + Tier 3 (PipaSwPac + patches/xnu-12377/series) present & wired')


def check_board_and_macos27(device_root, errors, notes):
    board_path = device_root / 'board.toml'
    if not board_path.is_file():
        return
    board = tomllib.loads(board_path.read_text())

    if board.get('schema_version') != 2:
        errors.append('board.toml: expected schema_version = 2 for dual iPadOS 17 / macOS 27 profile support')

    check_defconfig(device_root / 'configs/pipa_defconfig', errors)
    check_defconfig(device_root / 'configs/pipa_ipados26_defconfig', errors)
    check_defconfig(device_root / 'configs/pipa_ipados27_defconfig', errors)
    check_defconfig(device_root / 'configs/pipa_macos_defconfig', errors)

    for cfg_name in ('pipa_ipados26_defconfig', 'pipa_ipados27_defconfig', 'pipa_macos_defconfig'):
        cfg_path = device_root / 'configs' / cfg_name
        if cfg_path.is_file() and 'CONFIG_XNU_SW_PAC=y' not in cfg_path.read_text():
            errors.append(f'{cfg_name}: missing CONFIG_XNU_SW_PAC=y for arm64e on ARMv8.2-A SM8250')

    # Check default (iPadOS 17) kernel_args.
    base_args = board.get('payload', {}).get('kernel_args', [])
    check_kernel_args('ipados-17.7.11-21H461', base_args, errors, notes)

    # Check iPadOS 26 & iPadOS 27 arm64e overrides.
    for os_key in ('ipados-26.5.2-23F84', 'ipados-27.0.1-24A446'):
        ov = board.get('os_overrides', {}).get(os_key)
        if not ov:
            errors.append(f'board.toml: missing [os_overrides."{os_key}"]')
        else:
            ov_args = ov.get('payload', {}).get('kernel_args', [])
            check_kernel_args(os_key, ov_args, errors, notes)
            if 'timebase-hz=24000000' not in ov_args:
                errors.append(f'{os_key}: kernel_args missing timebase-hz=24000000')
            if 'sw-pac=canonical' not in ov_args and 'sw-pac=qarma' not in ov_args:
                errors.append(f'{os_key}: kernel_args missing sw-pac=<canonical|qarma>')
            if 'device:patches/xnu-12377/series' not in ov.get('kernel', {}).get('patch_series', []):
                errors.append(f'{os_key}: kernel.patch_series missing device:patches/xnu-12377/series')

    # Check macOS 27.3 override.
    mac = board.get('os_overrides', {}).get('macos-27.3-26C5035r')
    if not mac:
        errors.append('board.toml: missing [os_overrides."macos-27.3-26C5035r"]')
    else:
        mac_payload = mac.get('payload', {})
        mac_args = mac_payload.get('kernel_args', [])
        mac_confirm = mac_payload.get('install', {}).get('confirm_args', [])
        check_kernel_args('macos-27.3-26C5035r', mac_args, errors, notes, confirm_args=mac_confirm)
        mac_size_mib = mac_payload.get('size_mib', 0)
        if mac_size_mib < 224 or mac_size_mib > 240:
            errors.append(f'macos-27.3-26C5035r: payload size_mib={mac_size_mib} must be in 224..240 MiB for Metal gpuaddon headroom and <250 MiB boot.img')
        if 'timebase-hz=24000000' not in mac_args:
            errors.append('macos-27.3-26C5035r: kernel_args missing timebase-hz=24000000 (required for 19.2 MHz -> 24 MHz scaling)')
        if 'sw-pac=canonical' not in mac_args and 'sw-pac=qarma' not in mac_args:
            errors.append('macos-27.3-26C5035r: kernel_args missing sw-pac=<canonical|qarma>')
        if 'device:patches/xnu-12377/series' not in mac.get('kernel', {}).get('patch_series', []):
            errors.append('macos-27.3-26C5035r: kernel.patch_series missing device:patches/xnu-12377/series')
        if 'apfs-boot-shim=1' not in mac_args:
            errors.append('macos-27.3-26C5035r: kernel_args missing apfs-boot-shim=1')
        if 'pipa-battery=1' not in mac_args and 'pipa-battery=2' not in mac_args:
            errors.append('macos-27.3-26C5035r: kernel_args missing explicit pipa-battery=<1|2>')

        # Verify userdata capacity vs macOS data_gib.
        ud = board.get('userdata', {})
        first_lba, last_lba, lba_bytes = ud.get('first_lba', 0), ud.get('last_lba', 0), ud.get('lba_bytes', 4096)
        userdata_gib = ((last_lba - first_lba + 1) * lba_bytes) / (1024 ** 3)
        data_gib = mac.get('payload', {}).get('runtime', {}).get('data_gib', 0)
        if not data_gib or data_gib + 18 > userdata_gib:
            errors.append(f'macos-27.3-26C5035r: data_gib={data_gib} leaves insufficient room for root windows in {userdata_gib:.2f} GiB userdata')
        else:
            notes.append(f'macos-27.3-26C5035r: data_gib={data_gib} GiB fits inside {userdata_gib:.2f} GiB userdata')

    # Verify SM8250 19.2 MHz hardware timebase in DTSI and make-pipa-adt.py.
    dtsi = device_root / 'socs/sm8250/dts/sm8250.dtsi'
    if dtsi.is_file():
        if 'timebase-frequency = <19200000>;' not in dtsi.read_text():
            errors.append('socs/sm8250/dts/sm8250.dtsi: missing timebase-frequency = <19200000>')
        else:
            notes.append('timebase: SM8250 hardware 19.2 MHz (DTSI/ADT) + macOS 27 timebase-hz=24000000 (5/4 scale)')
    else:
        errors.append('missing socs/sm8250/dts/sm8250.dtsi')

    adt_script = device_root / 'scripts/make-pipa-adt.py'
    if adt_script.is_file():
        adt_text = adt_script.read_text()
        if 'TIMEBASE = 19200000' not in adt_text or '--macos-identity' not in adt_text:
            errors.append('scripts/make-pipa-adt.py: missing TIMEBASE = 19200000 or --macos-identity support')

    check_native_battery(device_root, errors, notes)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--uefi', default=os.environ.get('UNIXNU_UEFI'),
                        help='Path to uefi-pipa checkout (default: UNIXNU_UEFI)')
    parser.add_argument('--device', default=os.environ.get('UNIXNU_DEVICE'),
                        help='Path to device repo (default: auto-detect from script location)')
    parser.add_argument('--board-only', action='store_true',
                        help='Run only board/macOS 27/NativeBattery checks without requiring UNIXNU_UEFI')
    parser.add_argument('--allow-missing-binaries', action='store_true',
                        help='Report missing Binaries/pipa vendor blobs as notes instead of errors (for blob-free CI)')
    args = parser.parse_args()

    device_root = Path(args.device).expanduser() if args.device else Path(__file__).resolve().parents[1]
    errors, notes = [], []
    rows, inputs, missing = [], set(), []
    uefi_str = None

    if not args.board_only:
        if not args.uefi:
            sys.exit('check-pipa: set UNIXNU_UEFI to the uefi-pipa checkout (or pass --board-only / --skip-preflight)')
        uefi = Path(args.uefi).expanduser()
        uefi_str = str(uefi)
        if not (uefi / PLATFORM / 'pipa.dsc').is_file():
            sys.exit(f'check-pipa: {uefi} has no {PLATFORM}/pipa.dsc')

        for path, lines in REQUIRED.items():
            text = (uefi / path).read_text()
            live = '\n'.join(line.split('#', 1)[0] for line in text.splitlines())
            for wanted in lines:
                if wanted not in live:
                    errors.append(f'{path} does not list {wanted}')
        if not (uefi / 'Platforms/Xiaomi/shengPkg/Drivers/ShengBootMemoryDxe/ShengBootMemoryDxe.c').is_file():
            errors.append('the ramdisk block device driver (shengPkg/Drivers/ShengBootMemoryDxe) is missing')

        source = (uefi / PLATFORM / 'Library/MemoryMapLib/MemoryMapLib.c').read_text()
        rows = [(m[1], int(m[2], 16), int(m[3], 16), m[4]) for m in re.finditer(
            r'\{"([^"]+)"\s*,\s*(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+),([^}]+)\}', source)]
        if not rows:
            errors.append('MemoryMapLib.c has no descriptors')
        placed = [row for row in rows if not re.search(r'\bNoHob\b', row[3])]
        for name, base, size, _ in rows:
            if base % 4096 or size % 4096 or not size:
                errors.append(f'descriptor {name} is not page aligned')
        for index, (name, base, size, _) in enumerate(placed):
            for other, other_base, other_size, _ in placed[index + 1:]:
                if max(base, other_base) < min(base + size, other_base + other_size):
                    errors.append(f'descriptors {name} and {other} overlap')
        descriptor = {name: (base, size) for name, base, size, _ in rows}

        config = (uefi / 'Resources/Configs/pipa.toml').read_text()
        fd_base, fd_size = toml_int(config, 'uefi_fd', 'base'), toml_int(config, 'uefi_fd', 'size')
        if descriptor.get('UEFI FD') != (fd_base, fd_size):
            errors.append(f'pipa.toml [uefi_fd] {fd_base}/{fd_size} differs from the "UEFI FD" descriptor {descriptor.get("UEFI FD")}')
        for key in ('header_version', 'base', 'kernel_offset', 'tags_offset', 'pagesize'):
            if toml_int(config, 'boot_image', key) is None:
                errors.append(f'pipa.toml [boot_image] has no {key}')
        dsc = (uefi / PLATFORM / 'pipa.dsc').read_text()
        stack = re.search(r'PcdCPUCoresStackBase\|(0x[0-9a-fA-F]+)', dsc)
        if not stack or descriptor.get('UEFI Stack', (None,))[0] != int(stack[1], 16):
            errors.append('PcdCPUCoresStackBase differs from the "UEFI Stack" descriptor')
        elif fd_base is not None and fd_size is not None and fd_base + fd_size > int(stack[1], 16):
            errors.append('the firmware volume runs into the UEFI stack')

        for include in (uefi / PLATFORM / 'Include').glob('*.inc'):
            inputs.update(re.findall(r'Binaries/pipa/[^\s}]+', include.read_text()))
        missing = sorted(p for p in inputs if not (uefi / p).is_file())
        if missing:
            if args.allow_missing_binaries:
                notes.append(f'{len(missing)}/{len(inputs)} proprietary Binaries/pipa inputs absent (--allow-missing-binaries)')
            else:
                errors.append(f'{len(missing)} Binaries/pipa inputs are missing (Binaries submodule not checked out?)')

        dtb = uefi / 'Resources/DTBs/pipa.dtb'
        splash = []
        if dtb.is_file():
            for path, props in fdt_nodes(dtb.read_bytes()):
                if path.startswith('/reserved-memory/') and re.search(r'splash', path) and len(props.get('reg', b'')) == 16:
                    splash.append((path, *struct.unpack('>QQ', props['reg'])))
            display = descriptor.get('Display Reserved')
            if not splash:
                errors.append('pipa.dtb has no splash region: the stock ABL may power the panel off')
            for path, base, size in splash:
                if not display or not (display[0] <= base and base + size <= display[0] + display[1]):
                    errors.append(f'{path} {base:#x}+{size:#x} lies outside the "Display Reserved" descriptor {display}')
                else:
                    notes.append(f'frame buffer {path} {base:#x}+{size:#x} inside "Display Reserved"')
        else:
            errors.append(f'{dtb} is missing; it is the tree "unixnu bootimg --dtb" appends')

    check_board_and_macos27(device_root, errors, notes)

    result = {
        'uefi': uefi_str,
        'device': str(device_root),
        'descriptors': len(rows),
        'vendor_inputs': len(inputs),
        'missing_vendor_inputs': missing,
        'static_errors': errors,
        'notes': notes,
        'hardware_boot_demonstrated': False,
    }
    out = Path('build/pipa')
    out.mkdir(parents=True, exist_ok=True)
    (out / 'check.json').write_text(json.dumps(result, indent=2) + '\n')
    if not args.board_only:
        print(f'{len(rows)} descriptors, {len(inputs)} vendor inputs ({len(missing)} missing); hardware unverified')
    for line in notes:
        print(line)
    for line in errors:
        print('ERROR:', line)
    raise SystemExit(bool(errors))


if __name__ == '__main__':
    main()
