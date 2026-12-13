/** @file
  Export selected power records for the opt-in A730 profile. No GPU access.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseMemoryLib.h>
#include "../../../../../drivers/k60-a730/kmd/first/power_table.c"

STATIC
EFI_STATUS
PublishGpuPower (VOID)
{
  // mondrian.dts:67-70,133-136 and MemoryMapLib.c:20,34.
  EFI_ACPI_TABLE_PROTOCOL  *Acpi;
  EFI_PEI_HOB_POINTERS     Hob;
  CONST UINT8              *Db = (CONST UINT8 *)(UINTN)0x80860000;
  UINT8                    *Copy;
  UINT8                    Table[A730_OEM_BYTES];
  UINTN                    Key;
  UINTN                    DbCount  = 0;
  UINTN                    ZapCount = 0;
  EFI_STATUS               Status;

  for (Hob.Raw = GetHobList (); !END_OF_HOB_LIST (Hob); Hob.Raw = GET_NEXT_HOB (Hob)) {
    if ((GET_HOB_TYPE (Hob) != EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) ||
        (Hob.ResourceDescriptor->ResourceType != EFI_RESOURCE_MEMORY_RESERVED)) {
      continue;
    }
    if ((Hob.ResourceDescriptor->PhysicalStart == (UINTN)Db) &&
        (Hob.ResourceDescriptor->ResourceLength == A730_DB_BYTES)) {
      DbCount++;
    }
    if ((Hob.ResourceDescriptor->PhysicalStart == 0x8B91A000) &&
        (Hob.ResourceDescriptor->ResourceLength == 0x2000)) {
      ZapCount++;
    }
  }
  if ((DbCount != 1) || (ZapCount != 1)) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->AllocatePool (EfiBootServicesData, A730_DB_BYTES, (VOID **)&Copy);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CopyMem (Copy, Db, A730_DB_BYTES);
  MemoryFence ();
  Status = EFI_COMPROMISED_DATA;
  if ((CompareMem (Copy, Db, A730_DB_BYTES) == 0) &&
      a730_export_power (Copy, A730_DB_BYTES, Table, sizeof (Table))) {
    Status = Acpi->InstallAcpiTable (Acpi, Table, sizeof (Table), &Key);
  }
  ZeroMem (Copy, A730_DB_BYTES);
  gBS->FreePool (Copy);
  return Status;
}
