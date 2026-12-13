#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Create a local developer archive. Exclude PE, Windows kits and proprietary firmware."""
import ast
from pathlib import Path
import hashlib
import subprocess
import sys
from zipfile import ZipFile, ZIP_STORED, ZIP_DEFLATED

here = Path(__file__).resolve().parent
repo = here.parents[1]
work = Path(sys.argv[1]).resolve()
dest = work/'K60-A730-ARM64-development.zip'
artifacts = work/'artifacts'
rev = subprocess.check_output(['git','rev-parse','HEAD'],cwd=repo,text=True).strip()
subprocess.run(['git','diff','--quiet','HEAD','--','drivers/k60-a730'],cwd=repo,check=True)
subprocess.run([sys.executable,here/'tests/imports.py',work,'--graphics','--compat'],check=True)
pins = {}
for node in ast.parse((here/'port.py').read_text()).body:
    if isinstance(node,ast.Assign) and isinstance(node.targets[0],ast.Name) and node.targets[0].id=='pins':
        pins = ast.literal_eval(node.value)
if len(pins) != 4: sys.exit('missing Mesa inputs')
for lock in ['runtime.lock','d3d.lock']:
    for line in (here/lock).read_text().splitlines():
        src,digest,_,_ = line.split()
        pins[src.replace('/','_')] = digest

top = 'K60-A730-dev/'
tmp = dest.with_suffix('.partial')
hashes = {}
def add(name,data,stored=False):
    if name in hashes or '..' in Path(name).parts or name.startswith('/'):
        raise ValueError(name)
    hashes[name] = hashlib.sha256(data).hexdigest()
    bundle.writestr(top+name,data,compress_type=ZIP_STORED if stored else ZIP_DEFLATED)

with ZipFile(tmp,'w') as bundle:
    add('LICENSE',(here/'LICENSE').read_bytes())
    add('README.md',(here/'README.md').read_bytes())
    add('REVISION.txt',(rev+'\n').encode())
    for log in ['offline.log','imports.log','artifacts.sha256']:
        add('checks/'+log,(work/'logs'/log).read_bytes())
    for line in (work/'logs/artifacts.sha256').read_text().splitlines():
        digest,path = line.split()
        f = Path(path)
        if f.suffix not in ('.dll','.exe','.lib','.json'): raise ValueError(f)
        data = (artifacts/f).read_bytes()
        if hashlib.sha256(data).hexdigest()!=digest: raise ValueError(f)
        add('artifacts/'+str(f),data)
    # Retain the same relative layout for the ACPI checks.
    files = subprocess.check_output(['git','ls-files','--','drivers/k60-a730',
            *['Platforms/Xiaomi/mondrian/WinPe'+dev+'.asl' for dev in ['Usb','Ufs','Gpu']]],
            cwd=repo,text=True)
    for path in files.splitlines():
        add('source/'+path,(repo/path).read_bytes())
    for name,digest in pins.items():
        archive = work/'dist'/(name+'.tar.gz')
        data = archive.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest: raise ValueError(archive)
        add('work/dist/'+archive.name,data,True)
    for name in ('mesa','umd','dx','zlib','kernelref','ddi11','ddi12','dxvk','vkd','vkloader','vkheaders'):
        root = work/'src'/name
        for i in root.iterdir():
            if not i.name.lower().startswith(('license','copying','third_party_license')): continue
            for f in ([i] if i.is_file() else i.rglob('*')):
                if f.is_file(): add(f'licenses/{name}/'+str(f.relative_to(root)),f.read_bytes())
    add('SHA256SUMS',''.join(f'{h}  {n}\n' for n,h in sorted(hashes.items())).encode())
with ZipFile(tmp) as z:
    for name,h in hashes.items():
        if hashlib.sha256(z.read(top+name)).hexdigest()!=h: sys.exit('archive verification failed')
tmp.replace(dest)
with dest.open('rb') as f:
    digest = hashlib.file_digest(f,'sha256').hexdigest()
dest.with_suffix('.zip.sha256').write_text(f'{digest}  {dest.name}\n')
print(dest.name,len(hashes),'entries verified',digest)
