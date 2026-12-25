/** @file
  K60 ADSP startup for the USB-C charger service.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MONDRIAN_ADSP_BOOT_H_
#define MONDRIAN_ADSP_BOOT_H_

#include <Uefi.h>

// Only the explicit diagnostic action owns the console.
extern BOOLEAN  gMondrianUsbDiagnostics;
#define USB_REPORT(...)  do { if (gMondrianUsbDiagnostics) { Print (__VA_ARGS__); } } while (FALSE)

typedef struct {
  EFI_PHYSICAL_ADDRESS  Address;
  UINTN                 Size;
  VOID                  *Metadata;
  UINTN                 MetadataSize;
  VOID                  *Image;
} ADSP_FIRMWARE;

EFI_STATUS
MondrianReadAdspFirmware (
  OUT ADSP_FIRMWARE  *Firmware
  );

VOID
MondrianReleaseAdspFirmware (
  IN OUT ADSP_FIRMWARE  *Firmware
  );

EFI_STATUS
MondrianAdspLoadState (
  IN BOOLEAN  On
  );

EFI_STATUS
MondrianVoteAdspRails (
  VOID
  );

EFI_STATUS
MondrianStartAdsp (
  VOID
  );

EFI_STATUS
MondrianPrepareUsbTypeC (
  IN  BOOLEAN  WaitForAttach,
  OUT BOOLEAN  *HostPartner
  );

// TRUE only when a new downstream partner was detected on connector 1.
BOOLEAN
MondrianPollUsbTypeC (
  IN BOOLEAN  CheckIdle
  );

EFI_STATUS
MondrianSetTypeCNotifications (
  IN BOOLEAN  Enable
  );

#endif
