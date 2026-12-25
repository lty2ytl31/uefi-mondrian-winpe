/** @file
  Publish real DDR affinity at the existing BDS ACPI update hook. No device
  drivers and no modification to the PE image.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <PiDxe.h>
#include <Library/AcpiTableUpdateLib.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/Smbios.h>
#include <MondrianBanks.h>

#define MONDRIAN_SRAT_CAPACITY  MONDRIAN_MAX_RANGES
#include <MondrianSrat.h>

#if MONDRIAN_WIN11_INSTALL || MONDRIAN_A730_RESOURCES
#include "GpuPower.h"
#if MONDRIAN_K9GP
#if MONDRIAN_KPRB
#include "ReadOnlyProbe.h"
#else
#include "PanelLease.h"
#include "LegacyFrameTrace.h"
#endif
#endif
#endif

#if MONDRIAN_WIN11_INSTALL
#include "Performance.h"
#endif

STATIC
EFI_STATUS
PublishSrat (CONST DDR_LIST *List)
{
  MONDRIAN_SRAT            Srat = { MONDRIAN_SRAT_FIXED_FIELDS };
  EFI_ACPI_TABLE_PROTOCOL *Acpi;
  EFI_STATUS               Status;
  UINTN                    Key;
  UINT32                   Size;

  if (List->Count == 0 || List->Count > MONDRIAN_MAX_RANGES) {
    return EFI_COMPROMISED_DATA;
  }

  for (UINT32 I = 0; I < List->Count; ++I) {
    CONST DDR_SPAN *R = &List->Ranges[I];
    if (R->End <= R->Base || ((R->Base | R->End) & 0xFFF) != 0 ||
        (I != 0 && List->Ranges[I-1].End > R->Base)) {
      return EFI_COMPROMISED_DATA;
    }

    Srat.Memory[I] = (EFI_ACPI_6_5_MEMORY_AFFINITY_STRUCTURE)DDR_AFFINITY (R->Base, R->End - R->Base);
  }

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Size = (UINT32)(OFFSET_OF (MONDRIAN_SRAT, Memory) + List->Count * sizeof (Srat.Memory[0]));
  Srat.Header.Header.Length = Size;
  Srat.Header.Header.Checksum = CalculateCheckSum8 ((UINT8 *)&Srat, Size);
  return Acpi->InstallAcpiTable (Acpi, &Srat, Size, &Key);
}

// The generic SMBIOS producer assumes one contiguous range starting at
// 0x80000000. Keep its array/device inventory. Replace just the Type 19 map
// after all five physical spans have been registered successfully.
STATIC
EFI_STATUS
PublishBankAddresses (CONST DDR_SPAN *Banks)
{
  EFI_SMBIOS_PROTOCOL     *Bios;
  EFI_SMBIOS_TABLE_HEADER *Original;
  EFI_SMBIOS_HANDLE        Current = SMBIOS_HANDLE_PI_RESERVED;
  EFI_SMBIOS_HANDLE        Handles[MONDRIAN_BANKS];
  EFI_SMBIOS_TYPE          Type = SMBIOS_TYPE_MEMORY_ARRAY_MAPPED_ADDRESS;
  EFI_HANDLE               Owner;
  EFI_STATUS               Status;
  UINTN                    Added = 0;
  struct {
    SMBIOS_TABLE_TYPE19 Record;
    CHAR8               End[2];
  } Item = { 0 };

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Bios);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Bios->GetNext (Bios, &Current, &Type, &Original, &Owner);
  if (EFI_ERROR (Status) || Original->Length != sizeof (Item.Record)) {
    return EFI_NOT_FOUND;
  }

  Item.Record.Hdr.Type = Type;
  Item.Record.Hdr.Length = sizeof (Item.Record);
  Item.Record.MemoryArrayHandle = ((SMBIOS_TABLE_TYPE19 *)Original)->MemoryArrayHandle;
  Item.Record.PartitionWidth = 1;
  for (; Added < MONDRIAN_BANKS; ++Added) {
    Item.Record.StartingAddress = (UINT32)(Banks[Added].Base >> 10);
    Item.Record.EndingAddress = (UINT32)((Banks[Added].End - 1) >> 10);
    Handles[Added] = SMBIOS_HANDLE_PI_RESERVED;
    Status = Bios->Add (Bios, Owner, &Handles[Added], (EFI_SMBIOS_TABLE_HEADER *)&Item.Record);
    if (EFI_ERROR (Status)) {
      break;
    }
  }

  if (Added == MONDRIAN_BANKS) {
    Status = Bios->Remove (Bios, Current);
  }
  if (EFI_ERROR (Status)) {
    while (Added > 0) {
      Bios->Remove (Bios, Handles[--Added]);
    }
  }

  return Status;
}

DDR_HANDOFF
VOID
UpdateAcpiTables (VOID)
{
  EFI_HOB_GUID_TYPE *Hob = GetFirstGuidHob (&gMondrianDdrMapHobGuid);
  MONDRIAN_DDR_MAP  *Map;
  EFI_STATUS         Status;

  if (Hob == NULL || GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (*Map)) {
    DEBUG ((DEBUG_ERROR, "K60 DDR: missing memory HOB\n"));
    return;
  }

  Map = GET_GUID_HOB_DATA (Hob);
#if MONDRIAN_KPRB && MONDRIAN_K9GP
  // Also report a missing/invalid FDT, without accessing display registers.
  PublishProbe (Map);
#endif
  Status = PublishSrat (&Map->Usable);
  DEBUG ((DEBUG_INFO, "K60 DDR: result %u, tuples %u, SRAT spans %u: %r\n",
          Map->Result, Map->Tuples, Map->Usable.Count, Status));
  if (!EFI_ERROR (Status) && Map->Result == DdrFull) {
    Status = PublishBankAddresses (Map->Banks);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "K60 DDR: SMBIOS ranges: %r\n", Status));
    }
#if MONDRIAN_WIN11_INSTALL || MONDRIAN_A730_RESOURCES
#if MONDRIAN_K9GP && !MONDRIAN_KPRB
    FrameTrace(Map->PanelHint);
    if (Map->PanelHint) PublishPanel (Map->PanelHint);
#endif
    Status = PublishGpuPower ();
    DEBUG ((DEBUG_INFO, "K60 GPU: ACPI power snapshot: %r\n", Status));
#endif
  }
}
