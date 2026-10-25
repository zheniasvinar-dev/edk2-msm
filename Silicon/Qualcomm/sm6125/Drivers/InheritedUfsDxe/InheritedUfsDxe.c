/** @file
  Experimental SM6125 UFS handoff to the existing EDK2 UFS stack.
  PHY, power, clocks and SMMU are inherited from ABL. Cold init is not claimed.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#define UFS_BASE 0x04804000U
EFI_STATUS EFIAPI InheritedUfsEntry(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  UINT32 Version = MmioRead32(UFS_BASE + 0x08);
  UINT32 Hcs = MmioRead32(UFS_BASE + 0x30);
  UINT32 Hce = MmioRead32(UFS_BASE + 0x34);
  (VOID)ImageHandle; (VOID)SystemTable;
  DEBUG((DEBUG_ERROR, "[LAUREL] UFS inherited VER=%08x HCS=%08x HCE=%08x\n", Version, Hcs, Hce));
  if (Version < 0x100 || Version > 0x400 || !(Hce & 1) || !(Hcs & 1)) {
    DEBUG((DEBUG_ERROR, "[LAUREL] UFS handoff not ready; cold PHY initialization is not implemented\n"));
    return EFI_NOT_READY;
  }
  // EDK2 handles noncoherent DMA cache maintenance. SMMU compatibility still
  // needs a hardware test: successful registration does not prove block access.
  return RegisterNonDiscoverableMmioDevice(NonDiscoverableDeviceTypeUfs,
    NonDiscoverableDeviceDmaTypeNonCoherent, NULL, NULL, 1, (UINTN)UFS_BASE, (UINTN)0x3000);
}
