// SPDX-License-Identifier: BSD-2-Clause-Patent
// Bind the existing EDK2 USB stack only after board host preparation passes.
#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/NonDiscoverableDevice.h>
#include <Protocol/PciIo.h>
#include <Protocol/Usb2HostController.h>
#include <Protocol/UsbIo.h>
#include <Protocol/LaurelPmic.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#if LAUREL_USB_ENABLE
#define XHCI_BASE 0x04E00000U
STATIC EFI_HANDLE mNativeUsb;
STATIC BOOLEAN mNativeAttempted;

EFI_STATUS LaurelUsbNativeStop(VOID) {
  EFI_USB2_HC_PROTOCOL *Hc;
  NON_DISCOVERABLE_DEVICE *Device;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  VOID *Remaining;
  UINT32 Cap;
  EFI_STATUS Status;
  if (mNativeUsb == NULL) return EFI_SUCCESS;
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiUsb2HcProtocolGuid, (VOID **)&Hc);
  if (!EFI_ERROR(Status)) {
    // Confirm DMA is halted before a driver stop can free transfer buffers.
    Status = Hc->SetState(Hc, EfiUsbHcStateHalt);
    if (EFI_ERROR(Status)) return Status;
  } else if (Status != EFI_UNSUPPORTED && Status != EFI_NOT_FOUND) return Status;
  if (mNativeAttempted) {
    Cap = MmioRead32(XHCI_BASE) & 0xFF;
    if (Cap < 0x20 || Cap > 0x80 || (MmioRead32(XHCI_BASE + Cap + 4) & 1) == 0)
      return EFI_NOT_READY;
  }
  Status = gBS->DisconnectController(mNativeUsb, NULL, NULL);
  if (EFI_ERROR(Status)) return Status;
  // A successful aggregate disconnect must actually remove both consumers.
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiUsb2HcProtocolGuid, &Remaining);
  if (!EFI_ERROR(Status)) return EFI_ACCESS_DENIED;
  if (Status != EFI_UNSUPPORTED && Status != EFI_NOT_FOUND) return Status;
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiPciIoProtocolGuid, &Remaining);
  if (!EFI_ERROR(Status)) return EFI_ACCESS_DENIED;
  if (Status != EFI_UNSUPPORTED && Status != EFI_NOT_FOUND) return Status;
  Status = gBS->HandleProtocol(mNativeUsb, &gEdkiiNonDiscoverableDeviceProtocolGuid, (VOID **)&Device);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiDevicePathProtocolGuid, (VOID **)&Path);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->UninstallMultipleProtocolInterfaces(mNativeUsb,
    &gEdkiiNonDiscoverableDeviceProtocolGuid, Device, &gEfiDevicePathProtocolGuid, Path, NULL);
  if (EFI_ERROR(Status)) return Status;
  FreePool(Path);
  FreePool(Device); // Resources are part of this library's single allocation.
  mNativeUsb = NULL;
  mNativeAttempted = FALSE;
  return EFI_SUCCESS;
}

EFI_STATUS LaurelUsbNativeStart(VOID) {
  EFI_USB2_HC_PROTOCOL *Hc;
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0;
  UINT8 Speed, Ports, Is64;
  EFI_STATUS Status;
  if (mNativeUsb != NULL) return EFI_ALREADY_STARTED;
  if (MmioRead32(LAUREL_USB_STATE_ADDRESS) != LAUREL_USB_READY) return EFI_NOT_READY;
  Status = RegisterNonDiscoverableMmioDevice(NonDiscoverableDeviceTypeXhci,
    NonDiscoverableDeviceDmaTypeNonCoherent, NULL, &mNativeUsb,
    1, (UINTN)XHCI_BASE, (UINTN)0x8000);
  Print(L"[USB] Native xHCI registration: %r\n", Status);
  if (EFI_ERROR(Status)) return Status;
  mNativeAttempted = TRUE;
  Print(L"[USB] Connecting EDK2 xHCI/USB bus/keyboard...\n");
  Status = gBS->ConnectController(mNativeUsb, NULL, NULL, TRUE);
  Print(L"[USB] Native ConnectController: %r\n", Status);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiUsb2HcProtocolGuid, (VOID **)&Hc);
  if (EFI_ERROR(Status)) return Status;
  Status = Hc->GetCapability(Hc, &Speed, &Ports, &Is64);
  if (EFI_ERROR(Status)) return Status;
  Print(L"[USB] Native HC speed=%u ports=%u DMA64=%u\n", Speed, Ports, Is64);
  gBS->Stall(5000000); // Allow the standard hub timer to enumerate peripherals.
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &Count, &Handles);
  Print(L"[USB] Native USB I/O handles=%u (%r)\n", Count, Status);
  if (Handles != NULL) FreePool(Handles);
  Print(L"[USB] Returning to menu; test keyboard arrows/Enter.\n");
  // No peripheral is a valid host state; actual keyboard input is a hardware test.
  return EFI_SUCCESS;
}
#endif
