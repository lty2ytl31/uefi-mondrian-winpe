/** @file
  Start the K60's original ADSP firmware through the Qualcomm PAS service.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DmaLib.h>
#include <Library/MondrianAdspSmemLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiLib.h>

#include "AdspBoot.h"

// linux-mondrian: qcom_q6v5_pas.c selects PAS 1 for qcom,sm8450-adsp-pas.
// Secure monitor messages and ordering match UniXNU-pong's PongPower startup.
#define SCM_PAS_64             0x42000200
#define SCM_PAS_INIT_IMAGE     0x01
#define SCM_PAS_MEM_SETUP      0x02
#define SCM_PAS_AUTH_AND_RESET  0x05
#define SCM_PAS_SHUTDOWN        0x06
#define SCM_INTERRUPTED        1
#define SCM_BUSY               (-12)
#define SCM_NO_SERVICE         (-1)
#define ADSP_PAS_ID            1
#define SCM_TWO_ARGS_RW_SECOND (2U | (2U << 6))

STATIC BOOLEAN       mAttempted;
STATIC BOOLEAN       mRetryRead;
STATIC EFI_STATUS    mStartStatus;
STATIC CONST CHAR16  *mStage;

STATIC
EFI_STATUS
AdspPasCall (
  IN  UINTN   Command,
  IN  UINTN   ArgumentTypes,
  IN  UINTN   Arg1,
  IN  UINTN   Arg2
  )
{
  ARM_SMC_ARGS  Args;

  for (UINTN Attempt = 0; Attempt < 4; Attempt++) {
    ZeroMem (&Args, sizeof (Args));
    Args.Arg0 = SCM_PAS_64 | Command;
    Args.Arg1 = ArgumentTypes;
    Args.Arg2 = ADSP_PAS_ID;
    Args.Arg3 = Arg1;
    Args.Arg4 = Arg2;
    for (UINTN Resume = 0; Resume < 128; Resume++) {
      ArmCallSmc (&Args);
      if ((INT32)Args.Arg0 != SCM_INTERRUPTED) {
        break;
      }

      Args.Arg1 = ArgumentTypes;
      Args.Arg2 = ADSP_PAS_ID;
      Args.Arg3 = Arg1;
      Args.Arg4 = Arg2;
    }

    if ((INT32)Args.Arg0 != SCM_BUSY) {
      break;
    }

    MicroSecondDelay (30000);
  }

  if ((INT32)Args.Arg0 == SCM_INTERRUPTED) {
    return EFI_TIMEOUT;
  }

  if ((INT32)Args.Arg0 == SCM_NO_SERVICE) {
    return EFI_UNSUPPORTED;
  }

  if ((Args.Arg0 == 0) && (Args.Arg1 == 0)) {
    return EFI_SUCCESS;
  }

  USB_REPORT (L"ADSP PAS %02x: %d/%d\r\n", Command, (INT32)Args.Arg0, (INT32)Args.Arg1);
  return EFI_DEVICE_ERROR;
}

STATIC
EFI_STATUS
WaitForAdspReady (
  IN CONST ADSP_SMEM_PARTITION  *Partition
  )
{
  ADSP_SMEM_ITEM  Items[AdspSmemItemCount];
  EFI_STATUS      Status;
  UINT32          State;

  for (UINTN Elapsed = 0; Elapsed < 5000; Elapsed += 10) {
    Status = MondrianReadAdspSmem (Partition, Items);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    MondrianNegotiateAdspSmp2p (Items);
    Status = MondrianReadAdspSmp2p (&Items[AdspSmp2pRx], &State);
    if (!EFI_ERROR (Status)) {
      if ((State & ADSP_STATE_FATAL) != 0) {
        return EFI_DEVICE_ERROR;
      }

      if ((State & ADSP_STATE_READY) != 0) {
        return EFI_SUCCESS;
      }
    }

    MicroSecondDelay (10000);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
StartAdspFromUfs (
  VOID
  )
{
  ADSP_SMEM_PARTITION  Partition;
  ADSP_SMEM_ITEM       Items[AdspSmemItemCount];
  ADSP_FIRMWARE        Firmware;
  EFI_STATUS           Status;
  VOID                 *Metadata;
  UINTN                MetadataPages;
  UINT32               State;
  BOOLEAN              LoadStateOn;
  BOOLEAN              PasInitialized;

  mStage = L"shared memory";
  Status = MondrianLocateAdspSmem (&Partition);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = MondrianReadAdspSmem (&Partition, Items);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = MondrianReadAdspSmp2p (&Items[AdspSmp2pRx], &State);
  if (!EFI_ERROR (Status) && ((State & (ADSP_STATE_READY | ADSP_STATE_FATAL)) == ADSP_STATE_READY)) {
    mStage = L"already ready";
    return EFI_SUCCESS;
  }

  // The passive survey on Mondrian sees only the ABL TX FIFO. Keep any
  // externally started DSP's SMP2P and RX FIFO intact.
  if ((Items[AdspSmp2pRx].Address != 0) || (Items[AdspGlinkRx].Address != 0)) {
    mStage = L"existing DSP endpoint";
    return EFI_NOT_READY;
  }

  // Like linux-mondrian's qcom_pas_start(), use the board's configured PAS
  // ID and the signed image operation. K60 reports 0 for PAS_IS_SUPPORTED.
  mStage = L"firmware read";
  Status = MondrianReadAdspFirmware (&Firmware);
  mRetryRead = Status == EFI_NOT_FOUND || Status == EFI_NOT_READY || Status == EFI_NO_MEDIA;
  if (EFI_ERROR (Status)) {
    return Status;
  }

  LoadStateOn    = FALSE;
  PasInitialized = FALSE;
  Metadata       = NULL;
  MetadataPages  = EFI_SIZE_TO_PAGES (Firmware.MetadataSize);
  mStage         = L"PAS metadata buffer";
  // qcom_scm_pas_init_image2 uses uncached, contiguous and 4 KiB-aligned
  // memory because TrustZone temporarily changes access to these pages.
  Status = DmaAllocateBuffer (EfiBootServicesData, MetadataPages, &Metadata);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  CopyMem (Metadata, Firmware.Metadata, Firmware.MetadataSize);
  mStage         = L"SMP2P setup";
  Status         = MondrianPrepareAdspSmp2p (&Partition);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  mStage = L"AOSS load state";
  Status = MondrianAdspLoadState (TRUE);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  LoadStateOn = TRUE;
  mStage = L"RPMh rails";
  Status = MondrianVoteAdspRails ();
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  mStage = L"PAS metadata";
  __asm__ volatile ("dsb sy" ::: "memory");
  Status = AdspPasCall (SCM_PAS_INIT_IMAGE, SCM_TWO_ARGS_RW_SECOND, (UINTN)Metadata, 0);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  PasInitialized = TRUE;
  mStage = L"PAS memory setup";
  Status = AdspPasCall (SCM_PAS_MEM_SETUP, 3, (UINTN)Firmware.Address, Firmware.Size);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  mStage = L"PAS authenticate";
  CopyMem ((VOID *)(UINTN)Firmware.Address, Firmware.Image, Firmware.Size);
  __asm__ volatile ("dsb sy" ::: "memory");
  Status = AdspPasCall (SCM_PAS_AUTH_AND_RESET, 1, 0, 0);
  if (EFI_ERROR (Status)) {
    goto Release;
  }

  mStage = L"wait for DSP ready";
  Status = WaitForAdspReady (&Partition);
  if (!EFI_ERROR (Status)) {
    mStage = L"DSP ready";
  }

Release:
  if (EFI_ERROR (Status) && LoadStateOn) {
    if (!PasInitialized || !EFI_ERROR (AdspPasCall (SCM_PAS_SHUTDOWN, 1, 0, 0))) {
      MondrianAdspLoadState (FALSE);
    }
  }

  if (Metadata != NULL) {
    DmaFreeBuffer (MetadataPages, Metadata);
  }

  MondrianReleaseAdspFirmware (&Firmware);
  return Status;
}

EFI_STATUS
MondrianStartAdsp (
  VOID
  )
{
  // Only retry before PAS or power changes, on explicit rescans.
  if (!mAttempted || (mRetryRead && gMondrianUsbDiagnostics)) {
    mRetryRead = FALSE;
    mAttempted = TRUE;
    mStartStatus = StartAdspFromUfs ();
  }

  USB_REPORT (L"ADSP %s: %r\r\n", mStage, mStartStatus);
  return mStartStatus;
}
