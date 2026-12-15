// SPDX-License-Identifier: BSD-2-Clause-Patent
// Private handoff from a trusted pre-DXE board owner only. Never import
// from DT, storage, variables, Windows or the command database.
typedef struct {
  UINT32 Version;
  UINT32 Chip;
  UINT32 Rights;
  UINT32 Ticket;
  UINT32 Zap;
  UINT32 Bytes;
  UINT32 Rail[2];  // MX, CX
  UINT32 Address[2];
} MONDRIAN_GPU_LEASE;
