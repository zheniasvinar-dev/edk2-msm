# SPDX-License-Identifier: BSD-2-Clause-Patent
[Defines]
  SOC_PLATFORM = SM6125
  USE_PHYSICAL_TIMER = TRUE
!include Silicon/Qualcomm/QcomPkg/QcomCommonDsc.inc
[PcdsFixedAtBuild.common]
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x40000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x100000000
  gArmTokenSpaceGuid.PcdCpuVectorBaseAddress|0x8FF80000
  gArmTokenSpaceGuid.PcdArmArchTimerFreqInHz|19200000
  gArmTokenSpaceGuid.PcdArmArchTimerSecIntrNum|17
  gArmTokenSpaceGuid.PcdArmArchTimerIntrNum|18
  gArmTokenSpaceGuid.PcdArmArchTimerVirtIntrNum|19
  gArmTokenSpaceGuid.PcdArmArchTimerHypIntrNum|16
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x0F200000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x0F300000
  gEmbeddedTokenSpaceGuid.PcdPrePiStackBase|0x8FFC0000
  gEmbeddedTokenSpaceGuid.PcdPrePiStackSize|0x00040000
  gEmbeddedTokenSpaceGuid.PcdPrePiCpuIoSize|36
  gQcomTokenSpaceGuid.PcdUefiMemPoolBase|0x80000000
  gQcomTokenSpaceGuid.PcdUefiMemPoolSize|0x0FF70000
  gQcomTokenSpaceGuid.PcdMipiFrameBufferAddress|0x5C000000
  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|2
  gSimpleInitTokenSpaceGuid.PcdDeviceTreeStore|0x8FF70000
  gSimpleInitTokenSpaceGuid.PcdLoggerdUseConsole|FALSE
[LibraryClasses.common]
  FrameBufferLayoutLib|Silicon/Qualcomm/sm6125/Library/FrameBufferLayoutLib/FrameBufferLayoutLib.inf
  PlatformMemoryMapLib|Silicon/Qualcomm/sm6125/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.inf
  PlatformPeiLib|Silicon/Qualcomm/sm6125/Library/PlatformPeiLib/PlatformPeiLib.inf
  PlatformPrePiLib|Silicon/Qualcomm/sm6125/Library/PlatformPrePiLib/PlatformPrePiLib.inf
  MsPlatformDevicesLib|Silicon/Qualcomm/sm6125/Library/MsPlatformDevicesLib/MsPlatformDevicesLib.inf
  SOCSmbiosInfoLib|Silicon/Qualcomm/sm6125/Library/SOCSmbiosInfoLib/SOCSmbiosInfoLib.inf

[Components.common]
  Silicon/Qualcomm/sm6125/AcpiTables/AcpiTables.inf
!if $(LAUREL_USB_ENABLE) == 1
  MdeModulePkg/Bus/Pci/XhciDxe/XhciDxe.inf
!endif

  Silicon/Qualcomm/sm6125/Drivers/InheritedUfsDxe/InheritedUfsDxe.inf
  MdeModulePkg/Bus/Pci/NonDiscoverablePciDeviceDxe/NonDiscoverablePciDeviceDxe.inf
  MdeModulePkg/Bus/Pci/UfsPciHcDxe/UfsPciHcDxe.inf
  MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThruDxe.inf

[LibraryClasses.common.DXE_CORE]
  DxeCoreEntryPoint|Silicon/Qualcomm/sm6125/Library/DxeCoreEntryPointLib/DxeCoreEntryPointLib.inf
