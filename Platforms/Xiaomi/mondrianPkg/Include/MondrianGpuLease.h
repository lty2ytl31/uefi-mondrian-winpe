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
// consume the cold ticket, hold PAS 13, hold the panel supply and inhibit
// producers. Complete GMU sleep, keep CX and the interconnect clocked,
// and grant nonsecure register access with GBIF and both TBUs running.
// Freeze is called after new client and AXI halt ACKs. It must hold
// reset and halt both TBUs without releasing the GBIF arbiter halt.
// Seal attests fabric completion, releases debug halts, returns the GPU
// to the cold driver entry state and pins the reservation across EBS.
// Quarantine retains reset and all outstanding reservations until cold boot.
typedef enum {
  GpuAcquire = 1,
  GpuSeal,
  GpuQuarantine,
  GpuFreeze
} MONDRIAN_GPU_OPERATION;

typedef struct {
  UINT64 Revision;
  EFI_STATUS (EFIAPI *Transition)(
    MONDRIAN_GPU_OPERATION Operation, UINT32 Peripheral,
    CONST MONDRIAN_GPU_LEASE *Request, UINT32 *EchoTicket
    );
} MONDRIAN_GPU_OWNER;
