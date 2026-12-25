/** @file
  Platform actions exposed as application entries in the UEFI Boot Manager.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Guid/MondrianBootActions.h>
#include <Protocol/AdvancedLogger.h>
#include <Library/AdvancedLoggerAccessLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/ConsoleScaleLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/HobLib.h>
#include <Library/PcdLib.h>
#include <MondrianBanks.h>
#include <Library/K60BootMode.h>
#include <Library/K60SpmiLib.h>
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
#include <Protocol/UsbIo.h>

#include "AdspDiagnostics.h"

#if defined (MONDRIAN_A730_PROBE)
#include "GpuPreflight.h"
#endif

#define BOOT_REPORT_COLUMNS  76
#define USB_ERROR_LINES      8

// linux-mondrian: pm8350b.dtsi places PM8350B on primary SPMI SID 3.
// Stock PmicDxe SCHG tables: DCDC 0x1100, USBIN 0x1300, Type-C 0x1500.
#define PM8350B_DCDC_PPID   0x311
#define PM8350B_USBIN_PPID  0x313
#define PM8350B_TYPEC_PPID  0x315
#define SCHG_TYPE           0x02
#define PERIPHERAL_TYPE     0x04
#define PERIPHERAL_SUBTYPE  0x05

// Standalone Type-C block, as described in Linux qcom_pmic_typec_port.c.
#define TYPEC_SM_STATUS     0x0A
#define TYPEC_MISC_STATUS   0x0B
#define TYPEC_MODE_CFG      0x44
#define TYPEC_VSAFE5V       BIT5  // SM_STATUS
#define TYPEC_SOURCE        BIT6  // MISC_STATUS
#define TYPEC_VBUS_PRESENT  BIT5
#define TYPEC_VBUS_ERROR    BIT4
#define TYPEC_CC2           BIT1
#define TYPEC_ATTACHED      BIT0

STATIC
EFI_STATUS
ReportUsbPmicRegisters (
  IN  CONST CHAR16  *Name,
  IN  UINT16        Ppid,
  IN  CONST UINT8   *Registers,
  IN  UINTN         Count,
  OUT UINT8         *Values
  )
{
  UINT16      Apid;
  UINT8       WriteEe;
  UINT8       Type;
  UINT8       Subtype;
  EFI_STATUS  Status;

  // A PPID can have several entries. Report the AP channel if one exists.
  Status = K60SpmiFindChannel (Ppid, TRUE, &Apid, &WriteEe);
  if (Status == EFI_NOT_FOUND) {
    Status = K60SpmiFindChannel (Ppid, FALSE, &Apid, &WriteEe);
  }

  if (EFI_ERROR (Status)) {
    Print (L"%s PPID %03x: %r\r\n", Name, Ppid, Status);
    return Status;
  }

  Print (L"%s PPID %03x APID %u write EE %u", Name, Ppid, Apid, WriteEe);
  Status = K60SpmiReadByte (Apid, PERIPHERAL_TYPE, &Type);
  if (!EFI_ERROR (Status)) {
    Status = K60SpmiReadByte (Apid, PERIPHERAL_SUBTYPE, &Subtype);
  }

  if (EFI_ERROR (Status)) {
    Print (L" ID read: %r\r\n", Status);
    return Status;
  }

  Print (L" ID %02x/%02x\r\n", Type, Subtype);
  if (Type != SCHG_TYPE) {
    return EFI_UNSUPPORTED;
  }

  Print (L"  %s registers:", Name);
  for (UINTN Index = 0; Index < Count; Index++) {
    Status = K60SpmiReadByte (Apid, Registers[Index], &Values[Index]);
    if (EFI_ERROR (Status)) {
      Print (L" %02x: %r\r\n", Registers[Index], Status);
      return Status;
    }

    Print (L" %02x=%02x", Registers[Index], Values[Index]);
  }

  Print (L"\r\n");
  return EFI_SUCCESS;
}

STATIC
VOID
ReportUsbPower (
  VOID
  )
{
  STATIC CONST UINT8  TypecRegs[] = { TYPEC_MISC_STATUS, TYPEC_SM_STATUS, TYPEC_MODE_CFG };
  STATIC CONST UINT8  UsbInRegs[] = { 0x10 };                       // INT_RT_STS
  STATIC CONST UINT8  DcdcRegs[]  = { 0x06, 0x10, 0x40 };           // Status, INT_RT_STS, OTG command
  UINT8               Typec[ARRAY_SIZE (TypecRegs)];
  UINT8               UsbIn[ARRAY_SIZE (UsbInRegs)];
  UINT8               Dcdc[ARRAY_SIZE (DcdcRegs)];
  UINT8               Misc;
  CONST CHAR16        *Role;

  if (!EFI_ERROR (ReportUsbPmicRegisters (L"Type-C", PM8350B_TYPEC_PPID, TypecRegs, ARRAY_SIZE (TypecRegs), Typec))) {
    Misc = Typec[0];
    Role = L"detached";
    if ((Misc & TYPEC_ATTACHED) != 0) {
      Role = ((Misc & TYPEC_SOURCE) != 0) ? L"source" : L"sink";
    }

    Print (L"CC: %s, VBUS detect: %u, vSafe5V: %u, fault: %u\r\n",
           Role, (Misc & TYPEC_VBUS_PRESENT) != 0, (Typec[1] & TYPEC_VSAFE5V) != 0,
           (Misc & TYPEC_VBUS_ERROR) != 0);
    if ((Misc & TYPEC_ATTACHED) != 0) {
      Print (L"  Active CC: %u\r\n", ((Misc & TYPEC_CC2) != 0) ? 2 : 1);
    }
  }

  ReportUsbPmicRegisters (L"USBIN", PM8350B_USBIN_PPID, UsbInRegs, ARRAY_SIZE (UsbInRegs), UsbIn);
  ReportUsbPmicRegisters (L"DCDC", PM8350B_DCDC_PPID, DcdcRegs, ARRAY_SIZE (DcdcRegs), Dcdc);
}

STATIC
BOOLEAN
IsUsbControllerChild (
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
VOID
ReportUsbInterfaces (
  IN EFI_HANDLE  Controller
  )
{
  EFI_HANDLE                 *Handles;
  EFI_USB_IO_PROTOCOL        *UsbIo;
  EFI_USB_DEVICE_DESCRIPTOR  Device;
  UINTN                      Count;
  UINTN                      Interfaces;

  Interfaces = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &Count, &Handles))) {
    for (UINTN Index = 0; Index < Count; Index++) {
      if (!IsUsbControllerChild (DevicePathFromHandle (Handles[Index]), Controller)) {
        continue;
      }

      Interfaces++;
      if ((Interfaces == 1) &&
          !EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiUsbIoProtocolGuid, (VOID **)&UsbIo)) &&
          !EFI_ERROR (UsbIo->UsbGetDeviceDescriptor (UsbIo, &Device))) {
        Print (L"USB device: %04x:%04x\r\n", Device.IdVendor, Device.IdProduct);
      }
    }

    FreePool (Handles);
  }

  Print (L"USB interfaces: %u\r\n", Interfaces);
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

  ReportUsbInterfaces (Controller);
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Disks);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DiskCount  = 0;
  MediaCount = 0;
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_BLOCK_IO_PROTOCOL  *BlockIo;

    if (!IsUsbControllerChild (DevicePathFromHandle (Disks[Index]), Controller) ||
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

    if (IsUsbControllerChild (Remaining, Controller) &&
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
EFI_INPUT_KEY
ReadBootReportKey (
  VOID
  )
{
  EFI_INPUT_KEY  Key = { 0 };
  UINTN          Signal;

  if (!EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Signal))) {
    gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  }

  return Key;
}

STATIC
VOID
ScaleBootReportText (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Console
  )
{
  UINTN  Columns;
  UINTN  Rows;

  if (!EFI_ERROR (Console->QueryMode (Console, Console->Mode->Mode, &Columns, &Rows))) {
    ScaleConsoleText (MIN (Columns, BOOT_REPORT_COLUMNS), MIN (Rows, (UINTN)Console->Mode->CursorRow + 1));
  }
}

STATIC
VOID
ShowAdspDetails (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Console
  )
{
  ADSP_USB_REPORT  Report;

  Console->ClearScreen (Console);
  Print (L"ADSP details\r\nReading shared memory...");
  ScaleBootReportText (Console);

  CollectAdspUsbState (&Report);
  Console->ClearScreen (Console);
  Print (L"ADSP details\r\n");
  PrintAdspUsbState (&Report);
  ReportUsbPower ();
  Print (L"Power: return to Boot Manager");
  ScaleBootReportText (Console);
  ReadBootReportKey ();
}

STATIC
VOID
ShowUsbDriverLog (
  IN EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Console
  )
{
  ADVANCED_LOGGER_ACCESS_MESSAGE_BLOCK_ENTRY  Entry = { 0 };
  CHAR8                                       Errors[USB_ERROR_LINES][ADVANCED_LOGGER_MAX_MESSAGE_SIZE];
  CHAR8                                       Message[ADVANCED_LOGGER_MAX_MESSAGE_SIZE];
  CONST CHAR8                                 *Line;
  EFI_STATUS                                  Status;
  UINTN                                       Length;
  UINTN                                       Count;

  Count = 0;
  while ((Status = AdvancedLoggerAccessLibGetNextMessageBlock (&Entry)) == EFI_SUCCESS) {
    if ((Entry.DebugLevel & DEBUG_ERROR) == 0) {
      continue;
    }

    Length = MIN (Entry.MessageLen, sizeof (Message) - 1);
    CopyMem (Message, Entry.Message, Length);
    while ((Length != 0) && ((Message[Length - 1] == '\n') || (Message[Length - 1] == '\r'))) {
      Length--;
    }

    Message[Length] = '\0';
    Line = Message;
    while (*Line == ' ') {
      Line++;
    }

    if ((AsciiStrnCmp (Line, "Usb", 3) != 0) && (AsciiStrnCmp (Line, "USB", 3) != 0) &&
        (AsciiStrnCmp (Line, "Xhc", 3) != 0) &&
        (AsciiStrStr (Line, "address not assigned successfully") == NULL)) {
      continue;
    }

    if ((Count == 0) || (AsciiStrCmp (Line, Errors[(Count - 1) % USB_ERROR_LINES]) != 0)) {
      CopyMem (Errors[Count % USB_ERROR_LINES], Line, AsciiStrSize (Line));
      Count++;
    }
  }

  Console->ClearScreen (Console);
  Print (L"USB driver log\r\n");
  for (UINTN Index = Count - MIN (Count, USB_ERROR_LINES); Index < Count; Index++) {
    Print (L"%a\r\n", Errors[Index % USB_ERROR_LINES]);
  }

  if (Count == 0) {
    if (Status == EFI_END_OF_FILE) {
      Print (L"No USB driver errors logged.\r\n");
    } else {
      Print (L"Advanced Logger: %r\r\n", Status);
    }
  }

  Print (L"Power: return to Boot Manager");
  ScaleBootReportText (Console);
  ReadBootReportKey ();
}

STATIC
EFI_STATUS
ShowUsbScanResults (
  VOID
  )
{
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL  *Console;
  EFI_INPUT_KEY                    Key;
  INT32                            OriginalAttribute;
  BOOLEAN                          OriginalCursor;
  EFI_STATUS                       Status;

  Console           = gST->ConOut;
  OriginalAttribute = Console->Mode->Attribute;
  OriginalCursor    = Console->Mode->CursorVisible;
  Console->SetAttribute (Console, EFI_WHITE | EFI_BACKGROUND_BLACK);
  Console->EnableCursor (Console, FALSE);
  Console->ClearScreen (Console);

  Status = RescanUsbStorage ();
  Print (L"USB storage scan: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    Print (L"Volume Up: USB driver log\r\n");
    Print (L"Volume Down: ADSP details\r\n");
  }

  Print (L"Power: return to Boot Manager");
  ScaleBootReportText (Console);
  Key = ReadBootReportKey ();

  if (EFI_ERROR (Status)) {
    if (Key.ScanCode == SCAN_UP) {
      ShowUsbDriverLog (Console);
    } else if (Key.ScanCode == SCAN_DOWN) {
      ShowAdspDetails (Console);
    }
  }

  Console->SetAttribute (Console, OriginalAttribute);
  Console->EnableCursor (Console, OriginalCursor);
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

STATIC
VOID
ReportDdrMap (VOID)
{
  EFI_HOB_GUID_TYPE *Hob = GetFirstGuidHob (&gMondrianDdrMapHobGuid);
  MONDRIAN_DDR_MAP  *Map;
  UINT64             Memory = 0;

  if (Hob == NULL || GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (*Map)) {
    return;
  }

  Map = GET_GUID_HOB_DATA (Hob);
  if (Map->Usable.Count > MONDRIAN_MAX_RANGES) {
    return;
  }
  for (UINT32 I = 0; I < Map->Usable.Count; ++I) {
    Memory += Map->Usable.Ranges[I].End - Map->Usable.Ranges[I].Base;
  }

  Print (L"DDR %s, %u MiB mapped, ABL %u, code %u\r\n",
         Map->Result == DdrFull ? L"16 GiB" : L"fallback",
         (UINT32)(Memory >> 20), Map->Tuples, Map->Result);
  if (Map->Result == DdrBadReservations || Map->Markers != 0) {
    Print (L"DDR markers: trust-ui %u, ramoops %u\r\n",
           (UINT32)((Map->Markers & DDR_MARKER_TRUST_UI) != 0),
           (UINT32)((Map->Markers & DDR_MARKER_RAMOOPS) != 0));
  }
  if (Map->Result == DdrBadReservations && Map->Rejected[sizeof (Map->Rejected) - 1] == '\0') {
    Print (L"DDR rejected: %a\r\n", Map->Rejected);
  }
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
#if defined (MONDRIAN_A730_PROBE)
    case MondrianBootActionGpuPreflight:
      gST->ConOut->ClearScreen (gST->ConOut);
      Status = ReportGpuPower ();
      Print (L"K60 GPU preflight: %r\r\n", Status);
      ReportDdrMap ();
      break;
#endif
    case MondrianBootActionUfsDiagnostics:
      Status = RunUfsDiagnostics (ImageHandle, Image->DeviceHandle);
      Print (L"\r\nK60 UFS diagnostics: %r\r\n", Status);
      if (FeaturePcdGet (PcdWinPeDdr16)) {
        ReportDdrMap ();
      }
      break;
    case MondrianBootActionUsbRescan:
      return ShowUsbScanResults ();
    default:
      return EFI_INVALID_PARAMETER;
  }

  Print (L"Press Power to return to the Boot Manager.\r\n");
  if (!EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Columns, &Rows))) {
    ScaleConsoleRegion (0, 0, MIN (Columns, BOOT_REPORT_COLUMNS), MIN (Rows, (UINTN)gST->ConOut->Mode->CursorRow + 1));
  }

  ReadBootReportKey ();
  return Status;
}
