// SPDX-License-Identifier: BSD-2-Clause-Patent
// Independent trusted early firmware HOB, never synthesized from bootargs.
// Rights: pinned clocks/power, display ownership, exclusive aggregate IRQ,
// live TE+DSC+DSI0, cold lifetime. Optional bit 5: exclusive synchronized
// FIFO, fixed flat state and no concurrent AOD/HBM/gamma users. No resume.
typedef struct {
  UINT32 Version, Panel, Hz, Rights, Flat, Gsi, Ctrl, Dsc;
  UINT32 Tear, PeriodUs[4], Reserved;
} PANEL_PROOF;

STATIC VOID
PublishPanel (UINT32 Hint)
{
  EFI_HOB_GUID_TYPE *H = GetFirstGuidHob (&gMondrianPanelLeaseHobGuid);
  if (!H || GET_GUID_HOB_DATA_SIZE(H)!=sizeof(PANEL_PROOF) ||
      GetNextGuidHob (&gMondrianPanelLeaseHobGuid, GET_NEXT_HOB(H))) return;
  CONST PANEL_PROOF *P = GET_GUID_HOB_DATA(H);
  if (P->Version!=1 || Hint!=P->Panel || P->Reserved || P->Gsi!=115 ||
      (P->Hz!=60 && P->Hz!=90 && P->Hz!=120) ||
      (P->Rights!=31 && P->Rights!=63) ||
      (P->Rights==63 && (P->Flat>1 || Hint!=0x42020a)) ||
      (P->Ctrl&0x1f7)!=0x1f5 || (P->Dsc&0xff01)!=0x3901 ||
      (P->Tear&0x180000)!=0x180000) return;
  UINT32 Lines = Hint==0x42020a ? 3236 : Hint==0x42020b ? 3244 : 3256;
  // M11A ABL sets 100 (active height only). Still require independent
  // period evidence below. A stopped counter never grants ownership.
  if ((P->Tear&0x7ffff)!=19200000/(Lines*P->Hz) &&
      !(Hint==0x42020a && P->Hz==60 && P->Tear==0x180064)) return;
  for (UINTN I=0; I<4; ++I)
    if (P->PeriodUs[I]>18000 || P->PeriodUs[I]*P->Hz<960000 ||
        P->PeriodUs[I]*P->Hz>1040000) return;
  EFI_ACPI_TABLE_PROTOCOL *A;
  if (EFI_ERROR(gBS->LocateProtocol(&gEfiAcpiTableProtocolGuid,NULL,(VOID **)&A))) return;
  UINT8 Table[60] = {'K','P','N','L',60,0,0,0,1,0,'Q','C','O','M','M',' ',
    'K','6','0','P','A','N','E','L',1,0,0,0,'K','6','0','P',1,0,0,0};
  UINT8 Switch[57] = {'S','S','D','T',57,0,0,0,2,0,'Q','C','O','M','M',' ',
    'K','6','0','P','L','I','N','K',1,0,0,0,'K','6','0','P',1,0,0,0,
    0x10,20,0x5c,'_','S','B','_',8,'P','N','D','S',0x0e};
  CopyMem(Table+36,P,24);
  Table[9]=CalculateCheckSum8(Table,sizeof(Table));
  UINTN Key, Other;
  if (EFI_ERROR(A->InstallAcpiTable(A,Table,sizeof(Table),&Key))) return;
  WriteUnaligned64((UINT64 *)(Switch+49),Hint|((UINT64)P->Hz<<24)|((UINT64)P->Rights<<32));
  Switch[9]=CalculateCheckSum8(Switch,sizeof(Switch));
  if (EFI_ERROR(A->InstallAcpiTable(A,Switch,sizeof(Switch),&Other)))
    A->UninstallAcpiTable(A,Key);
}
