/**
  Copyright (C) DuoWoA authors. All rights reserved.
  Copyright (C) Microsoft Corporation. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Guid/Acpi.h>
#if MONDRIAN_WIFI
#include <Library/K60Perf.h>
#endif
#include <Guid/MondrianBootActions.h>
#include <IndustryStandard/Acpi.h>
#include <Uefi/UefiInternalFormRepresentation.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/K60UfsLayout.h>
#include <Library/DebugLib.h>
#include <Library/AcpiTableUpdateLib.h>
#include <Library/DeviceBootManagerLib.h>
#include <Library/PlatformBootManagerLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/SecureBootHandlerLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootOptionsLib.h>
#include <Library/BootGraphicsLib.h>
#include <Library/BootGraphics.h>
#include <Library/PrintLib.h>

#include <Configuration/BootDevices.h>

#include "BootManager.h"
#include <Library/UefiBootManagerLib.h>
#include <Library/DevicePathLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiLib.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/BlockIo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/MondrianUsbHost.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/UfsHostController.h>

// UniXNU application FFS GUID (UniXNUPkg/Application/UniXNU/UniXNU.inf)
STATIC CONST EFI_GUID gUniXNUAppFileGuid = { 0x9B665204, 0xA133, 0x47A2, { 0x93, 0x96, 0x9E, 0x2B, 0x37, 0x0A, 0x4E, 0x25 } };

#define MONDRIAN_UFS_GCC  0x00187000
#define MONDRIAN_UFS_HCI  0x01D84000
#define MONDRIAN_SMMU     0x15000000
#define MONDRIAN_UFS_SID  0xE0

STATIC BOOLEAN mWinPeUfsReportInstalled = FALSE;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT32                      Gdsc;
  UINT32                      Axi;
  UINT32                      Ahb;
  UINT32                      UniPro;
  UINT32                      Aux;
  UINT32                      HostReadable;
  UINT32                      HostVersion;
  UINT32                      HostStatus;
  UINT32                      HostEnable;
  UINT32                      HostDoorbell;
  UINT32                      SmmuControl;
  UINT32                      SmmuId0;
  UINT32                      SmmuId1;
  UINT32                      SmmuFault;
  UINT32                      SmmuFaultStream;
  UINT32                      StreamMatches;
  UINT32                      StreamMatch;
  UINT32                      StreamContext;
} MONDRIAN_UFS_HANDOFF;

STATIC
BOOLEAN
ReportMondrianUfs (
  VOID
  )
{
  MONDRIAN_UFS_HANDOFF     Report;
  EFI_ACPI_TABLE_PROTOCOL  *AcpiTable;
  EFI_STATUS               Status;
  UINTN                    TableKey;

  ZeroMem (&Report, sizeof (Report));
  Report.Header.Signature = SIGNATURE_32 ('K', '6', 'U', 'F');
  Report.Header.Length = sizeof (Report);
  Report.Header.Revision = 1;
  CopyMem (Report.Header.OemId, "XIAOMI", sizeof (Report.Header.OemId));
  Report.Header.OemTableId = SIGNATURE_64 ('M', 'D', 'R', 'N', 'U', 'F', 'S', ' ');
  Report.Header.OemRevision = 1;

  // SM8475 uses the UFS clock offsets in Linux gcc-sm8450.c.
  Report.Gdsc = MmioRead32 (MONDRIAN_UFS_GCC + 0x04);
  Report.Axi = MmioRead32 (MONDRIAN_UFS_GCC + 0x18);
  Report.Ahb = MmioRead32 (MONDRIAN_UFS_GCC + 0x20);
  Report.UniPro = MmioRead32 (MONDRIAN_UFS_GCC + 0x64);
  Report.Aux = MmioRead32 (MONDRIAN_UFS_GCC + 0xA4);
  if ((Report.Gdsc & BIT31) != 0 && ((Report.Axi | Report.Ahb) & BIT31) == 0) {
    Report.HostReadable = 1;
    Report.HostVersion = MmioRead32 (MONDRIAN_UFS_HCI + 0x08);
    Report.HostStatus = MmioRead32 (MONDRIAN_UFS_HCI + 0x30);
    Report.HostEnable = MmioRead32 (MONDRIAN_UFS_HCI + 0x34);
    Report.HostDoorbell = MmioRead32 (MONDRIAN_UFS_HCI + 0x58);
  }

  Report.SmmuControl = MmioRead32 (MONDRIAN_SMMU);
  Report.SmmuId0 = MmioRead32 (MONDRIAN_SMMU + 0x20);
  Report.SmmuId1 = MmioRead32 (MONDRIAN_SMMU + 0x24);
  Report.SmmuFault = MmioRead32 (MONDRIAN_SMMU + 0x48);
  Report.SmmuFaultStream = MmioRead32 (MONDRIAN_SMMU + 0x54);
  BOOLEAN ExtendedIds = (Report.SmmuId0 & BIT8) != 0 && (Report.SmmuControl & BIT3) != 0;
  UINT32 IdMask = ExtendedIds ? 0xFFFF : 0x7FFF;
  UINT32 Count = MIN (Report.SmmuId0 & 0xFF, 128);
  for (UINT32 Index = 0; Index < Count; Index++) {
    UINT32 Smr = MmioRead32 (MONDRIAN_SMMU + 0x800 + Index * sizeof (UINT32));
    UINT32 S2cr = MmioRead32 (MONDRIAN_SMMU + 0xC00 + Index * sizeof (UINT32));
    BOOLEAN Valid = ExtendedIds ? (S2cr & BIT10) != 0 : (Smr & BIT31) != 0;
    if (Valid && ((Smr ^ MONDRIAN_UFS_SID) & IdMask & ~(Smr >> 16)) == 0) {
      Report.StreamMatches++;
      Report.StreamMatch = Smr;
      Report.StreamContext = S2cr;
    }
  }

  if (FeaturePcdGet (PcdMondrianWinPeUfs) && !mWinPeUfsReportInstalled) {
    Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&AcpiTable);
    if (!EFI_ERROR (Status)) {
      Status = AcpiTable->InstallAcpiTable (AcpiTable, &Report, sizeof (Report), &TableKey);
    }
    if (EFI_ERROR (Status)) {
      Print (L"K60 UFS: could not publish handoff snapshot (%r).\r\n", Status);
    } else {
      mWinPeUfsReportInstalled = TRUE;
    }
  }

  // Prevent StorUFS from issuing DMA if the handoff could not establish a route.
  if ((Report.SmmuControl & BIT0) == 0 &&
      ((Report.StreamMatches == 0 && (Report.SmmuControl & BIT10) != 0) ||
       Report.StreamMatches > 1 ||
       (Report.StreamMatches == 1 && ((Report.StreamContext >> 16) & 3) > 1))) {
    Print (L"K60 UFS: DMA route unavailable for SID E0.\r\n");
    Print (L"SMMU CR0 %08x, matches %u, S2CR %08x.\r\n",
           Report.SmmuControl, Report.StreamMatches, Report.StreamContext);
    return FALSE;
  }
  return TRUE;
}

STATIC
BOOLEAN
UfsFileExists (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *FileName
  )
{
  EFI_FILE_PROTOCOL  *File;
  EFI_STATUS         Status;

  if (Root == NULL || FileName == NULL) {
    return FALSE;
  }
  Status = Root->Open (Root, &File, (CHAR16 *)FileName, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }
  File->Close (File);
  return TRUE;
}

STATIC
EFI_STATUS
GetWinPeUfsPath (
  OUT EFI_DEVICE_PATH_PROTOCOL  **BootPath,
  OUT CONST CHAR16              **BootLabel
  )
{
  struct {
    VENDOR_DEVICE_PATH        Host;
    UFS_DEVICE_PATH           Lun;
    EFI_DEVICE_PATH_PROTOCOL  End;
  } DiskPath = {
    { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } }, { 0 } },
    { { MESSAGING_DEVICE_PATH, MSG_UFS_DP, { sizeof (UFS_DEVICE_PATH), 0 } }, 0, 0 },
    { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
  };
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE                Controller;
  EFI_HANDLE                Disk;
  EFI_HANDLE                Userdata = NULL;
  EFI_HANDLE                *Partitions;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *FileSystem;
  UINTN                     Count;
  UINTN                     PrefixSize = sizeof (DiskPath.Host) + sizeof (DiskPath.Lun);
  EFI_STATUS                Status;

  *BootPath = NULL;
  *BootLabel = L"BYDJ PE";
  if (!ReportMondrianUfs ()) {
    return EFI_NOT_READY;
  }
  CopyGuid (&DiskPath.Host.Guid, &gSiliciumMondrianUfsControllerGuid);
  Path = &DiskPath.Host.Header;
  Status = gBS->LocateDevicePath (&gEdkiiUfsHostControllerProtocolGuid, &Path, &Controller);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  gBS->ConnectController (Controller, NULL, Path, FALSE);

  Path = &DiskPath.Host.Header;
  Status = gBS->LocateDevicePath (&gEfiBlockIoProtocolGuid, &Path, &Disk);
  if (EFI_ERROR (Status) || !IsDevicePathEnd (Path)) {
    return EFI_NOT_FOUND;
  }
  gBS->ConnectController (Disk, NULL, NULL, FALSE);

  BOOLEAN SystemDisk = FALSE;
  if (FeaturePcdGet (PcdMondrianUfsFlat)) {
    EFI_BLOCK_IO_PROTOCOL *Root;
    if (EFI_ERROR (gBS->HandleProtocol (Disk, &gEfiBlockIoProtocolGuid, (VOID **)&Root)) ||
        !Root || !Root->Media || !Root->Media->ReadOnly || Root->Media->BlockSize != K60_BLOCK)
      return EFI_COMPROMISED_DATA;
    SystemDisk = k60_system_last (Root->Media->LastBlock);
    if (!SystemDisk && Root->Media->LastBlock != K60_BOOT_BLOCKS-1) return EFI_COMPROMISED_DATA;
  }
  if (FeaturePcdGet (PcdMondrianUfsFlat) && !SystemDisk) {
    // Connect the separate NTFS disk before launching bootmgfw. Only the
    // private ESP contains a FAT filesystem and the Windows boot manager.
    CopyGuid (&DiskPath.Host.Guid, &gSiliciumMondrianUfsDataGuid);
    Path = &DiskPath.Host.Header;
    Status = gBS->LocateDevicePath (&gEfiBlockIoProtocolGuid, &Path, &Disk);
    if (EFI_ERROR (Status) || !IsDevicePathEnd (Path)) {
      return EFI_NOT_FOUND;
    }
    EFI_BLOCK_IO_PROTOCOL *View;
    if (EFI_ERROR (gBS->HandleProtocol (Disk, &gEfiBlockIoProtocolGuid, (VOID **)&View)) ||
        !View || !View->Media || !View->Media->ReadOnly || View->Media->BlockSize != K60_BLOCK ||
        View->Media->LastBlock != K60_DISK_BLOCKS - 1) {
      return EFI_COMPROMISED_DATA;
    }
    gBS->ConnectController (Disk, NULL, NULL, TRUE);
    CopyGuid (&DiskPath.Host.Guid, &gSiliciumMondrianUfsControllerGuid);
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Partitions);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_PARTITION_INFO_PROTOCOL *Info;
    EFI_BLOCK_IO_PROTOCOL       *BlockIo;

    Path = DevicePathFromHandle (Partitions[Index]);
    if (Path == NULL || GetDevicePathSize (Path) != PrefixSize + sizeof (HARDDRIVE_DEVICE_PATH) + sizeof (DiskPath.End) ||
        CompareMem (Path, &DiskPath, PrefixSize) != 0 ||
        EFI_ERROR (gBS->HandleProtocol (Partitions[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info)) ||
        Info->Type != PARTITION_TYPE_GPT ||
        (FeaturePcdGet (PcdMondrianUfsFlat) ?
          (!Info->System || Info->Info.Gpt.StartingLBA != 256 ||
           Info->Info.Gpt.EndingLBA != K60_BOOT_BLOCKS - 257 ||
           StrnCmp (Info->Info.Gpt.PartitionName, L"K60BOOT", ARRAY_SIZE (L"K60BOOT")) != 0) :
          StrnCmp (Info->Info.Gpt.PartitionName, L"userdata", ARRAY_SIZE (L"userdata")) != 0)) {
      continue;
    }
    if (Userdata != NULL ||
        EFI_ERROR (gBS->HandleProtocol (Partitions[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) ||
        !BlockIo || !BlockIo->Media || !BlockIo->Media->LogicalPartition || !BlockIo->Media->ReadOnly) {
      FreePool (Partitions);
      return EFI_COMPROMISED_DATA;
    }
    Userdata = Partitions[Index];
  }
  FreePool (Partitions);
  if (Userdata == NULL) {
    return EFI_NOT_FOUND;
  }

  gBS->ConnectController (Userdata, NULL, NULL, FALSE);
  Status = gBS->HandleProtocol (Userdata, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  CONST CHAR16       *LoaderPath = L"\\EFI\\BOOT\\BOOTAA64.EFI";
  CONST CHAR16       *Label = L"BYDJ PE";
  EFI_FILE_PROTOCOL  *RootDir = NULL;
  if (!EFI_ERROR (FileSystem->OpenVolume (FileSystem, &RootDir)) && RootDir != NULL) {
    BOOLEAN HasWinBoot = UfsFileExists (RootDir, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi") &&
                         UfsFileExists (RootDir, L"\\EFI\\Microsoft\\Boot\\BCD");
    BOOLEAN HasPeWim = UfsFileExists (RootDir, L"\\sources\\boot.wim");
    BOOLEAN HasFallback = UfsFileExists (RootDir, L"\\EFI\\BOOT\\BOOTAA64.EFI");
    if (HasWinBoot && (SystemDisk || !HasPeWim)) {
      LoaderPath = L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
      Label = L"Windows Boot Manager";
    } else if (HasFallback) {
      LoaderPath = L"\\EFI\\BOOT\\BOOTAA64.EFI";
      Label = HasPeWim ? L"BYDJ PE" : L"UFS EFI Boot";
    } else if (HasWinBoot) {
      LoaderPath = L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi";
      Label = L"Windows Boot Manager";
    }
    RootDir->Close (RootDir);
  }
  *BootLabel = Label;
  *BootPath = FileDevicePath (Userdata, LoaderPath);
  return *BootPath != NULL ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
GetWinPeBootOption (
  OUT EFI_BOOT_MANAGER_LOAD_OPTION  *Option
  )
{
  EFI_STATUS                      Status;
  EFI_HANDLE                      Disk;
  EFI_DEVICE_PATH_PROTOCOL        *Path;
  CONST CHAR16                    *Label = L"BYDJ PE";
  VOID                            *Rsdp;
  struct {
    VENDOR_DEVICE_PATH        Vendor;
    EFI_DEVICE_PATH_PROTOCOL  End;
  } DiskPath = {
    { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } }, { 0 } },
    { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
  };

  Status = EfiGetSystemConfigurationTable (&gEfiAcpi20TableGuid, &Rsdp);
  if (EFI_ERROR (Status) || (Rsdp == NULL)) {
    Print (L"K60 WinPE: ACPI 2.0 tables are unavailable.\r\n");
    return EFI_NOT_FOUND;
  }

  if (FeaturePcdGet (PcdMondrianWinPeUfs) && !ReportMondrianUfs ()) {
    return EFI_NOT_READY;
  }

  if (FeaturePcdGet (PcdMondrianUefiUfs)) {
    Status = GetWinPeUfsPath (&Path, &Label);
    if (EFI_ERROR (Status)) {
      Print (L"K60 WinPE: UFS userdata boot volume unavailable (%r).\r\n", Status);
      return Status;
    }
    Print (L"K60 WinPE: read-only UFS userdata volume ready.\r\n");
  } else {
    CopyGuid (&DiskPath.Vendor.Guid, &gSiliciumMondrianBootDiskGuid);
    Path = &DiskPath.Vendor.Header;
    Status = gBS->LocateDevicePath (&gEfiBlockIoProtocolGuid, &Path, &Disk);
    if (EFI_ERROR (Status)) {
      Print (L"K60 WinPE: RAM disk unavailable (%r).\r\n", Status);
      return Status;
    }

    // Expand the parent disk to its EFI System Partition and ARM64 boot file.
    Path = EfiBootManagerGetNextLoadOptionDevicePath (&DiskPath.Vendor.Header, NULL);
    if (Path == NULL) {
      Print (L"K60 WinPE: no EFI boot volume on the RAM disk.\r\n");
      return EFI_NOT_FOUND;
    }
  }

  Status = EfiBootManagerInitializeLoadOption (
             Option, LoadOptionNumberUnassigned, LoadOptionTypeBoot,
             LOAD_OPTION_ACTIVE, (CHAR16 *)Label, Path, NULL, 0
             );
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    Print (L"K60 WinPE: cannot create boot option (%r).\r\n", Status);
  }

  return Status;
}

STATIC
VOID
BootWinPe (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  Option;

  if (EFI_ERROR (GetWinPeBootOption (&Option))) {
    return;
  }

  Print (L"K60 WinPE: loading \\EFI\\BOOT\\BOOTAA64.EFI.\r\n");
  EfiBootManagerBoot (&Option);
  Print (L"K60 WinPE: boot option returned (%r).\r\n", Option.Status);
  EfiBootManagerFreeLoadOption (&Option);
}

STATIC
EFI_STATUS
GetK60FirmwareAppPath (
  IN  CONST EFI_GUID            *FileGuid,
  OUT EFI_DEVICE_PATH_PROTOCOL  **Path
  )
{
  EFI_STATUS                         Status;
  EFI_LOADED_IMAGE_PROTOCOL          *BootManagerImage;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;

  *Path = NULL;
  Status = gBS->HandleProtocol (
                  gImageHandle,
                  &gEfiLoadedImageProtocolGuid,
                  (VOID **)&BootManagerImage
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
  *Path = AppendDevicePathNode (DevicePathFromHandle (BootManagerImage->DeviceHandle), &FileNode.Header);
  return (*Path == NULL) ? EFI_OUT_OF_RESOURCES : EFI_SUCCESS;
}

STATIC
EFI_STATUS
StartK60FirmwareApp (
  IN CONST EFI_GUID  *FileGuid
  )
{
  EFI_STATUS                Status;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_HANDLE                Image;

  Status = GetK60FirmwareAppPath (FileGuid, &Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->LoadImage (TRUE, gImageHandle, Path, NULL, 0, &Image);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->StartImage (Image, NULL, NULL);
}

STATIC
UINTN
RegisterWinPeBootOption (
  IN OUT EFI_BOOT_MANAGER_LOAD_OPTION  *Option,
  IN     UINTN                         Position
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  UINTN                         Count;
  UINTN                         Number;
  INTN                          Index;
  EFI_STATUS                    Status;

  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  Index = EfiBootManagerFindLoadOption (Option, Options, Count);
  if (Index >= 0) {
    Number = Options[Index].OptionNumber;
  } else {
    Status = EfiBootManagerAddLoadOptionVariable (Option, Position);
    Number = EFI_ERROR (Status) ? LoadOptionNumberUnassigned : Option->OptionNumber;
    if (EFI_ERROR (Status)) {
      Print (L"K60 Boot Manager: %s (%r)\r\n", Option->Description, Status);
    }
  }

  EfiBootManagerFreeLoadOptions (Options, Count);
  EfiBootManagerFreeLoadOption (Option);
  return Number;
}

STATIC
UINTN
RegisterWinPeMenuOptions (
  VOID
  )
{
  STATIC CONST struct {
    CHAR16  *Title;
    UINT8   Action;
  } Actions[] = {
    { L"Rescan USB storage", MondrianBootActionUsbRescan },
    { L"UFS diagnostics (read-only)", MondrianBootActionUfsDiagnostics },
#if defined (MONDRIAN_A730_PROBE)
    { L"GPU preflight (read-only)", MondrianBootActionGpuPreflight },
#endif
    { L"Power off", MondrianBootActionShutdown },
    { L"Restart", MondrianBootActionRestart },
    { L"Reboot to Fastboot", MondrianBootActionFastboot },
  };
  EFI_BOOT_MANAGER_LOAD_OPTION  Option;
  EFI_DEVICE_PATH_PROTOCOL      *Path;
  MONDRIAN_USB_HOST_PROTOCOL    *UsbHost;
  BOOLEAN                       UsbEnabled;
  UINTN                         DefaultNumber;
  EFI_STATUS                    Status;

  DefaultNumber = LoadOptionNumberUnassigned;
  if (!EFI_ERROR (GetWinPeBootOption (&Option))) {
    DefaultNumber = RegisterWinPeBootOption (&Option, 0);
  }

  Status = GetK60FirmwareAppPath (&gMondrianBootActionsFileGuid, &Path);
  if (EFI_ERROR (Status)) {
    return DefaultNumber;
  }

  UsbEnabled = !EFI_ERROR (gBS->LocateProtocol (&gMondrianUsbHostProtocolGuid, NULL, (VOID **)&UsbHost));
  for (UINTN Index = 0; Index < ARRAY_SIZE (Actions); Index++) {
    UINT8 Action = Actions[Index].Action;

    if ((Action == MondrianBootActionUfsDiagnostics) && !FeaturePcdGet (PcdMondrianUefiUfs)) {
      continue;
    }
    if ((Action == MondrianBootActionUsbRescan) && !UsbEnabled) {
      continue;
    }

    Status = EfiBootManagerInitializeLoadOption (
               &Option, LoadOptionNumberUnassigned, LoadOptionTypeBoot,
               LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP,
               Actions[Index].Title, Path, &Action, sizeof (Action)
               );
    if (!EFI_ERROR (Status)) {
      RegisterWinPeBootOption (&Option, MAX_UINTN);
    }
  }

  FreePool (Path);
  return DefaultNumber;
}

//
// Global Variables
//
STATIC UINTN XPos = 0;
STATIC UINTN YPos = 0;

//
// BDS Combo Message
//
STATIC CONST CHAR8 *ComboMessage = "[Volume Up] Boot Manager";

VOID
EFIAPI
PlatformBootManagerBeforeConsole ()
{
  // Signal End Of DXE
  EfiEventGroupSignal (&gEfiEndOfDxeEventGroupGuid);

  // Dispatch Deferred Images
  EfiBootManagerDispatchDeferredImages ();

  // Register Boot Options
  if (!FeaturePcdGet (PcdMondrianWinPeBoot) && !FeaturePcdGet (PcdMondrianUefiUfs)) {
    MsBootOptionsLibRegisterDefaultBootOptions ();
  }

  // Register Console Variables
  EfiBootManagerUpdateConsoleVariable (ConIn,  (EFI_DEVICE_PATH_PROTOCOL *)&KeypadDevicePath,  NULL);
  EfiBootManagerUpdateConsoleVariable (ConOut, (EFI_DEVICE_PATH_PROTOCOL *)&DisplayDevicePath, NULL);
  EfiBootManagerUpdateConsoleVariable (ErrOut, (EFI_DEVICE_PATH_PROTOCOL *)&DisplayDevicePath, NULL);

  // Execute Secondary Before Console
  DeviceBootManagerBeforeConsole (NULL, NULL);
}

VOID
PostGopSetup (OUT EFI_GRAPHICS_OUTPUT_PROTOCOL **GopProtocol)
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *LocalGopProtocol;

  // Verify Parameters
  if (GopProtocol == NULL) {
    return;
  }

  // Locate GOP Protocol
  Status = gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID *)&LocalGopProtocol);
  if (EFI_ERROR (Status) && Status != EFI_UNSUPPORTED) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to Locate GOP Protocol from Handle! Status = %r\n", __FUNCTION__, Status));
    return;
  }

  // Check Status
  if (Status == EFI_UNSUPPORTED) {
    // Locate GOP Protocol
    Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID *)&LocalGopProtocol);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "%a: Failed to Locate GOP Protocol! Status = %r\n", __FUNCTION__, Status));
      return;
    }

    // Install GOP Protocol
    Status = gBS->InstallProtocolInterface (&gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, EFI_NATIVE_INTERFACE, LocalGopProtocol);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "%a: Failed to Install GOP Protocol onto \"ConsoleOutHandle\"! Status = %r\n", __FUNCTION__, Status));
    }
  }

  // Pass GOP Protocol
  *GopProtocol = LocalGopProtocol;
}

STATIC
VOID
MagnifyConsole (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop
  )
{
  UINTN                        Columns;
  UINTN                        Rows;

  if (Gop == NULL ||
      EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Columns, &Rows)) ||
      Columns == 0 || Rows == 0) {
    return;
  }

  UINTN ScreenWidth = Gop->Mode->Info->HorizontalResolution;
  UINTN ScreenHeight = Gop->Mode->Info->VerticalResolution;
  UINTN ConsoleWidth = Columns * EFI_GLYPH_WIDTH;
  UINTN ConsoleHeight = Rows * EFI_GLYPH_HEIGHT;
  if (ConsoleWidth > ScreenWidth || ConsoleHeight > ScreenHeight) {
    return;
  }
  // GraphicsConsole centers its character grid in the framebuffer.
  UINTN X = (ScreenWidth - ConsoleWidth) / 2;
  UINTN Y = (ScreenHeight - ConsoleHeight) / 2;
  UINTN Width = MIN (Columns, 80) * EFI_GLYPH_WIDTH;
  UINTN Height = MIN (Rows, (UINTN)gST->ConOut->Mode->CursorRow + 1) * EFI_GLYPH_HEIGHT;
  UINTN Scale = MIN (3, MIN (ScreenWidth / Width, ScreenHeight / Height));
  if (Scale < 2) {
    return;
  }
  UINTN ScaledWidth = Width * Scale;
  UINTN ScaledHeight = Height * Scale;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Text = AllocatePool (Width * Height * sizeof (*Text));
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Large = AllocatePool (ScaledWidth * ScaledHeight * sizeof (*Large));
  if (Text != NULL && Large != NULL) {
    gST->ConOut->EnableCursor (gST->ConOut, FALSE);
    EFI_STATUS Status = Gop->Blt (Gop, Text, EfiBltVideoToBltBuffer, X, Y, 0, 0, Width, Height, 0);
    if (!EFI_ERROR (Status)) {
      for (UINTN Row = 0; Row < ScaledHeight; Row++) {
        for (UINTN Column = 0; Column < ScaledWidth; Column++) {
          Large[Row * ScaledWidth + Column] = Text[(Row / Scale) * Width + Column / Scale];
        }
      }
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black = { 0, 0, 0, 0 };
      Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0, 0, 0, ScreenWidth, ScreenHeight, 0);
      Gop->Blt (Gop, Large, EfiBltBufferToVideo, 0, 0,
                 (ScreenWidth - ScaledWidth) / 2, MIN (EFI_GLYPH_HEIGHT, ScreenHeight - ScaledHeight),
                 ScaledWidth, ScaledHeight, 0);
    }
  }
  if (Text != NULL) {
    FreePool (Text);
  }
  if (Large != NULL) {
    FreePool (Large);
  }
}

STATIC
VOID
FinishUfsProbe (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN EFI_STATUS                    Status
  )
{
  Print (L"\r\nK60 UEFI UFS probe: %r\r\n", Status);
  Print (L"Hold Power and Volume Down to return to fastboot.\r\n");
  MagnifyConsole (Gop);
  CpuDeadLoop ();
}

VOID
EFIAPI
PlatformBootManagerAfterConsole ()
{
  EFI_STATUS                    Status      = EFI_SUCCESS;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *GopProtocol = NULL;

  // Post Setup GOP
  PostGopSetup (&GopProtocol);

  // Display Boot Logo
  Status = DisplayBootGraphic (BG_SYSTEM_LOGO);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to Display Boot Logo! Status = %r\n", __FUNCTION__, Status));
  }

  // Run the selected K60 application from the firmware volume.
  // Standard BdsDxe only scans FAT partitions for \EFI\BOOT\BOOTAA64.EFI and
  // never runs FV-internal applications, so launch it here explicitly.
  if (!FeaturePcdGet (PcdMondrianWinPeBoot)) {
    BOOLEAN UfsProbe = FeaturePcdGet (PcdMondrianUefiUfs);

    if (UfsProbe) {
      gBS->SetWatchdogTimer (0, 0, 0, NULL);
      gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
      gST->ConOut->ClearScreen (gST->ConOut);
      if (!ReportMondrianUfs ()) {
        FinishUfsProbe (GopProtocol, EFI_NOT_READY);
        return;
      }
    }

    Status = StartK60FirmwareApp (UfsProbe ? &gSiliciumMondrianUfsProbeGuid : &gUniXNUAppFileGuid);
    if (UfsProbe) {
      FinishUfsProbe (GopProtocol, Status);
      return;
    }
    DEBUG ((EFI_ERROR (Status) ? EFI_D_ERROR : EFI_D_INFO,
            "%a: UniXNU app returned %r\n", __FUNCTION__, Status));
  }

  if (FeaturePcdGet (PcdMondrianWinPeBoot)) {
    SetupKeypad ((EFI_DEVICE_PATH_PROTOCOL *)&KeypadDevicePath);
    EfiBootManagerConnectConsoleVariable (ConIn);
  } else if (!EFI_ERROR (RegisterKeyCallback ((EFI_DEVICE_PATH_PROTOCOL *)&KeypadDevicePath)) &&
             (GopProtocol != NULL)) {
    // Set Screen Resolution
    UINT32 ScreenWidth  = GopProtocol->Mode->Info->HorizontalResolution;
    UINT32 ScreenHeight = GopProtocol->Mode->Info->VerticalResolution;

    // Set Combo Message Position
    XPos = (ScreenWidth - AsciiStrLen (ComboMessage) * EFI_GLYPH_WIDTH) / 2;
    YPos = ScreenHeight * 48 / 50;
  }

#if MONDRIAN_KPRB
  extern VOID ShowPanelProbe (VOID);
  ShowPanelProbe ();
#endif
  // Execute Secondary After Console
  DeviceBootManagerAfterConsole ();
}

VOID
EFIAPI
PlatformBootManagerOnDemandConInConnect ()
{
  // Execute Secondary On Demand
  DeviceBootManagerOnDemandConInConnect ();
}

VOID
EFIAPI
PlatformBootManagerProcessBootCompletion (OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption)
{
  return;
}

VOID
EFIAPI
PlatformBootManagerPriorityBoot (IN OUT UINT16 **BootNext)
{
  EFI_STATUS                   Status;
  EFI_BOOT_MANAGER_LOAD_OPTION LoadOption;
  CHAR8                        WinPeMenuArgs[sizeof ("K60:00000")];
  CHAR8                        *Arguments;

#if MONDRIAN_WIN11_INSTALL
  // Console/GOP connected. Sample once, before handing control to any loader.
  MondrianPerformance ();
#if MONDRIAN_WIFI
  K60_PERF *Perf;
  if (!EFI_ERROR (gBS->LocateProtocol (&mK60PerfGuid, NULL, (VOID **)&Perf)) &&
      Perf && Perf->Dispatch && Perf->Wifi) Perf->Dispatch (Perf->Wifi);
#endif
#endif

  // Unregister Key Callback
  UnregisterKeyCallback ();

  Arguments = NULL;
  if (FeaturePcdGet (PcdMondrianWinPeBoot)) {
    if ((BootNext != NULL) && (*BootNext != NULL)) {
      return;
    }

    UINTN DefaultNumber = RegisterWinPeMenuOptions ();

    AsciiSPrint (WinPeMenuArgs, sizeof (WinPeMenuArgs), "K60:%05u", DefaultNumber);
    Arguments = WinPeMenuArgs;
  } else if (!EnterBootManager ()) {
    return;
  }

  // Get Boot Manager Load Option
  Status = MsBootOptionsLibGetBootManagerMenu (&LoadOption, Arguments);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to get Boot Manager Load Option! Status = %r", __FUNCTION__, Status));
  } else {
    EfiBootManagerBoot (&LoadOption);
    EfiBootManagerFreeLoadOption (&LoadOption);
  }

  if (FeaturePcdGet (PcdMondrianWinPeBoot)) {
    BootWinPe ();
  }
}

VOID
EFIAPI
PlatformBootManagerWaitCallback (IN UINT16 TimeoutRemain)
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Color;

  // Verify Combo Message Position
  if (XPos == 0 && YPos == 0) {
    return;
  }

  // Get Timeout Time
  UINT16 Timeout = PcdGet16 (PcdPlatformBootTimeOut);

  // Check Remaining Timeout
  if (TimeoutRemain == Timeout || TimeoutRemain == 0) {
    // Set Draw Color
    UINT8 DrawColor = (TimeoutRemain == Timeout) ? 0xFF : 0x00;

    // Set GOP Draw Color
    Color.Red = Color.Green = Color.Blue = DrawColor;

    // Print Combo Message
    AsciiPrintXY (XPos, YPos, &Color, NULL, ComboMessage);
  }
}

VOID
EFIAPI
PlatformBootManagerUnableToBoot ()
{
  EFI_STATUS Status;

  // Execute Secondary Unable To Boot
  DeviceBootManagerUnableToBoot ();

  if (FeaturePcdGet (PcdMondrianWinPeBoot)) {
    gBS->SetWatchdogTimer (0, 0, 0, NULL);
    Print (L"\r\nK60 WinPE stopped. Hold Power and Volume Down to return to fastboot.\r\n");
    CpuDeadLoop ();
    return;
  }

  Status = DisplayBootGraphic (BG_NO_BOOT_OS);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to Display No Boot OS Logo! Status = %r\n", __FUNCTION__, Status));
    Print (L"No Operating System Found! Please make sure that an OS is Installed.\n");
  }

  gBS->Stall (10000000);

  // Shutdown
  gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);

  // Do Cpu Dead Loop
  CpuDeadLoop ();
}

VOID
EFIAPI
PlatformBootManagerBdsEntry ()
{
  EFI_STATUS Status;

  // Setup Secure Boot
  Status = SetupSecureBoot ();
  ASSERT_EFI_ERROR (Status);

  // Update ACPI Tables
  UpdateAcpiTables ();

  // Execute Secondary BDS Entry
  DeviceBootManagerBdsEntry ();
}
