// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM6125 inherited USB2 host experiment; Linux Mi A3 DT/core/smb5 references.
// No PLL, PHY-tuning, secure-SMMU or cold power-domain initialization is assumed.
#include <Uefi.h>
#include <Protocol/LaurelPmic.h>
#include <Library/BaseLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#if LAUREL_USB_ENABLE
#define USB_BASE 0x04E00000U
#define USB_GCTL (USB_BASE + 0xC110)
#define USB_ID (USB_BASE + 0xC120)
#define USB_PHYCFG (USB_BASE + 0xC200)
#define USB_DCTL (USB_BASE + 0xC704)
#define USB_DSTS (USB_BASE + 0xC70C)
#define GCC_MASTER 0x0141A010U
#define GCC_SLEEP 0x0141A014U
#define GCC_UTMI 0x0141A018U
#define GCC_SYS_AXI 0x0141A080U
#define GCC_CFG_AXI 0x0141A084U
#define GCC_PHY_AHB 0x0141D008U
#define USB_GDSC 0x0141A004U
#define QUSB_POWER 0x016130B4U
STATIC LAUREL_PMIC_PROTOCOL *mUsbPmic;
STATIC UINT32 mSavedGctl, mSavedPhycfg, mSavedDctl;
STATIC BOOLEAN mUsbChanged, mOtgWasOn;

VOID LaurelUsbHostCleanup(VOID) {
  MmioWrite32(LAUREL_USB_STATE_ADDRESS, 0);
  if (mUsbChanged) {
    if (!mOtgWasOn && mUsbPmic != NULL) mUsbPmic->SetOtg(FALSE);
    MmioWrite32(USB_GCTL, mSavedGctl);
    MmioWrite32(USB_PHYCFG, mSavedPhycfg);
    MmioWrite32(USB_DCTL, mSavedDctl);
    mUsbChanged = FALSE;
  }
}

EFI_STATUS LaurelUsbHostPrepare(VOID) {
  EFI_STATUS Status;
  UINT8 Typec, Mode, Otg;
  UINT32 Master, Sleep, Utmi, SysAxi, CfgAxi, PhyAhb, Gdsc, Id, Phy, Gctl, Dctl, Cap, Params;
  UINTN I;
  MmioWrite32(LAUREL_USB_STATE_ADDRESS, 0);
  Status = gBS->LocateProtocol(&gLaurelPmicProtocolGuid, NULL, (VOID **)&mUsbPmic);
  if (EFI_ERROR(Status)) return Status;
  Status = mUsbPmic->Read(2, 0x150B, &Typec);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, 0x1544, &Mode);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, 0x1140, &Otg);
  if (EFI_ERROR(Status)) return Status;
  Print(L"[USB] PMI632 TypeC=%02x rolecfg=%02x OTG=%02x\n", Typec, Mode, Otg);
  // CC attached + debounce done + local DFP/source mode. A PC/charger attached
  // as a source must be rejected before any host/PMIC configuration write.
  if ((Typec & 0x49) != 0x49) {
    Print(L"[USB] Attach an OTG peripheral; host preparation skipped.\n");
    return EFI_ACCESS_DENIED;
  }
  Master = MmioRead32(GCC_MASTER);
  Sleep = MmioRead32(GCC_SLEEP);
  Utmi = MmioRead32(GCC_UTMI);
  SysAxi = MmioRead32(GCC_SYS_AXI);
  CfgAxi = MmioRead32(GCC_CFG_AXI);
  PhyAhb = MmioRead32(GCC_PHY_AHB);
  Gdsc = MmioRead32(USB_GDSC);
  Print(L"[USB] GCC master=%08x sleep=%08x utmi=%08x\n", Master, Sleep, Utmi);
  Print(L"[USB] AXI sys=%08x cfg=%08x PHY AHB=%08x GDSC=%08x\n", SysAxi, CfgAxi, PhyAhb, Gdsc);
  if ((Master & 0x80000001U) != 1 || (Sleep & 0x80000001U) != 1 ||
      (Utmi & 0x80000001U) != 1 || (SysAxi & 0x80000001U) != 1 ||
      (CfgAxi & 0x80000001U) != 1 || (PhyAhb & 0x80000001U) != 1 ||
      (Gdsc & 0x80000001U) != 0x80000000U) {
    Print(L"[USB] Inherited clocks are not ready; cold init still required.\n");
    return EFI_NOT_READY;
  }
  Id = MmioRead32(USB_ID);
  Phy = MmioRead32(QUSB_POWER);
  Gctl = MmioRead32(USB_GCTL);
  Dctl = MmioRead32(USB_DCTL);
  Print(L"[USB] DWC3=%08x QUSB power=%08x GCTL=%08x\n", Id, Phy, Gctl);
  if ((Id & 0xFFFF0000U) != 0x55330000U || (Phy & 1) != 0 || (Gctl & (1U << 11)) != 0)
    return EFI_NOT_READY;
  mSavedGctl = Gctl;
  mSavedPhycfg = MmioRead32(USB_PHYCFG);
  if ((mSavedPhycfg & (1U << 31)) != 0) return EFI_NOT_READY;
  mSavedDctl = Dctl;
  mOtgWasOn = (Otg & 1) != 0;
  mUsbChanged = TRUE;
  if (((Gctl >> 12) & 3) != 1 && (Dctl & (1U << 31)) != 0) {
    MmioWrite32(USB_DCTL, Dctl & ~(1U << 31));
    for (I = 0; I < 2000; I++) {
      if ((MmioRead32(USB_DSTS) & (1U << 22)) != 0) break;
      MicroSecondDelay(100);
    }
    if (I == 2000) { Status = EFI_TIMEOUT; goto Failed; }
  }
  // Live DT requires disable-clk-gating, dis_u2_susphy, dis_enblslpm.
  MmioWrite32(USB_PHYCFG, mSavedPhycfg & ~((1U << 6) | (1U << 8)));
  MmioWrite32(USB_GCTL, (Gctl & ~(3U << 12)) | (1U << 12) | 1U);
  MicroSecondDelay(1000);
  Cap = MmioRead32(USB_BASE);
  Params = MmioRead32(USB_BASE + 4);
  Print(L"[USB] xHCI cap/version=%08x params=%08x\n", Cap, Params);
  if ((Cap & 0xFF) < 0x20 || (Cap & 0xFF) > 0x80 ||
      (Cap >> 16) < 0x100 || (Cap >> 16) > 0x120 ||
      (Params >> 24) == 0 || (Params >> 24) > 16) {
    Status = EFI_DEVICE_ERROR; goto Failed;
  }
  Status = mUsbPmic->SetOtg(TRUE);
  if (EFI_ERROR(Status)) goto Failed;
  // ACPI remains hidden until mode, capabilities and PMIC readback all pass.
  MmioWrite32(LAUREL_USB_STATE_ADDRESS, LAUREL_USB_READY);
  Print(L"[USB] Host handoff prepared; Windows enumeration still unverified.\n");
  return EFI_SUCCESS;
Failed:
  LaurelUsbHostCleanup();
  return Status;
}
#endif
