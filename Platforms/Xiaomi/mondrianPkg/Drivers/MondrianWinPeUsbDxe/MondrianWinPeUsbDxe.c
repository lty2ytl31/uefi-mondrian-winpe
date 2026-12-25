/** @file
  Prepare the K60 USB 2.0 port for UEFI boot and WinPE.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>

#include <Library/ArmSmmuDetachLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DxeServicesLib.h>
#include <Library/FileHandleLib.h>
#include <Library/IoLib.h>
#include <Library/K60SpmiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/BlockIo.h>
#include <Protocol/MondrianUsbHost.h>
#include <Protocol/PlatformBootManager.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/Usb2HostController.h>

#include "AdspBoot.h"

// linux-mondrian: sm8450.dtsi (usb_1), gcc-sm8450.c (usb30_prim).
#define GCC_QUSB2PHY_PRIM_BCR        0x00122000
#define GCC_USB30_PRIM_BCR           0x00149000
#define GCC_USB30_PRIM_GDSCR         0x00149004
#define GCC_USB30_PRIM_MASTER_CBCR   0x00149018
#define GCC_USB30_PRIM_SLEEP_CBCR    0x00149020
#define GCC_USB30_PRIM_MOCK_UTMI_CBCR  0x00149024
#define GCC_CFG_NOC_USB3_PRIM_CBCR   0x00149084
#define GCC_AGGRE_USB3_PRIM_CBCR     0x00149088
#define GCC_USB_PHY_CFG_AHB2PHY_BCR  0x0017A000
// Stock mondrian: GCC clock 31 feeds the eUSB2 PHY, 175 feeds DWC3.
#define GCC_EUSB3_0_CLKREF_CBCR      0x0019C00C
#define GCC_USB3_0_CLKREF_CBCR       0x0019C010
#define GCC_GDSC_POWER_ON            BIT31
#define GCC_BLOCK_RESET             BIT0
#define GCC_BRANCH_OFF              BIT31
#define GCC_BRANCH_ENABLE           BIT0

// linux-mondrian: dwc3/core.h and dwc3/dwc3-qcom.c.
#define DWC3_BASE                   0x0A600000
#define DWC3_GCTL                   (DWC3_BASE + 0xC110)
#define DWC3_GSTS                   (DWC3_BASE + 0xC118)
#define DWC3_GSNPSID                (DWC3_BASE + 0xC120)
#define DWC3_GHWPARAMS1             (DWC3_BASE + 0xC144)
#define DWC3_GUSB2PHYCFG            (DWC3_BASE + 0xC200)
#define DWC3_GUSB3PIPECTL           (DWC3_BASE + 0xC2C0)
#define DWC3_DEVICE_EVENTS          (DWC3_BASE + 0xC400)
#define DWC3_DEVICE_EVENTS_END      (DWC3_BASE + 0xC600)
#define DWC3_EVENT_BUFFER_STRIDE    0x10
#define DWC3_EVENT_ADDRESS_LOW      0x00
#define DWC3_EVENT_ADDRESS_HIGH     0x04
#define DWC3_EVENT_SIZE             0x08
#define DWC3_EVENT_COUNT            0x0C
#define DWC3_EVENT_INTMASK          BIT31
#define DWC3_DCTL                   (DWC3_BASE + 0xC704)
#define DWC3_DEVTEN                 (DWC3_BASE + 0xC708)
#define DWC3_DSTS                   (DWC3_BASE + 0xC70C)

#define DWC3_ID_USB3                0x5533
#define DWC3_ID_USB31               0x3331
#define DWC3_ID_USB32               0x3332
#define DWC3_NUM_INTERRUPTS(Value)  (((Value) >> 15) & 0x3F)
#define DWC3_CORESOFTRESET          BIT11
#define DWC3_PORT_CAP_MASK          (BIT12 | BIT13)
#define DWC3_PORT_CAP_HOST          BIT12
#define DWC3_CURRENT_MODE_MASK      (BIT0 | BIT1)
#define DWC3_CURRENT_MODE_DEVICE    0
#define DWC3_CURRENT_MODE_HOST      1
#define DWC3_USB2_SUSPHY            BIT6
#define DWC3_USB2_ENBLSLPM          BIT8
#define DWC3_USB3_SUSPHY            BIT17
#define DWC3_DEVICE_RUN_STOP        BIT31
#define DWC3_DEVICE_HALTED          BIT22

#define QSCRATCH_BASE               (DWC3_BASE + 0xF8800)
#define QSCRATCH_GENERAL_CFG        (QSCRATCH_BASE + 0x08)
#define QSCRATCH_HS_PHY_CTRL        (QSCRATCH_BASE + 0x10)
#define QSCRATCH_SS_PHY_CTRL        (QSCRATCH_BASE + 0x30)
#define QSCRATCH_PIPE_UTMI_SEL      BIT0
#define QSCRATCH_PIPE_STATUS_SW     BIT3
#define QSCRATCH_PIPE_DISABLE       BIT8
#define QSCRATCH_VBUS_VALID         BIT20
#define QSCRATCH_SW_SESSVLD_SEL     BIT28
#define QSCRATCH_SS_PWR_PRESENT     BIT24

// linux-mondrian: PM8350C SID 2, GPIO7 at 0x8800 + 6 * 0x100.
#define PTN3222_RESET_PPID          0x28E
#define PMIC_GPIO_IDENT             0x04
#define PMIC_GPIO_SUBTYPE           0x05
#define PMIC_GPIO_TYPE              0x10
#define PMIC_GPIO_LV_MV_FIRST       0x10
#define PMIC_GPIO_LV_MV_LAST        0x15
#define PMIC_GPIO_MODE              0x40
#define PMIC_GPIO_OUTPUT_SOURCE     0x44
#define PMIC_GPIO_ENABLE            0x46
#define PMIC_GPIO_DIRECTION_MASK    (BIT0 | BIT1)
#define PMIC_GPIO_OUTPUT_MODE       1
#define PMIC_GPIO_SOURCE_MASK       (BIT0 | BIT1 | BIT2 | BIT3)
#define PMIC_GPIO_LEVEL_HIGH        BIT7
#define PMIC_GPIO_MASTER_ENABLE     BIT7

// linux-mondrian: phy-snps-eusb2.c and the K60 usb_1_hsphy node.
#define EUSB2_PHY_BASE              0x088E3000
#define EUSB2_UTMI_CTRL0            0x3C
#define EUSB2_UTMI_CTRL5            0x50
#define EUSB2_COMMON_CTRL0          0x54
#define EUSB2_PLL_CPBIAS            0x58
#define EUSB2_PLL_FB_DIV_LOW        0x5C
#define EUSB2_PLL_FB_DIV_HIGH       0x60
#define EUSB2_HS_PHY_CTRL2          0x64
#define EUSB2_PLL_INT_GMP           0x68
#define EUSB2_PLL_PROP_VREF         0x6C
#define EUSB2_PLL_VCO               0x70
#define EUSB2_HS_TX_TUNE            0x78
#define EUSB2_TX_TUNE               0x7C
#define EUSB2_CFG0                  0x94
#define EUSB2_UTMI_COMMON_CTRL0     0x98
#define EUSB2_FSEL_SEL              0xB8
#define EUSB2_APB_ACCESS_CMD        0x130
#define EUSB2_OVERRIDE              BIT1
#define EUSB2_POR                   BIT1
#define EUSB2_PHY_ENABLE            BIT0
#define EUSB2_SIDDQ_SEL             BIT1
#define EUSB2_SIDDQ                 BIT2
#define EUSB2_RETENABLEN            BIT3
#define EUSB2_SUSPEND_N             BIT2
#define EUSB2_SUSPEND_N_SEL         BIT3
#define EUSB2_VBUS_DET_EXT_SEL      BIT4

// Keep the xHCI register window in sync with WinPeUsb.asl.
#define XHCI_REG_SIZE               0x8000
#define XHCI_HCSPARAMS1             0x04
#define XHCI_HCCPARAMS1             0x10
#define XHCI_HCCPARAMS1_PPC         BIT3
#define XHCI_DBOFF                  0x14
#define XHCI_RTSOFF                 0x18
#define XHCI_USBCMD                 0x00
#define XHCI_USBSTS                 0x04
#define XHCI_RUN                    BIT0
#define XHCI_INTERRUPTS_ENABLE      BIT2
#define XHCI_HALTED                 BIT0
#define XHCI_CONTROLLER_NOT_READY   BIT11
#define XHCI_PORTSC_BASE            0x400
#define XHCI_PORTSC_STRIDE          0x10
#define XHCI_PORTSC_CONNECTED       BIT0
#define XHCI_PORTSC_ENABLED         BIT1
#define XHCI_PORTSC_OVERCURRENT     BIT3
#define XHCI_PORTSC_RESET           BIT4
#define XHCI_PORTSC_LINK_STATE      (BIT5 | BIT6 | BIT7 | BIT8)
#define XHCI_PORTSC_RX_DETECT       (5U << 5)
#define XHCI_PORTSC_POWER           BIT9
#define XHCI_PORTSC_CHANGES         (BIT17 | BIT18 | BIT19 | BIT20 | BIT21 | BIT22 | BIT23)
#define XHCI_PORTSC_RW_STICKY       (BIT5 | BIT6 | BIT7 | BIT8 | BIT9 | BIT14 | BIT15 | BIT25 | BIT26 | BIT27)
#define USB_DMA_STREAM_ID           0

#define USB_POLL_STEP_US            10
#define USB_POLL_TIMEOUT_US         100000

STATIC BOOLEAN     mHostReady;
STATIC BOOLEAN     mResetPending;
STATIC BOOLEAN     mReadyForSsdt;
STATIC BOOLEAN     mUsbPublished;
STATIC BOOLEAN     mDmaReady;
STATIC BOOLEAN     mAttachPending;
STATIC UINTN       mHostRestarts;
STATIC EFI_HANDLE  mController;
STATIC EFI_STATUS  mRepeaterStatus;
STATIC UINT16 mResetApid;
STATIC UINT8 mResetEe, mResetMode, mResetConfig, mResetEnable, mResetType, mResetSubtype;
STATIC EFI_STATUS  mPhyStatus;
STATIC BOOLEAN     mEusbRefSampled;
STATIC UINT32      mEusbRefAtEntry;
BOOLEAN            gMondrianUsbDiagnostics;

STATIC
EFI_STATUS
WaitForRegister (
  IN UINTN   Address,
  IN UINT32  Mask,
  IN UINT32  Expected
  )
{
  for (UINTN Elapsed = 0; Elapsed < USB_POLL_TIMEOUT_US; Elapsed += USB_POLL_STEP_US) {
    if ((MmioRead32 (Address) & Mask) == Expected) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (USB_POLL_STEP_US);
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
PrepareUsbClocks (
  VOID
  )
{
  STATIC CONST UINTN  Branches[] = {
    GCC_CFG_NOC_USB3_PRIM_CBCR,
    GCC_AGGRE_USB3_PRIM_CBCR,
    GCC_USB30_PRIM_MASTER_CBCR,
    GCC_USB30_PRIM_SLEEP_CBCR,
    GCC_USB30_PRIM_MOCK_UTMI_CBCR,
    GCC_USB3_0_CLKREF_CBCR,
    GCC_EUSB3_0_CLKREF_CBCR,
  };
  UINT32  Power;
  UINT32  Reset;

  // Keep ABL's clock rates and the power domain already used by the USB core.
  Power = MmioRead32 (GCC_USB30_PRIM_GDSCR);
  Reset = MmioRead32 (GCC_USB30_PRIM_BCR);
  if (((Power & GCC_GDSC_POWER_ON) == 0) || ((Reset & GCC_BLOCK_RESET) != 0)) {
    USB_REPORT (L"K60 USB power: GDSCR %08x, BCR %08x\r\n", Power, Reset);
    return EFI_NOT_READY;
  }

  // Compare normal boot with a USB download. Preserve the initial sample
  // across menu scans and host restarts in this firmware session.
  if (!mEusbRefSampled) {
    mEusbRefAtEntry = MmioRead32 (GCC_EUSB3_0_CLKREF_CBCR);
    mEusbRefSampled = TRUE;
  }

  for (UINTN Index = 0; Index < ARRAY_SIZE (Branches); Index++) {
    if ((MmioRead32 (Branches[Index]) & GCC_BRANCH_ENABLE) == 0) {
      MmioOr32 (Branches[Index], GCC_BRANCH_ENABLE);
    }

    if (EFI_ERROR (WaitForRegister (Branches[Index], GCC_BRANCH_OFF, 0))) {
      USB_REPORT (L"K60 USB clock %08x did not start.\r\n", (UINT32)Branches[Index]);
      return EFI_TIMEOUT;
    }
  }

  return EFI_SUCCESS;
}

STATIC
VOID
ReportEusbRefClock (
  VOID
  )
{
  if (mEusbRefSampled) {
    Print (L"eUSB2 ref: %08x -> %08x\r\n", mEusbRefAtEntry, MmioRead32 (GCC_EUSB3_0_CLKREF_CBCR));
  }
}

STATIC
EFI_STATUS
HaltDwc3Device (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      Count;
  UINTN       EventRegisters;

  Count = DWC3_NUM_INTERRUPTS (MmioRead32 (DWC3_GHWPARAMS1));
  if (Count > (DWC3_DEVICE_EVENTS_END - DWC3_DEVICE_EVENTS) / DWC3_EVENT_BUFFER_STRIDE) {
    return EFI_UNSUPPORTED;
  }

  MmioAnd32 (DWC3_DCTL, ~(UINT32)DWC3_DEVICE_RUN_STOP);
  Status = WaitForRegister (DWC3_DSTS, DWC3_DEVICE_HALTED, DWC3_DEVICE_HALTED);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Drop the bootloader's gadget event buffers and pending interrupts while
  // the device controller is halted (linux-mondrian dwc3_event_buffers_cleanup).
  MmioWrite32 (DWC3_DEVTEN, 0);
  for (UINT32 Index = 0; Index < Count; Index++) {
    EventRegisters = DWC3_DEVICE_EVENTS + Index * DWC3_EVENT_BUFFER_STRIDE;
    MmioWrite32 (EventRegisters + DWC3_EVENT_SIZE, DWC3_EVENT_INTMASK);
    MmioWrite32 (EventRegisters + DWC3_EVENT_ADDRESS_LOW, 0);
    MmioWrite32 (EventRegisters + DWC3_EVENT_ADDRESS_HIGH, 0);
    MmioWrite32 (EventRegisters + DWC3_EVENT_COUNT, MmioRead32 (EventRegisters + DWC3_EVENT_COUNT));
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
HaltXhci (
  OUT UINT32  *Capability
  )
{
  EFI_STATUS  Status;
  UINTN       Operational;
  UINT32      CapLength;
  UINT32      Doorbells;
  UINT32      Runtime;
  UINT32      Extended;

  *Capability = MmioRead32 (DWC3_BASE);
  CapLength   = *Capability & 0xFF;
  if ((CapLength < 0x20) || ((CapLength & 3) != 0) ||
      ((*Capability >> 16) < 0x0100) || ((*Capability >> 16) > 0x0120))
  {
    return EFI_UNSUPPORTED;
  }

  Doorbells = MmioRead32 (DWC3_BASE + XHCI_DBOFF) & ~(UINT32)3;
  Runtime   = MmioRead32 (DWC3_BASE + XHCI_RTSOFF) & ~(UINT32)31;
  Extended  = (MmioRead32 (DWC3_BASE + XHCI_HCCPARAMS1) >> 16) * sizeof (UINT32);
  if ((Doorbells <= CapLength) || (Doorbells > XHCI_REG_SIZE - sizeof (UINT32)) ||
      (Runtime <= CapLength) || (Runtime > XHCI_REG_SIZE - 0x40) ||
      (Extended >= XHCI_REG_SIZE))
  {
    return EFI_DEVICE_ERROR;
  }

  Operational = DWC3_BASE + CapLength;
  Status      = WaitForRegister (Operational + XHCI_USBSTS, XHCI_CONTROLLER_NOT_READY, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Clear any previous ownership before UEFI or Windows programs the rings.
  MmioAnd32 (Operational + XHCI_USBCMD, ~(UINT32)(XHCI_RUN | XHCI_INTERRUPTS_ENABLE));
  return WaitForRegister (Operational + XHCI_USBSTS, XHCI_HALTED, XHCI_HALTED);
}

STATIC
EFI_STATUS
__attribute__((noinline))
ResetUsb2Repeater (
  VOID
  )
{
  EFI_STATUS  Status;
  EFI_STATUS  Release;
  UINT16      Apid;
  UINT8       Type;
  UINT8       Subtype;
  UINT8       Mode;
  UINT8       Config;
  UINT8       Enable;

  mResetApid = 0xffff;
  mResetEe = 0xff;
  mResetMode = mResetConfig = mResetEnable = mResetType = mResetSubtype = 0;
  Status = K60SpmiFindChannel (PTN3222_RESET_PPID, TRUE, &Apid, &mResetEe);
  if (EFI_ERROR (Status)) {
    // Report other owners, never take ownership or write their channels.
    K60SpmiFindChannel (PTN3222_RESET_PPID, FALSE, &mResetApid, &mResetEe);
    return Status;
  }
  mResetApid = Apid;

  if (EFI_ERROR (K60SpmiReadByte (Apid, PMIC_GPIO_IDENT, &Type)) ||
      EFI_ERROR (K60SpmiReadByte (Apid, PMIC_GPIO_SUBTYPE, &Subtype)) ||
      EFI_ERROR (K60SpmiReadByte (Apid, PMIC_GPIO_MODE, &Mode)) ||
      EFI_ERROR (K60SpmiReadByte (Apid, PMIC_GPIO_OUTPUT_SOURCE, &Config)) ||
      EFI_ERROR (K60SpmiReadByte (Apid, PMIC_GPIO_ENABLE, &Enable))) {
    return EFI_DEVICE_ERROR;
  }

  mResetMode = Mode;
  mResetConfig = Config;
  mResetEnable = Enable;
  mResetType = Type;
  mResetSubtype = Subtype;
  // Stock DT enables BOTH input and output on PM8350C GPIO7.
  // LV/MV mode 2 is digital input/output. Leave analog/input-only alone.
  // Use the pin only when ABL left it configured as an enabled GPIO output.
  if ((Type != PMIC_GPIO_TYPE) || (Subtype < PMIC_GPIO_LV_MV_FIRST) || (Subtype > PMIC_GPIO_LV_MV_LAST) ||
      (((Mode & PMIC_GPIO_DIRECTION_MASK) != PMIC_GPIO_OUTPUT_MODE) &&
       ((Mode & PMIC_GPIO_DIRECTION_MASK) != 2)) ||
      ((Config & PMIC_GPIO_SOURCE_MASK) != 0) || ((Enable & PMIC_GPIO_MASTER_ENABLE) == 0)) {
    return EFI_NOT_READY;
  }

  mResetPending = TRUE;
  Status = K60SpmiWriteByte (Apid, PMIC_GPIO_OUTPUT_SOURCE, Config & ~PMIC_GPIO_LEVEL_HIGH);
  MicroSecondDelay (1000);
  Release = K60SpmiWriteByte (Apid, PMIC_GPIO_OUTPUT_SOURCE, Config | PMIC_GPIO_LEVEL_HIGH);
  if (EFI_ERROR (Release)) {
    Release = K60SpmiWriteByte (Apid, PMIC_GPIO_OUTPUT_SOURCE, Config | PMIC_GPIO_LEVEL_HIGH);
  }

  MicroSecondDelay (1000);
  if (EFI_ERROR (Release)) return Release;
  Release = K60SpmiReadByte (Apid, PMIC_GPIO_OUTPUT_SOURCE, &mResetConfig);
  if (EFI_ERROR (Release) || !(mResetConfig & PMIC_GPIO_LEVEL_HIGH)) return EFI_DEVICE_ERROR;
  mResetPending = FALSE;
  return Status;
}

STATIC
EFI_STATUS
InitializeUsb2Phy (
  VOID
  )
{
  STATIC CONST struct {
    UINT16  Offset;
    UINT8   Mask;
    UINT8   Value;
  } PhySettings[] = {
    { EUSB2_CFG0,              EUSB2_OVERRIDE, EUSB2_OVERRIDE },
    { EUSB2_UTMI_CTRL5,        EUSB2_POR, EUSB2_POR },
    { EUSB2_COMMON_CTRL0,      EUSB2_PHY_ENABLE | EUSB2_RETENABLEN, EUSB2_PHY_ENABLE | EUSB2_RETENABLEN },
    { EUSB2_APB_ACCESS_CMD,    BIT2, BIT2 },
    { EUSB2_UTMI_COMMON_CTRL0, BIT6, 0 },
    // SM8450 RPMH CXO is the 76.8 MHz board oscillator divided by four.
    { EUSB2_FSEL_SEL,          BIT0, BIT0 },
    { EUSB2_COMMON_CTRL0,      0x70, 0x00 },
    { EUSB2_PLL_FB_DIV_LOW,    0xFF, 0x90 },
    { EUSB2_PLL_FB_DIV_HIGH,   0xFF, 0x01 },
    { EUSB2_PLL_CPBIAS,        0xFE, 0x00 },
    { EUSB2_PLL_INT_GMP,       0xFF, 0x21 },
    { EUSB2_PLL_PROP_VREF,     0xDF, 0x50 },
    { EUSB2_PLL_VCO,           0x07, 0x00 },
    { EUSB2_HS_PHY_CTRL2,      EUSB2_VBUS_DET_EXT_SEL, EUSB2_VBUS_DET_EXT_SEL },
    { EUSB2_TX_TUNE,           0x7F, 0x48 },
    { EUSB2_HS_TX_TUNE,        0xF8, 0x18 },
    { EUSB2_HS_PHY_CTRL2,      EUSB2_SUSPEND_N | EUSB2_SUSPEND_N_SEL, EUSB2_SUSPEND_N | EUSB2_SUSPEND_N_SEL },
    { EUSB2_UTMI_CTRL0,        BIT0, BIT0 },
    { EUSB2_COMMON_CTRL0,      EUSB2_SIDDQ_SEL | EUSB2_SIDDQ, EUSB2_SIDDQ_SEL },
    { EUSB2_UTMI_CTRL5,        EUSB2_POR, 0 },
    { EUSB2_HS_PHY_CTRL2,      EUSB2_SUSPEND_N_SEL, 0 },
    { EUSB2_CFG0,              EUSB2_OVERRIDE, 0 },
  };
  EFI_STATUS  Status;
  UINTN       Register;
  UINT32      State;

  if ((MmioRead32 (GCC_USB_PHY_CFG_AHB2PHY_BCR) & GCC_BLOCK_RESET) != 0) {
    return EFI_NOT_READY;
  }

  MmioOr32 (GCC_QUSB2PHY_PRIM_BCR, GCC_BLOCK_RESET);
  MicroSecondDelay (100);
  MmioAnd32 (GCC_QUSB2PHY_PRIM_BCR, ~(UINT32)GCC_BLOCK_RESET);
  Status = WaitForRegister (GCC_QUSB2PHY_PRIM_BCR, GCC_BLOCK_RESET, 0);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (UINTN Index = 0; Index < ARRAY_SIZE (PhySettings); Index++) {
    Register = EUSB2_PHY_BASE + PhySettings[Index].Offset;
    MmioAndThenOr32 (Register, ~(UINT32)PhySettings[Index].Mask, PhySettings[Index].Value);
    // A readback drains posted writes through the PHY APB bridge.
    MmioRead32 (Register);
  }

  MicroSecondDelay (2000);
  State = MmioRead32 (EUSB2_PHY_BASE + EUSB2_COMMON_CTRL0);
  return ((State & (EUSB2_PHY_ENABLE | EUSB2_SIDDQ)) == EUSB2_PHY_ENABLE) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC
EFI_STATUS
StartUsbHost (
  OUT UINT32  *Capability
  )
{
  EFI_STATUS  Status;
  UINT32      Id;
  UINT32      Mode;

  Status = PrepareUsbClocks ();
  USB_REPORT (L"K60 USB clocks: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Id   = MmioRead32 (DWC3_GSNPSID) >> 16;
  Mode = MmioRead32 (DWC3_GSTS) & DWC3_CURRENT_MODE_MASK;
  USB_REPORT (L"K60 DWC3: ID %04x, mode %u\r\n", Id, Mode);
  if ((Id != DWC3_ID_USB3) && (Id != DWC3_ID_USB31) && (Id != DWC3_ID_USB32)) {
    return EFI_UNSUPPORTED;
  }

  if (Mode == DWC3_CURRENT_MODE_DEVICE) {
    Status = HaltDwc3Device ();
    if (EFI_ERROR (Status)) {
      USB_REPORT (L"K60 USB device stop: %r\r\n", Status);
      return Status;
    }
  } else if (Mode == DWC3_CURRENT_MODE_HOST) {
    Status = HaltXhci (Capability);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } else {
    return EFI_UNSUPPORTED;
  }

  // K60 selects UTMI as PIPE because its board exposes USB 2.0.
  MmioOr32 (QSCRATCH_GENERAL_CFG, QSCRATCH_PIPE_DISABLE);
  MicroSecondDelay (500);
  MmioOr32 (QSCRATCH_GENERAL_CFG, QSCRATCH_PIPE_UTMI_SEL | QSCRATCH_PIPE_STATUS_SW);
  MicroSecondDelay (500);
  MmioAnd32 (QSCRATCH_GENERAL_CFG, ~(UINT32)QSCRATCH_PIPE_DISABLE);

  // Drop ABL's peripheral session overrides. The PMIC owns physical VBUS.
  MmioAnd32 (QSCRATCH_HS_PHY_CTRL, ~(UINT32)(QSCRATCH_VBUS_VALID | QSCRATCH_SW_SESSVLD_SEL));
  MmioAnd32 (QSCRATCH_SS_PHY_CTRL, ~(UINT32)QSCRATCH_SS_PWR_PRESENT);

  // Reset the old gadget state before switching roles, as QcomDwc3 does
  // for the same SM8475 controller. ABL owns the preceding initialization.
  if (Mode == DWC3_CURRENT_MODE_DEVICE) {
    MmioOr32 (DWC3_GCTL, DWC3_CORESOFTRESET);
    MicroSecondDelay (100000);
    MmioAnd32 (DWC3_GCTL, ~(UINT32)DWC3_CORESOFTRESET);
  }

  MmioAnd32 (DWC3_GUSB2PHYCFG, ~(UINT32)(DWC3_USB2_SUSPHY | DWC3_USB2_ENBLSLPM));
  MmioAnd32 (DWC3_GUSB3PIPECTL, ~(UINT32)DWC3_USB3_SUSPHY);

  // Bring up the repeater and its local PHY before selecting host mode.
  mRepeaterStatus = ResetUsb2Repeater ();
  if (mResetPending) return EFI_DEVICE_ERROR;
  mPhyStatus      = InitializeUsb2Phy ();
  if (EFI_ERROR (mPhyStatus)) {
    USB_REPORT (L"eUSB2 PHY: %r, PTN3222 reset: %r\r\n", mPhyStatus, mRepeaterStatus);
    return mPhyStatus;
  }

  MmioAndThenOr32 (DWC3_GCTL, ~(UINT32)DWC3_PORT_CAP_MASK, DWC3_PORT_CAP_HOST);

  Status = WaitForRegister (DWC3_GSTS, DWC3_CURRENT_MODE_MASK, DWC3_CURRENT_MODE_HOST);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return HaltXhci (Capability);
}

STATIC
EFI_STATUS
PublishUsbSsdt (
  VOID
  )
{
  EFI_ACPI_TABLE_PROTOCOL  *Acpi;
  VOID                     *Table;
  UINTN                    Size;
  UINTN                    Key;
  EFI_STATUS               Status;

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (mUsbPublished) return EFI_SUCCESS;
  Status = GetSectionFromAnyFv (&gMondrianWinPeUsbAcpiFileGuid, EFI_SECTION_RAW, 0, &Table, &Size);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Acpi->InstallAcpiTable (Acpi, Table, Size, &Key);
  FreePool (Table);
  if (!EFI_ERROR (Status)) mUsbPublished=TRUE;
  return Status;
}

STATIC
EFI_STATUS
PrepareUsbHost (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      Capability;

  if (mHostReady) {
    return EFI_SUCCESS;
  }

  Capability = 0;
  Status = StartUsbHost (&Capability);
  USB_REPORT (L"K60 xHCI handoff: %r (cap %08x)\r\n", Status, Capability);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Reinitializing the PHY does not invalidate the existing SMMU mapping.
  if (!mDmaReady) {
    Status = ArmSmmuSetIdentityStream (USB_DMA_STREAM_ID);
    USB_REPORT (L"K60 USB DMA: %r\r\n", Status);
    mDmaReady = !EFI_ERROR (Status);
  }

  mHostReady = mDmaReady;
  return Status;
}

STATIC
VOID
ConnectXhciRootPorts (
  IN EFI_USB2_HC_PROTOCOL  *Usb2Host
  )
{
  UINT32   Ports;
  UINT32   FirstPort;
  UINTN    Operational;
  BOOLEAN  Switchable;

  Ports       = MmioRead32 (DWC3_BASE + XHCI_HCSPARAMS1) >> 24;
  Operational = DWC3_BASE + (MmioRead32 (DWC3_BASE) & 0xFF);
  FirstPort   = (UINT32)(Operational - DWC3_BASE) + XHCI_PORTSC_BASE;
  Switchable  = (MmioRead32 (DWC3_BASE + XHCI_HCCPARAMS1) & XHCI_HCCPARAMS1_PPC) != 0;
  if (Ports > (XHCI_REG_SIZE - FirstPort) / XHCI_PORTSC_STRIDE) {
    return;
  }

  for (UINT8 Index = 0; Index < Ports; Index++) {
    UINTN       Register = DWC3_BASE + FirstPort + Index * XHCI_PORTSC_STRIDE;
    UINT32      State;
    UINT32      Before;
    EFI_TPL     OldTpl;
    EFI_STATUS  Status;
    BOOLEAN     Reset;

    // Keep the port stable against UsbBusDxe's TPL_CALLBACK poll while
    // checking whether a reset is needed.
    OldTpl = gBS->RaiseTPL (TPL_CALLBACK);
    State  = MmioRead32 (Register);

    if (Switchable && ((State & (XHCI_PORTSC_POWER | XHCI_PORTSC_OVERCURRENT)) == 0)) {
      // Preserve sticky fields and leave write-one-to-clear status bits alone.
      MmioWrite32 (Register, (State & XHCI_PORTSC_RW_STICKY) | XHCI_PORTSC_POWER);
      State = MmioRead32 (Register);
    }

    Before = State;
    Status = EFI_SUCCESS;
    Reset  = (State & (XHCI_PORTSC_CONNECTED | XHCI_PORTSC_ENABLED |
                       XHCI_PORTSC_OVERCURRENT | XHCI_PORTSC_RESET)) == XHCI_PORTSC_CONNECTED;
    if (Reset) {
      // An attached device may still be waiting for its first reset.
      Status = Usb2Host->SetRootHubPortFeature (Usb2Host, Index, EfiUsbPortReset);
      State  = MmioRead32 (Register);
    }

    gBS->RestoreTPL (OldTpl);
    if (Reset) {
      USB_REPORT (L"USB %u reset: %08x -> %08x (%r)\r\n", Index + 1, Before, State, Status);
    }
  }

  // UsbBusDxe continues enumerating on its own 100 ms timer. Only
  // the manual results page needs to wait for a settled snapshot.
  if (!gMondrianUsbDiagnostics) {
    return;
  }

  gBS->Stall (1500000);
  USB_REPORT (L"xHCI USBSTS: %08x\r\n", MmioRead32 (Operational + XHCI_USBSTS));
  for (UINT32 Index = 0; Index < Ports; Index++) {
    USB_REPORT (L"xHCI port %u PORTSC: %08x\r\n", Index + 1,
           MmioRead32 (DWC3_BASE + FirstPort + Index * XHCI_PORTSC_STRIDE));
  }
}

STATIC
BOOLEAN
UsbRootPortsIdle (
  VOID
  )
{
  UINT32  Ports;
  UINT32  FirstPort;
  UINT32  State;

  if (!mHostReady || (mController == NULL)) {
    return FALSE;
  }

  Ports     = MmioRead32 (DWC3_BASE + XHCI_HCSPARAMS1) >> 24;
  FirstPort = (MmioRead32 (DWC3_BASE) & 0xFF) + XHCI_PORTSC_BASE;
  if ((Ports == 0) || (Ports > (XHCI_REG_SIZE - FirstPort) / XHCI_PORTSC_STRIDE)) {
    return FALSE;
  }

  // Only recover the observed powered RxDetect state (0x2a0). Never
  // consume a change bit or interrupt a connect, reset or active link.
  for (UINT32 Index = 0; Index < Ports; Index++) {
    State = MmioRead32 (DWC3_BASE + FirstPort + Index * XHCI_PORTSC_STRIDE);
    if ((State & (XHCI_PORTSC_CONNECTED | XHCI_PORTSC_ENABLED | XHCI_PORTSC_OVERCURRENT |
                  XHCI_PORTSC_RESET | XHCI_PORTSC_LINK_STATE | XHCI_PORTSC_POWER |
                  XHCI_PORTSC_CHANGES)) != (XHCI_PORTSC_POWER | XHCI_PORTSC_RX_DETECT)) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
EFI_STATUS
ReleaseIdleUsbHost (
  VOID
  )
{
  EFI_STATUS            Status;
  EFI_USB2_HC_PROTOCOL  *Usb2Host;

  // XhciDxe must stop DMA and release its rings before a new PHY reset.
  // Reuse the non-discoverable handle so paths stay stable across replug.
  Status = gBS->DisconnectController (mController, NULL, NULL);
  if (!EFI_ERROR (Status)) {
    Status = gBS->HandleProtocol (mController, &gEfiUsb2HcProtocolGuid, (VOID **)&Usb2Host);
    if (Status == EFI_UNSUPPORTED) {
      mHostReady = FALSE;
      mHostRestarts++;
      return EFI_SUCCESS;
    }
  }

  // A driver may have refused to disconnect. Restore any stopped children.
  gBS->ConnectController (mController, NULL, NULL, TRUE);
  return EFI_ERROR (Status) ? Status : EFI_ACCESS_DENIED;
}

STATIC
EFI_STATUS
ConnectUsbController (
  VOID
  )
{
  EFI_USB2_HC_PROTOCOL  *Usb2Host;
  EFI_STATUS            Status;
  BOOLEAN               HostPartner;

  mAttachPending = FALSE;
  HostPartner    = FALSE;
  Status         = MondrianStartAdsp ();
  if (!EFI_ERROR (Status)) {
    Status = MondrianPrepareUsbTypeC (gMondrianUsbDiagnostics, &HostPartner);
  }

  // Wait for a real downstream partner before the first automatic bind.
  // A manual scan or unavailable UCSI still permits powered peripherals.
  if (!EFI_ERROR (Status) && !HostPartner && !gMondrianUsbDiagnostics) {
    return EFI_NOT_READY;
  }

  if (HostPartner && UsbRootPortsIdle ()) {
    Status = ReleaseIdleUsbHost ();
    USB_REPORT (L"OTG host release: %r\r\n", Status);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  USB_REPORT (L"OTG host restarts: %u\r\n", mHostRestarts);
  Status = PrepareUsbHost ();
  if (!EFI_ERROR (Status) && mReadyForSsdt && !mUsbPublished) {
    EFI_STATUS Pub=PublishUsbSsdt ();
    if (EFI_ERROR (Pub)) USB_REPORT (L"USB SSDT: %r\r\n", Pub);
  }
  if (gMondrianUsbDiagnostics) {
    ReportEusbRefClock ();
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }
  USB_REPORT (L"GPIO7 APID %04x EE %02x type %02x/%02x mode %02x src %02x en %02x\r\n",
              mResetApid, mResetEe, mResetType, mResetSubtype, mResetMode, mResetConfig, mResetEnable);
  USB_REPORT (L"eUSB2 PHY: %r, PTN3222 reset: %r\r\n", mPhyStatus, mRepeaterStatus);

  if (mController == NULL) {
    Status = RegisterNonDiscoverableMmioDevice (
               DWC3_BASE,
               NonDiscoverableDeviceTypeXhci,
               NonDiscoverableDeviceDmaTypeNonCoherent,
               NULL,
               &mController,
               1,
               (UINTN)DWC3_BASE,
               (UINTN)XHCI_REG_SIZE
               );
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  gBS->ConnectController (mController, NULL, NULL, TRUE);
  Status = gBS->HandleProtocol (mController, &gEfiUsb2HcProtocolGuid, (VOID **)&Usb2Host);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ConnectXhciRootPorts (Usb2Host);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GetUsbController (
  IN  MONDRIAN_USB_HOST_PROTOCOL  *This,
  OUT EFI_HANDLE                  *Controller
  )
{
  EFI_STATUS  Status;

  gMondrianUsbDiagnostics = TRUE;
  Status = ConnectUsbController ();
  gMondrianUsbDiagnostics = FALSE;
  *Controller = EFI_ERROR (Status) ? NULL : mController;
  return Status;
}

typedef struct {
  EFI_HANDLE  Handle;
  UINT32      MediaId;
  BOOLEAN     Present;
  BOOLEAN     FileSystem;
} USB_MEDIA_STATE;

STATIC USB_MEDIA_STATE  *mUsbMedia;
STATIC UINTN            mUsbMediaCount;

STATIC
BOOLEAN
EFIAPI
PollUsbMenu (
  IN MONDRIAN_USB_HOST_PROTOCOL  *This
  )
{
  STATIC BOOLEAN   Attempted;
  EFI_HANDLE       *Handles;
  UINTN            Count;
  UINTN            Used;
  USB_MEDIA_STATE  *Media;
  EFI_STATUS       Status;
  BOOLEAN          Changed;

  // Give UsbBusDxe a full menu tick to enumerate after a Type-C change.
  // A normal USB-A replacement never schedules a host restart.
  if (!Attempted || (mAttachPending && ((mController == NULL) || !mHostReady || UsbRootPortsIdle ()))) {
    Attempted = TRUE;
    ConnectUsbController ();
  }

  mAttachPending = MondrianPollUsbTypeC ((mController == NULL) || !mHostReady || UsbRootPortsIdle ());
  if (mController == NULL) {
    return FALSE;
  }

  Handles = NULL;
  Count   = 0;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (Status == EFI_NOT_FOUND) {
    Count = 0;
  } else if (EFI_ERROR (Status)) {
    return FALSE;
  }

  Changed = FALSE;
  Used    = 0;
  Media   = NULL;
  for (UINTN Index = 0; Index < Count; Index++) {
    EFI_DEVICE_PATH_PROTOCOL  *Path;
    EFI_HANDLE                Host;
    EFI_BLOCK_IO_PROTOCOL     *Io;
    UINTN                     Old;

    Path = DevicePathFromHandle (Handles[Index]);
    if ((Path == NULL) ||
        EFI_ERROR (gBS->LocateDevicePath (&gEfiUsb2HcProtocolGuid, &Path, &Host)) ||
        (Host != mController) ||
        EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Io)) || !Io || !Io->Media || !Io->ReadBlocks) {
      continue;
    }

    if (Media == NULL) {
      Media = AllocateZeroPool (Count * sizeof (*Media));
      if (Media == NULL) {
        FreePool (Handles);
        return FALSE;
      }
    }

    for (Old = 0; Old < mUsbMediaCount; Old++) {
      if (mUsbMedia[Old].Handle == Handles[Index]) {
        break;
      }
    }

    // Probe a newly attached reader once, including each LUN. Do not
    // continuously issue TEST UNIT READY to empty slots or internal UFS.
    if (!Io->Media->LogicalPartition && (Old == mUsbMediaCount)) {
      if (Io->Media->RemovableMedia) {
        UINT8  Buffer;

        // A media change can reinstall Block I/O or remove this handle.
        Io->ReadBlocks (Io, Io->Media->MediaId, 0, 0, &Buffer);
        if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Io)) || !Io || !Io->Media || !Io->ReadBlocks) {
          continue;
        }
      }

      if (Io->Media->MediaPresent) {
        gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
        if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Io)) || !Io || !Io->Media || !Io->ReadBlocks) {
          continue;
        }
      }
    }

    Media[Used].Handle     = Handles[Index];
    Media[Used].MediaId    = Io->Media->MediaId;
    Media[Used].Present    = Io->Media->MediaPresent;
    Media[Used].FileSystem = !EFI_ERROR (gBS->OpenProtocol (
                                      Handles[Index], &gEfiSimpleFileSystemProtocolGuid, NULL,
                                      gImageHandle, NULL, EFI_OPEN_PROTOCOL_TEST_PROTOCOL
                                      ));
    // LocateHandleBuffer does not guarantee a stable order across calls.
    if ((Old == mUsbMediaCount) || (CompareMem (&Media[Used], &mUsbMedia[Old], sizeof (*Media)) != 0)) {
      Changed = TRUE;
    }

    Used++;
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }

  Changed = Changed || (Used != mUsbMediaCount);
  if (mUsbMedia != NULL) {
    FreePool (mUsbMedia);
  }

  mUsbMedia      = Media;
  mUsbMediaCount = Used;
  return Changed;
}

STATIC
EFI_STATUS
EFIAPI
SetMenuNotifications (
  IN MONDRIAN_USB_HOST_PROTOCOL  *This,
  IN BOOLEAN                     Enable
  )
{
  EFI_STATUS  Status;

  Status = MondrianSetTypeCNotifications (Enable);
  if (!Enable) {
    ReportEusbRefClock ();
  }

  if (Enable && EFI_ERROR (Status)) {
    // Restore the normal menu probe if a timed-out handoff invalidated
    // the PPM session. A controller with live devices stays connected.
    mAttachPending = TRUE;
  }

  return Status;
}

STATIC MONDRIAN_USB_HOST_PROTOCOL  mUsbHost = {
  GetUsbController,
  PollUsbMenu,
  SetMenuNotifications
};

STATIC
BOOLEAN
IsUsbBootFile (
  IN EFI_DEVICE_PATH_PROTOCOL  *Path
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_FILE_INFO                    *Info;
  EFI_HANDLE                       Volume;
  EFI_STATUS                       Status;
  BOOLEAN                          Valid;

  Status = gBS->LocateDevicePath (&gEfiSimpleFileSystemProtocolGuid, &Path, &Volume);
  if (EFI_ERROR (Status) || (DevicePathType (Path) != MEDIA_DEVICE_PATH) ||
      (DevicePathSubType (Path) != MEDIA_FILEPATH_DP)) {
    return FALSE;
  }

  Status = gBS->HandleProtocol (Volume, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&FileSystem);
  if (EFI_ERROR (Status) || EFI_ERROR (FileSystem->OpenVolume (FileSystem, &Root))) {
    return FALSE;
  }

  Status = Root->Open (Root, &File, ((FILEPATH_DEVICE_PATH *)Path)->PathName, EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  Info = FileHandleGetInfo (File);
  File->Close (File);
  if (Info == NULL) {
    return FALSE;
  }

  Valid = ((Info->Attribute & EFI_FILE_DIRECTORY) == 0) && (Info->FileSize != 0);
  FreePool (Info);
  return Valid;
}

STATIC
EFI_STATUS
EFIAPI
RefreshUsbBootOptions (
  IN  CONST EFI_BOOT_MANAGER_LOAD_OPTION  *BootOptions,
  IN  CONST UINTN                         BootOptionsCount,
  OUT EFI_BOOT_MANAGER_LOAD_OPTION        **UpdatedBootOptions,
  OUT UINTN                               *UpdatedBootOptionCount
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  UINTN                         Count;
  EFI_STATUS                    Status;

  if ((mController == NULL) || (BootOptionsCount == 0)) {
    return EFI_UNSUPPORTED;
  }

  Options = AllocateZeroPool (BootOptionsCount * sizeof (*Options));
  if (Options == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Count = 0;
  for (UINTN Index = 0; Index < BootOptionsCount; Index++) {
    CONST EFI_BOOT_MANAGER_LOAD_OPTION *Original = &BootOptions[Index];
    EFI_DEVICE_PATH_PROTOCOL           *Path     = Original->FilePath;
    EFI_DEVICE_PATH_PROTOCOL           *FilePath = NULL;
    EFI_DEVICE_PATH_PROTOCOL           *Next;
    EFI_HANDLE                         Host;
    CHAR16                             Description[72];
    CHAR16                             *Title = Original->Description;

    if (!EFI_ERROR (gBS->LocateDevicePath (&gEfiUsb2HcProtocolGuid, &Path, &Host)) &&
        (Host == mController)) {
      FilePath = EfiBootManagerGetNextLoadOptionDevicePath (Original->FilePath, NULL);
      while ((FilePath != NULL) && !IsUsbBootFile (FilePath)) {
        Next = EfiBootManagerGetNextLoadOptionDevicePath (Original->FilePath, FilePath);
        FreePool (FilePath);
        FilePath = Next;
      }

      if (FilePath == NULL) {
        continue;
      }

      UnicodeSPrint (Description, sizeof (Description), L"USB boot: %s", Title);
      Title = Description;
    }

    // Preserve BDS's auto-created marker so removal is reflected on a rescan.
    Status = EfiBootManagerInitializeLoadOption (
               &Options[Count], Original->OptionNumber, Original->OptionType, Original->Attributes,
               Title, (FilePath != NULL) ? FilePath : Original->FilePath,
               Original->OptionalData, Original->OptionalDataSize
               );
    if (FilePath != NULL) {
      FreePool (FilePath);
    }

    if (EFI_ERROR (Status)) {
      EfiBootManagerFreeLoadOptions (Options, Count);
      return Status;
    }

    Count++;
  }

  *UpdatedBootOptions     = Options;
  *UpdatedBootOptionCount = Count;
  return EFI_SUCCESS;
}

STATIC EDKII_PLATFORM_BOOT_MANAGER_PROTOCOL mUsbBootOptions = {
  EDKII_PLATFORM_BOOT_MANAGER_PROTOCOL_REVISION,
  RefreshUsbBootOptions
};

STATIC
VOID
EFIAPI
PrepareWinPeUsb (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  mReadyForSsdt=TRUE;

  // The UEFI xHCI driver halts the controller at ExitBootServices. Leave
  // its transfers intact while the boot loader still needs the USB volume.
  Status = PrepareUsbHost ();
  if (!EFI_ERROR (Status)) {
    Status = PublishUsbSsdt ();
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "K60 USB handoff: %r\n", Status));
  }
}

EFI_STATUS
EFIAPI
MondrianWinPeUsbEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  PrepareWinPeUsb,
                  NULL,
                  &gEfiEventReadyToBootGuid,
                  &Event
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gMondrianUsbHostProtocolGuid,
                  &mUsbHost,
                  &gEdkiiPlatformBootManagerProtocolGuid,
                  &mUsbBootOptions,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (Event);
  }

  return Status;
}
