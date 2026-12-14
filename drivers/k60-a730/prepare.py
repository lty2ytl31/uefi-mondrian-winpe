#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Populate a private build directory. No system installation or device access."""
from pathlib import Path
import hashlib
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

work = Path(sys.argv[1]).resolve()
kernel_only = sys.argv[2:] == ['--kernel-only']
pe_driver = sys.argv[3:] == ['--pe-driver']
d7vk = sys.argv[2:] == ['--d7vk'] or sys.argv[3:] == ['--d7vk']
if '--d7vk' in sys.argv and not d7vk:
    sys.exit('usage: prepare.py WORK [BOOT.WIM] --d7vk')
dist = work/'dist'
tools = work/'tools'
for path in (dist,tools): path.mkdir(exist_ok=True,parents=True)
github = 'https://codeload.github.com/'
nuget = 'https://api.nuget.org/v3-flatcontainer/'
version = '10.0.28000.3231'
llvm = 'llvm-mingw-20261202-ucrt-ubuntu-22.04-x86_64'
pins = {
    'mesa.tar.gz': ('0f2ec0245930f6dfba3d5d182dd9ab8ccd7e2e36a9da008b511c37f171f2edce',
                    github+'chaotic-cx/mesa-mirror/tar.gz/3b45ed48e81f5237e66199add1d4aaa25150e270'),
    'umd.tar.gz': ('0fae2b45b5eae21250e396e2709d277a72c8bafc13415ed8e08973a687724bd0',
                   github+'SharkyWoA/Adreno740-UMD-Mesa/tar.gz/c33f57bd4a866bb2663ab90136973a48f9f06519'),
    'dx.tar.gz': ('522a4307bd2c1f637fdd65f4a81180afb8ca72284e44d9f6dabc3de7c15d4bbe',
                  github+'microsoft/DirectX-Headers/tar.gz/bd514ce9b0c3504610e27a5d51a2f9c31063c281'),
    'zlib.tar.gz': ('17e88863f3600672ab49182f217281b6fc4d3c762bde361935e436a95214d05c',
                    github+'madler/zlib/tar.gz/refs/tags/v1.3.1'),
    'llvm.tar.xz': ('a6e2251b0e80035795726afe6b8f5be7c095826ff28434188ce18c4b82f0802b',
                    f'https://github.com/mstorsjo/llvm-mingw/releases/download/20261202/{llvm}.tar.xz')
}
for kind, package, sha in [
        ('sdk','microsoft.windows.sdk.cpp','bd4d044d4ebde9841fcb89572f803ecf617f13740c433a87a5c1bab6e275fece'),
        ('wdk','microsoft.windows.wdk.arm64','c91f748d805909294c6d83e3ce921bbd86e090cbcfe2673695b10b4e7cb3eb14')]:
    pins[kind+'.nupkg'] = (sha,f'{nuget}{package}/{version}/{package}.{version}.nupkg')
if d7vk:
    pins = {'llvm.tar.xz': pins['llvm.tar.xz']}
elif kernel_only:
    pins = {n:p for n,p in pins.items() if n in ('sdk.nupkg','wdk.nupkg')}
elif pe_driver:
    pins = {n:p for n,p in pins.items()
            if n in ('sdk.nupkg','wdk.nupkg','llvm.tar.xz','zlib.tar.gz')}
for name,(sha,url) in pins.items():
    path = dist/name
    tmp = path if path.exists() else path.with_suffix('.part')
    if tmp != path:
        with urllib.request.urlopen(url,timeout=180) as r, tmp.open('wb') as f:
            shutil.copyfileobj(r,f)
    with tmp.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest() != sha: sys.exit(f'hash mismatch: {tmp}')
    if tmp != path: tmp.rename(path)
    print('verified',name,flush=True)
if not kernel_only and not (tools/'mingw').exists():
    with tarfile.open(dist/'llvm.tar.xz') as t:
        t.extractall(tools,filter='data')
    (tools/llvm).rename(tools/'mingw')
if pe_driver and not (work/'src/zlib').exists():
    src = work/'src'
    src.mkdir(exist_ok=True)
    with tarfile.open(dist/'zlib.tar.gz') as t:
        t.extractall(src,filter='data')
    (src/'zlib-1.3.1').rename(src/'zlib')
for kit in (() if d7vk else ('wdk','sdk')):
    tree = tools/kit
    if not tree.exists():
        with zipfile.ZipFile(dist/(kit+'.nupkg')) as z:
            for member in z.namelist():
                if member.startswith(('c/Include/','c/Lib/10.0.28000.0/km/ARM64/')):
                    z.extract(member,tree)
    for d in ('um','km','shared','km/crt'):
        for f in (tree/'c/Include/10.0.28000.0'/d).glob('*'):
            lower = f.with_name(f.name.lower())
            if not lower.exists() and not lower.is_symlink(): lower.symlink_to(f.name)

if len(sys.argv)>2 and not kernel_only and sys.argv[2] != '--d7vk':
    wim = Path(sys.argv[2])
    with wim.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest() != 'fdea3a3e88cd81d48af1fa74e1d7de71a3d0506a241df43ce3dc7169a3a24636':
            sys.exit('expected the original BYDJ V4.0.3 WIM')
    dst = work/'pe'
    dst.mkdir(exist_ok=True)
    files = """D3D12 D3D12Core D3DCompiler_47 DXCore KernelBase SHCore advapi32 apisetschema
        bcrypt cfgmgr32 combase comctl32 crypt32 d3d10_1 d3d11 d3d9 dxgi gdi32 gdi32full
        glu32 imm32 kernel32 msasn1 msimg32 msvcrt ntdll ole32 opengl32 psapi rpcrt4
        sechost setupapi shell32 shlwapi ucrtbase user32 version win32u winmm wintrust ws2_32"""
    if d7vk:
        files += ' ddraw'
        wow = work/'pe-x86'
        wow.mkdir(exist_ok=True)
        hosts = """DXCore KernelBase SHCore advapi32 cfgmgr32 combase ddraw gdi32 gdi32full
            kernel32 ntdll ole32 rpcrt4 sechost setupapi ucrtbase user32 win32u"""
        subprocess.run(['wimlib-imagex','extract',wim,'1',
                        *[f'/Windows/SysWOW64/{n}.dll' for n in hosts.split()],
                        '--dest-dir='+str(wow),'--no-acls','--no-attributes'],check=True)
    subprocess.run(['wimlib-imagex','extract',wim,'1',*[f'/Windows/System32/{n}.dll' for n in files.split()],
                    '--dest-dir='+str(dst),'--no-acls','--no-attributes'],check=True)
