/** @file
  Access peripherals on the K60 primary SPMI bus.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef K60_SPMI_LIB_H_
#define K60_SPMI_LIB_H_

/**
  Find a channel on the primary SPMI bus by its 12-bit PPID.

  RequireAppsOwner selects a channel writable by the applications processor.
  WriteEe, when supplied, reports the write owner of the returned channel.
**/
EFI_STATUS
EFIAPI
K60SpmiFindChannel (
  IN  UINT16   Ppid,
  IN  BOOLEAN  RequireAppsOwner,
  OUT UINT16   *Apid,
  OUT UINT8    *WriteEe OPTIONAL
  );

EFI_STATUS
EFIAPI
K60SpmiReadByte (
  IN  UINT16  Apid,
  IN  UINT8   Register,
  OUT UINT8   *Value
  );

EFI_STATUS
EFIAPI
K60SpmiWriteByte (
  IN UINT16  Apid,
  IN UINT8   Register,
  IN UINT8   Value
  );

#endif
