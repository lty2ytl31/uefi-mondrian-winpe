#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read only local BYDJ media and a local K60 boot image, never a live device."""
from hashlib import file_digest
from pathlib import Path
import hivex
import os
import pefile
import runpy
import subprocess
import sys

if not __debug__ or len(sys.argv) != 4:
    sys.exit('usage: python3 target.py WORK BYDJ_MEDIA {K60_BOOT_IMAGE|--pe-only}')
work, media = (Path(p).resolve() for p in sys.argv[1:3])
image = None if sys.argv[3]=='--pe-only' else Path(sys.argv[3]).resolve()
repo = Path(__file__).resolve().parents[3]
out = work/'pe-install/pe'
out.mkdir(parents=True,exist_ok=True)
wim = media/'sources/boot.wim'
bcd = media/'efi/microsoft/boot/bcd'
for path in (wim,bcd,image):
    if path is not None and not path.is_file():
        raise ValueError('expected a regular file: '+str(path))

with wim.open('rb') as f:
    digest = file_digest(f,'sha256').hexdigest()
if digest != 'fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636':
    sys.exit('expected original BYDJ 4.0.3')
print('Original BYDJ boot.wim:',digest)
for name in ('config/SYSTEM','config/SOFTWARE','ntoskrnl.exe','hal.dll','drivers/cng.sys','drvload.exe',
             'drivers/WdfLdr.sys','drivers/Wdf01000.sys','drivers/storufs.sys'):
    data = subprocess.check_output([os.environ.get('WIMLIB','wimlib-imagex'),'extract',wim,'1',
                                    '/Windows/System32/'+name,'--to-stdout'])
    if not name.startswith('config/'):
        assert pefile.PE(data=data,fast_load=True).FILE_HEADER.Machine == 0xaa64, name
    (out/Path(name).name).write_bytes(data)

def key(hive,path):
    at = hive.root()
    for component in path.split('/'):
        at = hive.node_get_child(at,component)
        if not at:
            return 0
    return at

system = hivex.Hivex(str(out/'SYSTEM'))
software = hivex.Hivex(str(out/'SOFTWARE'))
current = 'ControlSet%03d' % system.value_dword(system.node_get_value(key(system,'Select'),'Current'))
assert key(system,current+'/Control/WinPE')
assert key(software,'Microsoft/Windows NT/CurrentVersion/WinPE')
print('Both WinPE registry markers present. Offline MiniNT:',
      bool(key(system,current+'/Control/MiniNT')))
for service in ('Wdf01000','storufs'):
    node = key(system,current+'/Services/'+service)
    print(service,'start type:',system.value_dword(system.node_get_value(node,'Start')))

store = hivex.Hivex(str(bcd))
count = 0
overrides = []
for obj in store.node_children(key(store,'Objects')):
    elements = store.node_get_child(obj,'Elements')
    if not elements:
        continue
    values = {store.node_name(e).lower():store.value_value(store.node_get_value(e,'Element'))[1]
              for e in store.node_children(elements)}
    overrides.extend(k for k in ('16000048','16000049') if k in values)
    if values.get('26000022') == b'\1':
        for field in ['11000001','21000001']:
            assert '\\sources\\boot.wim'.encode('utf-16le') in values[field].lower()
        count += 1
assert count >= 1
print('WinPE loaders with device and osdevice on boot.wim:',count)
print('Integrity/test options in offline BCD:',overrides,'(not a runtime trust check)')
if image is None:
    print('PE audit only. No firmware image supplied or checked.')
    sys.exit(0)
verify = runpy.run_path(str(repo/'scripts/verify-winpe-hw.py'))
_, fv = verify['payload'](image)
with image.open('rb') as f:
    print('Boot image:',image.name,file_digest(f,'sha256').hexdigest())
print('GPU HID in FV:',b'K60G0730' in fv)
print('Windows UFS HID in FV:',b'QCOM24A5' in fv,'MDRNUFS table ID:',b'MDRNUFS ' in fv)
print('Runtime writes and reboot persistence have not been tested.')
