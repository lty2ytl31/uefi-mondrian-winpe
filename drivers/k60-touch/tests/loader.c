// SPDX-License-Identifier: BSD-2-Clause-Patent
// AAVMF test only. Boot the six-LU QEMU model with real device descriptions.
// Neither the rail record nor a GPU board owner exists in this VM. There is
// no replacement WDF interface or simulated input inside Windows.
#include <Uefi.h>
#include <Protocol/AcpiTable.h>
#define efi_main ufs_start
#include "../../k60-ufs/tests/loader.c"
#undef efi_main

static UINT8 touch[] = {
#include "WinPeTouch.inc"
};
static UINT8 gpu[] = {
#include "WinPeGpuResources.inc"
};
EFI_STATUS EFIAPI efi_main(EFI_HANDLE image,EFI_SYSTEM_TABLE *table)
{
    EFI_ACPI_TABLE_PROTOCOL *acpi;
    EFI_GUID id=EFI_ACPI_TABLE_PROTOCOL_GUID;
    UINTN key;
    EFI_STATUS status=table->BootServices->LocateProtocol(&id,NULL,(VOID **)&acpi);
    if (EFI_ERROR(status)) return status;
    status=acpi->InstallAcpiTable(acpi,touch,sizeof(touch),&key);
    if (EFI_ERROR(status)) return status;
    status=acpi->InstallAcpiTable(acpi,gpu,sizeof(gpu),&key);
    if (EFI_ERROR(status)) return status;
    table->ConOut->OutputString(table->ConOut,L"K60 test SSDTs published\r\n");
    return ufs_start(image,table);
}
