/**
  Portion of this Code is Written by Referencing this:
  linux/drivers/iommu/arm/arm-smmu/arm-smmu.c

  Copyright (c) 2024-2025. Project Aloha Authors. All rights reserved.
  Copyright (c) 2022-2025. DuoWoA Authors.
  Copyright (c) 2023-2026. Project Silicium Authors.

  SPDX-License-Identifier: MIT
*/

#include <Library/ArmSmmuDetachLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/TimerLib.h>

#include "SmmuV2.h"

//
// Global Variables
//
STATIC ARM_SMMU_V2_DEVICE SmmuDevice;

VOID
ArmSmmuDisableContextBank (IN UINT32 ContextBankIndex)
{
  UINT32 FaultStatus;

  // Clear Page Table Base Addresses
  ArmSmmuCbWrite64 (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TTBR0, 0);
  ArmSmmuCbWrite64 (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TTBR1, 0);

  // Clear CB_TCR
  ArmSmmuCbWrite (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_TCR, 0);

  // Get Fault Status
  FaultStatus = ArmSmmuCbRead (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_FSR);

  // Clear Fault Status
  if (FaultStatus) {
    ArmSmmuCbWrite (&SmmuDevice, ContextBankIndex, ARM_SMMU_CB_FSR, FaultStatus);
  }
}

VOID
ArmSmmuFreeContextBank (IN UINT32 ContextBankIndex)
{
  UINT32 Cbar;
  UINT32 CbarType;
  UINT32 CbarVmid;

  // Disable Context Bank
  ArmSmmuDisableContextBank (ContextBankIndex);

  // Get GR1_CBAR
  Cbar = ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBAR (ContextBankIndex));

  // Set CBAR_TYPE
  CbarType  = (Cbar >> CBAR_TYPE_SHIFT);
  CbarType &= CBAR_TYPE_MASK;

  // Set CBAR_VMID
  CbarVmid  = (Cbar >> CBAR_VMID_SHIFT);
  CbarVmid &= CBAR_VMID_MASK;

  // Verify CBAR_TYPE & CBAR_VMID
  if (CbarType != CBAR_TYPE_S2_TRANS && CbarType != CBAR_TYPE_S1_TRANS_S2_FAULT && (CbarType != CBAR_TYPE_S1_TRANS_S2_BYPASS || CbarVmid != 0xFF)) {
    // Set CBAR
    Cbar  = ((CBAR_TYPE_S1_TRANS_S2_BYPASS & CBAR_TYPE_MASK) << CBAR_TYPE_SHIFT);
    Cbar |= ((0xFF & CBAR_VMID_MASK) << CBAR_VMID_SHIFT);

    // Write GR1_CBAR
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (ContextBankIndex), Cbar);
  }
}

BOOLEAN
ArmSmmuSkipStream (
  IN UINT32        StreamMask,
  IN UINT32        MaskedStreamId,
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  // Verify Skip Strams
  if (SkipStreams == NULL) {
    return FALSE;
  }

  // Loop thru all Skip Strams
  for (UINTN i = 0; i < SkipStreamCount; i++) {
    // Verify Stream ID
    if ((SkipStreams[i] & ~StreamMask) == MaskedStreamId) {
      return TRUE;
    }
  }

  return FALSE;
}

VOID
ArmSmmuDetachAll (
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  UINT32 ContextBank[16];
  UINT32 NumContextBanks = 0;

  // Get GR0_ID0
  UINT32 Id0 = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID0);

  // Get the Number of SMRGs
  UINT32 NumSmrg = (Id0 >> 0) & 0xFF;

  // Go thru each SMRG
  for (UINT32 i = 0; i < NumSmrg; i++) {
    UINT32 ContextBankIndex;
    UINT32 MaskedSmrId;
    UINT32 SmrMask;
    UINT32 SmrId;
    UINT32 S2cr;
    UINT32 Smr;

    // Get GR0_SMR
    Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (i));

    // Verify SMR
    if (!(Smr & SMR_VALID)) {
      continue;
    }

    // Get GR0_S2CR
    S2cr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (i));

    // Extract Context Bank index and type
    ContextBankIndex = (S2cr >> S2CR_CBNDX_SHIFT) & S2CR_CBNDX_MASK;

    // Extract Stream ID and Mask
    SmrId   = (Smr >> SMR_ID_SHIFT) & SMR_ID_MASK;
    SmrMask = (Smr >> SMR_MASK_SHIFT) & SMR_ID_MASK;

    // Set Masked SMR ID
    MaskedSmrId = SmrId & ~SmrMask;

    // Verify Stream
    if (ArmSmmuSkipStream (SmrMask, MaskedSmrId, SkipStreams, SkipStreamCount)) {
      BOOLEAN AlreadyTracked = FALSE;

      // Go thru each Contect Bank
      for (UINT32 i = 0; i < NumContextBanks; i++) {
        // Compare Context Bank Index
        if (ContextBank[i] == ContextBankIndex) {
          AlreadyTracked = TRUE;
          break;
        }
      }

      // ?
      if (!AlreadyTracked && NumContextBanks < 16) {
        ContextBank[NumContextBanks++] = ContextBankIndex;
      }

      // Skip this Context Bank
      continue;
    }

    // Set FAULT Mode
    S2cr  = ((S2CR_TYPE_FAULT & S2CR_TYPE_MASK) << S2CR_TYPE_SHIFT);
    S2cr |= ((ContextBankIndex & S2CR_CBNDX_MASK) << S2CR_CBNDX_SHIFT);

    // Write GR0_S2CR
    ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (i), S2cr);

    // Invalidate SMR Entry
    Smr &= ~SMR_VALID;
  
    // Write GR0_SMR
    ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR (i), Smr);
  }

  // Invalidate TLB
  ArmInvalidateTlb ();

  // Go thru all Context Banks
  for (UINT32 i = 0; i < SmmuDevice.NumContextBanks; i++) {
    BOOLEAN AlreadyTracked = FALSE;

    // Go thru each Context Bank
    for (UINT32 j = 0; j < NumContextBanks; j++) {
      // Compare Context Bank ID
      if (ContextBank[j] == i) {
        AlreadyTracked = TRUE;
        break;
      }
    }

    // Skip Context Bank
    if (AlreadyTracked) {
      continue;
    }

    // Free Context Bank
    ArmSmmuFreeContextBank (i);
  }
}

STATIC
EFI_STATUS
ArmSmmuLocateDevice (
  VOID
  )
{
  EFI_STATUS                   Status;
  EFI_MEMORY_REGION_DESCRIPTOR SmmuRegion;

  // Locate "SMMU" Memory Region
  Status = LocateMemoryRegionByName ("SMMU", &SmmuRegion);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Clear SMMU Device Variable
  ZeroMem ((VOID *)&SmmuDevice, sizeof (SmmuDevice));

  // Set SMMU Base Address
  SmmuDevice.BaseAddress = SmmuRegion.Address;

  // Get GR0_ID1
  UINT32 Id1 = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID1);

  // Set Remaining SMMU Data
  SmmuDevice.PageShift       = (Id1 & ARM_SMMU_ID1_PAGESIZE) ? 16 : 12;
  SmmuDevice.NumPage         = 1 << ((READ_FIELD (ARM_SMMU_ID1_NUMPAGENDXB, Id1)) + 1);
  SmmuDevice.NumContextBanks = Id1 & ARM_SMMU_ID1_NUMCB_MASK;

  return EFI_SUCCESS;
}

VOID
ArmSmmuDetach (
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount)
{
  if (EFI_ERROR (ArmSmmuLocateDevice ())) {
    return;
  }

  // Detach IOMMU Domains
  ArmSmmuDetachAll (SkipStreams, SkipStreamCount);
}

EFI_STATUS
ArmSmmuSetIdentityStream (
  IN UINT16 StreamId
  )
{
  CONST UINT32 LegacyIdMask = 0x7FFF;
  CONST UINT32 TypeMask = S2CR_TYPE_MASK << S2CR_TYPE_SHIFT;
  BOOLEAN      BankInUse[S2CR_CBNDX_MASK + 1] = { FALSE };
  UINT32       Control;
  UINT32       Id0;
  UINT32       Count;
  UINT32       Slot;
  UINT32       OriginalSmr;
  UINT32       OriginalS2cr;
  UINT32       S2cr;
  UINT32       Bank;
  UINT32       FirstStage1Bank;
  UINT32       OriginalCbar = 0;
  UINT32       OriginalCba2r = 0;

  if (SmmuDevice.BaseAddress == 0) {
    // Each DXE consumer has its own library instance. Locate the SMMU without
    // detaching streams already configured by SEC.
    EFI_STATUS Status = ArmSmmuLocateDevice ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Control = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SCR0);
  Id0 = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID0);
  Count = Id0 & ARM_SMMU_ID0_NUMSMRG;
  // ArmSmmuDetach uses legacy SMR validity. Limit this handoff to the same mode.
  if ((Control & ARM_SMMU_SCR0_EXIDENABLE) != 0 || (Id0 & ARM_SMMU_ID0_SMS) == 0 ||
      (StreamId & ~LegacyIdMask) != 0 || Count == 0 || Count > 128) {
    return EFI_UNSUPPORTED;
  }
  if ((Control & ARM_SMMU_SCR0_CLIENTPD) != 0) {
    return EFI_SUCCESS;
  }

  Slot = Count;
  for (UINT32 Index = 0; Index < Count; Index++) {
    UINT32 Smr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (Index));
    if ((Smr & SMR_VALID) == 0) {
      // Reuse the stream's original entry if detaching cleared its valid bit.
      if (Slot == Count || ((Smr >> 16) == 0 && (Smr & LegacyIdMask) == StreamId)) {
        Slot = Index;
      }
      continue;
    }

    S2cr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (Index));
    if (((Smr ^ StreamId) & LegacyIdMask & ~(Smr >> 16)) == 0) {
      return (S2cr & TypeMask) == (S2CR_TYPE_BYPASS << S2CR_TYPE_SHIFT)
             ? EFI_SUCCESS : EFI_ACCESS_DENIED;
    }
    if ((S2cr & TypeMask) == (S2CR_TYPE_TRANS << S2CR_TYPE_SHIFT)) {
      BankInUse[S2cr & S2CR_CBNDX_MASK] = TRUE;
    }
  }

  if ((Control & ARM_SMMU_SCR0_USFCFG) == 0) {
    return EFI_SUCCESS;
  }
  if (Slot == Count) {
    return EFI_OUT_OF_RESOURCES;
  }

  OriginalSmr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (Slot));
  OriginalS2cr = ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot));
  S2cr = (S2CR_TYPE_BYPASS << S2CR_TYPE_SHIFT) | S2CR_CBNDX_MASK;
  ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot), S2cr);

  Bank = SmmuDevice.NumContextBanks;
  if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot)) & TypeMask) !=
      (S2cr & TypeMask)) {
    // Some Qualcomm firmware rejects native bypass. Linux arm-smmu-qcom.c
    // uses a stage-1 bank with translation disabled in that case.
    FirstStage1Bank = READ_FIELD (ARM_SMMU_ID1_NUMS2CB, ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_ID1));
    for (UINT32 Candidate = SmmuDevice.NumContextBanks; Candidate > FirstStage1Bank; ) {
      Candidate--;
      if (!BankInUse[Candidate] &&
          (ArmSmmuCbRead (&SmmuDevice, Candidate, ARM_SMMU_CB_SCTLR) & ARM_SMMU_SCTLR_M) == 0) {
        Bank = Candidate;
        break;
      }
    }
    if (Bank == SmmuDevice.NumContextBanks) {
      ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot), OriginalS2cr);
      return EFI_OUT_OF_RESOURCES;
    }

    OriginalCbar = ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBAR (Bank));
    OriginalCba2r = ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBA2R (Bank));
    UINT32 Cbar = (OriginalCbar & ~(CBAR_TYPE_MASK << CBAR_TYPE_SHIFT)) |
                  (CBAR_TYPE_S1_TRANS_S2_BYPASS << CBAR_TYPE_SHIFT);
    UINT32 Cba2r = OriginalCba2r | ARM_SMMU_CBA2R_VA64;
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (Bank), Cbar);
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBA2R (Bank), Cba2r);
    if (ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBAR (Bank)) != Cbar ||
        ArmSmmuGr1Read (&SmmuDevice, ARM_SMMU_GR1_CBA2R (Bank)) != Cba2r) {
      goto Restore;
    }

    S2cr = (S2CR_TYPE_TRANS << S2CR_TYPE_SHIFT) | Bank;
    ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot), S2cr);
    if ((ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot)) & (TypeMask | S2CR_CBNDX_MASK)) != S2cr) {
      goto Restore;
    }
  }

  // Publish the match only after the exact stream's DMA route is ready.
  ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR (Slot), SMR_VALID | StreamId);
  if (ArmSmmuGr0Read (&SmmuDevice, ARM_SMMU_GR0_SMR (Slot)) == (SMR_VALID | StreamId)) {
    return EFI_SUCCESS;
  }

Restore:
  ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_SMR (Slot), OriginalSmr);
  ArmSmmuGr0Write (&SmmuDevice, ARM_SMMU_GR0_S2CR (Slot), OriginalS2cr);
  if (Bank != SmmuDevice.NumContextBanks) {
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBA2R (Bank), OriginalCba2r);
    ArmSmmuGr1Write (&SmmuDevice, ARM_SMMU_GR1_CBAR (Bank), OriginalCbar);
  }
  return EFI_DEVICE_ERROR;
}
