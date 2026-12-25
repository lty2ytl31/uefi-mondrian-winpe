// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared fixed affinity fields for static images and the runtime DDR map.
#ifndef MONDRIAN_SRAT_H_
#define MONDRIAN_SRAT_H_

#include <IndustryStandard/Acpi.h>
#include <Library/PcdLib.h>

// All ranges and initiators are in domain zero. Clock domains follow
// linux-mondrian sm8450.dtsi:55-210 (CPU0-3, CPU4-6, CPU7).
#define CPU_AFFINITY(Uid, Clock)                              \
  {                                                          \
    .Type             = EFI_ACPI_6_5_GICC_AFFINITY,           \
    .Length           = sizeof (EFI_ACPI_6_5_GICC_AFFINITY_STRUCTURE), \
    .AcpiProcessorUid = (Uid),                               \
    .Flags            = EFI_ACPI_6_5_GICC_ENABLED,            \
    .ClockDomain      = (Clock),                             \
  }

#define DDR_AFFINITY(Base, Size)                              \
  {                                                          \
    .Type            = EFI_ACPI_6_5_MEMORY_AFFINITY,          \
    .Length          = sizeof (EFI_ACPI_6_5_MEMORY_AFFINITY_STRUCTURE), \
    .AddressBaseLow  = (UINT32)(Base),                       \
    .AddressBaseHigh = (UINT32)((UINT64)(Base) >> 32),       \
    .LengthLow       = (UINT32)(Size),                       \
    .LengthHigh      = (UINT32)((UINT64)(Size) >> 32),       \
    .Flags           = EFI_ACPI_6_5_MEMORY_ENABLED,           \
  }

typedef struct {
  EFI_ACPI_6_5_SYSTEM_RESOURCE_AFFINITY_TABLE_HEADER  Header;
  EFI_ACPI_6_5_GICC_AFFINITY_STRUCTURE                Cpu[8];
  EFI_ACPI_6_5_GIC_ITS_AFFINITY_STRUCTURE             Its;
  EFI_ACPI_6_5_MEMORY_AFFINITY_STRUCTURE              Memory[MONDRIAN_SRAT_CAPACITY];
} MONDRIAN_SRAT;

#define MONDRIAN_SRAT_FIXED_FIELDS \
  .Header = {                                                                                 \
    .Header = {                                                                               \
      .Signature       = EFI_ACPI_6_5_SYSTEM_RESOURCE_AFFINITY_TABLE_SIGNATURE,               \
      .Length          = sizeof (MONDRIAN_SRAT),                                              \
      .Revision        = EFI_ACPI_6_5_SYSTEM_RESOURCE_AFFINITY_TABLE_REVISION,                \
      .OemId           = { 'Q', 'C', 'O', 'M', ' ', ' ' },                                    \
      .OemTableId      = SIGNATURE_64 ('K','6','0','S','R','A','T',' '),                      \
      .OemRevision     = FixedPcdGet32 (PcdAcpiDefaultOemRevision),                           \
      .CreatorId       = FixedPcdGet32 (PcdAcpiDefaultCreatorId),                             \
      .CreatorRevision = FixedPcdGet32 (PcdAcpiDefaultCreatorRevision),                       \
    },                                                                                        \
    .Reserved1 = 1,                                                                           \
  },                                                                                          \
  .Cpu = {                                                                                    \
    CPU_AFFINITY (0, 0), CPU_AFFINITY (1, 0),                                                 \
    CPU_AFFINITY (2, 0), CPU_AFFINITY (3, 0),                                                 \
    CPU_AFFINITY (4, 1), CPU_AFFINITY (5, 1),                                                 \
    CPU_AFFINITY (6, 1), CPU_AFFINITY (7, 2),                                                 \
  },                                                                                          \
  .Its = {                                                                                    \
    .Type   = EFI_ACPI_6_5_GIC_ITS_AFFINITY,                                                  \
    .Length = sizeof (EFI_ACPI_6_5_GIC_ITS_AFFINITY_STRUCTURE),                               \
    .ItsId  = 0,                                                                              \
  },

#endif
