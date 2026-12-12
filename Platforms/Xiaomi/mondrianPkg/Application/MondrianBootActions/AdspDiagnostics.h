/** @file
  K60 ADSP diagnostics shared with the Boot Manager action.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MONDRIAN_ADSP_DIAGNOSTICS_H_
#define MONDRIAN_ADSP_DIAGNOSTICS_H_

#include <Uefi.h>

typedef struct {
  EFI_STATUS  Smem;
  EFI_STATUS  Smp2p;
  UINT32      Smp2pRx;
  UINT32      Smp2pTx;
  UINT32      SlaveKernel;
  UINT32      GlinkDescriptor;
  UINT32      GlinkTx;
  UINT32      GlinkRx;
  UINT32      GlinkRxHead;
  UINT32      GlinkRxTail;
  EFI_STATUS  ModemA;
  EFI_STATUS  ModemB;
} ADSP_USB_REPORT;

VOID
CollectAdspUsbState (
  OUT ADSP_USB_REPORT  *Report
  );

VOID
PrintAdspUsbState (
  IN CONST ADSP_USB_REPORT  *Report
  );

#endif
