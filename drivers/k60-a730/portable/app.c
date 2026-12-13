// SPDX-License-Identifier: MIT
// Portable, user-initiated checks and extraction. No setup or driver registration.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <strsafe.h>
#include <zlib.h>
#include "ui.h"

struct entry {
    const WCHAR *name;
    DWORD id, packed, size;
    BYTE digest[32];
};
static const struct entry entries[] = {
#include "payload.inc"
};
enum { VERIFY, EXPORT_FILES, CHECK_GRAPHICS, PROBE_FILES = 2, ROOT_LIMIT = 210 };
static const WCHAR *const subdirs[] = {L"compat", L"kernel"};

static BOOL matches(const struct entry *file, BYTE *bytes)
{
    BYTE hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,bytes,file->size,hash,sizeof(hash)) < 0)
        return FALSE;
    return !memcmp(file->digest,hash,sizeof(hash));
}

static DWORD decode(const struct entry *file, BYTE *bytes)
{
    HRSRC res = FindResourceW(NULL,MAKEINTRESOURCEW(file->id),RT_RCDATA);
    if (!res || SizeofResource(NULL,res) != file->packed) return ERROR_INVALID_DATA;
    HGLOBAL h = LoadResource(NULL,res);
    const BYTE *data = h ? LockResource(h) : NULL;
    if (!data) return ERROR_RESOURCE_DATA_NOT_FOUND;
    uLong input = file->packed, output = file->size;
    if (uncompress2(bytes,&output,data,&input) != Z_OK || input != file->packed ||
        output != file->size || !matches(file,bytes)) return ERROR_CRC;
    return ERROR_SUCCESS;
}

static DWORD path_for(WCHAR *out, const WCHAR *dir, const WCHAR *name)
{
    return FAILED(StringCchPrintfW(out,MAX_PATH,L"%ls\\%ls",dir,name)) ?
        ERROR_FILENAME_EXCED_RANGE : ERROR_SUCCESS;
}

static DWORD save(const struct entry *file, BYTE *bytes, const WCHAR *path,
                  HANDLE *lock, DWORD *created)
{
    HANDLE handle = CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError();
    ++*created;
    DWORD n = 0, status = ERROR_SUCCESS;
    if (!WriteFile(handle,bytes,file->size,&n,NULL)) status = GetLastError();
    else if (n != file->size) status = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(handle)) status = GetLastError();
    CloseHandle(handle);
    if (status) return status;
    handle = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER size;
    if (!GetFileSizeEx(handle,&size) || size.QuadPart != file->size ||
        !ReadFile(handle,bytes,file->size,&n,NULL) || n != file->size || !matches(file,bytes))
        status = ERROR_CRC;
    if (!status && lock) *lock = handle;
    else CloseHandle(handle);
    return status;
}

// Only the existing standalone detector runs, with its verified Turnip
// library in a new temporary directory. Never put the DXVK shims beside it.
static DWORD detector(const WCHAR *dir)
{
    WCHAR path[MAX_PATH];
    DWORD result = path_for(path,dir,entries[0].name);
    if (result) return result;
    STARTUPINFOW si = {0};
    PROCESS_INFORMATION child = {0};
    si.cb = sizeof(si);
    if (!CreateProcessW(path,NULL,NULL,NULL,FALSE,0,NULL,dir,&si,&child))
        return GetLastError();
    CloseHandle(child.hThread);
    if (WaitForSingleObject(child.hProcess,INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess,&result)) result = GetLastError();
    CloseHandle(child.hProcess);
    return result;
}

static DWORD temporary(WCHAR *root)
{
    WCHAR tmp[MAX_PATH];
    DWORD len = GetTempPathW(MAX_PATH,tmp), id[3];
    if (!len || len >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    if (BCryptGenRandom(NULL,(PUCHAR)id,sizeof(id),BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return ERROR_GEN_FAILURE;
    return FAILED(StringCchPrintfW(root,ROOT_LIMIT,L"%lsK60-%08lX%08lX%08lX",
                                   tmp,id[0],id[1],id[2])) ? ERROR_FILENAME_EXCED_RANGE : 0;
}

// Keep a public map symbol for the offline ARM64 tests. There is no DLL export.
__declspec(noinline) DWORD run_task(DWORD action, const WCHAR *target, HWND ui)
{
    WCHAR root[ROOT_LIMIT], path[MAX_PATH];
    HANDLE locks[PROBE_FILES] = {0};
    DWORD status = 0, made = 0, dirs = 0;
    BOOL temp = action == CHECK_GRAPHICS, output = action != VERIFY;
    if (action > CHECK_GRAPHICS) return ERROR_INVALID_PARAMETER;
    if (temp) status = temporary(root);
    if (action == EXPORT_FILES) {
        if (!target || !*target) return ERROR_INVALID_PARAMETER;
        DWORD len = GetFullPathNameW(target,ROOT_LIMIT,root,NULL);
        if (!len || len >= ROOT_LIMIT) return ERROR_FILENAME_EXCED_RANGE;
    }
    if (status) return status;
    if (output && !CreateDirectoryW(root,NULL)) return GetLastError();
    if (action == EXPORT_FILES) {
        for (; dirs < ARRAYSIZE(subdirs); ++dirs) {
            status = path_for(path,root,subdirs[dirs]);
            if (status) break;
            if (!CreateDirectoryW(path,NULL)) { status = GetLastError(); break; }
        }
    }
    const DWORD count = temp ? PROBE_FILES : ARRAYSIZE(entries);
    for (DWORD i = 0; i < count && !status; ++i) {
        const struct entry *f = entries + i;
        if (ui) PostMessageW(ui,PROGRESS,i+1,count);
        BYTE *bytes = HeapAlloc(GetProcessHeap(),0,f->size);
        if (!bytes) { status = ERROR_NOT_ENOUGH_MEMORY; break; }
        status = decode(f,bytes);
        if (!status && output) {
            status = path_for(path,root,f->name);
            if (!status) status = save(f,bytes,path,temp ? &locks[i] : NULL,&made);
        }
        HeapFree(GetProcessHeap(),0,bytes);
    }
    if (temp && !status) {
        if (ui) PostMessageW(ui,PROGRESS,0,0);
        status = detector(root);
    }
    for (unsigned i = 0; i < PROBE_FILES; ++i) if (locks[i]) CloseHandle(locks[i]);
    if (output && (status || temp)) {
        // Delete only files this invocation created. Never recurse.
        while (made) {
            if (!path_for(path,root,entries[--made].name) && !DeleteFileW(path) && !status)
                status = GetLastError();
        }
        while (dirs) {
            if (!path_for(path,root,subdirs[--dirs]) && !RemoveDirectoryW(path) && !status)
                status = GetLastError();
        }
        if (!RemoveDirectoryW(root) && !status) status = GetLastError();
    }
    return status;
}

struct request { HWND ui; DWORD action; WCHAR path[MAX_PATH]; };
static struct request request;
static BOOL busy;
static HFONT heading;

static DWORD WINAPI worker(void *cookie)
{
    const struct request *r = cookie;
    DWORD action = r->action;
    HWND ui = r->ui;
    DWORD result = run_task(action,r->path,ui);
    PostMessageW(ui,FINISHED,action,result);
    return 0;
}

static void controls(HWND ui, BOOL running)
{
    busy = running;
    const int ids[] = {PATH_BOX,TEST_BUTTON,EXPORT_BUTTON,CHECK_BUTTON,IDCANCEL};
    for (unsigned i = 0; i < ARRAYSIZE(ids); i++) EnableWindow(GetDlgItem(ui,ids[i]),!busy);
}

static void launch(HWND ui, DWORD action)
{
    if (busy) return;
    request.ui = ui;
    request.action = action;
    GetDlgItemTextW(ui,PATH_BOX,request.path,ARRAYSIZE(request.path));
    controls(ui,TRUE);
    SetDlgItemTextW(ui,STATUS_TEXT,L"正在准备组件…");
    HANDLE h = CreateThread(NULL,0,worker,&request,0,NULL);
    if (h) CloseHandle(h);
    else PostMessageW(ui,FINISHED,action,GetLastError());
}

static void finish(HWND ui, DWORD action, DWORD status)
{
    WCHAR text[400];
    if (!status) {
        const WCHAR *msg = action == VERIFY ? L"全部组件均已通过 SHA-256 校验。" :
            action == CHECK_GRAPHICS ? L"检测已结束，临时文件已清理。" :
            L"导出完成，文件回读校验通过。用上方路径打开文件夹。";
        SetDlgItemTextW(ui,STATUS_TEXT,msg);
    } else {
        WCHAR detail[240] = {0};
        const WCHAR *msg = detail;
        if (status == ERROR_ALREADY_EXISTS || status == ERROR_FILE_EXISTS)
            msg = L"目录或文件已存在。请改用新的文件夹名。";
        else if (status == ERROR_CRC || status == ERROR_INVALID_DATA)
            msg = L"校验失败，请重新复制原始 EXE。";
        else if (status == ERROR_FILENAME_EXCED_RANGE)
            msg = L"请使用较短的文件夹路径。";
        else if (status == ERROR_ACCESS_DENIED || status == ERROR_WRITE_PROTECT)
            msg = L"无法写入，请换到可写目录。";
        else if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                 NULL,status,0,detail,ARRAYSIZE(detail),NULL))
            msg = L"操作未完成。";
        StringCchPrintfW(text,ARRAYSIZE(text),L"错误 %lu    %ls",status,msg);
        SetDlgItemTextW(ui,STATUS_TEXT,text);
    }
    controls(ui,FALSE);
    SetFocus(GetDlgItem(ui, action == EXPORT_FILES ? PATH_BOX : TEST_BUTTON));
}

static INT_PTR CALLBACK dialog(HWND ui, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_INITDIALOG: {
        HICON icon = LoadIconW(GetModuleHandleW(NULL),MAKEINTRESOURCEW(BRAND));
        SendMessageW(ui,WM_SETICON,ICON_BIG,(LPARAM)icon);
        SendMessageW(ui,WM_SETICON,ICON_SMALL,(LPARAM)icon);
        LOGFONTW font = {0};
        HWND title = GetDlgItem(ui,TITLE_TEXT);
        if (GetObjectW((HFONT)SendMessageW(title,WM_GETFONT,0,0),sizeof(font),&font)) {
            font.lfHeight = font.lfHeight*3/2;
            font.lfWeight = FW_BOLD;
            heading = CreateFontIndirectW(&font);
            if (heading) SendMessageW(title,WM_SETFONT,(WPARAM)heading,TRUE);
        }
        WCHAR path[MAX_PATH], dest[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL,path,MAX_PATH);
        WCHAR *cut = n && n < MAX_PATH ? wcsrchr(path,L'\\') : NULL;
        if (cut) {
            *cut = 0;
            if (!path_for(dest,path,L"K60-A730")) SetDlgItemTextW(ui,PATH_BOX,dest);
        }
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case TEST_BUTTON: launch(ui,CHECK_GRAPHICS); return TRUE;
        case EXPORT_BUTTON: launch(ui,EXPORT_FILES); return TRUE;
        case CHECK_BUTTON: launch(ui,VERIFY); return TRUE;
        case IDCANCEL: if (!busy) EndDialog(ui,0); return TRUE;
        }
        return FALSE;
    case PROGRESS: {
        WCHAR text[160];
        if (w && w <= ARRAYSIZE(entries))
            StringCchPrintfW(text,ARRAYSIZE(text),L"%u / %u     %ls",(UINT)w,(UINT)l,entries[w-1].name);
        else StringCchCopyW(text,ARRAYSIZE(text),L"正在检测。查看结果后请关闭检测窗口。");
        SetDlgItemTextW(ui,STATUS_TEXT,text);
        return TRUE;
    }
    case FINISHED: finish(ui,(DWORD)w,(DWORD)l); return TRUE;
    case WM_CLOSE: if (!busy) EndDialog(ui,0); return TRUE;
    case WM_DESTROY: if (heading) DeleteObject(heading); return TRUE;
    }
    return FALSE;
}

int wmain(int argc, WCHAR **argv)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (argc == 2 && !lstrcmpiW(argv[1],L"--verify")) return (int)run_task(VERIFY,NULL,NULL);
    if (argc == 3 && !lstrcmpiW(argv[1],L"--extract")) return (int)run_task(EXPORT_FILES,argv[2],NULL);
    if (argc != 1) return ERROR_INVALID_PARAMETER;
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL),MAKEINTRESOURCEW(MAIN_UI),NULL,dialog,0);
    return result == -1 ? (int)GetLastError() : 0;
}
