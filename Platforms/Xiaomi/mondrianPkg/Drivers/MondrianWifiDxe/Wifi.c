// SPDX-License-Identifier: GPL-2.0-only
// Mondrian RC0 cold link and optional guarded two-bus PCI handoff.
// Register sources: linux-mondrian 5655859, sm8450.dtsi:1934-2098,
// pcie-qcom.c ops_1_9_0 and phy-qcom-qmp-pcie.c:5140-5167.
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/HobLib.h>
#include <Library/K60Drain.h>
#include <Library/K60Perf.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AcpiTable.h>
#include "Qmp.h"

#define PARF  0x01c00000U
#define PHY   0x01c06000U
#define DBI   0x60000000U
#define ATU   0x60001000U
#define CFG   0x60100000U
#define SMMU  0x15000000U
#define GCC0  0x0017b000U
#define PIN(N) (0xf100000U + (N)*4096U)
#define GDSC  (GCC0 + 4)

STATIC K60_PERF *Perf;
STATIC K60_RC_IO Io;
STATIC EFI_GUID WifiSsdt = {0xa98fe85f,0xc825,0x4069,{0xb2,0x2b,0x55,0xee,0x71,0x8f,0x6a,0x17}};

#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT32 Stage, Fault, Last, Value, Sctl, Id0, Deny, Gdsc, Votes, Pending;
  UINT32 Gpio, Pcs, Link, Ltssm, Device, Class, Subsystem, Command, Cleanup, Flags;
#if MONDRIAN_WIFI_P2
  UINT32 Scratch, Bank, Slot;
#endif
} WIFI_LOG;
#pragma pack()
STATIC WIFI_LOG Log = {
  .Header = {SIGNATURE_32 ('K','W','F','I'), sizeof (WIFI_LOG), 1+MONDRIAN_WIFI_P2, 0, "QCOMM ",
             SIGNATURE_64 ('M','1','1','A','R','C','0','0'),1,SIGNATURE_32 ('K','6','0','W'),1}
};

STATIC BOOLEAN Access (UINT32 A, UINT32 *V, BOOLEAN Wr)
{
  if (!Log.Fault) Log.Last = A;
  if (!Io (A, V, Wr)) {
    if (!Log.Fault) { Log.Fault = A; Log.Value = MAX_UINT32; }
    return FALSE;
  }
  if (!Log.Fault) Log.Value = *V;
  return Wr || *V != MAX_UINT32;
}
STATIC BOOLEAN Read (UINT32 A, UINT32 *V) { return Access (A,V,FALSE); }
STATIC BOOLEAN Write (UINT32 A, UINT32 V) { return Access (A,&V,TRUE); }
STATIC BOOLEAN Is (UINT32 A, UINT32 V)
{
  UINT32 R;
  return Read (A,&R) && R == V;
}
STATIC BOOLEAN Set (UINT32 A, UINT32 V) { return Write (A,V) && Is (A,V); }
STATIC BOOLEAN Wait (UINT32 A, UINT32 Mask, UINT32 Value, UINT32 Us)
{
  for (UINT32 N = 0; N < Us; N += 10) {
    UINT32 V;
    if (!Read (A,&V)) return FALSE;
    if ((V & Mask) == Value) return TRUE;
    MicroSecondDelay (10);
  }
  return FALSE;
}
STATIC BOOLEAN Update (UINT32 A, UINT32 Mask, UINT32 Bits)
{
  UINT32 V;
  return Read (A,&V) && Write (A,(V & ~Mask) | Bits) && Wait (A,Mask,Bits,1000);
}
#include "Power.h"

// No DMA mapping is needed for config PIO. Verify default FAULT or explicit
// fault on both streams. Do not modify global SCR0, SMRs or any context bank.
// On Qualcomm S2CR overrides, even a requested FAULT can become BYPASS.
STATIC BOOLEAN Isolated (VOID)
{
  UINT32 Count, Match = 0;
  if (!Read (SMMU,&Log.Sctl) || (Log.Sctl & (BIT0|BIT3)) ||
      !Read (SMMU+0x20,&Log.Id0) || !(Log.Id0 & BIT27)) return FALSE;
  Count = Log.Id0 & 255;
  if (!Count || Count > 128) return FALSE;
  Log.Deny = 0;
  for (UINT32 I = 0; I < Count; ++I) {
    UINT32 Smr, Type;
    if (!Read (SMMU+0x800+4*I,&Smr)) return FALSE;
    if (!(Smr & BIT31)) continue;
    for (UINT32 Sid = 0x1c00; Sid <= 0x1c01; ++Sid) {
      if (((Smr ^ Sid) & 0x7fff & ~(Smr >> 16)) != 0) continue;
      UINT32 Bit = 1U << (Sid & 1);
      if ((Match & Bit) || !Read (SMMU+0xc00+4*I,&Type) ||
          (Type & (3U<<16)) != (2U<<16)) return FALSE;
      Match |= Bit;
    }
  }
  Log.Deny = (Log.Sctl & BIT10) ? 3 : Match;
  return Log.Deny == 3 && Is (SMMU, Log.Sctl);
}

STATIC BOOLEAN PinOut (UINT32 Pin, BOOLEAN High)
{
  return Update (PIN (Pin)+4, BIT1, High ? BIT1 : 0);
}

// linux-mondrian 5655859, pinctrl-msm.c:219-243 and pinctrl-sm8450.c:
// 204 is the board XO request. PRESENT=1, ENABLE=0 selects the external
// owner independently of FUNC_SEL, which may still hold an old AP mux.
#define GPIO_MUX      0x3cU
#define EGPIO_PRESENT BIT11
#define AP_OWNED      BIT12

STATIC BOOLEAN External (UINT32 C)
{
  return (C & (EGPIO_PRESENT | AP_OWNED)) == EGPIO_PRESENT;
}

STATIC BOOLEAN PinsIdle (UINT32 *XoCfg)
{
  STATIC CONST UINT8 Pins[] = {80,81,82,204,94,95,96};
  for (UINTN I = 0; I < ARRAY_SIZE (Pins); ++I) {
    UINT32 Pin = Pins[I], C, V;
    // Reject conflicting functions while the log still holds CFG. Never
    // displace an active AP peripheral such as QDSS on GPIO204.
    if (!Read (PIN (Pin), &C)) return FALSE;
    if (External (C)) {
      if (Pin != 204) return FALSE;
    } else if ((C & GPIO_MUX) && !(Pin == 95 && (C & GPIO_MUX) == 4)) {
      return FALSE;
    }
    if (Pin == 204) *XoCfg = C;
    if (!Read (PIN (Pin)+4, &V)) return FALSE;
    // An external owner's pad level is authoritative, not the dormant AP
    // output latch. For AP outputs guard against either indication of high.
    if ((V & BIT0) || (!External (C) && (C & BIT9) && (V & BIT1))) {
      Log.Gpio |= 1U << I;
      if (Pin == 80 || Pin == 81 || Pin == 94 || Pin == 204) {
        Log.Last = PIN (Pin);
        Log.Value = C;
        return FALSE;
      }
    }
  }
  return TRUE;
}

STATIC BOOLEAN ClaimXo (UINT32 C)
{
  UINT32 V, Mask = 0x3ff, Bits = BIT9 | 0x1c1; // GPIO, output, 16 mA, pull-down
  // Direction output: preload the latch before setting OE / claiming AP.
  // Abort on ownership changes or a high pad, including during readback.
  if (!Is (PIN (204), C) || !Read (PIN (204)+4, &V) || (V & BIT0) ||
      (!External (C) && (C & BIT9) && (V & BIT1)) ||
      !Write (PIN (204)+4, V & ~BIT1) || !Is (PIN (204), C) ||
      !Read (PIN (204)+4, &V) || (V & (BIT0 | BIT1))) return FALSE;
  if (C & EGPIO_PRESENT) {
    Mask |= AP_OWNED;
    Bits |= AP_OWNED;
  }
  return Write (PIN (204), (C & ~Mask) | Bits) &&
         Wait (PIN (204), Mask | EGPIO_PRESENT, Bits | (C & EGPIO_PRESENT), 1000);
}

STATIC BOOLEAN Pins (UINT32 XoCfg)
{
  return PinOut (94,FALSE) && Update (PIN (94),0x3ff,BIT9|1) &&
         Update (PIN (95),0x3ff,7) && Update (PIN (96),0x3ff,3) &&
         PinOut (80,FALSE) && Update (PIN (80),0x3ff,BIT9|0x1c1) &&
         ClaimXo (XoCfg);
}

// XO at 19.2 MHz, rate-change from GPLL0 / 6. Do not program the PLL.
STATIC BOOLEAN RootClock (UINT32 R, UINT32 Cfg)
{
  return Wait (R,BIT0,0,1000) && Set (R+4,Cfg|BIT20) &&
         Write (R,1) && Wait (R,1,0,1000);
}

STATIC BOOLEAN Clocks (VOID)
{
  // gcc-sm8450.c:1265,1624-1745. Shared branch votes are additive.
  return Update (GDSC,BIT0,0) && Wait (GDSC,BIT31,BIT31,10000) &&
         RootClock (GCC0+0x64,1) && RootClock (GCC0+0x48,0x10b) &&
         Update (0x162000,BIT22|BIT19|BIT12|BIT11,BIT22|BIT19|BIT12|BIT11) &&
         Update (0x162008,0x2f,0x2f) && Update (0x19c004,1,1) &&
         Wait (GCC0+0x30,BIT31,0,1000) && Wait (GCC0+0x34,BIT31,0,1000) &&
         Wait (GCC0+0x44,BIT31,0,1000);
}

STATIC BOOLEAN Controller (VOID)
{
  if (!Update (GCC0,1,1)) return FALSE;
  MicroSecondDelay (1100);
  if (!Update (GCC0,1,0)) return FALSE;
  MicroSecondDelay (1100);
  return Set (PARF+0x1000,4) && Update (PARF+0x40,1,0) &&
         Set (PARF+0x350,DBI) && Set (PARF+0x354,0) &&
         Set (PARF+0x634,ATU) && Set (PARF+0x638,0) &&
         Set (PARF+0x358,0) && Set (PARF+0x35c,BIT31) &&
         Update (PARF,BIT29,0) && Update (PARF+0x174,BIT4,BIT4) &&
         Update (PARF+0x1a8,BIT31,BIT31);
}

STATIC BOOLEAN QmpStart (VOID)
{
  if (!Update (0x17c01c,1,1)) return FALSE;
  MicroSecondDelay (250);
  if (!Update (0x17c01c,1,0) || !Update (PHY+0x240,3,3)) return FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (Qmp); ++I)
    if (!Write (PHY+Qmp[I].Offset,Qmp[I].Value)) return FALSE;
  if (!Update (GCC0+0x60,3,0) || !Update (0x162008,BIT4,BIT4) ||
      !Update (PHY+0x200,1,0) || !Update (PHY+0x244,3,3)) return FALSE;
  MicroSecondDelay (1100);
  for (UINTN N = 0; N < 50; ++N) {
    if (!Read (PHY+0x214,&Log.Pcs)) return FALSE;
    if (!(Log.Pcs & BIT6)) return Wait (GCC0+0x3c,BIT31,0,1000);
    MicroSecondDelay (200);
  }
  return FALSE;
}

// PARF table indexed by CRC8-MSB(PCI RID in network byte order, poly 7).
// RID 0 -> SID base + 0, RID 0x100 -> SID base + 1. No MSI programming.
STATIC BOOLEAN SidMap (VOID)
{
  UINT32 Hash = 1;
  for (UINTN I = 0; I < 16; ++I)
    Hash = ((Hash << 1) ^ ((Hash & 128) ? 7 : 0)) & 255;
  if (!Hash || !Isolated ()) return FALSE;
  for (UINTN I = 0; I < 256; ++I)
    if (!Set (PARF+0x2000+I*4, I == Hash ? 0x01000100 : 0)) return FALSE;
  return Update (PARF+0x2c00,1,0);
}

// Find PCI Express capability instead of assuming the conventional +0x70.
STATIC BOOLEAN RootSetup (UINT32 *Link)
{
  UINT32 P, V;
  if (!Read (DBI,&V) || (V & 0xffff) != 0x17cb ||
      !Read (DBI+4,&V) || (V & 7) || !Read (DBI+0x34,&P)) return FALSE;
  for (UINTN N = 0; N < 48; ++N) {
    P &= 255;
    if (P < 0x40 || (P & 3) || !Read (DBI+P,&V)) return FALSE;
    if ((V & 255) == 0x10) {
      if (P > 0xcc || ((V >> 20) & 15) != 4) return FALSE;
      *Link = DBI+P+0x10;
      // Do not echo W1C status bits back to Link Status 2.
      if (!Read (DBI+P+0x30,&V) || !Write (DBI+P+0x30,(V & 0xfff0)|2) ||
          !Wait (DBI+P+0x30,15,2,1000)) return FALSE;
      UINT32 Lock;
      if (!Read (DBI+0x8bc,&Lock) || (Lock & 1)) return FALSE;
      // Even if enabling DBI RO writes faults on readback, restore the lock.
      BOOLEAN Ok = Set (DBI+0x8bc,Lock|1) && Update (DBI+P+12,0x7ff,0x12) &&
                   Update (DBI+8,0xffff0000,0x06040000);
      if (!Set (DBI+0x8bc,Lock)) {
        Log.Cleanup |= BIT5;
        return FALSE;
      }
      if (!Ok) return FALSE;
      return Update (DBI+0x18,0xffffff,0x010100) &&
             Update (DBI+0x710,0x3f00a0,0x10020) &&
             Update (DBI+0x80c,0x1f00,0x100) &&
             Update (PARF+0x20,BIT5,BIT5);
    }
    P = V >> 8;
  }
  return FALSE;
}

STATIC BOOLEAN Train (UINT32 Link)
{
  MicroSecondDelay (100000);
  if (!PinOut (94,TRUE)) return FALSE;
  MicroSecondDelay (1100);
  if (!Update (PARF+0x1b0,BIT8,BIT8)) return FALSE;
  BOOLEAN Directed = FALSE;
  for (UINT32 I = 0; I < 200; ++I) {
    if (!Read (Link,&Log.Link) || !Read (PARF+0x1b0,&Log.Ltssm)) return FALSE;
    if ((Log.Link & (BIT29|BIT27)) == BIT29 && ((Log.Link >> 20) & 63) == 1 &&
        ((Log.Link >> 16) & 15) == 2) return TRUE;
    if (!Directed && ((Log.Link & (BIT29|BIT27)) == BIT29) &&
        ((Log.Link >> 16) & 15) == 1) {
      UINT32 V;
      // Self-clearing Directed Speed Change, once, after Gen1 DLL active.
      if (!Read (DBI+0x80c,&V) || !Write (DBI+0x80c,V|BIT17)) return FALSE;
      Directed = TRUE;
    }
    MicroSecondDelay (1000);
  }
  return FALSE;
}

STATIC BOOLEAN Endpoint (UINT32 Link)
{
  // One 4 KiB outbound CFG0 transaction window. No inbound BARs or BME.
  if (!Set (ATU+8,CFG) || !Set (ATU+12,0) || !Set (ATU+16,CFG+4095) ||
      !Set (ATU+20,0x01000000) || !Set (ATU+24,0) || !Set (ATU,4) ||
      !Write (ATU+4,BIT31) || !Wait (ATU+4,BIT31,BIT31,5000)) return FALSE;
  MicroSecondDelay (100000);
  if (!Read (Link,&Log.Link) || (Log.Link & (BIT29|BIT27|0x03ff0000)) != (BIT29|0x120000) ||
      !Isolated ()) return FALSE;
  return Read (CFG,&Log.Device) && Log.Device == 0x110317cb &&
         Read (CFG+4,&Log.Command) && !(Log.Command & 7) &&
         Read (CFG+8,&Log.Class) && (Log.Class >> 16) == 0x0280 &&
         Read (CFG+0x2c,&Log.Subsystem) && Isolated ();
}

#if MONDRIAN_WIFI_P2
STATIC UINT32 LinkReg;
#include "Phase2.h"
#endif
STATIC BOOLEAN mAttempted;
STATIC __attribute__((noinline)) BOOLEAN BringUp (CONST UINT8 *Db)
{
  UINT32 Addr[ARRAY_SIZE (Supplies)] = {0}, Link = 0, XoCfg = 0;
  BOOLEAN Training = FALSE, Window = FALSE;
  Log.Stage = 1;
  if (!Resolve (Db, Addr)) return FALSE;
  Log.Stage = 2;
  if (!Isolated ()) return FALSE;
  Log.Stage = 3;
  if (!Read (GDSC,&Log.Gdsc) || (Log.Gdsc & BIT1) || !PinsIdle (&XoCfg)) return FALSE;
  // Never reset a pre-existing active RC. A collapsed GDSC is expected.
  if ((Log.Gdsc & BIT31) && !Wait (GCC0+0x30,BIT31,BIT31,100)) return FALSE;
  Log.Stage = 4;
  if (!Pins (XoCfg)) return FALSE;
  Log.Stage = 5;
  if (!Clocks ()) return FALSE;
  Log.Stage = 6;
  if (!Controller ()) return FALSE;
  Log.Stage = 7;
  if (!QmpStart ()) return FALSE;
  Log.Stage = 8;
  if (!Rails (Addr)) return FALSE;
  Log.Stage = 9;
  MicroSecondDelay (5000); // conservative WCN6855 GPIO off interval
  MicroSecondDelay (1000);
  if (!PinOut (204,TRUE)) goto Fail;
  MicroSecondDelay (150);
  if (!PinOut (80,TRUE)) goto Fail;
  MicroSecondDelay (3000);
  if (!PinOut (204,FALSE)) goto Fail;
  MicroSecondDelay (50000);
  Log.Stage = 10;
  // Keep PERST asserted until SID routing is read back, the SMMU is
  // still denying both streams and the outbound aperture is unowned.
  if (!Wait (ATU+4,BIT31,0,1000) || !SidMap () || !RootSetup (&Link) ||
      !Isolated ()) goto Fail;
#if MONDRIAN_WIFI_P2
  LinkReg = Link;
#endif
  Log.Stage = 11;
  Training = TRUE;
  if (!Train (Link)) goto Fail;
  Log.Stage = 12;
  if (!Wait (ATU+4,BIT31,0,1000)) goto Fail;
  Window = TRUE;
  if (!Endpoint (Link)) goto Fail;
  Log.Stage = 13;
  if (!Set (ATU+4,0)) goto Fail;
  Log.Stage = 0;
  return TRUE;
Fail:
  // Only unwind our own link, no shared clock/rail shutdown. Never read
  // the endpoint again after a link or config-space failure.
  {
    UINT32 A = Log.Last, V = Log.Value;
    if (!PinOut (94,FALSE)) Log.Cleanup |= BIT0;
    if (Window && !Set (ATU+4,0)) Log.Cleanup |= BIT1;
    if (Training && !Update (PARF+0x1b0,BIT8,0)) Log.Cleanup |= BIT2;
    if (!PinOut (80,FALSE)) Log.Cleanup |= BIT3;
    if (!PinOut (204,FALSE)) Log.Cleanup |= BIT4;
    Log.Last = A;
    Log.Value = V;
  }
  return FALSE;
}

STATIC __attribute__((noinline)) EFI_STATUS FetchBoardResources (VOID **Buffer, UINTN *Length)
{
  return GetSectionFromAnyFv (&WifiSsdt,EFI_SECTION_RAW,0,Buffer,Length);
}

#if MONDRIAN_WIFI_ITS_DIAG
#include "ItsSnapshot.h"
#if MONDRIAN_SMMU_INVENTORY
#include "Inventory.h"
#endif
STATIC VOID EFIAPI Run (K60_RC_IO Accessor, K60_ITS_READ Probe)
#else
STATIC VOID EFIAPI Run (K60_RC_IO Accessor)
#endif
{
  EFI_ACPI_TABLE_PROTOCOL *Acpi;
  VOID *Table = NULL, *Drain;
  UINTN Size = 0, Key = 0;
  if (mAttempted || !Accessor) return;
  mAttempted = TRUE;
  Io = Accessor;
  Log.Stage = 14;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid,NULL,(VOID **)&Acpi))) return;
  if (!EFI_ERROR (FetchBoardResources (&Table,&Size))) {
    EFI_ACPI_DESCRIPTION_HEADER *H = Table;
    if (Size >= sizeof (*H) && H->Length == Size && H->Signature == SIGNATURE_32 ('S','S','D','T') &&
        H->OemTableId == SIGNATURE_64 ('K','6','0','R','C','0','0','1') &&
        !CalculateSum8 (Table,Size) && !EFI_ERROR (Acpi->InstallAcpiTable (Acpi,Table,Size,&Key))) {
      Log.Flags |= BIT0;
    }
  }
  if (Log.Flags & BIT0) {
    Log.Stage = 15;
    if (DbReserved () && !EFI_ERROR (gBS->LocateProtocol (&mK60DrainGuid,NULL,&Drain)) &&
        BringUp ((CONST UINT8 *)(UINTN)0x80860000)) Log.Flags |= BIT1;
  }
#if MONDRIAN_WIFI_P2
  if (!Log.Stage) PhaseTwo (Acpi,Table,Size,Key);
#endif
  if (Table) FreePool (Table);
  Io = NULL;
  Log.Header.Checksum = CalculateCheckSum8 ((CONST UINT8 *)&Log,sizeof (Log));
  BOOLEAN Published = !EFI_ERROR (Acpi->InstallAcpiTable (Acpi,&Log,sizeof (Log),&Key));
#if MONDRIAN_WIFI_P2
#if MONDRIAN_WIFI_CAP_DIAG
  if (Log.Flags & BIT2)
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"%s",
                   Published ? CapLine : L"Wi-Fi S20 KWFI ACPI!");
  else
#endif
  if (MONDRIAN_WIFI_HOLD && (Log.Flags & BIT7))
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi 17CB:1103 Gen2 x1 HOLD DMA4K CB%u%a",
                   Log.Bank, Published ? "" : " ACPI!");
  else if ((Log.Flags & BIT2) && MONDRIAN_WIFI_NO_IORT)
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi 17CB:1103 Gen2 x1 %a DMA4K CB%u%a",
                   MONDRIAN_WIFI_EP_ONLY ? "BUS1" : "NOIORT", Log.Bank, Published ? "" : " ACPI!");
  else if (Log.Flags & BIT2)
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi 17CB:1103 Gen2 x1 ECAM%a 1DEV DMA4K CB%u%a",
                   (Log.Flags & BIT4) ? "-R" : "", Log.Bank, Published ? "" : " ACPI!");
  else if (Log.Stage == 19 && NoFreeBank && !Log.Fault)
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi S19 NO CB %08x=%08x R%u%a%a",
                   Log.Last,Log.Value,Log.Votes,Perf->WifiDirty ? " STOP!" : "", Published ? "" : " ACPI!");
  else
#endif
  if (!Log.Stage)
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi 17CB:1103  Gen2 x1  DMA OFF%a",
                   Published ? "" : " ACPI!");
  else if (Log.Stage == 3 && (Log.Gpio & (BIT0|BIT1|BIT3|BIT4)))
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi S3 %08x=%08x R0 HIGH%a",
                   Log.Last,Log.Value,Published ? "" : " ACPI!");
  else
    UnicodeSPrint (Perf->WifiLine,sizeof (Perf->WifiLine),L"Wi-Fi S%u %08x=%08x R%u%a%a%a",
                   Log.Stage,Log.Fault ? Log.Fault : Log.Last,Log.Value,Log.Votes,
                   Log.Fault ? " ABT" : "", Log.Pending ? " TCS!" : (Perf->WifiDirty ? " STOP!" : ""), Published ? "" : " ACPI!");
#if MONDRIAN_WIFI_ITS_DIAG
  // After KWFI, never let diagnostic results influence handoff or rollback.
  if (Published && !Log.Stage && (Log.Flags & BIT2) && !Perf->WifiDirty && Probe) {
    ItsSnapshot (Probe);
#if MONDRIAN_SMMU_INVENTORY
    CaptureInventory (Probe);
#endif
  }
#endif
}

EFI_STATUS EFIAPI WifiEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *System)
{
  EFI_STATUS Status = gBS->LocateProtocol (&mK60PerfGuid,NULL,(VOID **)&Perf);
  if (EFI_ERROR (Status)) return Status;
  if (!Perf || !Perf->Dispatch || Perf->Wifi) return EFI_UNSUPPORTED;
  Perf->Wifi = Run;
  return EFI_SUCCESS;
}
