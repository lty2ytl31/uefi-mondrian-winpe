##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) 2014, Linaro Limited. All rights reserved.
#  Copyright (c) 2015 - 2020, Intel Corporation. All rights reserved.
#  Copyright (c) 2018, Bingxing Wang. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = mondrian
  PLATFORM_GUID                  = B1604F78-DF37-4803-8BC0-BEF397B882B9
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  DEFINE MONDRIAN_WINPE          = 0
  DEFINE MONDRIAN_WINPE_UFS      = 0
  DEFINE MONDRIAN_UEFI_UFS       = 0
  DEFINE MONDRIAN_UFS_FLAT       = 0
  DEFINE MONDRIAN_WINPE_USB      = 0
  DEFINE MONDRIAN_WINPE_CPUS     = 1
  DEFINE MONDRIAN_WINPE_HW       = 0
  DEFINE MONDRIAN_WINPE_HIGH_GIB = 5
  DEFINE MONDRIAN_WINPE_DDR16    = 0
  DEFINE MONDRIAN_A730_PROBE     = 0
  DEFINE MONDRIAN_A730_RESOURCES = 0
  DEFINE MONDRIAN_WIN11_INSTALL = 0
  DEFINE MONDRIAN_WIFI_P2       = 0
  DEFINE MONDRIAN_WIFI_HOLD     = 0
  DEFINE MONDRIAN_WIFI_NO_IORT  = 0
  DEFINE MONDRIAN_WIFI_CAP_DIAG = 0
  DEFINE MONDRIAN_WIFI_ITS_DIAG = 0
  DEFINE MONDRIAN_WIFI_MBI_PREFLIGHT = 0
  DEFINE MONDRIAN_WIFI_MSI16 = 0
  DEFINE MONDRIAN_SMMU_INVENTORY = 0
  DEFINE MONDRIAN_WIFI_EP_ONLY  = 0
  DEFINE MONDRIAN_WIFI          = 0
  DEFINE MONDRIAN_TOUCH         = 0
  DEFINE MONDRIAN_KPRB          = 0
  DEFINE MONDRIAN_K9GP          = 0
!if $(MONDRIAN_SMMU_INVENTORY) != 0
!if $(MONDRIAN_SMMU_INVENTORY) != 1 || $(MONDRIAN_WIFI_MSI16) != 1
  !error SMMU inventory requires MSI16
!endif
!endif
!if $(MONDRIAN_WIFI_MSI16) != 0
!if $(MONDRIAN_WIFI_MSI16) != 1 || $(MONDRIAN_WIFI_MBI_PREFLIGHT) != 1 || $(MONDRIAN_WIN11_INSTALL) != 1 || $(MONDRIAN_UEFI_UFS) != 1
  !error MSI16 MADT test requires the BUS1 no-IORT preflight installer
!endif
!endif
!if $(MONDRIAN_WIFI_MBI_PREFLIGHT) != 0
!if $(MONDRIAN_WIFI_MBI_PREFLIGHT) != 1 || $(MONDRIAN_WIFI_ITS_DIAG) != 1
  !error MBI preflight requires the guarded no-IORT BUS1 diagnostic
!endif
!endif
!if $(MONDRIAN_WIFI_ITS_DIAG) != 0
!if $(MONDRIAN_WIFI_ITS_DIAG) != 1 || $(MONDRIAN_WIFI_CAP_DIAG) != 1 || $(MONDRIAN_WIFI_NO_IORT) != 1
  !error ITS snapshot requires BUS1 capability diagnostics without IORT
!endif
!endif
!if $(MONDRIAN_WIFI_NO_IORT) != 0
!if $(MONDRIAN_WIFI_NO_IORT) != 1 || $(MONDRIAN_WIFI_P2) != 1 || $(MONDRIAN_WIFI_HOLD) != 0
  !error No-IORT requires the Phase 2 bridge
!endif
!endif
!if $(MONDRIAN_WIFI_EP_ONLY) != 0
!if $(MONDRIAN_WIFI_EP_ONLY) != 1 || $(MONDRIAN_WIFI_P2) != 1 || $(MONDRIAN_WIFI_HOLD) != 0
  !error BUS1 requires a live Phase 2 root
!endif
!if $(MONDRIAN_WIFI_NO_IORT) != 1 && $(MONDRIAN_WIFI_CAP_DIAG) != 1
  !error BUS1 IORT is limited to the capability diagnostic
!endif
!endif
!if $(MONDRIAN_WIFI_CAP_DIAG) != 0
!if $(MONDRIAN_WIFI_CAP_DIAG) != 1 || $(MONDRIAN_WIFI_EP_ONLY) != 1
  !error Capability diagnostic requires BUS1
!endif
!endif
!if $(MONDRIAN_WIFI_HOLD) != 0
!if $(MONDRIAN_WIFI_HOLD) != 1 || $(MONDRIAN_WIFI_P2) != 1
  !error Wi-Fi handoff control requires Phase 2
!endif
!endif
!if $(MONDRIAN_WIFI_P2) != 0
!if $(MONDRIAN_WIFI_P2) != 1 || $(MONDRIAN_WIFI) != 1
  !error Wi-Fi PCI handoff requires RC0
!endif
!endif
!if $(MONDRIAN_WIFI) != 0
!if $(MONDRIAN_WIFI) != 1 || $(MONDRIAN_WIN11_INSTALL) != 1 || $(MONDRIAN_WINPE_USB) != 1 || $(MONDRIAN_WINPE_CPUS) != 8
  !error RC0 requires the standalone Win11 installation profile
!endif
!endif
!if $(MONDRIAN_K9GP) == 1
!if $(MONDRIAN_TOUCH) != 1 || $(MONDRIAN_WINPE_USB) != 1
  !error K9GP requires the touch and userdata profile with USB
!endif
!elseif $(MONDRIAN_K9GP) != 0
  !error Invalid MONDRIAN_K9GP
!endif
!if $(MONDRIAN_WIN11_INSTALL) == 1
!if $(MONDRIAN_TOUCH) != 1 || $(MONDRIAN_UFS_FLAT) != 1 || $(MONDRIAN_A730_RESOURCES) != 0 || $(MONDRIAN_K9GP) != 0 || $(MONDRIAN_KPRB) != 0
  !error Install requires isolated UFS and standalone touch without GPU
!endif
!elseif $(MONDRIAN_TOUCH) == 1
!if $(MONDRIAN_UFS_FLAT) != 1 || $(MONDRIAN_A730_RESOURCES) != 1 || $(MONDRIAN_WINPE_CPUS) != 8
  !error MONDRIAN_TOUCH requires the dedicated eight-core userdata and GPU resource profile
!endif
!elseif $(MONDRIAN_TOUCH) != 0
  !error MONDRIAN_TOUCH must be 0 or 1
!endif
!if $(MONDRIAN_UFS_FLAT) == 1
!if $(MONDRIAN_WINPE_DDR16) != 1 || $(MONDRIAN_UEFI_UFS) != 1 || $(MONDRIAN_WINPE_UFS) != 0
  !error MONDRIAN_UFS_FLAT requires the 16 GiB UEFI UFS profile without generic StorUFS
!endif
!if $(MONDRIAN_A730_PROBE) != 0 || ($(MONDRIAN_A730_RESOURCES) != $(MONDRIAN_TOUCH) && $(MONDRIAN_WIN11_INSTALL) != 1)
  !error MONDRIAN_UFS_FLAT keeps the tested K60 hardware profile
!endif
!elseif $(MONDRIAN_UFS_FLAT) != 0
  !error MONDRIAN_UFS_FLAT must be 0 or 1
!endif
!if $(MONDRIAN_A730_RESOURCES) == 1
!if $(MONDRIAN_WINPE_DDR16) != 1 || $(MONDRIAN_A730_PROBE) != 0
  !error MONDRIAN_A730_RESOURCES requires the separate 16 GiB profile without the probe
!endif
!elseif $(MONDRIAN_A730_RESOURCES) != 0
  !error MONDRIAN_A730_RESOURCES must be 0 or 1
!endif
!if $(MONDRIAN_A730_PROBE) == 1
!if $(MONDRIAN_WINPE_DDR16) != 1
  !error MONDRIAN_A730_PROBE requires the K60 16 GiB profile
!endif
!elseif $(MONDRIAN_A730_PROBE) != 0
  !error MONDRIAN_A730_PROBE must be 0 or 1
!endif
!if $(MONDRIAN_WINPE_DDR16) == 1
!if $(MONDRIAN_WINPE_HW) != 1 || $(MONDRIAN_WINPE_HIGH_GIB) != 5
  !error MONDRIAN_WINPE_DDR16 requires MONDRIAN_WINPE_HW=1 and the default 5 GiB fallback
!endif
!elseif $(MONDRIAN_WINPE_DDR16) != 0
  !error MONDRIAN_WINPE_DDR16 must be 0 or 1
!endif
!if $(MONDRIAN_WINPE_HW) != 0 && $(MONDRIAN_WINPE_HW) != 1
  !error MONDRIAN_WINPE_HW must be 0 or 1
!endif
!if $(MONDRIAN_WINPE_HW) == 1
!if $(MONDRIAN_WINPE_USB) != 1 || $(MONDRIAN_WINPE_CPUS) != 8
  !error MONDRIAN_WINPE_HW requires the eight-core BYDJ PE USB profile
!endif
!if $(MONDRIAN_WINPE_HIGH_GIB) != 5 && $(MONDRIAN_WINPE_HIGH_GIB) != 8
  !error MONDRIAN_WINPE_HIGH_GIB must be 5 or 8
!endif
!elseif $(MONDRIAN_WINPE_HIGH_GIB) != 5
  !error A larger DDR window requires MONDRIAN_WINPE_HW=1
!endif
!if $(MONDRIAN_WINPE_CPUS) != 1 && $(MONDRIAN_WINPE_CPUS) != 2 && $(MONDRIAN_WINPE_CPUS) != 4 && $(MONDRIAN_WINPE_CPUS) != 8
  !error MONDRIAN_WINPE_CPUS must be 1, 2, 4 or 8
!endif
!if $(MONDRIAN_WINPE_CPUS) != 1 && $(MONDRIAN_WINPE) != 1
  !error MONDRIAN_WINPE_CPUS requires MONDRIAN_WINPE=1
!endif
!if $(MONDRIAN_WINPE_USB) == 1
!if $(MONDRIAN_WINPE) != 1 || $(MONDRIAN_UEFI_UFS) != 1
  !error MONDRIAN_WINPE_USB requires the BYDJ PE profile (MONDRIAN_WINPE=1 MONDRIAN_UEFI_UFS=1)
!endif
!if $(MONDRIAN_WIN11_INSTALL) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWin11InstallPkg
!elseif $(MONDRIAN_K9GP) == 1
  OUTPUT_DIRECTORY               = Build/mondrianScmPkg
!elseif $(MONDRIAN_TOUCH) == 1
  OUTPUT_DIRECTORY               = Build/mondrianTouchPkg
!elseif $(MONDRIAN_UFS_FLAT) == 1
  OUTPUT_DIRECTORY               = Build/mondrianUserdataPkg
!elseif $(MONDRIAN_A730_RESOURCES) == 1
  OUTPUT_DIRECTORY               = Build/mondrianA730ResourcesPkg
!elseif $(MONDRIAN_A730_PROBE) == 1
  OUTPUT_DIRECTORY               = Build/mondrianA730ProbePkg
!elseif $(MONDRIAN_WINPE_DDR16) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWinPeDdr16Pkg
!elseif $(MONDRIAN_WINPE_HW) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWinPeHw$(MONDRIAN_WINPE_HIGH_GIB)GiBPkg
!elseif $(MONDRIAN_WINPE_CPUS) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWinPeUsbPkg
!else
  OUTPUT_DIRECTORY               = Build/mondrianWinPeUsb$(MONDRIAN_WINPE_CPUS)CpuPkg
!endif
!elseif $(MONDRIAN_UEFI_UFS) == 1 && $(MONDRIAN_WINPE) == 1
  OUTPUT_DIRECTORY               = Build/mondrianUefiUfsWinPePkg
!elseif $(MONDRIAN_UEFI_UFS) == 1
  OUTPUT_DIRECTORY               = Build/mondrianUefiUfsPkg
!elseif $(MONDRIAN_WINPE) == 1 && $(MONDRIAN_WINPE_UFS) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWinPeUfsPkg
!elseif $(MONDRIAN_WINPE) == 1
  OUTPUT_DIRECTORY               = Build/mondrianWinPePkg
!else
  OUTPUT_DIRECTORY               = Build/mondrianPkg
!endif
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = mondrianPkg/mondrian.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 1

  #
  # 0 = SM8475
  # 1 = SM8475    (Overclocked)
  # 2 = SM7475-AB
  #
  SOC_TYPE                       = 0

!include PalimaPkg/PalimaPkg.dsc.inc

!if $(MONDRIAN_A730_PROBE) == 1
[BuildOptions]
  *_*_AARCH64_CC_FLAGS = -DMONDRIAN_A730_PROBE=1
!elseif $(MONDRIAN_WIN11_INSTALL) == 1
[BuildOptions]
  *_*_AARCH64_CC_FLAGS = -DMONDRIAN_WIN11_INSTALL=1 -DMONDRIAN_TOUCH=1 -DMONDRIAN_WIFI=$(MONDRIAN_WIFI) -DMONDRIAN_WIFI_P2=$(MONDRIAN_WIFI_P2) -DMONDRIAN_WIFI_ITS_DIAG=$(MONDRIAN_WIFI_ITS_DIAG) -DMONDRIAN_WIFI_MBI_PREFLIGHT=$(MONDRIAN_WIFI_MBI_PREFLIGHT) -DMONDRIAN_SMMU_INVENTORY=$(MONDRIAN_SMMU_INVENTORY)
!elseif $(MONDRIAN_A730_RESOURCES) == 1
[BuildOptions]
  *_*_AARCH64_CC_FLAGS = -DMONDRIAN_A730_RESOURCES=1 -DMONDRIAN_TOUCH=$(MONDRIAN_TOUCH) -DMONDRIAN_K9GP=$(MONDRIAN_K9GP) -DMONDRIAN_KPRB=$(MONDRIAN_KPRB)
!endif

[PcdsFixedAtBuild]
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Xiaomi"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Redmi K60"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"mondrian"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"Redmi_K60_mondrian"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"Redmi K60"

  #
  # Simple Frame Buffer
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1440
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|3200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

!if $(MONDRIAN_WINPE_DDR16) == 1
[LibraryClasses.common.SEC]
  MemoryMapLib|mondrianPkg/Library/MemoryMapLib/FullMemoryMapLib.inf
!endif

[LibraryClasses]
!if $(MONDRIAN_WINPE_DDR16) == 1
  AcpiTableUpdateLib|mondrianPkg/Library/WinPeDdrAcpiLib/WinPeDdrAcpiLib.inf
!elseif $(MONDRIAN_WINPE) == 1 || $(MONDRIAN_UEFI_UFS) == 1
  AcpiTableUpdateLib|SiliciumNullPkg/Library/AcpiTableUpdateLibNull/AcpiTableUpdateLibNull.inf
!else
  # UniXNU boot manager core; DarwinBoot provides the XNU loader protocol.
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf
!endif

  # porting/uefi-firmware.md#required-integration fixes these two mappings.
  HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf

  # Advanced Logger chain (official log-capture integration)
  AdvancedLoggerLib|AdvLoggerPkg/Library/AdvancedLoggerLib/DxeCore/AdvancedLoggerLib.inf
  AdvancedLoggerAccessLib|AdvLoggerPkg/Library/AdvancedLoggerAccessLib/AdvancedLoggerAccessLib.inf
  QrEncoderLib|MsGraphicsPkg/Library/QrEncoderLib/QrEncoderLib.inf
!if $(MONDRIAN_UEFI_UFS) == 1
  # Keep DXE errors in the memory log so they cannot overwrite the GOP result page.
  AdvancedLoggerHdwPortLib|AdvLoggerPkg/Library/AdvancedLoggerHdwPortLibNull/AdvancedLoggerHdwPortLibNull.inf
!else
  AdvancedLoggerHdwPortLib|AdvLoggerPkg/Library/AdvancedLoggerHdwPortLib/AdvancedLoggerHdwPortLib.inf
!endif

  #
  # Memory Libraries
  #
  MemoryMapLib|mondrianPkg/Library/MemoryMapLib/MemoryMapLib.inf
  MondrianAdspSmemLib|mondrianPkg/Library/MondrianAdspSmemLib/MondrianAdspSmemLib.inf

  #
  # Modem firmware carrier (P-197 workaround: the payload cannot hold the
  # 109 MB modem image, so the firmware copies it into its reserved carveout
  # before XNU starts).  Only the read-only half exists; the copy and the
  # K60ModemImage property return EFI_UNSUPPORTED, so listing the library
  # cannot change a boot until a call site is added.
  #
  ImageCarrierLib|DarwinBootPkg/Library/ImageCarrierLib/ImageCarrierLib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|mondrianPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

  #
  # K60 keypad sampling (official KeypadDevice protocol producer)
  #
  K60SpmiLib|QcomPkg/Library/K60SpmiLib/K60SpmiLib.inf
  KeypadDeviceLib|QcomPkg/Library/K60KeypadDeviceLib/K60KeypadDeviceLib.inf

  #
  # Route DXE-phase debug output into the Advanced Logger buffer (official
  # log-capture.md step 2). PEI/SEC/DxeCore keep the serial (framebuffer)
  # DebugLib, so early debug output stays visible on screen unchanged.
  # Other profiles also echo entries to the framebuffer through the HdwPort lib.
  #
[LibraryClasses.common.DXE_DRIVER]
  DebugLib|AdvLoggerPkg/Library/BaseDebugLibAdvancedLogger/BaseDebugLibAdvancedLogger.inf
  AssertLib|AdvLoggerPkg/Library/AssertLib/AssertLib.inf
  AdvancedLoggerLib|AdvLoggerPkg/Library/AdvancedLoggerLib/Dxe/AdvancedLoggerLib.inf


[LibraryClasses.common.UEFI_DRIVER]
  DebugLib|AdvLoggerPkg/Library/BaseDebugLibAdvancedLogger/BaseDebugLibAdvancedLogger.inf
  AssertLib|AdvLoggerPkg/Library/AssertLib/AssertLib.inf
  AdvancedLoggerLib|AdvLoggerPkg/Library/AdvancedLoggerLib/Dxe/AdvancedLoggerLib.inf

[LibraryClasses.common.UEFI_APPLICATION]
  DebugLib|AdvLoggerPkg/Library/BaseDebugLibAdvancedLogger/BaseDebugLibAdvancedLogger.inf
  AssertLib|AdvLoggerPkg/Library/AssertLib/AssertLib.inf
  AdvancedLoggerLib|AdvLoggerPkg/Library/AdvancedLoggerLib/Dxe/AdvancedLoggerLib.inf

[Components]
!if $(MONDRIAN_WIFI) == 1
  mondrianPkg/Drivers/MondrianWifiDxe/MondrianWifiDxe.inf {
    <BuildOptions>
      *_*_AARCH64_CC_FLAGS = -DMONDRIAN_WIFI_CAP_DIAG=$(MONDRIAN_WIFI_CAP_DIAG) -DMONDRIAN_WIFI_HOLD=$(MONDRIAN_WIFI_HOLD) -DMONDRIAN_WIFI_NO_IORT=$(MONDRIAN_WIFI_NO_IORT) -DMONDRIAN_WIFI_EP_ONLY=$(MONDRIAN_WIFI_EP_ONLY)
  }
  mondrian/Win11WifiAcpi.inf
!if $(MONDRIAN_WIFI_P2) == 1
  mondrian/Win11PciAcpi.inf {
    <BuildOptions>
      *_*_AARCH64_ASLPP_FLAGS = -DMONDRIAN_WIFI_EP_ONLY=$(MONDRIAN_WIFI_EP_ONLY)
  }
!endif
!endif
!if $(MONDRIAN_WINPE) == 1
  mondrianPkg/Application/MondrianBootActions/MondrianBootActions.inf
!endif
!if $(MONDRIAN_WINPE_USB) == 1
!if $(MONDRIAN_WIN11_INSTALL) == 1
  mondrian/Win11UsbAcpi.inf
!else
  mondrian/WinPeUsbAcpi.inf
!endif
  mondrianPkg/Drivers/MondrianWinPeUsbDxe/MondrianWinPeUsbDxe.inf {
    <LibraryClasses>
      DmaLib|EmbeddedPkg/Library/NonCoherentDmaLib/NonCoherentDmaLib.inf
      IoMmuLib|MdeModulePkg/Library/IoMmuLibNull/IoMmuLibNull.inf
      NonDiscoverableDeviceRegistrationLib|MdeModulePkg/Library/NonDiscoverableDeviceRegistrationLib/NonDiscoverableDeviceRegistrationLib.inf
  }
  MdeModulePkg/Bus/Pci/NonDiscoverablePciDeviceDxe/NonDiscoverablePciDeviceDxe.inf {
    <LibraryClasses>
      # MondrianWinPeUsbDxe configures the xHCI stream's identity mapping.
      IoMmuLib|MdeModulePkg/Library/IoMmuLibNull/IoMmuLibNull.inf
  }
  MdeModulePkg/Bus/Pci/XhciDxe/XhciDxe.inf {
    <BuildOptions>
      *_*_AARCH64_CC_FLAGS = -DMONDRIAN_DWC3_XHCI
  }
!endif
!if $(MONDRIAN_UEFI_UFS) == 1
!if $(MONDRIAN_WIN11_INSTALL) == 1
  mondrian/Win11AcpiTables.inf {
    <BuildOptions>
      *_*_AARCH64_ASLCC_FLAGS = -DMONDRIAN_WIFI_MSI16=$(MONDRIAN_WIFI_MSI16)
  }
!else
  mondrian/WinPeAcpiTables.inf
!endif
  mondrianPkg/Drivers/MondrianUfsDxe/MondrianUfsDxe.inf {
    <LibraryClasses>
      DmaLib|EmbeddedPkg/Library/NonCoherentDmaLib/NonCoherentDmaLib.inf
      # PlatformSecLib establishes the UFS stream's identity mapping.
      IoMmuLib|MdeModulePkg/Library/IoMmuLibNull/IoMmuLibNull.inf
  }
  MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThruDxe.inf {
    <BuildOptions>
      *_*_AARCH64_CC_FLAGS = -DMONDRIAN_UFS_ABL_HANDOFF
  }
  mondrianPkg/Test/MondrianUfsProbe/MondrianUfsProbe.inf
!elseif $(MONDRIAN_WINPE) == 1
  mondrian/WinPeAcpiTables.inf
  mondrianPkg/Drivers/MondrianBootMemoryDxe/MondrianBootMemoryDxe.inf
!else
  UniXNUPkg/Application/UniXNU/UniXNU.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  DarwinBootPkg/Driver/DarwinBoot.inf
  UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf
  UniXNUPkg/Driver/AdvancedLogDxe/AdvancedLogDxe.inf
  mondrianPkg/Drivers/MondrianBootMemoryDxe/MondrianBootMemoryDxe.inf
  mondrianPkg/Drivers/RamoopsDumpDxe/RamoopsDumpDxe.inf
  mondrianPkg/Test/MondrianPayloadProbe/MondrianPayloadProbe.inf

  #
  # ACPI Tables
  #
  # Platforms/Xiaomi/mondrian is vendored in this repo: the Silicium-ACPI
  # submodule pin does not carry that platform, so a clean clone could not
  # resolve this module otherwise.
  mondrian/AcpiTables.inf
!endif
  MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  FatPkg/EnhancedFatDxe/Fat.inf
  mondrianPkg/Drivers/AdvLogDxe/AdvLogDxe.inf
  mondrianPkg/Test/MondrianInitrdTest/MondrianInitrdTest.inf

!if $(MONDRIAN_WINPE) == 1 || $(MONDRIAN_UEFI_UFS) == 1
[PcdsFeatureFlag]
!if $(MONDRIAN_WINPE_HW) == 1
  gMondrianPkgTokenSpaceGuid.PcdWinPeHardwareAcpi|TRUE
!if $(MONDRIAN_WIN11_INSTALL) == 1
  gMondrianPkgTokenSpaceGuid.PcdMondrianTouch|TRUE
!elseif $(MONDRIAN_A730_RESOURCES) == 1
!if $(MONDRIAN_K9GP) == 1
  gMondrianPkgTokenSpaceGuid.PcdGpuLease|TRUE
!else
  gMondrianPkgTokenSpaceGuid.PcdA730Resources|TRUE
!endif
!if $(MONDRIAN_TOUCH) == 1
!if $(MONDRIAN_K9GP) != 1
  gMondrianPkgTokenSpaceGuid.PcdMondrianTouch|TRUE
!endif
!endif
!else
  gMondrianPkgTokenSpaceGuid.PcdWinPeGpuEnumeration|TRUE
!endif
!if $(MONDRIAN_WINPE_DDR16) != 1
  gMondrianPkgTokenSpaceGuid.PcdWinPeStaticSrat|TRUE
!else
  gMondrianPkgTokenSpaceGuid.PcdWinPeDdr16|TRUE
!endif
!endif
!if $(MONDRIAN_WINPE_USB) == 1
  gMondrianPkgTokenSpaceGuid.PcdWinPeUsb|TRUE
!endif
!if $(MONDRIAN_UEFI_UFS) == 1
  gSiliciumPkgTokenSpaceGuid.PcdMondrianUefiUfs|TRUE
!if $(MONDRIAN_UFS_FLAT) == 1
  gSiliciumPkgTokenSpaceGuid.PcdMondrianUfsFlat|TRUE
!endif
!endif
!if $(MONDRIAN_WINPE) == 1
  gSiliciumPkgTokenSpaceGuid.PcdMondrianWinPeBoot|TRUE
!if $(MONDRIAN_WINPE_UFS) == 1 && $(MONDRIAN_UEFI_UFS) != 1
  gSiliciumPkgTokenSpaceGuid.PcdMondrianWinPeUfs|TRUE
!endif
!endif
!endif

# K60 debug: ASSERT prints and continues (vendor EnvDxe ctor ASSERT, no RamPartitionDxe)
[PcdsFixedAtBuild]
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x03
!if $(MONDRIAN_WINPE) == 1
  gMondrianPkgTokenSpaceGuid.PcdWinPeCpuCount|$(MONDRIAN_WINPE_CPUS)
  gMondrianPkgTokenSpaceGuid.PcdWinPeHighGiB|$(MONDRIAN_WINPE_HIGH_GIB)
  # The native Boot Manager owns the WinPE countdown.
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|0
!endif
  # K60 bring-up: ERROR only. DEBUG_LOAD (0x4) makes DxeCore print one
  # "Loading driver at 0x... EntryPoint=0x..." line per image, which scrolls
  # the UniXNU ERROR lines off the screen. Turn 0x4 back on only while
  # locating a load-time fault.
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000000
!if $(MONDRIAN_UEFI_UFS) == 1
  gEmbeddedTokenSpaceGuid.PcdDmaDeviceLimit|0x100000000
!endif
!if $(MONDRIAN_WINPE) != 1 && $(MONDRIAN_UEFI_UFS) != 1
  # K60 debug: UniXNU app logs (menu/payload) become ERROR so they
  # pass the global level and reach the Advanced Logger buffer.
  gUniXNUPkgTokenSpaceGuid.PcdUniXNUDebugLevel|0x80000000
  gUniXNUPkgTokenSpaceGuid.PcdUniXNUDeviceModel|"Redmi K60"
!endif
