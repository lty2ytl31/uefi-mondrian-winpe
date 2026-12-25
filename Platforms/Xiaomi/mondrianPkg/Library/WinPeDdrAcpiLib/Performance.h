// SPDX-License-Identifier: BSD-2-Clause-Patent
// BDS-only KPRF v2. One guarded INTF1 cadence update; no clock votes or IRQ acks.
// Linux drivers/cpufreq/qcom-cpufreq-hw.c:135-176,242-287,415-425.
// mondrian-stock.dts:807-819; sde_hw_intf.c:82-93,686-709,800-808.
#include <Library/K60Perf.h>
#include <Library/PrintLib.h>
#include <Protocol/GraphicsOutput.h>

typedef struct {
  UINT32 Enable, Index, State, Rows, CurrentKHz, RequestKHz, MaxKHz, Below;
  UINT32 Lut[40];
} CPU_SAMPLE;

typedef struct {
  UINT32 Changes, LastTick, Delta[4], PeriodUs, Hz;
} PERIOD;

typedef struct {
  UINT32 Clock[6], Version, Enable, Ar, Vsync, Height;
  UINT32 Rd, Wr, Intf, EndRd, EndWr, EndIntf, ElapsedUs, Samples, Status;
  PERIOD Ptr, Out;
} SCAN_SAMPLE;

typedef struct {
  UINT32 Bytes, Ticks, MBps;
} SPEED;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT32 Panel, Freq, Flags;
  CPU_SAMPLE Cpu[3];
  SCAN_SAMPLE Scan;
  SPEED Ddr, Fb;
  // Preserve the v1 prefix. MAX_UINT32 denotes an unavailable register.
  UINT32 ArBefore, ArReadback, ArFinal, ArAction, PriorRdHz;
} PERF_TABLE;
STATIC_ASSERT (OFFSET_OF (PERF_TABLE, ArBefore) == 792, "KPRF v1 prefix");
STATIC_ASSERT (sizeof (PERF_TABLE) == 812, "KPRF v2 layout");
enum { ArNone, ArSkipped, ArGuardFailed, ArReadFailed, ArMismatch, ArVerified };

STATIC DDR_HANDOFF UINT64 PerfTicks (VOID)
{
  UINT64 T;
  __asm__ volatile ("isb\nmrs %0,cntpct_el0" : "=r"(T) :: "memory");
  return T;
}

STATIC DDR_HANDOFF VOID ReadDomain (K60_PERF *P, UINT32 D, CPU_SAMPLE *C)
{
  if (D >= 3) return;
  UINTN Base = 0x17d91000 + D * 4096;
  C->Enable = P->Read (Base);
  if (!(C->Enable & 1) || C->Enable == MAX_UINT32) return;
  C->Index = P->Read (Base + 0x320);
  C->State = P->Read (Base + 0x20);
  if (C->Index >= 40 || !(C->State & 255) || C->State == MAX_UINT32) return;
  UINT32 Prev = 0, Req = 0;
  for (UINT32 I = 0; I < 40; I++) {
    UINT32 Row = P->Read (Base + 0x100 + I * 4);
    C->Lut[I] = Row;
    if (!Row || Row == MAX_UINT32) return;
    // Source zero selects the nominal alternate (GCC_GPLL0 / 2).
    UINT32 F = (Row >> 30) ? (Row & 255) * 19200 : 300000;
    if (!F || F > 3500000 || F < Prev) return;
    if (F == Prev) break;
    if (I == C->Index) Req = F;
    C->Rows++;
    Prev = F;
  }
  UINT32 Cur = (C->State & 255) * 19200;
  if (!Req || C->Rows < 2 || Cur > Prev + 19200 ||
      P->Read (Base + 0x320) != C->Index || P->Read (Base + 0x20) != C->State) return;
  C->CurrentKHz = Cur;
  C->MaxKHz = Prev;
  C->RequestKHz = Req;
  C->Below = Cur + 19200 < Req; // observed difference, not a thermal diagnosis
}

// Require four consecutive single-frame steps and a consistent period.
// A jump, frozen counter or a sampling gap must not be decoded as 60 Hz.
STATIC VOID RecordStep (PERIOD *P, UINT32 Step, UINT32 Tick)
{
  if (!Step || P->Hz) return;
  if (Step != 1 || Tick <= P->LastTick) {
    P->Changes = 0;
    return;
  }
  if (P->Changes) {
    UINT32 Dt = ((Tick - P->LastTick) * 10 + 96) / 192;
    if (Dt < 4000 || Dt > 100000 ||
        (P->Changes > 1 && (Dt * 10 < P->Delta[0] * 9 || Dt * 10 > P->Delta[0] * 11)))
      P->Changes = 0;
    else P->Delta[P->Changes - 1] = Dt;
  }
  P->LastTick = Tick;
  if (++P->Changes == 5) {
    P->PeriodUs = (P->Delta[0] + P->Delta[1] + P->Delta[2] + P->Delta[3] + 2) / 4;
    P->Hz = (1000000 + P->PeriodUs / 2) / P->PeriodUs;
  }
}

STATIC DDR_HANDOFF VOID FrameTrace (K60_PERF *P, UINT32 Hint, SCAN_SAMPLE *S, BOOLEAN Preflight)
{
  STATIC CONST UINT16 Off[] = K60_DISP_CC_OFFSETS;
  S->Ar = MAX_UINT32;
  S->Status = 1;
  if (Hint != 0x42020a) return;
  S->Status = 2;
  for (UINTN I = 0; I < ARRAY_SIZE (Off); I++) {
    UINT32 V = S->Clock[I] = P->Read (0xaf00000 + Off[I]);
    if (V == MAX_UINT32 || (V & 0x80000001) != (I ? 1U : 0x80000000U)) return;
  }
  S->Status = 3;
  S->Version = P->Read (0xae00000);
  if (S->Version != 0x80050000) return;
  S->Enable = P->Read (0xae36284);
  if (!(S->Enable & 1) || S->Enable == MAX_UINT32) return;
  S->Status = 4;
  S->Ar = P->Read (K60_AR_REG);
  S->Vsync = P->Read (0xae36288);
  S->Height = P->Read (0xae3628c);
  if (S->Ar == MAX_UINT32 || S->Vsync == MAX_UINT32 || !(S->Vsync & 0x7ffff) ||
      !S->Height || S->Height > 65535) return;
  S->Rd = S->EndRd = P->Read (0xae36298);
  S->Wr = S->EndWr = P->Read (0xae362b0);
  S->Intf = S->EndIntf = P->Read (0xae360ac);
  if (S->Rd == MAX_UINT32 || S->Wr == MAX_UINT32 || S->Intf == MAX_UINT32) return;
  UINT64 Start = PerfTicks ();
  S->Status = 5;
  for (UINT32 I = 0; I < 4000; ++I) {
    // Timer plus iteration bound. Do not stall on the same timer in a tight wait.
    UINT64 Tick = PerfTicks () - Start;
    if (Tick >= 7680000) break;
    UINT32 R = P->Read (0xae36298);
    UINT32 W = P->Read (0xae362b0);
    UINT32 F = P->Read (0xae360ac);
    if (R == MAX_UINT32 || W == MAX_UINT32 || F == MAX_UINT32) {
      S->Status = 6;
      S->Ptr.Hz = S->Out.Hz = 0;
      return;
    }
    RecordStep (&S->Ptr, (UINT16)((R >> 16) - (S->EndRd >> 16)), (UINT32)Tick);
    RecordStep (&S->Out, F - S->EndIntf, (UINT32)Tick);
    S->EndRd = R;
    S->EndWr = W;
    S->EndIntf = F;
    S->ElapsedUs = (UINT32)(Tick * 10 / 192);
    S->Samples++;
    if (S->Ptr.Hz && (S->Out.Hz || (Preflight && K60_AR_ELIGIBLE (S->Ar)))) break;
    // Keep the wait bounded even if CNT stops. Leave interrupts enabled.
    UINTN Spins;
    for (Spins = 0; Spins < 20000; Spins++) {
      if (PerfTicks () - Start - Tick >= 1920) break;
    }
    if (Spins == 20000) break;
  }
  if (S->Ptr.Hz || S->Out.Hz) S->Status = 0;
  if (S->Ptr.Hz && S->Out.Hz &&
      (S->Ptr.Hz + 2 < S->Out.Hz || S->Out.Hz + 2 < S->Ptr.Hz)) S->Status = 8;
}

// LineageOS SM8450 display modules 3b30ba7, sde_hw_intf.c:675-709 and
// sde_encoder_phys_cmd.c:95-114,1794-1919,1938-1945. The encoder skips
// ON->ON updates. The one-store live update below is a board experiment,
// not a proven latch sequence. Never clear enable, trigger CTL or retry.
STATIC DDR_HANDOFF VOID CheckCadence (K60_PERF *P, PERF_TABLE *T)
{
  SCAN_SAMPLE *S = &T->Scan;
  FrameTrace (P, T->Panel, S, TRUE);
  T->ArBefore = S->Ar;
  if (!K60_AR_ELIGIBLE (S->Ar)) {
    T->ArFinal = S->Ar;
    return;
  }
  T->PriorRdHz = S->Ptr.Hz;
  T->ArAction = ArSkipped;
  if (S->Status != 0 || S->Enable != 1 || S->Vsync != 0x180064 ||
      S->Height != 0xfff0 || S->Ptr.Hz < 58 || S->Ptr.Hz > 62 || !P->EveryFrame)
    return;

  // The provider checks the write translation, live version, TE configuration
  // and exact initial word again immediately before the single store.
  if (!P->EveryFrame (T->Panel, S->Ar, S->Ptr.Hz)) {
    T->ArAction = ArGuardFailed;
    S->Status = 9;
    return;
  }
  T->ArReadback = P->Read (K60_AR_REG);
  if (T->ArReadback != K60_AR_ONE) {
    T->ArAction = T->ArReadback == MAX_UINT32 ? ArReadFailed : ArMismatch;
    S->Status = 10;
    return;
  }
  // Start with entirely fresh counters. Never synthesize IF from RD or AR.
  ZeroMem (S, sizeof (*S));
  FrameTrace (P, T->Panel, S, FALSE);
  if (S->Status == 0 || S->Status == 5 || S->Status == 8)
    T->ArFinal = P->Read (K60_AR_REG);
  if (S->Ar != K60_AR_ONE || T->ArFinal != K60_AR_ONE) {
    T->ArAction = S->Ar == MAX_UINT32 || T->ArFinal == MAX_UINT32 ? ArReadFailed : ArMismatch;
    if (S->Status == 0 || S->Status == 5 || S->Status == 8) S->Status = 11;
    return;
  }
  T->ArAction = ArVerified;
  if (!S->Status && (!S->Ptr.Hz || !S->Out.Hz)) S->Status = 12;
}

// Report decimal MB/s of copied payload, not doubled read+write traffic.
// Timed, single-pass 64 KiB pieces. For the GOP write back the very same
// pixels; exclude readback from elapsed ticks and never use padding as scratch.
STATIC DDR_HANDOFF VOID TransferRate (SPEED *M, UINT8 *Dst, UINT8 *Src, BOOLEAN Fb)
{
  CONST UINT32 N = 65536;
  UINT64 Start = PerfTicks ();
  for (UINTN I = 0; I < (Fb ? 16U : 128U); I++) {
    EFI_TPL Old = TPL_APPLICATION;
    if (Fb) {
      Old = gBS->RaiseTPL (TPL_NOTIFY);
      CopyMem (Src, Dst, N);
    }
    __asm__ volatile ("dsb sy" ::: "memory");
    UINT64 T = PerfTicks ();
    CopyMem (Dst, Src, N);
    __asm__ volatile ("dsb sy" ::: "memory");
    UINT64 End = PerfTicks (), Dt = End - T;
    if (Fb) gBS->RestoreTPL (Old);
    if (!Dt || Dt > 1920000) return;
    M->Bytes += N;
    M->Ticks += (UINT32)Dt;
    if (End - Start >= 384000) break;
    Dst += N;
    if (!Fb) Src += N;
  }
  M->MBps = (UINT32)(((UINT64)M->Bytes * 192 + M->Ticks * 5ULL) / (M->Ticks * 10ULL));
}

STATIC DDR_HANDOFF VOID MeasureMemory (PERF_TABLE *T)
{
  EFI_PHYSICAL_ADDRESS Addr = 0;
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;
  if (EFI_ERROR (gBS->AllocatePages (AllocateAnyPages, EfiBootServicesData, 4096, &Addr))) return;
  UINT8 *Scratch = (UINT8 *)(UINTN)Addr;
  SetMem (Scratch, SIZE_8MB, 0x5a);
  // The counter is sampled without an EFI stall. Never access storage or
  // modify the cacheability of the live scanout region.
  TransferRate (&T->Ddr, Scratch + SIZE_8MB, Scratch, FALSE);
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) &&
      Gop && Gop->Mode && Gop->Mode->Info) {
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *M = Gop->Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *I = M->Info;
    if (M->FrameBufferBase == MONDRIAN_SPLASH && M->FrameBufferSize == 1440*3200*4 &&
        I->PixelFormat == PixelBlueGreenRedReserved8BitPerColor &&
        I->HorizontalResolution == 1440 && I->VerticalResolution == 3200 &&
        I->PixelsPerScanLine == 1440) {
      TransferRate (&T->Fb, (UINT8 *)(UINTN)MONDRIAN_SPLASH, Scratch, TRUE);
      ZeroMem (Scratch, 65536);
    }
  }
  gBS->FreePages (Addr, 4096);
}

STATIC CHAR16 *Metric (CHAR16 *S, UINT32 V)
{
  if (!V) return L"N/A";
  UnicodeSPrint (S, 24, L"%u", V);
  return S;
}

STATIC DDR_HANDOFF VOID PerfLines (K60_PERF *P, CONST PERF_TABLE *T)
{
  CHAR16 C[3][16], A[12], B[12];
  for (UINTN I = 0; I < 3; I++) {
    CONST CPU_SAMPLE *D = T->Cpu + I;
    if (D->CurrentKHz && D->MaxKHz)
      UnicodeSPrint (C[I], sizeof (C[I]), L"%u/%u%s",
                     (D->CurrentKHz + 500)/1000, (D->MaxKHz + 500)/1000, D->Below ? L"*" : L"");
    else UnicodeSPrint (C[I], sizeof (C[I]), L"N/A");
  }
  UnicodeSPrint (P->Lines[0], sizeof (P->Lines[0]), L"MHz 0-3:%s 4-6:%s 7:%s", C[0], C[1], C[2]);
  UnicodeSPrint (P->Lines[1], sizeof (P->Lines[1]), L"DDR %s  FB %s MB/s", Metric (A,T->Ddr.MBps), Metric (B,T->Fb.MBps));
  CONST SCAN_SAMPLE *S = &T->Scan;
  CHAR16 Ar[16];
  if (S->Status == 0 || S->Status == 5 || S->Status == 8 || S->Status == 12)
    UnicodeSPrint (Ar, sizeof (Ar), L"%s/%u", S->Ar & BIT31 ? L"ON" : L"OFF", S->Ar & 65535);
  else UnicodeSPrint (Ar, sizeof (Ar), L"N/A");
  UnicodeSPrint (P->Lines[2], sizeof (P->Lines[2]), L"MDSS AR:%s RD:%s IF:%s Hz S%u",
                 Ar, Metric (A,S->Ptr.Hz), Metric (B,S->Out.Hz), S->Status);
}

STATIC DDR_HANDOFF VOID CollectPerf (K60_PERF *P, UINT32 Hint, BOOLEAN Full)
{
  PERF_TABLE T = { .Header = {
    .Signature = SIGNATURE_32 ('K','P','R','F'), .Length = sizeof (T), .Revision = 2,
    .OemId = {'Q','C','O','M','M',' '}, .OemTableId = SIGNATURE_64 ('K','6','0','P','E','R','F',' '),
    .OemRevision = 1, .CreatorId = SIGNATURE_32 ('K','6','0','P'), .CreatorRevision = 1
  }};
  T.ArBefore = T.ArReadback = T.ArFinal = MAX_UINT32;
  T.Panel = Hint;
  T.Flags = Full;
  T.Scan.Status = 7;
  UINT64 Hz;
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(Hz));
  T.Freq = (UINT32)Hz;
  if (Full && P->Read && Hz == 19200000) {
    for (UINT32 D = 0; D < 3; D++) ReadDomain (P, D, &T.Cpu[D]);
    CheckCadence (P, &T);
    MeasureMemory (&T);
  }
  P->EveryFrame = NULL; // no later write entry in the menu protocol
  PerfLines (P, &T);
  T.Header.Checksum = CalculateCheckSum8 ((UINT8 *)&T, sizeof (T));
  EFI_ACPI_TABLE_PROTOCOL *Acpi = NULL;
  UINTN Key;
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi)) &&
      Acpi && !EFI_ERROR (Acpi->InstallAcpiTable (Acpi, &T, sizeof (T), &Key))) return;
  StrCatS (P->Lines[1], 56, L"  ACPI N/A");
}

DDR_HANDOFF VOID MondrianPerformance (VOID)
{
  K60_PERF *P = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&mK60PerfGuid, NULL, (VOID **)&P)) || !P || P->Lines[0][0]) return;
  EFI_HOB_GUID_TYPE *H = GetFirstGuidHob (&gMondrianDdrMapHobGuid);
  MONDRIAN_DDR_MAP *Map = H && GET_GUID_HOB_DATA_SIZE (H) >= sizeof (*Map) ? GET_GUID_HOB_DATA (H) : NULL;
  CollectPerf (P, Map ? Map->PanelHint : 0, Map && Map->Result == DdrFull);
}
