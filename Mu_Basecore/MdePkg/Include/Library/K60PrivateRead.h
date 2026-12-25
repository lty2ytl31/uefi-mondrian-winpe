// SPDX-License-Identifier: BSD-2-Clause-Patent
// Boot-only metadata service. No raw CDB, arbitrary LUN or write interface.
#pragma once
// Metadata reads are admitted at both the service and the HCI doorbell.
// End-exclusive constants in 4 KiB blocks of the 512 GB model.
STATIC inline BOOLEAN K60MetadataAllowed (UINT32 Lun, UINT32 Lba, UINT32 Count) {
  UINT64 End=(UINT64)Lba+Count;
  if (!Count || Count>16) return FALSE;
  if (Lun==0) return (Lba>=1 && End<=4) || (Lba>=124212217 && End<=124212224);
  return Lun==4 && ((Lba>=1 && End<=6) || (Lba>=713721 && End<=713728) ||
                    (Lba>=5126 && End<=102406) || (Lba>=330539 && End<=427819));
}
STATIC inline BOOLEAN K60PayloadAllowed (UINT32 Lba, UINT32 Count) {
  return Count && Count<=256 && Lba>=3115520 &&
         (UINT64)Lba+Count<=3115520ULL+81920+256+81920+4096+120848384;
}
#ifndef K60_HCI_FILTER
STATIC EFI_GUID mK60ReadGuid = {0xdfd67deb,0x419f,0x4ed4,{0xb4,0xed,0x55,0x20,0xe8,0x42,0xa7,0x24}};
typedef EFI_STATUS (EFIAPI *K60_READ)(UINT32 Lun, UINT32 Lba, UINT32 Count, VOID *Buffer);
typedef struct { K60_READ Read; } K60_METADATA;
#endif
