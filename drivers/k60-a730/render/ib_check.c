// SPDX-License-Identifier: GPL-2.0-only
// Private platform path; require real readback. No Vulkan adapter spoofing.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include "../ib_wire.h"
#include "../install/status.h"

typedef int (*encode_t)(struct k60_ib *,uint32_t,uint32_t,const struct k60_fill *,unsigned);
typedef int (*send_t)(HANDLE,const struct k60_ib *,struct k60_pixels *);
static struct k60_ib ib;
static struct k60_pixels out;
static int run(HANDLE h,HMODULE dll)
{
    struct k60_status s;
    DWORD len;
    if (!DeviceIoControl(h,K60_STATUS_IOCTL,NULL,0,&s,sizeof(s),&len,NULL) ||
        len!=sizeof(s) || s.abi!=K60_ABI || s.model!=K60_MODEL) return 3;
    printf("Driver state %u, resource mask 0x%X, phase %u, fault %u\n",
           s.state,s.missing,s.phase,s.fault);
    if (s.state!=K60_INITIALIZED || !s.passed_fence) return 4;
    encode_t encode=(encode_t)GetProcAddress(dll,"K60EncodeR2D");
    send_t send=(send_t)GetProcAddress(dll,"K60SubmitPM4");
    if (!encode || !send) return 5;
    const struct k60_fill scene[]={
        {0,0,37,23,0xffe04010},{3,9,17,10,0x8000ff00},{11,12,22,8,0xff28a0f0}};
    unsigned old=0;
    for (unsigned n=1;n<=3;n+=2) {
        if (!encode(&ib,37,23,scene,n) || !send(h,&ib,&out) || out.fence<=old) return 6;
        old=out.fence;
        for (unsigned y=0;y<23;y++) for (unsigned x=0;x<37;x++) {
            unsigned pixel=0;
            for (unsigned i=0;i<n;i++) {
                const struct k60_fill *r=scene+i;
                if (x-r->x<r->w && y-r->y<r->h) pixel=r->rgba;
            }
            if (out.rgba[y*37+x]!=pixel) return 7;
        }
        printf("K60 R2D fence %u, %u fills, 851 RGBA pixels verified\n",old,n);
    }
    return 0;
}
int wmain(void)
{
    WCHAR path[1024]={0},dllname[1024];
    GUID id=K60_INTERFACE;
    ULONG n=GetModuleFileNameW(NULL,dllname,1000);
    if (!n || n>=1000 || !wcsrchr(dllname,L'\\')) return 1;
    wcscpy(wcsrchr(dllname,L'\\')+1,L"vulkan_freedreno.dll");
    if (CM_Get_Device_Interface_ListW(&id,NULL,path,1024,CM_GET_DEVICE_INTERFACE_LIST_PRESENT) ||
        !*path || path[1023] || wcslen(path)>=1023 || path[wcslen(path)+1]) {
        puts("No unique K60 platform driver interface.");
        return 2;
    }
    HANDLE h=CreateFileW(path,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                         NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (h==INVALID_HANDLE_VALUE) return 2;
    HMODULE dll=LoadLibraryExW(dllname,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    int status=dll?run(h,dll):5;
    if (dll) FreeLibrary(dll);
    CloseHandle(h);
    if (status) printf("No verified IB. Checkpoint %d.\n",status);
    return status;
}
