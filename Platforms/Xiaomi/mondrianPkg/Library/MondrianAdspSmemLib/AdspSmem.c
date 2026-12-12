/** @file
  Access the APSS/ADSP partition in K60 Qualcomm shared memory.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/MondrianAdspSmemLib.h>
#include <Library/TimerLib.h>

// K60 stock FDT: smem_region@80900000 and remoteproc-adsp@03000000.
// SMEM layout: Linux drivers/soc/qcom/smem.c and PongPower/QcomSmem.c.
#define SMEM_TOC_MAGIC         0x434F5424  // "$TOC"
#define SMEM_PARTITION_MAGIC   0x54525024  // "$PRT"
#define SMEM_TOC_HEADER_SIZE   32
#define SMEM_TOC_ENTRY_SIZE    48
#define SMEM_PART_HEADER_SIZE  32
#define SMEM_ITEM_HEADER_SIZE  16
#define SMEM_ITEM_CANARY       0xA5A5
#define PAR_PAGE_ADDRESS_MASK  0x000FFFFFFFFFF000ULL

#define SMP2P_MAGIC            0x504D5324  // "$SMP"
#define SMP2P_HEADER_SIZE      20
#define SMP2P_ENTRY_SIZE       20
#define SMP2P_NAME_SIZE        16
#define SMP2P_MAX_ENTRIES      16
#define SMP2P_MAX_VERSION      2
#define SMP2P_ITEM_SIZE        (SMP2P_HEADER_SIZE + SMP2P_ENTRY_SIZE * SMP2P_MAX_ENTRIES)

// Stock K60 FDT: hwlock 3 belongs to SMEM. The APSS owner ID is 1.
#define SMEM_HWLOCK            0x01F43000
#define SMEM_HWLOCK_APPS       1
#define IPCC_SEND              0x0ED1800C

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

EFI_STATUS
EFIAPI
MondrianLocateAdspSmem (
  OUT ADSP_SMEM_PARTITION  *Partition
  )
{
  EFI_MEMORY_REGION_DESCRIPTOR  Region;
  EFI_STATUS                    Status;
  UINTN                         Toc;
  UINTN                         TocOffset;
  UINTN                         Entry;
  UINTN                         Base;
  UINT32                        Count;
  UINT32                        Hosts;
  UINT32                        Offset;
  UINT32                        Size;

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
    if ((Hosts != ADSP_SMEM_REMOTE_PID) && (Hosts != (ADSP_SMEM_REMOTE_PID << 16))) {
      continue;
    }

    Offset = MmioRead32 (Entry);
    Size   = MmioRead32 (Entry + 4);
    if ((Offset == 0) || ((Offset & 7) != 0) || (Offset >= TocOffset) ||
        (Size < SMEM_PART_HEADER_SIZE) || (Size > TocOffset - Offset)) {
      return EFI_COMPROMISED_DATA;
    }

    Base = (UINTN)Region.Address + Offset;
    if (!IsSmemRangeMapped (Base, Size)) {
      return EFI_NO_MAPPING;
    }

    if ((MmioRead32 (Base) != SMEM_PARTITION_MAGIC) ||
        (MmioRead32 (Base + 4) != Hosts) || (MmioRead32 (Base + 8) != Size)) {
      return EFI_COMPROMISED_DATA;
    }

    Partition->Base = Base;
    Partition->Size = Size;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

EFI_STATUS
EFIAPI
MondrianReadAdspSmem (
  IN  CONST ADSP_SMEM_PARTITION  *Partition,
  OUT ADSP_SMEM_ITEM             Items[AdspSmemItemCount]
  )
{
  UINT32  End;
  UINT32  Cached;
  UINT32  Offset;
  UINTN   Entry;

  ZeroMem (Items, sizeof (ADSP_SMEM_ITEM) * AdspSmemItemCount);
  End    = MmioRead32 (Partition->Base + 12);
  Cached = MmioRead32 (Partition->Base + 16);
  if ((End < SMEM_PART_HEADER_SIZE) || (End > Cached) || (Cached > Partition->Size)) {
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

    Entry      = Partition->Base + Offset;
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

EFI_STATUS
EFIAPI
MondrianReadAdspSmp2p (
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

  if ((MmioRead32 (Item->Address) != SMP2P_MAGIC) || (MmioRead32 (Item->Address + 8) != ADSP_SMEM_REMOTE_PID)) {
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

VOID
EFIAPI
MondrianRingAdspIpcc (
  IN UINT16  Client,
  IN UINT16  Signal
  )
{
  __asm__ volatile ("dsb oshst" ::: "memory");
  MmioWrite32 (IPCC_SEND, ((UINT32)Client << 16) | Signal);
}

STATIC
EFI_STATUS
AllocateAdspSmp2p (
  IN  CONST ADSP_SMEM_PARTITION  *Partition,
  OUT UINTN                     *Address
  )
{
  ADSP_SMEM_ITEM  Items[AdspSmemItemCount];
  EFI_STATUS      Status;
  UINT32          End;
  UINT32          Cached;
  UINTN           Entry;
  UINT32          AlignedSize;

  Status = MondrianReadAdspSmem (Partition, Items);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (Items[AdspSmp2pTx].Address != 0) {
    if (Items[AdspSmp2pTx].Size < SMP2P_ITEM_SIZE) {
      return EFI_COMPROMISED_DATA;
    }

    *Address = Items[AdspSmp2pTx].Address;
    return EFI_SUCCESS;
  }

  AlignedSize = ALIGN_VALUE (SMP2P_ITEM_SIZE, 8);
  End         = MmioRead32 (Partition->Base + 12);
  Cached      = MmioRead32 (Partition->Base + 16);
  if ((Cached > Partition->Size) || (End > Cached) ||
      (SMEM_ITEM_HEADER_SIZE + AlignedSize > Cached - End)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Entry = Partition->Base + End;
  MmioWrite32 (Entry, ((UINT32)mAdspItemIds[AdspSmp2pTx] << 16) | SMEM_ITEM_CANARY);
  MmioWrite32 (Entry + 4, AlignedSize);
  MmioWrite32 (Entry + 8, AlignedSize - SMP2P_ITEM_SIZE);
  MmioWrite32 (Entry + 12, 0);
  *Address = Entry + SMEM_ITEM_HEADER_SIZE;
  ZeroMem ((VOID *)*Address, AlignedSize);
  __asm__ volatile ("dsb oshst" ::: "memory");
  MmioWrite32 (Partition->Base + 12, End + SMEM_ITEM_HEADER_SIZE + AlignedSize);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
MondrianPrepareAdspSmp2p (
  IN CONST ADSP_SMEM_PARTITION  *Partition
  )
{
  STATIC CONST CHAR8  Name[] = "master-kernel";
  EFI_STATUS          Status;
  UINTN               Address;

  // Allocate only the APSS item under the same hardware mutex as Linux.
  for (UINTN Attempt = 0; Attempt < 1000; Attempt++) {
    MmioWrite32 (SMEM_HWLOCK, SMEM_HWLOCK_APPS);
    if (MmioRead32 (SMEM_HWLOCK) != SMEM_HWLOCK_APPS) {
      MicroSecondDelay (10);
      continue;
    }

    Status = AllocateAdspSmp2p (Partition, &Address);
    if (!EFI_ERROR (Status)) {
      ZeroMem ((VOID *)Address, SMP2P_ITEM_SIZE);
      CopyMem ((VOID *)(Address + SMP2P_HEADER_SIZE), Name, sizeof (Name));
      MmioWrite32 (Address, SMP2P_MAGIC);
      MmioWrite32 (Address + 8, ADSP_SMEM_REMOTE_PID << 16);
      MmioWrite32 (Address + 12, (1U << 16) | SMP2P_MAX_ENTRIES);
      __asm__ volatile ("dsb oshst" ::: "memory");
      MmioWrite32 (Address + 4, SMP2P_MAX_VERSION);
    }

    __asm__ volatile ("dsb oshst" ::: "memory");
    MmioWrite32 (SMEM_HWLOCK, 0);
    if (!EFI_ERROR (Status)) {
      MondrianRingAdspIpcc (ADSP_IPCC_LPASS, ADSP_IPCC_SMP2P);
    }

    return Status;
  }

  return EFI_TIMEOUT;
}

VOID
EFIAPI
MondrianNegotiateAdspSmp2p (
  IN CONST ADSP_SMEM_ITEM  Items[AdspSmemItemCount]
  )
{
  UINT32  Remote;
  UINT32  Local;

  if ((Items[AdspSmp2pRx].Size < SMP2P_HEADER_SIZE) ||
      (Items[AdspSmp2pTx].Size < SMP2P_HEADER_SIZE) ||
      (MmioRead32 (Items[AdspSmp2pRx].Address) != SMP2P_MAGIC) ||
      (MmioRead32 (Items[AdspSmp2pRx].Address + 8) != ADSP_SMEM_REMOTE_PID)) {
    return;
  }

  Remote = MmioRead32 (Items[AdspSmp2pRx].Address + 4) & MAX_UINT8;
  Local  = MmioRead32 (Items[AdspSmp2pTx].Address + 4) & MAX_UINT8;
  if ((Remote != 0) && (Remote < Local)) {
    MmioWrite32 (Items[AdspSmp2pTx].Address + 4, Remote);
    MondrianRingAdspIpcc (ADSP_IPCC_LPASS, ADSP_IPCC_SMP2P);
  }
}
