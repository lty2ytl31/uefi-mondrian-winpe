#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Finish and check a *new* regular NTFS volume staged by the ARM64 VM."""
from pathlib import Path
import argparse,hashlib,re,subprocess,sys,tempfile
import hivex,pefile

def require(x,msg):
    if not x: raise ValueError(str(msg))

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for x in ('volume','kit','screen','work'): p.add_argument(x,type=Path)
    p.add_argument('--gpu-work',type=Path,required=True)
    p.add_argument('--finish-copy',action='store_true')
    args=p.parse_args()
    disk=args.volume
    require(not disk.is_symlink() and disk.is_file() and disk.stat().st_nlink==1 and
            disk.stat().st_size==16<<30 and disk.resolve().parent==args.work.resolve(),
            'use a private regular 16 GiB file in the work directory')
    def read(path): return subprocess.check_output(['ntfscat',disk,path])
    def ls(path):
        return subprocess.check_output(['ntfsls','-p',path,disk],text=True).splitlines()
    def install(path,data):
        with tempfile.NamedTemporaryFile(dir=args.work) as f:
            f.write(data);f.flush()
            subprocess.run(['ntfscp',disk,f.name,path],check=True)
        require(read(path)==data,path)
    paths=ls('/Windows/System32/DriverStore/FileRepository')
    dirs=[d for d in paths if re.fullmatch('k60touch[.]inf_arm64_[0-9a-f]{16}',d,re.I)]
    require(len(dirs)==1,dirs)
    repo='/Windows/System32/DriverStore/FileRepository/'+dirs[0]+'/'
    for ext in ('inf','cat','sys'):
        f='K60Touch.'+ext
        require(read(repo+f)==(args.kit/'package'/f).read_bytes(),f)
    gd=[n for n in paths if re.fullmatch('k60a730[.]inf_arm64_[0-9a-f]{16}',n,re.I)]
    require(len(gd)==1,gd)
    store='/Windows/System32/DriverStore/FileRepository/'+gd[0]+'/'
    package=args.gpu_work/'pe-install/package'
    for ext in ('inf','cat','sys'):
        f='K60A730.'+ext
        require(read(store+f)==(package/f).read_bytes(),f)
    def published(inf):
        names=[n for n in ls('/Windows/INF') if re.fullmatch('oem[0-9]+[.]inf',n,re.I)
               and read('/Windows/INF/'+n)==inf]
        require(len(names)==1,names)
        return names[0]
    tsname=published(read(repo+'K60Touch.inf'))
    gpuname=published(read(store+'K60A730.inf'))
    print('PASS Store INF SYS CAT, GT9916',tsname,'Adreno',gpuname)
    with tempfile.NamedTemporaryFile(dir=args.work) as f:
        f.write(read('/Windows/System32/config/SYSTEM'));f.flush()
        h=hivex.Hivex(f.name)
        def value(key,name):
            node=h.root()
            for piece in key.split('/'):
                node=h.node_get_child(node,piece)
                require(node,piece)
            v=h.node_get_value(node,name)
            require(v,name)
            return h.value_value(v)[1]
        service='ControlSet001/Services/K60Touch'
        require(value(service,'Start')==bytes([3,0,0,0]),'Start')
        require(value(service,'ImagePath').decode('utf-16le').rstrip('\0').lower().endswith(
            ('\\'+dirs[0]+'\\K60Touch.sys').lower()),'ImagePath')
        value('DriverDatabase/DeviceIds/ACPI/K60T9916',tsname)
        value('DriverDatabase/DeviceIds/ACPI/K60G0730',gpuname)
        image=value('ControlSet001/Services/K60A730','ImagePath').decode('utf-16le')
        require(image.rstrip('\0').lower().endswith(('\\'+gd[0]+'\\K60A730.sys').lower()),'GPU path')
        print('PASS GT9916 and A730 hardware IDs and service paths')
    for n in ('K60-VM-GT9916-TARGET','Check.exe','desktop.cmd','stage.cmd','K60-VM-GT9916-MAINT',
              'K60-VM-IMAGES','K60-VM-GT9916-PNP','pnp.log','images.log'):
        require(n not in ls('/'),n)
    require('osk.exe' in ls('/Windows/System32'),'screen keyboard')
    orig='/K60Persist/Prepare.cmd'
    act='/K60Persist/K60Touch.exe'
    gpu='/K60GPU/K60-Screen-ARM64.exe'
    link='/Users/Default/Desktop/K60-Screen.cmd'
    launch=b'@echo off\r\nstart "" "%SystemDrive%\\K60GPU\\K60-Screen-ARM64.exe"\r\n'
    startup=b'if exist "%P%\\K60Touch.exe" start "" "%P%\\K60Touch.exe"\r\n'
    exe=(args.kit/'K60Touch.exe').read_bytes()
    ui=args.screen.read_bytes()
    data=read(orig)
    base='/K60GPU/'
    tool='K60-Adreno730-PE-Setup-ARM64.exe'
    files={'Driver/'+f:(package/f).read_bytes() for f in
           ('K60A730.cat','K60A730.sys','K60A730.inf','K60Test.cer')}
    files['Tools/'+tool]=(args.gpu_work/tool).read_bytes()
    files['K60-Screen-ARM64.exe']=ui
    require(files['Driver/K60Test.cer']==(args.kit/'package/K60Test.cer').read_bytes(),'certificate')
    manifest=base+'SHA256SUMS'
    digests={}
    for line in read(manifest).decode('ascii').splitlines():
        checksum,path=line.split('  ./')
        require(path not in digests and '..' not in path and
                re.fullmatch('[A-Za-z0-9._/-]+',path),path)
        require(hashlib.sha256(read(base+path)).hexdigest()==checksum,path)
        digests[path]=checksum
    require(set(files)-{'K60-Screen-ARM64.exe'} <= set(digests),'GPU manifest')
    if args.finish_copy:
        require(b'K60Touch' not in data and data.endswith(b'exit /b 0\r\n') and
                b'K60State.exe" watch' in data and 'K60Touch.exe' not in ls('/K60Persist')
                and 'K60-Screen-ARM64.exe' not in ls('/K60GPU') and
                'K60-Screen.cmd' not in ls('/Users/Default/Desktop'),'already prepared or foreign volume')
        install(act,exe)
        for path,body in files.items():
            install(base+path,body)
            digests[path]=hashlib.sha256(body).hexdigest()
        message=read(base+'Readme.txt').replace(b'0.4.0.0',b'0.4.0.1')
        install(base+'Readme.txt',message)
        digests['Readme.txt']=hashlib.sha256(message).hexdigest()
        install(manifest,''.join(f'{digests[n]}  ./{n}\n' for n in sorted(digests)).encode())
        install(link,launch)
        install(orig,data[:-11]+startup+b'exit /b 0\r\n')
        data=read(orig)
    require(data.count(startup)==1 and b'K60State.exe" watch\r\n'+startup+b'exit /b 0\r\n' in data,
            'startup chain')
    require(read(act)==exe and read(gpu)==ui,'apps')
    for name,body in files.items():
        require(name in digests and read(base+name)==body,name)
    require(b'0.4.0.1' in read(base+'Readme.txt'),'version')
    print('PASS matching A730 package, single EXE, GPU manifest entries',len(digests))
    require(read(link)==launch,'screen launcher')
    print('PASS desktop shortcut opens the ARM64 screen test')
    require(not set(ls('/K60Persist'))&{'Touch.ini','Touch.log','Check.exe'},'dirty calibration')
    for path in (act,gpu,repo+'K60Touch.sys',store+'K60A730.sys'):
        data=read(path)
        image=pefile.PE(data=data)
        require(image.FILE_HEADER.Machine==0xaa64,path)
        if path.endswith('.sys'):
            require(not image.OPTIONAL_HEADER.DllCharacteristics&0x8000,'TS-aware kernel image')
        print('PASS ARM64',path,hashlib.sha256(data).hexdigest())
    print('PASS automatic launch after settings restore, no test inputs or saved orientation')
if __name__=='__main__': main()
