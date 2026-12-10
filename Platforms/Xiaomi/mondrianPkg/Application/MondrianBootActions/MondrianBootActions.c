/** @file
  Platform actions exposed as application entries in the UEFI Boot Manager.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/MondrianBootActions.h>
#include <Library/ConsoleScaleLib.h>
#include <Library/DevicePathLib.h>
#include <Library/K60BootMode.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/MondrianUsbHost.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/Usb2HostController.h>

STATIC
VOID
ReportUsbPorts (
  IN EFI_HANDLE  Controller
  )
{
  EFI_USB2_HC_PROTOCOL  *Usb2Host;
  EFI_USB_PORT_STATUS   PortStatus;
  UINT8                 Speed;
  UINT8                 Ports;
  UINT8                 Dma64;
  EFI_STATUS            Status;

  Status = gBS->HandleProtocol (Controller, &gEfiUsb2HcProtocolGuid, (VOID **)&Usb2Host);
  if (EFI_ERROR (Status) || EFI_ERROR (Usb2Host->GetCapability (Usb2Host, &Speed, &Ports, &Dma64))) {
    return;
  }

  for (UINT8 Port = 0; Port < Ports; Port++) {
    Status = Usb2Host->GetRootHubPortStatus (Usb2Host, Port, &PortStatus);
    if (!EFI_ERROR (Status)) {
      Print (L"USB port %u: %s, status %04x/%04x\r\n", Port + 1,
             ((PortStatus.PortStatus & USB_PORT_STAT_CONNECTION) != 0) ? L"connected" : L"no device",
             PortStatus.PortStatus, PortStatus.PortChangeStatus);
    }
  }
}

STATIC
BOOLEAN
IsUsbStorageHandle (
  IN EFI_DEVICE_PATH_PROTOCOL  *Path,
  IN EFI_HANDLE                Controller
  )
{
  EFI_HANDLE  Host;

  return (Path != NULL) &&
         !EFI_ERROR (gBS->LocateDevicePath (&gEfiUsb2HcProtocolGuid, &Path, &Host)) &&
         (Host == Controller);
}

STATIC
EFI_STATUS
RescanUsbStorage (
  VOID
  )
{
  MONDRIAN_USB_HOST_PROTOCOL    *UsbHost;
  EFI_HANDLE                    Controller;
  EFI_HANDLE                    *Disks;
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  UINTN                         Count;
  UINTN                         DiskCount;
  UINTN                         MediaCount;
  UINTN                         BootCount;
  EFI_STATUS                    Status;

  Status = gBS->LocateProtocol (&gMondrianUsbHostProtocolGuid, NULL, (VOID **)&UsbHost);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = UsbHost->GetController (UsbHost, &Controller);
  Print (L"K60 UEFI USB host: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ReportUsbPorts (Controller);
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Disks);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DiskCount  = 0;
  MediaCount = 0;
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_BLOCK_IO_PROTOCOL  *BlockIo;

    if (!IsUsbStorageHandle (DevicePathFromHandle (Disks[Index]), Controller) ||
        EFI_ERROR (gBS->HandleProtocol (Disks[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) ||
        BlockIo->Media->LogicalPartition) {
      continue;
    }

    DiskCount++;
    if (BlockIo->Media->RemovableMedia) {
      UINT8  Buffer;

      // The USB mass-storage driver checks the slot before handling a zero-length read.
      Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 0, 0, &Buffer);
      if (EFI_ERROR (Status) && (Status != EFI_MEDIA_CHANGED) && (Status != EFI_NO_MEDIA)) {
        Print (L"USB disk %u media check: %r\r\n", DiskCount, Status);
        continue;
      }
    }

    if (BlockIo->Media->MediaPresent) {
      MediaCount++;
      gBS->ConnectController (Disks[Index], NULL, NULL, TRUE);
    }
  }

  FreePool (Disks);
  Print (L"USB disks: %u, media present: %u\r\n", DiskCount, MediaCount);
  if (MediaCount == 0) {
    return EFI_NO_MEDIA;
  }

  EfiBootManagerRefreshAllBootOption ();
  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  BootCount = 0;
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_DEVICE_PATH_PROTOCOL *Remaining = Options[Index].FilePath;
    EFI_HANDLE               Volume;

    if (IsUsbStorageHandle (Remaining, Controller) &&
        !EFI_ERROR (gBS->LocateDevicePath (&gEfiSimpleFileSystemProtocolGuid, &Remaining, &Volume)) &&
        (DevicePathType (Remaining) == MEDIA_DEVICE_PATH) && (DevicePathSubType (Remaining) == MEDIA_FILEPATH_DP)) {
      BootCount++;
    }
  }

  EfiBootManagerFreeLoadOptions (Options, Count);
  Print (L"USB EFI boot entries: %u\r\n", BootCount);
  if (BootCount == 0) {
    Print (L"No USB volume with \\EFI\\BOOT\\BOOTAA64.EFI.\r\n");
    return EFI_NOT_FOUND;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
RunUfsDiagnostics (
  IN EFI_HANDLE  ImageHandle,
  IN EFI_HANDLE  FirmwareVolume
  )
{
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_DEVICE_PATH_PROTOCOL           *Path;
  EFI_HANDLE                         Probe;
  EFI_STATUS                         Status;

  EfiInitializeFwVolDevicepathNode (&FileNode, &gSiliciumMondrianUfsProbeGuid);
  Path = AppendDevicePathNode (DevicePathFromHandle (FirmwareVolume), &FileNode.Header);
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->LoadImage (TRUE, ImageHandle, Path, NULL, 0, &Probe);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->StartImage (Probe, NULL, NULL);
}

EFI_STATUS
EFIAPI
MondrianBootActionsEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_LOADED_IMAGE_PROTOCOL  *Image;
  EFI_STATUS                 Status;
  EFI_INPUT_KEY              Key;
  UINTN                      Signal;
  UINTN                      Columns;
  UINTN                      Rows;
  UINT8                      Action;

  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Image);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Image->LoadOptionsSize != sizeof (Action)) || (Image->LoadOptions == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Action = *(UINT8 *)Image->LoadOptions;
  switch (Action) {
    case MondrianBootActionShutdown:
      gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
      Status = EFI_DEVICE_ERROR;
      Print (L"Power off: %r\r\n", Status);
      break;
    case MondrianBootActionRestart:
      gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
      Status = EFI_DEVICE_ERROR;
      Print (L"Restart: %r\r\n", Status);
      break;
    case MondrianBootActionFastboot:
      Status = K60ResetToFastboot ();
      Print (L"Reboot to Fastboot: %r\r\n", Status);
      break;
    case MondrianBootActionUfsDiagnostics:
      Status = RunUfsDiagnostics (ImageHandle, Image->DeviceHandle);
      Print (L"\r\nK60 UFS diagnostics: %r\r\n", Status);
      break;
    case MondrianBootActionUsbRescan:
      Status = RescanUsbStorage ();
      Print (L"USB storage scan: %r\r\n", Status);
      break;
    default:
      return EFI_INVALID_PARAMETER;
  }

  Print (L"Press Power to return to the Boot Manager.\r\n");
  if (!EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Columns, &Rows))) {
    ScaleConsoleRegion (0, 0, MIN (Columns, 76), MIN (Rows, (UINTN)gST->ConOut->Mode->CursorRow + 1));
  }

  if (!EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Signal))) {
    gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  }

  return Status;
}
