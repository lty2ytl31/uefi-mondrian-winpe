// SPDX-License-Identifier: BSD-2-Clause-Patent

#include "MondrianUfsDxe.h"

#include <IndustryStandard/Scsi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/K60UfsLayout.h>
#if MONDRIAN_WIN11_INSTALL
#include <Library/K60PrivateRead.h>
#endif
#include <Library/PcdLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/ScsiPassThruExt.h>

#define UFS_USER_LUNS       8
#define UFS_READ_MAX_BYTES  SIZE_1MB

typedef struct {
  EFI_HANDLE                      Handle;
  EFI_DEVICE_PATH_PROTOCOL        *DevicePath;
  EFI_EXT_SCSI_PASS_THRU_PROTOCOL  *Scsi;
  UINT64                          ScsiLun;
  EFI_LBA                         BaseLba;
  EFI_BLOCK_IO_MEDIA              Media;
  EFI_BLOCK_IO_PROTOCOL           BlockIo;
} MONDRIAN_UFS_DISK;

STATIC EFI_HANDLE         mController;
STATIC MONDRIAN_UFS_DISK  mDisks[UFS_USER_LUNS];

STATIC
EFI_STATUS
SendReadCommand (
  IN MONDRIAN_UFS_DISK  *Disk,
  IN UINT8              *Cdb,
  IN UINT8              CdbLength,
  OUT VOID              *Buffer,
  IN UINT32             Bytes
  )
{
  EFI_EXT_SCSI_PASS_THRU_SCSI_REQUEST_PACKET  Request;
  UINT8   Target[TARGET_MAX_BYTES];
  UINT64  Sense[4];

  ZeroMem (&Request, sizeof (Request));
  ZeroMem (&Sense, sizeof (Sense));
  ZeroMem (Target, sizeof (Target));
  Request.Timeout = EFI_TIMER_PERIOD_SECONDS (2);
  Request.InDataBuffer = Buffer;
  Request.InTransferLength = Bytes;
  Request.Cdb = Cdb;
  Request.CdbLength = CdbLength;
  Request.DataDirection = EFI_EXT_SCSI_DATA_DIRECTION_READ;
  Request.SenseData = Sense;
  Request.SenseDataLength = sizeof (Sense);

  EFI_STATUS Status = Disk->Scsi->PassThru (Disk->Scsi, Target, Disk->ScsiLun, &Request, NULL);
  if (EFI_ERROR (Status) || Request.HostAdapterStatus != EFI_EXT_SCSI_STATUS_HOST_ADAPTER_OK ||
      Request.TargetStatus != EFI_EXT_SCSI_STATUS_TARGET_GOOD || Request.InTransferLength != Bytes) {
    CONST UINT8 *SenseBytes = (CONST UINT8 *)Sense;
    DEBUG ((DEBUG_ERROR, "K60 UFS LUN %u CDB %02x: %r, host %02x target %02x sense %02x/%02x/%02x\n",
            (UINT32)(Disk->ScsiLun >> 8), Cdb[0], Status, Request.HostAdapterStatus,
            Request.TargetStatus, SenseBytes[2] & 0xF, SenseBytes[12], SenseBytes[13]));
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
ReadCapacity (
  IN OUT MONDRIAN_UFS_DISK  *Disk
  )
{
  UINT8  Cdb[16] = { EFI_SCSI_OP_READ_CAPACITY };
  UINT64 Capacity[4];
  EFI_STATUS Status;

  // Allow unit attention and the transition to active power mode to settle.
  for (UINTN Attempt = 0; ; Attempt++) {
    Status = SendReadCommand (Disk, Cdb, 10, Capacity, 8);
    if (Status != EFI_DEVICE_ERROR || Attempt == 2) {
      break;
    }
    gBS->Stall (100 * 1000);
  }
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Disk->Media.LastBlock = SwapBytes32 (ReadUnaligned32 ((UINT32 *)Capacity));
  Disk->Media.BlockSize = SwapBytes32 (ReadUnaligned32 ((UINT32 *)Capacity + 1));
  if (Disk->Media.LastBlock == MAX_UINT32) {
    Cdb[0] = EFI_SCSI_OP_READ_CAPACITY16;
    Cdb[1] = 0x10;
    Cdb[13] = sizeof (Capacity);
    Status = SendReadCommand (Disk, Cdb, sizeof (Cdb), Capacity, sizeof (Capacity));
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Disk->Media.LastBlock = SwapBytes64 (Capacity[0]);
    Disk->Media.BlockSize = SwapBytes32 (ReadUnaligned32 ((UINT32 *)Capacity + 2));
  }
  if (Disk->Media.BlockSize < 512 || Disk->Media.BlockSize > SIZE_64KB ||
      GetPowerOfTwo32 (Disk->Media.BlockSize) != Disk->Media.BlockSize ||
      Disk->Media.LastBlock == MAX_UINT64) {
    DEBUG ((DEBUG_ERROR, "K60 UFS LUN %u: invalid capacity, last LBA %Lu, block %u\n",
            (UINT32)(Disk->ScsiLun >> 8), Disk->Media.LastBlock, Disk->Media.BlockSize));
    return EFI_UNSUPPORTED;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
ResetDisk (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return This->Media->MediaPresent ? EFI_SUCCESS : EFI_NO_MEDIA;
}

STATIC
EFI_STATUS
EFIAPI
ReadBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  OUT VOID                  *Buffer
  )
{
  MONDRIAN_UFS_DISK   *Disk = BASE_CR (This, MONDRIAN_UFS_DISK, BlockIo);
  EFI_BLOCK_IO_MEDIA *Media = This->Media;

  if (!Media->MediaPresent) {
    return EFI_NO_MEDIA;
  }
  if (Media->MediaId != MediaId) {
    return EFI_MEDIA_CHANGED;
  }
  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if (BufferSize % Media->BlockSize != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  UINTN Blocks = BufferSize / Media->BlockSize;
  if (Buffer == NULL || (Media->IoAlign > 1 && (UINTN)Buffer % Media->IoAlign != 0) ||
      Lba > Media->LastBlock || Blocks - 1 > Media->LastBlock - Lba) {
    return EFI_INVALID_PARAMETER;
  }

  // Only CreateDisk sets BaseLba, after validating the complete media.
  Lba += Disk->BaseLba;
  while (Blocks != 0) {
    UINT32 Chunk = (UINT32)MIN (Blocks, UFS_READ_MAX_BYTES / Media->BlockSize);
    UINT32 Bytes = Chunk * Media->BlockSize;
    UINT8  Cdb[16] = { 0 };
    UINT8  CdbLength;

    if (Lba + Chunk - 1 <= MAX_UINT32) {
      Cdb[0] = EFI_SCSI_OP_READ10;
      WriteUnaligned32 ((UINT32 *)&Cdb[2], SwapBytes32 ((UINT32)Lba));
      WriteUnaligned16 ((UINT16 *)&Cdb[7], SwapBytes16 ((UINT16)Chunk));
      CdbLength = 10;
    } else {
      Cdb[0] = EFI_SCSI_OP_READ16;
      WriteUnaligned64 ((UINT64 *)&Cdb[2], SwapBytes64 (Lba));
      WriteUnaligned32 ((UINT32 *)&Cdb[10], SwapBytes32 (Chunk));
      CdbLength = sizeof (Cdb);
    }
    EFI_STATUS Status = SendReadCommand (Disk, Cdb, CdbLength, Buffer, Bytes);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Blocks -= Chunk;
    Lba += Chunk;
    Buffer = (UINT8 *)Buffer + Bytes;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
WriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
FlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
RemoveDisk (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN MONDRIAN_UFS_DISK             *Disk
  )
{
  EFI_STATUS Status;
  VOID       *Interface;

  Status = gBS->CloseProtocol (mController, &gEfiExtScsiPassThruProtocolGuid,
                               This->DriverBindingHandle, Disk->Handle);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = gBS->UninstallMultipleProtocolInterfaces (
                  Disk->Handle,
                  &gEfiBlockIoProtocolGuid, &Disk->BlockIo,
                  &gEfiDevicePathProtocolGuid, Disk->DevicePath,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    EFI_STATUS Reopen=gBS->OpenProtocol (mController, &gEfiExtScsiPassThruProtocolGuid, &Interface,
                       This->DriverBindingHandle, Disk->Handle, EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER);
    if (EFI_ERROR(Reopen)) Disk->Media.MediaPresent=FALSE;
    return Status;
  }
  FreePool (Disk->DevicePath);
  ZeroMem (Disk, sizeof (*Disk));
  return EFI_SUCCESS;
}

STATIC
int
ReadLayout (
  void      *Context,
  k60_u32   Lba,
  k60_u32   Blocks,
  k60_byte  *Data
  )
{
  MONDRIAN_UFS_DISK *Disk = Context;
#if MONDRIAN_WIN11_INSTALL
  if (Lba<K60_USER || Lba>K60_LAST) {
    K60_METADATA *Reader;
    return !EFI_ERROR(gBS->HandleProtocol(mController,&mK60ReadGuid,(VOID **)&Reader)) &&
           Reader && Reader->Read && !EFI_ERROR(Reader->Read(0,Lba,Blocks,Data));
  }
#endif
  return !EFI_ERROR (ReadBlocks (&Disk->BlockIo, Disk->Media.MediaId, Lba,
                                (UINTN)Blocks * K60_BLOCK, Data));
}

STATIC
EFI_STATUS
RestrictDisk (
  IN MONDRIAN_UFS_DISK  *Disk,
  IN BOOLEAN            DataView
  )
{
  EFI_BLOCK_IO_MEDIA *Media = &Disk->Media;
  if (Disk->ScsiLun != 0 || Media->BlockSize != K60_BLOCK ||
      Media->LastBlock != K60_LU_BLOCKS - 1 || Media->IoAlign > K60_BLOCK) {
    return EFI_UNSUPPORTED;
  }
  VOID *Scratch = AllocatePages (EFI_SIZE_TO_PAGES (K60_PROBE_BYTES));
  if (Scratch == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  unsigned Version;
  int Error = k60_detect (Disk, ReadLayout, Scratch, Media->LastBlock + 1, Media->BlockSize, &Version);
  FreePages (Scratch, EFI_SIZE_TO_PAGES (K60_PROBE_BYTES));
  if (Error != K60_VALID) {
    DEBUG ((DEBUG_ERROR, "K60 UFS: invalid private layout %d\n", Error));
    return EFI_COMPROMISED_DATA;
  }
  if (Version == K60_SYSTEM128 || Version == K60_SYSTEM461) {
    if (DataView) return EFI_COMPROMISED_DATA;
    Disk->BaseLba = K60_WINDOW;
    Media->LastBlock = k60_blocks (Version) - 1;
    return EFI_SUCCESS;
  }
  Disk->BaseLba = DataView ? K60_WINDOW : K60_USER;
  Media->LastBlock = (DataView ? K60_DISK_BLOCKS : K60_BOOT_BLOCKS) - 1;
  if (DataView) {
    VENDOR_DEVICE_PATH *Host = (VENDOR_DEVICE_PATH *)Disk->DevicePath;
    if (DevicePathType (&Host->Header) != HARDWARE_DEVICE_PATH ||
        DevicePathSubType (&Host->Header) != HW_VENDOR_DP ||
        DevicePathNodeLength (&Host->Header) != sizeof (*Host) ||
        !CompareGuid (&Host->Guid, &gSiliciumMondrianUfsControllerGuid)) {
      return EFI_UNSUPPORTED;
    }
    CopyGuid (&Host->Guid, &gSiliciumMondrianUfsDataGuid);
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
CreateDisk (
  IN EFI_DRIVER_BINDING_PROTOCOL   *This,
  IN EFI_EXT_SCSI_PASS_THRU_PROTOCOL *Scsi,
  IN UINT8                          *Target,
  IN UINT64                         ScsiLun,
  IN BOOLEAN                        DataView
  )
{
  MONDRIAN_UFS_DISK         *Disk = &mDisks[DataView ? 1 : ScsiLun >> 8];
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_STATUS                Status;
  VOID                      *Interface;

  if (Disk->Handle != NULL) {
    return EFI_ALREADY_STARTED;
  }
  Disk->Scsi = Scsi;
  Disk->ScsiLun = ScsiLun;
  Disk->BaseLba = 0;
  Status = ReadCapacity (Disk);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Scsi->BuildDevicePath (Scsi, Target, ScsiLun, &Node);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Disk->DevicePath = AppendDevicePathNode (DevicePathFromHandle (mController), Node);
  FreePool (Node);
  if (Disk->DevicePath == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Disk->Media.MediaId = 1;
  Disk->Media.MediaPresent = TRUE;
  Disk->Media.ReadOnly = TRUE;
  Disk->Media.IoAlign = Scsi->Mode->IoAlign;
  Disk->Media.LogicalBlocksPerPhysicalBlock = 1;
  Disk->BlockIo.Revision = EFI_BLOCK_IO_PROTOCOL_REVISION2;
  Disk->BlockIo.Media = &Disk->Media;
  Disk->BlockIo.Reset = ResetDisk;
  Disk->BlockIo.ReadBlocks = ReadBlocks;
  Disk->BlockIo.WriteBlocks = WriteBlocks;
  Disk->BlockIo.FlushBlocks = FlushBlocks;

  if (FeaturePcdGet (PcdMondrianUfsFlat)) {
    Status = RestrictDisk (Disk, DataView);
    if (EFI_ERROR (Status)) {
      FreePool (Disk->DevicePath);
      ZeroMem (Disk, sizeof (*Disk));
      return Status;
    }
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Disk->Handle,
                  &gEfiDevicePathProtocolGuid, Disk->DevicePath,
                  &gEfiBlockIoProtocolGuid, &Disk->BlockIo,
                  NULL
                  );
  if (!EFI_ERROR (Status)) {
    Status = gBS->OpenProtocol (mController, &gEfiExtScsiPassThruProtocolGuid, &Interface,
                                This->DriverBindingHandle, Disk->Handle,
                                EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER);
    if (EFI_ERROR (Status)) {
      EFI_STATUS Undo = gBS->UninstallMultipleProtocolInterfaces (Disk->Handle,
             &gEfiBlockIoProtocolGuid, &Disk->BlockIo,
             &gEfiDevicePathProtocolGuid, Disk->DevicePath, NULL);
      if (EFI_ERROR (Undo)) {
        Disk->Media.MediaPresent=FALSE;
        return Undo;
      }
      Disk->Handle = NULL;
    }
  }
  if (EFI_ERROR (Status)) {
    FreePool (Disk->DevicePath);
    ZeroMem (Disk, sizeof (*Disk));
  }
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Supported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  if (Controller != mController) {
    return EFI_UNSUPPORTED;
  }
  if (RemainingDevicePath != NULL &&
      (DevicePathType (RemainingDevicePath) != MESSAGING_DEVICE_PATH ||
       DevicePathSubType (RemainingDevicePath) != MSG_UFS_DP ||
       DevicePathNodeLength (RemainingDevicePath) != sizeof (UFS_DEVICE_PATH))) {
    return EFI_UNSUPPORTED;
  }
  return gBS->OpenProtocol (Controller, &gEfiExtScsiPassThruProtocolGuid, NULL,
                            This->DriverBindingHandle, Controller, EFI_OPEN_PROTOCOL_TEST_PROTOCOL);
}

STATIC
EFI_STATUS
EFIAPI
Start (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  EFI_EXT_SCSI_PASS_THRU_PROTOCOL  *Scsi;
  EFI_STATUS                      Status;
  EFI_STATUS                      Result = EFI_NOT_FOUND;
  UINT8                           Id[TARGET_MAX_BYTES];
  UINT8                           *Target = Id;
  UINT64                          Lun = 0;

  Status = gBS->OpenProtocol (Controller, &gEfiExtScsiPassThruProtocolGuid, (VOID **)&Scsi,
                              This->DriverBindingHandle, Controller, EFI_OPEN_PROTOCOL_BY_DRIVER);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  SetMem (Id, sizeof (Id), 0xFF);
  while (!EFI_ERROR (Scsi->GetNextTargetLun (Scsi, &Target, &Lun))) {
    // UFS encodes the regular LUN in the second byte of the SCSI LUN.
    if ((Lun & 0xFF) != 0 || (Lun >> 8) >= UFS_USER_LUNS) {
      continue;
    }
    if (RemainingDevicePath != NULL &&
        ((UFS_DEVICE_PATH *)RemainingDevicePath)->Lun != Lun >> 8) {
      continue;
    }
    if (FeaturePcdGet (PcdMondrianUfsFlat) && Lun != 0) {
      continue;
    }
    Status = CreateDisk (This, Scsi, Target, Lun, FALSE);
    if (!EFI_ERROR (Status) && FeaturePcdGet (PcdMondrianUfsFlat) &&
        !k60_system_last (mDisks[0].Media.LastBlock)) {
      Status = CreateDisk (This, Scsi, Target, Lun, TRUE);
      if (EFI_ERROR (Status)) {
        EFI_STATUS Undo=RemoveDisk (This, &mDisks[0]);
        if (EFI_ERROR (Undo)) return Undo;
      }
    }
    if (!EFI_ERROR (Status)) {
      Result = EFI_SUCCESS;
    } else if (Status != EFI_ALREADY_STARTED) {
      DEBUG ((DEBUG_ERROR, "K60 UFS LUN %u: Block I/O creation failed: %r\n", (UINT32)(Lun >> 8), Status));
      if (EFI_ERROR (Result)) {
        Result = Status;
      }
    }
  }
  if (EFI_ERROR (Result) && !mDisks[0].Handle && !mDisks[1].Handle) {
    gBS->CloseProtocol (Controller, &gEfiExtScsiPassThruProtocolGuid,
                        This->DriverBindingHandle, Controller);
  }
  return Result;
}

STATIC
EFI_STATUS
EFIAPI
Stop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer OPTIONAL
  )
{
  if (NumberOfChildren == 0) {
    return gBS->CloseProtocol (Controller, &gEfiExtScsiPassThruProtocolGuid,
                               This->DriverBindingHandle, Controller);
  }
  EFI_STATUS Status = EFI_SUCCESS;
  for (UINTN Child = 0; Child < NumberOfChildren; Child++) {
    EFI_STATUS Result = EFI_NOT_FOUND;
    for (UINTN Index = 0; Index < ARRAY_SIZE (mDisks); Index++) {
      if (mDisks[Index].Handle == ChildHandleBuffer[Child]) {
        Result = RemoveDisk (This, &mDisks[Index]);
        break;
      }
    }
    if (EFI_ERROR (Result)) {
      Status = EFI_DEVICE_ERROR;
    }
  }
  return Status;
}

STATIC EFI_DRIVER_BINDING_PROTOCOL mBinding = { Supported, Start, Stop, 0x10, NULL, NULL };

EFI_STATUS
EFIAPI
MondrianUfsEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS Status = EfiLibInstallDriverBindingComponentName2 (
                        ImageHandle, SystemTable, &mBinding, ImageHandle, NULL, NULL
                        );
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = InstallMondrianUfsHost (&mController);
  if (EFI_ERROR (Status)) {
    gBS->UninstallProtocolInterface (ImageHandle, &gEfiDriverBindingProtocolGuid, &mBinding);
  }
  return Status;
}
