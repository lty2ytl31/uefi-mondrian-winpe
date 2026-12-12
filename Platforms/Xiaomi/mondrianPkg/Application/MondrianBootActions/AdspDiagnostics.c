/** @file
  Inspect the K60 ADSP charger transport and discover its firmware volumes.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "AdspDiagnostics.h"

// K60 stock FDT: smem_region@80900000 and remoteproc-adsp@03000000.
// SMEM layout: Linux drivers/soc/qcom/smem.c and PongPower/QcomSmem.c.
#define SMEM_TOC_MAGIC         0x434F5424  // "$TOC"
#define SMEM_PARTITION_MAGIC   0x54525024  // "$PRT"
#define SMEM_TOC_HEADER_SIZE   32
#define SMEM_TOC_ENTRY_SIZE    48
#define SMEM_PART_HEADER_SIZE  32
#define SMEM_ITEM_HEADER_SIZE  16
#define SMEM_ITEM_CANARY       0xA5A5
#define SMEM_ADSP_PID          2
#define PAR_PAGE_ADDRESS_MASK  0x000FFFFFFFFFF000ULL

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
BOOLEAN
IsSmemRangeMapped (
  IN UINTN  Address,
  IN UINTN  Length
  )
{
  UINTN   El;
  UINT64  Par;

  // Follow MondrianBootMemoryDxe's translation check before touching RAM.
  El = ArmReadCurrentEL ();
  if ((El != AARCH64_EL1) && (El != AARCH64_EL2)) {
    return FALSE;
  }

  for (UINTN Page = Address & ~EFI_PAGE_MASK; Page < Address + Length; Page += EFI_PAGE_SIZE) {
    if (El == AARCH64_EL1) {
      __asm__ volatile ("at s1e1r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Page) : "memory");
    } else {
      __asm__ volatile ("at s1e2r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Page) : "memory");
    }

    if (((Par & BIT0) != 0) || ((Par & PAR_PAGE_ADDRESS_MASK) != Page)) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
EFI_STATUS
FindAdspSmemItems (
  OUT ADSP_SMEM_ITEM  Items[AdspSmemItemCount]
  )
{
  EFI_MEMORY_REGION_DESCRIPTOR  Region;
  EFI_STATUS                    Status;
  UINTN                         Toc;
  UINTN                         TocOffset;
  UINTN                         Entry;
  UINTN                         Partition;
  UINT32                        Count;
  UINT32                        Hosts;
  UINT32                        Offset;
  UINT32                        Size;
  UINT32                        End;
  UINT32                        Cached;

  ZeroMem (Items, sizeof (ADSP_SMEM_ITEM) * AdspSmemItemCount);
  Status = LocateMemoryRegionByName ("SMEM", &Region);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Region.ArmAttributes != UNCACHED_UNBUFFERED) || (Region.Length < 2 * EFI_PAGE_SIZE)) {
    return EFI_UNSUPPORTED;
  }

  TocOffset = Region.Length - EFI_PAGE_SIZE;
  Toc       = (UINTN)Region.Address + TocOffset;
  if (!IsSmemRangeMapped (Toc, EFI_PAGE_SIZE)) {
    return EFI_NO_MAPPING;
  }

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
    if ((Offset == 0) || ((Offset & 7) != 0) || (Offset >= TocOffset) ||
        (Size < SMEM_PART_HEADER_SIZE) || (Size > TocOffset - Offset)) {
      return EFI_COMPROMISED_DATA;
    }

    Partition = (UINTN)Region.Address + Offset;
    if (!IsSmemRangeMapped (Partition, Size)) {
      return EFI_NO_MAPPING;
    }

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
CollectAdspFirmwareVolumes (
  OUT ADSP_USB_REPORT  *Report
  )
{
  EFI_HANDLE                   *Handles;
  EFI_PARTITION_INFO_PROTOCOL  *Info;
  UINTN                        Count;
  CHAR16                       Name[ARRAY_SIZE (Info->Info.Gpt.PartitionName) + 1];
  EFI_STATUS                   Status;

  Report->ModemA = EFI_NOT_FOUND;
  Report->ModemB = EFI_NOT_FOUND;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    Report->ModemA = Status;
    Report->ModemB = Status;
    return;
  }

  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_STATUS  *VolumeStatus;

    Status = gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || (Info->Type != PARTITION_TYPE_GPT)) {
      continue;
    }

    CopyMem (Name, Info->Info.Gpt.PartitionName, sizeof (Info->Info.Gpt.PartitionName));
    Name[ARRAY_SIZE (Name) - 1] = L'\0';
    if (StrCmp (Name, L"modem_a") == 0) {
      VolumeStatus = &Report->ModemA;
    } else if (StrCmp (Name, L"modem_b") == 0) {
      VolumeStatus = &Report->ModemB;
    } else {
      continue;
    }

    // Look up an existing filesystem binding without starting a driver or reading UFS.
    *VolumeStatus = gBS->OpenProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, NULL, NULL, NULL,
                                       EFI_OPEN_PROTOCOL_TEST_PROTOCOL);
  }

  FreePool (Handles);
}

VOID
CollectAdspUsbState (
  OUT ADSP_USB_REPORT  *Report
  )
{
  ADSP_SMEM_ITEM  Items[AdspSmemItemCount];

  ZeroMem (Report, sizeof (*Report));
  Report->Smem = FindAdspSmemItems (Items);
  if (!EFI_ERROR (Report->Smem)) {
    Report->Smp2pRx = Items[AdspSmp2pRx].Size;
    Report->Smp2pTx = Items[AdspSmp2pTx].Size;
    Report->Smp2p   = ReadAdspSmp2pState (&Items[AdspSmp2pRx], &Report->SlaveKernel);
    Report->GlinkDescriptor = Items[AdspGlinkDescriptor].Size;
    Report->GlinkTx         = Items[AdspGlinkTx].Size;
    Report->GlinkRx         = Items[AdspGlinkRx].Size;
    if (Report->GlinkDescriptor >= 16) {
      Report->GlinkRxHead = MmioRead32 (Items[AdspGlinkDescriptor].Address + 12);
      Report->GlinkRxTail = MmioRead32 (Items[AdspGlinkDescriptor].Address + 8);
    }
  }

  CollectAdspFirmwareVolumes (Report);
}

VOID
PrintAdspUsbState (
  IN CONST ADSP_USB_REPORT  *Report
  )
{
  Print (L"Shared memory: %r\r\n", Report->Smem);
  if (!EFI_ERROR (Report->Smem)) {
    Print (L"SMP2P RX/TX: %u/%u bytes\r\n", Report->Smp2pRx, Report->Smp2pTx);
    if (EFI_ERROR (Report->Smp2p)) {
      Print (L"slave-kernel: %r\r\n", Report->Smp2p);
    } else {
      Print (L"slave-kernel: %08x\r\n", Report->SlaveKernel);
      Print (L"DSP ready: %u, fatal: %u\r\n", (Report->SlaveKernel & BIT1) != 0, (Report->SlaveKernel & BIT0) != 0);
    }

    Print (L"GLINK desc/TX/RX: %u/%u/%u B\r\n", Report->GlinkDescriptor, Report->GlinkTx, Report->GlinkRx);
    if (Report->GlinkDescriptor >= 16) {
      Print (L"GLINK RX head/tail: %u/%u\r\n", Report->GlinkRxHead, Report->GlinkRxTail);
    }
  }

  Print (L"modem_a filesystem: %r\r\n", Report->ModemA);
  Print (L"modem_b filesystem: %r\r\n", Report->ModemB);
}
