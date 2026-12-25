// SPDX-License-Identifier: BSD-2-Clause-Patent

#include <Uefi.h>
#include <Uefi/UefiGpt.h>
#include <Protocol/AdvancedLogger.h>
#include <Library/AdvancedLoggerAccessLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/PcdLib.h>
#include <Library/K60UfsLayout.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/ScsiPassThruExt.h>
#include <Protocol/UfsHostController.h>

typedef struct {
  EFI_PARTITION_TABLE_HEADER  Header;
  UINT32                      PartitionCount;
  EFI_LBA                     UserdataStart;
  EFI_LBA                     UserdataEnd;
} GPT_SUMMARY;

STATIC CONST EFI_GUID mUfsPassThruFileGuid =
  { 0xe7f1dff9, 0xdab6, 0x498a, { 0x9a, 0xdf, 0x57, 0xf3, 0x44, 0xed, 0xdf, 0x57 } };

STATIC
BOOLEAN
HasUfsPassThruBinding (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  BOOLEAN     Found = FALSE;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiDriverBindingProtocolGuid, NULL, &Count, &Handles))) {
    return FALSE;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_DRIVER_BINDING_PROTOCOL *Binding;
    EFI_LOADED_IMAGE_PROTOCOL   *Image;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDriverBindingProtocolGuid, (VOID **)&Binding)) ||
        EFI_ERROR (gBS->HandleProtocol (Binding->ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Image))) {
      continue;
    }
    EFI_DEVICE_PATH_PROTOCOL *Node = Image->FilePath;
    if (Node != NULL) {
      for (; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
        if (DevicePathType (Node) == MEDIA_DEVICE_PATH && DevicePathSubType (Node) == MEDIA_PIWG_FW_FILE_DP &&
            DevicePathNodeLength (Node) == sizeof (MEDIA_FW_VOL_FILEPATH_DEVICE_PATH) &&
            CompareGuid (&((MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Node)->FvFileName, &mUfsPassThruFileGuid)) {
          Found = TRUE;
          break;
        }
      }
    }
    if (Found) {
      break;
    }
  }
  FreePool (Handles);
  return Found;
}

STATIC
VOID
PrintUfsErrors (
  VOID
  )
{
  ADVANCED_LOGGER_ACCESS_MESSAGE_BLOCK_ENTRY Entry = { 0 };
  CHAR8   Message[ADVANCED_LOGGER_MAX_MESSAGE_SIZE];
  CHAR8   Previous[ADVANCED_LOGGER_MAX_MESSAGE_SIZE] = { 0 };
  UINTN   Printed = 0;

  while (!EFI_ERROR (AdvancedLoggerAccessLibGetNextMessageBlock (&Entry))) {
    if ((Entry.DebugLevel & DEBUG_ERROR) == 0) {
      continue;
    }
    UINTN Length = MIN (Entry.MessageLen, sizeof (Message) - 1);
    CopyMem (Message, Entry.Message, Length);
    while (Length != 0 && (Message[Length - 1] == '\n' || Message[Length - 1] == '\r')) {
      Length--;
    }
    Message[Length] = '\0';
    if ((AsciiStrStr (Message, "UFS") == NULL && AsciiStrStr (Message, "Ufs") == NULL &&
         AsciiStrStr (Message, "Device failed to finish initialization") == NULL &&
         AsciiStrStr (Message, "Failed to read unit descriptor") == NULL &&
         AsciiStrStr (Message, "Failed to create DM command descriptor") == NULL &&
         AsciiStrStr (Message, "Failed to send query request") == NULL &&
         AsciiStrStr (Message, "Failed to get return data from query response") == NULL) ||
        AsciiStrCmp (Message, Previous) == 0) {
      continue;
    }
    Print (L"%a\r\n", Message);
    CopyMem (Previous, Message, Length + 1);
    if (++Printed == 6) {
      break;
    }
  }
}

STATIC
EFI_STATUS
ReadGpt (
  IN  EFI_BLOCK_IO_PROTOCOL  *Disk,
  IN  EFI_LBA               HeaderLba,
  OUT GPT_SUMMARY           *Summary
  )
{
  UINT32             SectorSize = Disk->Media->BlockSize;
  UINTN              Alignment = MAX (EFI_PAGE_SIZE, Disk->Media->IoAlign);
  UINTN              HeaderPages = EFI_SIZE_TO_PAGES (SectorSize);
  EFI_PARTITION_TABLE_HEADER *Header = AllocateAlignedPages (HeaderPages, Alignment);
  UINT8              *Entries = NULL;
  UINTN              EntryPages = 0;
  EFI_STATUS         Status;

  if (Header == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  ZeroMem (Summary, sizeof (*Summary));
  Status = Disk->ReadBlocks (Disk, Disk->Media->MediaId, HeaderLba, SectorSize, Header);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  UINT64 EntryBytes = MultU64x32 (Header->NumberOfPartitionEntries, Header->SizeOfPartitionEntry);
  UINTN EntryBlocks = (UINTN)DivU64x32 (EntryBytes + SectorSize - 1, SectorSize);
  if (Header->Header.Signature != EFI_PTAB_HEADER_ID ||
      Header->Header.HeaderSize < sizeof (*Header) || Header->Header.HeaderSize > SectorSize ||
      Header->MyLBA != HeaderLba ||
      Header->AlternateLBA != ((HeaderLba == PRIMARY_PART_HEADER_LBA) ? Disk->Media->LastBlock : PRIMARY_PART_HEADER_LBA) ||
      Header->FirstUsableLBA <= PRIMARY_PART_HEADER_LBA ||
      Header->FirstUsableLBA > Header->LastUsableLBA || Header->LastUsableLBA >= Disk->Media->LastBlock ||
      Header->SizeOfPartitionEntry < sizeof (EFI_PARTITION_ENTRY) ||
      GetPowerOfTwo32 (Header->SizeOfPartitionEntry) != Header->SizeOfPartitionEntry ||
      EntryBytes == 0 || EntryBytes > SIZE_1MB ||
      Header->PartitionEntryLBA <= PRIMARY_PART_HEADER_LBA || Header->PartitionEntryLBA >= Disk->Media->LastBlock ||
      EntryBlocks > Disk->Media->LastBlock - Header->PartitionEntryLBA ||
      (HeaderLba == PRIMARY_PART_HEADER_LBA &&
       Header->PartitionEntryLBA + EntryBlocks > Header->FirstUsableLBA) ||
      (HeaderLba != PRIMARY_PART_HEADER_LBA && Header->PartitionEntryLBA <= Header->LastUsableLBA)) {
    Status = EFI_COMPROMISED_DATA;
    goto Exit;
  }

  UINT32 ExpectedCrc = Header->Header.CRC32;
  UINT32 Crc;
  Header->Header.CRC32 = 0;
  Status = gBS->CalculateCrc32 (Header, Header->Header.HeaderSize, &Crc);
  Header->Header.CRC32 = ExpectedCrc;
  if (EFI_ERROR (Status) || Crc != ExpectedCrc) {
    Status = EFI_CRC_ERROR;
    goto Exit;
  }
  CopyMem (&Summary->Header, Header, sizeof (*Header));

  EntryPages = EFI_SIZE_TO_PAGES (EntryBlocks * SectorSize);
  Entries = AllocateAlignedPages (EntryPages, Alignment);
  if (Entries == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Exit;
  }
  Status = Disk->ReadBlocks (Disk, Disk->Media->MediaId, Header->PartitionEntryLBA,
                             EntryBlocks * SectorSize, Entries);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }
  Status = gBS->CalculateCrc32 (Entries, (UINTN)EntryBytes, &Crc);
  if (EFI_ERROR (Status) || Crc != Header->PartitionEntryArrayCRC32) {
    Status = EFI_CRC_ERROR;
    goto Exit;
  }

  for (UINT32 Index = 0; Index < Header->NumberOfPartitionEntries; Index++) {
    CONST EFI_PARTITION_ENTRY *Entry = (CONST EFI_PARTITION_ENTRY *)(Entries + Index * Header->SizeOfPartitionEntry);
    if (IsZeroGuid (&Entry->PartitionTypeGUID)) {
      continue;
    }
    if (Entry->StartingLBA < Header->FirstUsableLBA || Entry->EndingLBA > Header->LastUsableLBA ||
        Entry->StartingLBA > Entry->EndingLBA) {
      Status = EFI_COMPROMISED_DATA;
      goto Exit;
    }
    Summary->PartitionCount++;
    if (StrnCmp (Entry->PartitionName, L"userdata", ARRAY_SIZE (L"userdata")) == 0) {
      Summary->UserdataStart = Entry->StartingLBA;
      Summary->UserdataEnd = Entry->EndingLBA;
    }
  }
  Status = EFI_SUCCESS;

Exit:
  if (Entries != NULL) {
    FreeAlignedPages (Entries, EntryPages);
  }
  FreeAlignedPages (Header, HeaderPages);
  return Status;
}

STATIC
BOOLEAN
IsMondrianUfsPath (
  IN CONST EFI_DEVICE_PATH_PROTOCOL  *Path
  )
{
  return Path != NULL && DevicePathType (Path) == HARDWARE_DEVICE_PATH &&
         DevicePathSubType (Path) == HW_VENDOR_DP && DevicePathNodeLength (Path) == sizeof (VENDOR_DEVICE_PATH) &&
         (CompareGuid (&((CONST VENDOR_DEVICE_PATH *)Path)->Guid, &gSiliciumMondrianUfsControllerGuid) ||
          (FeaturePcdGet (PcdMondrianUfsFlat) &&
           CompareGuid (&((CONST VENDOR_DEVICE_PATH *)Path)->Guid, &gSiliciumMondrianUfsDataGuid)));
}

STATIC
BOOLEAN
HasUserdataPartition (
  IN CONST GPT_SUMMARY  *Summary
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  BOOLEAN     Found = FALSE;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles))) {
    return FALSE;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_PARTITION_INFO_PROTOCOL *Part;
    EFI_BLOCK_IO_PROTOCOL       *Disk;
    if (IsMondrianUfsPath (DevicePathFromHandle (Handles[Index])) &&
        !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Part)) &&
        Part->Type == PARTITION_TYPE_GPT &&
        Part->Info.Gpt.StartingLBA == Summary->UserdataStart &&
        Part->Info.Gpt.EndingLBA == Summary->UserdataEnd &&
        StrnCmp (Part->Info.Gpt.PartitionName, L"userdata", ARRAY_SIZE (L"userdata")) == 0 &&
        !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Disk)) &&
        Disk->Media->LogicalPartition && Disk->Media->ReadOnly) {
      Found = TRUE;
      break;
    }
  }
  FreePool (Handles);
  return Found;
}

EFI_STATUS
EFIAPI
MondrianUfsProbe (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  EFI_STATUS  Status;
  EFI_HANDLE  Controller = NULL;
  UINTN       Detected = 0;
  UINTN       Verified = 0;
  BOOLEAN     PartitionFound = FALSE;
  UINTN       Views = 0;

  gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"K60 UEFI UFS - Read-only GPT probe\r\n\r\n");
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEdkiiUfsHostControllerProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    Print (L"UFS host controller unavailable (%r).\r\n", Status);
    return Status;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    if (IsMondrianUfsPath (DevicePathFromHandle (Handles[Index]))) {
      Controller = Handles[Index];
      break;
    }
  }
  FreePool (Handles);
  if (Controller == NULL) {
    Print (L"K60 UFS host device path unavailable.\r\n");
    return EFI_NOT_FOUND;
  }
  Print (L"UFS PassThru binding: %s\r\n", HasUfsPassThruBinding () ? L"registered" : L"missing");
  EFI_STATUS ConnectStatus = gBS->ConnectController (Controller, NULL, NULL, FALSE);
  EFI_EXT_SCSI_PASS_THRU_PROTOCOL *Scsi;
  Status = gBS->HandleProtocol (Controller, &gEfiExtScsiPassThruProtocolGuid, (VOID **)&Scsi);
  Print (L"UFS SCSI transport: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    Print (L"UFS controller connection: %r\r\n", ConnectStatus);
    PrintUfsErrors ();
    return Status;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    Print (L"No UFS Block I/O handles (%r).\r\n", Status);
    PrintUfsErrors ();
    return Status;
  }

  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_DEVICE_PATH_PROTOCOL *Path = DevicePathFromHandle (Handles[Index]);
    EFI_BLOCK_IO_PROTOCOL    *Disk;
    if (!IsMondrianUfsPath (Path) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Disk)) ||
        Disk->Media->LogicalPartition) {
      continue;
    }
    UFS_DEVICE_PATH *LunPath = (UFS_DEVICE_PATH *)NextDevicePathNode (Path);
    if (DevicePathType (&LunPath->Header) != MESSAGING_DEVICE_PATH ||
        DevicePathSubType (&LunPath->Header) != MSG_UFS_DP ||
        DevicePathNodeLength (&LunPath->Header) != sizeof (*LunPath)) {
      continue;
    }
    Detected++;
    if (!Disk->Media->ReadOnly) {
      Print (L"LUN %u has no read-only protection. Skipped.\r\n", LunPath->Lun);
      continue;
    }

    GPT_SUMMARY Primary;
    GPT_SUMMARY Backup;
    EFI_STATUS  PrimaryStatus = ReadGpt (Disk, PRIMARY_PART_HEADER_LBA, &Primary);
    EFI_STATUS  BackupStatus = ReadGpt (Disk, Disk->Media->LastBlock, &Backup);
    if (EFI_ERROR (PrimaryStatus) || EFI_ERROR (BackupStatus)) {
      Print (L"LUN %u GPT failed: primary %r, backup %r\r\n", LunPath->Lun, PrimaryStatus, BackupStatus);
      continue;
    }
    if (!CompareGuid (&Primary.Header.DiskGUID, &Backup.Header.DiskGUID) ||
        Primary.Header.PartitionEntryArrayCRC32 != Backup.Header.PartitionEntryArrayCRC32 ||
        Primary.Header.FirstUsableLBA != Backup.Header.FirstUsableLBA ||
        Primary.Header.LastUsableLBA != Backup.Header.LastUsableLBA) {
      Print (L"LUN %u primary and backup GPT differ.\r\n", LunPath->Lun);
      continue;
    }
    if (FeaturePcdGet (PcdMondrianUfsFlat)) {
      BOOLEAN IsData = CompareGuid (&((VENDOR_DEVICE_PATH *)Path)->Guid, &gSiliciumMondrianUfsDataGuid);
      if (LunPath->Lun != 0 || Primary.PartitionCount != 1 || Disk->Media->BlockSize != K60_BLOCK ||
          Disk->Media->LastBlock + 1 != (IsData ? K60_DISK_BLOCKS : K60_BOOT_BLOCKS) ||
          (IsData && (Primary.UserdataStart != K60_NTFS ||
                      Primary.UserdataEnd != K60_NTFS + K60_NTFS_BLOCKS - 1))) {
        continue;
      }
      Views |= IsData ? BIT1 : BIT0;
      Print (L"LUN 0: %s, 4Kn, read-only\r\n", IsData ? L"userdata" : L"private boot");
    } else {
      Print (L"LUN %u: %Lu bytes, block %u, read-only\r\n",
             LunPath->Lun, MultU64x32 (Disk->Media->LastBlock + 1, Disk->Media->BlockSize), Disk->Media->BlockSize);
    }
    Verified++;
    Print (L"  GPT primary + backup CRC OK (%u partitions)\r\n", Primary.PartitionCount);
    if (LunPath->Lun == 0 && Primary.UserdataStart != 0) {
      Print (L"  userdata LBA %Lu-%Lu\r\n", Primary.UserdataStart, Primary.UserdataEnd);
      // Bind Disk I/O and PartitionDxe to the raw disk without mounting children.
      EFI_STATUS PartitionConnect = gBS->ConnectController (Handles[Index], NULL, NULL, FALSE);
      PartitionFound = HasUserdataPartition (&Primary);
      Print (L"  UEFI userdata partition handle: %s\r\n", PartitionFound ? L"read-only" : L"unavailable");
      if (!PartitionFound) {
        Print (L"  Partition driver connection: %r\r\n", PartitionConnect);
      }
    }
  }
  FreePool (Handles);
  if (FeaturePcdGet (PcdMondrianUfsFlat)) {
    Print (L"\r\nUEFI views: %u. GPT verified: %u. Windows: userdata only.\r\n", Detected, Verified);
  } else {
    Print (L"\r\nUFS LUNs: %u. GPT verified: %u.\r\n", Detected, Verified);
  }
  if ((FeaturePcdGet (PcdMondrianUfsFlat) ? (Detected != 2 || Views != 3) : Detected != 6) ||
      Detected != Verified || !PartitionFound) {
    PrintUfsErrors ();
    return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}
