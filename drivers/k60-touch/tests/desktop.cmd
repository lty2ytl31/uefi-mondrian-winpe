@echo off
set "M=%SystemDrive%"
if not exist "%M%\K60-VM-GT9916-MAINT" exit /b 1
wpeinit
start "" "%M%\K60Touch.exe"
"%M%\Check.exe" >"%M%\gestures.log" 2>&1
>>"%M%\gestures.log" echo result=%ERRORLEVEL%
type "%M%\gestures.log"
ping -n 4 127.0.0.1 >nul
wpeutil shutdown
