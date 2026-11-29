#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile Xiaomi Pad 6 (pipa, SM8250) NativeUfs (drivers/PipaUfs/NativeUfs.cpp) into build/pipa-ufs/libPipaUfs.a."""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from kernel_target import TRIPLE, check_object

source = ROOT / 'drivers/PipaUfs/NativeUfs.cpp'
if not source.is_file():
    sys.exit(f'build-pipa-ufs: missing {source}')

recipe = ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
record = json.loads(recipe.read_text().strip().rstrip(','))

out = ROOT / 'build/pipa-ufs'
out.mkdir(parents=True, exist_ok=True)
destination = out / 'NativeUfs.o'

arguments = record['arguments']
command = []
index = 0
while index < len(arguments):
    value = arguments[index]
    if value == record['file']:
        command.append(str(source))
    elif value == '-o':
        command.extend(['-o', str(destination)])
        index += 1
    elif value == '-Xclang' and index + 1 < len(arguments) and arguments[index + 1].startswith('-W'):
        index += 1
    elif not value.startswith('-W'):
        command.append(value)
    index += 1

command.extend([
    '-Wall', '-Wextra', '-Werror',
    '-Wno-unused-parameter',
    '-Wno-c99-designator',
    '-Wno-reorder-init-list',
    '-Wno-deprecated-enum-enum-conversion',
    '-Wno-unnecessary-virtual-specifier',
    '-I', str(ROOT / '.cache/xnu-work/osfmk'),
    '-I', str(ROOT / 'build/storage-abi/include'),
    '-I', str(ROOT / 'kits/VerifiedRoot/include'),
    '-I', str(ROOT / 'drivers/VirtioMmioBlock'),
    '-DNATIVE_VERIFIED_BLOCK=1',
    '-DNATIVE_VERIFIED_BLOCK_MULTI_POLICY=1',
    '-DNATIVE_UFS_SM8250=1',
    '-mgeneral-regs-only',
])

(out / 'compile-command.json').write_text(json.dumps(command, indent=2) + '\n')
result = subprocess.run(command, cwd=record['directory'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
(out / 'compile.log').write_text(result.stdout)
if result.returncode:
    raise SystemExit(result.stdout[-3500:])

check_object(destination.read_bytes(), 'NativeUfs')
archive = out / 'libPipaUfs.a'
archive.unlink(missing_ok=True)
subprocess.run(['xcrun', 'ar', 'rcs', archive, destination], check=True)
print(f'PipaUfs: -Werror build and {TRIPLE} object audit passed ({archive})')
