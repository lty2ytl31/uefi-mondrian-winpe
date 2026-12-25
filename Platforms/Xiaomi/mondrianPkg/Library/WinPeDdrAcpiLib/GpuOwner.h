// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only Qualcomm PIL capability probes, never INIT/AUTH/SHUTDOWN.
// Match the Windows SCM64 convention, including x6 on continuation.
STATIC BOOLEAN
GpuQuery (UINT64 Function, UINT64 Argument)
{
  UINT64 Cookie = 0;
  for (UINTN I = 0; I < 64; ++I) {
    register UINT64 A0 __asm__("x0") = Function;
    register UINT64 A1 __asm__("x1") = 1;
    register UINT64 A2 __asm__("x2") = Argument;
    register UINT64 A6 __asm__("x6") = Cookie;
    __asm__ volatile (
      "mov x3,xzr\nmov x4,xzr\nmov x5,xzr\nmov x7,xzr\ndsb sy\nsmc #0\nisb"
      : "+r"(A0), "+r"(A1), "+r"(A2), "+r"(A6)
      : : "x3","x4","x5","x7","x8","x9","x10","x11","x12","x13",
          "x14","x15","x16","x17","cc","memory");
    if (A0 != 1) {
      return A0 == 0 && A1 == 1;
    }
    Function = 1;
    Cookie = A6;
  }
  return FALSE;
}

STATIC BOOLEAN
GpuPasSupported (VOID)
{
  CONST UINT8 Cmd[] = { 1, 2, 5, 6, 7 };
  for (UINTN I = 0; I < sizeof (Cmd); ++I) {
    if (!GpuQuery (0x42000601, 0x02000200 | Cmd[I])) {
      return FALSE;
    }
  }
  return GpuQuery (0x42000207, 13);
}

STATIC BOOLEAN
GpuBits (UINTN Address, UINT32 Bits)
{
  UINT32 V = *(volatile UINT32 *)Address;
  return V != MAX_UINT32 && (V & Bits) == Bits;
}

// LineageOS sm8450 490755f, adreno_gen7_gmu.c:2567-2586.
// Use only after the owner has stopped the producers. Leave the halt
// asserted for GpuFreeze. Never resume a stalled SMMU fault here.
#define K60_GBIF_REQ (*(volatile UINT32 *)(UINTN)0x03D0F114)
#define K60_GBIF_ACK (*(volatile UINT32 *)(UINTN)0x03D0F118)

STATIC BOOLEAN
GpuHaltStep (UINT32 Mask)
{
  K60_GBIF_REQ = Mask;
  MemoryFence ();
  for (UINTN I = 0; I < 10000; I++) {
    UINT32 Ack = K60_GBIF_ACK;
    if (Ack == MAX_UINT32 || K60_GBIF_REQ != Mask) {
      return FALSE;
    }
    if ((Ack & 3) == Mask) {
      MemoryFence ();
      return TRUE;
    }
  }
  return FALSE;
}

STATIC BOOLEAN
GpuHalt (VOID)
{
  if (K60_GBIF_REQ || (K60_GBIF_ACK & 3) ||
      (*(volatile UINT32 *)(UINTN)0x03DE9000 & BIT16) ||
      (*(volatile UINT32 *)(UINTN)0x03DED000 & BIT16) ||
      (*(volatile UINT32 *)(UINTN)0x03DE9020 & 2) ||
      (*(volatile UINT32 *)(UINTN)0x03DED020 & 2)) {
    return FALSE;
  }
  return GpuHaltStep (1) && GpuHaltStep (2);
}

STATIC BOOLEAN
GpuFrozen (VOID)
{
  MemoryFence ();
  return *(volatile UINT32 *)(UINTN)0x03D7E000 == 1 &&
         GpuBits (0x03D99058, 1) && GpuBits (0x03D99358, 1) &&
         GpuBits (0x03D9958C, 1) && K60_GBIF_REQ == 2 &&
         (K60_GBIF_ACK & 3) == 2 &&
         GpuBits (0x03DE9000, BIT16) && GpuBits (0x03DE9020, 2) &&
         GpuBits (0x03DED000, BIT16) && GpuBits (0x03DED020, 2);
}

// V500 outstanding bitmap. Only touch an idle, already halted TBU.
// Require a fresh valid edge, restore the tracer and confirm rearm.
STATIC BOOLEAN
GpuSnapshot (UINTN Base)
{
  volatile UINT64 *Ctrl = (volatile UINT64 *)(Base+0x130);
  volatile UINT64 *Valid = (volatile UINT64 *)(Base+0x178);
  volatile UINT64 *Bits = (volatile UINT64 *)(Base+0x138);
  UINT64 Initial = *Ctrl;
  BOOLEAN Empty = FALSE;
  if ((Initial & 0x480C0) || (*Valid & 1)) {
    return FALSE;
  }
  *Ctrl = Initial | BIT7;
  MemoryFence ();
  *Ctrl = Initial | BIT18;
  MemoryFence ();
  for (UINTN I = 0; I < 10000; ++I) {
    UINT64 S = *Valid;
    if (S & 1) {
      MemoryFence ();
      Empty = S != MAX_UINT64 && *Bits == 0 && *Valid == S;
      break;
    }
  }
  *Ctrl = Initial;
  MemoryFence ();
  return Empty && *Ctrl == Initial && !(*Valid & 1);
}

STATIC BOOLEAN
GpuTcsIdle (VOID)
{
  volatile UINT32 *R = (volatile UINT32 *)(UINTN)0x17A20000;
  UINT32 Rev = (R[0] >> 8) & 65535;
  UINT32 Cap = R[3];
  if ((Rev != 0x207 && (Rev >> 8) != 3) || ((Cap >> 12) & 63) < 8 ||
      (Cap >> 27) < 3 || (Cap >> 27) > 16 ||
      ((R[0xD00/4] | R[0xD04/4]) & BIT3)) {
    return FALSE;
  }
  R += (0x14E0 + (Rev == 0x207 ? 16 : 32))/4;
  return !R[0] && !(R[1] & ~BIT16) && R[2] == 1 && !R[3];
}

// Windows requires CM3 reset and GX off. Leaving a debug halt set
// would wedge the first packet even after a successful empty capture.
STATIC BOOLEAN
GpuCold (VOID)
{
  CONST UINTN Tbu[] = { 0x03DE9000, 0x03DED000 };
  MemoryFence ();
  for (UINTN I = 0; I < 2; ++I) {
    if ((*(volatile UINT32 *)Tbu[I] & BIT16) ||
        (*(volatile UINT32 *)(Tbu[I]+0x20) & 2) ||
        (*(volatile UINT64 *)(Tbu[I]+0x178) & 1)) {
      return FALSE;
    }
  }
  return *(volatile UINT32 *)(UINTN)0x03D7E000 == 1 &&
         GpuBits (0x03D7E340, 1) &&
         !(*(volatile UINT32 *)(UINTN)0x03D99058 & 1) &&
         !(*(volatile UINT32 *)(UINTN)0x03D99358 & 1) &&
         !(*(volatile UINT32 *)(UINTN)0x03D9958C & 1) &&
         !K60_GBIF_REQ && !(K60_GBIF_ACK & 3);
}

STATIC BOOLEAN
GpuTransfer (MONDRIAN_GPU_OWNER *Owner, MONDRIAN_GPU_OPERATION Op,
             CONST MONDRIAN_GPU_LEASE *Grant)
{
  MONDRIAN_GPU_LEASE Copy = *Grant;
  UINT32 Echo = 0;
  return Owner->Transition (Op, 13, &Copy, &Echo) == EFI_SUCCESS &&
         Echo == Grant->Ticket && !CompareMem (&Copy, Grant, sizeof (Copy));
}
