/** @file
  Read the K60 ADSP charger transport state and locate its firmware.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/FileHandleLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

// K60 stock FDT: smem_region@80900000 and remoteproc-adsp@03000000.
// Format: linux-mondrian smem.c and qcom_glink_smem.c.
#define SMEM_BASE              0x80900000
#define SMEM_TOC_OFFSET        (0x200000 - EFI_PAGE_SIZE)
#define SMEM_TOC_MAGIC         0x434F5424  // "$TOC"
#define SMEM_PARTITION_MAGIC   0x54525024  // "$PRT"
#define SMEM_TOC_HEADER_SIZE   32
#define SMEM_TOC_ENTRY_SIZE    48
#define SMEM_PART_HEADER_SIZE  32
#define SMEM_ITEM_HEADER_SIZE  16
#define SMEM_ITEM_CANARY       0xA5A5
#define SMEM_ADSP_PID          2

#define SMP2P_MAGIC            0x504D5324  // "$SMP"
#define SMP2P_HEADER_SIZE      20
#define SMP2P_ENTRY_SIZE       20
#define SMP2P_NAME_SIZE        16

typedef struct {
  UINTN   Address;
  UINT32  Size;
} ADSP_SMEM_ITEM;

enum {
  AdspSmp2pRx,
  AdspSmp2pTx,
  AdspGlinkDescriptor,
  AdspGlinkTx,
  AdspGlinkRx,
  AdspSmemItemCount
};

STATIC CONST UINT16  mAdspItemIds[AdspSmemItemCount] = { 443, 429, 478, 479, 480 };

STATIC
EFI_STATUS
FindAdspSmemItems (
  OUT ADSP_SMEM_ITEM  Items[AdspSmemItemCount]
  )
{
  UINTN   Toc;
  UINTN   Entry;
  UINTN   Partition;
  UINT32  Count;
  UINT32  Hosts;
  UINT32  Offset;
  UINT32  Size;
  UINT32  End;
  UINT32  Cached;

  ZeroMem (Items, sizeof (ADSP_SMEM_ITEM) * AdspSmemItemCount);
  Toc = SMEM_BASE + SMEM_TOC_OFFSET;
  InvalidateDataCacheRange ((VOID *)Toc, EFI_PAGE_SIZE);
  if ((MmioRead32 (Toc) != SMEM_TOC_MAGIC) || (MmioRead32 (Toc + 4) != 1)) {
    return EFI_UNSUPPORTED;
  }

  Count = MmioRead32 (Toc + 8);
  if (Count > (EFI_PAGE_SIZE - SMEM_TOC_HEADER_SIZE) / SMEM_TOC_ENTRY_SIZE) {
    return EFI_COMPROMISED_DATA;
  }

  for (UINT32 Index = 0; Index < Count; Index++) {
    Entry = Toc + SMEM_TOC_HEADER_SIZE + Index * SMEM_TOC_ENTRY_SIZE;
    Hosts = MmioRead32 (Entry + 12);
    if ((Hosts != SMEM_ADSP_PID) && (Hosts != (SMEM_ADSP_PID << 16))) {
      continue;
    }

    Offset = MmioRead32 (Entry);
    Size   = MmioRead32 (Entry + 4);
    if ((Offset == 0) || ((Offset & 7) != 0) || (Offset >= SMEM_TOC_OFFSET) ||
        (Size < SMEM_PART_HEADER_SIZE) || (Size > SMEM_TOC_OFFSET - Offset)) {
      return EFI_COMPROMISED_DATA;
    }

    Partition = SMEM_BASE + Offset;
    InvalidateDataCacheRange ((VOID *)Partition, Size);
    if ((MmioRead32 (Partition) != SMEM_PARTITION_MAGIC) ||
        (MmioRead32 (Partition + 4) != Hosts) || (MmioRead32 (Partition + 8) != Size)) {
      return EFI_COMPROMISED_DATA;
    }

    End    = MmioRead32 (Partition + 12);
    Cached = MmioRead32 (Partition + 16);
    if ((End < SMEM_PART_HEADER_SIZE) || (End > Cached) || (Cached > Size)) {
      return EFI_COMPROMISED_DATA;
    }

    // The SMP2P and native GLINK clients allocate their items uncached.
    Offset = SMEM_PART_HEADER_SIZE;
    while (Offset < End) {
      UINT32  Item;
      UINT32  Padding;
      UINT32  HeaderSize;
      UINT32  DataSize;

      if (((Offset & 3) != 0) || (End - Offset < SMEM_ITEM_HEADER_SIZE)) {
        return EFI_COMPROMISED_DATA;
      }

      Entry      = Partition + Offset;
      Item       = MmioRead32 (Entry);
      DataSize   = MmioRead32 (Entry + 4);
      Padding    = MmioRead32 (Entry + 8);
      HeaderSize = SMEM_ITEM_HEADER_SIZE + (Padding >> 16);
      if (((Item & MAX_UINT16) != SMEM_ITEM_CANARY) || ((HeaderSize & 3) != 0) ||
          (HeaderSize > End - Offset) || (DataSize > End - Offset - HeaderSize) ||
          ((Padding & MAX_UINT16) > DataSize)) {
        return EFI_COMPROMISED_DATA;
      }

      for (UINTN Match = 0; Match < ARRAY_SIZE (mAdspItemIds); Match++) {
        if ((Item >> 16) == mAdspItemIds[Match]) {
          Items[Match].Address = Entry + HeaderSize;
          Items[Match].Size    = DataSize - (Padding & MAX_UINT16);
          break;
        }
      }

      Offset += HeaderSize + DataSize;
    }

    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
ReadAdspSmp2pState (
  IN  CONST ADSP_SMEM_ITEM  *Item,
  OUT UINT32               *State
  )
{
  UINTN   Entry;
  UINT32  Counts;
  UINT32  Valid;
  UINT32  Version;
  STATIC CONST CHAR8  Name[] = "slave-kernel";

  if (Item->Address == 0) {
    return EFI_NOT_FOUND;
  }

  if (Item->Size < SMP2P_HEADER_SIZE) {
    return EFI_COMPROMISED_DATA;
  }

  Version = MmioRead32 (Item->Address + 4) & MAX_UINT8;
  if (Version == 0) {
    return EFI_NOT_READY;
  }

  if ((Version != 1) && (Version != 2)) {
    return EFI_UNSUPPORTED;
  }

  if ((MmioRead32 (Item->Address) != SMP2P_MAGIC) || (MmioRead32 (Item->Address + 8) != SMEM_ADSP_PID)) {
    return EFI_COMPROMISED_DATA;
  }

  Counts = MmioRead32 (Item->Address + 12);
  Valid  = Counts >> 16;
  if ((Valid > (Counts & MAX_UINT16)) || (Valid > (Item->Size - SMP2P_HEADER_SIZE) / SMP2P_ENTRY_SIZE)) {
    return EFI_COMPROMISED_DATA;
  }

  for (UINT32 Index = 0; Index < Valid; Index++) {
    Entry = Item->Address + SMP2P_HEADER_SIZE + Index * SMP2P_ENTRY_SIZE;
    if (CompareMem ((CONST VOID *)Entry, Name, sizeof (Name)) == 0) {
      *State = MmioRead32 (Entry + SMP2P_NAME_SIZE);
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

STATIC
VOID
ReportAdspTransport (
  VOID
  )
{
  ADSP_SMEM_ITEM  Items[AdspSmemItemCount];
  EFI_STATUS      Status;
  UINT32          State;

  Status = FindAdspSmemItems (Items);
  Print (L"ADSP shared memory: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return;
  }

  Print (L"ADSP SMP2P RX/TX: %u/%u bytes\r\n", Items[AdspSmp2pRx].Size, Items[AdspSmp2pTx].Size);
  Status = ReadAdspSmp2pState (&Items[AdspSmp2pRx], &State);
  if (!EFI_ERROR (Status)) {
    Print (L"ADSP slave-kernel: %08x (ready %u, fatal %u)\r\n", State, (State & BIT1) != 0, (State & BIT0) != 0);
  } else {
    Print (L"ADSP slave-kernel: %r\r\n", Status);
  }

  Print (L"ADSP GLINK descriptor/TX/RX: %u/%u/%u bytes\r\n",
         Items[AdspGlinkDescriptor].Size, Items[AdspGlinkTx].Size, Items[AdspGlinkRx].Size);
  if (Items[AdspGlinkDescriptor].Size >= 16) {
    Print (L"ADSP GLINK RX head/tail: %u/%u\r\n",
           MmioRead32 (Items[AdspGlinkDescriptor].Address + 12),
           MmioRead32 (Items[AdspGlinkDescriptor].Address + 8));
  }
}

STATIC
EFI_STATUS
GetAdspFirmwareSize (
  IN  EFI_HANDLE  PartitionHandle,
  OUT UINT64      *Size
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Firmware;
  EFI_STATUS                       Status;
  UINT32                           ElfMagic;
  UINTN                            ReadSize;

  gBS->ConnectController (PartitionHandle, NULL, NULL, TRUE);
  Status = gBS->HandleProtocol (PartitionHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Volume);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Volume->OpenVolume (Volume, &Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, &Firmware, L"\\image\\adsp.mdt", EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ReadSize = sizeof (ElfMagic);
  Status   = Firmware->Read (Firmware, &ReadSize, &ElfMagic);
  if (!EFI_ERROR (Status)) {
    if ((ReadSize != sizeof (ElfMagic)) || (ElfMagic != 0x464C457F)) {
      Status = EFI_LOAD_ERROR;
    } else {
      Status = FileHandleGetSize (Firmware, Size);
    }
  }

  Firmware->Close (Firmware);
  return Status;
}

STATIC
VOID
ReportAdspFirmware (
  VOID
  )
{
  EFI_HANDLE                   *Handles;
  EFI_PARTITION_INFO_PROTOCOL  *Info;
  UINTN                        Count;
  CHAR16                       Name[ARRAY_SIZE (Info->Info.Gpt.PartitionName) + 1];
  BOOLEAN                      Found;
  EFI_STATUS                   Status;
  UINT64                       Size;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    Print (L"ADSP firmware partition: %r\r\n", Status);
    return;
  }

  Found = FALSE;
  for (UINTN Index = 0; Index < Count; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || (Info->Type != PARTITION_TYPE_GPT)) {
      continue;
    }

    CopyMem (Name, Info->Info.Gpt.PartitionName, sizeof (Info->Info.Gpt.PartitionName));
    Name[ARRAY_SIZE (Name) - 1] = L'\0';
    if ((StrCmp (Name, L"modem_a") != 0) && (StrCmp (Name, L"modem_b") != 0)) {
      continue;
    }

    Found = TRUE;
    Status = GetAdspFirmwareSize (Handles[Index], &Size);
    if (EFI_ERROR (Status)) {
      Print (L"ADSP %s adsp.mdt: %r\r\n", Name, Status);
    } else {
      Print (L"ADSP %s adsp.mdt: ELF, %Lu bytes\r\n", Name, Size);
    }
  }

  FreePool (Handles);
  if (!Found) {
    Print (L"ADSP firmware partition: modem_a/b not exposed\r\n");
  }
}

VOID
ReportAdspUsbState (
  VOID
  )
{
  ReportAdspTransport ();
  ReportAdspFirmware ();
}
