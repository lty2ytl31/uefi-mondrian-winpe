/** @file
  SEC-only, opt-in WinPE memory map. Never allocate or probe candidate RAM
  while deciding whether to use it.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/MemoryMapLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/HobLib.h>
#include <Library/PcdLib.h>
#include <MondrianBanks.h>
#include "FixedMap.h"

extern UINT64 gSecEntryArg0;

STATIC EFI_MEMORY_REGION_DESCRIPTOR  mFull[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
STATIC EFI_MEMORY_REGION_DESCRIPTOR *mSelected;
STATIC UINT8                         mCount;
STATIC MONDRIAN_DDR_MAP              mMap;

STATIC
BOOLEAN
BuildFullMap (EFI_MEMORY_REGION_DESCRIPTOR *Fixed, UINT8 Count, CONST DDR_LIST *Extra)
{
  UINTN Kept = 0;
  BOOLEAN High = FALSE;
  BOOLEAN Kernel = FALSE;
  EFI_MEMORY_REGION_DESCRIPTOR Ram = {
    "WinPE DDR", 0, 0, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN
  };

  // Leave the terminating zero entry in MemoryPeim's MMU array.
  if ((UINTN)Count + Extra->Count >= ARRAY_SIZE (mFull)) {
    return FALSE;
  }

  for (UINTN I = 0; I < Count; ++I) {
    if (Fixed[I].Address == 0x900000000ULL && Fixed[I].Length == 0x140000000ULL &&
        Fixed[I].MemoryType == Conv) {
      High = TRUE;
    } else if (Fixed[I].Address == 0xBB000000 && Fixed[I].Length == 0xC000000 &&
               Fixed[I].MemoryType == Reserv) {
      Kernel = TRUE;
    } else {
      mFull[Kept++] = Fixed[I];
    }
  }

  if (!Kernel || !High || Extra->Count == 0) {
    return FALSE;
  }

  for (UINTN I = 0; I < Extra->Count; ++I) {
    CONST DDR_SPAN *R = &Extra->Ranges[I];

    for (UINTN J = 0; J < Kept; ++J) {
      if (R->Base < mFull[J].Address + mFull[J].Length && R->End > mFull[J].Address) {
        return FALSE;
      }
    }

    Ram.Address = R->Base;
    Ram.Length = R->End - R->Base;
    mFull[Kept++] = Ram;
  }

  mSelected = mFull;
  mCount = (UINT8)Kept;
  return TRUE;
}

VOID
GetMemoryMap (
  OUT EFI_MEMORY_REGION_DESCRIPTOR **MemoryDescriptor,
  OUT UINT8                         *MemoryDescriptorCount
  )
{
  if (mSelected == NULL) {
    DDR_LIST Extra;

    GetFixedMemoryMap (&mSelected, &mCount);
    mMap.Result = DdrInvalidFdt;
    if (gSecEntryArg0 >= MONDRIAN_STAGING && gSecEntryArg0 < MONDRIAN_SPLASH) {
      mMap.Result = MondrianReadBanks (
                      (CONST VOID *)(UINTN)gSecEntryArg0, MONDRIAN_SPLASH - gSecEntryArg0,
                      &mMap, &Extra
                      );
      if (mMap.Result == DdrFull && !BuildFullMap (mSelected, mCount, &Extra)) {
        mMap.Result = DdrMapLimit;
      }
    }
  }

  *MemoryDescriptor = mSelected;
  *MemoryDescriptorCount = mCount;
}

// Sec.c calls library constructors after MemoryPeim validates, sorts and
// maps the descriptors. Share that exact result with BDS, including fallback.
DDR_HANDOFF
RETURN_STATUS
EFIAPI
PublishDdrMap (VOID)
{
  DDR_LIST *List = &mMap.Usable;

  List->Count = 0;
  for (UINTN I = 0; I < mCount; ++I) {
    EFI_MEMORY_REGION_DESCRIPTOR *D = &mSelected[I];

    if (D->HobOption != AddMem || D->ResourceType != SYS_MEM ||
        (D->MemoryType != Conv && D->MemoryType != BsData)) {
      continue;
    }

    if (List->Count != 0 && List->Ranges[List->Count - 1].End == D->Address) {
      List->Ranges[List->Count - 1].End += D->Length;
    } else {
      if (List->Count == MONDRIAN_MAX_RANGES) {
        return RETURN_OUT_OF_RESOURCES;
      }
      List->Ranges[List->Count].Base = D->Address;
      List->Ranges[List->Count++].End = D->Address + D->Length;
    }
  }

  if (List->Count == 0 || BuildGuidDataHob (&gMondrianDdrMapHobGuid, &mMap, sizeof (mMap)) == NULL) {
    return RETURN_OUT_OF_RESOURCES;
  }
  return RETURN_SUCCESS;
}
