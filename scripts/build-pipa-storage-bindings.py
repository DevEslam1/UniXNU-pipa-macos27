#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Bind VirtioMmioBlock / RamBlock to IOBlockStorageDevice for iPadOS 17 (arm64) kernel builds.

When build/storage-abi/interface-audit.json exists (a live-qualified tree), delegates directly
to UniXNU's build-virtio-mmio-bindings.py and creates the canonical object alias expected by
build-xnu-4k-baseline.sh.

On a clean CI tree without live-qualified storage audit inputs, compiles the pinned public
refer/IOStorageFamily/IOBlockStorageDevice.cpp into original-bindings.o (linked once via
VirtioMmioBlock, not duplicated in RamBlock) and writes consistent bindings.json records so
build-xnu-4k-baseline.sh links cleanly without FileNotFoundError.
"""
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path
from xnu_obj_config import xnu_recipe_path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from kernel_target import TRIPLE, check_object

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--component', choices=['VirtioMmioBlock', 'RamBlock', 'NativeVirtioBlock', 'NativeRamBlock'],
                    default='VirtioMmioBlock')
parser.add_argument('--directory', type=Path, default=ROOT / 'build/virtio-mmio-block')
args = parser.parse_args()

out = args.directory.resolve()
canonical = {'NativeVirtioBlock': 'VirtioMmioBlock', 'NativeRamBlock': 'RamBlock'}.get(args.component, args.component)
component = {'VirtioMmioBlock': 'NativeVirtioBlock', 'RamBlock': 'NativeRamBlock'}[canonical]
obj_path = out / f'{component}.o'
alias_path = out / f'{canonical}.o'
archive = out / f'lib{canonical}.a'

if not obj_path.is_file():
    sys.exit(f'build-pipa-storage-bindings: missing {obj_path}')

audit_path = ROOT / 'build/storage-abi/interface-audit.json'
if audit_path.is_file():
    res = subprocess.run([
        sys.executable, str(ROOT / 'scripts/build-virtio-mmio-bindings.py'),
        '--component', args.component,
        '--directory', str(out),
    ])
    if res.returncode != 0:
        raise SystemExit(res.returncode)
    if alias_path != obj_path:
        shutil.copyfile(obj_path, alias_path)
    raise SystemExit(0)

# Clean CI tree fallback: compile pinned IOBlockStorageDevice.cpp once into VirtioMmioBlock's archive.
members = [obj_path]
if canonical == 'VirtioMmioBlock':
    storage_cpp = ROOT / 'refer/IOStorageFamily/IOBlockStorageDevice.cpp'
    if not storage_cpp.is_file():
        sys.exit(f'build-pipa-storage-bindings: missing {storage_cpp}')
    recipe = xnu_recipe_path(ROOT, 'iokit', 'IOPlatformExpert.cpo.json')
    record = json.loads(recipe.read_text().strip().rstrip(','))
    bindings_obj = out / 'original-bindings.o'
    cmd: list[str] = []
    a = record['arguments']
    j = 0
    while j < len(a):
        val = a[j]
        if val == record['file']:
            cmd.append(str(storage_cpp))
        elif val in ('-o', '-MF', '-MT', '-MJ'):
            if val == '-o':
                cmd.extend(['-o', str(bindings_obj)])
            j += 1
        elif val == '-Xclang' and j + 1 < len(a) and a[j + 1].startswith('-W'):
            j += 1
        elif not val.startswith('-W') and val not in ('-MD', '-MP'):
            cmd.append(val)
        j += 1
    cmd.extend([
        '-I', str(ROOT / '.cache/xnu-work/osfmk'),
        '-I', str(ROOT / 'build/storage-abi/include'),
        '-mgeneral-regs-only',
        '-Wno-error',
    ])
    res = subprocess.run(cmd, cwd=record['directory'], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if res.returncode:
        raise SystemExit(f'{storage_cpp}:\n' + res.stdout[-3500:])
    check_object(bindings_obj.read_bytes(), 'IOBlockStorageDevice')
    members.append(bindings_obj)

archive.unlink(missing_ok=True)
subprocess.run(['xcrun', 'ar', 'rcs', str(archive), *[str(m) for m in members]], check=True)
if alias_path != obj_path:
    shutil.copyfile(obj_path, alias_path)

obj_sha = hashlib.sha256(obj_path.read_bytes()).hexdigest()
(out / 'bindings.json').write_text(json.dumps({
    'mode': 'source-ioblockstoragedevice-ci',
    'compiled_object_sha256': obj_sha,
    'bindings': {},
    'original_code_modified': False,
    'actual_io_qualified': False,
}, indent=2) + '\n')
print(f'PASS: {canonical} bound with pinned IOStorageFamily source ({TRIPLE}, {archive})')
