@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Run on the throw-away, flat ARM64 VM maintenance volume, never on the target.
set "M=%SystemDrive%"
if not exist "%M%\K60Ufs.inf" exit /b 20
if not exist "%M%\K60Ufs.sys" exit /b 21
if not exist "%M%\K60Ufs.cat" exit /b 22
if not exist "%M%\K60Test.cer" exit /b 23
if not exist "%M%\K60-VM-MAINT-ONLY" exit /b 24
echo K60 offline installation
call :deploy >"%M%\k60serv.log" 2>&1
set "RC=%ERRORLEVEL%"
type "%M%\k60serv.log"
echo K60 offline result %RC%
>>"%M%\k60serv.log" echo result=%RC%
wpeutil shutdown
exit /b %RC%

:deploy
wpeinit
echo wpeinit=%errorlevel%
rem DiskPart can block here waiting for VDS in networkless PE.
rem Only the unique offline volume marker selects the target.
set "T="
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
 if exist "%%D:\K60-VM-TARGET-97166D2" (
  if defined T exit /b 25
  set "T=%%D:"
 )
)
if not defined T exit /b 26
if /i "%T%"=="%M%" exit /b 27
if not exist "%T%\K60Persist\flat-only.tag" exit /b 28
if not exist "%T%\Windows\System32\config\SYSTEM" exit /b 29
echo Offline target %T%
md "%M%\scratch"
certutil -addstore -f Root "%M%\K60Test.cer" || exit /b 30
certutil -addstore -f TrustedPublisher "%M%\K60Test.cer" || exit /b 31
dism /English /Image:%T%\ /LogPath:%M%\add.log /ScratchDir:%M%\scratch /Add-Driver /Driver:%M%\K60Ufs.inf
set "D=%errorlevel%"
echo Add-Driver=%D%
if not "%D%"=="0" exit /b 32
dism /English /Image:%T%\ /LogPath:%M%\list.log /ScratchDir:%M%\scratch /Get-Drivers
set "D=%errorlevel%"
echo Get-Drivers=%D%
if not "%D%"=="0" exit /b 33
dism /English /Image:%T%\ /LogPath:%M%\info.log /ScratchDir:%M%\scratch /Get-DriverInfo /Driver:oem1.inf
set "D=%errorlevel%"
echo Get-DriverInfo=%D%
if not "%D%"=="0" exit /b 34
if not exist "%T%\Windows\System32\drivers\K60Ufs.sys" exit /b 35
reg load HKLM\K60Stage "%T%\Windows\System32\config\SYSTEM" || exit /b 36
call :configure
set "CFG=%ERRORLEVEL%"
reg unload HKLM\K60Stage || exit /b 37
if not "%CFG%"=="0" exit /b %CFG%
del "%T%\K60-VM-TARGET-97166D2"
if exist "%T%\K60-VM-TARGET-97166D2" exit /b 42
exit /b 0

:configure
set "S=HKLM\K60Stage\ControlSet001\Services"
reg query "%S%\K60Ufs" /s || exit /b 38
reg query "%S%\K60Ufs" /v Start | findstr /i /c:"0x0" || exit /b 39
rem Keep the original binary. No generic fallback on this dedicated image.
reg add "%S%\storufs" /v Start /t REG_DWORD /d 4 /f || exit /b 40
reg query "%S%\storufs" /v Start | findstr /i /c:"0x4" || exit /b 43
reg query "%S%\K60A730" /v Start || exit /b 41
exit /b 0
