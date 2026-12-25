// SPDX-License-Identifier: BSD-2-Clause-Patent
// Private, synchronous LU4 reader for the captured mondrian 512G layout.
// No handle creation, media publication, arbitrary filename or write opcode.
#include <Protocol/ScsiPassThruExt.h>
#include <IndustryStandard/Scsi.h>
#if MONDRIAN_WIN11_INSTALL
#include <Library/K60PrivateRead.h>
#endif

typedef struct {
#if MONDRIAN_WIN11_INSTALL
  K60_METADATA *Bus;
#else
  EFI_EXT_SCSI_PASS_THRU_PROTOCOL *Bus;
#endif
  UINT32 Base;
  UINT8 *Page;
  UINT16 *Fat;
  UINT32 Data;
  UINT32 Limit;
  UINT16 Files;
} MODEM;

STATIC EFI_STATUS
ReadLu4 (MODEM *M, UINT32 Lba, UINT16 Count, VOID *Out)
{
#if !MONDRIAN_WIN11_INSTALL
  UINT8 Cdb[10] = { EFI_SCSI_OP_READ10 };
  UINT8 Target[TARGET_MAX_BYTES] = {0};
  UINT64 Sense[4];
  EFI_EXT_SCSI_PASS_THRU_SCSI_REQUEST_PACKET R = {0};
  #endif
  if (!Count || Count > 16 || !Lba ||
      (M->Base ? (Lba < M->Base || Lba + (UINT64)Count > M->Base + 97280)
               : (Lba + (UINT64)Count > 6 && !(Lba>=713721 && Lba+(UINT64)Count<=713728)))) {
    return EFI_ACCESS_DENIED;
  }
#if MONDRIAN_WIN11_INSTALL
  return M->Bus->Read (4,Lba,Count,Out);
#else
  WriteUnaligned32 ((UINT32 *)&Cdb[2], SwapBytes32 (Lba));
  WriteUnaligned16 ((UINT16 *)&Cdb[7], SwapBytes16 (Count));
  R.Timeout = EFI_TIMER_PERIOD_SECONDS (2);
  R.InDataBuffer = Out;
  R.InTransferLength = Count * 4096;
  R.Cdb = Cdb;
  R.CdbLength = sizeof Cdb;
  R.DataDirection = EFI_EXT_SCSI_DATA_DIRECTION_READ;
  R.SenseData = Sense;
  R.SenseDataLength = sizeof Sense;
  EFI_STATUS S = M->Bus->PassThru (M->Bus, Target, 4 << 8, &R, NULL);
  if (EFI_ERROR (S)) return S;
  return R.HostAdapterStatus || R.TargetStatus || R.InTransferLength != Count * 4096 ?
         EFI_DEVICE_ERROR : EFI_SUCCESS;
#endif
}

STATIC EFI_STATUS
FindEntry (MODEM *M, UINT16 Dir, CONST CHAR8 *Name, UINT16 *First, UINT32 *Size)
{
  // Stock image uses generated aliases (even for image and adsp.mdt).
  // Match one complete VFAT slot, including checksum of the following SFN.
  UINT8 Long[32] = {0};
  BOOLEAN Found=FALSE;
  STATIC CONST UINT8 Positions[] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
  // Fixed root is four sectors. IMAGE is a bounded FAT16 directory chain.
  for (UINTN Step = 0; Step < 64; Step++) {
    if (Dir && (Dir < 2 || Dir >= M->Limit)) return EFI_VOLUME_CORRUPTED;
    UINT32 Block = Dir ? M->Data + (Dir - 2) * 4 : M->Data - 4;
    EFI_STATUS S = ReadLu4 (M, Block, 4, M->Page);
    if (EFI_ERROR (S)) return S;
    for (UINTN I = 0; I < 16384; I += 32) {
      UINT8 *E = M->Page + I;
      if (!E[0]) return Found ? EFI_SUCCESS : EFI_NOT_FOUND;
      if (E[11] == 15) {
        CopyMem (Long, E, sizeof Long);
        continue;
      }
      BOOLEAN Match = CompareMem (E, Name, 11) == 0;
      if (Long[0] == 0x41 && Long[12] == 0 && !Long[26] && !Long[27]) {
        UINT8 Sum = 0;
        for (UINTN J = 0; J < 11; J++)
          Sum = (UINT8)(((Sum >> 1) | (Sum << 7)) + E[J]);
        Match = Sum == Long[13];
        for (UINTN J = 0; Match && J <= (Dir ? 8U : 5U); J++) {
          UINT16 Ch = ReadUnaligned16 ((UINT16 *)(Long + Positions[J]));
          if (Ch >= 'a' && Ch <= 'z') Ch -= 32;
          UINT16 Want = Dir ? (J < 4 ? Name[J] : J == 4 ? '.' : J < 8 ? Name[J+3] : 0)
                            : (J < 5 ? Name[J] : 0);
          Match = Ch == Want;
        }
      }
      Long[0] = 0;
      if (!Match || E[0] == 0xe5 || (E[11] & 0x18) != (Dir ? 0 : 16)) continue;
      if (Found) return EFI_VOLUME_CORRUPTED;
      Found=TRUE;
      *First = ReadUnaligned16 ((UINT16 *)(E + 26));
      if (*First < 2 || *First >= M->Limit) return EFI_VOLUME_CORRUPTED;
      if (Size) *Size = ReadUnaligned32 ((UINT32 *)(E + 28));
    }
    if (!Dir || M->Fat[Dir] >= 0xfff8) return Found ? EFI_SUCCESS : EFI_NOT_FOUND;
    Dir = M->Fat[Dir];
    if (!Dir) return EFI_VOLUME_CORRUPTED;
  }
  return EFI_VOLUME_CORRUPTED;
}

STATIC EFI_STATUS
__attribute__((noinline))
MountModem (MODEM *M, UINTN *Slot)
{
  EFI_STATUS S = EFI_DEVICE_ERROR;
  for (UINTN I = 0; I < 3 && EFI_ERROR (S); I++) S = ReadLu4 (M, 1, 5, M->Page);
  if (EFI_ERROR (S)) return S;
  EFI_PARTITION_TABLE_HEADER *H = (VOID *)M->Page;
  EFI_PARTITION_ENTRY *E = (VOID *)(M->Page + 4096);
  UINT32 Crc = H->Header.CRC32;
  H->Header.CRC32 = 0;
  if (H->Header.Signature != EFI_PTAB_HEADER_ID || H->Header.HeaderSize != 92 ||
      CalculateCrc32 (H, 92) != Crc || H->MyLBA != 1 || H->PartitionEntryLBA != 2 ||
      H->SizeOfPartitionEntry != 128 || H->NumberOfPartitionEntries > 128 ||
      H->NumberOfPartitionEntries < 43 || H->FirstUsableLBA != 6 || H->LastUsableLBA != 713720 ||
      CalculateCrc32 (E, 128 * H->NumberOfPartitionEntries) != H->PartitionEntryArrayCRC32)
    return EFI_CRC_ERROR;

  // Read both copies independently. Never use on-disk LBAs before bounding
  // the entire secondary array inside the reserved LU4 tail.
  if (H->AlternateLBA!=713727 || H->Header.Revision!=0x10000 || H->Header.Reserved ||
      IsZeroBuffer (&H->DiskGUID,sizeof(EFI_GUID))) return EFI_VOLUME_CORRUPTED;
  S=ReadLu4(M,713727,1,M->Fat);
  if (EFI_ERROR(S)) return S;
  EFI_PARTITION_TABLE_HEADER *Bkp=(VOID *)M->Fat;
  UINT32 Check=Bkp->Header.CRC32;
  Bkp->Header.CRC32=0;
  UINTN Blocks=(H->NumberOfPartitionEntries+31)/32;
  if (CalculateCrc32(Bkp,92)!=Check || Bkp->MyLBA!=713727 || Bkp->AlternateLBA!=1 ||
      Bkp->PartitionEntryLBA<713721 || Bkp->PartitionEntryLBA>713727-Blocks ||
      CompareMem(Bkp,H,24) || CompareMem((UINT8 *)Bkp+40,(UINT8 *)H+40,32) ||
      CompareMem((UINT8 *)Bkp+80,(UINT8 *)H+80,12)) return EFI_VOLUME_CORRUPTED;
  S=ReadLu4(M,(UINT32)Bkp->PartitionEntryLBA,(UINT16)Blocks,M->Fat);
  if (EFI_ERROR(S) || CompareMem(M->Fat,E,H->NumberOfPartitionEntries*128))
    return EFI_VOLUME_CORRUPTED;
  UINTN Active = 0, Seen=0;
  CONST EFI_GUID *BootType=NULL;
  for (UINTN I = 0; I < H->NumberOfPartitionEntries; I++) {
    if (IsZeroBuffer (&E[I].PartitionTypeGUID, sizeof (EFI_GUID))) continue;
    if (E[I].StartingLBA<6 || E[I].EndingLBA<E[I].StartingLBA ||
        E[I].EndingLBA>713720 || IsZeroBuffer (&E[I].UniquePartitionGUID,16) ||
        CompareGuid(&E[I].PartitionTypeGUID,&E[I].UniquePartitionGUID)) return EFI_VOLUME_CORRUPTED;
    for (UINTN J=0; J<I; ++J) {
      if (IsZeroBuffer (&E[J].PartitionTypeGUID,16)) continue;
      if (CompareGuid(&E[I].UniquePartitionGUID,&E[J].UniquePartitionGUID) ||
          (E[I].StartingLBA<=E[J].EndingLBA && E[J].StartingLBA<=E[I].EndingLBA))
        return EFI_VOLUME_CORRUPTED;
    }
    for (UINTN J = 0; J < 2; J++) {
      if (!CompareMem(E[I].PartitionName,J ? L"modem_b" : L"modem_a",16)) {
        if (Seen & (4U<<J) || E[I].StartingLBA!=(J ? 330539 : 5126) ||
            E[I].EndingLBA!=E[I].StartingLBA+97279) return EFI_VOLUME_CORRUPTED;
        Seen|=4U<<J;
      }
      if (!CompareMem (E[I].PartitionName, J ? L"boot_b" : L"boot_a", 14)) {
        if (Seen & (1U<<J)) return EFI_VOLUME_CORRUPTED;
        Seen|=1U<<J;
        if (E[I].StartingLBA != (J ? 456747 : 131334) ||
            E[I].EndingLBA != E[I].StartingLBA + 49151) return EFI_VOLUME_CORRUPTED;
        if ((E[I].Attributes & (ABL_SLOT_ACTIVE | ABL_SLOT_UNBOOTABLE)) == ABL_SLOT_ACTIVE)
          { Active |= 1U << J; BootType=&E[I].PartitionTypeGUID; }
      }
    }
  }
  if (Seen!=15 || (Active != 1 && Active != 2)) return EFI_NOT_FOUND;
  *Slot = Active - 1;
  UINT32 Base = *Slot ? 330539 : 5126;
  UINTN Hits = 0;
  for (UINTN I = 0; I < H->NumberOfPartitionEntries; I++) {
    if (IsZeroBuffer (&E[I].PartitionTypeGUID, sizeof (EFI_GUID))) continue;
    if (E[I].StartingLBA > Base + 97279 || E[I].EndingLBA < Base) continue;
    if (CompareGuid (BootType,&E[I].PartitionTypeGUID) || E[I].StartingLBA != Base || E[I].EndingLBA != Base + 97279 ||
        CompareMem (E[I].PartitionName, *Slot ? L"modem_b" : L"modem_a", 16))
      return EFI_VOLUME_CORRUPTED;
    Hits++;
  }
  if (Hits != 1) return EFI_NOT_FOUND;
  M->Base = Base;
  UINT8 *B = M->Page;
  S = ReadLu4 (M, Base, 1, B);
  if (EFI_ERROR (S)) return S;
  UINT32 Reserved = ReadUnaligned16 ((UINT16 *)(B + 14));
  if (ReadUnaligned16 ((UINT16 *)(B+11)) != 4096 || B[13] != 4 || !Reserved ||
      B[16] != 2 || ReadUnaligned16 ((UINT16 *)(B+17)) != 512 ||
      ReadUnaligned16 ((UINT16 *)(B+22)) != 12 ||
      ReadUnaligned32 ((UINT32 *)(B+32)) != 97280 || B[510]!=0x55 || B[511]!=0xaa)
    return EFI_UNSUPPORTED;
  M->Data = Base + Reserved + 28;
  M->Limit = 2 + (Base + 97280 - M->Data) / 4;
  S = ReadLu4 (M, Base + Reserved, 12, M->Fat);
  if (EFI_ERROR (S)) return S;
  for (UINT32 I=0; I<12; I+=4) {
    S=ReadLu4(M,Base+Reserved+12+I,4,M->Page);
    if (EFI_ERROR(S) || CompareMem(M->Page,(UINT8 *)M->Fat+I*4096,16384))
      return EFI_VOLUME_CORRUPTED;
  }
  return FindEntry (M, 0, "IMAGE      ", &M->Files, NULL);
}

STATIC EFI_STATUS
PrivateFile (MODEM *M, UINTN Index, UINTN Min, UINTN Max, VOID **Buffer, UINTN *Length)
{
  CHAR8 Name[] = "ADSP    MDT";
  UINT16 C;
  UINT32 Size;
  if (Index) {
    if (Index > 99) return EFI_UNSUPPORTED;
    AsciiSPrint (Name+8, 4, "B%02u", Index);
  }
  EFI_STATUS S = FindEntry (M, M->Files, Name, &C, &Size);
  if (EFI_ERROR (S)) return S;
  if (!Size || Size < Min || Size > Max) return EFI_BAD_BUFFER_SIZE;
  if (!*Buffer) {
    if (!Length) return EFI_INVALID_PARAMETER;
    *Buffer = AllocatePages (EFI_SIZE_TO_PAGES (Size));
    if (!*Buffer) return EFI_OUT_OF_RESOURCES;
    *Length = Size;
  }
  for (UINT32 Pos = 0; Pos < Size; Pos += 16384) {
    if (C < 2 || C >= M->Limit) return EFI_VOLUME_CORRUPTED;
    S = ReadLu4 (M, M->Data + (C-2)*4, 4, M->Page);
    if (EFI_ERROR (S)) return S;
    CopyMem ((UINT8 *)*Buffer + Pos, M->Page, MIN (Size-Pos, 16384U));
    C = M->Fat[C];
  }
  return C >= 0xfff8 ? EFI_SUCCESS : EFI_VOLUME_CORRUPTED;
}

STATIC EFI_STATUS
PrivateOpen (MODEM *M, UINTN *Slot)
{
  EFI_HANDLE *Handles;
  UINTN N;
#if MONDRIAN_WIN11_INSTALL
  EFI_GUID *Guid=&mK60ReadGuid;
#else
  EFI_GUID *Guid=&gEfiExtScsiPassThruProtocolGuid;
#endif
  EFI_STATUS S = gBS->LocateHandleBuffer (ByProtocol, Guid, NULL, &N, &Handles);
  if (EFI_ERROR (S)) return S;
  S = EFI_NOT_FOUND;
  for (UINTN I = 0; I < N; I++) {
    EFI_DEVICE_PATH_PROTOCOL *P = DevicePathFromHandle (Handles[I]);
    if (!P || DevicePathType (P) != HARDWARE_DEVICE_PATH || DevicePathSubType (P) != HW_VENDOR_DP ||
        DevicePathNodeLength (P) < sizeof (VENDOR_DEVICE_PATH) ||
        !CompareGuid (&((VENDOR_DEVICE_PATH *)P)->Guid, &gSiliciumMondrianUfsControllerGuid)) continue;
    S = gBS->HandleProtocol (Handles[I], Guid, (VOID **)&M->Bus);
    if (EFI_ERROR (S)) break;
    M->Page = AllocatePages (17);
    if (!M->Page) { S = EFI_OUT_OF_RESOURCES; break; }
    M->Fat = (VOID *)(M->Page + 5*4096);
    S = MountModem (M, Slot);
    break;
  }
  FreePool (Handles);
  return S;
}
