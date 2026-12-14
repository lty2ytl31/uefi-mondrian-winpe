@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Only run on a disposable ARM64 PE in the host VM.
set "M=%SystemDrive%"
if not exist "%M%\K60-VM-GT9916-MAINT" exit /b 40
if not exist "%M%\K60Touch.inf" exit /b 41
if not exist "%M%\K60Touch.cat" exit /b 42
if not exist "%M%\K60Touch.sys" exit /b 43
if not exist "%M%\K60A730.inf" exit /b 58
if not exist "%M%\K60A730.sys" exit /b 59
if not exist "%M%\K60A730.cat" exit /b 60
call :install >"%M%\stage.log" 2>&1
set "RC=%ERRORLEVEL%"
>>"%M%\stage.log" echo result=%RC%
type "%M%\stage.log"
wpeutil shutdown
exit /b %RC%

:install
wpeinit
set "T="
for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
 if exist "%%D:\K60-VM-GT9916-TARGET" (
  if defined T exit /b 44
  set "T=%%D:"
 )
)
if not defined T exit /b 45
if /i "%T%"=="%M%" exit /b 46
if not exist "%T%\K60Persist\flat-only.tag" exit /b 47
if not exist "%T%\Windows\System32\drivers\K60Ufs.sys" exit /b 48
if not exist "%T%\K60GPU\Driver\K60A730.inf" exit /b 61
certutil -hashfile "%T%\Windows\INF\oem0.inf" SHA256 >"%M%\gpu.inf.hash" || exit /b 62
findstr /i /c:"89031a8d490b58e31b9b963306355d1cb8a417bb7e0ed7f05121452accc0bac8" "%M%\gpu.inf.hash" || exit /b 62
if exist "%T%\Windows\INF\oem2.inf" exit /b 63
md "%M%\scratch"
certutil -addstore -f Root "%M%\K60Test.cer" || exit /b 49
certutil -addstore -f TrustedPublisher "%M%\K60Test.cer" || exit /b 50
dism /English /Image:%T%\ /LogPath:%M%\old.log /ScratchDir:%M%\scratch /Remove-Driver /Driver:oem0.inf || exit /b 64
dism /English /Image:%T%\ /LogPath:%M%\gpu.log /ScratchDir:%M%\scratch /Add-Driver /Driver:%M%\K60A730.inf || exit /b 65
dism /English /Image:%T%\ /LogPath:%M%\add.log /ScratchDir:%M%\scratch /Add-Driver /Driver:%M%\K60Touch.inf || exit /b 51
dism /English /Image:%T%\ /LogPath:%M%\list.log /ScratchDir:%M%\scratch /Get-Drivers || exit /b 52
dism /English /Image:%T%\ /LogPath:%M%\info.log /ScratchDir:%M%\scratch /Get-DriverInfo /Driver:%M%\K60Touch.inf || exit /b 53
reg load HKLM\K60Stage "%T%\Windows\System32\config\SYSTEM" || exit /b 54
reg query HKLM\K60Stage\ControlSet001\Services\K60Touch /s
if errorlevel 1 (
 reg unload HKLM\K60Stage
 exit /b 66
)
reg query HKLM\K60Stage\ControlSet001\Services\K60A730 /s
set "ERR=%ERRORLEVEL%"
reg unload HKLM\K60Stage || exit /b 55
if not "%ERR%"=="0" exit /b 56
del "%T%\K60-VM-GT9916-TARGET"
if exist "%T%\K60-VM-GT9916-TARGET" exit /b 57
exit /b 0
