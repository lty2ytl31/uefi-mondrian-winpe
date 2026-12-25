// SPDX-License-Identifier: GPL-2.0-only
// GICv3 register layout: linux/include/linux/irqchip/arm-gic-v3.h.
// No publication to ACPI. Probe failures are separate from the RC0 transaction.
#define ITS_BASE 0x17140000U
#define ITS_ROW(I,...) UnicodeSPrint (Perf->ItsLine[I],sizeof (Perf->ItsLine[I]),__VA_ARGS__)
#define ITS_GET(A,V) do { Last = (A); if (!Probe (Last,&(V))) goto Failed; } while (0)

#if MONDRIAN_WIFI_MBI_PREFLIGHT
// GICv3 IHI 0069H, GICD_ISENABLER/ISPENDR/ISACTIVER[25], ICFGR[50:51].
// Read only. A zero bit may be security-filtered and never implies ownership.
STATIC VOID MbiPreflight (K60_ITS_READ Probe, UINT32 Typer)
{
  STATIC CONST UINT32 Addresses[] = {
    0x17100164U, 0x17100264U, 0x17100364U, 0x17100cc8U, 0x17100cccU
  };
  UINT32 Values[5];
  UINT64 Sample;

  if ((Typer & 31U) < 25 || !(Typer & BIT16)) {
    ITS_ROW (2,L"MBI SKIP M%u N%u",(Typer >> 16) & 1U, Typer & 31U);
    Perf->ItsLine[3][0] = 0;
    return;
  }
  for (UINT32 I = 0; I < ARRAY_SIZE (Addresses); ++I) {
    if (!Probe (Addresses[I], &Sample)) {
      ITS_ROW (2,L"MBI READ! %08x DONE%u/5", Addresses[I], I);
      Perf->ItsLine[3][0] = 0;
      return;
    }
    Values[I] = (UINT32)Sample;
  }
  // Samples are sequential. Split the observed activity mask low half first.
  UINT32 Busy = Values[0] | Values[1] | Values[2];
  ITS_ROW (2,L"MBI 800-831 EN:%08x PD:%08x AC:%08x",
           Values[0], Values[1], Values[2]);
  ITS_ROW (3,L"CFG 800:%08x 816:%08x BUSY:%04x/%04x",
           Values[3], Values[4], Busy & 0xffffU, Busy >> 16);
}
#endif

STATIC VOID ItsSnapshot (K60_ITS_READ Probe)
{
  UINT64 D, C, Id, Pid, T, V, Cb, W, R, C2;
  UINT32 Last, Types = 0, Valid = 0, DevSize = 0, Pages = 0;
  UINT32 P = 0, E = 0, Aff = 0, Num = 0, End = 0, Done = 0;
  UINT32 Row = 0;
  ITS_GET (0x17100004,D);
  ITS_ROW (0,L"GIC D%08x L%u M%u N%u", (UINT32)D,
           (UINT32)(D>>17)&1,(UINT32)(D>>16)&1,(UINT32)D&31);
  Row = 1;
  ITS_GET (ITS_BASE,C);
  ITS_ROW (0,L"GIC D%08x L%u M%u N%u ITS C%08x", (UINT32)D,
           (UINT32)(D>>17)&1,(UINT32)(D>>16)&1,(UINT32)D&31,(UINT32)C);
  ITS_GET (ITS_BASE+4,Id);
  ITS_GET (ITS_BASE+0xffe8,Pid);
  if ((C & 1) || ((Pid & 0xf0) != 0x30 && (Pid & 0xf0) != 0x40)) {
    ITS_ROW (1,L"ID %08x P%02x STOP %a",(UINT32)Id,(UINT32)Pid&255,
             (C & 1) ? "ACTIVE" : "PIDR2");
    return;
  }
  ITS_GET (ITS_BASE+8,T);
  ITS_ROW (1,L"ID %08x P%02x T%016lx D%u E%u",
           (UINT32)Id,(UINT32)Pid&255,T,1+((UINT32)(T>>13)&31),1+((UINT32)(T>>8)&31));
  Row = 2;
  for (UINT32 I = 0; I < 8; ++I) {
    ITS_GET (ITS_BASE+0x100+8*I,V);
    UINT32 Type = (UINT32)(V>>56)&7;
    Types = (Types<<4) | Type;
    Valid |= (UINT32)(V>>63) << I;
    Pages = (Pages<<2) | ((UINT32)(V>>8)&3);
    if (Type == 1) DevSize = 1+((UINT32)(V>>48)&31);
  }
  if (Valid) {
    ITS_ROW (2,L"B%08x V%02x STOP OWNED",Types,Valid);
    return;
  }
  ITS_GET (ITS_BASE+0x80,Cb);
  ITS_GET (ITS_BASE+0x88,W);
  ITS_GET (ITS_BASE+0x90,R);
  ITS_GET (ITS_BASE,C2);
  // Retain only offsets and flags. Never display table physical addresses.
  ITS_ROW (2,L"B%08x V%02x H%04x Z%u CB%u W%05x R%05x S%u",
           Types,Valid,Pages,DevSize,(UINT32)(Cb>>63),(UINT32)W&0xfffe0,
           (UINT32)R&0xfffe0,(UINT32)R&1);
  Row = 3;
  if (C2 & 1) {
    ITS_ROW (3,L"STOP ACTIVE C%08x",(UINT32)C2);
    return;
  }
  for (UINT32 I = 0; I < 8; ++I) {
    UINT32 Base = 0x17180000U+I*0x40000U;
    ITS_GET (Base+8,V);
    if ((V>>32) != I*0x100U) Aff |= 1U<<I;
    if (((V>>8)&0xffff) != I) Num |= 1U<<I;
    if (V & BIT4) End |= 1U<<I;
    if (V & BIT0) P |= 1U<<I;
    ITS_GET (Base,V);
    if (V & BIT0) E |= 1U<<I;
    Done |= 1U<<I;
  }
  ITS_ROW (3,L"RD P%02x E%02x A%02x N%02x L%02x Q%u%u CA%02x",
           P,E,Aff,Num,End,(UINT32)(C>>31),(UINT32)(C2>>31),
           (UINT32)(((Cb>>59)&7)<<5 | ((Cb>>53)&7)<<2 | ((Cb>>10)&3)));
#if MONDRIAN_WIFI_MBI_PREFLIGHT
  // Reuse only the two lower rows on a complete sweep. Keep original stops.
  MbiPreflight (Probe, (UINT32)D);
#endif
  return;
Failed:
  ITS_ROW (Row,L"GIC READ! %08x DONE%02x",Last,Done);
}
#undef ITS_ROW
#undef ITS_GET
#undef ITS_BASE
