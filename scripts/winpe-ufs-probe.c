// SPDX-License-Identifier: BSD-2-Clause-Patent
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef IOCTL_DISK_GET_DISK_ATTRIBUTES
// This Win32 query is missing from some mingw-w64 headers.
#define IOCTL_DISK_GET_DISK_ATTRIBUTES CTL_CODE(IOCTL_DISK_BASE, 0x003c, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define DISK_ATTRIBUTE_OFFLINE 0x1ULL
#define DISK_ATTRIBUTE_READ_ONLY 0x2ULL
typedef struct {
    DWORD Version;
    DWORD Reserved;
    DWORDLONG Attributes;
} GET_DISK_ATTRIBUTES;
#endif

static const char QualcommUfsHardware[] = "ACPI\\QCOM24A5";

typedef struct {
    BYTE header[36];  // EFI_ACPI_DESCRIPTION_HEADER
    DWORD gdsc;
    DWORD axi;
    DWORD ahb;
    DWORD uniPro;
    DWORD aux;
    DWORD hostReadable;
    DWORD hostVersion;
    DWORD hostStatus;
    DWORD hostEnable;
    DWORD hostDoorbell;
    DWORD smmuControl;
    DWORD smmuId0;
    DWORD smmuId1;
    DWORD smmuFault;
    DWORD smmuFaultStream;
    DWORD streamMatches;
    DWORD streamMatch;
    DWORD streamContext;
} UFS_HANDOFF;

static void EnlargeConsole(void)
{
    CONSOLE_FONT_INFOEX font = {
        .cbSize = sizeof(font),
        .dwFontSize = {0, 32},
        .FontFamily = FF_MODERN,
        .FontWeight = FW_NORMAL,
        .FaceName = L"Consolas",
    };
    SetCurrentConsoleFontEx(GetStdHandle(STD_OUTPUT_HANDLE), FALSE, &font);
    HWND window = GetConsoleWindow();
    if (window != NULL) {
        ShowWindow(window, SW_MAXIMIZE);
    }
}

static void PrintUfsHandoff(void)
{
    UFS_HANDOFF report;
    const DWORD acpiProvider = 0x41435049;  // 'ACPI'
    const DWORD handoffTable = 0x4655364B;  // 'K6UF' in little-endian order
    if (GetSystemFirmwareTable(acpiProvider, handoffTable, &report, sizeof(report)) !=
        sizeof(report) || memcmp(report.header, "K6UF", 4) != 0 || report.header[8] != 1) {
        return;
    }
    printf("UFS power %08lX  AXI %08lX  AHB %08lX\n", report.gdsc, report.axi, report.ahb);
    printf("UFS UniPro %08lX  AUX %08lX\n", report.uniPro, report.aux);
    if (report.hostReadable) {
        printf("UFS HCI %lX  HCS %lX  HCE %lX  DB %lX\n",
               report.hostVersion, report.hostStatus, report.hostEnable, report.hostDoorbell);
    } else {
        puts("UFS host registers skipped. Power or bus clock off.");
    }
    printf("SMMU CR0 %08lX  ID0 %08lX  ID1 %08lX\n",
           report.smmuControl, report.smmuId0, report.smmuId1);
    printf("SMMU fault %lX  fault stream %lX  SID E0 matches %lu\n",
           report.smmuFault, report.smmuFaultStream, report.streamMatches);
    if (report.streamMatches) {
        printf("UFS SMR %08lX  S2CR %08lX\n", report.streamMatch, report.streamContext);
    }
}

static BOOL IsQualcommUfsController(const char *instance)
{
    const size_t prefixLength = sizeof(QualcommUfsHardware) - 1;
    return _strnicmp(instance, QualcommUfsHardware, prefixLength) == 0 &&
           instance[prefixLength] == '\\';
}

static void PrintControllerStatus(void)
{
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG length;
    if (CM_Get_Device_ID_List_SizeA(&length, "ACPI", flags) != CR_SUCCESS) {
        return;
    }
    char *instances = malloc(length);
    if (instances == NULL) {
        return;
    }
    if (CM_Get_Device_ID_ListA("ACPI", instances, length, flags) == CR_SUCCESS) {
        for (char *id = instances; *id; id += strlen(id) + 1) {
            if (IsQualcommUfsController(id)) {
                DEVINST device;
                ULONG status;
                ULONG problem;
                if (CM_Locate_DevNodeA(&device, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
                    CM_Get_DevNode_Status(&status, &problem, device, 0) == CR_SUCCESS) {
                    printf("Controller %s  status %lX  problem %lu\n", id, status, problem);
                } else {
                    printf("Controller %s\n", id);
                }
            }
        }
    }
    free(instances);
}

static BOOL ReadOnlyPolicyActive(void)
{
    DWORD sanPolicy = 0;
    DWORD noAutoMount = 0;
    DWORD size = sizeof(sanPolicy);
    LSTATUS sanStatus = RegGetValueA(HKEY_LOCAL_MACHINE,
        "SYSTEM\\CurrentControlSet\\Services\\partmgr\\Parameters",
        "SanPolicy", RRF_RT_REG_DWORD, NULL, &sanPolicy, &size);

    size = sizeof(noAutoMount);
    LSTATUS mountStatus = RegGetValueA(HKEY_LOCAL_MACHINE,
        "SYSTEM\\CurrentControlSet\\Services\\MountMgr",
        "NoAutoMount", RRF_RT_REG_DWORD, NULL, &noAutoMount, &size);
    return sanStatus == ERROR_SUCCESS && sanPolicy == 3 &&
           mountStatus == ERROR_SUCCESS && noAutoMount == 1;
}

static BOOL HasQualcommUfsParent(DEVINST node)
{
    char id[MAX_DEVICE_ID_LEN];
    DEVINST parent;

    while (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS) {
        if (CM_Get_Device_IDA(parent, id, sizeof(id), 0) == CR_SUCCESS &&
            IsQualcommUfsController(id)) {
            return TRUE;
        }
        node = parent;
    }
    return FALSE;
}

static BOOL ReadDiskMetadata(HANDLE disk)
{
    DISK_GEOMETRY_EX geometry;
    DWORD returned;
    if (!DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0,
                         &geometry, sizeof(geometry), &returned, NULL)) {
        printf("  Geometry unavailable (%lu).\n", GetLastError());
        return FALSE;
    }
    if (returned < FIELD_OFFSET(DISK_GEOMETRY_EX, Data)) {
        puts("  Incomplete disk geometry.");
        return FALSE;
    }
    DWORD sectorSize = geometry.Geometry.BytesPerSector;
    printf("  Capacity %llu bytes, sector %lu bytes.\n",
           (unsigned long long)geometry.DiskSize.QuadPart, sectorSize);

    const DWORD capacity = 64 * 1024;
    if (sectorSize < 512 || sectorSize > capacity) {
        puts("  Unsupported sector size.");
        return FALSE;
    }
    void *buffer = VirtualAlloc(NULL, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (buffer == NULL) {
        printf("  Cannot allocate a read buffer (%lu).\n", GetLastError());
        return FALSE;
    }

    BOOL layoutRead = FALSE;
    if (DeviceIoControl(disk, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0,
                        buffer, capacity, &returned, NULL) &&
        returned >= FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) {
        const DRIVE_LAYOUT_INFORMATION_EX *layout = buffer;
        if (layout->PartitionStyle == PARTITION_STYLE_GPT ||
            layout->PartitionStyle == PARTITION_STYLE_MBR) {
            printf("  %s partition table read, %lu entries.\n",
                   layout->PartitionStyle == PARTITION_STYLE_GPT ? "GPT" : "MBR",
                   layout->PartitionCount);
            layoutRead = layout->PartitionCount != 0;
        }
    }

    LARGE_INTEGER offset;
    offset.QuadPart = sectorSize;
    BOOL sectorRead = SetFilePointerEx(disk, offset, NULL, FILE_BEGIN) &&
                      ReadFile(disk, buffer, sectorSize, &returned, NULL) &&
                      returned == sectorSize;
    if (sectorRead) {
        printf("  LBA 1 read successfully%s.\n",
               memcmp(buffer, "EFI PART", 8) == 0 ? " (GPT header)" : "");
    } else if (layoutRead) {
        puts("  Read confirmed through the partition layout query.");
    } else {
        puts("  Neither the layout query nor the LBA 1 read succeeded.");
    }
    VirtualFree(buffer, 0, MEM_RELEASE);
    return layoutRead || sectorRead;
}

static BOOL ProbeInterface(HANDLE disk, BOOL ufsParent, DWORD *detected)
{
    STORAGE_PROPERTY_QUERY query = { StorageDeviceProperty, PropertyStandardQuery, {0} };
    union {
        STORAGE_DEVICE_DESCRIPTOR descriptor;
        BYTE storage[1024];
    } information;
    DWORD returned = 0;
    BOOL descriptorRead =
        DeviceIoControl(disk, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                        &information, sizeof(information), &returned, NULL) &&
        returned >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties);
    if (!ufsParent && (!descriptorRead || information.descriptor.BusType != BusTypeUfs)) {
        return FALSE;
    }

    ++*detected;
    STORAGE_DEVICE_NUMBER number;
    if (DeviceIoControl(disk, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0,
                        &number, sizeof(number), &returned, NULL)) {
        printf("UFS PhysicalDrive%lu", number.DeviceNumber);
    } else {
        printf("UFS disk %lu", *detected);
    }
    puts("");

    GET_DISK_ATTRIBUTES attributes;
    const ULONGLONG required = DISK_ATTRIBUTE_OFFLINE | DISK_ATTRIBUTE_READ_ONLY;
    if (!DeviceIoControl(disk, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0,
                         &attributes, sizeof(attributes), &returned, NULL)) {
        printf("  Disk attribute query failed (%lu). Read skipped.\n", GetLastError());
        return FALSE;
    }
    if (returned < sizeof(attributes) || (attributes.Attributes & required) != required) {
        puts("  Offline and read-only flags missing. Read skipped.");
        return FALSE;
    }
    puts("  Offline, read-only.");
    return ReadDiskMetadata(disk);
}

int main(void)
{
    EnlargeConsole();
    puts("K60 UFS read-only test");
    PrintUfsHandoff();
    PrintControllerStatus();
    if (!ReadOnlyPolicyActive()) {
        puts("Expected OfflineAll and disabled automount. Test stopped.");
        return 1;
    }
    puts("WinPE policy: OfflineAll, automount disabled.");

    HDEVINFO devices = SetupDiGetClassDevsA(&GUID_DEVINTERFACE_DISK, NULL, NULL,
                                           DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) {
        printf("Disk enumeration unavailable (%lu).\n", GetLastError());
        return 1;
    }

    DWORD detected = 0;
    DWORD read = 0;
    for (DWORD index = 0; ; ++index) {
        SP_DEVICE_INTERFACE_DATA interface = { .cbSize = sizeof(interface) };
        if (!SetupDiEnumDeviceInterfaces(devices, NULL, &GUID_DEVINTERFACE_DISK,
                                         index, &interface)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS) {
                printf("Disk enumeration stopped (%lu).\n", GetLastError());
            }
            break;
        }

        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailA(devices, &interface, NULL, 0, &size, NULL);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A)) {
            continue;
        }
        SP_DEVICE_INTERFACE_DETAIL_DATA_A *detail = malloc(size);
        if (detail == NULL) {
            puts("Cannot allocate disk interface information.");
            break;
        }
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA info = { .cbSize = sizeof(info) };
        if (SetupDiGetDeviceInterfaceDetailA(devices, &interface, detail, size, NULL, &info)) {
            BOOL ufsParent = HasQualcommUfsParent(info.DevInst);
            HANDLE disk = CreateFileA(detail->DevicePath, GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (disk != INVALID_HANDLE_VALUE) {
                if (ProbeInterface(disk, ufsParent, &detected)) {
                    ++read;
                }
                CloseHandle(disk);
            } else if (ufsParent) {
                ++detected;
                printf("UFS disk %lu detected. Read-only open failed (%lu).\n",
                       detected, GetLastError());
            }
        }
        free(detail);
    }
    SetupDiDestroyDeviceInfoList(devices);
    printf("UFS disks detected: %lu. Successful reads: %lu.\n", detected, read);
    return read == 0;
}
