@echo off
setlocal EnableExtensions
if /I not "%SystemDrive%"=="X:" goto :wrongdrive
set "work=X:\Windows\Temp\K60USB-%RANDOM%-%RANDOM%"
mkdir "%work%" || goto :failed
copy /b /-y "%~dp0K60-USB.exe" "%work%\K60-USB.exe" >nul || goto :failed
cd /d "%work%" || goto :failed
start "" "%work%\K60-USB.exe" || goto :failed
exit /b 0

:wrongdrive
echo Run this launcher inside the K60 WinPE desktop on X: only.
pause
exit /b 1

:failed
echo Could not copy or start K60-USB.exe on X:.
pause
exit /b 2
