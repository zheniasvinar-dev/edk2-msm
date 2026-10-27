// SPDX-License-Identifier: BSD-2-Clause-Patent
// Bind the existing EDK2 USB stack only after board host preparation passes.
#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/NonDiscoverableDevice.h>
#include <Protocol/PciIo.h>
#include <Protocol/Usb2HostController.h>
#include <Protocol/UsbIo.h>
#include <Protocol/SimpleTextIn.h>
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

// Protocol installation alone does not prove that XhciDxe started its schedule.
// Its upstream Start path does not propagate every reset/run failure.
STATIC EFI_STATUS NativeRunning(EFI_USB2_HC_PROTOCOL *Hc) {
  EFI_USB_HC_STATE State;
  EFI_STATUS Status;
  UINT32 Cap, Command, UsbStatus;
  Status = Hc->GetState(Hc, &State);
  if (EFI_ERROR(Status)) return Status;
  Cap = MmioRead32(XHCI_BASE) & 0xFF;
  if (Cap < 0x20 || Cap > 0x80) return EFI_DEVICE_ERROR;
  Command = MmioRead32(XHCI_BASE + Cap);
  UsbStatus = MmioRead32(XHCI_BASE + Cap + 4);
  Print(L"[USB] HC state=%u USBCMD=%08x USBSTS=%08x\n", State, Command, UsbStatus);
  // Run/Stop=1; HCHalted, HostSystemError, ControllerNotReady and
  // HostControllerError must all be clear. Do not clear evidence here.
  if (State != EfiUsbHcStateOperational || (Command & 3) != 1 ||
      (UsbStatus & ((1U << 12) | (1U << 11) | (1U << 2) | 1)) != 0)
    return EFI_DEVICE_ERROR;
  return EFI_SUCCESS;
}

EFI_STATUS LaurelUsbNativeReport(VOID) {
  EFI_USB2_HC_PROTOCOL *Hc;
  EFI_USB_IO_PROTOCOL *Io;
  EFI_USB_DEVICE_DESCRIPTOR Device;
  EFI_USB_INTERFACE_DESCRIPTOR Interface;
  EFI_USB_ENDPOINT_DESCRIPTOR Endpoint;
  EFI_USB_PORT_STATUS Port;
  EFI_HANDLE *Handles = NULL;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input;
  EFI_STATUS Status, Running, DeviceStatus, InterfaceStatus;
  EFI_TPL OldTpl;
  UINT8 Speed, Ports, Is64;
  UINT32 Cap, RawPorts;
  UINTN Count = 0, I, EndpointIndex, Keyboards = 0;
  if (mNativeUsb == NULL || MmioRead32(LAUREL_USB_STATE_ADDRESS) != LAUREL_USB_READY)
    return EFI_NOT_READY;
  Status = gBS->HandleProtocol(mNativeUsb, &gEfiUsb2HcProtocolGuid, (VOID **)&Hc);
  Print(L"[USB] HC protocol: %r\n", Status);
  if (EFI_ERROR(Status)) return Status;
  Running = NativeRunning(Hc);
  Status = Hc->GetCapability(Hc, &Speed, &Ports, &Is64);
  if (EFI_ERROR(Status)) return Status;
  Cap = MmioRead32(XHCI_BASE) & 0xFF;
  RawPorts = MmioRead32(XHCI_BASE + 4) >> 24;
  if (Cap < 0x20 || Cap > 0x80 || Ports == 0 || Ports > 16 || Ports != RawPorts)
    return EFI_DEVICE_ERROR;
  for (I = 0; I < Ports; I++) {
    Status = Hc->GetRootHubPortStatus(Hc, (UINT8)I, &Port);
    if (EFI_ERROR(Status)) Print(L"[USB] Port %u: %r\n", I + 1, Status);
    else Print(L"[USB] Port %u stat=%04x change=%04x PORTSC=%08x\n",
      I + 1, Port.PortStatus, Port.PortChangeStatus,
      MmioRead32(XHCI_BASE + Cap + 0x400 + I * 0x10));
  }
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &Count, &Handles);
  Print(L"[USB] USB I/O total=%u (%r)\n", Count, Status);
  if (!EFI_ERROR(Status)) for (I = 0; I < Count && I < 16; I++) {
    OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
    Status = gBS->HandleProtocol(Handles[I], &gEfiUsbIoProtocolGuid, (VOID **)&Io);
    if (EFI_ERROR(Status)) { gBS->RestoreTPL(OldTpl); continue; }
    DeviceStatus = Io->UsbGetDeviceDescriptor(Io, &Device);
    InterfaceStatus = Io->UsbGetInterfaceDescriptor(Io, &Interface);
    Status = gBS->HandleProtocol(Handles[I], &gEfiSimpleTextInProtocolGuid, (VOID **)&Input);
    gBS->RestoreTPL(OldTpl);
    if (EFI_ERROR(DeviceStatus) || EFI_ERROR(InterfaceStatus)) {
      Print(L"[USB] Device %u descriptor=%r interface=%r\n", I, DeviceStatus, InterfaceStatus);
      continue;
    }
    if (!EFI_ERROR(Status)) Keyboards++;
    Print(L"[USB] %04x:%04x IF%u class=%02x/%02x/%02x keyboard=%a\n",
      Device.IdVendor, Device.IdProduct, Interface.InterfaceNumber,
      Interface.InterfaceClass, Interface.InterfaceSubClass, Interface.InterfaceProtocol,
      EFI_ERROR(Status) ? "NO" : "YES");
    Print(L"[USB] Device class=%02x/%02x/%02x EP0=%u endpoints=%u\n",
      Device.DeviceClass, Device.DeviceSubClass, Device.DeviceProtocol,
      Device.MaxPacketSize0, Interface.NumEndpoints);
    for (EndpointIndex = 0; EndpointIndex < Interface.NumEndpoints && EndpointIndex < 8; EndpointIndex++) {
      OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
      Status = gBS->HandleProtocol(Handles[I], &gEfiUsbIoProtocolGuid, (VOID **)&Io);
      if (!EFI_ERROR(Status)) Status = Io->UsbGetEndpointDescriptor(Io, (UINT8)EndpointIndex, &Endpoint);
      gBS->RestoreTPL(OldTpl);
      if (EFI_ERROR(Status)) break;
      Print(L"[USB] EP=%02x type=%u packet=%u interval=%u\n", Endpoint.EndpointAddress,
        Endpoint.Attributes & 3, Endpoint.MaxPacketSize, Endpoint.Interval);
    }
  }
  if (Handles != NULL) FreePool(Handles);
  Print(L"[USB] USB keyboard protocols (first 16 interfaces)=%u\n", Keyboards);
  return Running;
}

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
  Status = NativeRunning(Hc);
  if (EFI_ERROR(Status)) return Status;
  gBS->Stall(5000000); // Allow the standard hub timer to enumerate peripherals.
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiUsbIoProtocolGuid, NULL, &Count, &Handles);
  Print(L"[USB] Native USB I/O handles=%u (%r)\n", Count, Status);
  if (Handles != NULL) FreePool(Handles);
  Print(L"[USB] Returning to menu; test keyboard arrows/Enter.\n");
  // No peripheral is a valid host state; actual keyboard input is a hardware test.
  return EFI_SUCCESS;
}
#endif
