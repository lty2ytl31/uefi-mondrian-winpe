#ifndef _ARM_SMMU_DETACH_LIB_H_
#define _ARM_SMMU_DETACH_LIB_H_

#include <Uefi.h>

/**
  This Function Detaches all IOMMU Domains from the SMMU.

  @param[in] SkipStreams                   - The SIDs to be Skiped.
  @param[in] SkipStreamCount               - The Number of SIDs to be Skiped.
**/
VOID
ArmSmmuDetach (
  IN CONST UINT16 *SkipStreams,
  IN UINT8         SkipStreamCount
  );

/**
  Configure an exact DMA identity mapping for a device after ArmSmmuDetach().
**/
EFI_STATUS
ArmSmmuSetIdentityStream (
  IN UINT16 StreamId
  );

#endif /* _ARM_SMMU_DETACH_LIB_H_ */
