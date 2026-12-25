/** @file
  Apply the K60 ADSP load-state and proxy rail requests.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MondrianAdspSmemLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiLib.h>

#include "AdspBoot.h"

// linux-mondrian: qcom_aoss.c and sm8450.dtsi (AOSS QMP via IPCC).
#define AOSS_QMP_BASE       0x0C300000
#define AOSS_QMP_SIZE       0x400
#define AOSS_MAGIC          0x4D41494C
#define AOSS_UP             0xFFFF
#define AOSS_LINK_REMOTE    (AOSS_QMP_BASE + 0x0C)
#define AOSS_LINK_REMOTE_ACK  (AOSS_QMP_BASE + 0x10)
#define AOSS_CH_REMOTE      (AOSS_QMP_BASE + 0x14)
#define AOSS_CH_REMOTE_ACK  (AOSS_QMP_BASE + 0x18)
#define AOSS_LINK_APPS      (AOSS_QMP_BASE + 0x24)
#define AOSS_LINK_APPS_ACK  (AOSS_QMP_BASE + 0x28)
#define AOSS_CH_APPS        (AOSS_QMP_BASE + 0x2C)
#define AOSS_CH_APPS_ACK    (AOSS_QMP_BASE + 0x30)
#define AOSS_SEND_SIZE      (AOSS_QMP_BASE + 0x34)
#define AOSS_SEND_OFFSET    (AOSS_QMP_BASE + 0x38)
#define AOSS_MSG_SIZE       64

// K60 stock DT and linux-mondrian sm8450.dtsi put ACTIVE_TCS first,
// with three slots. rpmh_probe_tcs_config assigns them indices 0 to 2.
#define RSC_BASE            0x17A20000
#define RSC_TCS_BASE        (RSC_BASE + 0xD00)
#define RSC_TCS_STRIDE      0x2A0
#define RSC_ACTIVE_COUNT    3
#define RSC_IRQ_ENABLE      (RSC_TCS_BASE + 0x00)
#define RSC_IRQ_STATUS      (RSC_TCS_BASE + 0x04)
#define RSC_IRQ_CLEAR       (RSC_TCS_BASE + 0x08)
#define TCS_WAIT_COMPLETE   0x10
#define TCS_CONTROL         0x14
#define TCS_STATUS          0x18
#define TCS_CMD_ENABLE      0x1C
#define TCS_CMD_MSGID       0x30
#define TCS_CMD_ADDRESS     0x34
#define TCS_CMD_DATA        0x38
#define TCS_CMD_STATUS      0x3C
#define TCS_CMD_STRIDE      20
#define TCS_AMC_MODE        BIT16
#define TCS_AMC_TRIGGER     BIT24
#define TCS_WRITE_RESPONSE  0x10108
#define TCS_RESPONSE_DONE   (BIT16 | BIT8)

// Linux cmd-db.c. The vendor K60 ADSP DT requests level 384 for LCX and LMX.
#define CMD_DB_BASE         0x80860000
#define CMD_DB_SIZE         0x20000
#define CMD_DB_MAGIC        0x0C0330DB
#define CMD_DB_GROUPS       8
#define CMD_DB_GROUP_SIZE   16
#define CMD_DB_ENTRY_SIZE   24
#define CMD_DB_HEADER_SIZE  144
#define ADSP_PROXY_LEVEL    384

STATIC
BOOLEAN
WaitRegister (
  IN UINTN   Register,
  IN UINT32  Mask,
  IN UINT32  Value,
  IN UINTN   TimeoutUs
  )
{
  for (UINTN Elapsed = 0; Elapsed < TimeoutUs; Elapsed += 10) {
    if ((MmioRead32 (Register) & Mask) == Value) {
      return TRUE;
    }

    MicroSecondDelay (10);
  }

  return FALSE;
}

EFI_STATUS
MondrianAdspLoadState (
  IN BOOLEAN  On
  )
{
  STATIC CONST CHAR8  LoadOn[]  = "{class: image, res: load_state, name: adsp, val: on}";
  STATIC CONST CHAR8  LoadOff[] = "{class: image, res: load_state, name: adsp, val: off}";
  UINT32              Message[AOSS_MSG_SIZE / sizeof (UINT32)] = { 0 };
  UINT32              Offset;
  UINT32              Size;
  UINTN               Mailbox;

  if ((MmioRead32 (AOSS_QMP_BASE) != AOSS_MAGIC) || (MmioRead32 (AOSS_QMP_BASE + 4) != 1)) {
    return EFI_UNSUPPORTED;
  }

  Offset = MmioRead32 (AOSS_SEND_OFFSET);
  Size   = MmioRead32 (AOSS_SEND_SIZE);
  if (((Offset & 3) != 0) || (Offset < 0x3C) || (Offset >= AOSS_QMP_SIZE) ||
      (Size < AOSS_MSG_SIZE + sizeof (UINT32)) || (Size > AOSS_QMP_SIZE - Offset)) {
    return EFI_COMPROMISED_DATA;
  }

  if ((MmioRead32 (AOSS_LINK_APPS) != AOSS_UP) || (MmioRead32 (AOSS_LINK_APPS_ACK) != AOSS_UP) ||
      (MmioRead32 (AOSS_CH_APPS) != AOSS_UP) || (MmioRead32 (AOSS_CH_REMOTE) != AOSS_UP) ||
      (MmioRead32 (AOSS_CH_APPS_ACK) != AOSS_UP)) {
    MmioWrite32 (AOSS_LINK_REMOTE_ACK, MmioRead32 (AOSS_LINK_REMOTE));
    MmioWrite32 (AOSS_LINK_APPS, AOSS_UP);
    MondrianRingAdspIpcc (ADSP_IPCC_AOP, ADSP_IPCC_GLINK_QMP);
    if (!WaitRegister (AOSS_LINK_APPS_ACK, MAX_UINT32, AOSS_UP, 1000000)) {
      return EFI_TIMEOUT;
    }

    MmioWrite32 (AOSS_CH_APPS, AOSS_UP);
    MondrianRingAdspIpcc (ADSP_IPCC_AOP, ADSP_IPCC_GLINK_QMP);
    if (!WaitRegister (AOSS_CH_REMOTE, MAX_UINT32, AOSS_UP, 1000000)) {
      return EFI_TIMEOUT;
    }

    MmioWrite32 (AOSS_CH_REMOTE_ACK, AOSS_UP);
    MondrianRingAdspIpcc (ADSP_IPCC_AOP, ADSP_IPCC_GLINK_QMP);
    if (!WaitRegister (AOSS_CH_APPS_ACK, MAX_UINT32, AOSS_UP, 1000000)) {
      return EFI_TIMEOUT;
    }
  }

  Mailbox = AOSS_QMP_BASE + Offset;
  if (!WaitRegister (Mailbox, MAX_UINT32, 0, 1000000)) {
    return EFI_NOT_READY;
  }

  CopyMem (Message, On ? LoadOn : LoadOff, On ? sizeof (LoadOn) : sizeof (LoadOff));
  for (UINTN Index = 0; Index < ARRAY_SIZE (Message); Index++) {
    MmioWrite32 (Mailbox + sizeof (UINT32) * (Index + 1), Message[Index]);
  }

  __asm__ volatile ("dsb oshst" ::: "memory");
  MmioWrite32 (Mailbox, sizeof (Message));
  MondrianRingAdspIpcc (ADSP_IPCC_AOP, ADSP_IPCC_GLINK_QMP);
  return WaitRegister (Mailbox, MAX_UINT32, 0, 1000000) ? EFI_SUCCESS : EFI_TIMEOUT;
}

STATIC
EFI_STATUS
FindProxyLevel (
  IN  CONST CHAR8  Resource[8],
  OUT UINT32      *Address,
  OUT UINT32      *Level
  )
{
  CONST UINT8  *Db   = (CONST UINT8 *)(UINTN)CMD_DB_BASE;
  CONST UINT8  *Data = Db + CMD_DB_HEADER_SIZE;
  CONST UINT8  *Group;
  CONST UINT8  *Entry;
  UINTN        EntriesOffset;
  UINTN        DataOffset;
  UINTN        Count;
  UINTN        AuxOffset;
  UINTN        AuxSize;

  if (ReadUnaligned32 ((CONST UINT32 *)(Db + 4)) != CMD_DB_MAGIC) {
    return EFI_UNSUPPORTED;
  }

  for (UINTN Index = 0; Index < CMD_DB_GROUPS; Index++) {
    Group = Db + 8 + Index * CMD_DB_GROUP_SIZE;
    if (ReadUnaligned16 ((CONST UINT16 *)Group) == 0) {
      break;
    }

    EntriesOffset = ReadUnaligned16 ((CONST UINT16 *)(Group + 2));
    DataOffset    = ReadUnaligned16 ((CONST UINT16 *)(Group + 4));
    Count         = ReadUnaligned16 ((CONST UINT16 *)(Group + 6));
    if (Count > (CMD_DB_SIZE - CMD_DB_HEADER_SIZE - EntriesOffset) / CMD_DB_ENTRY_SIZE) {
      return EFI_COMPROMISED_DATA;
    }

    for (UINTN Item = 0; Item < Count; Item++) {
      Entry = Data + EntriesOffset + Item * CMD_DB_ENTRY_SIZE;
      if (CompareMem (Entry, Resource, 8) != 0) {
        continue;
      }

      AuxSize   = ReadUnaligned16 ((CONST UINT16 *)(Entry + 20));
      AuxOffset = DataOffset + ReadUnaligned16 ((CONST UINT16 *)(Entry + 22));
      if (((AuxSize & 1) != 0) || (AuxOffset > CMD_DB_SIZE - CMD_DB_HEADER_SIZE) ||
          (AuxSize > CMD_DB_SIZE - CMD_DB_HEADER_SIZE - AuxOffset)) {
        return EFI_COMPROMISED_DATA;
      }

      for (UINTN Candidate = 0; Candidate < AuxSize / sizeof (UINT16); Candidate++) {
        if (ReadUnaligned16 ((CONST UINT16 *)(Data + AuxOffset + Candidate * sizeof (UINT16))) >= ADSP_PROXY_LEVEL) {
          *Address = ReadUnaligned32 ((CONST UINT32 *)(Entry + 16));
          *Level   = (UINT32)Candidate;
          return (*Address != 0) ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
        }
      }

      return EFI_NOT_FOUND;
    }
  }

  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
VoteProxyRail (
  IN CONST CHAR8  *Resource,
  IN UINT32       Address,
  IN UINT32       Level
  )
{
  UINTN   Tcs;
  UINTN   Candidate;
  UINT32  TcsBit;
  UINT32  Control;
  UINT32  Capabilities;
  UINT32  Enabled;
  UINT32  Commands;
  UINT32  Interrupts;
  UINT32  Reply;
  BOOLEAN Progress;
  BOOLEAN Complete;

  Capabilities = MmioRead32 (RSC_BASE + 0x0C);
  Commands     = (Capabilities >> 27) & 31;
  if ((((MmioRead32 (RSC_BASE) >> 16) & 0xFF) >= 3) ||
      (((Capabilities >> 12) & 63) < RSC_ACTIVE_COUNT) || (Commands == 0)) {
    return EFI_UNSUPPORTED;
  }

  Tcs    = 0;
  TcsBit = 0;
  for (UINTN Index = 0; Index < RSC_ACTIVE_COUNT; Index++) {
    Candidate = RSC_TCS_BASE + Index * RSC_TCS_STRIDE;
    Enabled   = MmioRead32 (Candidate + TCS_CMD_ENABLE);
    if (MmioRead32 (Candidate + TCS_STATUS) != 0) {
      if ((Tcs == 0) && (Enabled == 0)) {
        Tcs    = Candidate;
        TcsBit = 1U << Index;
      }

      continue;
    }

    for (UINT32 Cmd = 0; Cmd < MIN (Commands, 16U); Cmd++) {
      if (((Enabled & (1U << Cmd)) != 0) &&
          (MmioRead32 (Candidate + TCS_CMD_ADDRESS + Cmd * TCS_CMD_STRIDE) == Address)) {
        return EFI_NOT_READY;
      }
    }
  }

  if (Tcs == 0) {
    return EFI_NOT_READY;
  }

  // Linux __tcs_set_trigger clears the trigger before clearing AMC mode,
  // and commits the mode register before issuing the next trigger.
  Control = MmioAnd32 (Tcs + TCS_CONTROL, ~(UINT32)TCS_AMC_TRIGGER);
  if (!WaitRegister (Tcs + TCS_CONTROL, TCS_AMC_TRIGGER, 0, 1000)) {
    return EFI_TIMEOUT;
  }

  MmioWrite32 (Tcs + TCS_CONTROL, Control & ~TCS_AMC_MODE);
  MmioWrite32 (RSC_IRQ_CLEAR, TcsBit);
  if (!WaitRegister (RSC_IRQ_STATUS, TcsBit, 0, 10000)) {
    return EFI_TIMEOUT;
  }

  Interrupts = MmioRead32 (RSC_IRQ_ENABLE);
  MmioWrite32 (RSC_IRQ_ENABLE, Interrupts | TcsBit);
  MmioWrite32 (Tcs + TCS_CMD_MSGID, TCS_WRITE_RESPONSE);
  MmioWrite32 (Tcs + TCS_CMD_ADDRESS, Address);
  MmioWrite32 (Tcs + TCS_CMD_DATA, Level);
  MmioWrite32 (Tcs + TCS_WAIT_COMPLETE, BIT0);
  MmioWrite32 (Tcs + TCS_CMD_ENABLE, BIT0);
  MmioWrite32 (Tcs + TCS_CONTROL, TCS_AMC_MODE);
  if (!WaitRegister (Tcs + TCS_CONTROL, TCS_AMC_MODE, TCS_AMC_MODE, 1000)) {
    MmioWrite32 (Tcs + TCS_CMD_ENABLE, 0);
    MmioWrite32 (RSC_IRQ_ENABLE, Interrupts);
    return EFI_DEVICE_ERROR;
  }

  Progress = (MmioRead32 (Tcs + TCS_CMD_STATUS) & TCS_RESPONSE_DONE) != TCS_RESPONSE_DONE;
  Complete = FALSE;
  Reply    = 0;
  MmioWrite32 (Tcs + TCS_CONTROL, TCS_AMC_MODE | TCS_AMC_TRIGGER);
  for (UINTN Elapsed = 0; Elapsed < 100000; Elapsed += 10) {
    Reply   = MmioRead32 (Tcs + TCS_CMD_STATUS);
    Control = MmioRead32 (Tcs + TCS_STATUS);
    if ((Reply & TCS_RESPONSE_DONE) != TCS_RESPONSE_DONE || (Control == 0)) {
      Progress = TRUE;
    } else if (Progress || ((MmioRead32 (RSC_IRQ_STATUS) & TcsBit) != 0)) {
      Complete = TRUE;
      break;
    }

    MicroSecondDelay (10);
  }

  if (!Complete) {
    // Do not clear the command or trigger if AOP still owns the transfer.
    USB_REPORT (L"RPMh %a TCS %u: %08x/%08x\r\n", Resource,
           (Tcs - RSC_TCS_BASE) / RSC_TCS_STRIDE, Control, Reply);
    MmioWrite32 (RSC_IRQ_ENABLE, Interrupts);
    return EFI_TIMEOUT;
  }

  MmioWrite32 (Tcs + TCS_CONTROL, TCS_AMC_MODE);
  if (!WaitRegister (Tcs + TCS_CONTROL, TCS_AMC_TRIGGER, 0, 1000)) {
    MmioWrite32 (RSC_IRQ_ENABLE, Interrupts);
    return EFI_DEVICE_ERROR;
  }

  MmioWrite32 (Tcs + TCS_CONTROL, 0);
  MmioWrite32 (Tcs + TCS_CMD_ENABLE, 0);
  MmioWrite32 (RSC_IRQ_CLEAR, TcsBit);
  MmioWrite32 (RSC_IRQ_ENABLE, Interrupts);
  return EFI_SUCCESS;
}

EFI_STATUS
MondrianVoteAdspRails (
  VOID
  )
{
  STATIC CONST CHAR8  Rails[][8] = { "lcx.lvl", "lmx.lvl" };
  UINT32              Address[ARRAY_SIZE (Rails)];
  UINT32              Level[ARRAY_SIZE (Rails)];
  EFI_STATUS          Status;

  for (UINTN Index = 0; Index < ARRAY_SIZE (Rails); Index++) {
    Status = FindProxyLevel (Rails[Index], &Address[Index], &Level[Index]);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  for (UINTN Index = 0; Index < ARRAY_SIZE (Rails); Index++) {
    Status = VoteProxyRail (Rails[Index], Address[Index], Level[Index]);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}
