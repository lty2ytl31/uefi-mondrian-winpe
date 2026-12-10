/** @file
  Platform actions exposed as application entries in the UEFI Boot Manager.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/MondrianBootActions.h>
#include <Library/DevicePathLib.h>
#include <Library/K60BootMode.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/LoadedImage.h>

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
    default:
      return EFI_INVALID_PARAMETER;
  }

  Print (L"Press Power to return to the Boot Manager.\r\n");
  if (!EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Signal))) {
    gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  }

  return Status;
}
