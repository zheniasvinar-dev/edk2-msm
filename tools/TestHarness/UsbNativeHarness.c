// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual EDK2 ABI and native USB lifecycle source; driver services simulated.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/NonDiscoverableDevice.h>
#include <Protocol/PciIo.h>
#include <Protocol/Usb2HostController.h>
#include <Protocol/UsbIo.h>
#include <Protocol/LaurelPmic.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/IoLib.h>
#include <Library/UefiLib.h>
EFI_GUID gEfiUsb2HcProtocolGuid={.Data1=1},gEfiPciIoProtocolGuid={.Data1=2};
EFI_GUID gEdkiiNonDiscoverableDeviceProtocolGuid={.Data1=3},gEfiDevicePathProtocolGuid={.Data1=4};
EFI_GUID gEfiUsbIoProtocolGuid={.Data1=5},gEfiSimpleTextInProtocolGuid={.Data1=6};
static EFI_USB2_HC_PROTOCOL Hc;
static NON_DISCOVERABLE_DEVICE *Device;
static EFI_DEVICE_PATH_PROTOCOL *Path;
static BOOLEAN Pci,Bound,Halted,Prepared;
static unsigned ConnectMode,FailRegister,FailHalt,FailDisconnect,KeepPci,FailUninstall;
static unsigned BadHalt,FailCapability,Frees,Connects,Cases,Halts;
static unsigned FailState,StateFault,NoRun,PortReads;
static EFI_STATUS EFIAPI Handle(EFI_HANDLE Controller,EFI_GUID *Guid,VOID **Out) {
  assert(Controller==(VOID *)0x6125);
  switch(Guid->Data1) {
    case 1:if(!Bound)return EFI_UNSUPPORTED;*Out=&Hc;break;
    case 2:if(!Pci)return EFI_UNSUPPORTED;*Out=&Pci;break;
    case 3:*Out=Device;break;
    case 4:*Out=Path;break;
    default:assert(0);
  }
  return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI SetState(EFI_USB2_HC_PROTOCOL *This,EFI_USB_HC_STATE State) {
  assert(This==&Hc && State==EfiUsbHcStateHalt);Halts++;
  if(FailHalt)return EFI_DEVICE_ERROR;
  Halted=!BadHalt;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI GetState(EFI_USB2_HC_PROTOCOL *This,EFI_USB_HC_STATE *State) {
  assert(This==&Hc);*State=Halted?EfiUsbHcStateHalt:EfiUsbHcStateOperational;
  return FailState?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI PortStatus(EFI_USB2_HC_PROTOCOL *This,UINT8 Port,EFI_USB_PORT_STATUS *Status) {
  assert(This==&Hc && Port<2);PortReads++;Status->PortStatus=USB_PORT_STAT_POWER;
  Status->PortChangeStatus=0;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Capability(EFI_USB2_HC_PROTOCOL *This,UINT8 *Speed,UINT8 *Ports,UINT8 *Is64) {
  assert(This==&Hc);*Speed=2;*Ports=2;*Is64=0;
  return FailCapability?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Connect(EFI_HANDLE Controller,EFI_HANDLE *Driver,EFI_DEVICE_PATH_PROTOCOL *Remaining,BOOLEAN Recursive) {
  assert(Controller==(VOID *)0x6125 && !Driver && !Remaining && Recursive);
  Connects++;Pci=TRUE;Bound=ConnectMode!=2;Halted=ConnectMode!=0;
  return ConnectMode==1?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Disconnect(EFI_HANDLE Controller,EFI_HANDLE Driver,EFI_HANDLE Child) {
  assert(Controller==(VOID *)0x6125 && !Driver && !Child && Halted);
  if(FailDisconnect)return EFI_ACCESS_DENIED;
  Bound=FALSE;Pci=KeepPci;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Uninstall(EFI_HANDLE Controller,...) {
  assert(Controller==(VOID *)0x6125 && !Pci && !Bound && Halted);
  return FailUninstall?EFI_ACCESS_DENIED:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Locate(EFI_LOCATE_SEARCH_TYPE Search,EFI_GUID *Guid,VOID *Key,UINTN *Count,EFI_HANDLE **Handles) {
  assert(Search==ByProtocol && Guid->Data1==5 && !Key);
  *Count=0;*Handles=NULL;return EFI_NOT_FOUND;
}
static EFI_STATUS EFIAPI Stall(UINTN Us) {assert(Us==5000000);return EFI_SUCCESS;}
static EFI_BOOT_SERVICES Services={.HandleProtocol=Handle,.ConnectController=Connect,
  .DisconnectController=Disconnect,.UninstallMultipleProtocolInterfaces=Uninstall,
  .LocateHandleBuffer=Locate,.Stall=Stall};
EFI_BOOT_SERVICES *gBS=&Services;
EFI_STATUS EFIAPI RegisterNonDiscoverableMmioDevice(NON_DISCOVERABLE_DEVICE_TYPE Type,
  NON_DISCOVERABLE_DEVICE_DMA_TYPE Dma,NON_DISCOVERABLE_DEVICE_INIT Init,EFI_HANDLE *Controller,UINTN Count,...) {
  assert(Type==NonDiscoverableDeviceTypeXhci && Dma==NonDiscoverableDeviceDmaTypeNonCoherent && !Init && Count==1);
  VA_LIST Args;VA_START(Args,Count);
  assert(VA_ARG(Args,UINTN)==0x04E00000 && VA_ARG(Args,UINTN)==0x8000);VA_END(Args);
  if(FailRegister)return EFI_OUT_OF_RESOURCES;
  Device=calloc(1,sizeof(*Device));Path=calloc(1,sizeof(*Path));assert(Device && Path);
  *Controller=(VOID *)0x6125;return EFI_SUCCESS;
}
UINT32 EFIAPI MmioRead32(UINTN Address) {
  if(Address==LAUREL_USB_STATE_ADDRESS)return Prepared?LAUREL_USB_READY:0;
  if(Address==0x04E00000)return 0x01100020;
  if(Address==0x04E00004)return 0x02000340;
  if(Address==0x04E00020)return Halted || NoRun?0:1;
  if(Address==0x04E00024)return (Halted?1:0)|StateFault;
  assert(Address==0x04E00420 || Address==0x04E00430);return 0x200;
}
VOID EFIAPI FreePool(VOID *Buffer) {assert(Buffer==Device || Buffer==Path);free(Buffer);Frees++;}
UINTN EFIAPI Print(CONST CHAR16 *Format,...) {(void)Format;return 0;}
#include "../../GPLDrivers/Application/LaurelMenu/UsbNative.c"
static void ResetState(void) {
  assert(!mNativeUsb);Prepared=TRUE;Pci=Bound=FALSE;Halted=TRUE;
  ConnectMode=FailRegister=FailHalt=FailDisconnect=KeepPci=FailUninstall=BadHalt=FailCapability=0;
  Frees=Connects=Halts=0;Hc.SetState=SetState;Hc.GetCapability=Capability;
  Hc.GetState=GetState;Hc.GetRootHubPortStatus=PortStatus;
  FailState=StateFault=NoRun=PortReads=0;
}
int main(void) {
  ResetState();Prepared=FALSE;assert(LaurelUsbNativeStart()==EFI_NOT_READY && !Connects);Cases++;
  ResetState();FailRegister=1;assert(LaurelUsbNativeStart()==EFI_OUT_OF_RESOURCES && !mNativeUsb);Cases++;
  ResetState();assert(LaurelUsbNativeStart()==EFI_SUCCESS && Bound && Pci);
  assert(LaurelUsbNativeStart()==EFI_ALREADY_STARTED && Connects==1);
  assert(LaurelUsbNativeReport()==EFI_SUCCESS && PortReads==2);
  assert(LaurelUsbNativeStop()==EFI_SUCCESS && !mNativeUsb && Frees==2 && Halts==1);Cases++;
  for(unsigned F=1;F<=2;F++) {
    ResetState();ConnectMode=F;
    assert(EFI_ERROR(LaurelUsbNativeStart()) && mNativeUsb);
    assert(LaurelUsbNativeStop()==EFI_SUCCESS && !mNativeUsb && Frees==2);Cases++;
  }
  ResetState();FailCapability=1;
  assert(LaurelUsbNativeStart()==EFI_DEVICE_ERROR);
  assert(LaurelUsbNativeStop()==EFI_SUCCESS && Frees==2);Cases++;
  for(unsigned F=0;F<5;F++) {
    ResetState();assert(LaurelUsbNativeStart()==EFI_SUCCESS);
    switch(F) {case 0:FailHalt=1;break;case 1:BadHalt=1;break;case 2:FailDisconnect=1;break;
      case 3:KeepPci=1;break;case 4:FailUninstall=1;break;}
    assert(EFI_ERROR(LaurelUsbNativeStop()) && mNativeUsb && !Frees);
    assert(LaurelUsbNativeStart()==EFI_ALREADY_STARTED);
    FailHalt=BadHalt=FailDisconnect=KeepPci=FailUninstall=0;Halted=TRUE;
    assert(LaurelUsbNativeStop()==EFI_SUCCESS && !mNativeUsb && Frees==2);Cases++;
  }
  for(unsigned F=0;F<6;F++) {
    ResetState();
    switch(F) {case 0:FailState=1;break;case 1:NoRun=1;break;
      case 2:StateFault=1;break;case 3:StateFault=4;break;
      case 4:StateFault=1U<<11;break;case 5:StateFault=1U<<12;break;}
    assert(LaurelUsbNativeStart()==EFI_DEVICE_ERROR && mNativeUsb);
    assert(LaurelUsbNativeReport()==EFI_DEVICE_ERROR);
    assert(LaurelUsbNativeStop()==EFI_SUCCESS && Frees==2);Cases++;
  }
  ResetState();assert(LaurelUsbNativeReport()==EFI_NOT_READY);
  assert(LaurelUsbNativeStop()==EFI_SUCCESS);
  printf("[LAUREL NATIVE HARNESS PASS] cases=%u EFI_STATUS=%zu\n",Cases,sizeof(EFI_STATUS));
  return 0;
}
