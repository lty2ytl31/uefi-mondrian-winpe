/** @file
  Initialize the K60 Type-C port manager over ADSP PMIC GLINK.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MondrianAdspSmemLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiLib.h>

#include "AdspBoot.h"
#include "QcomGlink/QcomGlink.h"

// linux-mondrian: drivers/usb/typec/ucsi/ucsi_glink.c and pmic_glink.h.
#define PMIC_OWNER_USBC       32779
#define PMIC_TYPE_REQUEST    1
#define PMIC_UCSI_READ       0x11
#define PMIC_UCSI_WRITE      0x12
#define PMIC_UCSI_NOTIFY     0x13
#define PMIC_INTENT_SIZE     1024
#define PMIC_INTENT_COUNT    4

#define UCSI_V1_SIZE         48
#define UCSI_V2_SIZE         528
#define UCSI_V2              0x0200
#define UCSI_CCI_OFFSET      4
#define UCSI_CONTROL_OFFSET  8
#define UCSI_DATA_OFFSET     16
#define UCSI_CCI_CONNECTOR   0xFE
#define UCSI_CCI_UNSUPPORTED BIT25
#define UCSI_CCI_RESET       BIT27
#define UCSI_CCI_BUSY        BIT28
#define UCSI_CCI_ACK         BIT29
#define UCSI_CCI_ERROR       BIT30
#define UCSI_CCI_COMPLETE    BIT31

#define UCSI_PPM_RESET       0x01
#define UCSI_ACK_CC_CI       0x04
#define UCSI_SET_NOTIFY      0x05
#define UCSI_GET_CAPABILITY  0x06
#define UCSI_GET_STATUS      0x12
#define UCSI_ACK_CONNECTOR   BIT16
#define UCSI_ACK_COMMAND     BIT17
#define UCSI_NOTIFY_BASIC    (BIT16 | BIT31)
#define UCSI_NOTIFY          (UCSI_NOTIFY_BASIC | BIT27 | BIT28 | BIT30)
#define UCSI_CONNECTOR_1     BIT16

#define UCSI_CONNECT_CHANGE  BIT14
#define UCSI_ATTACHED        BIT19
#define UCSI_SOURCE          BIT20
#define UCSI_PARTNER_SHIFT   29
#define UCSI_PARTNER_UFP     2
#define UCSI_CABLE_AND_UFP   4

#define GLINK_SMEM_FIFO_SIZE  0x4000
#define GLINK_OPEN_TIMEOUT_US 4000000
#define PMIC_REPLY_TIMEOUT_US 1500000
#define UCSI_CMD_TIMEOUT_US   2500000
#define UCSI_ATTACH_WAIT_US   1500000
#define UCSI_IDLE_CHECK_US    1000000

typedef struct {
  UINT32  Owner;
  UINT32  Type;
  UINT32  Opcode;
} PMIC_MESSAGE;

typedef struct {
  PMIC_MESSAGE  Header;
  UINT8         Data[UCSI_V2_SIZE + sizeof (UINT32)];
} PMIC_UCSI_MESSAGE;

STATIC QcomGlink         mGlink;
STATIC QcomGlinkChannel  *mPmicChannel;
STATIC UINT8            mReceiveIntents[PMIC_INTENT_SIZE * PMIC_INTENT_COUNT];
STATIC UINT32           mPendingOpcode;
STATIC EFI_STATUS       mReplyStatus;
STATIC UINT8            mUcsiBuffer[UCSI_V2_SIZE];
STATIC UINT32           mUcsiBytes;
STATIC UINT16           mUcsiVersion;
STATIC BOOLEAN          mPpmReady;
STATIC BOOLEAN          mCheckConnector;
STATIC BOOLEAN          mHostPartner;
STATIC UINT64           mLastConnectorRead;
STATIC CONST CHAR16      *mUcsiStage;

STATIC
BOOLEAN
TimedOut (
  IN UINT64  Start,
  IN UINTN   TimeoutUs
  )
{
  return GetTimeInNanoSecond (GetPerformanceCounter () - Start) >= MultU64x32 (TimeoutUs, 1000);
}

STATIC
VOID
KickPmicGlink (
  IN VOID  *Context
  )
{
  MondrianRingAdspIpcc (ADSP_IPCC_LPASS, ADSP_IPCC_GLINK_QMP);
}

STATIC
VOID
PmicLinkState (
  IN VOID              *Context,
  IN QcomGlinkChannel  *Channel,
  IN INT32             Up
  )
{
  if (Up == 0) {
    mCheckConnector = FALSE;
    mHostPartner   = FALSE;
    mPpmReady      = FALSE;
    mUcsiVersion   = 0;
    mPendingOpcode = 0;
    mReplyStatus   = EFI_NOT_READY;
  }
}

STATIC
VOID
ReceivePmicReply (
  IN VOID              *Context,
  IN QcomGlinkChannel  *Channel,
  IN CONST UINT8       *Message,
  IN UINT32            Bytes
  )
{
  PMIC_MESSAGE  Header;
  UINT32        Payload;
  UINT32        ReturnCode;

  if (Bytes < sizeof (Header)) {
    return;
  }

  CopyMem (&Header, Message, sizeof (Header));
  if (Header.Owner != PMIC_OWNER_USBC) {
    return;
  }

  // linux-mondrian ucsi_glink.c:295-345. Defer CCI reads until outside
  // qcom_glink_poll(), including notifications concurrent with a reply.
  if (Header.Opcode == PMIC_UCSI_NOTIFY) {
    mCheckConnector = TRUE;
    return;
  }

  if ((mPendingOpcode == 0) || (Bytes < sizeof (Header) + sizeof (ReturnCode)) ||
      (Header.Type != PMIC_TYPE_REQUEST) || (Header.Opcode != mPendingOpcode)) {
    return;
  }

  Payload = Bytes - sizeof (Header) - sizeof (ReturnCode);
  CopyMem (&ReturnCode, Message + sizeof (Header) + Payload, sizeof (ReturnCode));
  mReplyStatus = (ReturnCode == 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
  if (!EFI_ERROR (mReplyStatus) && (Header.Opcode == PMIC_UCSI_READ)) {
    if ((Payload < UCSI_DATA_OFFSET) || (Payload > sizeof (mUcsiBuffer))) {
      mReplyStatus = EFI_COMPROMISED_DATA;
    } else {
      ZeroMem (mUcsiBuffer, sizeof (mUcsiBuffer));
      CopyMem (mUcsiBuffer, Message + sizeof (Header), Payload);
      mUcsiBytes = Payload;
    }
  }

  mPendingOpcode = 0;
}

STATIC
EFI_STATUS
OpenPmicGlink (
  VOID
  )
{
  STATIC CONST QcomGlinkClient  Client = { PmicLinkState, ReceivePmicReply };
  ADSP_SMEM_PARTITION           Partition;
  ADSP_SMEM_ITEM                Items[AdspSmemItemCount];
  QcomGlinkFifo                 Tx;
  QcomGlinkFifo                 Rx;
  volatile UINT32               *Descriptor;
  EFI_STATUS                    Status;
  UINT64                        Start;

  Start = GetPerformanceCounter ();
  if (mPmicChannel == NULL) {
    Status = MondrianLocateAdspSmem (&Partition);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    do {
      Status = MondrianReadAdspSmem (&Partition, Items);
      if (EFI_ERROR (Status)) {
        return Status;
      }

      if (Items[AdspGlinkRx].Size != 0) {
        break;
      }

      MicroSecondDelay (1000);
    } while (!TimedOut (Start, GLINK_OPEN_TIMEOUT_US));

    if ((Items[AdspGlinkDescriptor].Size != 32) ||
        (Items[AdspGlinkTx].Size != GLINK_SMEM_FIFO_SIZE) ||
        (Items[AdspGlinkRx].Size != GLINK_SMEM_FIFO_SIZE)) {
      return EFI_NOT_READY;
    }

    Descriptor = (volatile UINT32 *)Items[AdspGlinkDescriptor].Address;
    Tx = (QcomGlinkFifo){ &Descriptor[1], &Descriptor[0],
                        (volatile UINT8 *)Items[AdspGlinkTx].Address, Items[AdspGlinkTx].Size };
    Rx = (QcomGlinkFifo){ &Descriptor[3], &Descriptor[2],
                        (volatile UINT8 *)Items[AdspGlinkRx].Address, Items[AdspGlinkRx].Size };

    // Adopt the same APSS FIFO indices as Linux qcom_glink_smem_register().
    qcom_glink_init (&mGlink, Tx, Rx, KickPmicGlink, NULL);
    mPmicChannel = qcom_glink_channel (&mGlink, "PMIC_RTR_ADSP_APPS", PMIC_INTENT_SIZE,
                                      PMIC_INTENT_COUNT, mReceiveIntents, &Client, NULL, 0);
    if (mPmicChannel == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
  }

  do {
    if (qcom_glink_poll (&mGlink) < 0) {
      return EFI_PROTOCOL_ERROR;
    }

    if (mPmicChannel->up) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (1000);
  } while (!TimedOut (Start, GLINK_OPEN_TIMEOUT_US));

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
WaitForPmicReply (
  IN UINT64  Start
  )
{
  while (mPendingOpcode != 0) {
    if (qcom_glink_poll (&mGlink) < 0) {
      return EFI_PROTOCOL_ERROR;
    }

    if (mPendingOpcode == 0) {
      break;
    }

    if (TimedOut (Start, PMIC_REPLY_TIMEOUT_US)) {
      return EFI_TIMEOUT;
    }

    MicroSecondDelay (1000);
  }

  return mReplyStatus;
}

STATIC
EFI_STATUS
ExchangePmicUcsi (
  IN CONST PMIC_MESSAGE  *Message,
  IN UINT32              Bytes
  )
{
  UINT64  Start;
  INT32   Result;

  // The PMIC message header has no transaction ID. Drain a late reply
  // before reusing its opcode for another request.
  Start = GetPerformanceCounter ();
  if (mPendingOpcode != 0) {
    WaitForPmicReply (Start);
    if (mPendingOpcode != 0) {
      return EFI_TIMEOUT;
    }
  }

  Start = GetPerformanceCounter ();
  do {
    if (qcom_glink_poll (&mGlink) < 0) {
      return EFI_PROTOCOL_ERROR;
    }

    Result = qcom_glink_send (&mGlink, mPmicChannel, Message, Bytes);
    if (Result == QcomGlinkOk) {
      mPendingOpcode = Message->Opcode;
      mReplyStatus   = EFI_NOT_READY;
      return WaitForPmicReply (Start);
    }

    if (Result != QcomGlinkAgain) {
      return EFI_NOT_READY;
    }

    MicroSecondDelay (1000);
  } while (!TimedOut (Start, PMIC_REPLY_TIMEOUT_US));

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
ReadUcsi (
  VOID
  )
{
  STATIC CONST PMIC_MESSAGE  Request = { PMIC_OWNER_USBC, PMIC_TYPE_REQUEST, PMIC_UCSI_READ };

  return ExchangePmicUcsi (&Request, sizeof (Request));
}

STATIC
EFI_STATUS
WriteUcsi (
  IN UINT64  Control
  )
{
  PMIC_UCSI_MESSAGE  Request;
  UINT32             BufferSize;

  ZeroMem (&Request, sizeof (Request));
  Request.Header.Owner  = PMIC_OWNER_USBC;
  Request.Header.Type   = PMIC_TYPE_REQUEST;
  Request.Header.Opcode = PMIC_UCSI_WRITE;
  WriteUnaligned64 ((UINT64 *)(Request.Data + UCSI_CONTROL_OFFSET), Control);
  BufferSize = (mUcsiVersion >= UCSI_V2) ? UCSI_V2_SIZE : UCSI_V1_SIZE;
  return ExchangePmicUcsi (&Request.Header, sizeof (Request.Header) + BufferSize + sizeof (UINT32));
}

STATIC
EFI_STATUS
SendUcsiControl (
  IN  UINT64  Control,
  IN  UINT32  CompletionBit,
  OUT UINT32  *Cci
  )
{
  UINT64      Start;
  EFI_STATUS  Status;

  Status = WriteUcsi (Control);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Start = GetPerformanceCounter ();
  do {
    MicroSecondDelay (20000);
    Status = ReadUcsi ();
    if (EFI_ERROR (Status)) {
      return Status;
    }

    *Cci = ReadUnaligned32 ((CONST UINT32 *)(mUcsiBuffer + UCSI_CCI_OFFSET));
    if (((*Cci & CompletionBit) != 0) && ((*Cci & UCSI_CCI_BUSY) == 0)) {
      return EFI_SUCCESS;
    }
  } while (!TimedOut (Start, UCSI_CMD_TIMEOUT_US));

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
RunUcsiCommand (
  IN  UINT64   Command,
  OUT VOID     *Data OPTIONAL,
  IN  UINTN    Bytes,
  IN  BOOLEAN  AckConnector
  )
{
  EFI_STATUS  Status;
  UINT32      Cci;
  UINT64      Ack;
  EFI_STATUS  Result;

  Status = SendUcsiControl (Command, UCSI_CCI_COMPLETE, &Cci);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Result = EFI_SUCCESS;
  if ((Cci & UCSI_CCI_UNSUPPORTED) != 0) {
    Result = EFI_UNSUPPORTED;
  } else if ((Cci & UCSI_CCI_ERROR) != 0) {
    Result = EFI_DEVICE_ERROR;
  } else if (Bytes != 0) {
    if ((Bytes > ((Cci >> 8) & MAX_UINT8)) || (Bytes > mUcsiBytes - UCSI_DATA_OFFSET)) {
      Result = EFI_COMPROMISED_DATA;
    } else {
      CopyMem (Data, mUcsiBuffer + UCSI_DATA_OFFSET, Bytes);
    }
  }

  Ack = UCSI_ACK_CC_CI | UCSI_ACK_COMMAND;
  if (AckConnector && !EFI_ERROR (Result) && ((Cci & UCSI_CCI_CONNECTOR) == (1U << 1))) {
    Ack |= UCSI_ACK_CONNECTOR;
  }

  Status = SendUcsiControl (Ack, UCSI_CCI_ACK, &Cci);
  return EFI_ERROR (Status) ? Status : Result;
}

STATIC
EFI_STATUS
InitializeUcsi (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      Cci;
  UINT8       Capabilities[5];

  mUcsiStage = L"read version";
  Status = ReadUcsi ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mUcsiVersion = ReadUnaligned16 ((CONST UINT16 *)mUcsiBuffer);
  if ((mUcsiVersion < 0x0100) || (mUcsiVersion >= 0x0400)) {
    return EFI_UNSUPPORTED;
  }

  // Clear a previous reset completion before issuing our own reset.
  mUcsiStage = L"PPM reset";
  Cci = ReadUnaligned32 ((CONST UINT32 *)(mUcsiBuffer + UCSI_CCI_OFFSET));
  if ((Cci & UCSI_CCI_RESET) != 0) {
    Status = RunUcsiCommand (UCSI_SET_NOTIFY, NULL, 0, FALSE);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = SendUcsiControl (UCSI_PPM_RESET, UCSI_CCI_RESET, &Cci);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mUcsiStage = L"notifications";
  Status = RunUcsiCommand (UCSI_SET_NOTIFY | UCSI_NOTIFY_BASIC, NULL, 0, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mUcsiStage = L"capabilities";
  Status = RunUcsiCommand (UCSI_GET_CAPABILITY, Capabilities, sizeof (Capabilities), FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Capabilities[4] & 0x7F) == 0) {
    return EFI_NOT_FOUND;
  }

  mUcsiStage = L"connector notifications";
  Status = RunUcsiCommand (UCSI_SET_NOTIFY | UCSI_NOTIFY, NULL, 0, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mPpmReady = TRUE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
ReadConnector (
  OUT UINT32  *Connector
  )
{
  EFI_STATUS  Status;
  UINT32      Partner;

  Status = RunUcsiCommand (UCSI_GET_STATUS | UCSI_CONNECTOR_1, Connector, sizeof (*Connector), TRUE);
  if (EFI_ERROR (Status)) {
    mPpmReady    = FALSE;
    mHostPartner = FALSE;
    return Status;
  }

  // linux-mondrian ucsi.c:1329-1348. Host data role follows the partner
  // type, including a powered hub, independently of VBUS direction.
  Partner            = *Connector >> UCSI_PARTNER_SHIFT;
  mHostPartner       = ((*Connector & UCSI_ATTACHED) != 0) &&
                       ((Partner == UCSI_PARTNER_UFP) || (Partner == UCSI_CABLE_AND_UFP));
  mLastConnectorRead = GetPerformanceCounter ();
  return EFI_SUCCESS;
}

EFI_STATUS
MondrianPrepareUsbTypeC (
  IN  BOOLEAN  WaitForAttach,
  OUT BOOLEAN  *HostPartner
  )
{
  EFI_STATUS    Status;
  UINT64        Start;
  UINT32        Connector;
  CONST CHAR16  *Role;

  *HostPartner = FALSE;
  Status = OpenPmicGlink ();
  if (EFI_ERROR (Status)) {
    USB_REPORT (L"PMIC GLINK: %r\r\n", Status);
    if (mPmicChannel != NULL) {
      USB_REPORT (L"GLINK RX/TX: %u/%u, version %u\r\n",
             mGlink.rx_messages, mGlink.tx_messages, mGlink.version_agreed);
    }

    return Status;
  }

  if (!mPpmReady) {
    Status = InitializeUcsi ();
    if (EFI_ERROR (Status)) {
      USB_REPORT (L"UCSI %s: %r\r\n", mUcsiStage, Status);
      return Status;
    }
  }

  Start = GetPerformanceCounter ();
  do {
    Status = ReadConnector (&Connector);
    if (EFI_ERROR (Status)) {
      USB_REPORT (L"UCSI connector: %r\r\n", Status);
      return Status;
    }

    if (!WaitForAttach || mHostPartner) {
      break;
    }

    MicroSecondDelay (100000);
  } while (!TimedOut (Start, UCSI_ATTACH_WAIT_US));

  Role = L"detached";
  if ((Connector & UCSI_ATTACHED) != 0) {
    Role = ((Connector & UCSI_SOURCE) != 0) ? L"source" : L"sink";
  }

  USB_REPORT (L"UCSI %04x VBUS role: %s, partner %u\r\n", mUcsiVersion, Role, Connector >> UCSI_PARTNER_SHIFT);
  *HostPartner = mHostPartner;
  return EFI_SUCCESS;
}

EFI_STATUS
MondrianSetTypeCNotifications (
  IN BOOLEAN  Enable
  )
{
  EFI_STATUS  Status;
  UINT32      Connector;

  // On return, ExchangePmicUcsi can drain a late reply before restoring
  // the menu mask. At boot, skip the experiment if a request is in flight.
  if (!mPpmReady || (mPmicChannel == NULL) || !mPmicChannel->up || (!Enable && (mPendingOpcode != 0))) {
    return EFI_NOT_READY;
  }

  // Only the firmware menu consumes PMIC GLINK connector indications.
  // Keep command completion and error notifications for our last query.
  // Never request a role swap, reset the PPM or force VBUS at handoff.
  Status = RunUcsiCommand (UCSI_SET_NOTIFY | (Enable ? UCSI_NOTIFY : UCSI_NOTIFY_BASIC), NULL, 0, FALSE);
  if (EFI_ERROR (Status)) {
    if (Enable) {
      mPpmReady = FALSE;
    }

    return Status;
  }

  if (Enable) {
    // A failed loader can return after the cable changed. Let the next
    // notification or idle poll detect the partner again.
    mHostPartner    = FALSE;
    mCheckConnector = TRUE;
    return EFI_SUCCESS;
  }

  // An indication may have raced SET_NOTIFICATION_ENABLE. Read its
  // status before acknowledging connector 1 and leaving the menu. Keep
  // the menu's partner cache intact if the loader returns after an error.
  return RunUcsiCommand (UCSI_GET_STATUS | UCSI_CONNECTOR_1, &Connector, sizeof (Connector), TRUE);
}

BOOLEAN
MondrianPollUsbTypeC (
  IN BOOLEAN  CheckIdle
  )
{
  UINT32   Cci;
  UINT32   Connector;
  BOOLEAN  WasPartner;
  BOOLEAN  Notified;

  if (!mPpmReady || (mPmicChannel == NULL)) {
    return FALSE;
  }

  if (qcom_glink_poll (&mGlink) < 0) {
    mPpmReady = FALSE;
    return FALSE;
  }

  if (!mPpmReady || (mPendingOpcode != 0)) {
    return FALSE;
  }

  Notified = FALSE;
  if (mCheckConnector) {
    mCheckConnector = FALSE;
    if (EFI_ERROR (ReadUcsi ())) {
      mPpmReady = FALSE;
      return FALSE;
    }

    Cci = ReadUnaligned32 ((CONST UINT32 *)(mUcsiBuffer + UCSI_CCI_OFFSET));
    if ((Cci & UCSI_CCI_BUSY) != 0) {
      mCheckConnector = TRUE;
      return FALSE;
    }

    Notified = (Cci & UCSI_CCI_CONNECTOR) == (1U << 1);
  }

  // Recover a missed indication only while waiting for an empty bus.
  if (!Notified && (!CheckIdle || !TimedOut (mLastConnectorRead, UCSI_IDLE_CHECK_US))) {
    return FALSE;
  }

  WasPartner = mHostPartner;
  if (EFI_ERROR (ReadConnector (&Connector))) {
    return FALSE;
  }

  // Unplug and replug may have coalesced between two menu timer ticks.
  return mHostPartner && (!WasPartner || (Notified && ((Connector & UCSI_CONNECT_CHANGE) != 0)));
}
