/** @file
  Read the stock K60 signed ADSP image from the active modem volume.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FileHandleLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "AdspBoot.h"
#include <Library/PcdLib.h>

// Qualcomm A/B slot attribute, verified against Mondrian's boot_a/b GPT.
#define ABL_SLOT_ACTIVE      BIT50
#define ABL_SLOT_UNBOOTABLE  BIT55

#include "ModemRead.h"

// The K60 stock firmware uses split, relocatable Hexagon ELF32 images.
// Format: Linux drivers/soc/qcom/mdt_loader.c and PongPower/QcomMdt.c.
#define ELF_MACHINE_HEXAGON  164
#define ELF_PT_LOAD          1
#define MDT_TYPE_MASK        (7U << 24)
#define MDT_TYPE_HASH        (2U << 24)
#define MDT_RELOCATABLE      BIT27
#define MDT_MAX_HEADER_SIZE  SIZE_64KB
#define MDT_MAX_SEGMENTS     100
#define ADSP_READ_CHUNK      SIZE_256KB

typedef struct {
  UINT8   Ident[16];
  UINT16  Type;
  UINT16  Machine;
  UINT32  Version;
  UINT32  Entry;
  UINT32  ProgramOffset;
  UINT32  SectionOffset;
  UINT32  Flags;
  UINT16  HeaderSize;
  UINT16  ProgramEntrySize;
  UINT16  ProgramCount;
  UINT16  SectionEntrySize;
  UINT16  SectionCount;
  UINT16  SectionStrings;
} ADSP_ELF_HEADER;

typedef struct {
  UINT32  Type;
  UINT32  FileOffset;
  UINT32  VirtualAddress;
  UINT32  PhysicalAddress;
  UINT32  FileSize;
  UINT32  MemorySize;
  UINT32  Flags;
  UINT32  Alignment;
} ADSP_PROGRAM_HEADER;

STATIC_ASSERT (sizeof (ADSP_ELF_HEADER) == 52, "Unexpected ELF header size");
STATIC_ASSERT (sizeof (ADSP_PROGRAM_HEADER) == 32, "Unexpected program header size");

STATIC
EFI_STATUS
OpenActiveModem (
  OUT EFI_FILE_PROTOCOL  **Root,
  OUT UINTN              *Slot
  )
{
  STATIC CONST CHAR16              *CONST BootNames[] = { L"boot_a", L"boot_b" };
  STATIC CONST CHAR16              *CONST ModemNames[] = { L"modem_a", L"modem_b" };
  EFI_HANDLE                       *Handles;
  EFI_HANDLE                       Modem[ARRAY_SIZE (ModemNames)] = { NULL };
  EFI_PARTITION_INFO_PROTOCOL      *Info;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Volume;
  EFI_DEVICE_PATH_PROTOCOL         *Path;
  UINTN                            Count;
  UINTN                            ActiveMask;
  CHAR16                           Name[ARRAY_SIZE (Info->Info.Gpt.PartitionName) + 1];
  EFI_STATUS                       Status;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ActiveMask = 0;
  for (UINTN Index = 0; Index < Count; Index++) {
    Path = DevicePathFromHandle (Handles[Index]);
    if ((Path == NULL) || (DevicePathType (Path) != HARDWARE_DEVICE_PATH) ||
        (DevicePathSubType (Path) != HW_VENDOR_DP) ||
        (DevicePathNodeLength (Path) < sizeof (VENDOR_DEVICE_PATH)) ||
        !CompareGuid (&((VENDOR_DEVICE_PATH *)Path)->Guid, &gSiliciumMondrianUfsControllerGuid)) {
      continue;
    }

    Status = gBS->HandleProtocol (Handles[Index], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || (Info->Type != PARTITION_TYPE_GPT)) {
      continue;
    }

    CopyMem (Name, Info->Info.Gpt.PartitionName, sizeof (Info->Info.Gpt.PartitionName));
    Name[ARRAY_SIZE (Name) - 1] = L'\0';
    for (UINTN Candidate = 0; Candidate < ARRAY_SIZE (BootNames); Candidate++) {
      if ((StrCmp (Name, BootNames[Candidate]) == 0) &&
          ((Info->Info.Gpt.Attributes & (ABL_SLOT_ACTIVE | ABL_SLOT_UNBOOTABLE)) == ABL_SLOT_ACTIVE)) {
        ActiveMask |= 1U << Candidate;
      }

      if (StrCmp (Name, ModemNames[Candidate]) == 0) {
        Modem[Candidate] = Handles[Index];
      }
    }
  }

  FreePool (Handles);
  if ((ActiveMask != BIT0) && (ActiveMask != BIT1)) {
    return EFI_NOT_FOUND;
  }

  *Slot = (ActiveMask == BIT1) ? 1 : 0;
  if (Modem[*Slot] == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->HandleProtocol (Modem[*Slot], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Volume);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Volume->OpenVolume (Volume, Root);
}

STATIC
EFI_STATUS
ReadAdspFile (
  IN  EFI_FILE_PROTOCOL  *Root,
  IN  CONST CHAR16       *Path,
  IN  UINTN              Minimum,
  IN  UINTN              Maximum,
  IN OUT VOID            **Buffer,
  OUT UINTN              *FileSize OPTIONAL
  )
{
  EFI_FILE_PROTOCOL  *File;
  EFI_STATUS         Status;
  UINT64             Size;
  UINTN              Bytes;
  UINTN              Offset;
  BOOLEAN            Allocate;

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Allocate = (*Buffer == NULL);
  Status = FileHandleGetSize (File, &Size);
  if (!EFI_ERROR (Status) && ((Size < Minimum) || (Size > Maximum))) {
    Status = EFI_COMPROMISED_DATA;
  }

  if (!EFI_ERROR (Status) && Allocate) {
    *Buffer = AllocatePages (EFI_SIZE_TO_PAGES (Size));
    if (*Buffer == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
    }
  }

  if (!EFI_ERROR (Status)) {
    for (Offset = 0; Offset < Size; Offset += Bytes) {
      Bytes = MIN ((UINTN)Size - Offset, ADSP_READ_CHUNK);
      Status = File->Read (File, &Bytes, (UINT8 *)*Buffer + Offset);
      if (EFI_ERROR (Status)) {
        break;
      }

      if (Bytes != MIN ((UINTN)Size - Offset, ADSP_READ_CHUNK)) {
        Status = EFI_END_OF_FILE;
        break;
      }
    }

    if (EFI_ERROR (Status) && Allocate) {
      FreePages (*Buffer, EFI_SIZE_TO_PAGES (Size));
      *Buffer = NULL;
    }
  }

  File->Close (File);
  if (!EFI_ERROR (Status) && (FileSize != NULL)) {
    *FileSize = (UINTN)Size;
  }

  return Status;
}

STATIC
BOOLEAN
Loadable (
  IN CONST ADSP_PROGRAM_HEADER  *Program
  )
{
  return (Program->Type == ELF_PT_LOAD) && (Program->MemorySize != 0) &&
         ((Program->Flags & MDT_TYPE_MASK) != MDT_TYPE_HASH);
}

STATIC
EFI_STATUS
GetAdspImageLayout (
  IN  CONST ADSP_FIRMWARE         *Firmware,
  OUT CONST ADSP_PROGRAM_HEADER  **Programs,
  OUT UINTN                      *Count,
  OUT UINT64                     *ImageBase,
  OUT UINTN                      *ImageSize
  )
{
  STATIC CONST UINT8         Ident[] = { 0x7F, 'E', 'L', 'F', 1, 1, 1 };
  CONST ADSP_ELF_HEADER      *Header;
  CONST ADSP_PROGRAM_HEADER  *Program;
  UINT32                     HeaderEnd;
  UINT32                     HashSize;
  UINT64                     Lowest;
  UINT64                     Highest;
  UINT64                     End;
  BOOLEAN                    Relocatable;

  Header = Firmware->Metadata;
  if ((CompareMem (Header->Ident, Ident, sizeof (Ident)) != 0) ||
      (Header->Machine != ELF_MACHINE_HEXAGON) || (Header->Type != 2) || (Header->Version != 1) ||
      (Header->HeaderSize != sizeof (*Header)) || (Header->ProgramEntrySize != sizeof (*Program)) ||
      (Header->ProgramCount < 3) || (Header->ProgramCount > MDT_MAX_SEGMENTS) ||
      (Header->ProgramOffset < sizeof (*Header)) || ((Header->ProgramOffset & 3) != 0) ||
      (Header->ProgramOffset > Firmware->MetadataSize) ||
      (Header->ProgramCount > (Firmware->MetadataSize - Header->ProgramOffset) / sizeof (*Program))) {
    return EFI_COMPROMISED_DATA;
  }

  *Programs = (CONST ADSP_PROGRAM_HEADER *)((UINT8 *)Firmware->Metadata + Header->ProgramOffset);
  *Count    = Header->ProgramCount;
  HeaderEnd = Header->ProgramOffset + (UINT32)(*Count * sizeof (*Program));
  if (((*Programs)[0].Type != 0) || ((*Programs)[0].FileOffset != 0) ||
      ((*Programs)[0].FileSize < HeaderEnd) || ((*Programs)[0].FileSize >= Firmware->MetadataSize)) {
    return EFI_COMPROMISED_DATA;
  }

  HashSize    = 0;
  Lowest      = MAX_UINT64;
  Highest     = 0;
  Relocatable = FALSE;
  for (UINTN Index = 1; Index < *Count; Index++) {
    Program = &(*Programs)[Index];
    if ((Program->Flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) {
      if ((HashSize != 0) || (Program->FileSize == 0)) {
        return EFI_COMPROMISED_DATA;
      }

      HashSize = Program->FileSize;
    }

    if (Loadable (Program)) {
      if (Program->FileSize > Program->MemorySize) {
        return EFI_COMPROMISED_DATA;
      }

      End         = (UINT64)Program->PhysicalAddress + Program->MemorySize;
      Lowest      = MIN (Lowest, Program->PhysicalAddress);
      Highest     = MAX (Highest, End);
      Relocatable = Relocatable || ((Program->Flags & MDT_RELOCATABLE) != 0);
    }
  }

  Highest = ALIGN_VALUE (Highest, EFI_PAGE_SIZE);
  if (!Relocatable || (Highest <= Lowest) || ((Lowest & EFI_PAGE_MASK) != 0) ||
      (HashSize != Firmware->MetadataSize - (*Programs)[0].FileSize)) {
    return EFI_COMPROMISED_DATA;
  }

  *ImageBase = Lowest;
  *ImageSize = (UINTN)(Highest - Lowest);
  return EFI_SUCCESS;
}

EFI_STATUS
MondrianReadAdspFirmware (
  OUT ADSP_FIRMWARE  *Firmware
  )
{
  EFI_MEMORY_REGION_DESCRIPTOR  Region;
  CONST ADSP_PROGRAM_HEADER     *Programs;
  EFI_FILE_PROTOCOL             *Root;
  EFI_STATUS                    Status;
  UINT64                        ImageBase;
  UINTN                         Count;
  UINTN                         Slot;
  VOID                          *Target;
  CHAR16                        Path[24];

  ZeroMem (Firmware, sizeof (*Firmware));
  Status = LocateMemoryRegionByName ("adsp_region", &Region);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Region.MemoryType != EfiReservedMemoryType) || (Region.ArmAttributes != UNCACHED_UNBUFFERED) ||
      ((Region.Address & EFI_PAGE_MASK) != 0)) {
    return EFI_NO_MAPPING;
  }

  MODEM Local = {0};
  Root = NULL;
  Status = FeaturePcdGet (PcdMondrianUfsFlat) ? PrivateOpen (&Local, &Slot) :
            OpenActiveModem (&Root, &Slot);
  if (EFI_ERROR (Status)) {
    if (Local.Page) FreePages (Local.Page, 17);
    USB_REPORT (L"ADSP active modem: %r\r\n", Status);
    return Status;
  }

  USB_REPORT (L"ADSP firmware: modem_%c\r\n", Slot == 0 ? L'a' : L'b');
  Status = !Root ? PrivateFile (&Local, 0, sizeof (ADSP_ELF_HEADER), MDT_MAX_HEADER_SIZE,
                                  &Firmware->Metadata, &Firmware->MetadataSize) :
           ReadAdspFile (Root, L"\\image\\adsp.mdt", sizeof (ADSP_ELF_HEADER), MDT_MAX_HEADER_SIZE,
                        &Firmware->Metadata, &Firmware->MetadataSize);
  if (EFI_ERROR (Status)) {
    goto Close;
  }

  Status = GetAdspImageLayout (Firmware, &Programs, &Count, &ImageBase, &Firmware->Size);
  if (EFI_ERROR (Status)) {
    goto Close;
  }

  if (Firmware->Size > Region.Length) {
    Status = EFI_BAD_BUFFER_SIZE;
    goto Close;
  }

  Firmware->Address = Region.Address;
  Firmware->Image   = AllocateZeroPool (Firmware->Size);
  if (Firmware->Image == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Close;
  }

  for (UINTN Index = 1; Index < Count; Index++) {
    if (!Loadable (&Programs[Index]) || (Programs[Index].FileSize == 0)) {
      continue;
    }

    Target = (UINT8 *)Firmware->Image + (Programs[Index].PhysicalAddress - ImageBase);
    UnicodeSPrint (Path, sizeof (Path), L"\\image\\adsp.b%02u", Index);
    Status = !Root ? PrivateFile (&Local, Index, Programs[Index].FileSize, Programs[Index].FileSize, &Target, NULL) :
             ReadAdspFile (Root, Path, Programs[Index].FileSize, Programs[Index].FileSize, &Target, NULL);
    if (EFI_ERROR (Status)) {
      USB_REPORT (L"ADSP segment b%02u: %r\r\n", Index, Status);
      break;
    }
  }

Close:
  if (Local.Page) FreePages (Local.Page, 17);
  if (Root) Root->Close (Root);
  if (EFI_ERROR (Status)) {
    MondrianReleaseAdspFirmware (Firmware);
  }

  return Status;
}

VOID
MondrianReleaseAdspFirmware (
  IN OUT ADSP_FIRMWARE  *Firmware
  )
{
  if (Firmware->Metadata != NULL) {
    FreePages (Firmware->Metadata, EFI_SIZE_TO_PAGES (Firmware->MetadataSize));
  }

  if (Firmware->Image != NULL) {
    FreePool (Firmware->Image);
  }

  ZeroMem (Firmware, sizeof (*Firmware));
}
