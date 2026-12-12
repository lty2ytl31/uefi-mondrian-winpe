// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run on the polling thread, before the sample is sent to the window.
#define OWNER_BY_NAME 100

static const WCHAR *withoutPrefix(const WCHAR *p)
{
    if (p[0] == L'\\' && (p[1] == L'\\' || p[1] == L'?') &&
        (p[2] == L'?' || p[2] == L'.') && p[3] == L'\\') return p + 4;
    return p;
}

// USBView GetRootHubName. Only accept the full interface path returned by
// the controller with the selected ACPI instance ID, never a substring.
static BOOL byHubName(const WCHAR *rootPath)
{
    static WCHAR paths[2048];
    static union {
        USB_ROOT_HUB_NAME hub;
        BYTE buf[4096];
    } reply;
    GUID type = GUID_DEVINTERFACE_USB_HOST_CONTROLLER;
    CONFIGRET r = CM_Get_Device_Interface_ListW(&type, scan.id, paths, ARRAYSIZE(paths),
                                                CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (r != CR_SUCCESS || !*paths || paths[lstrlenW(paths)+1]) {
        wsprintfW(scan.reason, L"根归属未确认   主控接口缺失或不唯一 CR %lu", r);
        return FALSE;
    }
    HANDLE h = CreateFileW(paths, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        wsprintfW(scan.reason, L"根归属未确认   主控打开失败 %lu", GetLastError());
        return FALSE;
    }
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_USB_GET_ROOT_HUB_NAME, NULL, 0,
                              &reply, sizeof(reply), &got, NULL);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);
    const DWORD offset = offsetof(USB_ROOT_HUB_NAME, RootHubName);
    DWORD n = reply.hub.ActualLength;
    if (!ok || got < sizeof(USB_ROOT_HUB_NAME) || n > got || n > sizeof(reply) ||
        n < offset + 2*sizeof(WCHAR) || (n-offset) % sizeof(WCHAR)) {
        wsprintfW(scan.reason, L"根归属未确认   名称查询错误 %lu  长度 %lu", err, got);
        return FALSE;
    }
    const WCHAR *name = (const WCHAR *)(reply.buf + offset);
    unsigned chars = (n-offset)/sizeof(WCHAR);
    if (name[chars-1] || lstrlenW(name) != (int)chars-1 ||
        CompareStringOrdinal(withoutPrefix(name), -1, withoutPrefix(rootPath), -1, TRUE) != CSTR_EQUAL) {
        lstrcpyW(scan.reason, L"主控返回的根集线器名称不匹配");
        return FALSE;
    }
    scan.ownerDepth = OWNER_BY_NAME;
    return TRUE;
}

static BOOL ownsRoot(DEVINST root, const WCHAR *path)
{
    if (!scan.id[0]) return FALSE;
    DEVINST current = root;
    for (unsigned depth = 1; depth <= 4; ++depth) {
        DEVINST parent;
        WCHAR id[MAX_DEVICE_ID_LEN];
        if (CM_Get_Parent(&parent, current, 0) != CR_SUCCESS || parent == current ||
            CM_Get_Device_IDW(parent, id, ARRAYSIZE(id), 0) != CR_SUCCESS) break;
        if (CompareStringOrdinal(id, -1, scan.id, -1, TRUE) == CSTR_EQUAL) {
            scan.ownerDepth = depth;
            return TRUE;
        }
        if (lstrlenW(id) >= 13 &&
            CompareStringOrdinal(id, 13, L"ACPI\\PNP0D10\\", 13, TRUE) == CSTR_EQUAL) {
            lstrcpyW(scan.reason, L"根集线器属于另一台 xHCI");
            return FALSE;
        }
        current = parent;
    }
    return byHubName(path);
}

// ConnectionIndex selects the port on input. A zero echo alone does not
// describe its state. Require two full matching replies for that input.
// A contradictory nonzero index or an untouched status always blocks.
static BOOL checkedReply(HANDLE hub, const WCHAR *name, unsigned port,
                         const USB_NODE_CONNECTION_INFORMATION_EX *a)
{
    if (a->ConnectionIndex && a->ConnectionIndex != port) {
        wsprintfW(scan.reason, L"%s P%u  返回了其他端口号 %lu", name, port, a->ConnectionIndex);
        return FALSE;
    }
    if (a->ConnectionStatus == (USB_CONNECTION_STATUS)-1) {
        wsprintfW(scan.reason, L"%s P%u  未返回端口状态", name, port);
        return FALSE;
    }
    if (a->ConnectionIndex) return TRUE;
    union {
        USB_NODE_CONNECTION_INFORMATION_EX conn;
        BYTE data[sizeof(USB_NODE_CONNECTION_INFORMATION_EX) + 30 * sizeof(USB_PIPE_INFO)];
    } again = {0};
    DWORD got;
    USB_NODE_CONNECTION_INFORMATION_EX *b = &again.conn;
    b->ConnectionIndex = port;
    b->ConnectionStatus = (USB_CONNECTION_STATUS)-1;
    if (!DeviceIoControl(hub, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX,
                         &again, sizeof(again), &again, sizeof(again), &got, NULL)) {
        wsprintfW(scan.reason, L"%s P%u  复查失败 %lu", name, port, GetLastError());
        return FALSE;
    }
    if (got < sizeof(*b) || (b->ConnectionIndex && b->ConnectionIndex != port) ||
        b->ConnectionStatus != a->ConnectionStatus ||
        b->DeviceDescriptor.idVendor != a->DeviceDescriptor.idVendor ||
        b->DeviceDescriptor.idProduct != a->DeviceDescriptor.idProduct ||
        b->DeviceIsHub != a->DeviceIsHub ||
        b->CurrentConfigurationValue != a->CurrentConfigurationValue) {
        wsprintfW(scan.reason, L"%s P%u  复查不一致或应答过短", name, port);
        return FALSE;
    }
    ++scan.repeated;
    return TRUE;
}

static void explainScan(void)
{
    WCHAR summary[WIDTH], method[24];
    const Bus *b = &scan.bus;
    if (scan.ownerDepth == OWNER_BY_NAME) lstrcpyW(method, L"主控名称");
    else if (scan.ownerDepth) wsprintfW(method, L"上级 ID %u", scan.ownerDepth);
    else lstrcpyW(method, L"未确认");
    wsprintfW(summary, L"归属 %s   已读 %u/%u   端口号为零复查 %u", method,
              b->read, b->expected, scan.repeated);
    line(summary);
    if (!scan.reason[0]) {
        if (b->roots != 1) wsprintfW(scan.reason, L"根集线器数量 %u，需 1 个", b->roots);
        else if (b->read != b->expected) lstrcpyW(scan.reason, L"有端口读取失败，见下方错误码");
        else if (b->error) lstrcpyW(scan.reason, L"检测到 0000:0000，等待设备状态稳定");
        else if (classify(b) == EXTRA) lstrcpyW(scan.reason, L"存在其他设备或异常状态，见下方端口");
        else if (!b->source) lstrcpyW(scan.reason, L"根 P1 未发现 05E3:0610 集线器");
        else if (!b->mouse) lstrcpyW(scan.reason, L"未发现配置 1 的 18F8:1286 鼠标");
    }
}
