// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included only by the optional WinPE recheck build. The worker owns the
// process handle and scan. The window thread owns consent, trial and shown.
static Trial trial;
static RECT button;
static BOOL enabled, pressed, prompting;
static WCHAR consentId[MAX_DEVICE_ID_LEN];
static const WCHAR utility[] = L"X:\\Windows\\System32\\pnputil.exe";
static const WCHAR systemDir[] = L"X:\\Windows\\System32";
static HANDLE process;
static DWORD launched;
static WCHAR result[WIDTH];

static BOOL inPe(void)
{
    WCHAR path[MAX_PATH];
    static const WCHAR base[] = L"X:\\Windows\\Temp\\";
    DWORD n = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (n < ARRAYSIZE(base) || n >= ARRAYSIZE(path) ||
        CompareStringOrdinal(path, ARRAYSIZE(base)-1, base, ARRAYSIZE(base)-1,
                             TRUE) != CSTR_EQUAL) return FALSE;
    n = GetSystemDirectoryW(path, ARRAYSIZE(path));
    return n && n < ARRAYSIZE(path) &&
           CompareStringOrdinal(path, -1, systemDir, -1, TRUE) == CSTR_EQUAL &&
           GetFileAttributesW(utility) != INVALID_FILE_ATTRIBUTES;
}

// The caller already checked the ACPI\PNP0D10\ prefix. Accept only one
// instance component. No quotes, wildcards, slashes or additional options.
static BOOL validSuffix(const WCHAR *p)
{
    if (!*p) return FALSE;
    for (; *p; ++p)
        if (!((*p >= L'0' && *p <= L'9') || (*p >= L'A' && *p <= L'Z') ||
              (*p >= L'a' && *p <= L'z') || *p == L'_' || *p == L'&' || *p == L'-'))
            return FALSE;
    return TRUE;
}

static void identify(DEVINST node, const WCHAR *id, ULONG flags)
{
    if (!(flags & DN_STARTED) || (flags & DN_HAS_PROBLEM) ||
        lstrlenW(id) >= MAX_DEVICE_ID_LEN || !validSuffix(id + 13)) return;
    lstrcpyW(scan.id, id);
    CM_POWER_DATA p = {0};
    ULONG len = sizeof(p);
    if (CM_Get_DevNode_Registry_PropertyW(node, CM_DRP_DEVICE_POWER_DATA, NULL,
              &p, &len, 0) == CR_SUCCESS && len >= sizeof(p) &&
        p.PD_MostRecentPowerState >= PowerDeviceD0 &&
        p.PD_MostRecentPowerState <= PowerDeviceD3)
        scan.power = (unsigned)p.PD_MostRecentPowerState;
}

static void restart(void)
{
    static BOOL consumed;
    if (consumed) return;
    consumed = TRUE;
    if (!inPe() || classify(&scan.bus) != EMPTY || !scan.id[0] ||
        GetTickCount() - scan.started > GAP_MS) {
        lstrcpyW(result, L"最终检查未通过，未执行");
        return;
    }
    WCHAR cmd[MAX_DEVICE_ID_LEN + 96];
    wsprintfW(cmd, L"\"%s\" /restart-device \"%s\"", utility, scan.id);
    STARTUPINFOW si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi = {0};
    if (!CreateProcessW(utility, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, systemDir, &si, &pi)) {
        wsprintfW(result, L"PnPUtil 启动失败   错误 %lu", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    launched = GetTickCount();
    lstrcpyW(result, L"PnPUtil 正在执行，请勿再拔插");
}

static void pollResult(void)
{
    if (process) {
        DWORD code, wait = WaitForSingleObject(process, 0);
        if (wait == WAIT_TIMEOUT) {
            if (GetTickCount() - launched >= 15000)
                lstrcpyW(result, L"PnPUtil 超过 15 秒仍未退出，不重试");
        } else {
            if (wait != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &code))
                wsprintfW(result, L"读取返回码失败   错误 %lu", GetLastError());
            else if (code == ERROR_SUCCESS_REBOOT_REQUIRED)
                lstrcpyW(result, L"返回 3010   系统要求重启，工具不重启手机");
            else
                wsprintfW(result, L"PnPUtil 返回 %lu    请核对下方端口", code);
            CloseHandle(process);
            process = NULL;
        }
    }
    lstrcpyW(scan.result, result);
}

enum { RECHECK_NOW = 1, RESTART_ONCE = 2 };

static LRESULT evaluate(void)
{
    const WCHAR *target = trial.phase == WATCH ? shown.id : consentId;
    BOOL same = scan.id[0] && !lstrcmpW(scan.id, target);
    Phase was = trial.phase;
    DWORD now = GetTickCount();
    Topology view = scan.id[0] ? classify(&scan.bus) : INCOMPLETE;
    Phase next = advance(&trial, view, same, now, now - scan.started);
    if (next == CHECK_AGAIN) return RECHECK_NOW;
    if (was == CHECK_AGAIN && next == ISSUED) return RESTART_ONCE;
    return 0;
}

static BOOL available(void)
{
    return enabled && !prompting && canConfirm(&trial, GetTickCount());
}

static BOOL hit(LPARAM pos)
{
    int x = (short)LOWORD(pos), y = (short)HIWORD(pos);
    return available() && x >= button.left && x < button.right &&
           y >= button.top && y < button.bottom;
}

static void confirm(HWND hwnd, LPARAM pos)
{
    BOOL clicked = pressed && hit(pos);
    pressed = FALSE;
    if (!clicked) return;
    prompting = TRUE;
    lstrcpyW(consentId, shown.id);
    int answer = MessageBoxW(hwnd,
        L"请确认 U 盘已安全弹出并拔掉，只留集线器和鼠标。\n\n"
        L"点“是”后拔下整个 Type-C 转接头，等 3 秒插回。\n"
        L"两口持续未连接 10 秒时，尝试重启一次 USB 控制器。\n"
        L"USB 会短暂中断，失败可能要手动重启手机。\n\n"
        L"是否开始这一次测试？", L"K60 USB 重插测试",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    prompting = FALSE;
    // The modal loop can receive new samples while the prompt is open.
    if (answer == IDYES && available() && !lstrcmpW(consentId, shown.id))
        confirmTrial(&trial, GetTickCount());
    InvalidateRect(hwnd, NULL, FALSE);
}

static void actions(HDC dc, RECT rc, int h)
{
    const WCHAR *a = L"仅监测    请安全弹出并拔掉 U 盘，只留鼠标和集线器";
    const WCHAR *b = L"请使用原来的 05E3:0610 集线器和 18F8:1286 鼠标";
    WCHAR time[WIDTH];
    DWORD now = GetTickCount();
    button = rc;
    button.top = h;
    button.bottom = 2*h;
    switch (trial.phase) {
    case WATCH:
        if (!enabled) a = L"仅监测    请在 PE 中运行 START.cmd，检查 PnPUtil";
        else if (!shown.id[0]) a = L"仅监测    等待唯一的运行中 xHCI 控制器";
        else if (available()) {
            HBRUSH bg = CreateSolidBrush(RGB(0,95,83));
            if (bg) {
                FillRect(dc, &button, bg);
                DeleteObject(bg);
            }
            a = L"【点击此行】确认一次重插测试";
            b = L"点击后仍需确认    此时请勿拔掉转接头";
        } else if (classify(&shown.bus) != STORAGE) {
            a = L"仅监测    请保持 Type-C 连接，等绿色行出现";
            if (shown.reason[0]) b = shown.reason;
            else {
                wsprintfW(time, L"仅留原集线器和鼠标   稳定采样 %u/3", trial.samples);
                b = time;
            }
        }
        break;
    case ARMED:
        a = L"已确认    现在拔下整个 Type-C 转接头，等 3 秒插回";
        b = L"插回后保持连接    45 秒内未完成自动取消";
        break;
    case SETTLING:
        a = L"正在断开    拔下 3 秒后插回";
        b = L"等待两个根端口明确报告未连接";
        break;
    case COUNTDOWN: {
        DWORD ms = now - trial.since;
        wsprintfW(time, L"两口未连接    %lu 秒后复查并尝试一次重启",
                  ms < QUIET_MS ? (QUIET_MS - ms + 999) / 1000 : 0UL);
        a = time;
        b = L"拔下 3 秒后插回并保持连接    不要接 U 盘";
        break;
    }
    case CHECK_AGAIN:
        a = L"正在复查两个根端口";
        b = L"请保持转接头和鼠标连接";
        break;
    case ISSUED:
        a = shown.result[0] ? shown.result : L"正在请求重启一次 USB 控制器";
        b = classify(&shown.bus) == MOUSE_ONLY ?
            L"已看到集线器和鼠标    请移动鼠标验证" :
            L"尚未确认集线器和鼠标恢复    不再尝试";
        break;
    case RECONNECTED:
        a = L"已看到集线器和鼠标    跳过重启";
        b = L"请移动鼠标并拍照";
        break;
    case EXPIRED:
    case CANCELLED:
        a = trial.phase == EXPIRED ? L"等待超时    未执行重启" :
                                     L"设备或采样状态改变    未执行重启";
        b = L"请拍下此页和下方端口状态";
        break;
    }
    row(dc, rc, h, 1, RGB(255,255,255), a);
    row(dc, rc, h, 2, RGB(228,218,157), b);
}
