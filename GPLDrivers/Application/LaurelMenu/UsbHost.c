// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM6125 inherited USB2 host experiment; Linux Mi A3 DT/core/smb5 references.
// No PLL, PHY-tuning, secure-SMMU or cold power-domain initialization is assumed.
#include <Uefi.h>
#include <Protocol/LaurelPmic.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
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
STATIC BOOLEAN mTypecChanged;

STATIC VOID PublishUsbState(UINT32 Value) {
  MmioWrite32(LAUREL_USB_STATE_ADDRESS, Value);
  // This NVS mailbox is WB-mapped by firmware and read through an ACPI System
  // Memory region by Windows. Publish the word to PoC before the OS handoff.
  WriteBackDataCacheRange((VOID *)(UINTN)LAUREL_USB_STATE_ADDRESS, sizeof(UINT32));
  MemoryFence();
}

EFI_STATUS LaurelUsbHostCleanup(VOID) {
  EFI_STATUS Status = EFI_SUCCESS;
  PublishUsbState(0);
  if (mUsbChanged) {
    if (!mOtgWasOn && mUsbPmic != NULL) Status = mUsbPmic->SetOtg(FALSE);
    MmioWrite32(USB_GCTL, mSavedGctl);
    MmioWrite32(USB_PHYCFG, mSavedPhycfg);
    MmioWrite32(USB_DCTL, mSavedDctl);
    // A failed/ambiguous PMIC disable must remain retryable. Keep the original
    // snapshot and block another preparation; never report a completed rollback.
    if (EFI_ERROR(Status)) {
      Print(L"[USB] OTG disable unconfirmed: %r; cleanup retry required.\n", Status);
    } else mUsbChanged = FALSE;
  }
  if (!EFI_ERROR(Status) && mTypecChanged) {
    Status = mUsbPmic->SetDrp(FALSE);
    if (!EFI_ERROR(Status)) mTypecChanged = FALSE;
    else Print(L"[USB] Original Type-C role restore unconfirmed: %r\n", Status);
  }
  return Status;
}

EFI_STATUS LaurelUsbHostPrepare(VOID) {
  EFI_STATUS Status;
  UINT8 Typec, Mode, Source, Otg, State, Subtype;
  UINT32 Master, Sleep, Utmi, SysAxi, CfgAxi, PhyAhb, Gdsc, Id, Phy, Gctl, Dctl, Cap, Params;
  UINT32 Slots, Intrs, Ports, Doorbell, Runtime, OpEnd;
  UINTN I;
  // Preserve the original snapshot if a caller retries without cleanup.
  // Clearing the mailbox or snapshot here would lose rollback ownership.
  if (mUsbChanged || mTypecChanged) return EFI_ALREADY_STARTED;
  PublishUsbState(0);
  Status = gBS->LocateProtocol(&gLaurelPmicProtocolGuid, NULL, (VOID **)&mUsbPmic);
  if (EFI_ERROR(Status)) return Status;
  Status = mUsbPmic->Read(2, LAUREL_TYPEC_MISC_REG, &Typec);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_MODE_REG, &Mode);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_SOURCE_REG, &Source);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, 0x1140, &Otg);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_PMIC_SUBTYPE_REG, &Subtype);
  if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_STATE_REG, &State);
  if (EFI_ERROR(Status)) return Status;
  Print(L"[USB] PMI632 TypeC=%02x rolecfg=%02x source=%02x OTG=%02x\n", Typec, Mode, Source, Otg);
  Print(L"[USB] PMIC subtype=%02x attach-state=%02x\n", Subtype, State);
  if (Subtype != LAUREL_PMI632_SUBTYPE) return EFI_UNSUPPORTED;
  if (!LAUREL_TYPEC_SOURCE_READY(Typec, Mode, Source, State) &&
      (Mode & 0x1F) == 2 && (Typec & 1) == 0 && (Otg & 1) == 0) {
    UINT8 UsbIn, Config;
    Status = mUsbPmic->Read(2, 0x1310, &UsbIn);
    if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, 0x1153, &Config);
    if (EFI_ERROR(Status)) return Status;
    Print(L"[USB] Sink-only handoff: USBIN=%02x OTGCFG=%02x\n", UsbIn, Config);
    mTypecChanged = TRUE; // Retain ownership even if a write reply is lost.
    Status = mUsbPmic->SetDrp(TRUE);
    Print(L"[USB] DRP negotiation request: %r\n", Status);
    if (EFI_ERROR(Status)) goto Failed;
    for (I = 0; I < 40; I++) {
      MicroSecondDelay(100000);
      Status = mUsbPmic->Read(2, LAUREL_TYPEC_MISC_REG, &Typec);
      if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_MODE_REG, &Mode);
      if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_SOURCE_REG, &Source);
      if (!EFI_ERROR(Status)) Status = mUsbPmic->Read(2, LAUREL_TYPEC_STATE_REG, &State);
      if (EFI_ERROR(Status)) goto Failed;
      if (LAUREL_TYPEC_SOURCE_READY(Typec, Mode, Source, State)) break;
    }
    Print(L"[USB] After DRP: TypeC=%02x rolecfg=%02x source=%02x state=%02x\n", Typec, Mode, Source, State);
    if (!LAUREL_TYPEC_SOURCE_READY(Typec, Mode, Source, State)) {
      Print(L"[USB] Source/fault checks not ready; no VBUS enable requested.\n");
      Status = EFI_NOT_READY; goto Failed;
    }
  }
  // PMI632 state-machine attachment + local DFP/source. A PC/charger attached
  // as a source must be rejected before any host/PMIC configuration write.
  if (!LAUREL_TYPEC_SOURCE_READY(Typec, Mode, Source, State)) {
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
    Status = EFI_NOT_READY; goto Failed;
  }
  Id = MmioRead32(USB_ID);
  Phy = MmioRead32(QUSB_POWER);
  Gctl = MmioRead32(USB_GCTL);
  Dctl = MmioRead32(USB_DCTL);
  Print(L"[USB] DWC3=%08x QUSB power=%08x GCTL=%08x\n", Id, Phy, Gctl);
  if ((Id & 0xFFFF0000U) != 0x55330000U || (Phy & 1) != 0 || (Gctl & (1U << 11)) != 0)
    { Status = EFI_NOT_READY; goto Failed; }
  mSavedGctl = Gctl;
  mSavedPhycfg = MmioRead32(USB_PHYCFG);
  if ((mSavedPhycfg & (1U << 31)) != 0) { Status = EFI_NOT_READY; goto Failed; }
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
  Slots = Params & 0xFF;
  Intrs = (Params >> 8) & 0x7FF;
  Ports = Params >> 24;
  Print(L"[USB] xHCI cap/version=%08x params=%08x\n", Cap, Params);
  if ((Cap & 0xFF) < 0x20 || (Cap & 0xFF) > 0x80 ||
      (Cap >> 16) < 0x100 || (Cap >> 16) > 0x120 ||
      Ports == 0 || Ports > 16 || Slots == 0 || Intrs == 0) {
    Status = EFI_DEVICE_ERROR; goto Failed;
  }
  // Check that every advertised operational/doorbell/interrupter register fits
  // the exact 0x8000 ACPI xHCI aperture before exposing it to Windows.
  Doorbell = MmioRead32(USB_BASE + 0x14) & ~3U;
  Runtime = MmioRead32(USB_BASE + 0x18) & ~0x1FU;
  OpEnd = (Cap & 0xFF) + 0x400 + Ports * 0x10;
  if (Doorbell < OpEnd || Runtime < OpEnd ||
      Doorbell > 0x8000U - (Slots + 1) * 4 ||
      Intrs > (0x8000U - 0x20) / 0x20 ||
      Runtime > 0x8000U - 0x20 - Intrs * 0x20 ||
      (Doorbell < Runtime + 0x20 + Intrs * 0x20 &&
       Runtime < Doorbell + (Slots + 1) * 4)) {
    Status = EFI_DEVICE_ERROR; goto Failed;
  }
  Status = mUsbPmic->SetOtg(TRUE);
  if (EFI_ERROR(Status)) goto Failed;
  // ACPI remains hidden until mode, capabilities and PMIC readback all pass.
  PublishUsbState(LAUREL_USB_READY);
  Print(L"[USB] Host handoff prepared; Windows enumeration still unverified.\n");
  return EFI_SUCCESS;
Failed:
  {
    EFI_STATUS Cleanup = LaurelUsbHostCleanup();
    if (EFI_ERROR(Cleanup)) return Cleanup;
  }
  return Status;
}
#endif
