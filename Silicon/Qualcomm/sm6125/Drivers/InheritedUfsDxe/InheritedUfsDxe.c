/** @file
  Experimental SM6125 UFS handoff to the existing EDK2 UFS stack.
  PHY, power, clocks and SMMU are inherited from ABL. Cold init is not claimed.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#if LAUREL_NATIVE_UFS_ENABLE
#include <Guid/EventGroup.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/BaseLib.h>
#include <LaurelUfsHandoff.h>
#endif
#define UFS_BASE 0x04804000U
#if LAUREL_NATIVE_UFS_ENABLE
STATIC EFI_EVENT mUfsExitEvent;
STATIC VOID PublishUfsState(UINT32 State) {
  MmioWrite32(LAUREL_UFS_STATE_ADDRESS, State);
  WriteBackDataCacheRange((VOID *)(UINTN)LAUREL_UFS_STATE_ADDRESS, sizeof(State));
  MemoryFence();
}
STATIC VOID EFIAPI UfsExitBootServices(EFI_EVENT Event, VOID *Context) {
  UINT32 Hcs = MmioRead32(UFS_BASE + 0x30);
  UINT32 Hce = MmioRead32(UFS_BASE + 0x34);
  (VOID)Event; (VOID)Context;
  // Publication only: no commands, reset, PHY, clock or disk writes here.
  // This confirms inherited presence/enable, not Windows DMA compatibility.
  PublishUfsState(Hcs != MAX_UINT32 && Hce != MAX_UINT32 &&
    (Hcs & 1) != 0 && (Hce & 1) != 0 ? LAUREL_UFS_READY : 0);
}
#endif
EFI_STATUS EFIAPI InheritedUfsEntry(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_STATUS Status;
  UINT32 Version = MmioRead32(UFS_BASE + 0x08);
  UINT32 Hcs = MmioRead32(UFS_BASE + 0x30);
  UINT32 Hce = MmioRead32(UFS_BASE + 0x34);
  (VOID)ImageHandle; (VOID)SystemTable;
#if LAUREL_NATIVE_UFS_ENABLE
  PublishUfsState(0); // Reject stale readiness after a warm boot.
#endif
  DEBUG((DEBUG_ERROR, "[LAUREL] UFS inherited VER=%08x HCS=%08x HCE=%08x\n", Version, Hcs, Hce));
  if (Version < 0x100 || Version > 0x400 || Hcs == MAX_UINT32 || Hce == MAX_UINT32 ||
      !(Hce & 1) || !(Hcs & 1)) {
    DEBUG((DEBUG_ERROR, "[LAUREL] UFS handoff not ready; cold PHY initialization is not implemented\n"));
    return EFI_NOT_READY;
  }
#if LAUREL_NATIVE_UFS_ENABLE
  Status = gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, UfsExitBootServices,
    NULL, &gEfiEventExitBootServicesGuid, &mUfsExitEvent);
  if (EFI_ERROR(Status)) return Status;
#endif
  // EDK2 handles noncoherent DMA cache maintenance. SMMU compatibility still
  // needs a hardware test: successful registration does not prove block access.
  Status = RegisterNonDiscoverableMmioDevice(NonDiscoverableDeviceTypeUfs,
    NonDiscoverableDeviceDmaTypeNonCoherent, NULL, NULL, 1, (UINTN)UFS_BASE, (UINTN)0x3000);
#if LAUREL_NATIVE_UFS_ENABLE
  if (EFI_ERROR(Status)) { gBS->CloseEvent(mUfsExitEvent); mUfsExitEvent = NULL; }
#endif
  return Status;
}
