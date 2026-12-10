/** @file
  Publish the Mondrian bootloader initrd's tagged disk image as a read-only disk.

  The x0/HOB handoff follows UniXNU's ShengBootMemoryDxe. Unlike its raw FAT
  assumption, scan a bounded initrd for a length/CRC-checked disk envelope:
  Android v4 can concatenate the vendor ramdisk before the boot ramdisk.
  On the device, the firmware memory map reserves the entire ABL staging
  area for the lifetime of the disk.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Guid/Fdt.h>
#include <Library/ArmMmuLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include "MondrianInitrd.h"

STATIC CONST UINT8 *mRamBase;
STATIC EFI_BLOCK_IO_MEDIA mMedia;

// A bootloader-owned buffer need not be covered by the firmware's static map.
// AT reports a translation fault without dereferencing an unmapped pointer.
STATIC EFI_STATUS MakeReadable (UINT64 Address, UINTN Size) {
  UINT64 Base, End, Page, El, Par;
  if (Address < SIZE_1MB || Size == 0 || Size > MONDRIAN_DISK_MAX_INITRD ||
      Address >= LShiftU64 (1, 48) || Size > LShiftU64 (1, 48) - Address) { return EFI_INVALID_PARAMETER; }
  Base = Address & ~((UINT64)EFI_PAGE_SIZE - 1);
  End = ALIGN_VALUE (Address + Size, EFI_PAGE_SIZE);
  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  for (Page = Base; Page < End; Page += EFI_PAGE_SIZE) {
    if (El == 4) { __asm__ volatile ("at s1e1r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Page) : "memory"); }
    else if (El == 8) { __asm__ volatile ("at s1e2r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Page) : "memory"); }
    else { return EFI_UNSUPPORTED; }
    if ((Par & 1) != 0) { return ArmSetMemoryAttributes (Base, End - Base, EFI_MEMORY_WB | EFI_MEMORY_XP, 0); }
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI Reset (EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Flush (EFI_BLOCK_IO_PROTOCOL *This) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI Write (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Size, VOID *Buffer) {
  return EFI_WRITE_PROTECTED;
}
STATIC EFI_STATUS EFIAPI Read (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Size, VOID *Buffer) {
  if (MediaId != mMedia.MediaId) { return EFI_MEDIA_CHANGED; }
  if (Size == 0) { return EFI_SUCCESS; }
  if (Buffer == NULL) { return EFI_INVALID_PARAMETER; }
  if (Size % 512 != 0) { return EFI_BAD_BUFFER_SIZE; }
  if (Lba > mMedia.LastBlock || Size / 512 > mMedia.LastBlock + 1 - Lba) { return EFI_INVALID_PARAMETER; }
  CopyMem (Buffer, mRamBase + Lba * 512, Size);
  return EFI_SUCCESS;
}
STATIC EFI_BLOCK_IO_PROTOCOL mBlock = {
  EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, Reset, Read, Write, Flush
};
#pragma pack(1)
STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mPath = {
  {{HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof (VENDOR_DEVICE_PATH), 0}},
   {0}},
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {sizeof (EFI_DEVICE_PATH_PROTOCOL), 0}}
};
#pragma pack()

STATIC BOOLEAN InitrdRange (VOID *Fdt, UINT64 *Start, UINT64 *End) {
  INT32 Node, ASize, BSize;
  CONST VOID *A, *B;
  Node = FdtPathOffset (Fdt, "/chosen");
  if (Node < 0) { return FALSE; }
  A = FdtGetProp (Fdt, Node, "linux,initrd-start", &ASize);
  B = FdtGetProp (Fdt, Node, "linux,initrd-end", &BSize);
  if (A == NULL || B == NULL || (ASize != 4 && ASize != 8) || (BSize != 4 && BSize != 8)) { return FALSE; }
  *Start = ASize == 8 ? Fdt64ToCpu (ReadUnaligned64 (A)) : Fdt32ToCpu (ReadUnaligned32 (A));
  *End = BSize == 8 ? Fdt64ToCpu (ReadUnaligned64 (B)) : Fdt32ToCpu (ReadUnaligned32 (B));
  return *Start != 0 && *End > *Start && *End <= MAX_UINTN && *End - *Start <= MONDRIAN_DISK_MAX_INITRD;
}

STATIC
BOOLEAN
ValidDiskHeader (
  IN CONST UINT8  *Disk,
  IN UINTN        Bytes,
  IN UINT32       Format
  )
{
  UINT32  Sectors;

  if ((Disk[510] != 0x55) || (Disk[511] != 0xAA)) {
    return FALSE;
  }

  if (Format == MONDRIAN_DISK_FORMAT_GPT) {
    // PartitionDxe verifies the GPT headers and entries when it binds to the disk.
    return (Bytes >= 1024) && (CompareMem (Disk + 512, "EFI PART", 8) == 0);
  }

  if ((Format != MONDRIAN_DISK_FORMAT_FAT) ||
      (ReadUnaligned16 ((CONST UINT16 *)(Disk + 11)) != 512)) {
    return FALSE;
  }

  Sectors = ReadUnaligned16 ((CONST UINT16 *)(Disk + 19));
  if (Sectors == 0) {
    Sectors = ReadUnaligned32 ((CONST UINT32 *)(Disk + 32));
  }

  return Sectors == Bytes / 512;
}

STATIC EFI_STATUS Publish (UINT64 Start, UINT64 End, BOOLEAN AlreadyReserved) {
  CONST UINT8 *Bytes, *Header, *Disk;
  UINTN Span, Index, DiskBytes;
  UINT64 Size;
  UINT32 Crc, Format;
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS Copy;
  EFI_HANDLE Handle;
  Bytes = (CONST UINT8 *)(UINTN)Start;
  Span = (UINTN)(End - Start);
  if (Span < MONDRIAN_DISK_HEADER_BYTES + 512) { return EFI_NOT_FOUND; }
  for (Index = 0; Index <= Span - MONDRIAN_DISK_HEADER_BYTES - 512; ++Index) {
    Header = Bytes + Index;
    if ((Header[0] != MONDRIAN_DISK_MAGIC[0]) ||
        (CompareMem (Header, MONDRIAN_DISK_MAGIC, sizeof (MONDRIAN_DISK_MAGIC) - 1) != 0)) {
      continue;
    }
    if (ReadUnaligned32 ((CONST UINT32 *)(Header + 12)) != MONDRIAN_DISK_HEADER_BYTES) { continue; }
    Format = ReadUnaligned32 ((CONST UINT32 *)(Header + 8));
    Size = ReadUnaligned64 ((CONST UINT64 *)(Header + 16));
    if (Size < 512 || Size % 512 != 0 || Size > Span - Index - MONDRIAN_DISK_HEADER_BYTES) { continue; }
    DiskBytes = (UINTN)Size;
    Disk = Header + MONDRIAN_DISK_HEADER_BYTES;
    if (!ValidDiskHeader (Disk, DiskBytes, Format)) { continue; }
    Status = gBS->CalculateCrc32 ((VOID *)Disk, DiskBytes, &Crc);
    if (EFI_ERROR (Status) || Crc != ReadUnaligned32 ((CONST UINT32 *)(Header + 24))) { continue; }
    Copy = 0;
    if (!AlreadyReserved) {
      Status = gBS->AllocatePages (AllocateAnyPages, EfiReservedMemoryType, EFI_SIZE_TO_PAGES (DiskBytes), &Copy);
      if (EFI_ERROR (Status)) { return Status; }
      CopyMem ((VOID *)(UINTN)Copy, Disk, DiskBytes);
      Disk = (CONST UINT8 *)(UINTN)Copy;
    }
    mRamBase = Disk;
    mMedia.MediaId = 1;
    mMedia.MediaPresent = TRUE;
    mMedia.ReadOnly = TRUE;
    mMedia.BlockSize = 512;
    mMedia.IoAlign = 1;
    mMedia.LastBlock = DiskBytes / 512 - 1;
    Handle = NULL;
    CopyGuid (&mPath.Vendor.Guid, &gSiliciumMondrianBootDiskGuid);
    Status = gBS->InstallMultipleProtocolInterfaces (&Handle, &gEfiDevicePathProtocolGuid, &mPath,
                                                     &gEfiBlockIoProtocolGuid, &mBlock, NULL);
    if (EFI_ERROR (Status)) {
      if (Copy != 0) { gBS->FreePages (Copy, EFI_SIZE_TO_PAGES (DiskBytes)); }
      mRamBase = NULL;
    }
    DEBUG ((DEBUG_ERROR, "MONDRIANMEM: disk at initrd+0x%lx, %lu bytes, format %u, %r\n", (UINT64)Index, Size, Format, Status));
    return Status;
  }
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
CheckReadableRange (
  IN UINT64                              Address,
  IN UINTN                               Size,
  IN CONST EFI_MEMORY_REGION_DESCRIPTOR  *Staging OPTIONAL
  )
{
  if (Staging == NULL) {
    return MakeReadable (Address, Size);
  }

  if ((Address < Staging->Address) || (Size > Staging->Length) ||
      (Address - Staging->Address > Staging->Length - Size)) {
    return EFI_COMPROMISED_DATA;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
ProcessFdt (
  IN VOID                                *Fdt,
  IN CONST EFI_MEMORY_REGION_DESCRIPTOR  *Staging OPTIONAL
  )
{
  UINT64      Address;
  UINT64      Start;
  UINT64      End;
  EFI_STATUS  Status;

  Address = (UINT64)(UINTN)Fdt;
  Status = CheckReadableRange (Address, sizeof (FDT_HEADER), Staging);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((FdtCheckHeader (Fdt) != 0) || (FdtTotalSize (Fdt) > SIZE_2MB)) {
    return EFI_COMPROMISED_DATA;
  }

  Status = CheckReadableRange (Address, FdtTotalSize (Fdt), Staging);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!InitrdRange (Fdt, &Start, &End)) {
    return EFI_NOT_FOUND;
  }

  Status = CheckReadableRange (Start, (UINTN)(End - Start), Staging);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Publish (Start, End, Staging != NULL);
}

EFI_STATUS EFIAPI MondrianBootMemoryEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_HOB_GUID_TYPE *Hob;
  EFI_MEMORY_REGION_DESCRIPTOR Staging;
  VOID *Fdt = NULL;
  UINT64 Address;
  EFI_STATUS Status;
  Hob = GetFirstGuidHob (&gSiliciumEntryArgHobGuid);
  if (Hob != NULL && GET_GUID_HOB_DATA_SIZE (Hob) >= sizeof (Address)) {
    CopyMem (&Address, GET_GUID_HOB_DATA (Hob), sizeof (Address));
    Status = LocateMemoryRegionByName ("ABL Staging", &Staging);
    if (!EFI_ERROR (Status)) {
      Status = ProcessFdt ((VOID *)(UINTN)Address, &Staging);
    }
  } else {
    // Allows the existing UEFI diagnostic to provide its own FDT.
    Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &Fdt);
    if (!EFI_ERROR (Status)) {
      Status = ProcessFdt (Fdt, NULL);
    }
  }
  DEBUG ((DEBUG_ERROR, "MONDRIANMEM: initrd: %r\n", Status));
  // A missing diagnostic payload must not break normal firmware boot.
  return EFI_SUCCESS;
}
