@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d %SystemDrive%\
if not exist K60-VM-UFS-COLD-ONLY exit /b 10
if not exist K60Persist\flat-only.tag exit /b 11
echo K60 UFS VM automatic test
call "%SystemDrive%\K60Persist\Prepare.cmd"
"%SystemDrive%\K60Guest.exe"
set "RC=%ERRORLEVEL%"
>>K60-GuestResult.log echo check=%RC%
if not "%RC%"=="0" goto :stop
start "" /wait "%SystemDrive%\K60Persist\K60State.exe" save
set "RC=%ERRORLEVEL%"
>>K60-GuestResult.log echo save=%RC%
:stop
wpeutil shutdown
exit /b %RC%
