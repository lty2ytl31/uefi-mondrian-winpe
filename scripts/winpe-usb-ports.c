// SPDX-License-Identifier: BSD-2-Clause-Patent
// WinPE USB viewer. Only the separate --recheck build can invoke PnPUtil.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stddef.h>
#include <winioctl.h>
#include <initguid.h>
#include <usbioctl.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#ifdef K60_RECHECK
#include <string.h>
#include "winpe-usb-guard.h"
_Static_assert(NoDeviceConnected == 0 && DeviceConnected == 1, "USB status mapping");
#endif

#define SAMPLE_READY (WM_APP + 1)
#define HISTORY 9
#define WIDTH 112
#define MAX_LINES 12

typedef struct {
    unsigned count;
    WCHAR lines[MAX_LINES][WIDTH];
#ifdef K60_RECHECK
    Bus bus;
    DWORD started;
    WCHAR id[MAX_DEVICE_ID_LEN], result[WIDTH], reason[WIDTH];
    unsigned power, ownerDepth, repeated;
#endif
} SNAPSHOT;

// One polling thread builds a complete snapshot. SendMessage waits for the
// window thread to finish the copy before the next scan starts.
static SNAPSHOT scan, shown;
static WCHAR history[HISTORY][WIDTH];
static unsigned entries, ticks;
static DWORD start;
static HWND window;
#ifdef K60_RECHECK
static void row(HDC, RECT, int, unsigned, COLORREF, const WCHAR *);
#include "winpe-usb-recheck.inc"
#endif

static void line(const WCHAR *text)
{
    if (scan.count < MAX_LINES)
        lstrcpynW(scan.lines[scan.count++], text, WIDTH);
}

#ifdef K60_RECHECK
#include "winpe-usb-checks.inc"
#endif

static void issue(const WCHAR *text)
{
#ifdef K60_RECHECK
    scan.bus.error = 1;
    if (!scan.reason[0]) lstrcpynW(scan.reason, text, WIDTH);
#endif
    line(text);
}

static const WCHAR *state(unsigned status)
{
    static const WCHAR *const labels[] = {
        L"未连接", L"已连接", L"枚举失败", L"设备故障", L"过流",
        L"电力不足", L"带宽不足", L"集线器层数超限", L"旧集线器",
        L"枚举中", L"复位中"
    };
    return status < ARRAYSIZE(labels) ? labels[status] : L"未知状态";
}

static void controller(void)
{
    static WCHAR ids[16384];
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    CONFIGRET r = CM_Get_Device_ID_ListW(L"ACPI", ids, ARRAYSIZE(ids), flags);
    WCHAR text[WIDTH];
    if (r != CR_SUCCESS) {
        wsprintfW(text, L"xHCI   无法查询 ACPI   CR %lu", r);
        line(text);
        return;
    }
    for (WCHAR *p = ids; *p; p += lstrlenW(p) + 1) {
        if (lstrlenW(p) < 13 || CompareStringOrdinal(p, 13, L"ACPI\\PNP0D10\\", 13, TRUE) != CSTR_EQUAL)
            continue;
#ifdef K60_RECHECK
        for (WCHAR *q = p + lstrlenW(p) + 1; *q; q += lstrlenW(q) + 1) {
            if (lstrlenW(q) >= 13 && CompareStringOrdinal(q, 13, L"ACPI\\PNP0D10\\", 13, TRUE) == CSTR_EQUAL) {
                issue(L"xHCI   发现多个控制器");
                return;
            }
        }
#endif
        DEVINST node;
        ULONG flagsOut, problem;
        r = CM_Locate_DevNodeW(&node, p, CM_LOCATE_DEVNODE_NORMAL);
        if (r == CR_SUCCESS)
            r = CM_Get_DevNode_Status(&flagsOut, &problem, node, 0);
        if (r != CR_SUCCESS)
            wsprintfW(text, L"xHCI   状态读取失败   CR %lu", r);
        else {
#ifdef K60_RECHECK
            identify(node, p, flagsOut);
            if (!(flagsOut & DN_HAS_PROBLEM)) problem = 0;
#endif
            wsprintfW(text, L"xHCI   %s   问题码 %lu   状态 %08lX",
                      flagsOut & DN_STARTED ? L"运行中" : L"未启动", problem, flagsOut);
        }
        line(text);
#ifdef K60_RECHECK
        if (scan.power) {
            wsprintfW(text, L"xHCI   Windows 最近电源状态 D%u", scan.power - PowerDeviceD0);
            line(text);
        }
#endif
        return;
    }
    line(L"xHCI   未发现 ACPI PNP0D10");
}

static void ports(HANDLE hub, const WCHAR *name, BOOL root)
{
    USB_NODE_INFORMATION info = {0};
    DWORD bytes;
    WCHAR text[WIDTH];
    info.NodeType = UsbHub;
    if (!DeviceIoControl(hub, IOCTL_USB_GET_NODE_INFORMATION, &info, sizeof(info),
                         &info, sizeof(info), &bytes, NULL)) {
        wsprintfW(text, L"%s   集线器查询失败   错误 %lu", name, GetLastError());
        issue(text);
        return;
    }
    unsigned n = info.u.HubInformation.HubDescriptor.bNumberOfPorts;
    if (bytes < offsetof(USB_NODE_INFORMATION, u.HubInformation.HubDescriptor.bNumberOfPorts) + 1 || !n) {
        wsprintfW(text, L"%s   端口数量无效", name);
        issue(text);
        return;
    }
#ifdef K60_RECHECK
    if (root) {
        ++scan.bus.roots;
        if (n != 2) {
            scan.bus.error = 1;
            wsprintfW(scan.reason, L"根端口应为 2 个，实际 %u 个", n);
        }
    } else ++scan.bus.hubs;
    scan.bus.expected += n;
#endif
    for (unsigned i = 1; i <= n && scan.count < MAX_LINES; ++i) {
        union {
            USB_NODE_CONNECTION_INFORMATION_EX conn;
            BYTE data[sizeof(USB_NODE_CONNECTION_INFORMATION_EX) + 30 * sizeof(USB_PIPE_INFO)];
        } q = {0};
        q.conn.ConnectionIndex = i;
#ifdef K60_RECHECK
        q.conn.ConnectionStatus = (USB_CONNECTION_STATUS)-1;
#endif
        if (!DeviceIoControl(hub, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX,
                             &q, sizeof(q), &q, sizeof(q), &bytes, NULL)) {
            wsprintfW(text, L"%s P%u  查询失败   错误 %lu", name, i, GetLastError());
        } else if (bytes < sizeof(q.conn)) {
            wsprintfW(text, L"%s P%u  应答过短   %lu B", name, i, bytes);
        } else {
            unsigned s = q.conn.ConnectionStatus;
#ifdef K60_RECHECK
            if (!checkedReply(hub, name, i, &q.conn)) scan.bus.error = 1;
            observePort(&scan.bus, root, i, s, q.conn.DeviceIsHub,
                        q.conn.DeviceDescriptor.idVendor, q.conn.DeviceDescriptor.idProduct,
                        q.conn.CurrentConfigurationValue);
#endif
            if (!root && s == NoDeviceConnected)
                continue;
            if (s == DeviceConnected) {
                wsprintfW(text, L"%s P%u  %s  %04X:%04X   配置 %u", name, i,
                          q.conn.DeviceIsHub ? L"集线器" : L"已连接",
                          (unsigned)q.conn.DeviceDescriptor.idVendor,
                          (unsigned)q.conn.DeviceDescriptor.idProduct,
                          (unsigned)q.conn.CurrentConfigurationValue);
            } else {
                wsprintfW(text, L"%s P%u  %s (%u)", name, i, state(s), s);
            }
        }
        line(text);
    }
}

static void hubs(void)
{
    HDEVINFO list = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_USB_HUB, NULL, NULL,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    WCHAR text[WIDTH];
    if (list == INVALID_HANDLE_VALUE) {
        wsprintfW(text, L"集线器列表错误 %lu", GetLastError());
        issue(text);
        return;
    }
    // Prioritize the root so a large downstream hub cannot hide its ports.
    for (int root = 1; root >= 0; --root) {
        unsigned number = 0;
        for (DWORD i = 0; scan.count < MAX_LINES; ++i) {
            SP_DEVICE_INTERFACE_DATA iface = { .cbSize = sizeof(iface) };
            if (!SetupDiEnumDeviceInterfaces(list, NULL, &GUID_DEVINTERFACE_USB_HUB, i, &iface)) {
                DWORD err = GetLastError();
                if (err != ERROR_NO_MORE_ITEMS) {
                    wsprintfW(text, L"集线器枚举错误 %lu", err);
                    issue(text);
                }
                break;
            }
            static union {
                SP_DEVICE_INTERFACE_DETAIL_DATA_W detail;
                BYTE storage[4096];
            } path;
            SP_DEVINFO_DATA dev = { .cbSize = sizeof(dev) };
            path.detail.cbSize = sizeof(path.detail);
            if (!SetupDiGetDeviceInterfaceDetailW(list, &iface, &path.detail, sizeof(path),
                                                   NULL, &dev)) {
                if (root) {
                    wsprintfW(text, L"集线器路径错误 %lu", GetLastError());
                    issue(text);
                }
#ifdef K60_RECHECK
                scan.bus.error = 1;
                if (!scan.reason[0]) lstrcpyW(scan.reason, L"第二轮集线器路径读取失败");
#endif
                continue;
            }
            WCHAR id[MAX_DEVICE_ID_LEN];
            if (CM_Get_Device_IDW(dev.DevInst, id, ARRAYSIZE(id), 0) != CR_SUCCESS) {
                if (root) issue(L"集线器标识读取失败");
#ifdef K60_RECHECK
                scan.bus.error = 1;
                if (!scan.reason[0]) lstrcpyW(scan.reason, L"第二轮集线器标识读取失败");
#endif
                continue;
            }
            BOOL isRoot = (lstrlenW(id) >= 12 &&
                           CompareStringOrdinal(id, 12, L"USB\\ROOT_HUB", 12, TRUE) == CSTR_EQUAL);
            if (isRoot != root)
                continue;
#ifdef K60_RECHECK
            if (root && !ownsRoot(dev.DevInst, path.detail.DevicePath))
                scan.bus.error = 1;
#endif
            WCHAR name[24];
            wsprintfW(name, root ? L"根%u" : L"外接%u", ++number);
            // USBView opens the hub interface with GENERIC_WRITE. Only
            // GET_NODE_INFORMATION and GET_NODE_CONNECTION_INFORMATION_EX
            // are issued. No disk handle is opened.
            HANDLE h = CreateFileW(path.detail.DevicePath, GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) {
                wsprintfW(text, L"%s   打开失败   错误 %lu", name, GetLastError());
                issue(text);
                continue;
            }
            ports(h, name, isRoot);
            CloseHandle(h);
        }
        if (root && !number)
            line(L"根集线器未出现");
    }
#ifdef K60_RECHECK
    if (scan.count >= MAX_LINES) {
        scan.bus.error = 1;
        lstrcpyW(scan.reason, L"设备列表超出显示上限，未完整扫描");
    }
#endif
    SetupDiDestroyDeviceInfoList(list);
}

static DWORD WINAPI poller(void *unused)
{
    (void)unused;
    for (;;) {
#ifdef K60_RECHECK
        memset(&scan, 0, sizeof(scan));
        scan.started = GetTickCount();
        pollResult();
#else
        scan.count = 0;
#endif
        controller();
        hubs();
#ifdef K60_RECHECK
        explainScan();
        LRESULT action = SendMessageW(window, SAMPLE_READY, 0, 0);
        if (action == RECHECK_NOW) continue;
        if (action == RESTART_ONCE) restart();
#else
        SendMessageW(window, SAMPLE_READY, 0, 0);
#endif
        Sleep(500);
    }
}

static void record(const WCHAR *text, DWORD seconds)
{
    for (unsigned i = HISTORY - 1; i; --i)
        lstrcpyW(history[i], history[i - 1]);
    wsprintfW(history[0], L"%lus    ", seconds);
    int prefix = lstrlenW(history[0]);
    lstrcpynW(history[0] + prefix, text, WIDTH - prefix);
    if (entries < HISTORY) ++entries;
}

static void update(void)
{
    DWORD seconds = (GetTickCount() - start) / 1000;
    ++ticks;
    for (unsigned i = scan.count; i; --i) {
        unsigned j = i - 1;
        if (j >= shown.count || lstrcmpW(shown.lines[j], scan.lines[j]))
            record(scan.lines[j], seconds);
    }
    if (scan.count < shown.count)
        record(L"设备列表缩短", seconds);
    shown = scan;
    InvalidateRect(window, NULL, FALSE);
}

static void row(HDC dc, RECT rc, int h, unsigned index, COLORREF color, const WCHAR *s)
{
    rc.left += h / 2;
    rc.right -= h / 2;
    rc.top += h * index;
    rc.bottom = rc.top + h;
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static void paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC dc = BeginPaint(hwnd, &ps);
    GetClientRect(hwnd, &rc);
    int h = min(rc.bottom / 26, rc.right / 22);
    if (h < 12) h = 12;
    HFONT font = CreateFontW(-(h * 3 / 4), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                             0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    HGDIOBJ old = font ? SelectObject(dc, font) : NULL;
    COLORREF accent = RGB(120, 227, 210);
    FillRect(dc, &rc, GetStockObject(BLACK_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    WCHAR title[WIDTH];
#ifdef K60_RECHECK
    wsprintfW(title, L"K60 CHECK2   USB 复查    %lu 秒    采样 %u",
#else
    wsprintfW(title, L"K60   USB 端口监测     %lu 秒     采样 %u",
#endif
              (GetTickCount() - start) / 1000, ticks);
    row(dc, rc, h, 0, accent, title);
#ifdef K60_RECHECK
    actions(dc, rc, h);
#else
    row(dc, rc, h, 1, RGB(192,203,218), L"仅查询状态   请先安全弹出 U 盘，再测试拔插");
#endif
    unsigned pos = 3;
    for (unsigned i = 0; i < shown.count; ++i)
        row(dc, rc, h, pos++, RGB(255,255,255), shown.lines[i]);
    row(dc, rc, h, ++pos, accent, L"最近变化    最新记录在上");
    for (unsigned i = 0; i < entries; ++i)
        row(dc, rc, h, ++pos, RGB(214,221,235), history[i]);
    if (old) SelectObject(dc, old);
    if (font) DeleteObject(font);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
#ifdef K60_RECHECK
    case SAMPLE_READY: {
        LRESULT action = evaluate();
        update();
        return action;
    }
    case WM_LBUTTONDOWN: pressed = hit(l); return 0;
    case WM_LBUTTONUP: confirm(hwnd, l); return 0;
#else
    case SAMPLE_READY: update(); return 0;
#endif
    case WM_PAINT: paint(hwnd); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

void UsbEntry(void)
{
#ifdef K60_RECHECK
    // Keep the mutex open for the lifetime of this process.
    if (!CreateMutexW(NULL, FALSE, L"Local\\K60UsbRecheck") ||
        GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"无法启动第二个测试窗口", L"K60 USB", MB_ICONERROR);
        ExitProcess(4);
    }
    enabled = inPe();
#endif
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW wc = { .lpfnWndProc = proc, .hInstance = instance, .lpszClassName = L"K60UsbView" };
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    if (!RegisterClassW(&wc)) ExitProcess(1);
    start = GetTickCount();
    window = CreateWindowExW(0, wc.lpszClassName, L"K60 USB", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                             NULL, NULL, instance, NULL);
    if (!window) ExitProcess(2);
    ShowWindow(window, SW_SHOWMAXIMIZED);
    HANDLE thread = CreateThread(NULL, 0, poller, NULL, 0, NULL);
    if (!thread) {
        MessageBoxW(window, L"无法启动 USB 监测线程", L"K60 USB", MB_ICONERROR);
        ExitProcess(3);
    }
    CloseHandle(thread);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}
