#!/usr/bin/env python3
"""Adreno650 (drivers/Adreno650, NativeAdreno for pipa's Adreno 650: a6xx with a GMU): build/adreno650/libAdreno650.a, the
archive that CONFIG_XNU_NATIVE_ADRENO links (CONFIG_XNU_NATIVE_ADRENO_ARCHIVE). After UniXNU-tb128fu's build-native-adreno-a6xx.py
(the Adreno 610 half: GPU context, ring, submission, timer, user client and publication objects with the SMMU and PM4 kits;
Adreno650 began as the pipa branch of the NativeAdreno fork, off its tb128fu branch), plus what the A650's GMU needs: the GMU's
SMMU context and memory (NativeAdrenoGmuContext/Memory), the HFI kit (kits/AdrenoFirmware) and the A650 cold start
(package/A650Gmu.c). NativeAdrenoService.cpp (sheng's A740 service) stays out; the board probe (package/GpuProbe.cpp,
pipa-gpu=<mode>) drives these objects. No firmware is embedded here: the GMU, SQE and zap images are the board probe's
(build-gop-legacy-display.py)."""
import json, os, re, shutil, subprocess, sys
from pathlib import Path
from xnu_obj_config import xnu_recipe_path
ROOT = Path(__file__).resolve().parents[1]
DEVICE = Path(os.environ['UNIXNU_DEVICE']).expanduser() if os.environ.get('UNIXNU_DEVICE') else ROOT
c_recipe = json.loads((xnu_recipe_path(ROOT, 'bsd', 'bsd_init.o.json')).read_text().strip().rstrip(','))
cxx_recipe = json.loads((xnu_recipe_path(ROOT, 'iokit', 'IOPlatformExpert.cpo.json')).read_text().strip().rstrip(','))
out = ROOT / 'build/adreno650'
out.mkdir(parents=True, exist_ok=True)
driver = next((p for p in (DEVICE / 'drivers/Adreno650', ROOT / 'drivers/Adreno650') if (p / 'NativeAdrenoGpuContext.cpp').is_file()), ROOT / 'drivers/Adreno650')
# On a fresh recursive clone (drivers/Adreno650 pinned to upstream 01db67e), stage a patched copy
# inside build/adreno650/src without mutating the submodule working tree.
local_patch = next((p for p in (DEVICE / 'patches/adreno650-pipa-local.patch', ROOT / 'patches/adreno650-pipa-local.patch') if p.is_file()), None)
if local_patch is not None:
    staged_driver = out / 'src'
    if staged_driver.exists():
        shutil.rmtree(staged_driver)
    shutil.copytree(driver, staged_driver, ignore=shutil.ignore_patterns('.git'))
    already = subprocess.run(['patch', '-p1', '--batch', '-R', '--dry-run', '-i', str(local_patch)],
                             cwd=staged_driver, capture_output=True, text=True)
    if already.returncode == 0 and (staged_driver / 'NativeAdrenoViewLifetime.h').is_file():
        print(f'{local_patch.name} already applied identically in {driver}')
    else:
        res = subprocess.run(['patch', '-p1', '--batch', '--forward', '-i', str(local_patch)],
                             cwd=staged_driver, capture_output=True, text=True)
        if res.returncode:
            sys.exit(f'Failed to apply {local_patch} to staged Adreno650 copy (reset {driver} to clean upstream):\n{res.stdout}\n{res.stderr}')
        print(f'Applied {local_patch.name} to staged {staged_driver}')
    driver = staged_driver
smmu_dir = next((p for p in (ROOT / 'kits/ArmSmmu4K', DEVICE / 'kits/ArmSmmu4K') if list(p.glob('ArmSmmu4K*.c'))), ROOT / 'kits/ArmSmmu4K')
sources = sorted(smmu_dir.glob('ArmSmmu4K*.c')) + [ROOT / 'kits/AdrenoPM4/AdrenoPM4.c']
# The HFI kit and the A650 cold start that uses it.
sources += [ROOT / 'kits/AdrenoFirmware' / (name + '.c') for name in ('AdrenoFirmware', 'AdrenoHfi', 'AdrenoHfiStartup', 'AdrenoHfiVotes')]
sources += [ROOT / 'kits/pipa/A650Gmu.c']
# The GPU half of NativeAdreno and the GMU's SMMU context. Left out: sheng's GMU platform nodes and service
# (NativeAdrenoService.cpp, NativeAdrenoGmuService/Platform/Config) and the accelerator.
sources += [driver / (name + '.cpp') for name in (
    'NativeAdrenoGpuContext', 'NativeAdrenoSmmuContext', 'NativeAdrenoSmmuMemory',
    'NativeAdrenoMemory', 'NativeAdrenoCpu', 'NativeAdrenoVm', 'NativeAdrenoRing', 'NativeAdrenoSubmit', 'NativeAdrenoTimer',
    'NativeAdrenoUserClient', 'NativeAdrenoPublish', 'NativeAdrenoCpInit', 'NativeAdrenoIrq',
    'NativeAdrenoGmuContext', 'NativeAdrenoGmuMemory')]
objects = []
is_macos = 'XNU_TARGET_OS_OSX' in ' '.join(cxx_recipe['arguments'])
for source in sources:
    if is_macos and source.name == 'NativeAdrenoPublish.cpp':
        staged = out / 'NativeAdrenoPublish.macos.cpp'
        text = source.read_text(encoding='utf-8')
        if '"backboardd"' not in text:
            sys.exit('NativeAdrenoPublish.cpp missing expected render-server checks')
        staged.write_text(text.replace('"backboardd"', '"WindowServer"'), encoding='utf-8')
        source = staged
    recipe = c_recipe if source.suffix == '.c' else cxx_recipe
    obj = out / (source.stem + ('.kit.o' if source.suffix == '.c' else '.o'))
    command, i = [], 0
    while i < len(recipe['arguments']):
        value = recipe['arguments'][i]
        if value == recipe['file']:
            command.append(str(source))
        elif value == '-o':
            command += ['-o', str(obj)]
            i += 1
        elif value in ('-MF', '-MJ'):
            i += 1
        elif value == '-Xclang' and recipe['arguments'][i + 1].startswith('-W'):
            i += 1
        elif not value.startswith('-W') and value not in ('-MD', '-MP'):
            command.append(value)
        i += 1
    command += ['-I', str(ROOT / 'kits/AdrenoPM4'), '-I', str(smmu_dir), '-I', str(ROOT / 'kits/AdrenoFirmware'),
                '-I', str(ROOT / 'kits/pipa'), '-I', str(ROOT / '.cache/xnu-work/osfmk'),
                '-I', str(driver), '-mtune=cortex-a77', '-Wall', '-Wextra', '-Werror',
                '-Wno-unused-parameter', '-Wno-incompatible-sysroot', '-Wno-c99-designator',
                '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion',
                '-Wno-missing-designated-field-initializers',
                '-Wno-unnecessary-virtual-specifier']
    result = subprocess.run(command, cwd=recipe['directory'], capture_output=True, text=True)
    if result.returncode:
        sys.exit(str(source) + ':\n' + result.stderr[-2500:])
    objects.append(obj)
archive = out / 'libAdreno650.a'
archive.unlink(missing_ok=True)
subprocess.run(['xcrun', 'ar', 'rcs', archive, *objects], check=True)
# build-xnu-4k-baseline.sh hardcodes build/adreno740/libAdreno740.a when XNU_NATIVE_ADRENO=1.
compat_dir = ROOT / 'build/adreno740'
compat_dir.mkdir(parents=True, exist_ok=True)
shutil.copyfile(archive, compat_dir / 'libAdreno740.a')
# Every NativeAdreno or kit symbol the objects use must be defined by them; the rest is the kernel's.
nm = subprocess.run(['xcrun', 'nm', '-gP', archive], capture_output=True, text=True, check=True).stdout.splitlines()
defined = {f.split()[0] for f in nm if len(f.split()) > 1 and f.split()[1] in 'TSDBC'}
undefined = {f.split()[0] for f in nm if len(f.split()) > 1 and f.split()[1] == 'U'}
missing = sorted(s for s in undefined - defined if re.search(r'NativeAdreno|native_adreno|ArmSmmu4K|AdrenoPM4|AdrenoHfi|AdrenoFirmware|A650Gmu|Sheng', s))
if missing:
    sys.exit('NativeAdreno symbols used but not built here: ' + ', '.join(missing))
required = ('_NativeAdrenoGpuContextBringup', '_NativeAdrenoGpuContextBuffers', '_NativeAdrenoGpuContextVm', '_native_adreno_publish',
            '_native_adreno_submit_ring_words', '_native_adreno_wait_ring_fence', '_native_adreno_reclaim_after_gpu_reset',
            '_ArmSmmu4KAttachStreams', '_AdrenoPM4Type7', '_NativeAdrenoGmuContextBringupRoutes', '_NativeAdrenoGmuContextPayloads',
            '_A650GmuColdStart', '_A650GmuBuildStartup')
absent = [s for s in required if s not in defined]
if absent:
    sys.exit('Required definitions absent: ' + ', '.join(absent))
print('PASS: %d NativeAdreno a650 objects archived' % len(objects))
