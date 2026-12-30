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
extern EFI_STATUS LaurelUsbNativeStop(VOID);
#define USB_BASE 0x04E00000U
#define USB_GSBUSCFG0 (USB_BASE + 0xC100)
#define USB_GSBUSCFG1 (USB_BASE + 0xC104)
#define USB_GSBUSCFG0_SM6125 0x2222000EU
#define USB_GSBUSCFG1_SM6125 0x00001700U
#define USB_GCTL (USB_BASE + 0xC110)
#define USB_GUCTL1 (USB_BASE + 0xC11C)
#define USB_GUCTL (USB_BASE + 0xC12C)
#define USB_GUCTL2 (USB_BASE + 0xC19C)
#define USB_GUCTL1_SM6125_HOST 0x850C1802U
#define USB_GUCTL_REFCLK_MASK 0xFFC00000U
#define USB_GUCTL_HOST_SM6125 0x0D00C000U
#define USB_GUCTL2_RST_ACTBITLATER 0x00004000U
#define USB_ID (USB_BASE + 0xC120)
#define USB_PHYCFG (USB_BASE + 0xC200)
#define USB_PHYCFG_CLEAR_MASK ((1U << 3) | (1U << 6) | (1U << 8) | (0xFU << 10))
#define USB_PHYCFG_TRDTIM_8BIT (9U << 10)
#define USB_PIPECTL (USB_BASE + 0xC2C0)
#define USB_PIPECTL_SM6125_HOST 0x030E0000U
#define USB_GFLADJ (USB_BASE + 0xC630)
#define USB_GFLADJ_SM6125 0x8C80C8A0U
#define USB_DCTL (USB_BASE + 0xC704)
#define USB_DSTS (USB_BASE + 0xC70C)
#define GCC_MASTER 0x0141A010U
#define GCC_SLEEP 0x0141A014U
#define GCC_UTMI 0x0141A018U
#define GCC_SYS_AXI 0x0141A080U
#define GCC_CFG_AXI 0x0141A084U
#define GCC_PHY_AHB 0x0141D008U
#define GCC_MASTER_CMD 0x0141A01CU
#define GCC_MASTER_CFG 0x0141A020U
#define USB_GDSC 0x0141A004U
#define GCC_QUSB2PHY_BCR 0x0141C000U
#define QUSB_BASE 0x01613000U
#define QUSB_PLL_STATUS (QUSB_BASE + 0x38U)
#define QUSB_POWER (QUSB_BASE + 0xB4U)
#define QSCRATCH_GENERAL (USB_BASE + 0xF8808)
#define HS_CLOCK_MASK 0x109U
STATIC LAUREL_PMIC_PROTOCOL *mUsbPmic;
STATIC UINT32 mSavedGsbuscfg0, mSavedGsbuscfg1, mSavedGctl, mSavedGuctl, mSavedGuctl1, mSavedGuctl2, mSavedGfladj, mSavedPhycfg, mSavedPipectl, mSavedDctl;
STATIC BOOLEAN mUsbChanged, mOtgWasOn;
STATIC BOOLEAN mTypecChanged;
STATIC UINT32 mClockChanges, mSavedPhyEnable, mSavedMasterEnable, mSavedRootEnable;
STATIC UINT32 mSavedHsClock;
STATIC BOOLEAN mHsClockChanged, mQusbWoke;

STATIC EFI_STATUS WriteHsBits(UINT32 Mask, UINT32 Bits) {
  UINT32 Value = MmioRead32(QSCRATCH_GENERAL);
  if (Value == MAX_UINT32) return EFI_DEVICE_ERROR;
  MmioWrite32(QSCRATCH_GENERAL, (Value & ~Mask) | Bits);
  return (MmioRead32(QSCRATCH_GENERAL) & Mask) == Bits ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC EFI_STATUS SwitchHsClock(UINT32 Bits) {
  EFI_STATUS Status;
  // Exact Mi A3 dwc3-msm.c POST_RESET sequence for maximum-speed=high-speed:
  // gate PIPE, select UTMI + software PHY status, then ungate. Preserve every
  // other QSCRATCH bit. No SuperSpeed PHY/PLL initialization is attempted.
  Status = WriteHsBits(0x100, 0x100);
  if (EFI_ERROR(Status)) return Status;
  MicroSecondDelay(3);
  Status = WriteHsBits(9, Bits & 9);
  if (EFI_ERROR(Status)) return Status;
  MicroSecondDelay(3);
  return WriteHsBits(0x100, Bits & 0x100);
}

STATIC EFI_STATUS WakeQusb2Phy(VOID) {
  // Exact Mi A3 (SM6125) phy-msm-qusb.c + device-live.dts qcom,qusb-phy-init-seq:
  // When booted without a PC cable, ABL leaves QUSB2PHY_PORT_POWERDOWN bit 0 set
  // (0x23 = CLAMP_N_EN | FREEZIO_N | POWER_DOWN). Reset, tune, clear POWER_DOWN,
  // and verify QUSB2PHY_PLL_STATUS bit 5 (QUSB2PHY_PLL_LOCK = 0x20).
  STATIC CONST UINT8 InitSeq[][2] = {
    {0x80, 0xc8}, {0x84, 0x33}, {0x88, 0x83}, {0x8c, 0xc7},
    {0x08, 0x30}, {0x0c, 0x79}, {0x10, 0x21}, {0x9c, 0x14},
    {0x04, 0x80}, {0x1c, 0x9f}, {0x18, 0x00}
  };
  UINTN I;
  UINT32 Pll = 0;
  MmioWrite32(GCC_QUSB2PHY_BCR, 1U);
  MemoryFence();
  MicroSecondDelay(150);
  MmioWrite32(GCC_QUSB2PHY_BCR, 0U);
  MemoryFence();
  MicroSecondDelay(150);
  MmioWrite32(QUSB_POWER, 0x23U);
  MemoryFence();
  for (I = 0; I < ARRAY_SIZE(InitSeq); I++) {
    MmioWrite32(QUSB_BASE + InitSeq[I][0], InitSeq[I][1]);
  }
  MemoryFence();
  MmioWrite32(QUSB_POWER, 0x22U);
  MemoryFence();
  for (I = 0; I < 25; I++) {
    MicroSecondDelay(20);
    Pll = MmioRead32(QUSB_PLL_STATUS);
    if ((Pll & 0x20U) != 0) break;
  }
  Print(L"[USB] QUSB2 cold wake: power=%08x pll=%08x\n",
        MmioRead32(QUSB_POWER), Pll);
  if ((Pll & 0x20U) == 0) {
    MmioWrite32(QUSB_POWER, 0x23U);
    MemoryFence();
    return EFI_NOT_READY;
  }
  mQusbWoke = TRUE;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS PrepareHsClock(VOID) {
  UINT32 Value = MmioRead32(QSCRATCH_GENERAL);
  EFI_STATUS Status;
  Print(L"[USB] HS-only QSCRATCH before=%08x\n", Value);
  if (Value == MAX_UINT32) return EFI_NOT_READY;
  if ((Value & HS_CLOCK_MASK) == 9) return EFI_SUCCESS;
  mSavedHsClock = Value & HS_CLOCK_MASK;
  mHsClockChanged = TRUE;
  Status = SwitchHsClock(9);
  Print(L"[USB] HS-only QSCRATCH after=%08x (%r)\n", MmioRead32(QSCRATCH_GENERAL), Status);
  return Status;
}

STATIC EFI_STATUS RestoreClockBit(UINTN Address, UINT32 Mask, UINT32 Saved) {
  UINT32 Value = MmioRead32(Address);
  // Restore only the owned control bit, never replay read-only status fields.
  MmioWrite32(Address, (Value & ~Mask) | Saved);
  return (MmioRead32(Address) & Mask) == Saved ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC EFI_STATUS RestoreUsbClocks(VOID) {
  EFI_STATUS Status;
  if ((mClockChanges & 4) != 0) {
    Status = RestoreClockBit(GCC_MASTER, 1, mSavedMasterEnable);
    if (EFI_ERROR(Status)) return Status;
    mClockChanges &= ~4U;
  }
  if ((mClockChanges & 2) != 0) {
    Status = RestoreClockBit(GCC_MASTER_CMD, 2, mSavedRootEnable);
    if (EFI_ERROR(Status)) return Status;
    mClockChanges &= ~2U;
  }
  if ((mClockChanges & 1) != 0) {
    Status = RestoreClockBit(GCC_PHY_AHB, 1, mSavedPhyEnable);
    if (EFI_ERROR(Status)) return Status;
    mClockChanges &= ~1U;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS PrepareUsbClocks(UINT32 Master, UINT32 PhyAhb) {
  UINT32 Command, Config, Parent, Value;
  UINTN I;
  EFI_STATUS Status;
  if ((Master & 0x80000001U) == 1 && (PhyAhb & 0x80000001U) == 1)
    return EFI_SUCCESS;
  Command = MmioRead32(GCC_MASTER_CMD);
  Config = MmioRead32(GCC_MASTER_CFG);
  Print(L"[USB] Master RCGR cmd=%08x cfg=%08x\n", Command, Config);
  Parent = (Config >> 8) & 7;
  // Only force the existing known parent. No PLL, mux, divider, voltage,
  // frequency or CFG/UPDATE writes: clk-rcg2.c CMD_ROOT_EN is bit1.
  if ((Command & 0xF1) != 0 || Parent > 2 || (Config & 0x3000) != 0 ||
      Master == MAX_UINT32 || PhyAhb == MAX_UINT32) return EFI_NOT_READY;
  mSavedPhyEnable = PhyAhb & 1;
  mSavedMasterEnable = Master & 1;
  mSavedRootEnable = Command & 2;
  if ((PhyAhb & 1) == 0) {
    mClockChanges |= 1;
    Status = RestoreClockBit(GCC_PHY_AHB, 1, 1);
    if (EFI_ERROR(Status)) return Status;
  }
  for (I = 0; I < 500; I++) {
    if ((MmioRead32(GCC_PHY_AHB) & 0x80000001U) == 1) break;
    MicroSecondDelay(1);
  }
  if (I == 500) return EFI_TIMEOUT;
  if ((Master & 0x80000001U) != 1) {
    if ((Command & 2) == 0) {
      mClockChanges |= 2;
      Status = RestoreClockBit(GCC_MASTER_CMD, 2, 2);
      if (EFI_ERROR(Status)) return Status;
    }
    for (I = 0; I < 500; I++) {
      if ((MmioRead32(GCC_MASTER_CMD) & 0x80000000U) == 0) break;
      MicroSecondDelay(1);
    }
    if (I == 500) return EFI_TIMEOUT;
    if ((Master & 1) == 0) {
      mClockChanges |= 4;
      Status = RestoreClockBit(GCC_MASTER, 1, 1);
      if (EFI_ERROR(Status)) return Status;
    }
    for (I = 0; I < 500; I++) {
      if ((MmioRead32(GCC_MASTER) & 0x80000001U) == 1) break;
      MicroSecondDelay(1);
    }
    if (I == 500) return EFI_TIMEOUT;
  }
  Value = MmioRead32(GCC_MASTER);
  Print(L"[USB] Clocks after enable: master=%08x PHY AHB=%08x root=%08x\n",
    Value, MmioRead32(GCC_PHY_AHB), MmioRead32(GCC_MASTER_CMD));
  return EFI_SUCCESS;
}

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
  Status = LaurelUsbNativeStop();
  if (EFI_ERROR(Status)) {
    Print(L"[USB] Native controller stop incomplete: %r\n", Status);
    return Status; // Keep clocks, mode and VBUS for any still-owned DMA buffers.
  }
  if (mUsbChanged) {
    if (!mOtgWasOn && mUsbPmic != NULL) Status = mUsbPmic->SetOtg(FALSE);
    if (mHsClockChanged) {
      EFI_STATUS Restore = SwitchHsClock(mSavedHsClock);
      if (EFI_ERROR(Restore)) {
        Print(L"[USB] HS-only clock restore unconfirmed: %r\n", Restore);
        return Restore; // Keep ownership and source clocks for another attempt.
      }
      mHsClockChanged = FALSE;
    }
    MmioWrite32(USB_GSBUSCFG0, mSavedGsbuscfg0);
    MmioWrite32(USB_GSBUSCFG1, mSavedGsbuscfg1);
    MmioWrite32(USB_GCTL, mSavedGctl);
    MmioWrite32(USB_GUCTL, mSavedGuctl);
    MmioWrite32(USB_GUCTL1, mSavedGuctl1);
    MmioWrite32(USB_GUCTL2, mSavedGuctl2);
    MmioWrite32(USB_GFLADJ, mSavedGfladj);
    MmioWrite32(USB_PHYCFG, mSavedPhycfg);
    MmioWrite32(USB_PIPECTL, mSavedPipectl);
    MmioWrite32(USB_DCTL, mSavedDctl);
    // A failed/ambiguous PMIC disable must remain retryable. Keep the original
    // snapshot and block another preparation; never report a completed rollback.
    if (EFI_ERROR(Status)) {
      Print(L"[USB] OTG disable unconfirmed: %r; cleanup retry required.\n", Status);
    } else mUsbChanged = FALSE;
  }
  if (!EFI_ERROR(Status) && mQusbWoke) {
    MmioWrite32(QUSB_POWER, 0x23U);
    MemoryFence();
    mQusbWoke = FALSE;
  }
  if (!EFI_ERROR(Status)) {
    Status = RestoreUsbClocks();
    if (EFI_ERROR(Status)) Print(L"[USB] Clock restore unconfirmed: %r\n", Status);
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
  if (mUsbChanged || mTypecChanged || mClockChanges != 0 || mHsClockChanged || mQusbWoke) return EFI_ALREADY_STARTED;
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
  if ((Sleep & 0x80000001U) != 1 ||
      (Utmi & 0x80000001U) != 1 || (SysAxi & 0x80000001U) != 1 ||
      (CfgAxi & 0x80000001U) != 1 ||
      (Gdsc & 0x80000001U) != 0x80000000U) {
    Print(L"[USB] Inherited clocks are not ready; cold init still required.\n");
    Status = EFI_NOT_READY; goto Failed;
  }
  Status = PrepareUsbClocks(Master, PhyAhb);
  Print(L"[USB] Clock preparation: %r\n", Status);
  if (EFI_ERROR(Status)) goto Failed;
  Id = MmioRead32(USB_ID);
  Phy = MmioRead32(QUSB_POWER);
  Gctl = MmioRead32(USB_GCTL);
  Dctl = MmioRead32(USB_DCTL);
  Print(L"[USB] DWC3=%08x QUSB power=%08x GCTL=%08x\n", Id, Phy, Gctl);
  if ((Id & 0xFFFF0000U) == 0x55330000U && Phy != MAX_UINT32 && ((Phy & 0xFFU) == 0x23U || (Phy & 0xFFU) == 0x21U)) {
    Status = WakeQusb2Phy();
    if (EFI_ERROR(Status)) goto Failed;
    Phy = MmioRead32(QUSB_POWER);
  }
  if ((Id & 0xFFFF0000U) != 0x55330000U || (Phy & 1) != 0 || (Gctl & (1U << 11)) != 0)
    { Status = EFI_NOT_READY; goto Failed; }
  mSavedGsbuscfg0 = MmioRead32(USB_GSBUSCFG0);
  mSavedGsbuscfg1 = MmioRead32(USB_GSBUSCFG1);
  mSavedGctl = Gctl;
  mSavedGuctl = MmioRead32(USB_GUCTL);
  mSavedGuctl1 = MmioRead32(USB_GUCTL1);
  mSavedGuctl2 = MmioRead32(USB_GUCTL2);
  mSavedGfladj = MmioRead32(USB_GFLADJ);
  mSavedPhycfg = MmioRead32(USB_PHYCFG);
  mSavedPipectl = MmioRead32(USB_PIPECTL);
  Print(L"[USB] DWC3 saved: GSBUS=%08x/%08x GUCTL1=%08x PIPC=%08x\n",
        mSavedGsbuscfg0, mSavedGsbuscfg1, mSavedGuctl1, mSavedPipectl);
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
  // Exact live-working SM6125 Linux DWC3 host state (verified with 0 resets on
  // 1A86:809D Multi-TT hub + Low-Speed mouse/keyboard + LAN):
  // GSBUSCFG0=0x2222000E (INCR4/8/16 + non-cacheable modifiable AXI attrs),
  // GSBUSCFG1=0x00001700, 8-bit UTMI USBTRDTIM=9 + dis_u2_susphy + dis_enblslpm,
  // PIPE3 SUSPHY=1 (keep unused SS PHY suspended on HS-only Mi A3), GUCTL
  // REFCLKPER=52ns + USBHSTINAUTORETRYEN, GUCTL1=0x850C1802 (parkmode enabled),
  // GUCTL2 RST_ACTBITLATER, GFLADJ=0x8C80C8A0 (19.2 MHz SOF), GCTL Host with
  // DSBLCLKGTNG=0 (leaving QSCRATCH_CGCTL at hardware 0x0).
  MmioWrite32(USB_GSBUSCFG0, USB_GSBUSCFG0_SM6125);
  MmioWrite32(USB_GSBUSCFG1, USB_GSBUSCFG1_SM6125);
  MmioWrite32(USB_PHYCFG, (mSavedPhycfg & ~USB_PHYCFG_CLEAR_MASK) | USB_PHYCFG_TRDTIM_8BIT);
  MmioWrite32(USB_PIPECTL, mSavedPipectl | USB_PIPECTL_SM6125_HOST);
  MmioWrite32(USB_GUCTL, (mSavedGuctl & ~USB_GUCTL_REFCLK_MASK) | USB_GUCTL_HOST_SM6125);
  MmioWrite32(USB_GUCTL1, USB_GUCTL1_SM6125_HOST);
  MmioWrite32(USB_GUCTL2, mSavedGuctl2 | USB_GUCTL2_RST_ACTBITLATER);
  MmioWrite32(USB_GFLADJ, USB_GFLADJ_SM6125);
  MmioWrite32(USB_GCTL, (Gctl & ~((3U << 12) | 1U)) | (1U << 12));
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
  Status = PrepareHsClock();
  if (EFI_ERROR(Status)) goto Failed;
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
