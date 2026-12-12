/** @file
  Inspect the K60 ADSP charger transport and discover its firmware volumes.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MondrianAdspSmemLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "AdspDiagnostics.h"

STATIC
VOID
CollectAdspFirmwareVolumes (
  OUT ADSP_USB_REPORT  *Report
  )
{
  EFI_HANDLE                   *Handles;
  EFI_PARTITION_INFO_PROTOCOL  *Info;
  UINTN                        Count;
  CHAR16                       Name[ARRAY_SIZE (Info->Info.Gpt.PartitionName) + 1];
  EFI_STATUS                   Status;

  Report->ModemA = EFI_NOT_FOUND;
  Report->ModemB = EFI_NOT_FOUND;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    Report->ModemA = Status;
    Report->ModemB = Status;
    return;
  }

  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_STATUS  *VolumeStatus;

    Status = gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || (Info->Type != PARTITION_TYPE_GPT)) {
      continue;
    }

    CopyMem (Name, Info->Info.Gpt.PartitionName, sizeof (Info->Info.Gpt.PartitionName));
    Name[ARRAY_SIZE (Name) - 1] = L'\0';
    if (StrCmp (Name, L"modem_a") == 0) {
      VolumeStatus = &Report->ModemA;
    } else if (StrCmp (Name, L"modem_b") == 0) {
      VolumeStatus = &Report->ModemB;
    } else {
      continue;
    }

    // Look up an existing filesystem binding without starting a driver or reading UFS.
    *VolumeStatus = gBS->OpenProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, NULL, NULL, NULL,
                                       EFI_OPEN_PROTOCOL_TEST_PROTOCOL);
  }

  FreePool (Handles);
}

VOID
CollectAdspUsbState (
  OUT ADSP_USB_REPORT  *Report
  )
{
  ADSP_SMEM_PARTITION  Partition;
  ADSP_SMEM_ITEM       Items[AdspSmemItemCount];

  ZeroMem (Report, sizeof (*Report));
  Report->Smem = MondrianLocateAdspSmem (&Partition);
  if (!EFI_ERROR (Report->Smem)) {
    Report->Smem = MondrianReadAdspSmem (&Partition, Items);
  }

  if (!EFI_ERROR (Report->Smem)) {
    Report->Smp2pRx = Items[AdspSmp2pRx].Size;
    Report->Smp2pTx = Items[AdspSmp2pTx].Size;
    Report->Smp2p   = MondrianReadAdspSmp2p (&Items[AdspSmp2pRx], &Report->SlaveKernel);
    Report->GlinkDescriptor = Items[AdspGlinkDescriptor].Size;
    Report->GlinkTx         = Items[AdspGlinkTx].Size;
    Report->GlinkRx         = Items[AdspGlinkRx].Size;
    if (Report->GlinkDescriptor >= 16) {
      Report->GlinkRxHead = MmioRead32 (Items[AdspGlinkDescriptor].Address + 12);
      Report->GlinkRxTail = MmioRead32 (Items[AdspGlinkDescriptor].Address + 8);
    }
  }

  CollectAdspFirmwareVolumes (Report);
}

VOID
PrintAdspUsbState (
  IN CONST ADSP_USB_REPORT  *Report
  )
{
  Print (L"Shared memory: %r\r\n", Report->Smem);
  if (!EFI_ERROR (Report->Smem)) {
    Print (L"SMP2P RX/TX: %u/%u bytes\r\n", Report->Smp2pRx, Report->Smp2pTx);
    if (EFI_ERROR (Report->Smp2p)) {
      Print (L"slave-kernel: %r\r\n", Report->Smp2p);
    } else {
      Print (L"slave-kernel: %08x\r\n", Report->SlaveKernel);
      Print (L"DSP ready: %u, fatal: %u\r\n", (Report->SlaveKernel & BIT1) != 0, (Report->SlaveKernel & BIT0) != 0);
    }

    Print (L"GLINK desc/TX/RX: %u/%u/%u B\r\n", Report->GlinkDescriptor, Report->GlinkTx, Report->GlinkRx);
    if (Report->GlinkDescriptor >= 16) {
      Print (L"GLINK RX head/tail: %u/%u\r\n", Report->GlinkRxHead, Report->GlinkRxTail);
    }
  }

  Print (L"modem_a filesystem: %r\r\n", Report->ModemA);
  Print (L"modem_b filesystem: %r\r\n", Report->ModemB);
}
