// SPDX-License-Identifier: BSD-2-Clause-Patent
// SMMUv2 short-lived platform ownership, based on arm-smmu.c (v6.12,
// arm_smmu_write_context_bank). Never use TYPE_BYPASS for a PCI device.
// The WLAN driver cannot use arbitrary OS buffers with this diagnostic domain.
#include <Library/CacheMaintenanceLib.h>
#include <Library/K60SmmuBanks.h>
#define WIFI_SID 0x1c01U
#define WIFI_SMR (BIT31 | WIFI_SID)
#define WIFI_ITS 0x17150000U
#define WIFI_PAGES 6
#define WIFI_SCTLR_M BIT0
// AArch64 S1: CFRE, AFE, TRE, M. No inherited fault IRQ/stall.
// Request the optional ASID namespace hint as Linux does for stage 1.
#define WIFI_SCTLR_ACTIVE (BIT5 | BIT2 | BIT1 | WIFI_SCTLR_M)
#define WIFI_ASIDPNE BIT12
#define WIFI_SCTLR_REQUEST (WIFI_SCTLR_ACTIVE | WIFI_ASIDPNE)
// IHI 0062D.c 16.5.38: TG1=00 is reserved and may read back
// normalized, even when walks are disabled. Give both halves a legal
// 4 KiB granule and 32-bit size, EPD1=1, A1=0, TTBR0 WBWA/ISH.
#define WIFI_TCR (BIT31 | BIT23 | (32U << 16) | 0x3520U)
#define WIFI_TCR_TG1 (BIT31 | BIT30)
#define WIFI_TCR2 0x38010U // SEP=7, 16-bit ASID, PA size 32 bits
#define WIFI_TCR2_TBI (BIT6 | BIT5)
typedef struct {
  UINT32 Ubs, ActiveTcr2, ActiveHint;
  // Immutable reference for every live platform route, including UFS.
  UINT32 Id0, Id1, Id2, Cr, Ufs, Match[128], Route[128];
  UINT32 Smr, S2, Bank, Cb, Cbar, Cba2r;
  UINT32 OldMatch, OldRoute, OldAttr, OldMode, OldSctlr, OldTcr, OldTcr2, OldMair;
  EFI_PHYSICAL_ADDRESS Pool;
  BOOLEAN Prepared, Routed, Valid;
} WIFI_DOMAIN;
STATIC WIFI_DOMAIN Domain;
STATIC BOOLEAN NoFreeBank;

// IHI 0062D.c 16.5.39: TBI only affects inputs with a full 64-bit tag.
// Keep requesting TBI=0. MMU-500 has 49 input bits (DDI 0517E, 2-18);
// mondrian CB5 reads both bits as one. Accept only that normalization
// on a confirmed <=49-bit upstream bus, including during restoration.
// Pin the actual value for every subsequent check of the active domain.
STATIC BOOLEAN ProgramTcr2 (WIFI_DOMAIN *D, UINT32 Wanted, UINT32 *Actual)
{
  UINT32 V;
  if (!Write (D->Cb+0x10,Wanted) || !Read (D->Cb+0x10,&V)) return FALSE;
  if (V != Wanted && (D->Ubs > 5 || V != (Wanted | WIFI_TCR2_TBI)))
    return FALSE;
  *Actual = V;
  return TRUE;
}

// IHI 0062D.c 16.5.9. FORMAT is synthesized, not a latched fault.
// Never acknowledge someone else's W1C faults, resume a stalled transaction,
// or replay an FSR snapshot. Treat unrecognized bits as unsafe as well.
#define WIFI_FSR_FORMAT (BIT10 | BIT9)
#define WIFI_FSR_W1C    (BIT31 | 0x1feU)
#define WIFI_FSR_FAULT  (BIT30 | WIFI_FSR_W1C)
STATIC BOOLEAN QuietStatus (UINT32 Status)
{
  return !(Status & WIFI_FSR_FAULT) &&
         !(Status & ~(WIFI_FSR_FORMAT | WIFI_FSR_FAULT));
}

STATIC BOOLEAN QuietBank (UINT32 C)
{
  UINT32 Status;
  return Read (C+0x58,&Status) && QuietStatus (Status);
}

// IRPTNDX can be hardwired on v2. Preserve the dedicated IRQ number;
// verify all other CBAR bits, including VMID and translation type.
STATIC UINT32 ActiveAttr (WIFI_DOMAIN *D)
{
  return (D->OldAttr & 0xff000000U) | 0x1f300U;
}

// 16.5.29: AFE/TRE are UNK/SBOP under VA64. NSCFG is UNK/SBZP
// in a non-secure bank. All other bypass attributes below only apply
// to M=0. Check the original ASIDPNE on both idle and restore reads.
#define WIFI_SCTLR_BYPASS 0x3fdfc000U // [29:22], [20:14]
STATIC BOOLEAN SavedControl (WIFI_DOMAIN *D)
{
  UINT32 V, Ignore = BIT29 | BIT28;
  if (D->OldMode & BIT0) Ignore |= BIT2 | BIT1;
  return Read (D->Cb,&V) && !((V ^ D->OldSctlr) & ~Ignore);
}

// IHI 0062D.c 1.6, 16.5.29: ASIDPNE only hints at exclusion from
// broadcast invalidations. SyncBank uses local TLBIASID and nG leaves.
// SM8475 CB5 reads 0x27 after writing 0x1027. Allow a missing hint only
// on first activation of a bank where it was already clear. Pin the
// observed bit before binding the stream and across ACPI callbacks.
STATIC BOOLEAN ActiveControl (WIFI_DOMAIN *D, BOOLEAN First)
{
  UINT32 V;
  if (!Is (D->Cba2r,1) || !Read (D->Cb,&V)) return FALSE;
  if (First) {
    D->ActiveHint = V & WIFI_ASIDPNE;
    if (!D->ActiveHint && (D->OldSctlr & WIFI_ASIDPNE)) return FALSE;
  }
  return ((V ^ (WIFI_SCTLR_ACTIVE | D->ActiveHint)) &
          ~(WIFI_SCTLR_BYPASS | BIT2 | BIT1)) == 0;
}

STATIC BOOLEAN SelectBank (WIFI_DOMAIN *D)
{
  UINT32 Id1, Id2, I;
  K60_SMMU_BANKS Banks;
  BOOLEAN Used[K60_SMMU_CB_MAX] = {FALSE};
  if (!Isolated () || !(Log.Sctl & BIT10) || !(Log.Id0 & BIT30) ||
      !Read (SMMU+0x24,&Id1) || !K60DecodeBanks (Id1,&Banks) ||
      !Read (SMMU+0x28,&Id2) || !K60Has4kTables (Id2)) return FALSE;
  // IDR2.UBS is independent of PASize and SEP. 6..14 are reserved.
  D->Ubs = (Id2 >> 8) & 15;
  if (D->Ubs > 5 && D->Ubs != 15) return FALSE;
  // NUMSMRG and NUMCB are independent limits. A valid S2CR may use
  // any implemented CB, including a stage-2-only one.
  D->Id0 = Log.Id0;
  D->Id1 = Id1;
  D->Id2 = Id2;
  D->Cr = Log.Sctl;
  if ((D->Id0 & BIT15) && (Id2 & 0x07ff0000U)) return FALSE;
  UINT32 Count = Log.Id0 & 255;
  for (I = 0; I < Count; ++I) {
    UINT32 M, R;
    if (!Read (SMMU+0x800+4*I,&M) || !Read (SMMU+0xc00+4*I,&R)) return FALSE;
    D->Match[I] = M;
    D->Route[I] = R;
    if (M & BIT31) {
      // SEC ArmSmmuSetIdentityStream(0xe0): exact UFS match with
      // native bypass or a translated identity bank. An all-zero
      // S2CR is indistinguishable from filtered reads; fail closed.
      if (!((M ^ 0xe0U) & 0x7fff & ~(M >> 16))) {
        if (D->Ufs || M != (BIT31|0xe0U) || !R || (R & BIT17)) return FALSE;
        D->Ufs = SMMU+0x800+4*I;
      }
      if ((R & 0x30000) == 0x30000) return FALSE;
      if (!((M ^ WIFI_SID) & 0x7fff & ~(M >> 16))) return FALSE;
      if (!(R & 0x30000)) {
        if ((R & 255) >= Banks.Count) return FALSE;
        Used[R & 255] = TRUE;
      }
    } else if (M == WIFI_SID || (!D->Smr && M == 0)) {
      D->Smr = SMMU+0x800+4*I;
      D->S2 = D->Smr+0x400;
      D->OldMatch = M;
      D->OldRoute = R;
    }
  }
  if (!D->Smr || !D->Ufs) return FALSE;
  // Require the SEC free-bank marker, an empty context, and no other
  // translation referencing it. Never commandeer an active/secure bank.
  for (I = Banks.Count; I > Banks.First; ) {
    --I;
    if (Used[I]) continue;
    D->Bank = I;
    D->Cb = SMMU+K60_SMMU_CB_OFFSET+4096*I;
    D->Cbar = SMMU+0x1000+4*I;
    D->Cba2r = D->Cbar+0x800;
    if (!Read (D->Cbar,&D->OldAttr)) return FALSE;
    if ((D->OldAttr & 0x304ff) != 0x100ff) continue; // also exclude HYPC/E2HC
    // IHI 0062D.c section 16.5.29: M alone controls translation. SEC clears
    // TTBRs/TCR, not SCTLR (mondrian observed 0x0a9f00e0). M=0 can
    // still be an identity path, hence the live S2CR check above.
    if (!Read (D->Cb,&D->OldSctlr)) return FALSE;
    if (D->OldSctlr & WIFI_SCTLR_M) continue;
    // SEC explicitly writes zero to both TTBRs and TCR. Nonzero ASID,
    // base or walk configuration is not a free-bank marker.
    STATIC CONST UINT32 Empty[] = {0x20,0x24,0x28,0x2c};
    UINT32 J, V;
    for (J = 0; J < ARRAY_SIZE (Empty); J++) {
      if (!Read (D->Cb+Empty[J],&V)) return FALSE;
      if (V) break;
    }
    if (J != ARRAY_SIZE (Empty)) continue;
    if (!Read (D->Cba2r,&D->OldMode)) return FALSE;
    if (D->OldMode & BIT1) continue; // MONC
    // Only an AArch64 SEC zero write can read back a normalized TG1.
    if (!Read (D->Cb+0x30,&D->OldTcr)) return FALSE;
    if (D->OldTcr & ~((D->OldMode & BIT0) ? WIFI_TCR_TG1 : 0U)) continue;
    if (!Read (D->Cb+0x58,&V)) return FALSE;
    if (!QuietStatus (V)) continue;
    return Read (D->Cb+0x10,&D->OldTcr2) &&
           Read (D->Cb+0x38,&D->OldMair);
  }
  NoFreeBank = TRUE;
  return FALSE;
}

// Six reserved pages below 4GiB: L1, two L2/L3 pairs, one scratch page.
// Two identity leaves only, never map the page tables themselves.
STATIC __attribute__((noinline)) BOOLEAN BuildIdentity (WIFI_DOMAIN *D)
{
  EFI_PHYSICAL_ADDRESS Base = MAX_UINT32;
  if (EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress,EfiReservedMemoryType,
                                     WIFI_PAGES,&Base))) return FALSE;
  D->Pool = Base;
  if (Base < 0x80000000 || Base > 0xffffa000 || (Base & 4095)) return FALSE;
  UINT64 *Pt = (UINT64 *)(UINTN)Base;
  ZeroMem (Pt,WIFI_PAGES*4096);
  for (UINT32 I = 0; I < 2; ++I) {
    UINT32 Va = I ? WIFI_ITS : (UINT32)Base+5*4096;
    UINT64 *L2 = Pt+512*(1+2*I), *L3 = L2+512;
    Pt[Va >> 30] = (UINTN)L2 | 3;
    L2[(Va >> 21)&511] = (UINTN)L3 | 3;
    // UXN, PXN, nG, AF, RW, page. Attr1 Normal WB ISH, Attr0 Device OSH.
    L3[(Va >> 12)&511] = (UINT64)Va | BIT54 | BIT53 | BIT11 | BIT10 |
                         BIT6 | (I ? 0x203 : 0x307);
  }
  WriteBackDataCacheRange (Pt,WIFI_PAGES*4096);
  __asm__ volatile ("dsb sy" ::: "memory");
  return TRUE;
}

STATIC BOOLEAN SyncBank (WIFI_DOMAIN *D)
{
  // Local TLBIASID only. Both leaves are nG. Like qcom_smmu_tlb_sync,
  // spin briefly then back off for at most ~1 s. RcStore uses W1 (not
  // WZR, which some Qualcomm hypervisors mishandle) plus DSB SY.
  if (!Write (D->Cb+0x610,D->Bank) || !Write (D->Cb+0x7f0,0)) return FALSE;
  for (UINT32 Delay=1; ; Delay <<= 1) {
    for (UINT32 I=0; I<10; I++) {
      UINT32 Status;
      if (!Read (D->Cb+0x7f4,&Status)) return FALSE;
      if (!(Status & BIT0)) return TRUE;
    }
    if (Delay >= 1000000U) return FALSE;
    MicroSecondDelay (Delay);
  }
}
// Do not infer ownership from a negative scan: use a positive, stable
// witness and pin the non-Wi-Fi matches through activation and teardown.
STATIC BOOLEAN Visible (WIFI_DOMAIN *D)
{
  return D->Ufs && Is (SMMU,D->Cr) && Is (SMMU+0x20,D->Id0) &&
         Is (SMMU+0x24,D->Id1) && Is (SMMU+0x28,D->Id2) &&
         Is (D->Ufs,BIT31|0xe0U) &&
         Is (D->Ufs+0x400,D->Route[(D->Ufs-SMMU-0x800)/4]);
}

// No other live stream may point at this CB, even while M is clear.
// Never disable a bank taken over by a different stream during setup.
STATIC BOOLEAN Unreferenced (WIFI_DOMAIN *D)
{
  if (!Visible (D)) return FALSE;
  for (UINT32 I=0; I<(D->Id0 & 255); ++I) {
    UINT32 M, R, A = SMMU+0x800+4*I;
    if (!Read (A,&M) || M != D->Match[I]) return FALSE;
    if (!(M & BIT31)) continue;
    if (!Read (A+0x400,&R) || R != D->Route[I] || (!(R & 0x30000) && (R & 255)==D->Bank))
      return FALSE;
  }
  return TRUE;
}

STATIC BOOLEAN RouteIntact (WIFI_DOMAIN *D)
{
  // Recheck the routing and translation regime after programming and just
  // before publishing PCI0. SID 1c00 remains denied. No global bypass.
  if (!Visible (D)) return FALSE;
  for (UINT32 I=0; I<(D->Id0 & 255); ++I) {
    UINT32 M, R, A = SMMU+0x800+4*I;
    if (!Read (A,&M) || (A != D->Smr && M != D->Match[I])) return FALSE;
    if (!(M & BIT31) || A==D->Smr) continue;
    if (!((M ^ WIFI_SID) & 0x7fff & ~(M >> 16)) ||
        !Read (A+0x400,&R) || R != D->Route[I] ||
        (!(R & 0x30000) && (R & 255)==D->Bank) ||
        (!((M ^ 0x1c00) & 0x7fff & ~(M >> 16)) && (R & 0x30000)!=0x20000))
      return FALSE;
  }
  return Is (SMMU,Log.Sctl) && Is (D->Smr,WIFI_SMR) && Is (D->S2,D->Bank) &&
         Is (D->Cbar,ActiveAttr (D)) && ActiveControl (D,FALSE) && Is (D->Cb+0x10,D->ActiveTcr2) &&
         Is (D->Cb+0x30,WIFI_TCR) && Is (D->Cb+0x38,0xff00) &&
         Is (D->Cb+0x20,(UINT32)D->Pool) && Is (D->Cb+0x24,D->Bank << 16) &&
         Is (D->Cb+0x28,0) && Is (D->Cb+0x2c,0) && QuietBank (D->Cb) &&
         Is (PARF+0x2000+21*4,0x01000100);
}
STATIC BOOLEAN MapEndpoint (WIFI_DOMAIN *D)
{
  // AllocatePages may dispatch other users of the shared SMMU. Recheck
  // all live stream references and the complete idle state before writing.
  WIFI_DOMAIN Check = {0};
  if (!SelectBank (D) || !BuildIdentity (D) || !SelectBank (&Check) ||
      Check.Id0 != D->Id0 || Check.Id1 != D->Id1 || Check.Id2 != D->Id2 ||
      Check.Cr != D->Cr || Check.Ufs != D->Ufs ||
      Check.Ubs != D->Ubs || Check.Bank != D->Bank || Check.Smr != D->Smr ||
      Check.OldMatch != D->OldMatch || Check.OldRoute != D->OldRoute ||
      Check.OldAttr != D->OldAttr || Check.OldMode != D->OldMode ||
      Check.OldTcr != D->OldTcr || Check.OldTcr2 != D->OldTcr2 ||
      Check.OldMair != D->OldMair || !Unreferenced (D) ||
      !SavedControl (D) || !QuietBank (D->Cb) ||
      !Is (D->Smr,D->OldMatch) || !Is (D->S2,D->OldRoute) || !Visible (D)) return FALSE;
  D->Prepared = TRUE;
  UINT32 C = D->Cb;
  // S1, 32-bit input/output, 4K granule, TTBR1 disabled. No fault IRQ.
  if (!Set (D->Cba2r,1) || !Set (D->Cbar,ActiveAttr (D)) ||
      !ProgramTcr2 (D,WIFI_TCR2,&D->ActiveTcr2) || !Set (C+0x30,WIFI_TCR) ||
      !Is (C+0x10,D->ActiveTcr2) ||
      !Set (C+0x24,D->Bank << 16) || !Set (C+0x20,(UINT32)D->Pool) ||
      !Set (C+0x38,0xff00) || !Is (C+0x28,0) || !Is (C+0x2c,0) ||
      !QuietBank (C) || !Write (C,WIFI_SCTLR_REQUEST) || !ActiveControl (D,TRUE) ||
      !SyncBank (D) || !Unreferenced (D) || !QuietBank (C) ||
      !ActiveControl (D,FALSE) ||
      !Is (C+0x10,D->ActiveTcr2) ||
      !Is (D->Smr,D->OldMatch) || !Is (D->S2,D->OldRoute)) return FALSE;
  D->Routed = TRUE;
  if (!Set (D->S2,D->Bank) || !Visible (D) || !Is (D->Smr,D->OldMatch)) return FALSE;
  D->Valid = TRUE;
  return Set (D->Smr,WIFI_SMR) && RouteIntact (D);
}
STATIC BOOLEAN RestoreDomain (WIFI_DOMAIN *D)
{
  UINT32 C = D->Cb, V;
  // Do not overwrite a replacement SMR, even if an earlier store failed.
  // Even if OldMatch was zero, require the live nonzero match before
  // detaching it. A refused store and a hidden live route look alike.
  if (D->Prepared && !Visible (D)) return FALSE;
  if (D->Valid && (!Is (D->Smr,WIFI_SMR) || !Is (D->S2,D->Bank) ||
                   !Set (D->Smr,D->OldMatch))) return FALSE;
  if (D->Routed && (!Is (D->Smr,D->OldMatch) || !Set (D->S2,D->OldRoute))) return FALSE;
  // Detach, drain and confirm M=0 before clearing TTBR0. Restore SCTLR
  // last in its original CBAR/CBA2R format, including the saved IRQ bits.
  // On uncertain ownership or failed readback retain the pool and stop EBS.
  // Refuse to reconfigure a faulted bank. In particular CBAR/CBA2R
  // writes can implicitly retry stalled transactions. Drain again after
  // M goes low before releasing translation memory (16.5.29).
  if (D->Prepared && (!Unreferenced (D) || !QuietBank (C) || !SyncBank (D) ||
      !QuietBank (C) ||
      !Write (C,0) || !Read (C,&V) || (V & WIFI_SCTLR_M) ||
      !SyncBank (D) || !QuietBank (C) || !Unreferenced (D) ||
      !Set (C+0x20,0) || !Set (C+0x24,0) || !QuietBank (C) ||
      !Set (D->Cbar,D->OldAttr) || !QuietBank (C) || !Set (D->Cba2r,D->OldMode) ||
      // Restore format-dependent registers in the original regime.
      !ProgramTcr2 (D,D->OldTcr2,&V) || !Set (C+0x30,D->OldTcr) ||
      !Set (C+0x38,D->OldMair) || !QuietBank (C) ||
      !Write (C,D->OldSctlr) || !SavedControl (D) ||
      !Is (C+0x10,V) || !QuietBank (C) ||
      // Re-read after all format and control changes, not just per-store.
      !Is (D->Cbar,D->OldAttr) || !Is (D->Cba2r,D->OldMode) ||
      !Is (C+0x20,0) || !Is (C+0x24,0) || !Is (C+0x28,0) || !Is (C+0x2c,0) ||
      !Is (C+0x30,D->OldTcr) || !Is (C+0x38,D->OldMair) ||
      !SavedControl (D) || !Unreferenced (D) ||
      !Is (D->Smr,D->OldMatch) || !Is (D->S2,D->OldRoute) || !Visible (D))) return FALSE;
  return !D->Pool || !EFI_ERROR (gBS->FreePages (D->Pool,WIFI_PAGES));
}
