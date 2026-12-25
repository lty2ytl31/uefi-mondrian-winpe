/** @file
  Export selected power records for the opt-in A730 profile. No GPU access.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/BaseMemoryLib.h>
#include "../../../../../drivers/k60-a730/kmd/first/power_table.c"

#if MONDRIAN_K9GP
#include "K9gp.h"
#endif

#if MONDRIAN_TOUCH
// Mondrian DT 3e34760:5671-5686,11994-12037. Only pass the VRM address
// of the board's 1.8 V LDO. Never expose the physical command DB.
STATIC
UINT32
PublishTouchRail (EFI_ACPI_TABLE_PROTOCOL *Acpi, CONST UINT8 *Db)
{
  UINT8 Table[48] = {
    'O','E','M','8',48,0,0,0,1,0,'Q','C','O','M','M',' ',
    'K','6','0','T','S','0','0','1',1,0,0,0,'K','6','0','T',1,0,0,0,
    0,0,0,0,'l','d','o','c','2',0,0,0
  };
  UINT32 Address = 0;
  UINT32 Start[8], End[8];
  UINTN  Key;

  if (!u32 (Db) || u32 (Db+4) != 0x0c0330db) {
    return 0;
  }
  for (UINTN I = 0; I < 8; I++) {
    CONST UINT8 *H = Db+8+16*I;
    if (u16 (H) == 0) {
      break;
    }
    Start[I] = 144 + u16 (H+2);
    End[I] = Start[I] + 24*u16 (H+6);
    if (End[I] > A730_DB_BYTES) {
      return 0;
    }
    for (UINTN J = 0; J < I; J++) {
      if (Start[I] < End[J] && Start[J] < End[I]) {
        return 0;
      }
    }
    for (UINT32 P = Start[I]; P < End[I]; P += 24) {
      if (CompareMem (Db+P, Table+40, 8) == 0) {
        if (Address || u16 (H) != 4) {
          return 0;
        }
        Address = u32 (Db+P+16);
        if ((Address & 0xFFFF000F) != 0x40000) {
          return 0;
        }
      }
    }
  }
  if (Address != 0) {
    CopyMem (Table+36, &Address, 4);
    Table[9] = CalculateCheckSum8 (Table, sizeof (Table));
    if (Acpi->InstallAcpiTable (Acpi, Table, sizeof (Table), &Key) == EFI_SUCCESS) {
      return Address;
    }
  }
  return 0;
}
#endif

STATIC
EFI_STATUS
PublishGpuPower (VOID)
{
  // mondrian.dts:67-70,133-136 and MemoryMapLib.c:20,34.
  EFI_ACPI_TABLE_PROTOCOL  *Acpi;
  EFI_PEI_HOB_POINTERS     Hob;
  CONST UINT8              *Db = (CONST UINT8 *)(UINTN)0x80860000;
  UINT8                    *Copy;
#if !MONDRIAN_WIN11_INSTALL
  UINT8                    Table[A730_OEM_BYTES];
  UINTN                    Key;
#endif
  UINTN                    DbCount  = 0;
#if !MONDRIAN_WIN11_INSTALL
  UINTN                    ZapCount = 0;
#endif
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
#if !MONDRIAN_WIN11_INSTALL
    if ((Hob.ResourceDescriptor->PhysicalStart == 0x8B91A000) &&
        (Hob.ResourceDescriptor->ResourceLength == 0x2000)) {
      ZapCount++;
    }
#endif
  }
#if !MONDRIAN_WIN11_INSTALL
  if (ZapCount != 1) return EFI_NOT_FOUND;
#endif
  if (DbCount != 1) {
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
  if (CompareMem (Copy, Db, A730_DB_BYTES) == 0) {
#if !MONDRIAN_WIN11_INSTALL
    if (a730_export_power (Copy, A730_DB_BYTES, Table, sizeof (Table))) {
      Status = Acpi->InstallAcpiTable (Acpi, Table, sizeof (Table), &Key);
    }
#endif
#if MONDRIAN_TOUCH
#if MONDRIAN_K9GP
    UINT32 TouchRail = PublishTouchRail (Acpi, Copy);
    if (Status == EFI_SUCCESS && TouchRail) {
      PublishLease (Acpi, Table, TouchRail);
    }
#else
#if MONDRIAN_WIN11_INSTALL
    Status = PublishTouchRail (Acpi, Copy) ? EFI_SUCCESS : EFI_NOT_FOUND;
#else
    PublishTouchRail (Acpi, Copy);
#endif
#endif
#endif
  }
  ZeroMem (Copy, A730_DB_BYTES);
  gBS->FreePool (Copy);
  return Status;
}
