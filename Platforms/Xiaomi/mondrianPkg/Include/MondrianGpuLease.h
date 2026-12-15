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
  // The board must keep GT9916 powered AND exclude concurrent fallback
  // votes for the whole lease. Idle TCS registers alone cannot prove this.
  UINT32 TouchRail;
  UINT32 TouchPolicy; // bit 0 sustained supply, bit 1 TCS3 serialized
} MONDRIAN_GPU_LEASE;
