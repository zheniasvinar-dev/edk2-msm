[Defines]
  VENDOR_NAME                    = Xiaomi
  PLATFORM_NAME                  = laurel_sprout
  PLATFORM_GUID                  = 39f4db84-9138-4d4d-b5b3-6328550a29dc
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = Platform/Qualcomm/sm6125/sm6125.fdf
  DEVICE_DXE_FV_COMPONENTS       = Platform/Xiaomi/sm6125/laurel_sprout.fdf.inc

  # Passive A/B bring-up: do not include drivers that modify slot metadata.
  AB_SLOTS_SUPPORT               = FALSE
  
!include Platform/Qualcomm/sm6125/sm6125.dsc

[BuildOptions.common]
  GCC:*_*_AARCH64_CC_FLAGS = -DLAUREL_BOOT_DIAGNOSTIC=$(LAUREL_BOOT_DIAGNOSTIC) -DLAUREL_LINUX_BOOT=$(LAUREL_LINUX_BOOT) -DLAUREL_GUI_BOOT=$(LAUREL_GUI_BOOT) -DLAUREL_USB_ENABLE=$(LAUREL_USB_ENABLE) -DLAUREL_NATIVE_UFS_ENABLE=$(LAUREL_NATIVE_UFS_ENABLE)
  GCC:*_*_AARCH64_ASLPP_FLAGS = -DLAUREL_GUI_BOOT=$(LAUREL_GUI_BOOT) -DLAUREL_USB_ENABLE=$(LAUREL_USB_ENABLE) -DLAUREL_NATIVE_UFS_ENABLE=$(LAUREL_NATIVE_UFS_ENABLE)

!if $(LAUREL_GUI_BOOT) == 1
[Components.common]
  GPLDrivers/Application/LaurelMenu/LaurelMenu.inf
  GPLDrivers/Drivers/LaurelButtonsDxe/LaurelButtonsDxe.inf
  GPLDrivers/Drivers/LaurelTouchDxe/LaurelTouchDxe.inf
!endif

[PcdsFixedAtBuild.common]
!if $(TARGET) == DEBUG
  # Stop at the first assertion; quiet logs preserve the last early fault.
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x2F
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000000
  gQcomTokenSpaceGuid.PcdMipiFrameBufferDelay|10000
!endif
  gQcomTokenSpaceGuid.PcdMipiFrameBufferWidth|720
  gQcomTokenSpaceGuid.PcdMipiFrameBufferHeight|1560

  # Simple Init
  gSimpleInitTokenSpaceGuid.PcdGuiDefaultDPI|286

  gRenegadePkgTokenSpaceGuid.PcdDeviceVendor|"Xiaomi"
  gRenegadePkgTokenSpaceGuid.PcdDeviceProduct|"Mi A3"
  gRenegadePkgTokenSpaceGuid.PcdDeviceCodeName|"laurel_sprout"

# Produce the highest video mode in Shell and UiApp
[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|0 # /8 = column
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|0 #/19 = row
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|0
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|0
