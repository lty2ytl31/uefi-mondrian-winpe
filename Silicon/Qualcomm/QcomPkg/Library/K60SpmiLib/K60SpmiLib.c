/** @file
  K60 primary SPMI v7 arbiter (linux-mondrian: sm8450.dtsi spmi@c400000).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/K60SpmiLib.h>
#include <Library/TimerLib.h>

#define SPMI_CORE_BASE           0x0C400000
#define SPMI_OWNER_BASE          0x0C42D000
#define SPMI_OBSERVER_BASE       0x0C440000
#define SPMI_CHANNEL_BASE        0x0C500000

#define SPMI_VERSION_MASK        0xF0000000
#define SPMI_VERSION_7           0x70000000
#define SPMI_FEATURES            0x4
#define SPMI_APID_COUNT_MASK     0x7FF
#define SPMI_APID_MAP            0x2000
#define SPMI_PPID_MASK           0xFFF
#define SPMI_MAX_APIDS           1024
#define SPMI_OWNER_MASK          0x7
#define SPMI_APPS_EE             0
#define SPMI_OBSERVER_STRIDE     0x20
#define SPMI_CHANNEL_STRIDE      0x1000

#define SPMI_STATUS              0x08
#define SPMI_WRITE_DATA          0x10
#define SPMI_READ_DATA           0x18
#define SPMI_DONE                BIT0
#define SPMI_ERROR_BITS          (BIT1 | BIT2 | BIT3)
#define SPMI_EXT_READL           1
#define SPMI_READ                15
#define SPMI_TIMEOUT_US          1000

// Preserve the ordering used by the K60 keypad and SDAM transactions.
STATIC
UINT32
ReadArbiterRegister (
  IN UINTN  Address
  )
{
  UINT32  Value;

  Value = MmioRead32 (Address);
  __asm__ volatile ("dmb oshld" ::: "memory");
  return Value;
}

STATIC
VOID
WriteArbiterRegister (
  IN UINTN   Address,
  IN UINT32  Value
  )
{
  __asm__ volatile ("dmb oshst" ::: "memory");
  MmioWrite32 (Address, Value);
  __asm__ volatile ("dsb osh" ::: "memory");
}

EFI_STATUS
EFIAPI
K60SpmiFindChannel (
  IN  UINT16   Ppid,
  IN  BOOLEAN  RequireAppsOwner,
  OUT UINT16   *Apid,
  OUT UINT8    *WriteEe OPTIONAL
  )
{
  UINT32  Count;
  UINT32  Map;
  UINT8   Owner;

  if ((Apid == NULL) || (Ppid > SPMI_PPID_MASK)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((ReadArbiterRegister (SPMI_CORE_BASE) & SPMI_VERSION_MASK) != SPMI_VERSION_7) {
    return EFI_UNSUPPORTED;
  }

  Count = ReadArbiterRegister (SPMI_CORE_BASE + SPMI_FEATURES) & SPMI_APID_COUNT_MASK;
  if ((Count == 0) || (Count > SPMI_MAX_APIDS)) {
    return EFI_UNSUPPORTED;
  }

  for (UINT16 Index = 0; Index < Count; Index++) {
    Map = ReadArbiterRegister (SPMI_CORE_BASE + SPMI_APID_MAP + sizeof (Map) * Index);
    if ((Map == 0) || (((Map >> 8) & SPMI_PPID_MASK) != Ppid)) {
      continue;
    }

    Owner = ReadArbiterRegister (SPMI_OWNER_BASE + sizeof (Map) * Index) & SPMI_OWNER_MASK;
    if (RequireAppsOwner && (Owner != SPMI_APPS_EE)) {
      continue;
    }

    if (WriteEe != NULL) {
      *WriteEe = Owner;
    }

    *Apid = Index;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
WaitForSpmiCompletion (
  IN UINTN  Channel
  )
{
  for (UINTN Elapsed = 0; Elapsed < SPMI_TIMEOUT_US; Elapsed++) {
    UINT32  Status = ReadArbiterRegister (Channel + SPMI_STATUS);

    if ((Status & SPMI_DONE) != 0) {
      return ((Status & SPMI_ERROR_BITS) != 0) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
    }

    MicroSecondDelay (1);
  }

  return EFI_TIMEOUT;
}

EFI_STATUS
EFIAPI
K60SpmiReadByte (
  IN  UINT16  Apid,
  IN  UINT8   Register,
  OUT UINT8   *Value
  )
{
  UINTN       Channel;
  UINT32      Address;
  EFI_STATUS  Status;

  if ((Apid >= SPMI_MAX_APIDS) || (Value == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Channel = SPMI_OBSERVER_BASE + SPMI_OBSERVER_STRIDE * (UINTN)Apid;
  Address = (UINT32)Register << 4;
  WriteArbiterRegister (Channel, (SPMI_READ << 27) | Address);
  Status = WaitForSpmiCompletion (Channel);
  if (EFI_ERROR (Status)) {
    WriteArbiterRegister (Channel, (SPMI_EXT_READL << 27) | Address);
    Status = WaitForSpmiCompletion (Channel);
  }

  if (!EFI_ERROR (Status)) {
    *Value = (UINT8)ReadArbiterRegister (Channel + SPMI_READ_DATA);
  }

  return Status;
}

EFI_STATUS
EFIAPI
K60SpmiWriteByte (
  IN UINT16  Apid,
  IN UINT8   Register,
  IN UINT8   Value
  )
{
  UINTN  Channel;

  if (Apid >= SPMI_MAX_APIDS) {
    return EFI_INVALID_PARAMETER;
  }

  if ((ReadArbiterRegister (SPMI_OWNER_BASE + sizeof (UINT32) * Apid) & SPMI_OWNER_MASK) != SPMI_APPS_EE) {
    return EFI_ACCESS_DENIED;
  }

  Channel = SPMI_CHANNEL_BASE + SPMI_CHANNEL_STRIDE * (UINTN)Apid;
  WriteArbiterRegister (Channel + SPMI_WRITE_DATA, Value);
  // EXT_WRITEL uses opcode zero and a length field of zero for one byte.
  WriteArbiterRegister (Channel, (UINT32)Register << 4);
  return WaitForSpmiCompletion (Channel);
}
