// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include after MondrianGpuLease.h and BaseMemoryLib. Single trusted
// instance per cold boot. Backend and Expected must be private, immutable
// firmware data. Never install this adapter without a verified backend.
typedef enum {
  PinProducers = 1, HoldReset, DrainFabric, CommitCold, Isolate, VerifyPinned
} K60_ACTION;

typedef struct {
  UINT64 Epoch;
  UINT32 Ticket;
  UINT32 Action;
  UINT64 Fence;
  // Private secure reservation identity, never a PAS state or lock bit.
  UINT64 Reservation;
  // Zero until the backend independently confirms downstream completion.
  UINT64 CompletedFence;
} K60_RECEIPT;

// Pin consumes the secure ticket and excludes competing PAS13 and TCS3
// owners through EBS. HoldReset supplies a fresh fabric fence, Drain
// waits for downstream completion of that fence while still frozen.
// Commit transfers the pinned reservation without opening a release gap.
// VerifyPinned must query live secure ownership after commit, including
// the same completed fabric fence. Never synthesize it from CommitCold,
// a PAS state change, an assignment result or cached request fields.
// Isolate is idempotent even after a partial Pin or completed Commit.
typedef EFI_STATUS (EFIAPI *K60_BACKEND)(
  K60_ACTION, CONST MONDRIAN_GPU_LEASE *, UINT64, UINT64, K60_RECEIPT *);

STATIC struct {
  UINT32 Busy;
  UINT32 Stage;
  UINT64 Epoch;
  UINT64 Fence;
  UINT64 Reservation;
  MONDRIAN_GPU_LEASE Expected;
  K60_BACKEND Run;
} Resident;

STATIC BOOLEAN
ResidentStep (K60_ACTION Action)
{
  K60_RECEIPT Reply = {0};
  MONDRIAN_GPU_LEASE Local = Resident.Expected;
  if (Resident.Run (Action, &Local, Resident.Epoch, Resident.Fence,
                    &Reply) != EFI_SUCCESS ||
      CompareMem (&Local, &Resident.Expected, sizeof Local) ||
      Reply.Epoch != Resident.Epoch || Reply.Ticket != Local.Ticket ||
      Reply.Action != (UINT32)Action) {
    return FALSE;
  }
  // Isolate must be possible after a lost Pin reply. The backend
  // identifies the transaction by epoch and ticket even in that case.
  if (Action == Isolate) {
    return Reply.Fence == Resident.Fence &&
           (!Resident.Reservation || Reply.Reservation == Resident.Reservation);
  }
  if (!Reply.Reservation || Reply.Reservation == ~(UINT64)0 ||
      (Action != PinProducers && Reply.Reservation != Resident.Reservation)) {
    return FALSE;
  }
  if (Action == DrainFabric || Action == CommitCold || Action == VerifyPinned) {
    if (!Resident.Fence || Reply.CompletedFence != Resident.Fence) {
      return FALSE;
    }
  } else if (Reply.CompletedFence) {
    return FALSE;
  }
  if (Action == PinProducers && !Reply.Fence) {
    Resident.Reservation = Reply.Reservation;
  }
  if (Action == HoldReset) {
    if (!Reply.Fence || Reply.Fence == ~(UINT64)0) {
      return FALSE;
    }
    Resident.Fence = Reply.Fence;
  }
  return Reply.Fence == Resident.Fence;
}

STATIC EFI_STATUS EFIAPI
ResidentTransition (MONDRIAN_GPU_OPERATION Op, UINT32 Peripheral,
                    CONST MONDRIAN_GPU_LEASE *Request, UINT32 *Echo)
{
  EFI_STATUS Status = EFI_ACCESS_DENIED;
  if (!Echo || !Request || Peripheral != 13) {
    return Status;
  }
  *Echo = 0;
  if (__atomic_exchange_n (&Resident.Busy, 1, __ATOMIC_ACQUIRE)) {
    return Status;
  }
  if (!Resident.Run || !Resident.Epoch || Resident.Epoch == ~(UINT64)0 ||
      !Resident.Expected.Ticket || Resident.Expected.Ticket == ~(UINT32)0 ||
      CompareMem (Request, &Resident.Expected, sizeof *Request)) {
    goto Done;
  }
  if (Op == GpuQuarantine) {
    Resident.Stage = GpuQuarantine;
    if (!ResidentStep (Isolate)) {
      goto Done;
    }
  } else if (Op == GpuAcquire && !Resident.Stage) {
    if (!ResidentStep (PinProducers)) {
      goto Failed;
    }
    Resident.Stage = GpuAcquire;
  } else if (Op == GpuFreeze && Resident.Stage == GpuAcquire) {
    if (!ResidentStep (HoldReset)) {
      goto Failed;
    }
    Resident.Stage = GpuFreeze;
  } else if (Op == GpuSeal && Resident.Stage == GpuFreeze) {
    if (!ResidentStep (DrainFabric) || !ResidentStep (CommitCold) ||
        !ResidentStep (VerifyPinned)) {
      goto Failed;
    }
    Resident.Stage = GpuSeal;
  } else {
    goto Done;
  }
  *Echo = Resident.Expected.Ticket;
  Status = EFI_SUCCESS;
  goto Done;
Failed:
  Resident.Stage = GpuQuarantine;
  (VOID)ResidentStep (Isolate);
Done:
  __atomic_store_n (&Resident.Busy, 0, __ATOMIC_RELEASE);
  return Status;
}

STATIC MONDRIAN_GPU_OWNER ResidentOwner = { 2, ResidentTransition };
