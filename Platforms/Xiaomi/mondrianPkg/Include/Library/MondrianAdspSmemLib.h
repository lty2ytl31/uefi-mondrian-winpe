/** @file
  K60 APSS/ADSP shared-memory transport.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef MONDRIAN_ADSP_SMEM_LIB_H_
#define MONDRIAN_ADSP_SMEM_LIB_H_

#include <Uefi.h>

#define ADSP_SMEM_REMOTE_PID  2
#define ADSP_IPCC_AOP         0
#define ADSP_IPCC_LPASS       3
#define ADSP_IPCC_GLINK_QMP   0
#define ADSP_IPCC_SMP2P       2
#define ADSP_STATE_FATAL      BIT0
#define ADSP_STATE_READY      BIT1

typedef struct {
  UINTN   Base;
  UINT32  Size;
} ADSP_SMEM_PARTITION;

typedef struct {
  UINTN   Address;
  UINT32  Size;
} ADSP_SMEM_ITEM;

enum {
  AdspSmp2pRx,
  AdspSmp2pTx,
  AdspGlinkDescriptor,
  AdspGlinkTx,
  AdspGlinkRx,
  AdspSmemItemCount
};

EFI_STATUS
EFIAPI
MondrianLocateAdspSmem (
  OUT ADSP_SMEM_PARTITION  *Partition
  );

EFI_STATUS
EFIAPI
MondrianReadAdspSmem (
  IN  CONST ADSP_SMEM_PARTITION  *Partition,
  OUT ADSP_SMEM_ITEM             Items[AdspSmemItemCount]
  );

EFI_STATUS
EFIAPI
MondrianReadAdspSmp2p (
  IN  CONST ADSP_SMEM_ITEM  *Item,
  OUT UINT32               *State
  );

EFI_STATUS
EFIAPI
MondrianPrepareAdspSmp2p (
  IN CONST ADSP_SMEM_PARTITION  *Partition
  );

VOID
EFIAPI
MondrianNegotiateAdspSmp2p (
  IN CONST ADSP_SMEM_ITEM  Items[AdspSmemItemCount]
  );

VOID
EFIAPI
MondrianRingAdspIpcc (
  IN UINT16  Client,
  IN UINT16  Signal
  );

#endif
