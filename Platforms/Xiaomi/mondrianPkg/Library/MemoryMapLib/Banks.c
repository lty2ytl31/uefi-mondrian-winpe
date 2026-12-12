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

STATIC
BOOLEAN
ExcludeReservations (CONST VOID *Fdt, DDR_LIST *List)
{
  INTN          Count = FdtGetNumberOfReserveMapEntries (Fdt);
  INT32         Root, Node, Size;
  CONST UINT32 *Cells;
  UINT64        Base, Length;

  if (Count < 0 || Count > 256) {
    return FALSE;
  }

  for (INTN I = 0; I < Count; ++I) {
    if (FdtGetReserveMapEntry (Fdt, I, &Base, &Length) != 0 || !Exclude (List, Base, Length)) {
      return FALSE;
    }
  }

  // A restricted boot range is not a complete map.
  Node = FdtPathOffset (Fdt, "/chosen");
  if (Node >= 0 && FdtGetProp (Fdt, Node, "linux,usable-memory-range", &Size) != NULL) {
    return FALSE;
  }

  Root = FdtPathOffset (Fdt, "/reserved-memory");
  if (Root < 0) {
    return Root == -FDT_ERR_NOTFOUND; // Normal for the small boot DTB
  }

  if (!TwoCells (Fdt, Root, "#address-cells") || !TwoCells (Fdt, Root, "#size-cells") ||
      FdtGetProp (Fdt, Root, "ranges", &Size) == NULL || Size != 0) {
    return FALSE;
  }

  for (Node = FdtFirstSubnode (Fdt, Root); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
    Cells = FdtGetProp (Fdt, Node, "reg", &Size);
    if (Cells == NULL) {
      // A size-only, unplaced Linux pool has no fixed address. Do not
      // assume that an unknown or truncated reservation is such a pool.
      if (FdtGetProp (Fdt, Node, "size", &Size) == NULL || Size != 8) {
        return FALSE;
      }
      continue;
    }

    if (Size <= 0 || Size % 16 != 0) {
      return FALSE;
    }

    for (; Size > 0; Size -= 16, Cells += 4) {
      if (!Exclude (List, ReadPair (Cells), ReadPair (Cells + 2))) {
        return FALSE;
      }
    }
  }

  return Node == -FDT_ERR_NOTFOUND;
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

  if (!ExcludeReservations (Fdt, Extra)) {
    return DdrBadReservations;
  }

  CopyMem (Map->Banks, mBanks, sizeof (mBanks));
  return DdrFull;
}
