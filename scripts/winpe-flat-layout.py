#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Generate only the flat-boot overlay, never edit the vendor tree or an existing image."""
import argparse
from hashlib import sha256
from pathlib import Path
import shutil

hashes = {
    'StartAllBack/WinPE initialization.ps1': '96011ede7238cdc93f6c2d2a30ca31808e1b06c23eee3816fdea0f20fc699ce4',
    'StartAllBack/StartUp.cmd': 'ba4b362cb3171280b8c61f00f2d9cefc6aafbf3ef7172073916e6c00f95c8532',
    'StartAllBack/regedit.cmd': '16a789b2b8959e500b271ac71811c2ee77b00e25fead811f2b32c68060b0847a',
    'StartAllBack/username.bat': 'abcee6eaaa9a1b7403062a99c04588cd8d53c2bf58d8e45a80912fd2efd3c91d',
    'StartAllBack/Shutdown.bat': 'b01b50415888e7520677135cbda6c98ec1125b1946c9a7cfba1e443f1ae134b4',
    'StartAllBack/Restart.bat': '4c9df64eee7c433c6646a0d72936fd0469b14c89168239f5bce7424d75572577',
    'StartAllBack/StartAllBack.ps1': '41065696ffaca6728012f3ffecb2ffd9f8e54d6a44908d4cb1eecba9e5dffaa4',
    'imdisk/imdisk.cmd': 'd350bd84b640bcf267f1abb550da58de737b2e1fb2c6ad5375205b0102ef4b0c'
}

def write(path, data, enc='ascii'):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes((data.rstrip('\n')+'\n').replace('\n','\r\n').encode(enc))

def build(source, exe, target):
    original = source/'Program Files'
    for file, digest in hashes.items():
        if sha256((original/file).read_bytes()).hexdigest() != digest:
            raise ValueError(f'Unrecognized BYDJ 4.0.3 startup input: {file}')
    if not exe.is_file() or source.resolve() in target.resolve().parents:
        raise ValueError('Specify an independent new output directory and built state tool')
    target.mkdir(parents=True, exist_ok=False)
    persist = target/'K60Persist'
    for name in ['Files', 'Apps']:
        (persist/name).mkdir(parents=True)
    shutil.copyfile(exe, persist/'K60State.exe')
    write(persist/'flat-only.tag','flat-v1')
    startup = target/'Program Files/StartAllBack'
    base = original/'StartAllBack'
    # Use a native synchronous boot step. Shell wrappers can discard process arguments.
    ini=source/'Windows/System32/winpeshl.ini'
    if sha256(ini.read_bytes()).hexdigest()!='a3ad66c7ea2a0bf1881225172d59ff0e681f02d09617d8986c422f339f13fec7':
        raise ValueError('Unexpected winpeshl.ini')
    after=r'%WINDIR%\System32\wpeinit.exe'
    command=r'%SYSTEMROOT%\System32\cmd.exe, /d /c %SYSTEMDRIVE%\K60Persist\Prepare.cmd'
    write(target/'Windows/System32/winpeshl.ini',ini.read_text('ascii').replace(after,after+'\n'+command))
    write(persist/'Prepare.cmd',r'''@echo off
setlocal
title K60 desktop settings
set "P=%SystemDrive%\K60Persist"
echo Preparing desktop settings
echo %date% %time% applying PE defaults>"%P%\boot.log"
reg.exe import "%ProgramFiles%\StartAllBack\StartAllBack.reg" >>"%P%\boot.log" 2>&1
call "%ProgramFiles%\StartAllBack\regedit.cmd" >>"%P%\boot.log" 2>&1
echo Restoring saved settings
start "" /wait "%P%\K60State.exe" restore
set "RC=%errorlevel%"
echo %date% %time% restore=%RC% >>"%P%\boot.log"
if "%RC%"=="0" start "" "%P%\K60State.exe" watch
exit /b 0''')
    init = (base/'WinPE initialization.ps1').read_text(encoding='utf-8-sig')
    before = '    Import-StartAllBackConfig\n    Start-ExplorerAndWait'
    if init.count(before) != 1:
        raise ValueError('Cannot find desktop initialization')
    write(startup/'WinPE initialization.ps1',init.replace(before,'    Start-ExplorerAndWait'),'utf-8-sig')
    # Do not re-run the SessionInfo cleaner, overwrite profiles or delete desktop metadata.
    lines=(base/'StartUp.cmd').read_text(encoding='ascii').splitlines()
    for n in [11,23,42,52,53,57]:
        lines[n-1]=''
    if 'regedit.cmd' not in (base/'StartUp.cmd').read_text(encoding='ascii').splitlines()[41]:
        raise ValueError('Unexpected late settings import')
    lines[16] = '    findstr /i /c:"www.aomeitech.com" "%SystemRoot%\\System32\\drivers\\etc\\hosts" >nul || '+lines[16].strip()
    for n, folder in [(24,r'Microsoft\Windows\WinX'),(50,'Google'),(51,r'Microsoft\Edge')]:
        lines[n-1] = '    if not exist "%USERPROFILE%\\AppData\\Local\\'+folder+'\\" '+lines[n-1].strip()
    lines[24] = '    if not exist "%USERPROFILE%\\AppData\\Roaming\\Microsoft\\Windows\\SendTo\\" '+lines[24].strip()
    for n in (44,45):
        lines[n-1] = '    if not exist "%SystemRoot%\\System32\\config\\K60State\\u-Keyboard Layout.hiv" '+lines[n-1].strip()
    # Retry the single-instance watcher if winpeshl has released its children.
    lines.insert(1,r'findstr /c:"restore=0" "%SystemDrive%\K60Persist\boot.log" >nul && start "" "%SystemDrive%\K60Persist\K60State.exe" watch')
    write(startup/'StartUp.cmd','\n'.join(lines))
    write(startup/'StartAllBack.ps1','# Session settings are kept by the flat edition.')
    # Seed files only when the destination is missing, including any preexisting user profile.
    reg=(base/'regedit.cmd').read_text(encoding='ascii').splitlines()
    reg[-1:] = ['popd','exit /b 0']
    reg.insert(1,r'reg.exe import "%ProgramFiles%\SYSTEM.reg"')
    for i,line in enumerate(reg):
        if line.lower().startswith('xcopy '):
            _,src,_,dest,_ = line.split('"',4)
            reg[i] = 'if not exist "'+dest+src.rsplit('\\',1)[-1]+'" '+line
    write(startup/'regedit.cmd','\n'.join(reg))
    # Do not rewrite a nonempty local machine name on every flat boot.
    username = (base/'username.bat').read_bytes()
    (startup/'username.bat').write_bytes(
        b'@findstr /i /c:"<ComputerName></ComputerName>" "%WINDIR%\\System32\\Unattend.xml" >nul || exit /b 0\r\n'+username)
    imdisk = (original/'imdisk/imdisk.cmd').read_text('ascii').splitlines()
    write(target/'Program Files/imdisk/imdisk.cmd','\n'.join(x for x in imdisk if 'rd /s' not in x.lower()))
    for action, operation in [('Save',None), ('Restart','Reboot'), ('Shutdown','Shutdown')]:
        text=r'''@echo off
start "" /wait "%SystemDrive%\K60Persist\K60State.exe" save
if errorlevel 1 (
  echo Incomplete settings save. Check Windows\System32\config\K60State\status.log.
  pause
  exit /b 1
)
'''
        if operation:
            text+='wpeutil '+operation+'\n'
            write(startup/(action+'.bat'),text)
        else:
            text+='echo Settings saved.\n'
        write(persist/(action+'.cmd'),text)
        write(target/'Users/Default/Desktop'/('K60-'+action+'.cmd'),text)
    write(persist/'Readme.txt',
          'Persistent NTFS flat PE. Use Apps and Files for portable software and data.\n'
          'Default SYSTEM desktop only. Use K60-Save before closing a session.\n'
          'Use K60-Restart or K60-Shutdown for a final settings save.\n'
          'Only selected user and vendor values are merged.\n'
          'System services, drivers installed at runtime, and Microsoft machine keys are excluded.\n'
          'A sudden loss of power may lose recent changes. Keep backups.\n'
          'Graphics tools are in \\K60GPU. Test only, not for production use.')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('source','exe','target'):
        p.add_argument(name,type=Path)
    build(**vars(p.parse_args()))
