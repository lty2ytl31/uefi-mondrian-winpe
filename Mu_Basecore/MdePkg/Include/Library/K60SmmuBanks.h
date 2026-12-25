// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

// SM8475 APPS SMMUv2. GR0_ID1.NUMPageNdxB sizes the register aperture,
// NOT the number of implemented context banks. Only this 4K register
// layout is mapped for RC0. The first NUMS2CB banks are stage-2-only.
#define K60_SMMU_CB_OFFSET  0x80000U
#define K60_SMMU_CB_MAX     (K60_SMMU_CB_OFFSET / 4096U)
typedef struct {
  UINT32 First;
  UINT32 Count;
} K60_SMMU_BANKS;

STATIC inline BOOLEAN
K60DecodeBanks (UINT32 Id1, K60_SMMU_BANKS *Banks)
{
  UINT32 Pages = 1U << (1 + ((Id1 >> 28) & 7));
  UINT32 Count = Id1 & 0xff;
  UINT32 First = (Id1 >> 16) & 0xff;
  Banks->Count = 0;
  Banks->First = 0;
  if ((Id1 & BIT31) || Pages != K60_SMMU_CB_MAX ||
      Count > Pages || First >= Count) return FALSE;
  Banks->First = First;
  Banks->Count = Count;
  return TRUE;
}

// Stage 1 uses a 32-bit VA and sub-4GiB output. Even size encoding
// zero supports 32 bits. Ignore unrelated VMID widths and extra formats.
STATIC inline BOOLEAN
K60Has4kTables (UINT32 Id2)
{
  return Id2 != MAX_UINT32 && (Id2 & BIT12) != 0;
}
