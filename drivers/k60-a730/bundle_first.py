#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Bundle only the offline first-submit library, rebuild inputs and reports."""
from pathlib import Path
import hashlib
import runpy
import subprocess
import sys
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

here = Path(__file__).resolve().parent
root = here.parents[1]
work = Path(sys.argv[1]).resolve()
dest = work/'K60-A730-first-submit-development.zip'
tmp = dest.with_suffix('.part')
folder = dest.stem + '/'
files = {}


def git(*args):
    return subprocess.check_output(['git',*args],cwd=root)


def digest(data):
    return hashlib.sha256(data).hexdigest()


rev = git('rev-parse','HEAD').strip().decode()
base = 'drivers/k60-a730/'
platform = 'Platforms/Xiaomi/'
code = [base+'kmd',base+'acpi',base+'caps.h',base+'prepare.py',base+'README.md',
        base+'FIRST-SUBMIT.md',base+'bundle_first.py',base+'LICENSE','LICENSE',
        'scripts/test-winpe-ddr16.py','scripts/verify-winpe-hw.py',
        platform+'mondrianPkg/Library/WinPeDdrAcpiLib',
        platform+'mondrianPkg/Application/MondrianBootActions/GpuPreflight.h']
code += [base+'tests/'+name for name in ('first.sh','first.py','first.c','arm64.py','boot.py',
                                         'acpi.py','kernel_pe.py')]
code += [platform+'mondrian/'+name for name in ('WinPeGpu.asl','WinPeUfs.asl','WinPeUsb.asl',
                                                 'WinPeGpuResources.asl','WinPeAcpiTables.inf')]
git('diff','--quiet','HEAD','--',*code)
for path in git('ls-files','--',*code).decode().splitlines():
    files['source/'+path] = git('show',rev+':'+path)
files['README.md'] = files['source/'+base+'FIRST-SUBMIT.md']
files['REVISION'] = (rev+'\n').encode()
files['LICENSE'] = files['source/'+base+'LICENSE']
files['licenses/GPL-2.0-only.txt'] = files['LICENSE']
files['licenses/BSD-2-Clause-Patent.txt'] = (root/'Mu_Basecore/License.txt').read_bytes()

external = runpy.run_path(str(here/'kmd/first/inputs.py'))
for name,sha in external['pins'].items():
    data = (work/'dist/sm8475'/name).read_bytes()
    if digest(data) != sha:
        sys.exit('bad SM8475 source: '+name)
    files['work/dist/sm8475/'+name] = data
lib = 'artifacts/kernel/k60-first-submit.lib'
data = (work/lib).read_bytes()
if not data.startswith(b'!<arch>\n') or data != (work/'rebuild'/lib).read_bytes():
    sys.exit('expected identical independent builds')
files['work/'+lib] = data
for report, check in {
    'first': '48 offline scenarios passed.',
    'imports': '12 kernel imports resolved.',
    'resources': 'ARM64 BDS/WDK OEM7 identical.',
    'probe-check': 'DDR16 linked SEC, SRAT and physical SMBIOS bank checks passed.',
    'regression': 'HFI messages 4/3/14/30',
    'rebuild': digest(data)
}.items():
    log = (work/'logs'/(report+'.log')).read_text()
    if check not in log or 'Traceback' in log or '/home/' in log:
        sys.exit('unexpected test report: '+report)
    files['work/logs/'+report+'.log'] = log.encode()
for path in files:
    if Path(path).suffix.lower() in {'.sys','.dll','.efi','.img','.wim','.bin',
                                     '.fw','.mdt','.cat','.exe','.obj','.nupkg','.iso'}:
        sys.exit('unexpected binary: '+path)
files['SHA256SUMS'] = ''.join(f'{digest(data)}  {path}\n'
                              for path,data in sorted(files.items())).encode()
with ZipFile(tmp,'w') as z:
    for path,data in sorted(files.items()):
        item = ZipInfo(folder+path)
        item.external_attr = 0o100644 << 16
        z.writestr(item,data,compress_type=ZIP_DEFLATED,compresslevel=9)
with ZipFile(tmp) as z:
    if z.testzip() or any(z.read(folder+path) != data for path,data in files.items()):
        sys.exit('archive verification failed')
tmp.replace(dest)
line = f'{digest(dest.read_bytes())}  {dest.name}\n'
dest.with_suffix('.zip.sha256').write_text(line)
print(len(files),'verified entries')
print(line,end='')
