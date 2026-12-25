// SPDX-License-Identifier: BSD-2-Clause-Patent
// V10 diagnostic only. No IRQ acknowledgement, lease or timing changes.
STATIC UINT64 FrameTicks(VOID) {
  UINT64 T;
  __asm__ volatile("isb\nmrs %0,cntpct_el0" : "=r"(T) :: "memory");
  return T;
}
STATIC VOID FrameTrace(UINT32 Hint) {
  STATIC CONST UINT16 C[]={0x9000,0x80a4,0x800c,0x8024,0x8028,0x8004};
  if (Hint!=0x42020a) return;
  for (UINTN I=0; I<ARRAY_SIZE(C); I++) {
    UINT32 V=*(volatile CONST UINT32 *)(UINTN)(0xaf00000+C[I]);
    if (V==MAX_UINT32 || (V&0x80000001)!=(I?1U:0x80000000U)) return;
  }
  volatile CONST UINT32 *R=(volatile CONST UINT32 *)0xae36000;
  if (*(volatile CONST UINT32 *)0xae00000!=0x80050000 || !(R[0x284/4]&1)) return;
  UINT64 F;
  __asm__ volatile("mrs %0,cntfrq_el0":"=r"(F));
  if (F!=19200000) return;
  UINT32 T[21]={SIGNATURE_32('K','F','R','M'),sizeof(T),1|('Q'<<16)|('C'<<24),
    SIGNATURE_32('O','M','M',' '),SIGNATURE_32('K','6','0','F'),SIGNATURE_32('R','A','M','E'),
    1,SIGNATURE_32('K','6','0','P'),1};
  T[9]=R[0x2b4/4]; T[10]=R[0x288/4]; T[11]=R[0x28c/4];
  T[12]=T[13]=R[0x298/4]; T[14]=T[15]=R[0xac/4];
  UINT64 Start=FrameTicks(),Next=0,Last=0;
  for (UINTN I=0; I<100000 && T[16]<6; I++) {
    UINT64 Dt=FrameTicks()-Start;
    if (Dt>=F*3/4) break;
    if (Dt<Next) { if (gBS->Stall(100)!=EFI_SUCCESS) break; continue; }
    Next=Dt+1920;
    UINT32 V=R[0x298/4];
    if ((V^T[13])>>16) {
      if (T[16]) T[17]=(UINT32)((Dt-Last)*10/192);
      T[16]++; Last=Dt;
    }
    T[13]=V; T[15]=R[0xac/4];
    if (R[0x2b0/4]!=3200) T[18]++;
    T[19]=(UINT32)(Dt*10/192); T[20]++;
  }
  EFI_ACPI_TABLE_PROTOCOL *A;
  UINTN Key;
  ((UINT8 *)T)[9]=CalculateCheckSum8((UINT8 *)T,sizeof(T));
  if (!EFI_ERROR(gBS->LocateProtocol(&gEfiAcpiTableProtocolGuid,NULL,(VOID **)&A)))
    A->InstallAcpiTable(A,T,sizeof(T),&Key);
}
