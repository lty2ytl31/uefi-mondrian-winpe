// SPDX-License-Identifier: BSD-2-Clause-Patent
// Conventional Type 0 config space only. PCI offsets and masks follow
// linux/pci_regs.h (PCI_CAPABILITY_LIST, PM_CTRL, MSI_FLAGS, MSIX_FLAGS).
// All reads use the same fault-guarded, read-only CFG0 path as S18.
STATIC CHAR16 CapLine[52];

STATIC BOOLEAN CaptureCapabilities (VOID)
{
  UINT32 V, Bar, Pin, Cmd, Ptr = 0;
  UINT32 Last = Log.Last, Value = Log.Value;
  UINT64 Used = 0;
  CHAR16 Msi[16] = L"-", Msix[6] = L"-", Pm[2] = L"-";
  if (!Read (DBI+4,&Cmd) || (Cmd & 7) != 2 ||
      !Read (CFG+0x0c,&V) || (V & 0x007f0000U) ||
      !Read (CFG+0x10,&Bar) || !Read (CFG+0x3c,&V)) return FALSE;
  Pin = (V >> 8) & 0xff;
  if (Pin > 4 || !Read (CFG+4,&V) || (V & 7)) return FALSE;
  if (V & BIT20) {
    if (!Read (CFG+0x34,&V) || !(V & 0xff)) return FALSE;
    Ptr = V & 0xff;
  }
  // At most 48 DWORDs. Reject wrap, cycles, overlap and truncated
  // known structures before following the next pointer or reading PMCSR.
  for (UINT32 Hops = 0; Ptr; ++Hops) {
    if (Hops >= 48 || Ptr < 0x40 || Ptr > 0xfc || (Ptr & 3) ||
        (Used & LShiftU64 (1,Ptr/4)) || !Read (CFG+Ptr,&V)) return FALSE;
    UINT32 Id = V & 0xff, Next = (V >> 8) & 0xff, Ctrl = V >> 16;
    UINT32 Words = 1;
    if (Id == 1) Words = 2;
    if (Id == 5) Words = 3 + !!(Ctrl & BIT7) + ((Ctrl & BIT8) ? 2 : 0);
    if (Id == 0x11) Words = 3;
    if (Ptr + Words*4 > 0x100) return FALSE;
    UINT64 Mask = LShiftU64 ((1U << Words)-1,Ptr/4);
    if (Used & Mask) return FALSE;
    Used |= Mask;
    if (Id == 1) {
      if (Pm[0] != L'-' || !Read (CFG+Ptr+4,&V)) return FALSE;
      Pm[0] = (CHAR16)(L'0'+(V & 3));
    } else if (Id == 5) {
      UINT32 Mmc = (Ctrl >> 1) & 7, Mme = (Ctrl >> 4) & 7;
      if (Msi[0] != L'-' || Mmc > 5 || Mme > Mmc) return FALSE;
      UnicodeSPrint (Msi,sizeof (Msi),L"%u/%u/%u%c",1U << Mmc,1U << Mme,
                     (Ctrl & BIT7) ? 64 : 32,(Ctrl & BIT0) ? L'+' : L'-');
    } else if (Id == 0x11) {
      if (Msix[0] != L'-') return FALSE;
      UnicodeSPrint (Msix,sizeof (Msix),L"%u",(Ctrl & 0x7ff)+1);
    }
    Ptr = Next;
  }
  // BAR0 is the raw low DWORD including flags, never a size probe.
  CONST CHAR8 *Kind = (Bar & 1) ? "IO" : (Bar & 6) == 4 ? "64" :
                      (Bar & 6) == 2 ? "1M" : (Bar & 6) ? "??" : "32";
  UnicodeSPrint (CapLine,sizeof (CapLine),L"Wi-Fi M%s X%s B%a:%08x P%u D%s C%04x",
                 Msi,Msix,Kind,Bar,Pin,Pm,Cmd & 0xffff);
  // The photo-only diagnostic does not change successful KWFI records.
  Log.Last = Last;
  Log.Value = Value;
  return TRUE;
}
