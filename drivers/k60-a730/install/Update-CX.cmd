@echo off
setlocal EnableExtensions DisableDelayedExpansion
title K60 ARM64 - CX and SMMU diagnostics 0.4.0.10
if /i not "%PROCESSOR_ARCHITECTURE%"=="ARM64" goto unsupported
if not exist "%SystemDrive%\K60Persist\flat-only.tag" goto unsupported
reg query HKLM\SYSTEM\CurrentControlSet\Control\MiniNT >nul 2>&1 || goto unsupported
reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\K60G0730" >nul 2>&1 || goto unsupported
for %%F in (K60A730.inf K60A730.sys K60Board.sys K60A730.cat K60-Screen-ARM64.exe) do if not exist "%~dp0%%F" goto unsupported
echo Close any running K60-Screen window before continuing.
echo This updates the GPU diagnostic driver. No reboot or partition flash.
choice /c YN /m "Install on K60 PE"
if errorlevel 2 goto end
if not errorlevel 1 goto end
pnputil.exe /add-driver "%~dp0K60A730.inf" /install
set "rc=%errorlevel%"
echo PnPUtil result %rc%
if not "%rc%"=="0" goto end
pnputil.exe /enum-devices /deviceid "ACPI\K60G0730" /drivers
echo Check that the active version is 0.4.0.10. Staging alone does not prove activation.
start "" "%~dp0K60-Screen-ARM64.exe"
goto end
:unsupported
echo Requires K60 flat ARM64 PE and a complete extracted package.
:end
pause
