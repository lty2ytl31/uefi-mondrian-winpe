#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build an ARM64 viewer without a full Windows SDK or an installed CRT.
set -euo pipefail
: "${MINGW_HEADERS:?Set MINGW_HEADERS to the directory containing windows.h}"
dest="${1:-out/winpe-performance/usb-ports}"
mkdir -p "$dest"
dest=$(cd "$dest" && pwd)
source_dir=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$dest/obj" "$dest/K60-USB"
cd "$dest/obj"

make_import_lib() {
    local dll=$1
    shift
    printf '%s\n' "LIBRARY $dll.dll" EXPORTS "$@" > "$dll.def"
    llvm-dlltool -m arm64 -d "$dll.def" -l "$dll.lib"
}
make_import_lib kernel32 CloseHandle CompareStringOrdinal CreateFileW CreateThread \
    DeviceIoControl ExitProcess GetLastError GetModuleHandleW GetTickCount \
    lstrcmpW lstrcpyW lstrcpynW lstrlenW Sleep
make_import_lib user32 BeginPaint CreateWindowExW DefWindowProcW DispatchMessageW \
    DrawTextW EndPaint FillRect GetClientRect GetMessageW InvalidateRect LoadCursorW \
    MessageBoxW PostQuitMessage RegisterClassW SendMessageW ShowWindow TranslateMessage wsprintfW
make_import_lib gdi32 CreateFontW DeleteObject GetStockObject SelectObject SetBkMode SetTextColor
make_import_lib cfgmgr32 CM_Get_Device_ID_ListW CM_Get_Device_IDW CM_Get_DevNode_Status CM_Locate_DevNodeW
make_import_lib setupapi SetupDiGetClassDevsW SetupDiDestroyDeviceInfoList \
    SetupDiEnumDeviceInterfaces SetupDiGetDeviceInterfaceDetailW
make_import_lib msvcrt memcpy memset
clang --target=aarch64-w64-windows-gnu -std=c11 -isystem "$MINGW_HEADERS" \
    -Os -ffreestanding -fno-stack-protector -Wall -Wextra -Werror \
    -c "$source_dir/winpe-usb-ports.c" -o ports.obj
lld-link /machine:arm64 /nodefaultlib /subsystem:windows /entry:UsbEntry \
    /opt:ref /Brepro /out:../K60-USB/K60-USB.exe ports.obj \
    kernel32.lib gdi32.lib user32.lib setupapi.lib cfgmgr32.lib msvcrt.lib
sed 's/\r*$//;s/$/\r/' "$source_dir/winpe-usb-start.cmd" > ../K60-USB/START.cmd
cd ..
sha256sum K60-USB/K60-USB.exe K60-USB/START.cmd > SHA256SUMS
cat SHA256SUMS
