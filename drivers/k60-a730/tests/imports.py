#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Audit static imports and the WDDM dispatch names against extracted WinPE files."""
from functools import cache
from pathlib import Path
import re
import struct
import sys
import pefile

work = Path(sys.argv[1])
libs = {p.name.lower():p for p in (work/'pe').glob('*') if p.is_file()}
machine = 0xaa64
legacy = None
if '--d7vk' in sys.argv:
    if len(sys.argv) != 4 or sys.argv[2] != '--d7vk' or sys.argv[3] not in ('arm64','x86'):
        sys.exit('usage: imports.py WORK --d7vk arm64|x86')
    legacy = sys.argv[3]

def read(p):
    pe = pefile.PE(str(p), fast_load=True)
    if pe.FILE_HEADER.Machine != machine:
        raise ValueError(f'{p.name} has the wrong machine for {machine:#x}')
    return pe

def schema():
    pe = read(libs['apisetschema.dll'])
    data = next(s for s in pe.sections if s.Name.startswith(b'.apiset')).get_data()
    version, size, _, n, start, _, _ = struct.unpack_from('<7I', data)
    if version != 6 or size > len(data):
        raise ValueError('unsupported API set schema')
    def text(pos,length):
        return data[pos:pos+length].decode('utf-16-le').lower()
    result, families = {}, {}
    for i in range(n):
        _, p, l, hashed, vp, count = struct.unpack_from('<6I', data, start + 24*i)
        for j in range(count):
            _, _, alias, v, length = struct.unpack_from('<5I', data, vp+20*j)
            if not alias and length:
                contract, host = text(p,l), text(v,length)
                result[contract+'.dll'] = host
                # Schema v6 stores a hashed prefix excluding the final revision.
                # Only resolve older revisions if that exact prefix is unique.
                key, _, rev = contract.rpartition('-')
                if rev.isdecimal() and key == text(p,hashed):
                    families.setdefault(key, set()).add((int(rev),host))
    return result, families

api, families = schema()
if legacy == 'x86':
    # The API set namespace comes from the native image. Resolve each actual
    # export and forwarder only in the corresponding SysWOW64 snapshot.
    machine = 0x14c
    libs = {p.name.lower():p for p in (work/'pe-x86').glob('*.dll')}

@cache
def exports(dll):
    f = read(libs[dll])
    f.parse_data_directories(directories=[0])
    table = {}
    for s in f.DIRECTORY_ENTRY_EXPORT.symbols:
        if not s.address: continue
        table['#'+str(s.ordinal)] = s.forwarder
        if s.name: table[s.name.decode()] = s.forwarder
    return table

def resolve(dll, name):
    for _ in range(12):
        dll = dll.lower()
        if not dll.endswith('.dll'): dll += '.dll'
        if dll in api:
            dll = api[dll]
        else:
            key, _, rev = dll[:-4].rpartition('-')
            matches = families.get(key, set())
            if rev.isdecimal() and len(matches) == 1:
                current, host = next(iter(matches))
                if int(rev) <= current: dll = host
        if dll not in libs: return dll+' (need DLL)'
        if name not in exports(dll): return dll+'!'+name+' (missing)'
        target = exports(dll)[name]
        if not target: return None
        dll, name = target.decode().rsplit('.',1)
    return 'forwarder loop'

bad = set()
checks = {'vulkan_freedreno.dll':['vk_icdNegotiateLoaderICDInterfaceVersion',
                                  'vk_icdGetInstanceProcAddr','vk_icdGetPhysicalDeviceProcAddr'],
          'k60-check.exe':[]}
if '--graphics' in sys.argv:
    checks.update({'k60_d3d11umd.dll':['OpenAdapter10_2'],
                   'k60_d3d12umd.dll':['OpenAdapter12'],
                   'k60_zink.dll':['DrvCreateContext','DrvSetContext','DrvGetProcAddress','DrvSwapBuffers'],
                   'vulkan-1.dll':['vkCreateInstance','vkGetInstanceProcAddr','vkCreateDevice']})
if '--offscreen' in sys.argv:
    checks.pop('k60-check.exe')
    checks['K60-Vulkan-ARM64.exe']=[]
elif '--installer' in sys.argv:
    # The driver installer ships no user-mode graphics stack.
    checks = {Path(sys.argv[sys.argv.index('--installer')+1]).resolve():[]}
elif '--portable' in sys.argv:
    exe = Path(sys.argv[sys.argv.index('--portable')+1]).resolve()
    checks[exe] = []
if '--compat' in sys.argv:
    checks.update({'compat/d3d8.dll':['Direct3DCreate8'],
                   'compat/d3d9.dll':['Direct3DCreate9','Direct3DCreate9Ex'],
                   'compat/d3d10core.dll':['D3D10CoreCreateDevice'],
                   'compat/d3d11.dll':['D3D11CreateDevice'],
                   'compat/dxgi.dll':['CreateDXGIFactory1']})
if legacy:
    # Only the ten named proxies in D7VK v2.5 ddraw_main.cpp use system ddraw.
    forwarded = ('DirectDrawCreate DirectDrawCreateEx DirectDrawCreateClipper '
                 'AcquireDDThreadLock ReleaseDDThreadLock DllCanUnloadNow '
                 'DirectDrawEnumerateA DirectDrawEnumerateW DirectDrawEnumerateExA '
                 'DirectDrawEnumerateExW').split()
    errors = [resolve('ddraw.dll', name) for name in forwarded]
    print(legacy, 'system DirectDraw resolved', errors.count(None), 'of', len(errors))
    bad.update(filter(bool,errors))
    checks = {f'd7vk/{legacy}/ddraw.dll':forwarded+['DllGetClassObject'],
              f'd7vk/{legacy}/vulkan-1.dll':['vkCreateInstance','vkGetInstanceProcAddr','vkCreateDevice']}
for filename, required in checks.items():
    if filename == 'compat/d3d8.dll':
        # Only this separate group may link against app-local DXVK DLLs.
        libs.update({f.name.lower():f for f in (work/'artifacts/compat').glob('*.dll')})
        exports.cache_clear()
    pe = read(work/'artifacts'/filename)
    pe.parse_data_directories(directories=[0,1,13])
    if required:
        present = {s.name.decode() for s in pe.DIRECTORY_ENTRY_EXPORT.symbols if s.name and s.address}
        if set(required)-present:
            bad.add(f'{filename} missing {set(required)-present}')
    imports = [(imp.dll.decode(), s.name.decode() if s.name else '#'+str(s.ordinal))
               for kind in ['DIRECTORY_ENTRY_IMPORT','DIRECTORY_ENTRY_DELAY_IMPORT']
               for imp in getattr(pe,kind,[]) for s in imp.imports]
    errors = [resolve(dll,name) for dll,name in imports]
    print(str(filename) if not isinstance(filename,Path) else filename.name,
          'resolved', errors.count(None), 'of', len(errors), 'static/delay imports')
    bad.update(filter(bool,errors))
if '--installer' not in sys.argv and not legacy:
    source = work/'src/mesa/src/freedreno/drm/wddm'
    calls = set(re.findall(r'"(D3DKMT\w+)"', (source/'fd_wddm.c').read_text() +
                           (source/'query.inc').read_text()))
    if not calls: raise ValueError('D3DKMT call sites not found')
    functions = [resolve('gdi32.dll', name) for name in calls]
    print('GDI32 D3DKMT resolved', functions.count(None), 'of',len(calls))
    bad.update(filter(bool,functions))
if bad: sys.exit('\n'.join(sorted(bad)))
print('Import check only. Runtime behavior depends on WinPE and the active WDDM driver.')
