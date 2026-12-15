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

// Implemented only by trusted resident firmware. Acquire must atomically
// consume the cold ticket, hold PAS 13, inhibit new bus masters, pre-halt
// both TBUs, hold the panel supply and grant nonsecure register access.
// Seal attests fabric completion, releases debug halts, returns the GPU
// to the cold driver entry state and pins the reservation across EBS.
// Quarantine retains reset and all outstanding reservations until cold boot.
typedef enum {
  GpuAcquire = 1,
  GpuSeal,
  GpuQuarantine
} MONDRIAN_GPU_OPERATION;

typedef struct {
  UINT64 Revision;
  EFI_STATUS (EFIAPI *Transition)(
    MONDRIAN_GPU_OPERATION Operation, UINT32 Peripheral,
    CONST MONDRIAN_GPU_LEASE *Request, UINT32 *EchoTicket
    );
} MONDRIAN_GPU_OWNER;
