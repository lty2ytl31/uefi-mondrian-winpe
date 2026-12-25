// SPDX-License-Identifier: GPL-2.0-only
// Arm IHI 0062D.c sections 9, 10, 11 and 16. One snapshot after handoff.
// Only use the guarded read-only callback, never RcIo or the RC error log.
STATIC K60_INVENTORY mInventory;
STATIC UINTN mMissed;
#define ROW(B,...) UnicodeSPrint ((B),sizeof (B),__VA_ARGS__)

STATIC UINT32 InventoryRead (K60_ITS_READ ReadOnly, UINTN Offset)
{
  UINT64 V;
  if (ReadOnly (SMMU + Offset,&V)) return (UINT32)V;
  ++mMissed;
  return MAX_UINT32;
}

STATIC CONST CHAR16 *InventoryHex (CHAR16 *Text, UINT32 V)
{
  if (V == MAX_UINT32) return L"????????";
  UnicodeSPrint (Text,18,L"%08x",V);
  return Text;
}

// A one in SMR.MASK ignores the corresponding SID bit. A broad match can
// cover multiple clients. Tags describe matches, never ownership claims.
STATIC VOID InventoryTags (CHAR8 *Tags, UINT32 Smr)
{
  STATIC CONST UINT16 Targets[] = {0xe0,0x2800,0x2801,0x2803,0x2804,0x2c01,0x1c00,0x1c01};
  STATIC CONST UINT8 Column[] = {0,1,1,1,1,1,2,3};
  for (UINTN I=0; I<ARRAY_SIZE (Targets); ++I) {
    if (!((Smr ^ Targets[I]) & 0x7fff & ~(Smr >> 16)))
      Tags[Column[I]] = "UDRW"[Column[I]];
  }
}

STATIC __attribute__((noinline)) VOID CaptureInventory (K60_ITS_READ ReadOnly)
{
  STATIC CHAR16 Banks[128][27];
  K60_INVENTORY *Inv = &mInventory;
  K60_SMMU_BANKS Layout;
  UINT32 I0 = InventoryRead (ReadOnly,0x20);
  UINT32 I1 = InventoryRead (ReadOnly,0x24);
  UINT32 I2 = InventoryRead (ReadOnly,0x28);
  UINT32 I7 = InventoryRead (ReadOnly,0x3c);
  UINT32 Cr = InventoryRead (ReadOnly,0);
  UINT32 Slots = I0 & 255;
  UINT32 Rows = 0, Live = 0, WifiMatches = 0;
  BOOLEAN Expected = FALSE;
  CHAR16 A[9], B[9], C[9];
  BOOLEAN Valid = I0 == Log.Id0 && Cr == Log.Sctl && (I0 & BIT27) &&
                  I1 == Domain.Id1 && I2 == Domain.Id2 &&
                  !(Cr & BIT3) && Slots && Slots <= 128 &&
                  K60DecodeBanks (I1,&Layout) && K60Has4kTables (I2) &&
                  !((I0 & BIT15) && (I2 & 0x07ff0000U));
  ROW (Inv->Details[0],L"ID0 %s  ID1 %s  ID2 %s",
       InventoryHex (A,I0),InventoryHex (B,I1),InventoryHex (C,I2));
  if (I7 == MAX_UINT32) ROW (Inv->Details[1],L"ID7 ????????  V?    SMR %u  CB %u",Slots,I1 & 255);
  else ROW (Inv->Details[1],L"ID7 %08x  V%u.%u  SMR %u  CB %u",I7,(I7>>4)&15,I7&15,Slots,I1&255);
  if (I0 == MAX_UINT32 || I1 == MAX_UINT32) ROW (Inv->Details[1],L"ID7 %s  COUNTS UNKNOWN",InventoryHex (A,I7));
  if (Cr == MAX_UINT32) ROW (Inv->Details[2],L"SCR0 ????????  POLICY UNKNOWN");
  else ROW (Inv->Details[2],L"SCR0 %08x  PD%u  USF%u  UNMATCHED %a",Cr,Cr&1,(Cr>>10)&1,
            (Cr & BIT0) ? "OFF" : (Cr & BIT10) ? "FAULT" : "PASS");

  for (UINT32 I=0; Valid && I<Slots; ++I) {
    UINT32 M = InventoryRead (ReadOnly,0x800+4*I);
    if (!(M & BIT31)) continue;
    UINT32 N = Rows++;
    if (M == MAX_UINT32) {
      ROW (Inv->Rows[N],L"%03u ???? SMR UNREADABLE",I);
      continue;
    }
    ++Live;
    CHAR8 Tags[] = "----";
    InventoryTags (Tags,M);
    if (Tags[3] == 'W') ++WifiMatches;
    UINT32 R = InventoryRead (ReadOnly,0xc00+4*I);
    UINT32 Sid = M & 0x7fff, Mask = (M>>16) & 0x7fff;
    if (R == MAX_UINT32) {
      ROW (Inv->Rows[N],L"%03u %a %04x %04x S2CR UNREADABLE",I,Tags,Sid,Mask);
      continue;
    }
    UINT32 Type = (R>>16)&3, K = R&255;
    if (I == Log.Slot && M == WIFI_SMR && Type == 0 && K == Log.Bank && K < Layout.Count)
      Expected = TRUE;
    CONST CHAR16 *Tail = L"";
    if (Type == 3) { ++mMissed; Tail = L"RESERVED"; }
    if (Type == 0) {
      if (K >= Layout.Count) { ++mMissed; Tail = L"BAD CB"; }
      else {
        if (!Banks[K][0]) {
          UINT32 Attr = InventoryRead (ReadOnly,0x1000+4*K);
          UINT32 Mode = InventoryRead (ReadOnly,0x1800+4*K);
          UINT32 Control = InventoryRead (ReadOnly,K60_SMMU_CB_OFFSET+4096*K);
          ROW (Banks[K],L"%s %s %s",InventoryHex (A,Attr),InventoryHex (B,Mode),InventoryHex (C,Control));
        }
        Tail = Banks[K];
      }
    }
    ROW (Inv->Rows[N],L"%03u %a %04x %04x %c%03u %s",I,Tags,Sid,Mask,"TBF?"[Type],K,Tail);
  }
  // A filtered table can return plausible zeroes without an abort.
  // Require exactly the handoff match, including the selected slot.
  if (Valid && (!Expected || WifiMatches != 1) && !mMissed) ++mMissed;
  Inv->Pages = Rows ? (Rows+K60_INV_ROWS-1)/K60_INV_ROWS : 1;
  for (UINT32 P=0; P<Inv->Pages; ++P)
    ROW (Inv->Status[P],L"SMMU %a  %u/%u  LIVE %u  ERR %u%a",
         !Valid ? "STOP" : mMissed ? "PART" : "OK",P+1,Inv->Pages,Live,(UINT32)mMissed,
         Inv->Pages > 1 ? "  VOL PAGES" : "");
  Perf->Inventory = Inv;
}
#undef ROW
