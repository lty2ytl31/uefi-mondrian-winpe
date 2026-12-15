// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <MondrianGpuLease.h>
#include "GpuOwner.h"

// The HOB list is inside the firmware trust boundary. This routine
// validates the grant's shape and binding, not the owner's hardware claims.
STATIC BOOLEAN
IssueLease (EFI_ACPI_TABLE_PROTOCOL *Acpi, CONST UINT8 *Power,
            CONST MONDRIAN_GPU_LEASE *Grant)
{
  UINT8 Table[64] = {
    'K','9','G','P',64,0,0,0,1,0,'Q','C','O','M','M',' ',
    'K','6','0','L','E','A','S','E',1,0,0,0,'K','6','0','G',1,0,0,0
  };
  // Scope (\_SB) { Name (K9OK, One) }. Publish last so Windows never
  // selects the TBU descriptor set on a failed lease installation.
  UINT8 Switch[49] = {
    'S','S','D','T',49,0,0,0,2,0,'Q','C','O','M','M',' ',
    'K','6','0','T','B','U',' ',' ',1,0,0,0,'K','6','0','G',1,0,0,0,
    0x10,12,0x5c,'_','S','B','_',8,'K','9','O','K',1
  };
  CONST CHAR8 Names[2][8] = {"mx.lvl","cx.lvl"};
  UINTN Key, Second;
  MONDRIAN_GPU_OWNER *Owner = NULL;
  EFI_HANDLE Handle = NULL;
  UINTN Size = sizeof (Handle);
  if (Grant->Version != 1 || Grant->Chip != 0x07030002 ||
      Grant->Rights != 511 || !Grant->Ticket || Grant->Ticket == 0xffffffff ||
      Grant->Zap != 0x8b91a000 || Grant->Bytes != 8192 ||
      u32 (Power) != 0x374d454f || u32 (Power+36) != Grant->Chip ||
      u32 (Power+44) != 1 || CalculateCheckSum8 (Power, A730_OEM_BYTES)) {
    return FALSE;
  }
  for (UINTN I = 0; I < 2; I++) {
    CONST UINT8 *Record = Power+48+144+24*(I+1);
    UINT32 Len = u16 (Record+20);
    UINT32 Pos = 48+144+24*7+u16 (Record+22);
    if (CompareMem (Record, Names[I], 8) || !Grant->Address[I] ||
        Grant->Address[I] != u32 (Record+16) || (Grant->Address[I] & 3) ||
        Len > 512 || (Len & 1) || Pos+Len > A730_OEM_BYTES ||
        !Grant->Rail[I] || Grant->Rail[I] > 15 || Grant->Rail[I]*2 >= Len ||
        !u16 (Power+Pos+Grant->Rail[I]*2)) {
      return FALSE;
    }
  }
  // A private HOB alone cannot authorize any SMC or MMIO. This
  // protocol is part of the trusted DXE base, never supplied by the OS.
  if (gBS->LocateHandle (ByProtocol, &gMondrianGpuOwnerProtocolGuid, NULL,
                         &Size, &Handle) != EFI_SUCCESS ||
      Size != sizeof (Handle) || !Handle ||
      gBS->HandleProtocol (Handle, &gMondrianGpuOwnerProtocolGuid,
                           (VOID **)&Owner) != EFI_SUCCESS ||
      !Owner || Owner->Revision != 2 || !Owner->Transition) {
    return FALSE;
  }
  if (!GpuTransfer (Owner, GpuAcquire, Grant)) {
    goto Quarantine;
  }
  if (!GpuPasSupported () || !GpuTcsIdle () || !GpuHalt () ||
      !GpuTransfer (Owner, GpuFreeze, Grant) || !GpuFrozen () ||
      !GpuSnapshot (0x03DE9000) || !GpuFrozen () ||
      !GpuSnapshot (0x03DED000) || !GpuFrozen () ||
      !GpuTransfer (Owner, GpuSeal, Grant) || !GpuCold () || !GpuTcsIdle ()) {
    goto Quarantine;
  }
  CopyMem (Table+36, &Grant->Chip, 28);
  Table[9] = CalculateCheckSum8 (Table, sizeof (Table));
  Switch[9] = CalculateCheckSum8 (Switch, sizeof (Switch));
  if (Acpi->InstallAcpiTable (Acpi, Table, sizeof (Table), &Key) != EFI_SUCCESS) {
    goto Quarantine;
  }
  if (Acpi->InstallAcpiTable (Acpi, Switch, sizeof (Switch), &Second) != EFI_SUCCESS) {
    Acpi->UninstallAcpiTable (Acpi, Key);
    goto Quarantine;
  }
  return TRUE;

Quarantine:
  GpuTransfer (Owner, GpuQuarantine, Grant);
  return FALSE;
}

STATIC VOID
PublishLease (EFI_ACPI_TABLE_PROTOCOL *Acpi, CONST UINT8 *Power, UINT32 TouchRail)
{
  STATIC BOOLEAN Attempted;
  EFI_HOB_GUID_TYPE *Hob;
  MONDRIAN_GPU_LEASE Grant;
  if (Attempted) {
    return;
  }
  Attempted = TRUE;
  Hob = GetFirstGuidHob (&gMondrianGpuLeaseHobGuid);
  if (!Hob || GET_GUID_HOB_DATA_SIZE (Hob) != sizeof (Grant) ||
      GetNextGuidHob (&gMondrianGpuLeaseHobGuid, GET_NEXT_HOB (Hob))) {
    return;
  }
  CopyMem (&Grant, GET_GUID_HOB_DATA (Hob), sizeof (Grant));
  if (Grant.TouchPolicy != 3 || Grant.TouchRail != TouchRail ||
      !IssueLease (Acpi, Power, &Grant)) {
    DEBUG ((DEBUG_ERROR, "K60 GPU: lease rejected\n"));
  }
}
