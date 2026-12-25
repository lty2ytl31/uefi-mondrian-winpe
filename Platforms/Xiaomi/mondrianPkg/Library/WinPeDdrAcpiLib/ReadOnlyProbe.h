// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic profile only. No panel lease, command, interrupt or clock writes.
#include <Library/UefiLib.h>
typedef struct {
  UINT8 Header[36];
  UINT32 Id, Status, Hz, Freq, Dt[4], Clock[6], Reg[20];
  CHAR8 Arg[96];
} KPRB;
STATIC_ASSERT (sizeof(KPRB)==268, "KPRB ABI");
STATIC KPRB Probe = { .Header={'K','P','R','B',12,1,0,0,1,0,'Q','C','O','M','M',' ',
  'K','6','0','P','R','B','0','1',1,0,0,0,'K','6','0','P',1,0,0,0} };

STATIC UINT32
Observe (UINTN Address)
{
  return *(volatile CONST UINT32 *)Address;
}

STATIC UINT64
ProbeTicks (VOID)
{
  UINT64 T;
  __asm__ volatile ("isb\nmrs %0, cntpct_el0" : "=r"(T) :: "memory");
  return T;
}

STATIC UINT32
CapturePanel (KPRB *P)
{
  STATIC CONST UINT16 C[] = {0x9000,0x80a4,0x800c,0x8024,0x8028,0x8004};
  STATIC CONST UINT32 R[] = {
    0,4,16,0x94000,0x94004,0x94008,0x9403c,0x94110,0x9411c,0x942a8,
    0x36284,0x36288,0x3628c,0x36294,0x36298,0x362a4,0x362ac,0x362b0,0x36800,0x36804
  };
  if (!P->Id) return 1;
  // DISP_CC GDSCR power-on and branch halt indications. Never enable a clock.
  for (UINTN I=0; I<ARRAY_SIZE(C); ++I) {
    UINT32 V = P->Clock[I] = Observe (0xaf00000+C[I]);
    if (V==MAX_UINT32 || (I ? (V&0x80000001)!=1 : (V&0x80000001)!=0x80000000))
      return 2;
  }
  for (UINTN I=0; I<ARRAY_SIZE(R); ++I) {
    UINT32 V = P->Reg[I] = Observe (0xae00000+R[I]);
    if ((I==0 || I==3) && (!V || V==MAX_UINT32)) return 3;
  }
  if (!(P->Reg[10]&1) || !(P->Reg[4]&1)) return 4;
  UINT64 F;
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(F));
  if (F<1000000 || F>1000000000) return 5;
  P->Freq=(UINT32)F;
  UINT64 Start=ProbeTicks(), Prev=Start, Next=0;
  UINT32 Last=P->Reg[14]>>16, Line=P->Reg[17], N=0, Rate=0;
  BOOLEAN Moved=FALSE;
  // Bound by both timer and iterations. A stalled bus transaction cannot
  // be timed out by software on the CPU which issued it.
  for (UINTN I=0; I<400000; ++I) {
    UINT64 Now=ProbeTicks(), Elapsed=Now-Start;
    if (Elapsed>=F*120/1000) break;
    if (Elapsed<Next) continue;
    Next=Elapsed+F/20000;
    UINT32 Frame=Observe(0xae36298)>>16, L=Observe(0xae362b0);
    if (L==MAX_UINT32) return 3;
    Moved |= L!=Line;
    Line=L;
    if (Frame==Last) continue;
    if ((UINT16)(Frame-Last)!=1) return 7;
    Last=Frame;
    if (N) {
      UINT32 Us=(UINT32)(((Now-Prev)*1000000+F/2)/F);
      P->Dt[N-1]=Us;
      UINT32 H=Us>14000 ? 60 : Us>9700 ? 90 : 120;
      if (!Moved || Us*H<960000 || Us*H>1040000 || (Rate && H!=Rate)) return 8;
      Rate=H;
      if (N==4) { P->Hz=H; return 0; }
    }
    Prev=Now;
    Moved=FALSE;
    ++N;
  }
  return 6;
}

STATIC VOID
PublishProbe (CONST MONDRIAN_DDR_MAP *Map)
{
  EFI_ACPI_TABLE_PROTOCOL *A;
  UINTN Key;
  if (EFI_ERROR(gBS->LocateProtocol(&gEfiAcpiTableProtocolGuid,NULL,(VOID **)&A))) return;
  if (Map->Result==DdrFull) {
    Probe.Id=Map->PanelHint;
    CopyMem(Probe.Arg,Map->PanelArg,sizeof(Probe.Arg)-1);
  }
  Probe.Status=CapturePanel(&Probe);
  Probe.Header[9]=CalculateCheckSum8((UINT8 *)&Probe,sizeof(Probe));
  if (EFI_ERROR(A->InstallAcpiTable(A,&Probe,sizeof(Probe),&Key))) Probe.Status=9;
}

#include <Protocol/GraphicsOutput.h>
#include <Library/PrintLib.h>
#include <Library/CacheMaintenanceLib.h>
#include "ProbeFont.h"

typedef struct {
  UINT32 *Base;
  UINTN Pitch;
  UINTN Y;
} PROBE_CANVAS;

STATIC VOID
ProbeText (PROBE_CANVAS *D, CONST CHAR8 *S, UINTN Scale, UINT32 Color)
{
  UINTN X=72;
  while (*S) {
    if (X+5*Scale>1368) { X=72; D->Y+=100; }
    if (D->Y+7*Scale>3200) return;
    UINT8 Ch=(UINT8)*S++;
    CONST UINT8 *G=Glyphs[(Ch>=32 && Ch<=126 ? Ch : '?')-32];
    for (UINTN J=0; J<7; ++J)
      for (UINTN K=0; K<Scale; ++K) {
        UINT32 *Row=D->Base+(D->Y+J*Scale+K)*D->Pitch+X;
        for (UINTN I=0; I<5; ++I)
          if (G[I] & (1u<<J))
            for (UINTN L=0; L<Scale; ++L) Row[I*Scale+L]=Color;
      }
    X+=Scale==5 ? 34 : 7*Scale;
  }
  D->Y+=100;
}

STATIC BOOLEAN
ProbeScreen (KPRB *P, EFI_STATUS Watchdog)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *G=NULL;
  if (EFI_ERROR(gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid,NULL,(VOID **)&G)) ||
      !G || !G->Mode || !G->Mode->Info || G->Mode->SizeOfInfo<sizeof(*G->Mode->Info)) return FALSE;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *M=G->Mode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *I=M->Info;
  UINTN Pitch=I->PixelsPerScanLine, Bytes=Pitch*3200*4;
  if (I->HorizontalResolution!=1440 || I->VerticalResolution!=3200 || Pitch<1440 ||
      I->PixelFormat!=PixelBlueGreenRedReserved8BitPerColor ||
      M->FrameBufferBase!=0xb8000000 || Bytes>0x2b00000 || Bytes>M->FrameBufferSize) return FALSE;
  PROBE_CANVAS D={(UINT32 *)(UINTN)M->FrameBufferBase,Pitch,185};
  CONST UINT32 Cyan=0x004fffe9, White=0x00ffffff;
  CHAR8 S[128];
  for (UINTN Y=0; Y<3200; ++Y) SetMem32(D.Base+Y*Pitch,1440*4,0x00101828);
  ProbeText(&D,"K60 READ ONLY PROBE",9,White);
  D.Y+=60;
  AsciiSPrint(S,sizeof(S),"ID %06x  ST %u  TE %u Hz",P->Id,P->Status,P->Hz);
  ProbeText(&D,S,7,Cyan);
  D.Y+=75;
  AsciiSPrint(S,sizeof(S),"Arg: %a",P->Arg);
  ProbeText(&D,S,5,White);
  D.Y+=60;
  for (UINTN N=0; N<6; N+=3) {
    AsciiSPrint(S,sizeof(S),"CLK%u-%u  %08x %08x %08x",(UINT32)N,(UINT32)N+2,
                P->Clock[N],P->Clock[N+1],P->Clock[N+2]);
    ProbeText(&D,S,5,White);
  }
  D.Y+=60;
  AsciiSPrint(S,sizeof(S),"FRQ  %u Hz",P->Freq);
  ProbeText(&D,S,6,Cyan);
  AsciiSPrint(S,sizeof(S),"us   %u %u %u %u",P->Dt[0],P->Dt[1],P->Dt[2],P->Dt[3]);
  ProbeText(&D,S,5,White);
  D.Y+=80;
  for (UINTN N=0; N<20; N+=3) {
    UINTN Used=0;
    for (UINTN J=N; J<20 && J<N+3; ++J)
      Used+=AsciiSPrint(S+Used,sizeof(S)-Used,"R%02u %08x ",(UINT32)J,P->Reg[J]);
    if (!Used) return FALSE;
    S[Used-1]=0;
    ProbeText(&D,S,5,N%2 ? White : Cyan);
    D.Y+=25;
  }
  if (EFI_ERROR(Watchdog)) ProbeText(&D,"WATCHDOG ERROR",5,White);
  D.Y=2860;
  ProbeText(&D,"HOLDING ON UEFI PROBE SCREEN",6,Cyan);
  WriteBackDataCacheRange(D.Base,Bytes);
  return TRUE;
}

VOID
__attribute__((noinline,noreturn))
ShowPanelProbe (VOID)
{
  KPRB *P=&Probe;
  UINT32 *R=P->Reg, *C=P->Clock;
  // Probe builds must not fall through to Boot Manager even if output fails.
  EFI_STATUS Watchdog=gBS->SetWatchdogTimer(0,0,0,NULL);
  if (!ProbeScreen(P,Watchdog) && gST->ConOut) {
    Print(L"\r\nK60 READ ONLY   ID %06x   ST %u   TE %u Hz\r\nArg: %a\r\n"
          L"Clock: %08x %08x %08x %08x %08x %08x\r\n"
          L"CNTFRQ %u   us %u %u %u %u\r\nMDSS %08x  DSI %08x CTRL %08x\r\n"
          L"TE %08x CFG %08x HEIGHT %08x\r\n",
          P->Id,P->Status,P->Hz,P->Arg,C[0],C[1],C[2],C[3],C[4],C[5],
          P->Freq,P->Dt[0],P->Dt[1],P->Dt[2],P->Dt[3],
          R[0],R[3],R[4],R[10],R[11],R[12]);
    for (UINTN I=0; I<20; I+=4)
      Print(L"R%02u  %08x  %08x  %08x  %08x\r\n", (UINT32)I,R[I],R[I+1],R[I+2],R[I+3]);
    if (EFI_ERROR(Watchdog)) Print(L"Watchdog: %r\r\n",Watchdog);
    Print(L"HOLDING ON UEFI PROBE SCREEN\r\n");
  }
  for (;;) __asm__ volatile ("wfi" ::: "memory");
}
