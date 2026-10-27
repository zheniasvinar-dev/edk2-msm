// SPDX-License-Identifier: BSD-2-Clause-Patent
// Execute the production handoff with real UEFI types and simulated registers.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <LaurelUfsHandoff.h>
static UINT32 Version,Hcs,Hce,Mailbox;
static unsigned Clean,Fences,Registers,Closed;
static EFI_STATUS EventResult,RegisterResult;
static EFI_EVENT_NOTIFY Notify;
EFI_GUID gEfiEventExitBootServicesGuid={.Data1=0x6125};
static EFI_STATUS EFIAPI Create(UINT32 Type,EFI_TPL Tpl,EFI_EVENT_NOTIFY Callback,
  CONST VOID *Context,CONST EFI_GUID *Group,EFI_EVENT *Event) {
  assert(Type==EVT_NOTIFY_SIGNAL && Tpl==TPL_NOTIFY && !Context);
  assert(Group==&gEfiEventExitBootServicesGuid && Mailbox==0 && Clean==Fences);
  if(EFI_ERROR(EventResult))return EventResult;
  Notify=Callback;*Event=(VOID *)0x1234;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Close(EFI_EVENT Event) {
  assert(Event==(VOID *)0x1234);Closed++;Notify=NULL;return EFI_SUCCESS;
}
static EFI_BOOT_SERVICES Services={.CreateEventEx=Create,.CloseEvent=Close};
EFI_BOOT_SERVICES *gBS=&Services;
UINT32 EFIAPI MmioRead32(UINTN Address) {
  switch(Address){case 0x04804008:return Version;case 0x04804030:return Hcs;
    case 0x04804034:return Hce;default:assert(0);return 0;}
}
UINT32 EFIAPI MmioWrite32(UINTN Address,UINT32 Value) {
  assert(Address==LAUREL_UFS_STATE_ADDRESS);Mailbox=Value;return Value;
}
VOID *EFIAPI WriteBackDataCacheRange(VOID *Address,UINTN Size) {
  assert((UINTN)Address==LAUREL_UFS_STATE_ADDRESS && Size==4);Clean++;return Address;
}
VOID EFIAPI MemoryFence(VOID){assert(Clean>Fences);Fences++;}
EFI_STATUS EFIAPI RegisterNonDiscoverableMmioDevice(NON_DISCOVERABLE_DEVICE_TYPE Type,
  NON_DISCOVERABLE_DEVICE_DMA_TYPE Dma,NON_DISCOVERABLE_DEVICE_INIT Init,
  EFI_HANDLE *Handle,UINTN Count,...) {
  VA_LIST Args;
  assert(Type==NonDiscoverableDeviceTypeUfs && Dma==NonDiscoverableDeviceDmaTypeNonCoherent);
  assert(!Init && !Handle && Count==1 && Notify && !Mailbox);
  VA_START(Args,Count);assert(VA_ARG(Args,UINTN)==0x04804000);
  assert(VA_ARG(Args,UINTN)==0x3000);VA_END(Args);Registers++;return RegisterResult;
}
#include "../../Silicon/Qualcomm/sm6125/Drivers/InheritedUfsDxe/InheritedUfsDxe.c"
static void Reset(void) {
  Version=0x210;Hcs=Hce=1;Mailbox=LAUREL_UFS_READY;
  Clean=Fences=Registers=Closed=0;Notify=NULL;EventResult=RegisterResult=EFI_SUCCESS;
}
int main(void) {
  unsigned Cases=0;
  for(unsigned I=0;I<6;I++) {
    Reset();switch(I){case 0:Version=0;break;case 1:Version=MAX_UINT32;break;
      case 2:Hcs=0;break;case 3:Hce=0;break;case 4:Hcs=MAX_UINT32;break;case 5:Hce=MAX_UINT32;break;}
    assert(InheritedUfsEntry(NULL,NULL)==EFI_NOT_READY && !Mailbox && !Registers && !Notify);Cases++;
  }
  Reset();EventResult=EFI_OUT_OF_RESOURCES;
  assert(InheritedUfsEntry(NULL,NULL)==EventResult && !Registers && !Mailbox);Cases++;
  Reset();RegisterResult=EFI_OUT_OF_RESOURCES;
  assert(InheritedUfsEntry(NULL,NULL)==RegisterResult && Closed==1 && !Notify && !Mailbox);Cases++;
  for(unsigned I=0;I<5;I++) {
    Reset();assert(InheritedUfsEntry(NULL,NULL)==EFI_SUCCESS && Notify && !Mailbox);
    switch(I){case 1:Hcs=0;break;case 2:Hce=0;break;case 3:Hcs=MAX_UINT32;break;case 4:Hce=MAX_UINT32;break;}
    Notify((VOID *)0x1234,NULL);
    assert(Mailbox==(I==0?LAUREL_UFS_READY:0) && Clean==Fences && Registers==1);Cases++;
  }
  printf("[LAUREL UFS HANDOFF HARNESS PASS] cases=%u\n",Cases);return 0;
}
