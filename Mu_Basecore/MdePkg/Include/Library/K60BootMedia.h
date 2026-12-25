// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic data only. No address from this table is ever freed or called.
// Entries and callbacks live in boot services memory only.
#include <Protocol/BlockIo.h>
STATIC CONST EFI_GUID mK60MediaGuid = {0x85d388ef,0xc958,0x4db2,{0x89,0x58,0x18,0xcc,0x45,0xde,0x72,0x07}};
#define K60_MAGIC SIGNATURE_32 ('K','6','B','2')
typedef struct {
  EFI_BLOCK_IO_PROTOCOL *Io;
  EFI_BLOCK_IO_MEDIA *Media;
  UINT32 Size;
  BOOLEAN Usb, Child, Boot, Retired;
} K60_SLOT;
typedef struct {
  UINT32 Magic, Bytes;
  UINTN Count;
  K60_SLOT Slot[64];
} K60_MEDIA;
STATIC inline K60_MEDIA *K60Lookup (VOID) {
  if (!gST || gST->Hdr.Signature != EFI_SYSTEM_TABLE_SIGNATURE || !gST->BootServices ||
      !gST->ConfigurationTable || gST->NumberOfTableEntries > 256) return NULL;
  for (UINTN I = 0; I < gST->NumberOfTableEntries; I++) {
    EFI_CONFIGURATION_TABLE *T = &gST->ConfigurationTable[I];
    if (CompareGuid (&T->VendorGuid, &mK60MediaGuid)) {
      K60_MEDIA *M = T->VendorTable;
      if (M && M->Magic == K60_MAGIC && M->Bytes == sizeof (*M) &&
          M->Count <= ARRAY_SIZE (M->Slot)) return M;
      return NULL;
    }
  }
  return NULL;
}
#if defined (K60_STORAGE_STOP) || defined (K60_MEDIA_CAPTURE)
STATIC CONST EFI_GUID mK60Returned = {0x27d6388b,0x8fac,0x4900,{0x93,0x72,0x18,0xcc,0x45,0xde,0x72,0x08}};
STATIC inline BOOLEAN K60IsUsb (EFI_DEVICE_PATH_PROTOCOL *P) {
  for (; P && !IsDevicePathEnd (P); P = NextDevicePathNode (P))
    if (DevicePathType (P) == MESSAGING_DEVICE_PATH && DevicePathSubType (P) == MSG_USB_DP) return TRUE;
  return FALSE;
}
STATIC inline K60_SLOT *K60Track (K60_MEDIA *M, EFI_BLOCK_IO_PROTOCOL *Io, BOOLEAN Boot) {
  if (!M || !Io || !Io->Media || M->Count > ARRAY_SIZE (M->Slot)) return NULL;
  for (UINTN I=0; I<M->Count; I++)
    if (M->Slot[I].Io==Io && M->Slot[I].Media==Io->Media) return &M->Slot[I];
  if (M->Count == ARRAY_SIZE (M->Slot)) return NULL;
  K60_SLOT *S = &M->Slot[M->Count];
  *S = (K60_SLOT){Io,Io->Media,Io->Media->BlockSize,TRUE,Io->Media->LogicalPartition,Boot,FALSE};
  M->Count++;
  return S;
}
#endif
#ifdef K60_STORAGE_STOP
STATIC EFI_STATUS EFIAPI GoneReset (EFI_BLOCK_IO_PROTOCOL *Io, BOOLEAN Extended) { return EFI_NO_MEDIA; }
STATIC EFI_STATUS EFIAPI GoneIo (EFI_BLOCK_IO_PROTOCOL *Io, UINT32 Id, EFI_LBA Lba, UINTN Bytes, VOID *Data) { return EFI_NO_MEDIA; }
STATIC EFI_STATUS EFIAPI GoneFlush (EFI_BLOCK_IO_PROTOCOL *Io) { return EFI_NO_MEDIA; }

// A private event owns the allocation. Returning from StartImage (not EBS)
// signals the group. On successful EBS the OS reclaims all boot services pool.
STATIC VOID EFIAPI K60FreeRetired (EFI_EVENT Event, VOID *Owner) {
  gBS->CloseEvent (Event);
  FreePool (Owner);
}
STATIC VOID K60RegisterUsb (EFI_BLOCK_IO_PROTOCOL *Io) {
  EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
  K60Track (K60Lookup (),Io,FALSE);
  gBS->RestoreTPL (Old);
}
STATIC BOOLEAN __attribute__((noinline))
K60Retire (EFI_BLOCK_IO_PROTOCOL *Io, VOID *Owner, BOOLEAN Usb) {
  if (!Usb || !Owner || !Io || !Io->Media) return FALSE;
  if (Io->ReadBlocks == GoneIo) return TRUE; // already retained, never free twice
  EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
  K60_MEDIA *M = K60Lookup ();
  if (M) {
    K60_SLOT *S = K60Track (M,Io,FALSE);
    if (S) S->Retired = TRUE;
    Io->Reset = GoneReset;
    Io->ReadBlocks = GoneIo;
    Io->WriteBlocks = GoneIo;
    Io->FlushBlocks = GoneFlush;
    Io->Media->MediaPresent = FALSE;
    Io->Media->ReadOnly = TRUE;
    EFI_EVENT Hold;
    // Even on event allocation failure quarantine until EBS, never free live pointers.
    if (EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL,TPL_CALLBACK,K60FreeRetired,
                                      Owner,&mK60Returned,&Hold)))
      DEBUG ((DEBUG_ERROR,"K60 USB: quarantine until EBS\n"));
  }
  gBS->RestoreTPL (Old);
  return M != NULL;
}
#endif
