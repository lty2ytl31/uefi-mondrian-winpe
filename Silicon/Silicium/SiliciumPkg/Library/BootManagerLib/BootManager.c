/**
  Copyright (C) DuoWoA authors. All rights reserved.
  Copyright (C) Microsoft Corporation. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi.h>
#include <Uefi/UefiInternalFormRepresentation.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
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
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/UfsHostController.h>

// UniXNU application FFS GUID (UniXNUPkg/Application/UniXNU/UniXNU.inf)
STATIC CONST EFI_GUID gUniXNUAppFileGuid = { 0x9B665204, 0xA133, 0x47A2, { 0x93, 0x96, 0x9E, 0x2B, 0x37, 0x0A, 0x4E, 0x25 } };

#define MONDRIAN_UFS_GCC  0x00187000
#define MONDRIAN_UFS_HCI  0x01D84000
#define MONDRIAN_SMMU     0x15000000
#define MONDRIAN_UFS_SID  0xE0
#define WINPE_BOOT_DELAY  5
#define WINPE_MENU_ROWS   8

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
EFI_STATUS
GetWinPeUfsPath (
  OUT EFI_DEVICE_PATH_PROTOCOL  **BootPath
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
        StrnCmp (Info->Info.Gpt.PartitionName, L"userdata", ARRAY_SIZE (L"userdata")) != 0) {
      continue;
    }
    if (Userdata != NULL ||
        EFI_ERROR (gBS->HandleProtocol (Partitions[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) ||
        !BlockIo->Media->LogicalPartition || !BlockIo->Media->ReadOnly) {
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
  *BootPath = FileDevicePath (Userdata, L"\\EFI\\BOOT\\BOOTAA64.EFI");
  return *BootPath != NULL ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
BootWinPe (
  VOID
  )
{
  EFI_STATUS                      Status;
  EFI_HANDLE                      Disk;
  EFI_DEVICE_PATH_PROTOCOL        *Path;
  EFI_BOOT_MANAGER_LOAD_OPTION    Option;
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
    Status = GetWinPeUfsPath (&Path);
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
             &Option, LoadOptionNumberUnassigned, LoadOptionTypeBoot,
             LOAD_OPTION_ACTIVE, L"K60 WinPE", Path, NULL, 0
             );
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    Print (L"K60 WinPE: cannot create boot option (%r).\r\n", Status);
    return Status;
  }

  Print (L"K60 WinPE: loading \\EFI\\BOOT\\BOOTAA64.EFI.\r\n");
  EfiBootManagerBoot (&Option);
  Status = Option.Status;
  Print (L"K60 WinPE: boot option returned (%r).\r\n", Status);
  EfiBootManagerFreeLoadOption (&Option);
  return Status;
}

STATIC
EFI_STATUS
StartK60FirmwareApp (
  IN CONST EFI_GUID  *FileGuid
  )
{
  EFI_STATUS                         Status;
  EFI_LOADED_IMAGE_PROTOCOL          *BootManagerImage;
  EFI_DEVICE_PATH_PROTOCOL           *Path;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_HANDLE                         Image;

  Status = gBS->HandleProtocol (
                  gImageHandle,
                  &gEfiLoadedImageProtocolGuid,
                  (VOID **)&BootManagerImage
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
  Path = AppendDevicePathNode (DevicePathFromHandle (BootManagerImage->DeviceHandle), &FileNode.Header);
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->LoadImage (TRUE, gImageHandle, Path, NULL, 0, &Image);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->StartImage (Image, NULL, NULL);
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

typedef struct {
  CONST CHAR16                  *Title;
  EFI_BOOT_MANAGER_LOAD_OPTION  *Option;
} WINPE_MENU_ENTRY;

STATIC
EFI_STATUS
SelectWinPeEntry (
  IN     EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN     CONST WINPE_MENU_ENTRY        *Entries,
  IN     UINTN                         Count,
  IN     BOOLEAN                       AutoBoot,
  IN OUT UINTN                         *Selected,
  IN     EFI_STATUS                    LastStatus
  )
{
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Console;
  EFI_EVENT                        Events[2];
  EFI_INPUT_KEY                    Key;
  EFI_STATUS                       Status;
  UINTN                            Columns;
  UINTN                            Rows;
  UINTN                            Visible;
  UINTN                            First;
  UINTN                            Signal;
  UINTN                            Seconds;
  INT32                            OriginalAttribute;
  BOOLEAN                          OriginalCursor;

  Console = gST->ConOut;
  if ((Console == NULL) || (Console->Mode == NULL) || (gST->ConIn == NULL) ||
      (gST->ConIn->WaitForKey == NULL) ||
      EFI_ERROR (Console->QueryMode (Console, Console->Mode->Mode, &Columns, &Rows)) ||
      (Columns < 40) || (Rows < 8))
  {
    return EFI_NOT_READY;
  }

  Events[0] = gST->ConIn->WaitForKey;
  Events[1] = NULL;
  Seconds   = AutoBoot ? WINPE_BOOT_DELAY : 0;
  if (AutoBoot) {
    Status = gBS->CreateEvent (EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Events[1]);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Status = gBS->SetTimer (Events[1], TimerPeriodic, EFI_TIMER_PERIOD_SECONDS (1));
    if (EFI_ERROR (Status)) {
      gBS->CloseEvent (Events[1]);
      return Status;
    }
  }

  OriginalAttribute = Console->Mode->Attribute;
  OriginalCursor    = Console->Mode->CursorVisible;
  Visible           = MIN (Rows - 7, WINPE_MENU_ROWS);
  Columns           = MIN (Columns, 80);
  Console->EnableCursor (Console, FALSE);

  // The K60 keypad reports volume as Up/Down and Power as Enter. Use the
  // console and the boot-services timer as in UniXNUPkg/Library/UniXNULib/Menu.c.
  for (;;) {
    Console->SetAttribute (Console, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
    Console->ClearScreen (Console);
    Print (L"K60 UEFI Boot Menu\r\n\r\n");

    First = (*Selected / Visible) * Visible;
    for (UINTN Index = First; Index < MIN (First + Visible, Count); Index++) {
      BOOLEAN  Current;
      CHAR16   Label[80];
      UINTN    Offset;

      Current = (Index == *Selected);
      for (Offset = 0; Offset < Columns - 3 && Entries[Index].Title[Offset] != CHAR_NULL; Offset++) {
        CHAR16 Character = Entries[Index].Title[Offset];

        Label[Offset] = (Character < L' ') ? L' ' : Character;
      }
      Label[Offset] = CHAR_NULL;

      Console->SetAttribute (
                 Console,
                 Current ? EFI_TEXT_ATTR (EFI_BLACK, EFI_LIGHTGRAY)
                         : EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK)
                 );
      Print (L"%c %s\r\n", Current ? (UINTN)L'>' : (UINTN)L' ', Label);
    }

    Console->SetAttribute (Console, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
    Print (L"\r\nVolume: Select    Power: Boot\r\n");
    if (Seconds != 0) {
      Print (L"Starting BYDJ PE in %u s\r\n", Seconds);
    } else if (EFI_ERROR (LastStatus)) {
      Print (L"Last boot: %.*r\r\n", Columns - 12, LastStatus);
    }

    MagnifyConsole (Gop);

    Status = gBS->WaitForEvent ((Seconds != 0) ? 2 : 1, Events, &Signal);
    if (EFI_ERROR (Status)) {
      break;
    }

    if (Signal == 1) {
      if (--Seconds == 0) {
        break;
      }

      continue;
    }

    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
    if (Status == EFI_NOT_READY) {
      continue;
    }
    if (EFI_ERROR (Status)) {
      break;
    }

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      break;
    }

    if (Key.ScanCode == SCAN_UP) {
      *Selected = (*Selected == 0) ? Count - 1 : *Selected - 1;
    } else if (Key.ScanCode == SCAN_DOWN) {
      *Selected = (*Selected + 1) % Count;
    } else {
      continue;
    }

    // Leave the menu on screen after a manual selection until Power is pressed.
    Seconds = 0;
  }

  if (Events[1] != NULL) {
    gBS->CloseEvent (Events[1]);
  }

  Console->SetAttribute (Console, OriginalAttribute);
  Console->ClearScreen (Console);
  Console->EnableCursor (Console, OriginalCursor);
  return Status;
}

STATIC
EFI_STATUS
ShowWinPeUfsDiagnostics (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop
  )
{
  EFI_INPUT_KEY  Key;
  EFI_STATUS     Status;
  UINTN          Signal;

  Status = ReportMondrianUfs () ? StartK60FirmwareApp (&gSiliciumMondrianUfsProbeGuid) : EFI_NOT_READY;
  Print (L"\r\nK60 UFS diagnostics: %r\r\n", Status);
  Print (L"Press Power to return to the boot menu.\r\n");
  MagnifyConsole (Gop);

  Status = gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Signal);
  if (!EFI_ERROR (Status)) {
    // Consume the return key before the boot menu can use it as a selection.
    Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  }

  return Status;
}

STATIC
VOID
BootWinPeMenu (
  VOID
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  WINPE_MENU_ENTRY              *Entries;
  UINTN                         OptionCount;
  UINTN                         Count;
  UINTN                         Selected;
  EFI_STATUS                    LastStatus;
  BOOLEAN                       AutoBoot;

  Options = EfiBootManagerGetLoadOptions (&OptionCount, LoadOptionTypeBoot);
  if (Options == NULL) {
    OptionCount = 0;
  }
  Entries = AllocateZeroPool ((OptionCount + 2) * sizeof (*Entries));
  if (Entries == NULL) {
    EfiBootManagerFreeLoadOptions (Options, OptionCount);
    BootWinPe ();
    return;
  }

  Entries[0].Title = L"BYDJ PE";
  Count = 1;

  for (UINTN Index = 0; Index < OptionCount; Index++) {
    if ((Options[Index].Attributes & (LOAD_OPTION_ACTIVE | LOAD_OPTION_HIDDEN | LOAD_OPTION_CATEGORY))
        == LOAD_OPTION_ACTIVE)
    {
      Entries[Count].Title  = (Options[Index].Description == NULL ||
                               Options[Index].Description[0] == CHAR_NULL)
                              ? L"Configured boot option"
                              : Options[Index].Description;
      Entries[Count].Option = &Options[Index];
      Count++;
    }
  }

  if (FeaturePcdGet (PcdMondrianUefiUfs)) {
    Entries[Count++].Title = L"UFS diagnostics (read-only)";
  }

  Gop = NULL;
  PostGopSetup (&Gop);
  Selected   = 0;
  LastStatus = EFI_SUCCESS;
  AutoBoot   = TRUE;
  while (!EFI_ERROR (SelectWinPeEntry (Gop, Entries, Count, AutoBoot, &Selected, LastStatus))) {
    AutoBoot = FALSE;
    if (Selected == 0) {
      LastStatus = BootWinPe ();
    } else if (Entries[Selected].Option != NULL) {
      EfiBootManagerBoot (Entries[Selected].Option);
      LastStatus = Entries[Selected].Option->Status;
    } else {
      if (EFI_ERROR (ShowWinPeUfsDiagnostics (Gop))) {
        break;
      }

      LastStatus = EFI_SUCCESS;
    }
  }

  FreePool (Entries);
  EfiBootManagerFreeLoadOptions (Options, OptionCount);
  if (AutoBoot) {
    BootWinPe ();
  }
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
             (GopProtocol != NULL))
  {
    // Set Screen Resolution
    UINT32 ScreenWidth  = GopProtocol->Mode->Info->HorizontalResolution;
    UINT32 ScreenHeight = GopProtocol->Mode->Info->VerticalResolution;

    // Set Combo Message Position
    XPos = (ScreenWidth - AsciiStrLen (ComboMessage) * EFI_GLYPH_WIDTH) / 2;
    YPos = ScreenHeight * 48 / 50;
  }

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
  BOOLEAN                      BootManagerFlag;

  // Unregister Key Callback
  UnregisterKeyCallback ();

  if (FeaturePcdGet (PcdMondrianWinPeBoot)) {
    if ((BootNext == NULL) || (*BootNext == NULL)) {
      BootWinPeMenu ();
    }

    return;
  }

  // Get Boot Manager Flag
  BootManagerFlag = EnterBootManager ();
  if (BootManagerFlag == FALSE) {
    return;
  }

  // Get Boot Manager Load Option
  Status = MsBootOptionsLibGetBootManagerMenu (&LoadOption, NULL);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to get Boot Manager Load Option! Status = %r", __FUNCTION__, Status));
    return;
  }

  // Execute Boot Manager Load Option
  EfiBootManagerBoot           (&LoadOption);
  EfiBootManagerFreeLoadOption (&LoadOption);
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
