/** @file
  Accept the K60 16 GiB bank geometry only from ABL's live tree. No probe
  reads or writes to candidate RAM. All intervals are half open.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <MondrianBanks.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtLib.h>

// BaseFdtLib includes libfdt/fdt_check.c but has no FdtCheckFull wrapper.
INT32 fdt_check_full (CONST VOID *Fdt, UINTN Size);

// linux-mondrian 5655859 sm8475-xiaomi-mondrian.dts:70-77. Its two
// adjacent top tuples are one bank on the 16 GiB unit in device issue 1.
STATIC CONST DDR_SPAN mBanks[] = {
  { 0x080000000ULL, 0x0EA000000ULL },
  { 0x0F4600000ULL, 0x100000000ULL },
  { 0x800000000ULL, 0x835300000ULL },
  { 0x835900000ULL, 0x837700000ULL },
  { 0x840000000ULL, 0xB80000000ULL }
};

STATIC_ASSERT (ARRAY_SIZE (mBanks) == MONDRIAN_BANKS, "DDR bank count");

STATIC
UINT64
ReadPair (CONST UINT32 *Cells)
{
  // The reg property is aligned to four bytes, not necessarily eight.
  return LShiftU64 (Fdt32ToCpu (Cells[0]), 32) | Fdt32ToCpu (Cells[1]);
}

STATIC
BOOLEAN
TwoCells (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Property)
{
  INT32         Size;
  CONST UINT32 *Value = FdtGetProp (Fdt, Node, Property, &Size);

  return (Value != NULL) && (Size == 4) && (Fdt32ToCpu (*Value) == 2);
}

STATIC
BOOLEAN
CheckBanks (CONST VOID *Fdt, MONDRIAN_DDR_MAP *Map)
{
  INT32         Node = FdtPathOffset (Fdt, "/memory");
  INT32         Size;
  CONST UINT32 *Cells;
  CONST CHAR8  *Type;
  UINT64        Total = 0;
  DDR_SPAN      Seen[16];

  if ((Node < 0) || !TwoCells (Fdt, 0, "#address-cells") || !TwoCells (Fdt, 0, "#size-cells")) {
    return FALSE;
  }

  // Reject ambiguous trees instead of relying on whichever node /memory
  // happens to match. ABL describes the split banks with a single reg.
  for (INT32 Other = FdtFirstSubnode (Fdt, 0); Other >= 0; Other = FdtNextSubnode (Fdt, Other)) {
    if (Other == Node) {
      continue;
    }
    Type = FdtGetProp (Fdt, Other, "device_type", &Size);
    if (Type != NULL && Size == 7 && !CompareMem (Type, "memory", 7)) {
      return FALSE;
    }
  }

  if (FdtGetProp (Fdt, Node, "linux,usable-memory", &Size) != NULL) {
    return FALSE;
  }

  Type = FdtGetProp (Fdt, Node, "device_type", &Size);
  if ((Type == NULL) || (Size != (INT32)sizeof ("memory")) || CompareMem (Type, "memory", sizeof ("memory"))) {
    return FALSE;
  }

  Type = FdtGetProp (Fdt, Node, "status", &Size);
  if ((Type != NULL) && !((Size == 5 && !CompareMem (Type, "okay", 5)) ||
                          (Size == 3 && !CompareMem (Type, "ok", 3)))) {
    return FALSE;
  }

  Cells = FdtGetProp (Fdt, Node, "ddr_size", &Size);
  if ((Cells != NULL) && ((Size != 4) || (Fdt32ToCpu (*Cells) != 16))) {
    return FALSE;
  }

  Cells = FdtGetProp (Fdt, Node, "reg", &Size);
  if ((Cells == NULL) || (Size <= 0) || ((Size % 16) != 0) || (Size > (INT32)sizeof (Seen))) {
    return FALSE;
  }

  // Each non-overlapping tuple must be inside one bank. Equal total size
  // then proves complete coverage, regardless of ABL's ordering or splits.
  Map->Tuples = (UINT32)Size / 16;
  for (UINT32 I = 0; I < Map->Tuples; ++I, Cells += 4) {
    UINT64  Base = ReadPair (Cells);
    UINT64  Size64 = ReadPair (Cells + 2);
    UINT64  End = Base + Size64;
    BOOLEAN Inside = FALSE;

    if (End <= Base || ((Base | End) & 0xFFF) != 0) {
      return FALSE;
    }

    for (UINTN J = 0; J < MONDRIAN_BANKS; ++J) {
      if (Base >= mBanks[J].Base && End <= mBanks[J].End) {
        Inside = TRUE;
        break;
      }
    }

    if (!Inside) {
      return FALSE;
    }

    for (UINT32 J = 0; J < I; ++J) {
      if (Base < Seen[J].End && End > Seen[J].Base) {
        return FALSE;
      }
    }

    Seen[I].Base = Base;
    Seen[I].End  = End;
    Total += Size64;
  }

  for (UINTN I = 0; I < MONDRIAN_BANKS; ++I) {
    Total -= mBanks[I].End - mBanks[I].Base;
  }

  return Total == 0;
}

// Remove whole pages, even when a reservation covers only part of a page.
STATIC
BOOLEAN
Exclude (DDR_LIST *List, UINT64 Base, UINT64 Size)
{
  UINT64 End;

  if (Size == 0 || Size > MAX_UINT64 - Base || Base + Size > MAX_UINT64 - 0xFFF) {
    return FALSE;
  }

  End = (Base + Size + 0xFFF) & ~0xFFFULL;
  Base &= ~0xFFFULL;
  for (UINT32 I = 0; I < List->Count; ) {
    DDR_SPAN *R = &List->Ranges[I];

    if (End <= R->Base || Base >= R->End) {
      ++I;
      continue;
    }

    if (Base <= R->Base && End >= R->End) {
      --List->Count;
      CopyMem (R, R + 1, (List->Count - I) * sizeof (*R));
      continue;
    }

    if (Base <= R->Base) {
      R->Base = End;
    } else if (End >= R->End) {
      R->End = Base;
    } else {
      // Leave room in the HOB for the fixed DXE heap and three BS ranges.
      if (List->Count >= MONDRIAN_MAX_RANGES - 4) {
        return FALSE;
      }

      CopyMem (R + 1, R, (List->Count - I) * sizeof (*R));
      ++List->Count;
      R->End = Base;
      R[1].Base = End;
    }

    ++I;
  }

  return TRUE;
}

// The two addressless vendor nodes are present in mondrian.dts
// (sm8450-mainline/fdt 3e34760, lines 198-200 and 348-352). Neither
// describes a pool. Match their complete shape, allowing optional handles.
// Keep the full SM8450 trust UI span and K60 ramoops out of usable memory
// even if the vendor tree does not repeat their fixed reservations.
STATIC
BOOLEAN
ExcludeMarker (
  CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name, DDR_LIST *List, MONDRIAN_DDR_MAP *Map
  )
{
  INT32  Offset, Size;
  UINT32 Marker;
  UINT32 Seen = 0;

  if (Name == NULL || FdtFirstSubnode (Fdt, Node) != -FDT_ERR_NOTFOUND) {
    return FALSE;
  }
  if (AsciiStrCmp (Name, "trust_ui_vm_region@e0b00000") == 0) {
    Marker = DDR_MARKER_TRUST_UI;
  } else if (AsciiStrCmp (Name, "ramoops_region") == 0) {
    Marker = DDR_MARKER_RAMOOPS;
  } else {
    return FALSE;
  }

  if ((Map->Markers & Marker) != 0) {
    return FALSE;
  }
  for (Offset = FdtFirstPropertyOffset (Fdt, Node); Offset >= 0;
       Offset = FdtNextPropertyOffset (Fdt, Offset)) {
    CONST FDT_PROPERTY *Prop = FdtGetPropertyByOffset (Fdt, Offset, &Size);
    CONST CHAR8        *Key;
    CONST UINT32       *Cells;
    UINT32              Bit;

    if (Prop == NULL) {
      return FALSE;
    }
    Key = FdtGetString (Fdt, Fdt32ToCpu (Prop->NameOffset), NULL);
    if (Key == NULL) {
      return FALSE;
    }
    Cells = (CONST UINT32 *)Prop->Data;
    if (Size == 4 && (AsciiStrCmp (Key, "phandle") == 0 || AsciiStrCmp (Key, "linux,phandle") == 0)) {
      continue;
    }
    if (Marker == DDR_MARKER_TRUST_UI) {
      if (Size != 0 || AsciiStrCmp (Key, "no-map") != 0) {
        return FALSE;
      }
      Bit = BIT0;
    } else if (AsciiStrCmp (Key, "compatible") == 0 && Size == sizeof ("ramoops") &&
               CompareMem (Prop->Data, "ramoops", sizeof ("ramoops")) == 0) {
      Bit = BIT0;
    } else if (AsciiStrCmp (Key, "alloc-ranges") == 0 && Size == 16 &&
               ReadPair (Cells) == 0 && ReadPair (Cells + 2) == MAX_UINT64) {
      Bit = BIT1;
    } else if (AsciiStrCmp (Key, "mem-type") == 0 && Size == 4 && Fdt32ToCpu (*Cells) == 2) {
      Bit = BIT2;
    } else {
      return FALSE;
    }
    if ((Seen & Bit) != 0) {
      return FALSE;
    }
    Seen |= Bit;
  }

  if (Offset != -FDT_ERR_NOTFOUND) {
    return FALSE;
  }
  if (Marker == DDR_MARKER_TRUST_UI) {
    if (Seen != BIT0 || !Exclude (List, 0xE0B00000, 0x4AF3000)) {
      return FALSE;
    }
  } else if (Seen != (BIT0 | BIT1 | BIT2) || !Exclude (List, 0xA7000000, 0x400000)) {
    return FALSE;
  }
  Map->Markers |= Marker;
  return TRUE;
}

STATIC
BOOLEAN
RejectReservation (MONDRIAN_DDR_MAP *Map, CONST CHAR8 *Name)
{
  if (Name == NULL || *Name == '\0') {
    Name = "unnamed node";
  }
  for (UINTN I = 0; I + 1 < sizeof (Map->Rejected) && Name[I] != '\0'; ++I) {
    Map->Rejected[I] = (Name[I] >= ' ' && Name[I] <= '~') ? Name[I] : '?';
  }
  return FALSE;
}

STATIC
BOOLEAN
ExcludeReservations (CONST VOID *Fdt, DDR_LIST *List, MONDRIAN_DDR_MAP *Map)
{
  INTN          Count = FdtGetNumberOfReserveMapEntries (Fdt);
  INT32         Root, Node, Size;
  CONST UINT32 *Cells;
  UINT64        Base, Length;

  if (Count < 0 || Count > 256) {
    return RejectReservation (Map, "reserve map count");
  }

  for (INTN I = 0; I < Count; ++I) {
    if (FdtGetReserveMapEntry (Fdt, I, &Base, &Length) != 0 || !Exclude (List, Base, Length)) {
      return RejectReservation (Map, "reserve map entry");
    }
  }

  // A restricted boot range is not a complete map.
  Node = FdtPathOffset (Fdt, "/chosen");
  if (Node >= 0 && FdtGetProp (Fdt, Node, "linux,usable-memory-range", &Size) != NULL) {
    return RejectReservation (Map, "linux,usable-memory-range");
  }

  Root = FdtPathOffset (Fdt, "/reserved-memory");
  if (Root < 0) {
    return Root == -FDT_ERR_NOTFOUND || RejectReservation (Map, "reserved-memory path");
  }

  if (!TwoCells (Fdt, Root, "#address-cells") || !TwoCells (Fdt, Root, "#size-cells") ||
      FdtGetProp (Fdt, Root, "ranges", &Size) == NULL || Size != 0) {
    return RejectReservation (Map, "reserved-memory cells/ranges");
  }

  for (Node = FdtFirstSubnode (Fdt, Root); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
    CONST CHAR8 *Name = FdtGetName (Fdt, Node, NULL);

    Cells = FdtGetProp (Fdt, Node, "reg", &Size);
    if (Cells == NULL) {
      if (Size != -FDT_ERR_NOTFOUND) {
        return RejectReservation (Map, Name);
      }
      // A size-only, unplaced Linux pool has no fixed address.
      Cells = FdtGetProp (Fdt, Node, "size", &Size);
      if (Cells != NULL && Size == 8 && ReadPair (Cells) != 0) {
        continue;
      }
      if (Size != -FDT_ERR_NOTFOUND || !ExcludeMarker (Fdt, Node, Name, List, Map)) {
        return RejectReservation (Map, Name);
      }
      continue;
    }

    if (Size <= 0 || Size % 16 != 0) {
      return RejectReservation (Map, Name);
    }

    for (; Size > 0; Size -= 16, Cells += 4) {
      if (!Exclude (List, ReadPair (Cells), ReadPair (Cells + 2))) {
        return RejectReservation (Map, Name);
      }
    }
  }

  return Node == -FDT_ERR_NOTFOUND || RejectReservation (Map, "reserved-memory child");
}

// ABL can pass a default cmdline even when the panel was changed.
// Reject ambiguous or unterminated tokens. Match only full DT node names.
STATIC UINT32
PanelHint (CONST VOID *Fdt, MONDRIAN_DDR_MAP *Map)
{
  CONST CHAR8 Prefix[] = "msm_drm.dsi_display0=";
  STATIC CONST CHAR8 Names[][48] = {
    "qcom,mdss_dsi_m11a_42_02_0a_dsc_cmd",
    "qcom,mdss_dsi_l2s_42_02_0b_dsc_cmd",
    "qcom,mdss_dsi_l1_38_0c_0a_dsc_cmd",
    "qcom,mdss_dsi_l2s_38_0c_0a_dsc_cmd"
  };
  CONST UINT32 Id[] = {0x42020a,0x42020b,0x380c0a,0x380c0a};
  INT32 N = FdtPathOffset (Fdt, "/chosen"), Size;
  if (N < 0) return 0;
  CONST CHAR8 *S = FdtGetProp (Fdt,N,"bootargs",&Size);
  if (!S || Size < 2 || Size > 8192 || S[Size-1]) return 0;
  UINT32 Found = 0;
  for (INT32 I=0; I<Size-1;) {
    if (S[I]==' ' || S[I]=='\t') { ++I; continue; }
    INT32 Start=I;
    while (I<Size-1 && S[I]!=' ' && S[I]!='\t') {
      if (!S[I]) return 0;
      ++I;
    }
    if (I-Start < (INT32)sizeof(Prefix)-1 ||
        CompareMem (S+Start,Prefix,sizeof(Prefix)-1)) continue;
#if MONDRIAN_KPRB
    if (Found || I-Start >= (INT32)sizeof(Map->PanelArg)) {
      ZeroMem (Map->PanelArg,sizeof(Map->PanelArg));
      return 0;
    }
    for (INT32 J=Start; J<I; ++J)
      if (S[J]<33 || S[J]>126) return 0;
    CopyMem (Map->PanelArg,S+Start,I-Start);
#else
    (VOID)Map;
    if (Found) return 0;
#endif
    Start += sizeof(Prefix)-1;
    INT32 End=I;
    if (End>Start && S[End-1]==':') --End;
    for (UINTN J=0; J<ARRAY_SIZE(Id); ++J)
      if (AsciiStrLen(Names[J])==(UINTN)(End-Start) &&
          !CompareMem(S+Start,Names[J],End-Start)) Found=Id[J];
    if (!Found) return 0;
  }
  return Found;
}

UINT32
MondrianReadBanks (
  IN  CONST VOID        *Fdt,
  IN  UINTN             Available,
  OUT MONDRIAN_DDR_MAP  *Map,
  OUT DDR_LIST          *Extra
  )
{
  // The low bank has fixed firmware, modem and TrustZone allocations.
  // Include only gaps from the board map. Keep ABL staging, the display,
  // RMTFS, trusted VMs, SMEM and the existing DXE heap out of this list.
  // The WinPE build has no XNU payload at 0xBB000000.
  STATIC CONST DDR_SPAN Low[] = {
    { 0x80640000, 0x80800000 },
    { 0x808F4000, 0x80900000 },
    { 0x85200000, 0x85700000 },
    { 0x85E00000, 0x88000000 },
    { 0x8B91C000, 0x8BA00000 },
    { 0xA2E00000, 0xA6B80000 },
    { 0xA6E40000, 0xA6F00000 },
    { 0xBAB00000, 0xC7000000 }
  };

  ZeroMem (Map, sizeof (*Map));
  ZeroMem (Extra, sizeof (*Extra));
  if (Fdt == NULL || ((UINTN)Fdt & 7) != 0 || Available < sizeof (FDT_HEADER) ||
      fdt_check_full (Fdt, MIN (Available, SIZE_2MB)) != 0) {
    return DdrInvalidFdt;
  }

  if (!CheckBanks (Fdt, Map)) {
    return DdrWrongBanks;
  }

  CopyMem (Extra->Ranges, Low, sizeof (Low));
  Extra->Count = ARRAY_SIZE (Low);
  for (UINTN I = 1; I < MONDRIAN_BANKS; ++I) {
    Extra->Ranges[Extra->Count++] = mBanks[I];
  }

  if (!ExcludeReservations (Fdt, Extra, Map)) {
    return DdrBadReservations;
  }

  CopyMem (Map->Banks, mBanks, sizeof (mBanks));
  Map->PanelHint = PanelHint (Fdt, Map);
  return DdrFull;
}
