// SPDX-License-Identifier: GPL-2.0-only
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <bcrypt.h>
#include <strsafe.h>
#include <zlib.h>
#include "status.h"
#include "../render/pattern.h"
#include "ui.h"
#include "../portable/files.inc"

struct result {
    DWORD problem, loader, cleanup;
    BOOL invoked;
    struct k60_status status;
};

static BOOL has_key(const WCHAR *path)
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,path,0,KEY_QUERY_VALUE,&key) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(key);
    return TRUE;
}

static BOOL in_pe(void)
{
    // BYDJ 4.0.3 has InstallationType=Client. Its offline SYSTEM does
    // not contain the volatile MiniNT key. Require both WinPE markers
    // when the loader has not published MiniNT.
    if (!has_key(L"SYSTEM\\CurrentControlSet\\Control\\MiniNT") &&
        !(has_key(L"SYSTEM\\CurrentControlSet\\Control\\WinPE") &&
          has_key(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\WinPE")))
        return FALSE;
    SYSTEM_INFO info;
    GetNativeSystemInfo(&info);
    return info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64;
}

static DWORD find_device(WCHAR *id)
{
    WCHAR filter[] = L"ACPI";
    ULONG chars = 0, flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    if (CM_Get_Device_ID_List_SizeW(&chars,filter,flags) != CR_SUCCESS ||
        !chars || chars > 1024*1024) return ERROR_INVALID_DATA;
    WCHAR *ids = HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,(chars+2)*sizeof(WCHAR));
    if (!ids) return ERROR_NOT_ENOUGH_MEMORY;
    DWORD status = ERROR_INVALID_DATA;
    if (CM_Get_Device_ID_ListW(filter,ids,chars,flags) == CR_SUCCESS) {
        status = ERROR_NOT_FOUND;
        for (WCHAR *p = ids; *p; p += wcslen(p)+1) {
            const WCHAR *prefix = K60_HWID L"\\";
            size_t i = 0;
            while (prefix[i]) {
                WCHAR ch = p[i];
                if (ch >= L'a' && ch <= L'z') ch -= L'a'-L'A';
                if (ch != prefix[i]) break;
                ++i;
            }
            if (prefix[i] || !p[i] || wcschr(p+i,L'\\')) continue;
            if (!status) { status = ERROR_DUP_NAME; break; }
            status = FAILED(StringCchCopyW(id,MAX_DEVICE_ID_LEN,p)) ? ERROR_INVALID_DATA : 0;
            if (status) break;
        }
    }
    HeapFree(GetProcessHeap(),0,ids);
    return status;
}

// No forced driver replacement. Only a driverless board, or our running service.
static DWORD service(WCHAR *id, BOOL *ours, DWORD *problem)
{
    DEVINST dev;
    ULONG type = 0, state = 0;
    WCHAR name[128] = {0};
    ULONG bytes = sizeof(name);
    *ours = FALSE;
    if (CM_Locate_DevNodeW(&dev,id,CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Get_DevNode_Status(&state,problem,dev,0) != CR_SUCCESS)
        return ERROR_DEVICE_NOT_CONNECTED;
    CONFIGRET cr = CM_Get_DevNode_Registry_PropertyW(dev,CM_DRP_SERVICE,&type,name,&bytes,0);
    if (cr == CR_NO_SUCH_VALUE) return (state & DN_STARTED) ? ERROR_BUSY : ERROR_SUCCESS;
    if (cr != CR_SUCCESS || type != REG_SZ || bytes < 2 || bytes > sizeof(name) ||
        bytes%2 || name[bytes/2-1]) return ERROR_INVALID_DATA;
    if (!name[0]) return (state & DN_STARTED) ? ERROR_BUSY : ERROR_SUCCESS;
    if (lstrcmpiW(name,K60_SERVICE)) return ERROR_BUSY;
    *ours = TRUE;
    return !*problem && (state & DN_STARTED) ? ERROR_SUCCESS : ERROR_NOT_READY;
}

static DWORD query(WCHAR *id, struct k60_status *s)
{
    WCHAR path[1024] = {0};
    GUID guid = K60_INTERFACE;
    if (CM_Get_Device_Interface_ListW(&guid,id,path,ARRAYSIZE(path),
        CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || !path[0] ||
        path[ARRAYSIZE(path)-1] || wcslen(path)+1 >= ARRAYSIZE(path) ||
        path[wcslen(path)+1]) return ERROR_NOT_READY;
    HANDLE h = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                           NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD n = 0;
    BOOL ok = DeviceIoControl(h,K60_STATUS_IOCTL,NULL,0,s,sizeof(*s),&n,NULL);
    DWORD err = ok ? 0 : GetLastError();
    if (!ok && !err) err = ERROR_INVALID_DATA;
    if (ok && n==sizeof(*s) && s->abi==K60_ABI && s->state==K60_INITIALIZED &&
        s->passed_fence==1 && s->phase==16) {
        struct k60_frame frame;
        DWORD received=0;
        if (!DeviceIoControl(h,K60_FRAME_IOCTL,NULL,0,&frame,sizeof(frame),&received,NULL) ||
            received!=sizeof(frame) || !k60_valid_frame(&frame))
            err=ERROR_INVALID_DATA;
    }
    CloseHandle(h);
    if (err) return err;
    if (n != sizeof(*s) || s->abi != K60_ABI || s->model != K60_MODEL ||
        s->staged_bytes != K60_BYTES || s->gmu_version != 0x40000007 ||
        s->sqe_version != 0x01730158 || s->prepared > 1 ||
        (s->prepared != (s->power_status == 0)) ||
        s->state < K60_RESOURCES || s->state > K60_INITIALIZED ||
        s->passed_fence > 1 || s->passed_fence != (s->state == K60_INITIALIZED) ||
        s->passed_fence != (s->start_status == 0) ||
        (s->state > K60_RESOURCES && (s->missing || s->memory_count != 7 || s->irq_count != 3)) ||
        (s->state >= K60_NO_OWNER && !s->prepared) ||
        (s->state <= K60_REFUSED && (s->rail_writes || s->engine_writes)) ||
        (s->passed_fence && (s->phase != 16 || s->accepted != 5 || s->rail_step != 11 ||
                             s->fault || s->rail_fault || !s->rail_writes || !s->engine_writes)))
        return ERROR_INVALID_DATA;
    return 0;
}

static DWORD launch(const WCHAR *root, struct result *result)
{
    WCHAR sys[MAX_PATH], exe[MAX_PATH], inf[MAX_PATH], cmd[2*MAX_PATH+8];
    UINT n = GetSystemDirectoryW(sys,MAX_PATH);
    if (!n || n >= MAX_PATH || path_for(exe,sys,L"drvload.exe") ||
        path_for(inf,root,L"K60A730.inf") || wcschr(inf,L'"') ||
        FAILED(StringCchPrintfW(cmd,ARRAYSIZE(cmd),L"\"%ls\" \"%ls\"",exe,inf)))
        return ERROR_BAD_PATHNAME;
    STARTUPINFOW si = {0};
    PROCESS_INFORMATION child;
    si.cb = sizeof(si);
    if (!CreateProcessW(exe,cmd,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,sys,&si,&child))
        return GetLastError();
    result->invoked = TRUE;
    CloseHandle(child.hThread);
    DWORD err = 0;
    if (WaitForSingleObject(child.hProcess,INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess,&result->loader)) err = GetLastError();
    CloseHandle(child.hProcess);
    return err;
}

static DWORD package(const WCHAR *export_dir, struct result *r)
{
    BOOL install = r != NULL;
    HANDLE locks[ARRAYSIZE(entries)] = {0};
    DWORD err = 0, made = 0;
    WCHAR root[ROOT_LIMIT], path[MAX_PATH];
    if (install) err = temporary(root);
    else if (export_dir) {
        if (!*export_dir) return ERROR_BAD_PATHNAME;
        DWORD n = GetFullPathNameW(export_dir,ROOT_LIMIT,root,NULL);
        if (!n || n >= ROOT_LIMIT) err = ERROR_BAD_PATHNAME;
    }
    if (err) return err;
    if ((install || export_dir) && !CreateDirectoryW(root,NULL)) return GetLastError();
    for (size_t i = 0; i < ARRAYSIZE(entries) && !err; ++i) {
        const struct entry *file = entries+i;
        BYTE *bytes = HeapAlloc(GetProcessHeap(),0,file->size);
        if (!bytes) { err = ERROR_NOT_ENOUGH_MEMORY; break; }
        err = decode(file,bytes);
        if (!err && (install || export_dir)) {
            err = path_for(path,root,file->name);
            if (!err) err = save(file,bytes,path,install ? &locks[i] : NULL,&made);
        }
        HeapFree(GetProcessHeap(),0,bytes);
    }
    if (!err && install) err = launch(root,r);
    for (size_t i = 0; i < ARRAYSIZE(entries); ++i) if (locks[i]) CloseHandle(locks[i]);
    if (install || (export_dir && err)) {
        while (made) {
            if ((path_for(path,root,entries[--made].name) || !DeleteFileW(path)) && install)
                r->cleanup = ERROR_CANNOT_MAKE;
        }
        if (!RemoveDirectoryW(root) && install) r->cleanup = GetLastError();
    }
    return err;
}

__declspec(noinline) DWORD install_driver(struct result *r)
{
    ZeroMemory(r,sizeof(*r));
    if (!in_pe()) return ERROR_BAD_ENVIRONMENT;
    WCHAR id[MAX_DEVICE_ID_LEN];
    DWORD err = find_device(id);
    if (err) return err;
    BOOL ours;
    err = service(id,&ours,&r->problem);
    if (err) return err;
    if (ours) return query(id,&r->status);
    err = package(NULL,r);
    if (err) return err;
    for (unsigned i = 0; i < 41; ++i) {
        if (i) Sleep(250);
        err = service(id,&ours,&r->problem);
        if (!err) err = ours ? query(id,&r->status) : ERROR_NOT_READY;
        if (!err || err == ERROR_BUSY || err == ERROR_INVALID_DATA ||
            r->problem == 52 || r->loader) break;
    }
    return err ? (r->loader ? r->loader : err) : 0;
}

static struct result result;
static BOOL busy;
static DWORD WINAPI worker(void *window)
{
    DWORD err = install_driver(&result);
    PostMessageW((HWND)window,FINISHED,err,0);
    return 0;
}

static void show(HWND ui, DWORD err)
{
    WCHAR text[520];
    const struct k60_status *s = &result.status;
    if (!err) {
        WCHAR detail[140];
        const WCHAR *state;
        switch (s->state) {
        case K60_RESOURCES: state = L"资源不匹配，未上电。"; break;
        case K60_TABLE: state = L"缺少有效供电表，未上电。"; break;
        case K60_NO_OWNER: state = L"缺少兼容的板级服务，未上电。"; break;
        case K60_REFUSED: state = L"未取得板级授权，未上电。"; break;
        case K60_INITIALIZED: state = L"GPU 上电和 24×24 离屏图像回读通过。"; break;
        default:
            StringCchPrintfW(detail,ARRAYSIZE(detail),
                L"初始化失败 0x%08X，供电 %u/%u，核心 %u/%u。",
                s->start_status,s->rail_step,s->rail_fault,s->phase,s->fault);
            state=detail;
        }
        StringCchPrintfW(text,ARRAYSIZE(text),
            L"已确认内核驱动运行，GMU 已准备 %u KiB。%ls\r\n"
            L"内存区域 %u 个，IRQ %u 个，缺项 0x%03X。%ls\r\n"
            L"%ls暂无图形加速。",
            s->staged_bytes/1024,result.invoked ? L"" : L"未重复安装。",
            s->memory_count,s->irq_count,s->missing,
            s->prepared ? L"供电表已校验。" : L"供电表缺失或无效。",state);
    } else if (err == ERROR_BAD_ENVIRONMENT && !result.invoked)
        StringCchCopyW(text,ARRAYSIZE(text),L"仅支持 ARM64 Windows PE。没有执行安装。");
    else if (err == ERROR_NOT_FOUND && !result.invoked)
        StringCchCopyW(text,ARRAYSIZE(text),L"未找到 K60 GPU 的 ACPI 设备。没有执行安装。");
    else if ((err == ERROR_BUSY || err == ERROR_DUP_NAME) && !result.invoked)
        StringCchCopyW(text,ARRAYSIZE(text),L"已有其他驱动或存在多个匹配设备，已停止安装。");
    else
        StringCchPrintfW(text,ARRAYSIZE(text),
            L"未确认驱动启动。错误 0x%08lX，设备问题码 %lu。\r\n"
            L"%ls请查看 Windows\\INF\\setupapi.dev.log。",
            err,result.problem,result.problem == 52 ?
            L"系统拒绝了驱动签名。" : L"原版 PE 可能拒绝测试签名。");
    if (result.cleanup)
        StringCchCatW(text,ARRAYSIZE(text),L"\r\n部分临时文件未能清理。");
    SetDlgItemTextW(ui,STATUS_TEXT,text);
}

static INT_PTR CALLBACK dialog(HWND ui, UINT msg, WPARAM w, LPARAM l)
{
    (void)l;
    if (msg == WM_INITDIALOG) {
        SendMessageW(ui,WM_SETICON,ICON_SMALL,(LPARAM)LoadIconW(GetModuleHandleW(NULL),MAKEINTRESOURCEW(BRAND)));
        return TRUE;
    }
    if (msg == FINISHED) {
        busy = FALSE;
        EnableWindow(GetDlgItem(ui,INSTALL_BUTTON),TRUE);
        EnableWindow(GetDlgItem(ui,IDCANCEL),TRUE);
        show(ui,(DWORD)w);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        if (!busy) EndDialog(ui,0);
        return TRUE;
    }
    if (msg != WM_COMMAND || LOWORD(w) != INSTALL_BUTTON || busy) return FALSE;
    busy = TRUE;
    EnableWindow(GetDlgItem(ui,INSTALL_BUTTON),FALSE);
    EnableWindow(GetDlgItem(ui,IDCANCEL),FALSE);
    SetDlgItemTextW(ui,STATUS_TEXT,L"正在校验驱动包，等待系统加载并核对设备状态…");
    HANDLE thread = CreateThread(NULL,0,worker,ui,0,NULL);
    if (thread) CloseHandle(thread);
    else SendMessageW(ui,FINISHED,GetLastError(),0);
    return TRUE;
}

int wmain(int argc, WCHAR **argv)
{
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return (int)GetLastError();
    if (argc == 2 && !lstrcmpiW(argv[1],L"--verify")) return (int)package(NULL,NULL);
    if (argc == 3 && !lstrcmpiW(argv[1],L"--extract")) return (int)package(argv[2],NULL);
    if (argc != 1) return ERROR_INVALID_PARAMETER;
    return DialogBoxParamW(GetModuleHandleW(NULL),MAKEINTRESOURCEW(MAIN_UI),NULL,
                           dialog,0) == -1 ? (int)GetLastError() : 0;
}
