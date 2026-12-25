// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Private boot-only interface. No arbitrary write API or OS runtime service.
// Six DISP_CC reads are required before touching INTF1 and again immediately
// before a cadence change, since the initial counter sample can take 400 ms.
#define K60_DISP_CC_OFFSETS {0x9000,0x80a4,0x800c,0x8024,0x8028,0x8004}
#define K60_AR_REG  0x0ae362b4U
#define K60_AR_ONE  0x80000001U
#define K60_AR_ELIGIBLE(V)  (((V) & 0xffff0000U) == BIT31 && ((V) & 0xffffU) > 1)
STATIC EFI_GUID mK60PerfGuid = {0x9a85ed6d,0x7b31,0x4890,{0x9d,0x32,0xaa,0xd3,0x19,0x61,0xc0,0x19}};
#if MONDRIAN_WIFI
// Boot services only. Single synchronous BDS transaction, no runtime write API.
typedef BOOLEAN (EFIAPI *K60_RC_IO)(UINTN, UINT32 *, BOOLEAN);
#if MONDRIAN_WIFI_ITS_DIAG
#if MONDRIAN_SMMU_INVENTORY
// Immutable, boot-only display data owned by the resident Wi-Fi DXE.
#define K60_INV_ROWS 16
#define K60_INV_PAGES 8
typedef CHAR16 K60_INV_LINE[52];
typedef struct {
  UINT32 Pages;
  K60_INV_LINE Status[K60_INV_PAGES];
  K60_INV_LINE Details[3];
  K60_INV_LINE Rows[K60_INV_ROWS*K60_INV_PAGES];
} K60_INVENTORY;
#endif
typedef BOOLEAN (EFIAPI *K60_ITS_READ)(UINTN, UINT64 *);
typedef VOID (EFIAPI *K60_RC_START)(K60_RC_IO, K60_ITS_READ);
#else
typedef VOID (EFIAPI *K60_RC_START)(K60_RC_IO);
#endif
#endif
typedef struct {
  UINT32 (EFIAPI *Read)(UINTN Address);
  CHAR16 Lines[3][56];
  BOOLEAN (EFIAPI *EveryFrame)(UINT32 Panel, UINT32 Previous, UINT32 RdHz);
#if MONDRIAN_WIFI
  VOID (EFIAPI *Dispatch)(K60_RC_START);
  K60_RC_START Wifi;
  CHAR16 WifiLine[52];
  volatile BOOLEAN WifiDirty; // TCS or failed RC0 handoff not yet confirmed clean
#if MONDRIAN_WIFI_ITS_DIAG
  CHAR16 ItsLine[4][52];
#if MONDRIAN_SMMU_INVENTORY
  CONST K60_INVENTORY *Inventory;
#endif
#endif
#endif
} K60_PERF;
