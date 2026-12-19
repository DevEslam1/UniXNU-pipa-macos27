#!/usr/bin/env python3
"""Build the pipa CoreAudio AudioServerPlugIn (hal/PipaAudioPlugIn.c) as a macOS/iOS driver bundle, signed ad hoc.

  build-pipa-audio-hal.py OUTDIR [TARGET]

TARGET is the clang target of the audio server (default arm64e-apple-macos27.0 for macOS 27.3;
iPadOS 27 uses arm64e-apple-ios27.0, iPadOS 17 uses arm64-apple-ios17.0).

Writes OUTDIR/PipaAudio.driver, OUTDIR/trust.json (the executable's CDHash, for the owner trust cache),
and OUTDIR/extra-bundles.json. A macOS target builds a macOS bundle (Contents/Info.plist,
Contents/MacOS/PipaAudio) staged into /Library/Audio/Plug-Ins/HAL while preserving BTAudioHALPlugin.driver.
Modeled directly on UniXNU-sheng/scripts/build-sheng-audio-hal.py."""
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PACKAGE = ROOT / 'package'
HAL_DIR = ROOT / 'hal'
if len(sys.argv) not in (2, 3):
    sys.exit(__doc__)
out = Path(sys.argv[1]).resolve()
target = sys.argv[2] if len(sys.argv) == 3 else 'arm64e-apple-macos27.0'
macos = '-apple-macos' in target
ios = None if macos else subprocess.check_output(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
mac = subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip()
bundle = out / 'PipaAudio.driver'
shutil.rmtree(bundle, ignore_errors=True)
contents = bundle / 'Contents' if macos else bundle
(contents / 'MacOS' if macos else bundle).mkdir(parents=True)
with tempfile.TemporaryDirectory() as tmp:
    headers = Path(tmp) / 'CoreAudio'
    headers.mkdir()
    for name in ('AudioServerPlugIn.h', 'AudioHardwareBase.h', 'AudioHardware.h'):
        (headers / name).symlink_to(Path(mac) / 'System/Library/Frameworks/CoreAudio.framework/Headers' / name)
    executable = contents / 'MacOS/PipaAudio' if macos else bundle / 'PipaAudio'
    subprocess.run([
        'xcrun', 'clang', '-target', target, '-isysroot', mac if macos else ios,
        '-I', tmp, '-I', str(PACKAGE), '-I', str(HAL_DIR),
        '-O2', '-g0', '-Wall', '-Wextra', '-Werror', '-bundle', '-fvisibility=hidden',
        '-framework', 'CoreFoundation', '-framework', 'IOKit',
        str(HAL_DIR / 'PipaAudioPlugIn.c'), '-o', str(executable),
    ], check=True)
    # SM8250 is ARMv8.2-A (no hardware FEAT_PAuth): strip non-HINT arm64e PAC instructions before codesign.
    rewriter = ROOT / 'scripts/rewrite-arm64e-pac.py'
    if 'arm64e' in target and rewriter.is_file():
        subprocess.run([sys.executable, str(rewriter), str(executable), '--in-place'], check=True)
if macos:
    info = plistlib.loads((HAL_DIR / 'Info.plist').read_bytes())
    info['CFBundleSupportedPlatforms'] = ['MacOSX']
    info.pop('MinimumOSVersion', None)
    info['LSMinimumSystemVersion'] = re.search(r'macos([0-9.]+)', target).group(1)
    (contents / 'Info.plist').write_bytes(plistlib.dumps(info))
else:
    shutil.copy(HAL_DIR / 'Info.plist', bundle / 'Info.plist')
pagesize = os.environ.get('UNIXNU_PAGE_SIZE', '4096')
if pagesize not in ('4096', '16384'):
    raise SystemExit(f'UNIXNU_PAGE_SIZE must be 4096 or 16384, got {pagesize!r}')
subprocess.run(['codesign', '--force', '--sign', '-', '--pagesize', pagesize, '--identifier', 'org.unixnu.pipa.audio', str(bundle)], check=True)
subprocess.run(['codesign', '--verify', '--strict', str(bundle)], check=True)
detail = subprocess.run(['codesign', '--display', '--verbose=4', str(bundle)], capture_output=True, text=True, check=True).stderr
cdhash = re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M).group(1)
(out / 'trust.json').write_text(json.dumps({'cdhash': cdhash}, indent=2) + '\n')
print(f'{bundle} CDHash {cdhash}')

# Keep extra-bundles manifest clean (Bluetooth BTAudioHALPlugin.driver stays untouched in /Library/Audio/Plug-Ins/HAL).
(out / 'extra-bundles.json').write_text('[]\n')
