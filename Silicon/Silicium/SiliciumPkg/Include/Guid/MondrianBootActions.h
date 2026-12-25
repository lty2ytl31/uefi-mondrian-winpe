/** @file
  Load options for the K60 boot manager's firmware application.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MONDRIAN_BOOT_ACTIONS_H_
#define MONDRIAN_BOOT_ACTIONS_H_

typedef enum {
  MondrianBootActionShutdown = 1,
  MondrianBootActionRestart,
  MondrianBootActionFastboot,
  MondrianBootActionUfsDiagnostics,
  MondrianBootActionUsbRescan,
  MondrianBootActionGpuPreflight
} MONDRIAN_BOOT_ACTION;

extern EFI_GUID  gMondrianBootActionsFileGuid;

#endif
