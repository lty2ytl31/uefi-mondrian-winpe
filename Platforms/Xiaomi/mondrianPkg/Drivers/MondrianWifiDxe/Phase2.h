// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8475 RC0 PCI enumeration experiment. Never start firmware or bus mastering.
#include "Identity.h"
#if MONDRIAN_WIFI_CAP_DIAG
#include "Capabilities.h"
#endif
#define WIFI_RIDS (2 - MONDRIAN_WIFI_EP_ONLY)
STATIC EFI_GUID PciSsdt = {0x07c6c248,0xc825,0x4069,{0xb2,0x2b,0x55,0xee,0x71,0x8f,0x6a,0x17}};
#pragma pack(1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER H;
  UINT64 Reserved, Base;
  UINT16 Segment;
  UINT8 First, Last;
  UINT32 Pad;
} WIFI_MCFG;
typedef struct {
  UINT8 Type;
  UINT16 Length;
  UINT8 Revision;
  UINT32 Reserved, Count, Offset;
} WIFI_NODE;
typedef struct { UINT32 Input, Count, Output, Ref, Flags; } WIFI_MAP;
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER H;
  UINT32 Nodes, Offset, Pad;
  WIFI_NODE Its;
  UINT32 Count, Identifier;
  WIFI_NODE Root;
  UINT32 Cca;
  UINT8 Hints, MemReserved[2], MemFlags;
  UINT32 Ats, Segment, Bits;
  WIFI_MAP Map[WIFI_RIDS];
} WIFI_IORT;
#pragma pack()
STATIC_ASSERT (sizeof (WIFI_MCFG)==60 && sizeof (WIFI_IORT)==108+20*WIFI_RIDS, "PCI tables");
#define PCI_HEADER(Name,Type,Rev) {Name,sizeof (Type),Rev,0,"QCOMM ", \
  SIGNATURE_64 ('K','6','0','P','C','I','E','2'),1,SIGNATURE_32 ('K','6','0','W'),1}
// MCFG base is always bus-zero-relative. Bus 1 must still land on
// 0x60100000. Exclude the entire DBI/ELBI bus from OS enumeration
// in the EP-only build, keeping its fixed bus numbers and MEM window.
STATIC WIFI_MCFG Mcfg = {
  PCI_HEADER (SIGNATURE_32 ('M','C','F','G'),WIFI_MCFG,1),0,DBI,0,MONDRIAN_WIFI_EP_ONLY,1,0
};
// MADT ITS ID 0. This describes the stock RID->DeviceID path, not an OS
// takeover of the shared apps SMMU. No ATS, no 40-bit DMA advertisement.
// DEN 0049E.f tables 7-8: CCA=1 requires CPM. CPM=1 with DACS=0
// also requires an IORT SMMU target. This diagnostic domain exposes
// only an ITS target. Do not promise native WB/ISH DMA or OS ownership
// of the shared SMMU. Keep CCA/CPM/DACS at zero and PCI0._CCA in sync.
STATIC WIFI_IORT Iort = {
  PCI_HEADER (SIGNATURE_32 ('I','O','R','T'),WIFI_IORT,0),2,48,0,
  {0,24,0,0,0,0},1,0,{2,36+20*WIFI_RIDS,1,0,WIFI_RIDS,36},0,0,{0,0},0,0,0,32,
  {
#if !MONDRIAN_WIFI_EP_ONLY
    {0,0,0x5980,48,0},
#endif
    {0x100,0,0x5981,48,0}
  }
};
STATIC __attribute__((noinline)) EFI_STATUS FetchBridge (VOID **Buffer, UINTN *Length)
{
  return GetSectionFromAnyFv (&PciSsdt,EFI_SECTION_RAW,0,Buffer,Length);
}
STATIC BOOLEAN EmptySlot (UINT32 Addr)
{
  UINT32 V = 0;
  Log.Last = Addr;
  if (!Io (Addr,&V,FALSE)) {
    Log.Fault = Addr;
    Log.Value = MAX_UINT32;
    return FALSE;
  }
  Log.Value = V;
  return V == MAX_UINT32;
}
STATIC BOOLEAN Aperture (UINT32 A, UINT32 Base, UINT32 End, UINT32 Type)
{
  UINT32 Ctl = BIT31 | (Type ? BIT28 : 0);
  return Set (A+8,Base) && Set (A+12,0) && Set (A+16,End) &&
         Set (A+20,Type ? 0 : Base) && Set (A+24,0) && Set (A,Type) &&
         Write (A+4,Ctl) && Wait (A+4,BIT31|BIT28,Ctl,5000);
}

// The Command and Status halves of PCI DWORD 4 have different owners.
// Do not match a volatile/W1C Status snapshot across link and ATU changes.
STATIC BOOLEAN EndpointCommand (VOID)
{
  UINT32 V;
  return Read (CFG+4,&V) && !(V & 7) && (UINT16)V == (UINT16)Log.Command;
}

STATIC BOOLEAN BridgeReady (VOID)
{
  UINT32 V;
  // ACPI installation can dispatch protocol consumers. Check the root
  // and live routing again before leaving the transaction, link first.
  return Read (LinkReg,&V) && (V & 0x2bff0000)==0x20120000 &&
         Read (DBI+4,&V) && (V & 7)==2 &&
         Read (DBI+0x18,&V) && (V & 0xffffff)==0x010100 &&
         Is (DBI+0x20,0x63f06030) && Is (DBI+0x24,0x0001fff1) &&
         Read (PARF,&V) && (V & BIT26) &&
         Read (PARF+0x2c00,&V) && !(V & BIT0) &&
         Is (CFG,Log.Device) && EndpointCommand () && RouteIntact (&Domain);
}

STATIC BOOLEAN SwitchBridge (EFI_ACPI_TABLE_PROTOCOL *Acpi, VOID *Board, UINTN Len, UINTN BoardKey)
{
  UINTN KeyM, KeyI = 0, KeyP, Size = 0;
  VOID *Table = NULL;
  BOOLEAN Installed = FALSE;
  if (EFI_ERROR (FetchBridge (&Table,&Size)) || !Table) return FALSE;
  EFI_ACPI_DESCRIPTION_HEADER *H = Table;
  Mcfg.H.Checksum = CalculateCheckSum8 ((UINT8 *)&Mcfg,sizeof (Mcfg));
  if (!MONDRIAN_WIFI_NO_IORT) Iort.H.Checksum = CalculateCheckSum8 ((UINT8 *)&Iort,sizeof (Iort));
  // The only enumerable namespace object is installed last. Do not
  // replace the WRC0 reservation if any requested binary table is rejected.
  if (Size < sizeof (*H) || H->Length != Size || H->Signature != SIGNATURE_32 ('S','S','D','T') ||
      H->OemTableId != Mcfg.H.OemTableId || H->OemRevision != 1+MONDRIAN_WIFI_EP_ONLY ||
      CalculateSum8 (Table,Size) ||
      EFI_ERROR (Acpi->InstallAcpiTable (Acpi,&Mcfg,sizeof (Mcfg),&KeyM))) goto Exit;
  if (!MONDRIAN_WIFI_NO_IORT && EFI_ERROR (Acpi->InstallAcpiTable (Acpi,&Iort,sizeof (Iort),&KeyI))) goto DropM;
  if (EFI_ERROR (Acpi->UninstallAcpiTable (Acpi,BoardKey))) goto DropI;
  if (!EFI_ERROR (Acpi->InstallAcpiTable (Acpi,Table,Size,&KeyP))) {
    if (BridgeReady ()) {
      Installed = TRUE;
      goto Exit;
    }
    if (EFI_ERROR (Acpi->UninstallAcpiTable (Acpi,KeyP))) {
      Log.Cleanup |= BIT9;
      goto Exit; // inconsistent namespace: block OS handoff
    }
  }
  if (EFI_ERROR (Acpi->InstallAcpiTable (Acpi,Board,Len,&BoardKey))) Log.Cleanup |= BIT9;
DropI:
  if (!MONDRIAN_WIFI_NO_IORT && EFI_ERROR (Acpi->UninstallAcpiTable (Acpi,KeyI))) Log.Cleanup |= BIT9;
DropM:
  if (EFI_ERROR (Acpi->UninstallAcpiTable (Acpi,KeyM))) Log.Cleanup |= BIT9;
Exit:
  FreePool (Table);
  return Installed;
}

// linux-mondrian pcie-qcom.c:qcom_pcie_configure_dbi_atu_base sets
// PARF_ATU_BASE_ADDR in the CPU physical domain. 3e3a6067 on mondrian
// still decoded CTRL1 at 00:00.1 behind the PARF transaction blocker.
// Move only this local register decode, never the CFG or BAR targets.
// 0x60200000..0x602fffff is WRC0-reserved. No I/O ATU or PCI0 I/O range.
// RC0 is point-to-point. With a full 1 MiB Type 0 window, 56bcf679
// returned 1103:17cb for 01:01.0 too. Forward only 01:00.0..7.
// Keep the PARF read AND write blocker on bus zero, not the endpoint.
// MCFG still spans two whole buses. Never assume that iATU misses read ~0.
#define DEV0_LIMIT (CFG + 8U * 4096U - 1)
#define BUS1_LIMIT (CFG + 0x100000U - 1)
#define ATU_PARK 0x60201000U
#define ATU_BASE_LO (PARF+0x634)
#define ATU_BASE_HI (PARF+0x638)

STATIC BOOLEAN WindowSignature (UINT32 Base)
{
  // The old place is safe for writes only if BOTH original windows are
  // positively identified. The parked page is never written by the CPU.
  STATIC CONST UINT32 CfgRegs[] = {4,BIT31|BIT28,CFG,0,DEV0_LIMIT,0,0};
  STATIC CONST UINT32 MemRegs[] = {0,BIT31,0x60300000,0,0x63ffffff,0x60300000,0};
  for (UINT32 I = 0; I < ARRAY_SIZE (CfgRegs); I++)
    if (!Is (Base+4*I,CfgRegs[I]) || !Is (Base+0x200+4*I,MemRegs[I])) return FALSE;
  return TRUE;
}

STATIC BOOLEAN CheckRootBus (UINT32 Dev, BOOLEAN *Moved)
{
  if (!Is (DBI,Dev)) return FALSE;
  if (!EmptySlot (ATU)) {
    // Only the exact local CFG0 signature permits this workaround.
    // A synchronous abort, zero or other response is not a missing BDF.
    if (Log.Fault || Log.Value != 4) return FALSE;
    Log.Flags |= BIT3;
    Log.Stage = 21;
    if (!Is (ATU_BASE_LO,ATU) || !Is (ATU_BASE_HI,0) ||
        !WindowSignature (ATU) || !Isolated ()) return FALSE;
    *Moved = TRUE; // even a failed store/readback requires rollback
    if (!Set (ATU_BASE_LO,ATU_PARK) || !Is (ATU_BASE_HI,0) ||
        !WindowSignature (ATU_PARK)) return FALSE;
    Log.Stage = 22;
    if (!Is (DBI,Dev) || !EmptySlot (ATU) ||
        !EmptySlot (ATU+4) || !EmptySlot (ATU+0x200) ||
        !EmptySlot (ATU+0x204)) return FALSE;
    Log.Flags |= BIT4;
  }
  // Unlike Linux custom PCI ops, Windows can issue raw ECAM accesses.
  // Test the Vendor/Device DWORD of every unused root function.
  for (UINT32 A=ATU+4096; A<CFG; A+=4096)
    if (!EmptySlot (A)) return FALSE;
  return TRUE;
}

// Scan every other function including device numbers 1..31. An abort
// returning a synthetic ~0 is a failed probe. Recheck after enabling root
// memory decode, before exposing the bus to Windows.
STATIC BOOLEAN CheckBusOne (UINT32 ScanStage)
{
  Log.Stage = 18;
  if (!Is (CFG,Log.Device) || !Is (CFG+8,Log.Class) ||
      !Is (CFG+44,Log.Subsystem) || !EndpointCommand ()) return FALSE;
  Log.Stage = ScanStage;
  for (UINT32 A = CFG+4096; A <= BUS1_LIMIT; A += 4096)
    if (!EmptySlot (A)) return FALSE;
  // Also guard the last DWORD of the first and last excluded functions.
  if (!EmptySlot (DEV0_LIMIT+4096-3) || !EmptySlot (BUS1_LIMIT-3)) return FALSE;
  Log.Stage = 18;
  UINT32 Link;
  return Is (CFG,Log.Device) && EndpointCommand () &&
         Read (LinkReg,&Link) && (Link & 0x2bff0000) == 0x20120000;
}

STATIC VOID PhaseTwo (EFI_ACPI_TABLE_PROTOCOL *Acpi, VOID *Board, UINTN Len, UINTN BoardKey)
{
  UINT32 P, Mem, Pref, Command, Link, Dev, Class;
  BOOLEAN Windows = FALSE, Block = FALSE, Bridge = FALSE, Moved = FALSE;
  Log.Stage = 16;
  if (!Read (PARF,&P) || (P & BIT26) || !Is (ATU+4,0) || !Is (ATU+0x204,0) ||
      !Read (DBI+4,&Command) || (Command & 7) || !Read (DBI+0x20,&Mem) ||
      !Read (DBI+0x24,&Pref) || !Read (DBI+8,&Class) || (Class>>16)!=0x0604 ||
      !Read (DBI,&Dev) || (Dev & 0xffff)!=0x17cb || !Isolated ()) goto Fail;
  Windows = TRUE;
  Log.Stage = 23;
  if (!Aperture (ATU,CFG,DEV0_LIMIT,4) || !Is (ATU+16,DEV0_LIMIT)) goto Fail;
  Log.Stage = 16;
  if (!Aperture (ATU+0x200,0x60300000,0x63ffffff,0)) goto Fail;
  Bridge = TRUE;
  if (!Set (DBI+0x20,0x63f06030) || !Set (DBI+0x24,0x0001fff1)) goto Fail;
  Log.Stage = 17;
  // Qualcomm 4660e50cf818: filter downstream transactions. A local
  // register decoder can still take precedence; verify it separately.
  if (!Set (PARF+0x380,DBI) || !Set (PARF+0x384,0)) goto Fail;
  for (UINT32 I = 0x360; I <= 0x370; I += 16)
    if (!Set (PARF+I,ATU) || !Set (PARF+I+4,0) ||
        !Set (PARF+I+8,CFG-1) || !Set (PARF+I+12,0)) goto Fail;
  Block = TRUE;
  if (!Update (PARF,BIT26,BIT26)) goto Fail;
  Log.Stage = 18;
  if (!CheckRootBus (Dev,&Moved) || !CheckBusOne (24)) goto Fail;
  Log.Flags |= BIT5;
  Log.Stage = 19;
  if (!MapEndpoint (&Domain)) goto Fail;
  Log.Stage = 20;
  // Windows owns BAR assignment and MSI message programming. Keep BME off.
  if (!Read (LinkReg,&Link) || (Link & 0x2bff0000) != 0x20120000 ||
      !Write (DBI+4,(Command & 0xffff)|2) || !Wait (DBI+4,7,2,1000) ||
      !CheckBusOne (25)) goto Fail;
  Log.Flags |= BIT6;
  Log.Stage = 20;
  if (!BridgeReady ()) goto Fail;
#if MONDRIAN_WIFI_CAP_DIAG
  Log.Stage = 26;
  if (!CaptureCapabilities ()) goto Fail;
  Log.Stage = 20;
  if (!BridgeReady ()) goto Fail;
#endif
  // Diagnostic control: keep the exact same hardware state through
  // S20, but keep WRC0 and never publish MCFG, IORT or PCI0.
  if (MONDRIAN_WIFI_HOLD) {
    Log.Flags |= BIT7;
  } else {
    if (!SwitchBridge (Acpi,Board,Len,BoardKey)) goto Fail;
    Log.Flags |= BIT2;
    if (MONDRIAN_WIFI_NO_IORT) Log.Flags |= BIT8;
    if (MONDRIAN_WIFI_EP_ONLY) Log.Flags |= BIT9;
  }
  Log.Stage = 0;
  Log.Scratch = (UINT32)Domain.Pool+5*4096;
  Log.Bank = Domain.Bank;
  Log.Slot = (Domain.Smr-SMMU-0x800)/4;
  return;
Fail:
  {
    UINT32 A = Log.Last, V = Log.Value;
    if (!PinOut (94,FALSE)) Log.Cleanup |= BIT0;
    if (!Update (PARF+0x1b0,BIT8,0)) Log.Cleanup |= BIT2;
    if (Block && !Update (PARF,BIT26,0)) Log.Cleanup |= BIT6;
    if (Bridge && (!Write (DBI+4,Command & 0xffff) || !Set (DBI+0x20,Mem) ||
        !Set (DBI+0x24,Pref))) Log.Cleanup |= BIT7;
    if (Moved && (!Set (ATU_BASE_LO,ATU) || !Is (ATU_BASE_HI,0) ||
        !WindowSignature (ATU))) Log.Cleanup |= BIT10;
    if (Windows && !(Log.Cleanup & (BIT6|BIT10))) {
      if (!Set (ATU+0x204,0)) Log.Cleanup |= BIT7;
      if (!Set (ATU+4,0)) Log.Cleanup |= BIT7;
    }
    if (!RestoreDomain (&Domain)) {
      // STOP! must identify the failed teardown access, not an unrelated
      // value saved before rollback. Preserve the first guarded abort.
      Log.Cleanup |= BIT8;
      Perf->WifiDirty = TRUE;
      A = Log.Last;
      V = Log.Value;
    }
    if (!PinOut (80,FALSE)) Log.Cleanup |= BIT3;
    Log.Last = Log.Fault ? Log.Fault : A;
    Log.Value = Log.Fault ? MAX_UINT32 : V;
    Log.Flags &= ~BIT1;
    // A failed ACPI uninstall can leave an OS-visible map without its
    // bridge, or a dead domain can still own memory. Do not hand it off.
    if (Log.Cleanup) Perf->WifiDirty = TRUE;
  }
}
