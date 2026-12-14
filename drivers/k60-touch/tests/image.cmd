@echo off
setlocal
set "M=%SystemDrive%"
if not exist "%M%\K60-VM-GT9916-MAINT" exit /b 1
if not exist "%M%\K60-VM-IMAGES" exit /b 1
wpeinit
(
for %%T in (Base Imp Data All Merge NoTs Align Read) do (
  echo === %%T
  sc create K60Vm%%T type= kernel start= demand binPath= "%M%\K60Vm%%T.sys"
  sc start K60Vm%%T
  sc query K60Vm%%T
  sc stop K60Vm%%T
  sc delete K60Vm%%T
)
sc query WdfLdr
sc query Wdf01000
) >"%M%\images.log" 2>&1
type "%M%\images.log"
"%M%\Check.exe" >"%M%\gestures.log" 2>&1
>>"%M%\gestures.log" echo result=%ERRORLEVEL%
wpeutil shutdown
