@echo off
setlocal
set "M=%SystemDrive%"
if not exist "%M%\K60-VM-GT9916-PNP" exit /b 1
wpeinit
call "%M%\K60Persist\Prepare.cmd"
ping -n 8 127.0.0.1 >nul
(
for %%D in (K60T9916 K60G0730) do (
  pnputil /enum-devices /instanceid "ACPI\%%D\0" /drivers /stack /services /resources /properties
  reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\%%D" /s
)
for %%D in (K60Touch K60A730 Wdf01000 WdfLdr K60Ufs) do sc query %%D
pnputil /enum-devices /problem
type "%M%\K60Persist\Touch.log"
) >"%M%\pnp.log" 2>&1
type "%M%\K60Persist\Touch.log"
start "" "%M%\K60GPU\K60-Screen-ARM64.exe"
ping -n 18 127.0.0.1 >nul
taskkill /f /im K60-Screen-ARM64.exe
call "%M%\K60Persist\Shutdown.cmd"
