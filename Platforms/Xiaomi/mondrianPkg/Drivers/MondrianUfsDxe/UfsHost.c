// SPDX-License-Identifier: BSD-2-Clause-Patent

#include "MondrianUfsDxe.h"

#include <Guid/EventGroup.h>
#include <IndustryStandard/Scsi.h>
#include <IndustryStandard/UfsHci.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DmaLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/UfsHostControllerPlatform.h>

#if MONDRIAN_WIN11_INSTALL
#include <Library/K60Drain.h>
#define K60_HCI_FILTER
#include <Library/K60PrivateRead.h>
#endif
STATIC BOOLEAN mDrained, mSealed;
#define UFS_HCI_BASE  0x01D84000
#define UFS_GCC_BASE  0x00187000

typedef struct {
  VOID   *Address;
  UINTN  Pages;
} UFS_COMMON_BUFFER;

// Two request lists and up to 32 command descriptors.
STATIC UFS_COMMON_BUFFER  mCommonBuffers[34];
STATIC BOOLEAN            mOwnsQueues;
STATIC struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} mHostPath = {
  { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } }, { 0 } },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC
EFI_STATUS
EFIAPI
GetMmioBar (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  OUT UINTN                             *MmioBar
  )
{
  if (MmioBar == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  // Check the SM8475 UFS power domain before exposing the HCI registers.
  if ((MmioRead32 (UFS_GCC_BASE + 0x04) & BIT31) == 0 ||
      ((MmioRead32 (UFS_GCC_BASE + 0x18) | MmioRead32 (UFS_GCC_BASE + 0x20)) & BIT31) != 0) {
    DEBUG ((DEBUG_ERROR, "K60 UFS: ABL left power or bus clocks off\n"));
    return EFI_NOT_READY;
  }
  *MmioBar = UFS_HCI_BASE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
AllocateCommon (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN EFI_ALLOCATE_TYPE                   Type,
  IN EFI_MEMORY_TYPE                     MemoryType,
  IN UINTN                               Pages,
  OUT VOID                               **HostAddress,
  IN UINT64                              Attributes
  )
{
  if (Pages == 0 || HostAddress == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (Attributes != 0) {
    return EFI_UNSUPPORTED;
  }
  for (UINTN Index = 0; Index < ARRAY_SIZE (mCommonBuffers); Index++) {
    if (mCommonBuffers[Index].Address == NULL) {
      EFI_STATUS Status = DmaAllocateBuffer (MemoryType, Pages, HostAddress);
      if (!EFI_ERROR (Status)) {
        mCommonBuffers[Index].Address = *HostAddress;
        mCommonBuffers[Index].Pages = Pages;
      }
      return Status;
    }
  }
  return EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
EFIAPI
FreeCommon (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN UINTN                               Pages,
  IN VOID                                *HostAddress
  )
{
  for (UINTN Index = 0; Index < ARRAY_SIZE (mCommonBuffers); Index++) {
    if (mCommonBuffers[Index].Address == HostAddress && mCommonBuffers[Index].Pages == Pages) {
      EFI_STATUS Status = DmaFreeBuffer (Pages, HostAddress);
      if (!EFI_ERROR (Status)) {
        mCommonBuffers[Index].Address = NULL;
        mCommonBuffers[Index].Pages = 0;
      }
      return Status;
    }
  }
  return EFI_INVALID_PARAMETER;
}

STATIC
EFI_STATUS
EFIAPI
MapBuffer (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL   *This,
  IN EDKII_UFS_HOST_CONTROLLER_OPERATION  Operation,
  IN VOID                                *HostAddress,
  IN OUT UINTN                           *NumberOfBytes,
  OUT EFI_PHYSICAL_ADDRESS               *DeviceAddress,
  OUT VOID                               **Mapping
  )
{
  if (Operation == EdkiiUfsHcOperationBusMasterCommonBuffer) {
    return DmaMap (MapOperationBusMasterCommonBuffer, HostAddress, NumberOfBytes, 0, 0, DeviceAddress, Mapping);
  }
  if (Operation == EdkiiUfsHcOperationBusMasterWrite) {
    return DmaMap (MapOperationBusMasterWrite, HostAddress, NumberOfBytes, 0, 0, DeviceAddress, Mapping);
  }
  // A bus-master read from RAM is an outbound device transfer.
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
UnmapBuffer (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN VOID                               *Mapping
  )
{
  return DmaUnmap (Mapping);
}

STATIC
EFI_STATUS
EFIAPI
FlushHost (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This
  )
{
  MemoryFence ();
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
InCommonBuffer (
  IN UINT64  Address,
  IN UINTN   Bytes
  )
{
  for (UINTN Index = 0; Index < ARRAY_SIZE (mCommonBuffers); Index++) {
    UINTN Base = (UINTN)mCommonBuffers[Index].Address;
    UINTN Size = EFI_PAGES_TO_SIZE (mCommonBuffers[Index].Pages);
    if (Base != 0 && Address >= Base && Size >= Bytes && Address - Base <= Size - Bytes) {
      return TRUE;
    }
  }
  return FALSE;
}

STATIC
BOOLEAN
PrepareReadOnlyUpiu (
  IN OUT UTP_TRD  *Transfer
  )
{
  UINT64 Address = LShiftU64 (Transfer->UcdBaU, 32) | LShiftU64 (Transfer->UcdBa, 7);
  if (!InCommonBuffer (Address, sizeof (UTP_COMMAND_UPIU))) {
    return FALSE;
  }
  CONST UTP_COMMAND_UPIU *Command = (CONST UTP_COMMAND_UPIU *)(UINTN)Address;
  switch (Command->TransCode) {
    case 0x00: // NOP OUT
      return Transfer->Dd == UfsNoData && Transfer->PrdtL == 0;
    case 0x01: // SCSI command
      if (Command->Lun == UFS_WLUN_UFS_DEV) {
        // Resume the device while leaving every storage LUN read-only.
        STATIC CONST UINT8 ActivateCdb[16] = { EFI_SCSI_OP_START_STOP_UNIT, 0, 0, 0, 0x10, 0 };
        return Transfer->Dd == UfsNoData && Transfer->PrdtL == 0 && (Command->Flags & (BIT5 | BIT6)) == 0 &&
               Command->DataSegLen == 0 && Command->ExpDataTranLen == 0 && Command->EhsLen == 0 &&
               CompareMem (Command->Cdb, ActivateCdb, sizeof (ActivateCdb)) == 0;
      }
      if ((Transfer->Dd != UfsNoData && Transfer->Dd != UfsDataIn) ||
          Command->Lun >= 8 || (Command->Flags & BIT5) != 0) {
        return FALSE;
      }
      switch (Command->Cdb[0]) {
        case EFI_SCSI_OP_READ10:
#if MONDRIAN_WIN11_INSTALL
        {
          UINT32 L=SwapBytes32(ReadUnaligned32((UINT32 *)&Command->Cdb[2]));
          UINT32 N=SwapBytes16(ReadUnaligned16((UINT16 *)&Command->Cdb[7]));
          return Transfer->Dd==UfsDataIn && SwapBytes32(Command->ExpDataTranLen)==N*4096 &&
                 ((Command->Lun==0 && K60PayloadAllowed(L,N)) ||
                  K60MetadataAllowed(Command->Lun,L,N));
        }
        case EFI_SCSI_OP_READ16:
          return FALSE;
#else
        case EFI_SCSI_OP_READ16:
#endif
        case EFI_SCSI_OP_READ_CAPACITY:
        case EFI_SCSI_OP_INQUIRY:
        case EFI_SCSI_OP_REQUEST_SENSE:
        case EFI_SCSI_OP_TEST_UNIT_READY:
          return TRUE;
        case EFI_SCSI_OP_READ_CAPACITY16:
          return Command->Cdb[1] == 0x10;
      }
      return FALSE;
    case 0x16: { // Query request
      CONST UTP_QUERY_REQ_UPIU *Query = (CONST UTP_QUERY_REQ_UPIU *)Command;
      if (!InCommonBuffer (Address, sizeof (*Query)) || Transfer->PrdtL != 0 || Query->DataSegLen != 0 ||
          (Transfer->Dd != UfsDataIn && Transfer->Dd != UfsNoData) || Query->QueryFunc != QUERY_FUNC_STD_READ_REQ) {
        return FALSE;
      }
      if (Query->Tsf.Opcode != UtpQueryFuncOpcodeRdDesc &&
          Query->Tsf.Opcode != UtpQueryFuncOpcodeRdAttr && Query->Tsf.Opcode != UtpQueryFuncOpcodeRdFlag) {
        return FALSE;
      }
      // Query data is carried in the UPIUs. Use no PRDT data direction, as
      // Linux does in ufshcd_compose_devman_upiu().
      Transfer->Dd = UfsNoData;
      return TRUE;
    }
  }
  return FALSE;
}

STATIC
BOOLEAN
PrepareReadOnlyTransfers (
  IN UINT32  Slots
  )
{
  UINT64 List = LShiftU64 (MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLBAU_OFFSET), 32) |
                MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLBA_OFFSET);
  for (UINTN Slot = 0; Slots != 0; Slot++, Slots >>= 1) {
    if ((Slots & BIT0) == 0) {
      continue;
    }
    UINT64 Address = List + Slot * sizeof (UTP_TRD);
    if (Address < List || !InCommonBuffer (Address, sizeof (UTP_TRD)) ||
        !PrepareReadOnlyUpiu ((UTP_TRD *)(UINTN)Address)) {
      return FALSE;
    }
  }
  return TRUE;
}

STATIC
EFI_STATUS
EFIAPI
ReadRegister (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL        *This,
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL_WIDTH  Width,
  IN UINT64                                    Offset,
  IN UINTN                                     Count,
  OUT VOID                                     *Buffer
  )
{
  if (Width != EfiUfsHcWidthUint32 || Count != 1 || Buffer == NULL ||
      Offset > UFS_HC_UMA_OFFSET || (Offset & 3) != 0) {
    return EFI_INVALID_PARAMETER;
  }
  *(UINT32 *)Buffer = MmioRead32 (UFS_HCI_BASE + (UINTN)Offset);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
WriteRegister (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL        *This,
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL_WIDTH  Width,
  IN UINT64                                    Offset,
  IN UINTN                                     Count,
  IN VOID                                      *Buffer
  )
{
  if (Width != EfiUfsHcWidthUint32 || Count != 1 || Buffer == NULL ||
      Offset > UFS_HC_UMA_OFFSET || (Offset & 3) != 0) {
    return EFI_INVALID_PARAMETER;
  }
  if (mSealed) return EFI_ACCESS_DENIED;
  UINT32 Value = *(CONST UINT32 *)Buffer;
  if ((Offset == UFS_HC_UTRLDBR_OFFSET && !PrepareReadOnlyTransfers (Value)) ||
      (Offset == UFS_HC_UTMRLDBR_OFFSET && Value != 0)) {
    DEBUG ((DEBUG_ERROR, "K60 UFS: blocked transfer at HCI offset %x (%08x)\n", (UINT32)Offset, Value));
    return EFI_WRITE_PROTECTED;
  }
  if (Offset == UFS_HC_UTRLDBR_OFFSET) {
    MemoryFence ();
  }
  MmioWrite32 (UFS_HCI_BASE + (UINTN)Offset, Value);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PrepareHost (
  IN EFI_HANDLE                            Controller,
  IN EDKII_UFS_HC_PLATFORM_CALLBACK_PHASE  Phase,
  IN OUT VOID                              *Data
  )
{
  if (Phase != EdkiiUfsHcPreHce) {
    return EFI_SUCCESS;
  }

  UINT32 Hce = MmioRead32 (UFS_HCI_BASE + UFS_HC_ENABLE_OFFSET);
  UINT32 Hcs = MmioRead32 (UFS_HCI_BASE + UFS_HC_STATUS_OFFSET);
  UINT32 Transfers = MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLDBR_OFFSET);
  UINT32 Tasks = MmioRead32 (UFS_HCI_BASE + UFS_HC_UTMRLDBR_OFFSET);
  if ((Hce & UFS_HC_HCE_EN) == 0 || (Hcs & UFS_HC_HCS_DP) == 0 || Transfers != 0 || Tasks != 0) {
    DEBUG ((DEBUG_ERROR, "K60 UFS: ABL handoff not ready (HCE %x HCS %x DB %x/%x)\n",
            Hce, Hcs, Transfers, Tasks));
    return EFI_NOT_READY;
  }
  // Stop the idle ABL lists before UfsPassThruDxe installs its own DMA lists.
  MmioWrite32 (UFS_HCI_BASE + UFS_HC_IE_OFFSET, 0);
  MmioWrite32 (UFS_HCI_BASE + UFS_HC_UTRLRSR_OFFSET, 0);
  MmioWrite32 (UFS_HCI_BASE + UFS_HC_UTMRLRSR_OFFSET, 0);
  if ((MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLRSR_OFFSET) & UFS_HC_UTRLRSR) != 0 ||
      (MmioRead32 (UFS_HCI_BASE + UFS_HC_UTMRLRSR_OFFSET) & UFS_HC_UTMRLRSR) != 0) {
    return EFI_DEVICE_ERROR;
  }
  mOwnsQueues = TRUE;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
StopHostLists (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (!mOwnsQueues) { mDrained=TRUE; return; }
  mSealed=TRUE;
  mDrained=FALSE;
  MmioWrite32 (UFS_HCI_BASE + UFS_HC_IE_OFFSET, 0);
  // No allocation, no events and no asynchronous pass-through at this point.
  // First drain outstanding transfers, then stop both lists. Never clear a
  // base while either doorbell is busy. A stuck controller fails the handoff.
  for (UINTN Phase=0; Phase<2; Phase++) {
    if (Phase) {
      MmioWrite32 (UFS_HCI_BASE + UFS_HC_UTRLRSR_OFFSET, 0);
      MmioWrite32 (UFS_HCI_BASE + UFS_HC_UTMRLRSR_OFFSET, 0);
    }
    for (UINTN I=0; ; I++) {
      MemoryFence ();
      if (!(MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLDBR_OFFSET) |
            MmioRead32 (UFS_HCI_BASE + UFS_HC_UTMRLDBR_OFFSET)) &&
          (!Phase || !((MmioRead32 (UFS_HCI_BASE + UFS_HC_UTRLRSR_OFFSET) |
                        MmioRead32 (UFS_HCI_BASE + UFS_HC_UTMRLRSR_OFFSET)) & BIT0))) break;
      if (I>=2000) return;
      gBS->Stall (10);
    }
  }
  if (FeaturePcdGet (PcdMondrianUfsFlat)) {
    static CONST UINT32 Registers[] = {
      UFS_HC_UTRLBA_OFFSET,UFS_HC_UTRLBAU_OFFSET,
      UFS_HC_UTMRLBA_OFFSET,UFS_HC_UTMRLBAU_OFFSET
    };
    for (UINTN I=0; I<ARRAY_SIZE (Registers); ++I)
      MmioWrite32 (UFS_HCI_BASE + Registers[I],0);
    MmioWrite32 (UFS_HCI_BASE + UFS_HC_IS_OFFSET,BIT0);
    MemoryFence ();
    for (UINTN I=0; I<ARRAY_SIZE (Registers); ++I)
      if (MmioRead32 (UFS_HCI_BASE + Registers[I])) return;
  }
  mDrained=MmioRead32 (UFS_HCI_BASE + UFS_HC_IE_OFFSET)==0;
}

STATIC EDKII_UFS_HOST_CONTROLLER_PROTOCOL mHost = {
  GetMmioBar, AllocateCommon, FreeCommon, MapBuffer, UnmapBuffer, FlushHost,
  ReadRegister, WriteRegister
};

STATIC EDKII_UFS_HC_PLATFORM_PROTOCOL mPlatform = {
  EDKII_UFS_HC_PLATFORM_PROTOCOL_VERSION, NULL, PrepareHost,
  EdkiiUfsCardRefClkFreqObsolete, TRUE, TRUE
};

EFI_STATUS
InstallMondrianUfsHost (
  OUT EFI_HANDLE  *Controller
  )
{
  EFI_EVENT  ExitEvent;
  EFI_STATUS Status;

  CopyGuid (&mHostPath.Vendor.Guid, &gSiliciumMondrianUfsControllerGuid);
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, StopHostLists,
                              NULL,
#if MONDRIAN_WIN11_INSTALL
                              &gEfiEventBeforeExitBootServicesGuid,
#else
                              &gEfiEventExitBootServicesGuid,
#endif
                              &ExitEvent);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->InstallMultipleProtocolInterfaces (
                  Controller,
                  &gEfiDevicePathProtocolGuid, &mHostPath,
                  &gEdkiiUfsHcPlatformProtocolGuid, &mPlatform,
                  &gEdkiiUfsHostControllerProtocolGuid, &mHost,
#if MONDRIAN_WIN11_INSTALL
                  &mK60DrainGuid, &mDrained,
#endif
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (ExitEvent);
  }
  return Status;
}
