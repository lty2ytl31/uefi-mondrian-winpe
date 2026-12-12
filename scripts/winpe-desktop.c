// SPDX-License-Identifier: BSD-2-Clause-Patent
// One-shot visual settings for the interactive ARM64 WinPE session.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>

static BOOL DisableEffect(UINT set, UINT get)
{
    BOOL enabled = TRUE;

    // DragFullWindows takes FALSE in uiParam, the other effects in pvParam.
    // Do not set SPIF_UPDATEINIFILE or overwrite the user's preferences.
    return SystemParametersInfoW(set, FALSE, NULL, SPIF_SENDCHANGE) &&
           SystemParametersInfoW(get, 0, &enabled, 0) && !enabled;
}

static BOOL DisableWindowAnimation(void)
{
    ANIMATIONINFO info = {sizeof(info), FALSE};

    if (!SystemParametersInfoW(SPI_SETANIMATION, sizeof(info), &info, SPIF_SENDCHANGE)) {
        return FALSE;
    }
    info.iMinAnimate = TRUE;
    return SystemParametersInfoW(SPI_GETANIMATION, sizeof(info), &info, 0) &&
           !info.iMinAnimate;
}

// The PE need only supply KERNEL32 and USER32, with no C runtime startup.
void WINAPI DesktopEntry(void)
{
    const WCHAR *command = GetCommandLineW();
    int length = lstrlenW(command);
    BOOL quiet = length >= 7 && lstrcmpiW(command + length - 7, L" /quiet") == 0;
    DWORD failed = 0;

    if (!DisableEffect(SPI_SETDRAGFULLWINDOWS, SPI_GETDRAGFULLWINDOWS)) {
        failed |= 1;
    }
    if (!DisableWindowAnimation()) {
        failed |= 2;
    }
    if (!DisableEffect(SPI_SETCLIENTAREAANIMATION, SPI_GETCLIENTAREAANIMATION)) {
        failed |= 4;
    }
    if (!DisableEffect(SPI_SETUIEFFECTS, SPI_GETUIEFFECTS)) {
        failed |= 8;
    }

    if (!quiet) {
        SYSTEM_INFO system;
        static WCHAR title[] = L"? 个逻辑处理器 · K60 PE";
        GetSystemInfo(&system);
        if (system.dwNumberOfProcessors > 0 && system.dwNumberOfProcessors <= 8) {
            title[0] = (WCHAR)(L'0' + system.dwNumberOfProcessors);
        }
        MessageBoxW(NULL, failed ?
                    L"部分设置未通过检查。可以尝试拖动窗口，观察是否只移动边框。" :
                    L"已关闭窗口实拖和界面动画。设置仅对本次会话生效。",
                    title, MB_OK | (failed ? MB_ICONWARNING : MB_ICONINFORMATION));
    }
    ExitProcess(failed);
}
