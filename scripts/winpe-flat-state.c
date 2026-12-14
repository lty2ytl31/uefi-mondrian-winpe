// SPDX-License-Identifier: GPL-2.0-only
// The flat PE session uses SYSTEM. Only overlay application settings on its own NTFS disk.
// Never write back the live system hives, unload them, or restore service definitions.
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAXV (8u*1024u*1024u)
static const WCHAR *const users[] = {
    L"Software", L"Control Panel", L"Keyboard Layout", L"Console", L"Environment"
};
static const WCHAR *const apps[] = {L"SOFTWARE",L"SOFTWARE\\WOW6432Node"};
static const WCHAR *const skip[] = {
    L"Classes",L"Clients",L"DefaultUserEnvironment",L"K60",L"Khronos",L"Microsoft",
    L"ODBC",L"OEM",L"OpenSSH",L"Partner",L"Policies",L"RegisteredApplications",
    L"Setup",L"WOW6432Node",L"Windows",L"Intel"
};
static HANDLE lock;
static DWORD errors, done, protected_keys;
static void report(const WCHAR *what, DWORD code)
{
    FILE *f = _wfopen(L"status.log", L"ab");
    if (f) {
        SYSTEMTIME t;
        GetSystemTime(&t);
        fprintf(f,"%04u-%02u-%02u %02u:%02u:%02uZ %ls rc=%lu groups=%lu errors=%lu protected=%lu\r\n",
            t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,what,
            (unsigned long)code,(unsigned long)done,(unsigned long)errors,(unsigned long)protected_keys);
        fclose(f);
    }
}
static BOOL platform(void)
{
    HANDLE token;
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(sid);
    BOOL ok = FALSE;
    WCHAR path[MAX_PATH], fs[32], drive[] = L"X:\\";
    HKEY key;
    if (!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))
        return FALSE;
    if (CreateWellKnownSid(WinLocalSystemSid,NULL,sid,&size)) {
        BYTE buf[512];
        if (GetTokenInformation(token,TokenUser,buf,sizeof(buf),&size)) {
            TOKEN_USER u;
            memcpy(&u,buf,sizeof(u));
            ok = EqualSid(sid,u.User.Sid);
        }
    }
    CloseHandle(token);
    if (!ok || RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\WinPE",
                               0,KEY_QUERY_VALUE,&key)) return FALSE;
    RegCloseKey(key);
    DWORD len = GetWindowsDirectoryW(path,MAX_PATH);
    if (len < 3 || len > MAX_PATH-40 || path[1] != L':') return FALSE;
    drive[0]=path[0];
    if (GetDriveTypeW(drive)!=DRIVE_FIXED ||
        !GetVolumeInformationW(drive,NULL,0,NULL,NULL,NULL,fs,32) || _wcsicmp(fs,L"NTFS"))
        return FALSE;
    WCHAR tag[] = L"X:\\K60Persist\\flat-only.tag";
    tag[0]=drive[0];
    if (GetFileAttributesW(tag)==INVALID_FILE_ATTRIBUTES) return FALSE;
    wcscat(path,L"\\System32\\config\\K60State");
    SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,FALSE};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",SDDL_REVISION_1,&sa.lpSecurityDescriptor,NULL))
        return FALSE;
    ok=CreateDirectoryW(path,&sa) || GetLastError()==ERROR_ALREADY_EXISTS;
    LocalFree(sa.lpSecurityDescriptor);
    if (!ok || (GetFileAttributesW(path)&FILE_ATTRIBUTE_REPARSE_POINT) ||
        !SetCurrentDirectoryW(path)) return FALSE;
    lock=CreateMutexW(NULL,FALSE,L"Global\\K60FlatStateLockV1");
    return lock!=NULL;
}

static BOOL vendor(const WCHAR *s)
{
    size_t n=wcslen(s);
    if (!n || n>100 || s[n-1]==L'.' || s[n-1]==L' ' || s[0]==L' ' ||
        wcspbrk(s,L"\\/:*?\"<>|")) return FALSE;
    for (size_t i=0;i<n;i++) if (s[i]<32) return FALSE;
    for (size_t i=0;i<ARRAYSIZE(skip);i++) if (!_wcsicmp(s,skip[i])) return FALSE;
    return TRUE;
}

// Merge typed values only. Do not import ACLs, registry links or textual .reg commands.
static LONG overlay(HKEY from,HKEY to,unsigned depth)
{
    DWORD mv=0, md=0;
    if (depth>64) return ERROR_INVALID_DATA;
    LONG e=RegQueryInfoKeyW(from,NULL,NULL,NULL,NULL,NULL,NULL,NULL,&mv,&md,NULL,NULL);
    if (e) return e;
    if (md>MAXV || mv>16383) return ERROR_MORE_DATA;
    WCHAR *name=malloc((mv+2)*sizeof(*name));
    BYTE *data=malloc(md+1);
    if (!name || !data) e=ERROR_NOT_ENOUGH_MEMORY;
    for (DWORD i=0;!e;i++) {
        DWORD nl=mv+2, sz=md+1, type=0;
        e=RegEnumValueW(from,i,name,&nl,NULL,&type,data,&sz);
        if (e==ERROR_NO_MORE_ITEMS) { e=0;break; }
        if (!e && type!=REG_LINK) e=RegSetValueExW(to,name,0,type,data,sz);
    }
    free(name);
    free(data);
    if (e) return e;
    LONG first=0;
    for (DWORD i=0;;i++) {
        WCHAR sub[257];
        DWORD len=ARRAYSIZE(sub);
        e=RegEnumKeyExW(from,i,sub,&len,NULL,NULL,NULL,NULL);
        if (e==ERROR_NO_MORE_ITEMS) return first;
        if (e) return e;
        if (!len || wcschr(sub,L'\\') || !_wcsicmp(sub,L"SessionInfo")) continue;
        HKEY src=NULL,dst=NULL;
        e=RegOpenKeyExW(from,sub,REG_OPTION_OPEN_LINK,KEY_QUERY_VALUE|KEY_ENUMERATE_SUB_KEYS,&src);
        DWORD link=0;
        if (!e && RegQueryValueExW(src,L"SymbolicLinkValue",NULL,&link,NULL,NULL)==0 &&
            link==REG_LINK) { RegCloseKey(src);continue; }
        if (!e) e=RegCreateKeyExW(to,sub,0,NULL,REG_OPTION_OPEN_LINK,
                    KEY_QUERY_VALUE|KEY_SET_VALUE|KEY_CREATE_SUB_KEY,NULL,&dst,NULL);
        if (!e && RegQueryValueExW(dst,L"SymbolicLinkValue",NULL,&link,NULL,NULL)==0 &&
            link==REG_LINK) e=ERROR_INVALID_DATA;
        if (!e) e=overlay(src,dst,depth+1);
        if (dst) RegCloseKey(dst);
        if (src) RegCloseKey(src);
        // Some shell subkeys reject even SYSTEM. Respect the denial only
        // for this subkey, and count omissions in the checkpoint log.
        if (e==ERROR_ACCESS_DENIED) { ++protected_keys;continue; }
        if (!first && e) first=e;
    }
}

// RegLoadAppKey creates an empty file if the path is missing. Validate the
// header first so a missing or truncated snapshot never hides a good backup.
static LONG open_read(const WCHAR *path,HKEY *out)
{
    *out=NULL;
    DWORD attr=GetFileAttributesW(path);
    if (attr==INVALID_FILE_ATTRIBUTES) return ERROR_FILE_NOT_FOUND;
    if (attr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) return ERROR_INVALID_DATA;
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,0,NULL);
    if (f==INVALID_HANDLE_VALUE) return GetLastError();
    BYTE magic[4];
    DWORD n=0;
    BOOL valid=ReadFile(f,magic,4,&n,NULL) && n==4 && !memcmp(magic,"regf",4);
    CloseHandle(f);
    return valid?RegLoadAppKeyW(path,out,KEY_READ,REG_PROCESS_APPKEY,0):ERROR_BADDB;
}

static LONG snapshot(HKEY src,const WCHAR *tmp,const WCHAR *path,const WCHAR *old)
{
    // Export values to a new application hive. A direct save of HKCU\Software
    // contains several ACLs, which Windows refuses to mount as an app hive.
    HKEY out=NULL;
    if (!DeleteFileW(tmp) && GetLastError()!=ERROR_FILE_NOT_FOUND) return GetLastError();
    LONG e=RegLoadAppKeyW(tmp,&out,KEY_ALL_ACCESS,REG_PROCESS_APPKEY,0);
    if (e) return e;
    e=overlay(src,out,0);
    if (e) report(L"copy-to-new-hive",e);
    if (!e) e=RegFlushKey(out);
    RegCloseKey(out);
    if (e) return e;
    e=open_read(tmp,&out);
    if (e) return e;
    RegCloseKey(out);
    if (!open_read(path,&out)) {
        RegCloseKey(out);
        if (!CopyFileW(path,old,FALSE)) return GetLastError();
    }
    if (!MoveFileExW(tmp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        return GetLastError();
    return ERROR_SUCCESS;
}

static void group(HKEY root, const WCHAR *key, WCHAR prefix, BOOL restore)
{
    WCHAR path[140],old[150],tmp[150];
    swprintf(path,ARRAYSIZE(path),L"%lc-%ls.hiv",prefix,key);
    swprintf(old,ARRAYSIZE(old),L"%ls.prev",path);
    swprintf(tmp,ARRAYSIZE(tmp),L"%ls.new",path);
    HKEY src=NULL,dst=NULL;
    LONG e;
    if (restore) {
        if (GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(old)==INVALID_FILE_ATTRIBUTES) return;
        e=open_read(path,&src);
        if (e) {
            e=open_read(old,&src);
            if (!e) report(L"previous-snapshot",0);
        }
        if (!e) e=RegCreateKeyExW(root,key,0,NULL,0,
            KEY_SET_VALUE|KEY_CREATE_SUB_KEY|KEY_QUERY_VALUE,NULL,&dst,NULL);
        if (!e) e=overlay(src,dst,0);
        if (e) report(L"restore-tree",e);
    } else {
        e=RegOpenKeyExW(root,key,0,KEY_READ,&src);
        if (e==ERROR_FILE_NOT_FOUND) return;
        if (!e) e=snapshot(src,tmp,path,old);
        if (e) DeleteFileW(tmp);
    }
    if (src) RegCloseKey(src);
    if (dst) RegCloseKey(dst);
    if (e) { ++errors;report(path,(DWORD)e); }
    else ++done;
}

static int checkpoint(BOOL restore)
{
    DWORD wait=WaitForSingleObject(lock,30000);
    if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) return 3;
    done=errors=protected_keys=0;
    for (size_t i=0;i<ARRAYSIZE(users);i++) group(HKEY_CURRENT_USER,users[i],L'u',restore);
    for (unsigned b=0;b<2;b++) {
        HKEY key;
        WCHAR p=(WCHAR)(L'a'+b);
        LONG e=RegOpenKeyExW(HKEY_LOCAL_MACHINE,apps[b],0,
                        KEY_READ|(restore?KEY_CREATE_SUB_KEY:0),&key);
        if (e) { ++errors;report(L"app-root",e);continue; }
        if (restore) {
            WCHAR pattern[]=L"a-*.hiv";
            WIN32_FIND_DATAW data;
            pattern[0]=p;
            HANDLE f=FindFirstFileW(pattern,&data);
            if (f!=INVALID_HANDLE_VALUE) {
                do {
                    size_t n=wcslen(data.cFileName);
                    if ((data.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))
                        || n<=6 || _wcsicmp(data.cFileName+n-4,L".hiv")) continue;
                    data.cFileName[n-4]=0;
                    if (vendor(data.cFileName+2)) group(key,data.cFileName+2,p,TRUE);
                } while (FindNextFileW(f,&data));
                FindClose(f);
            }
        } else {
            for (DWORD i=0;;i++) {
                WCHAR s[257];
                DWORD n=ARRAYSIZE(s);
                e=RegEnumKeyExW(key,i,s,&n,NULL,NULL,NULL,NULL);
                if (e==ERROR_NO_MORE_ITEMS) break;
                if (e) { ++errors;report(L"app-enumeration",e);break; }
                if (vendor(s)) group(key,s,p,FALSE);
            }
        }
        RegCloseKey(key);
    }
    report(restore?L"restore":L"save",errors?1:0);
    ReleaseMutex(lock);
    return errors?1:0;
}

static int watch(void)
{
    HANDLE single=CreateMutexW(NULL,TRUE,L"Global\\K60FlatStateWatchV1");
    if (!single || GetLastError()==ERROR_ALREADY_EXISTS) return 4;
    HKEY keys[2]={NULL,NULL};
    HANDLE events[2]={NULL,NULL};
    BOOL timed=FALSE, armed[2]={FALSE,FALSE}, first=TRUE;
    for (unsigned i=0;i<2;i++) {
        events[i]=CreateEventW(NULL,FALSE,FALSE,NULL);
        if (!events[i] || RegOpenKeyExW(i?HKEY_LOCAL_MACHINE:HKEY_CURRENT_USER,
                i?L"SOFTWARE":L"",0,KEY_NOTIFY,&keys[i])) timed=TRUE;
    }
    DWORD flags=REG_NOTIFY_CHANGE_NAME|REG_NOTIFY_CHANGE_LAST_SET;
    report(L"watch",0);
    for (;;) {
        if (!timed) {
            for (unsigned i=0;i<2;i++)
                if (!armed[i]) {
                    if (RegNotifyChangeKeyValue(keys[i],TRUE,flags,events[i],TRUE)) timed=TRUE;
                    else armed[i]=TRUE;
                }
        }
        Sleep(45000);
        BOOL dirty=timed || first;
        first=FALSE;
        if (!timed) for (unsigned i=0;i<2;i++)
            if (WaitForSingleObject(events[i],0)==WAIT_OBJECT_0) { dirty=TRUE;armed[i]=FALSE; }
        if (dirty && checkpoint(FALSE)) timed=TRUE;
    }
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE prev,LPWSTR arg,int show)
{
    (void)instance;(void)prev;(void)show;
    if (!platform()) return 2;
    if (!_wcsicmp(arg,L"restore")) return checkpoint(TRUE);
    if (!_wcsicmp(arg,L"save")) return checkpoint(FALSE);
    if (!_wcsicmp(arg,L"watch")) return watch();
    return 64;
}
