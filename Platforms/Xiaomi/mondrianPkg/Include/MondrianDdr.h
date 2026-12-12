// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef MONDRIAN_DDR_H_
#define MONDRIAN_DDR_H_

// Physical ranges, end exclusive. Keep the HOB/MMU map and SRAT in sync.
// Low memory stops at the RMTFS reservation. Never span the 4-32 GiB hole.
#define MONDRIAN_DXE_BASE       0xC7000000ULL
#define MONDRIAN_DXE_LENGTH     (0xDF000000ULL - MONDRIAN_DXE_BASE)

// Both the stock Mondrian tree and linux-mondrian 5655859 (board DTS
// lines 70-77) include [0x840000000, 0xA40000000). Keep the tested end
// address below the first observed high carveout at 0xA69B78000.
#if FixedPcdGet32 (PcdWinPeHighGiB) == 5
#define MONDRIAN_HIGH_BASE      0x900000000ULL
#elif FixedPcdGet32 (PcdWinPeHighGiB) == 8
#define MONDRIAN_HIGH_BASE      0x840000000ULL
#else
#error Unsupported Mondrian high DDR window
#endif
#define MONDRIAN_HIGH_LENGTH    (0xA40000000ULL - MONDRIAN_HIGH_BASE)

#endif
