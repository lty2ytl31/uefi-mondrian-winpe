/** @file
  On-demand USB host initialization for the K60 boot menu.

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

struct _MONDRIAN_USB_HOST_PROTOCOL {
  MONDRIAN_USB_HOST_GET_CONTROLLER  GetController;
};

extern EFI_GUID  gMondrianUsbHostProtocolGuid;

#endif
