#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check imports of the actual linked ARM64 test image against BYDJ PE."""
import hashlib
from pathlib import Path
import subprocess
import sys
import pefile

if not __debug__:
    sys.exit("assertions must be enabled")
work, wim = (Path(arg).resolve() for arg in sys.argv[1:])
with wim.open('rb') as f:
    digest = hashlib.file_digest(f,'sha256').hexdigest()
if digest != 'fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636':
    sys.exit('expected original BYDJ PE V4.0.3')
print('BYDJ PE V4.0.3 boot.wim',digest)


def arm64(data, directories):
    pe = pefile.PE(data=data,fast_load=True)
    assert pe.FILE_HEADER.Machine == 0xaa64
    pe.parse_data_directories(directories=directories)
    return pe


libraries = {}
for path in ['ntoskrnl.exe','hal.dll','drivers/cng.sys','drivers/dxgkrnl.sys','drivers/dxgmms2.sys']:
    data = subprocess.check_output(['wimlib-imagex','extract',wim,'1',
                                    '/Windows/System32/'+path,'--to-stdout'])
    module = arm64(data,[0])
    name = Path(path).name
    assert name not in libraries
    libraries[name] = {s.name.decode():s.forwarder for s in module.DIRECTORY_ENTRY_EXPORT.symbols
                       if s.name and s.address}
    print('ARM64',name,hashlib.sha256(data).hexdigest())


def check(module, name):
    path = []
    while True:
        key = module+'!'+name
        assert key not in path and len(path) < 16
        path.append(key)
        forward = libraries[module][name]
        if not forward:
            print(' -> '.join(path))
            return
        stem,name = forward.decode().rsplit('.',1)
        matches = [m for m in libraries if stem.lower() in (m,Path(m).stem)]
        assert len(matches) == 1
        module = matches[0]


fixture = arm64((work/'checks/first.dll').read_bytes(),[1,13])
assert not getattr(fixture,'DIRECTORY_ENTRY_DELAY_IMPORT',None)
seen = set()
for descriptor in fixture.DIRECTORY_ENTRY_IMPORT:
    module = descriptor.dll.decode().lower()
    for entry in descriptor.imports:
        assert entry.name
        name = entry.name.decode()
        check(module,name)
        seen.add(name)
assert {'ExGetSystemFirmwareTable','ExEnumerateSystemFirmwareTables','BCryptHash',
        'MmAllocateContiguousMemorySpecifyCache','KeStallExecutionProcessor'} <= seen
print(f'{len(seen)} kernel imports resolved. Static imports only. No loading or device access.')
