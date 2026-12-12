/** @file
  USB host initialization and removable media monitoring for the K60 boot menu.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MONDRIAN_USB_HOST_PROTOCOL_H_
#define MONDRIAN_USB_HOST_PROTOCOL_H_

typedef struct _MONDRIAN_USB_HOST_PROTOCOL MONDRIAN_USB_HOST_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *MONDRIAN_USB_HOST_GET_CONTROLLER)(
  IN  MONDRIAN_USB_HOST_PROTOCOL  *This,
  OUT EFI_HANDLE                  *Controller
  );

// Call from the menu's TPL_APPLICATION loop. The first call connects the
// controller. TRUE means the list of bootable volumes should be refreshed.
typedef
BOOLEAN
(EFIAPI *MONDRIAN_USB_HOST_POLL)(
  IN MONDRIAN_USB_HOST_PROTOCOL  *This
  );

// Pair calls around the internal WinPE loader at TPL_APPLICATION. An OS
// booted from USB may still depend on the firmware's active USB stack.
typedef
EFI_STATUS
(EFIAPI *MONDRIAN_USB_MENU_NOTIFICATIONS)(
  IN MONDRIAN_USB_HOST_PROTOCOL  *This,
  IN BOOLEAN                     Enable
  );

struct _MONDRIAN_USB_HOST_PROTOCOL {
  MONDRIAN_USB_HOST_GET_CONTROLLER  GetController;
  MONDRIAN_USB_HOST_POLL            Poll;
  MONDRIAN_USB_MENU_NOTIFICATIONS   SetMenuNotifications;
};

extern EFI_GUID  gMondrianUsbHostProtocolGuid;

#endif
