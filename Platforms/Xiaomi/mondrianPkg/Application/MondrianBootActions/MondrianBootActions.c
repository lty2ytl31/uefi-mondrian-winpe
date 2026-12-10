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
EFI_STATUS
RescanUsbStorage (
  VOID
  )
{
  MONDRIAN_USB_HOST_PROTOCOL  *UsbHost;
  EFI_HANDLE                  Controller;
  EFI_HANDLE                  *Disks;
  UINTN                       Count;
  EFI_STATUS                  Status;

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

  Status = EFI_NOT_FOUND;
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_HANDLE                Host;
    EFI_DEVICE_PATH_PROTOCOL  *Path;

    Path = DevicePathFromHandle (Disks[Index]);
    if ((Path != NULL) &&
        !EFI_ERROR (gBS->LocateDevicePath (&gEfiUsb2HcProtocolGuid, &Path, &Host)) &&
        (Host == Controller)) {
      Status = EFI_SUCCESS;
      break;
    }
  }

  FreePool (Disks);
  return Status;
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
      if (!EFI_ERROR (Status)) {
        return EFI_SUCCESS;
      }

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
