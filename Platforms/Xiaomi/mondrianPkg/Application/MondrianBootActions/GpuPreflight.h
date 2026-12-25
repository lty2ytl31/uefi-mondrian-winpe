/** @file
  Temporary SM8475 command DB inspection, explicitly selected at the menu.
  SPDX-License-Identifier: MIT
**/

// Use the identical parser and level conversion in UEFI and the WDK library.
#include "../../../../../drivers/k60-a730/kmd/power.c"

STATIC
BOOLEAN
GpuReservedRegion (UINT64 Base, UINT64 Bytes)
{
  EFI_PEI_HOB_POINTERS Hob;

  for (Hob.Raw = GetHobList (); !END_OF_HOB_LIST (Hob); Hob.Raw = GET_NEXT_HOB (Hob)) {
    if ((GET_HOB_TYPE (Hob) == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) &&
        (Hob.ResourceDescriptor->ResourceType == EFI_RESOURCE_MEMORY_RESERVED) &&
        (Hob.ResourceDescriptor->PhysicalStart == Base) &&
        (Hob.ResourceDescriptor->ResourceLength == Bytes)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
EFI_STATUS
ReportGpuPower (VOID)
{
  // mondrian.dts:67-70 and MemoryMapLib.c:20,34. No GPU MMIO or SCM.
  CONST UINT8              *Db = (CONST UINT8 *)(UINTN)0x80860000;
  UINT8                    *Copy;
  struct resource_data     Resources[COUNT];
  struct a730_tables       T;
  UINT32                   Crc;
  EFI_STATUS               Status;

  Print (L"K60 A730  |  AOP command DB  |  READ ONLY\r\n");
  Print (L"GPU off/on state untested. No clock or GPU access.\r\n");
  Print (L"ZAP reservation %s\r\n", GpuReservedRegion (0x8B91A000, 0x2000) ? L"present" : L"absent");
  if (!GpuReservedRegion ((UINTN)Db, A730_DB_BYTES)) {
    Print (L"No matching CMD DB reservation. Read skipped.\r\n");
    return EFI_NOT_FOUND;
  }

  Copy = AllocateCopyPool (A730_DB_BYTES, Db);
  if (Copy == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = EFI_COMPROMISED_DATA;
  if (CompareMem (Copy, Db, A730_DB_BYTES) != 0) {
    Print (L"CMD DB changed during capture\r\n");
    goto Done;
  }

  Print (L"Version %08x  magic %08x\r\n", u32 (Copy), u32 (Copy + 4));
  if (!decode (Copy, Resources)) {
    Print (L"DB resources rejected\r\n");
    for (UINTN I = 0; I < 8; ++I) {
      CONST UINT8 *Row = Copy + 8 + I * 16;
      if (u16 (Row) == 0) {
        break;
      }
      Print (L"Slave %u  entries %u  offsets %x/%x\r\n", u16 (Row),
             u16 (Row + 6), u16 (Row + 2), u16 (Row + 4));
    }
    goto Done;
  }

  for (UINTN I = 0; I < COUNT; ++I) {
    Print (L"%-8a  addr %08x  bytes %u", names[I], Resources[I].address, Resources[I].len);
    if (I < SH0 && trim (&Resources[I])) {
      Print (L"  max %u", u16 (Resources[I].data + Resources[I].len - 2));
    }
    Print (L"\r\n");
  }
  if (!a730_power_tables (0x07030002, Copy, A730_DB_BYTES, &T)) {
    Print (L"Power table rejected\r\n");
    goto Done;
  }
  Status = gBS->CalculateCrc32 (&T, sizeof (T), &Crc);
  if (!EFI_ERROR (Status)) {
    Print (L"Tables OK  %u GX  %u GMU  %u DDR  CRC %08x\r\n",
           T.perf[0], T.perf[1], T.bw[0], Crc);
    Print (L"Initial %u kHz  ARC %08x  BW %08x %08x %08x\r\n",
           T.perf[10], T.perf[8], T.bw[47], T.bw[48], T.bw[49]);
  }

Done:
  ZeroMem (Copy, A730_DB_BYTES);
  FreePool (Copy);
  return Status;
}
