// SPDX-License-Identifier: BSD-2-Clause-Patent
// linux-mondrian 5655859: sm8475-xiaomi-mondrian-wifi.dtsi:54-175,
// qcom-rpmh-regulator.c and rpmh-rsc.c:157-194. Voltage in mV,
// rounded UP to the PMIC step. Never request a disable or change mode.
#define RSC  0x17a20000U
#define IRQ  (RSC + 0xd04)
#define TCS  (RSC + 0xd00 + 2*0x2a0) // Active #2. Never use touch's slot 3.
#define DB_SIZE  0x20000
STATIC CONST struct { CHAR8 Name[8]; UINT32 Mv; } Supplies[] = {
  {"smpb10",1800}, {"smpb11",968}, {"smpb12",1352},
  {"smpe2",1012}, {"smpc1",1904}, {"ldoe7",2800},
  // Exclusions, not votes. Shared UFS PHY and touch rails.
  {"ldob5",0}, {"ldoc10",0}, {"ldoc2",0}
};

STATIC BOOLEAN DbReserved (VOID)
{
  EFI_PEI_HOB_POINTERS H;
  UINTN N = 0;
  for (H.Raw = GetHobList (); !END_OF_HOB_LIST (H); H.Raw = GET_NEXT_HOB (H)) {
    if (GET_HOB_TYPE (H) == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR &&
        H.ResourceDescriptor->ResourceType == EFI_RESOURCE_MEMORY_RESERVED &&
        H.ResourceDescriptor->PhysicalStart == 0x80860000 &&
        H.ResourceDescriptor->ResourceLength == DB_SIZE) ++N;
  }
  return N == 1;
}

STATIC BOOLEAN Resolve (CONST UINT8 *Db, UINT32 *Addr)
{
  UINT32 Start[8], End[8];
  if (!Db || !ReadUnaligned32 ((CONST UINT32 *)Db) ||
      ReadUnaligned32 ((CONST UINT32 *)(Db + 4)) != 0x0c0330db) return FALSE;
  for (UINTN I = 0; I < 8; ++I) {
    CONST UINT8 *H = Db + 8 + 16*I;
    UINT16 Group = ReadUnaligned16 ((CONST UINT16 *)H);
    if (!Group) break;
    Start[I] = 144 + ReadUnaligned16 ((CONST UINT16 *)(H + 2));
    End[I] = Start[I] + 24*ReadUnaligned16 ((CONST UINT16 *)(H + 6));
    if (End[I] > DB_SIZE) return FALSE;
    for (UINTN J = 0; J < I; ++J)
      if (Start[I] < End[J] && End[I] > Start[J]) return FALSE;
    for (UINT32 P = Start[I]; P < End[I]; P += 24) {
      for (UINTN J = 0; J < ARRAY_SIZE (Supplies); ++J) {
        if (CompareMem (Db+P, Supplies[J].Name, 8)) continue;
        if (Group != 4 || Addr[J]) return FALSE;
        Addr[J] = ReadUnaligned32 ((CONST UINT32 *)(Db+P+16));
        if ((Addr[J] & 0xffff000f) != 0x40000) return FALSE;
      }
    }
  }
  for (UINTN I = 0; I < ARRAY_SIZE (Supplies); ++I) {
    if (!Addr[I]) return FALSE;
    for (UINTN J = 0; J < I; ++J) if (Addr[I] == Addr[J]) return FALSE;
  }
  return TRUE;
}

// No IRQ enable change, no wake/sleep sets. Do not take over a live or
// pending transaction. Require a fresh completion, not stale CMD_STATUS.
STATIC BOOLEAN Vote (UINT32 Address, UINT32 Value, UINT32 Off, UINT32 Cmd)
{
  UINT32 Saved[3], Ctrl = TCS + Off + 4, Reg = TCS + Cmd;
  UINT32 V, Irq, Status, Busy;
  BOOLEAN Seen = FALSE, Done = FALSE, Triggered = FALSE;
  if (!Read (IRQ, &Irq) || (Irq & BIT2) || !Read (IRQ-4, &V) || (V & BIT2)) return FALSE;
  for (UINTN I = 0; I < 3; ++I) {
    UINT32 Slot = RSC + 0xd00 + 0x2a0*I + Off;
    if (!Is (Slot+8, 1) || !Is (Slot+12, 0) || !Is (Slot+4, 0)) return FALSE;
  }
  if (!Is (Ctrl-4, 0)) return FALSE;
  for (UINTN I = 0; I < 3; ++I)
    if (!Read (Reg+4*I, &Saved[I])) return FALSE;
  Perf->WifiDirty = TRUE;
  if (!Set (Reg, 0x10108) || !Set (Reg+4, Address) || !Set (Reg+8, Value) ||
      !Set (Ctrl-4, 1) || !Set (Ctrl+8, 1) || !Set (Ctrl, BIT16)) goto Restore;
  Triggered = Write (Ctrl, BIT16 | BIT24);
  if (!Triggered) goto Dirty; // a fault does not prove the trigger was suppressed
  // 10 ms normal wait, then drain only. A late completion is a failure.
  for (UINTN I = 0; I < 10000; ++I) {
    if (!Read (Reg+12, &Status) || !Read (Ctrl+4, &Busy) || !Read (IRQ, &Irq)) break;
    if (!Busy || (Status & 0x10100) != 0x10100) Seen = TRUE;
    else if (Busy == 1 && (Seen || (Irq & BIT2))) {
      Done = I < 1000;
      Triggered = FALSE;
      break;
    }
    MicroSecondDelay (10);
  }
  if (Triggered) {
    // Never overwrite AOP-owned commands. Keep this slot quarantined.
    Log.Pending = 1;
    return FALSE;
  }
Restore:
  if (!Is (Ctrl+4, 1) || !Set (Ctrl, BIT16) || !Set (Ctrl, 0) ||
      !Set (Ctrl+8, 0) || !Set (Ctrl-4, 0)) goto Dirty;
  for (UINTN I = 0; I < 3; ++I)
    if (!Set (Reg+4*I, Saved[I])) goto Dirty;
  if (!Read (IRQ, &Irq) || ((Irq & BIT2) && !Write (IRQ+4, BIT2)) ||
      !Wait (IRQ, BIT2, 0, 1000)) goto Dirty;
  Perf->WifiDirty = FALSE;
  return Done;
Dirty:
  Log.Pending = 1;
  return FALSE;
}

STATIC BOOLEAN Rails (UINT32 *Addr)
{
  UINT32 Rev, Cap;
  if (!Read (RSC, &Rev) || !Read (RSC+12, &Cap)) return FALSE;
  Rev = (Rev >> 8) & 0xffff;
  if ((Rev != 0x207 && (Rev >> 8) != 3) || ((Cap >> 12) & 63) < 8 ||
      (Cap >> 27) < 3 || (Cap >> 27) > 16) return FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (Supplies); ++I) {
    if (!Supplies[I].Mv) continue;
    for (UINTN J = 0; J < 2; ++J) {
      EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
      BOOLEAN Ok = Vote (Addr[I]+4*J, J ? 1 : Supplies[I].Mv,
                         Rev == 0x207 ? 16 : 32, Rev == 0x207 ? 48 : 52);
      gBS->RestoreTPL (Old);
      if (!Ok) return FALSE;
      ++Log.Votes;
    }
  }
  return TRUE;
}
