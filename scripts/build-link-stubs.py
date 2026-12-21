#!/usr/bin/env python3
"""Archive the no-op probe hooks of kits/pipa/LinkStubs.c for the kernel link (CONFIG_XNU_EXTRA_LD_ARCHIVES)."""
import json
from pathlib import Path
from xnu_obj_config import xnu_recipe_path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
source = ROOT / 'kits/pipa/LinkStubs.c'
out = ROOT / 'build/link-stubs'
out.mkdir(parents=True, exist_ok=True)
obj, archive = out / 'LinkStubs.o', out / 'libLinkStubs.a'
c_recipe = xnu_recipe_path(ROOT, 'bsd', 'bsd_init.o.json')
if c_recipe.is_file():
    rec = json.loads(c_recipe.read_text().strip().rstrip(','))
    cmd, a, j = [], rec['arguments'], 0
    while j < len(a):
        v = a[j]
        if v == rec['file']:
            cmd.append(str(source))
        elif v in ('-o', '-MF', '-MT', '-MJ'):
            if v == '-o':
                cmd.extend(['-o', str(obj)])
            j += 1
        elif v == '-Xclang' and j + 1 < len(a) and a[j + 1].startswith('-W'):
            j += 1
        elif not v.startswith('-W') and v not in ('-MD', '-MP'):
            cmd.append(v)
        j += 1
    cmd.extend(['-Wall', '-Werror'])
    subprocess.run(cmd, cwd=rec['directory'], check=True)
else:
    subprocess.run(['xcrun', '--sdk', 'iphoneos', 'clang', '-arch', 'arm64', '-mkernel', '-miphoneos-version-min=17.0',
                    '-Os', '-Wall', '-Werror', '-c', source, '-o', obj], check=True)
archive.unlink(missing_ok=True)
subprocess.run(['xcrun', 'ar', 'rcs', archive, obj], check=True)
print(archive)
