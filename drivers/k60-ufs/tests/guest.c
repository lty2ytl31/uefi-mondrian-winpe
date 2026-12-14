// SPDX-License-Identifier: BSD-2-Clause-Patent
// ARM64 VM-only diagnostic. No raw writes, storage pass-through or partition edits.
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>

static const GUID expected_disk = {
    0x3b7fcdfd,0x83fc,0x4071,{0xb4,0x7f,0xd6,0xc0,0x6b,0xa6,0x52,0xb4}
};
static const GUID expected_part = {
    0xea6c54d1,0x4c65,0x4262,{0xa6,0xb4,0xed,0x59,0xcf,0xe4,0x07,0x90}
};
static const GUID basic_data = {
    0xebd0a0a2,0xb9e5,0x4433,{0x87,0xc0,0x68,0xb6,0xb7,0x26,0x99,0xc7}
};
#define PART_BYTES (16LL << 30)
#define MIB (1024*1024)
#define IO_SIZE 131072
#define RUNS 64
#define TESTKEY L"Software\\K60UfsColdBoot"
#define FILENAME L"K60Persist\\Files\\ufs-vm-8M.bin"
#define FLAGS (FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE)
static BYTE desc[65536] __attribute__((aligned(16)));
static BYTE pattern[IO_SIZE], actual[IO_SIZE];
static HANDLE report;
static void trace(const char *fmt, ...)
{
    char buffer[512];
    va_list params;
    va_start(params,fmt);
    int n = vsnprintf(buffer,sizeof(buffer),fmt,params);
    va_end(params);
    if (n < 0 || (size_t)n >= sizeof(buffer)) ExitProcess(110);
    puts(buffer);
    DWORD count;
    if (!WriteFile(report,buffer,(DWORD)n,&count,NULL) || count != (DWORD)n ||
        !WriteFile(report,"\r\n",2,&count,NULL) || count!=2 ||
        !FlushFileBuffers(report)) ExitProcess(111);
}
#define REQUIRE(x) do { if (!(x)) { DWORD e = GetLastError(); \
    trace("FAIL line=%u lastError=%lu test=%s", __LINE__,e,#x); ExitProcess(90); } } while(0)

static void inventory(WCHAR letter)
{
    DWORD n,clusters,sectors,free_count,total;
    WCHAR label[64],fs[32],volume[]=L"\\\\.\\X:";
    volume[4]=letter;
    REQUIRE(GetVolumeInformationW(NULL,label,64,NULL,NULL,NULL,fs,32));
    REQUIRE(GetDiskFreeSpaceW(NULL,&clusters,&sectors,&free_count,&total));
    trace("system=%c: fs=%ls label=%ls logical=%lu sectorsPerCluster=%lu",
          (char)letter,fs,label,sectors,clusters);
    REQUIRE(!wcscmp(fs,L"NTFS") && !wcscmp(label,L"userdata") && sectors==4096);
    HANDLE v=CreateFileW(volume,0,FLAGS,NULL,OPEN_EXISTING,0,NULL);
    REQUIRE(v!=INVALID_HANDLE_VALUE);
    VOLUME_DISK_EXTENTS ext;
    REQUIRE(DeviceIoControl(v,IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,NULL,0,
                            &ext,sizeof(ext),&n,NULL));
    trace("volume extents=%lu disk=%lu offset=%lld bytes=%lld",ext.NumberOfDiskExtents,
          ext.Extents[0].DiskNumber,ext.Extents[0].StartingOffset.QuadPart,
          ext.Extents[0].ExtentLength.QuadPart);
    REQUIRE(ext.NumberOfDiskExtents==1 && !ext.Extents[0].DiskNumber &&
            ext.Extents[0].StartingOffset.QuadPart==MIB &&
            ext.Extents[0].ExtentLength.QuadPart==PART_BYTES);
    CloseHandle(v);
    for (int i=1;i<=15;i++) {
        WCHAR path[48];
        swprintf(path,48,L"\\\\.\\PhysicalDrive%d",i);
        HANDLE h=CreateFileW(path,0,FLAGS,NULL,OPEN_EXISTING,0,NULL);
        DWORD e=GetLastError();
        REQUIRE(h==INVALID_HANDLE_VALUE && (e==ERROR_FILE_NOT_FOUND ||
                e==ERROR_PATH_NOT_FOUND || e==ERROR_NO_SUCH_DEVICE));
    }
    trace("PhysicalDrive1..15 absent");
    HANDLE d=CreateFileW(L"\\\\.\\PhysicalDrive0",GENERIC_READ,FLAGS,NULL,OPEN_EXISTING,0,NULL);
    REQUIRE(d!=INVALID_HANDLE_VALUE);
    REQUIRE(DeviceIoControl(d,IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,NULL,0,
                            desc,sizeof(desc),&n,NULL));
    DISK_GEOMETRY_EX *g=(void *)desc;
    trace("disk bytes=%lld logical=%lu",g->DiskSize.QuadPart,g->Geometry.BytesPerSector);
    REQUIRE(g->DiskSize.QuadPart==PART_BYTES+2*MIB && g->Geometry.BytesPerSector==4096);
    REQUIRE(DeviceIoControl(d,IOCTL_DISK_GET_DRIVE_LAYOUT_EX,NULL,0,
                            desc,sizeof(desc),&n,NULL));
    DRIVE_LAYOUT_INFORMATION_EX *table=(void *)desc;
    REQUIRE(n>=sizeof(*table) && table->PartitionStyle==PARTITION_STYLE_GPT &&
            !memcmp(&table->Gpt.DiskId,&expected_disk,sizeof(GUID)));
    trace("GPT entries=%lu",table->PartitionCount);
    REQUIRE(table->PartitionCount==1);
    PARTITION_INFORMATION_EX *p=table->PartitionEntry;
    REQUIRE(p->PartitionStyle==PARTITION_STYLE_GPT && p->PartitionNumber==1 &&
            p->StartingOffset.QuadPart==MIB && p->PartitionLength.QuadPart==PART_BYTES &&
            !memcmp(&p->Gpt.PartitionId,&expected_part,sizeof(GUID)) &&
            !memcmp(&p->Gpt.PartitionType,&basic_data,sizeof(GUID)) &&
            !p->Gpt.Attributes && !wcsncmp(p->Gpt.Name,L"userdata",36));
    trace("partition=1 name=userdata GUIDs=match");
    STORAGE_PROPERTY_QUERY q={0};
    q.PropertyId=StorageDeviceProperty;
    REQUIRE(DeviceIoControl(d,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),
                            desc,sizeof(desc),&n,NULL));
    STORAGE_DEVICE_DESCRIPTOR *dev=(void *)desc;
    REQUIRE(n>=sizeof(*dev) && dev->SerialNumberOffset && dev->SerialNumberOffset<n &&
            memchr(desc+dev->SerialNumberOffset,0,n-dev->SerialNumberOffset));
    char *s=(char *)desc+dev->SerialNumberOffset;
    trace("bus=%u serial=%.40s",(unsigned)dev->BusType,s);
    REQUIRE(dev->BusType==BusTypeUfs && !strcmp(s,"K60-USERDATA-001"));
    CloseHandle(d);
    DWORD start=99, size=sizeof(start);
    REQUIRE(RegGetValueW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Services\\K60Ufs",
            L"Start",RRF_RT_REG_DWORD,NULL,&start,&size)==ERROR_SUCCESS && !start);
    REQUIRE(RegGetValueW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Services\\storufs",
            L"Start",RRF_RT_REG_DWORD,NULL,&start,&size)==ERROR_SUCCESS && start==4);
    trace("K60Ufs=boot storufs=disabled");
}

static void file_pass(BOOL writing)
{
    DWORD count;
    HANDLE f=CreateFileW(FILENAME,writing?GENERIC_WRITE:GENERIC_READ,0,NULL,
                         writing?CREATE_NEW:OPEN_EXISTING,
                         writing?FILE_FLAG_WRITE_THROUGH:FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    REQUIRE(f!=INVALID_HANDLE_VALUE);
    DWORD x=0x91352a07;
    for (unsigned b=0;b<RUNS;b++) {
        for (unsigned i=0;i<IO_SIZE;i++) {
            x^=x<<13; x^=x>>17; x^=x<<5;
            pattern[i]=(BYTE)x;
        }
        if (writing) {
            REQUIRE(WriteFile(f,pattern,IO_SIZE,&count,NULL) && count==IO_SIZE);
        } else {
            REQUIRE(ReadFile(f,actual,IO_SIZE,&count,NULL) && count==IO_SIZE);
            REQUIRE(!memcmp(pattern,actual,IO_SIZE));
        }
    }
    if (writing) REQUIRE(FlushFileBuffers(f));
    else REQUIRE(ReadFile(f,actual,1,&count,NULL) && count==0);
    REQUIRE(CloseHandle(f));
    trace("%s bytes=%d end=%08lx",writing?"write+flush":"reopen+verify",RUNS*IO_SIZE,x);
}

int main(void)
{
    WCHAR root[4];
    if (GetEnvironmentVariableW(L"SystemDrive",root,4)!=2 || root[1]!=L':' ||
        root[0]<L'A' || root[0]>L'Z') return 1;
    root[2]=L'\\'; root[3]=0;
    if (!SetCurrentDirectoryW(root) ||
        GetFileAttributesW(L"K60-VM-UFS-COLD-ONLY")==INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(L"K60Persist\\flat-only.tag")==INVALID_FILE_ATTRIBUTES) return 2;
    report=CreateFileW(L"K60-UFS-VM.log",FILE_APPEND_DATA|GENERIC_WRITE,FILE_SHARE_READ,
                       NULL,OPEN_ALWAYS,FILE_FLAG_WRITE_THROUGH,NULL);
    if (report==INVALID_HANDLE_VALUE) return 3;
    SetFilePointer(report,0,NULL,FILE_END);
    trace("BEGIN Windows ARM64 UFS");
    inventory(root[0]);
    DWORD value=0x31465355, n=sizeof(value), prior=0;
    LSTATUS rc=RegGetValueW(HKEY_CURRENT_USER,TESTKEY,L"Cookie",RRF_RT_REG_DWORD,
                            NULL,&prior,&n);
    if (GetFileAttributesW(FILENAME)==INVALID_FILE_ATTRIBUTES) {
        REQUIRE(GetLastError()==ERROR_FILE_NOT_FOUND && rc==ERROR_FILE_NOT_FOUND);
        file_pass(TRUE);
        file_pass(FALSE);
        REQUIRE(RegSetKeyValueW(HKEY_CURRENT_USER,TESTKEY,L"Cookie",
                                REG_DWORD,&value,sizeof(value))==ERROR_SUCCESS);
        trace("PASS cold=1 HKCU set");
    } else {
        file_pass(FALSE);
        trace("cookie result=%lu value=%08lx",(unsigned long)rc,prior);
        REQUIRE(rc==ERROR_SUCCESS && prior==value);
        trace("PASS cold=2 HKCU restored");
    }
    REQUIRE(CloseHandle(report));
    return 0;
}
