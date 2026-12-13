#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare pinned DXVK and vkd3d-proton WDDM bridges in a separate build tree."""
from pathlib import Path
import hashlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request

here = Path(__file__).resolve().parent
work = Path(sys.argv[1]).resolve()
root = work / 'build/direct3d'
dist = work / 'dist'
dist.mkdir(parents=True,exist_ok=True)
root.mkdir(parents=True,exist_ok=True)
version = '10.0.28000.0'
layouts = {'kernelref':'kmd', 'ddi11':'umd/11', 'ddi12':'umd/12'}

def unpack():
    for line in (here/'d3d.lock').read_text().splitlines():
        name, digest, repo, rev = line.split()
        f = dist / (name.replace('/','_')+'.tar.gz')
        if not f.exists():
            with urllib.request.urlopen(f'https://codeload.github.com/{repo}/tar.gz/{rev}',timeout=120) as response:
                data = response.read()
            if hashlib.sha256(data).hexdigest() != digest: raise ValueError(repo)
            f.write_bytes(data)
        if hashlib.sha256(f.read_bytes()).hexdigest() != digest: raise ValueError(f)
        target = root/layouts.get(name,name)
        target.mkdir(exist_ok=True,parents=True)
        with tarfile.open(f) as tar:
            for m in tar:
                _,_,m.name = m.name.partition('/')
                if m.name: tar.extract(m,target,filter='data')

def edit(file, before, after):
    data = file.read_text()
    if data.count(before) != 1: raise RuntimeError(f'patch drift: {file}: {before[:40]}')
    file.write_text(data.replace(before,after))

def section(file, begin, end, replacement):
    s = file.read_text()
    a = s.index(begin)
    b = s.index(end,a)
    file.write_text(s[:a]+replacement+s[b:])

def prepare():
    unpack()
    # Keep the include search order used by the Windows kits under Linux.
    for folder in ['shared','km','um']:
        out = root/'kit'/folder
        out.mkdir(exist_ok=True,parents=True)
        for pack in ['wdk','sdk']:
            for f in (work/'tools'/pack/'c/Include'/version/folder).glob('*'):
                dest = out/f.name
                if not dest.exists(): dest.symlink_to(f.resolve())
    a,b = root/'umd/11',root/'umd/12'
    for v,folder,entry,args,anchor in [
            ('11',a,'a740_adapter.c','pArgs','    /* Initialize DXVK shader cache'),
            ('12',b,'adreno740_d3d12umd.cpp','pOpen','    /* Keep dwm.exe on our')]:
        path = folder/entry
        text = path.read_text()
        idx = text.index('__attribute__((visibility("default"))) HRESULT APIENTRY\nOpenAdapter10_2' if v=='11'
                         else 'extern "C" __declspec(dllexport) HRESULT APIENTRY OpenAdapter12(')
        path.write_text(text[:idx]+'#define K60_USER_MODE\n#include "caps.h"\n'+text[idx:])
        edit(path,anchor,'    struct k60_caps k60 = {0};\n'
             f'    if (!k60_open({args}->pAdapterCallbacks, {args}->hRTAdapter.handle, K60_CAP_D3D{v}, &k60))\n'
             '        return (HRESULT)0x887A0004L;\n'+anchor)
        df = folder/f'adreno740_d3d{v}umd.def'
        df.write_text(df.read_text().replace('adreno740_d3d','k60_d3d'))
    # Do not advertise the reference board's Iris decode / encode device.
    edit(a/'a740_device.c','*pArgs->ppfnRetrieveSubObject = a740_d11_retrieve_sub_object;',
         '*pArgs->ppfnRetrieveSubObject = NULL;')
    for f in [a/'a740_adapter.c',a/'a740_device.c',a/'a740_d3d11umd.rc',b/'adreno740_d3d12umd.cpp']:
        f.write_text(f.read_text().replace('Adreno 740','K60 experimental A730')
                     .replace('SharkyWoA / Qualcomm','K60 experimental port')
                     .replace('adreno740_d3d11umd','k60_d3d11umd').replace('31,0,128,0','0,1,0,0')
                     .replace('31.0.128.0','0.1.0.0'))
    section(b/'adreno740_d3d12umd.cpp','    a->chipId    = 0x43050A01U;', '    pOpen->hAdapter.pDrvPrivate',
            '    a->chipId = k60.chip;\n    a->gmemBytes = (uint32_t)k60.gmem;\n'
            '    a->maxFreqHz = k60.max_hz;\n    a->vaStart = k60.va_start;\n    a->vaSize = k60.va_size;\n\n')
    edit(b/'adreno740_d3d12umd.cpp','a->featureLevelOverride = A740ReadFlOverrideEnv();',
         'a->featureLevelOverride = 0;')
    loader = a/'a740_vk_bootstrap.c'
    section(loader,'    HMODULE m = LoadLibraryExA(dll_name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);',
            '\n}', '    return NULL;')
    vk = b/'a740_d12_vkd3d.c'
    edit(vk,'    return LoadLibraryA(dllName);','    return NULL;')
    section(vk,'        mod = LoadLibraryA("vulkan-1.dll");','\n    }',
            '        mod = NULL;\n        A740Vkd3dLogFail("LoadLibrary(local Turnip)", E_FAIL, icdErr);')
    for path in [loader,vk]:
        path.write_text(path.read_text().replace('LOAD_WITH_ALTERED_SEARCH_PATH','LOAD_LIBRARY_SEARCH_SYSTEM32'))
    for ext in ['c','h']:
        shutil.copy2(b/f'a740_d12_vkd3d.{ext}',root/'vkd/libs/vkd3d')
    for script,tree in [(a/'apply_dxvk_adreno740.py',root/'dxvk'),(b/'apply_vkd3d_wddm.py',root/'vkd')]:
        subprocess.run([sys.executable,script,tree],check=True)

ident = hashlib.sha256(b''.join((here/name).read_bytes() for name in ('d3d.py','d3d.lock','caps.h'))).hexdigest()
marker = root/'.prepared'
if not marker.exists():
    prepare()
    marker.write_text(ident)
elif marker.read_text() != ident:
    sys.exit('source inputs changed: move build/direct3d aside and prepare again')
for folder in ['11','12']:
    shutil.copy2(here/'caps.h',root/'umd'/folder)
