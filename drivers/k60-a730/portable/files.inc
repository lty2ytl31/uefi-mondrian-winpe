// SPDX-License-Identifier: GPL-2.0-only
struct entry {
    const WCHAR *name;
    DWORD id, packed, size;
    BYTE digest[32];
};
static const struct entry entries[] = {
#include "payload.inc"
};
enum { ROOT_LIMIT = 210 };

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
