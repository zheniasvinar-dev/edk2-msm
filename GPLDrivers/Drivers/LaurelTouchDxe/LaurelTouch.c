// SPDX-License-Identifier: GPL-2.0-only
// Xiaomi Mi A3 (SM6125) FocalTech FT3518 UEFI touchscreen driver for SimpleInit.
// Hardware evidence: live DT (i2c@4a88000, reg 0x38, GPIO83 VDD, GPIO87 RST,
// GPIO88 IRQ, GPIO6/7 qup02 func 1, 720x1560), Linux pinctrl-sm6125.c,
// gcc-sm6125.c / gcc-trinket.c (DFS-enabled SE2 RCG), qcom-geni-se.c,
// and i2c-qcom-geni.c.
#include <Uefi.h>
#include <Protocol/AbsolutePointer.h>
#include <Protocol/DevicePath.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

// SM6125 GCC QUPv3 Wrap 0 SE2 clock registers (gcc-sm6125.c / gcc-trinket.c)
#define GCC_BASE                 0x01400000U
#define GCC_APCS_CLK_VOTE_1      (GCC_BASE + 0x7900CU)
#define GCC_QUP0_M_AHB_HALT      (GCC_BASE + 0x1F004U)
#define GCC_QUP0_S_AHB_HALT      (GCC_BASE + 0x1F008U)
#define GCC_QUP0_CORE_HALT       (GCC_BASE + 0x1F00CU)
#define GCC_QUP0_CORE_2X_HALT    (GCC_BASE + 0x1F014U)
#define GCC_QUP0_S2_HALT         (GCC_BASE + 0x1F3A4U)
#define GCC_QUP0_S2_CMD_RCGR     (GCC_BASE + 0x1F3A8U)
#define GCC_QUP0_S2_CFG_RCGR     (GCC_BASE + 0x1F3ACU)
#define GCC_QUP0_S2_CMD_DFSR     (GCC_BASE + 0x1F3BCU)
#define GCC_QUP0_VOTE_MASK       ((1U << 6) | (1U << 7) | (1U << 8) | (1U << 9) | (1U << 12))

// SM6125 TLMM tiles & GPIO offsets (pinctrl-sm6125.c)
#define TLMM_WEST_BASE           0x00500000U
#define TLMM_SOUTH_BASE          0x00900000U
#define TLMM_GPIO_CTL(Base, Pin) ((Base) + (0x1000U * (Pin)))
#define TLMM_GPIO_IO(Base, Pin)  ((Base) + (0x1000U * (Pin)) + 0x4U)
#define GPIO_I2C2_SDA            6U   // WEST, func 1 (qup02)
#define GPIO_I2C2_SCL            7U   // WEST, func 1 (qup02)
#define GPIO_TS_VDD              83U  // SOUTH, active-high 3.3V fixed reg
#define GPIO_TS_RESET            87U  // WEST, active-low reset
#define GPIO_TS_IRQ              88U  // WEST, active-low IRQ

// QUPv3 GENI I2C2 (4a88000.i2c) registers (qcom-geni-se.c / i2c-qcom-geni.c)
#define GENI_BASE                0x04A88000U
#define GENI_FORCE_DEFAULT_REG   (GENI_BASE + 0x020U)
#define GENI_OUTPUT_CTRL         (GENI_BASE + 0x024U)
#define SE_GENI_CGC_CTRL         (GENI_BASE + 0x028U)
#define SE_GENI_STATUS           (GENI_BASE + 0x040U)
#define GENI_SER_M_CLK_CFG       (GENI_BASE + 0x048U)
#define GENI_IF_DISABLE_RO       (GENI_BASE + 0x064U)
#define GENI_FW_REVISION_RO      (GENI_BASE + 0x068U)
#define SE_GENI_CLK_SEL          (GENI_BASE + 0x07CU)
#define SE_GENI_BYTE_GRAN        (GENI_BASE + 0x254U)
#define SE_GENI_DMA_MODE_EN      (GENI_BASE + 0x258U)
#define SE_GENI_TX_PACKING_CFG0  (GENI_BASE + 0x260U)
#define SE_GENI_TX_PACKING_CFG1  (GENI_BASE + 0x264U)
#define SE_I2C_TX_TRANS_LEN      (GENI_BASE + 0x26CU)
#define SE_I2C_RX_TRANS_LEN      (GENI_BASE + 0x270U)
#define SE_I2C_SCL_COUNTERS      (GENI_BASE + 0x278U)
#define SE_GENI_RX_PACKING_CFG0  (GENI_BASE + 0x284U)
#define SE_GENI_RX_PACKING_CFG1  (GENI_BASE + 0x288U)
#define SE_GENI_M_CMD0           (GENI_BASE + 0x600U)
#define SE_GENI_M_CMD_CTRL_REG   (GENI_BASE + 0x604U)
#define SE_GENI_M_IRQ_STATUS     (GENI_BASE + 0x610U)
#define SE_GENI_M_IRQ_EN         (GENI_BASE + 0x614U)
#define SE_GENI_M_IRQ_CLEAR      (GENI_BASE + 0x618U)
#define SE_GENI_S_IRQ_CLEAR      (GENI_BASE + 0x648U)
#define SE_GENI_TX_FIFO0         (GENI_BASE + 0x700U)
#define SE_GENI_RX_FIFO0         (GENI_BASE + 0x780U)
#define SE_GENI_RX_FIFO_STATUS   (GENI_BASE + 0x804U)
#define SE_GENI_TX_WATERMARK_REG (GENI_BASE + 0x80CU)
#define SE_GENI_RX_WATERMARK_REG (GENI_BASE + 0x810U)
#define SE_GENI_RX_RFR_WM_REG    (GENI_BASE + 0x814U)
#define SE_DMA_TX_IRQ_CLR        (GENI_BASE + 0xC44U)
#define SE_DMA_RX_IRQ_CLR        (GENI_BASE + 0xD44U)
#define SE_GSI_EVENT_EN          (GENI_BASE + 0xE18U)
#define SE_IRQ_EN                (GENI_BASE + 0xE1CU)
#define SE_DMA_GENERAL_CFG       (GENI_BASE + 0xE30U)

#define GENI_SE_I2C              3U
#define M_GENI_CMD_ACTIVE        (1U << 0)
#define M_GENI_CMD_ABORT         (1U << 1)
#define M_GENI_CMD_CANCEL        (1U << 2)
#define M_CMD_DONE_EN            (1U << 0)
#define M_CMD_OVERRUN_EN         (1U << 1)
#define M_ILLEGAL_CMD_EN         (1U << 2)
#define M_CMD_FAILURE_EN         (1U << 3)
#define M_CMD_CANCEL_EN          (1U << 4)
#define M_CMD_ABORT_EN           (1U << 5)
#define M_GP_IRQ_1_EN            (1U << 10)
#define M_GP_IRQ_3_EN            (1U << 12)
#define M_GP_IRQ_4_EN            (1U << 13)
#define SE_I2C_ERR_MASK          (M_CMD_OVERRUN_EN | M_ILLEGAL_CMD_EN | M_CMD_FAILURE_EN | \
                                  M_GP_IRQ_1_EN | M_GP_IRQ_3_EN | M_GP_IRQ_4_EN)
#define SE_I2C_POLL_IRQ_MASK     (M_CMD_DONE_EN | M_CMD_CANCEL_EN | M_CMD_ABORT_EN | SE_I2C_ERR_MASK)

#define I2C_WRITE_OP             (1U << 27)
#define I2C_READ_OP              (2U << 27)
#define I2C_STOP_STRETCH         (1U << 2)
#define I2C_SLV_ADDR(Addr)       (((UINT32)(Addr) & 0x7FU) << 9)

// 19.2 MHz XO -> 100 kHz Standard Mode (i2c-qcom-geni.c geni_i2c_clk_map_19p2mhz)
#define GENI_I2C_100K_CLK_CFG    ((7U << 4) | 1U)
#define GENI_I2C_100K_SCL_CNT    ((10U << 20) | (12U << 10) | 26U)
// geni_se_config_packing(se, bpw=8, pack_words=4, msb_to_lsb=TRUE)
#define GENI_PACKING_CFG0        0x0007F8FEU
#define GENI_PACKING_CFG1        0x000FFEFEU

// FocalTech FT3518 (Mi A3 live DT: reg 0x38, 720x1560)
#define FT_I2C_ADDR              0x38U
#define FT_REG_TD_STATUS         0x02U
#define FT_REG_CHIP_ID           0xA3U
#define FT_MAX_X                 720U
#define FT_MAX_Y                 1560U
#define FT_MAX_CONSECUTIVE_ERRS  12U
// ACPI NVS mailbox inside Port State (0x8FF70000..0x8FF7FFFF):
//   0x8FF70100 = XHC0 USB, 0x8FF70104 = UFS0, 0x8FF70108 = TCH0 FT3518.
#define LAUREL_TOUCH_STATE_ADDRESS 0x8FF70108U
#define LAUREL_TOUCH_READY         0x54434830U

STATIC EFI_ABSOLUTE_POINTER_MODE mMode = {
  0, 0, 0,
  FT_MAX_X, FT_MAX_Y, 0,
  0
};
STATIC EFI_ABSOLUTE_POINTER_PROTOCOL mAbsPtr;
STATIC EFI_ABSOLUTE_POINTER_STATE mState;
STATIC EFI_EVENT mTimer, mExit;
STATIC BOOLEAN mStateChanged, mWasPressed, mStopped;
STATIC UINT8 mReleaseDebounce, mConsecutiveErrs;

STATIC EFI_STATUS WaitClockOn(UINTN HaltReg) {
  UINTN I;
  for (I = 0; I < 2000; I++) {
    if ((MmioRead32(HaltReg) & (1U << 31)) == 0) return EFI_SUCCESS;
    MicroSecondDelay(1);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS EnableGeniClocks(VOID) {
  UINTN I;
  EFI_STATUS Status;
  // On SM6125, SE2 RCG supports DFS (CMD_DFSR bit 0 = SE_CMD_DFS_EN). When DFS
  // is enabled, hardware ignores manual CFG_RCGR/CMD_RCGR updates and selects
  // 19.2 MHz XO directly via SE_GENI_CLK_SEL=0. In non-DFS mode, check SRC,
  // DIV, and MND MODE bits (0x371F) before forcing 19.2 MHz XO.
  if ((MmioRead32(GCC_QUP0_S2_CMD_DFSR) & 1U) == 0 &&
      (MmioRead32(GCC_QUP0_S2_CFG_RCGR) & 0x371FU) != 0) {
    MmioWrite32(GCC_QUP0_S2_CFG_RCGR, 0);
    MmioWrite32(GCC_QUP0_S2_CMD_RCGR, MmioRead32(GCC_QUP0_S2_CMD_RCGR) | 1U);
    for (I = 0; I < 500; I++) {
      if ((MmioRead32(GCC_QUP0_S2_CMD_RCGR) & 1U) == 0) break;
      MicroSecondDelay(1);
    }
    if (I == 500) return EFI_TIMEOUT;
  }
  MmioWrite32(GCC_APCS_CLK_VOTE_1, MmioRead32(GCC_APCS_CLK_VOTE_1) | GCC_QUP0_VOTE_MASK);
  Status = WaitClockOn(GCC_QUP0_M_AHB_HALT);
  if (EFI_ERROR(Status)) return Status;
  Status = WaitClockOn(GCC_QUP0_S_AHB_HALT);
  if (EFI_ERROR(Status)) return Status;
  Status = WaitClockOn(GCC_QUP0_CORE_HALT);
  if (EFI_ERROR(Status)) return Status;
  Status = WaitClockOn(GCC_QUP0_CORE_2X_HALT);
  if (EFI_ERROR(Status)) return Status;
  return WaitClockOn(GCC_QUP0_S2_HALT);
}

STATIC VOID GeniDrainRxFifo(VOID) {
  UINTN I;
  for (I = 0; I < 64 && (MmioRead32(SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU) != 0; I++) {
    (VOID)MmioRead32(SE_GENI_RX_FIFO0);
  }
}

STATIC VOID GeniCancelAbort(VOID) {
  UINTN I;
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  MmioWrite32(SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_CANCEL);
  for (I = 0; I < 1000; I++) {
    if ((MmioRead32(SE_GENI_M_IRQ_STATUS) & M_CMD_CANCEL_EN) != 0) break;
    MicroSecondDelay(10);
  }
  if (I == 1000) {
    MmioWrite32(SE_GENI_M_CMD_CTRL_REG, M_GENI_CMD_ABORT);
    for (I = 0; I < 1000; I++) {
      if ((MmioRead32(SE_GENI_M_IRQ_STATUS) & M_CMD_ABORT_EN) != 0) break;
      MicroSecondDelay(10);
    }
  }
  MmioWrite32(SE_GENI_TX_WATERMARK_REG, 0);
  GeniDrainRxFifo();
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
}

STATIC VOID GeniQuiesce(VOID) {
  if ((MmioRead32(SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) != 0) GeniCancelAbort();
  GeniDrainRxFifo();
  MmioWrite32(SE_GENI_M_IRQ_EN, 0U);
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
}

STATIC EFI_STATUS GeniInitI2c(VOID) {
  UINT32 FwRev = MmioRead32(GENI_FW_REVISION_RO);
  UINT32 Proto = (FwRev >> 8) & 0xFFU;
  if (FwRev == MAX_UINT32 || Proto != GENI_SE_I2C) return EFI_UNSUPPORTED;
  if ((MmioRead32(GENI_IF_DISABLE_RO) & 1U) != 0) return EFI_UNSUPPORTED;
  if ((MmioRead32(SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) != 0) GeniCancelAbort();
  GeniDrainRxFifo();

  MmioWrite32(SE_GSI_EVENT_EN, 0);
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  MmioWrite32(SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
  MmioWrite32(SE_DMA_TX_IRQ_CLR, 0xFFFFFFFFU);
  MmioWrite32(SE_DMA_RX_IRQ_CLR, 0xFFFFFFFFU);

  MmioWrite32(SE_GENI_CGC_CTRL, MmioRead32(SE_GENI_CGC_CTRL) | 0x7FU);
  MmioWrite32(SE_DMA_GENERAL_CFG, MmioRead32(SE_DMA_GENERAL_CFG) | 0x0FU);
  MmioWrite32(GENI_OUTPUT_CTRL, 0x7FU);
  MmioWrite32(GENI_FORCE_DEFAULT_REG, 1U);

  MmioWrite32(SE_IRQ_EN, MmioRead32(SE_IRQ_EN) | 0x0FU);
  MmioWrite32(SE_GENI_DMA_MODE_EN, MmioRead32(SE_GENI_DMA_MODE_EN) & ~1U);
  MmioWrite32(SE_GENI_RX_WATERMARK_REG, 1U);
  MmioWrite32(SE_GENI_RX_RFR_WM_REG, 4U);

  MmioWrite32(SE_GENI_TX_PACKING_CFG0, GENI_PACKING_CFG0);
  MmioWrite32(SE_GENI_TX_PACKING_CFG1, GENI_PACKING_CFG1);
  MmioWrite32(SE_GENI_RX_PACKING_CFG0, GENI_PACKING_CFG0);
  MmioWrite32(SE_GENI_RX_PACKING_CFG1, GENI_PACKING_CFG1);
  MmioWrite32(SE_GENI_BYTE_GRAN, 0U);

  MmioWrite32(SE_GENI_CLK_SEL, 0U);
  MmioWrite32(GENI_SER_M_CLK_CFG, GENI_I2C_100K_CLK_CFG);
  MmioWrite32(SE_I2C_SCL_COUNTERS, GENI_I2C_100K_SCL_CNT);
  MmioWrite32(SE_GENI_M_IRQ_EN, SE_I2C_POLL_IRQ_MASK);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS GeniI2cReadReg(UINT8 SlaveAddr, UINT8 Reg, UINT8 *Buf, UINTN Len) {
  UINTN I, Read = 0;
  UINT32 Stat, RxWc, Word, B;
  if (Buf == NULL || Len == 0 || Len > 64) return EFI_INVALID_PARAMETER;
  if ((MmioRead32(SE_GENI_STATUS) & M_GENI_CMD_ACTIVE) != 0) GeniCancelAbort();

  // Phase 1: I2C write 1-byte register address with STOP_STRETCH (repeated start)
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  MmioWrite32(SE_I2C_TX_TRANS_LEN, 1U);
  MmioWrite32(SE_GENI_M_CMD0, I2C_WRITE_OP | I2C_SLV_ADDR(SlaveAddr) | I2C_STOP_STRETCH);
  MmioWrite32(SE_GENI_TX_FIFO0, (UINT32)Reg);

  for (I = 0; I < 2000; I++) {
    Stat = MmioRead32(SE_GENI_M_IRQ_STATUS);
    if ((Stat & SE_I2C_ERR_MASK) != 0) {
      GeniCancelAbort();
      return EFI_DEVICE_ERROR;
    }
    if ((Stat & M_CMD_DONE_EN) != 0) {
      MmioWrite32(SE_GENI_M_IRQ_CLEAR, Stat);
      break;
    }
    MicroSecondDelay(10);
  }
  if (I == 2000) {
    GeniCancelAbort();
    return EFI_TIMEOUT;
  }

  // Phase 2: I2C read Len bytes (STOP at end)
  MmioWrite32(SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
  MmioWrite32(SE_I2C_RX_TRANS_LEN, (UINT32)Len);
  MmioWrite32(SE_GENI_M_CMD0, I2C_READ_OP | I2C_SLV_ADDR(SlaveAddr));

  for (I = 0; I < 3000; I++) {
    Stat = MmioRead32(SE_GENI_M_IRQ_STATUS);
    if ((Stat & SE_I2C_ERR_MASK) != 0) {
      GeniCancelAbort();
      return EFI_DEVICE_ERROR;
    }
    RxWc = MmioRead32(SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU;
    while (RxWc > 0 && Read < Len) {
      Word = MmioRead32(SE_GENI_RX_FIFO0);
      for (B = 0; B < 4 && Read < Len; B++) {
        Buf[Read++] = (UINT8)(Word & 0xFFU);
        Word >>= 8;
      }
      RxWc--;
    }
    if ((Stat & M_CMD_DONE_EN) != 0) {
      RxWc = MmioRead32(SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU;
      while (RxWc > 0 && Read < Len) {
        Word = MmioRead32(SE_GENI_RX_FIFO0);
        for (B = 0; B < 4 && Read < Len; B++) {
          Buf[Read++] = (UINT8)(Word & 0xFFU);
          Word >>= 8;
        }
        RxWc--;
      }
      MmioWrite32(SE_GENI_M_IRQ_CLEAR, Stat);
      return (Read == Len) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
    }
    MicroSecondDelay(10);
  }
  GeniCancelAbort();
  return EFI_TIMEOUT;
}

STATIC VOID ConfigurePinsAndPowerOn(VOID) {
  // I2C2 SDA/SCL (GPIO6/7 WEST): func 1 (qup02), 2mA drive, no pull
  MmioWrite32(TLMM_GPIO_CTL(TLMM_WEST_BASE, GPIO_I2C2_SDA), (1U << 2));
  MmioWrite32(TLMM_GPIO_CTL(TLMM_WEST_BASE, GPIO_I2C2_SCL), (1U << 2));

  // IRQ pin (GPIO88 WEST): GPIO input, 8mA, pull-up
  MmioWrite32(TLMM_GPIO_CTL(TLMM_WEST_BASE, GPIO_TS_IRQ), (3U << 6) | 3U);

  // Assert reset LOW (GPIO87 WEST) before enabling VDD
  MmioWrite32(TLMM_GPIO_IO(TLMM_WEST_BASE, GPIO_TS_RESET), 0U);
  MmioWrite32(TLMM_GPIO_CTL(TLMM_WEST_BASE, GPIO_TS_RESET), (1U << 9) | (3U << 6) | 3U);

  // Enable ts_vdd_supply 3.3V (GPIO83 SOUTH, active-high, 70ms startup delay)
  MmioWrite32(TLMM_GPIO_IO(TLMM_SOUTH_BASE, GPIO_TS_VDD), (1U << 1));
  MmioWrite32(TLMM_GPIO_CTL(TLMM_SOUTH_BASE, GPIO_TS_VDD), (1U << 9));
  MicroSecondDelay(70000);

  // Hold reset LOW 20ms, release HIGH, wait 300ms for FT3518 firmware boot
  MicroSecondDelay(20000);
  MmioWrite32(TLMM_GPIO_IO(TLMM_WEST_BASE, GPIO_TS_RESET), (1U << 1));
  MicroSecondDelay(300000);
}

STATIC VOID ProcessTouchSample(CONST UINT8 *Buf) {
  UINT8 Count = Buf[0] & 0x0FU;
  UINT8 Event = (Buf[1] >> 6) & 0x03U;
  UINT32 X = ((UINT32)(Buf[1] & 0x0FU) << 8) | Buf[2];
  UINT32 Y = ((UINT32)(Buf[3] & 0x0FU) << 8) | Buf[4];
  BOOLEAN Active = (Count >= 1U && Count <= 10U && (Event == 0U || Event == 2U) &&
                    X <= FT_MAX_X && Y <= FT_MAX_Y);
  if (Active) {
    mReleaseDebounce = 0;
    mState.CurrentX = X;
    mState.CurrentY = Y;
    mState.CurrentZ = 0;
    mState.ActiveButtons = EFI_ABSP_TouchActive;
    mStateChanged = TRUE;
    mWasPressed = TRUE;
    gBS->SignalEvent(mAbsPtr.WaitForInput);
  } else if (mWasPressed) {
    mReleaseDebounce++;
    if (mReleaseDebounce >= 2U) {
      mWasPressed = FALSE;
      mReleaseDebounce = 0;
      mState.ActiveButtons = 0;
      mStateChanged = TRUE;
      gBS->SignalEvent(mAbsPtr.WaitForInput);
    }
  }
}

STATIC VOID EFIAPI TouchPoll(EFI_EVENT Event, VOID *Context) {
  UINT8 Buf[7];
  EFI_STATUS Status;
  (VOID)Event; (VOID)Context;
  if (mStopped) return;
  Status = GeniI2cReadReg(FT_I2C_ADDR, FT_REG_TD_STATUS, Buf, sizeof(Buf));
  if (EFI_ERROR(Status)) {
    mConsecutiveErrs++;
    if (mConsecutiveErrs >= FT_MAX_CONSECUTIVE_ERRS) {
      mStopped = TRUE;
      if (mTimer != NULL) gBS->SetTimer(mTimer, TimerCancel, 0);
      GeniQuiesce();
      DEBUG((DEBUG_ERROR, "[LAUREL] Touch polling stopped after %u I2C errors (%r)\n",
             mConsecutiveErrs, Status));
    }
    return;
  }
  mConsecutiveErrs = 0;
  ProcessTouchSample(Buf);
}

STATIC EFI_STATUS EFIAPI TouchReset(EFI_ABSOLUTE_POINTER_PROTOCOL *This, BOOLEAN ExtendedVerification) {
  EFI_TPL OldTpl;
  (VOID)This; (VOID)ExtendedVerification;
  OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
  mStateChanged = FALSE;
  mWasPressed = FALSE;
  mReleaseDebounce = 0;
  mState.ActiveButtons = 0;
  gBS->RestoreTPL(OldTpl);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI TouchGetState(EFI_ABSOLUTE_POINTER_PROTOCOL *This, EFI_ABSOLUTE_POINTER_STATE *State) {
  EFI_TPL OldTpl;
  EFI_STATUS Status = EFI_NOT_READY;
  (VOID)This;
  if (State == NULL) return EFI_INVALID_PARAMETER;
  OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
  if (!mStopped && (mStateChanged || mWasPressed)) {
    *State = mState;
    mStateChanged = FALSE;
    Status = EFI_SUCCESS;
  }
  gBS->RestoreTPL(OldTpl);
  return Status;
}

STATIC VOID EFIAPI WaitForTouch(EFI_EVENT Event, VOID *Context) {
  (VOID)Context;
  if (!mStopped && mStateChanged) gBS->SignalEvent(Event);
}

STATIC VOID EFIAPI TouchExitBootServices(EFI_EVENT Event, VOID *Context) {
  (VOID)Event; (VOID)Context;
  mStopped = TRUE;
  GeniQuiesce();
}

typedef struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} LAUREL_TOUCH_PATH;

STATIC LAUREL_TOUCH_PATH mPath = {
  {
    {HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof(VENDOR_DEVICE_PATH), 0}},
    {0x6125a302, 0x26e0, 0x4ff2, {0x85, 0x62, 0x58, 0x7b, 0xa4, 0xc1, 0x32, 0x02}}
  },
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {sizeof(EFI_DEVICE_PATH_PROTOCOL), 0}}
};

STATIC VOID PublishTouchState(UINT32 Value) {
  MmioWrite32(LAUREL_TOUCH_STATE_ADDRESS, Value);
  WriteBackDataCacheRange((VOID *)(UINTN)LAUREL_TOUCH_STATE_ADDRESS, sizeof(UINT32));
  MemoryFence();
}

EFI_STATUS EFIAPI LaurelTouchEntry(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_STATUS Status = EFI_NOT_FOUND;
  EFI_HANDLE Handle = NULL;
  UINT8 ChipId = 0;
  UINTN Try;
  (VOID)ImageHandle; (VOID)SystemTable;

  PublishTouchState(0);
  Status = EnableGeniClocks();
  if (EFI_ERROR(Status)) {
    DEBUG((DEBUG_ERROR, "[LAUREL] Touch GENI clocks failed: %r\n", Status));
    return EFI_SUCCESS;
  }
  Status = GeniInitI2c();
  if (EFI_ERROR(Status)) {
    DEBUG((DEBUG_ERROR, "[LAUREL] Touch GENI I2C init skipped: %r\n", Status));
    return EFI_SUCCESS;
  }
  ConfigurePinsAndPowerOn();

  for (Try = 0; Try < 3; Try++) {
    Status = GeniI2cReadReg(FT_I2C_ADDR, FT_REG_CHIP_ID, &ChipId, 1);
    if (!EFI_ERROR(Status) && ChipId != 0x00U && ChipId != 0xFFU) break;
    MicroSecondDelay(20000);
  }
  if (EFI_ERROR(Status) || ChipId == 0x00U || ChipId == 0xFFU) {
    GeniQuiesce();
    DEBUG((DEBUG_ERROR, "[LAUREL] FT3518 probe failed: %r chip_id=0x%02x\n", Status, ChipId));
    return EFI_SUCCESS;
  }
  PublishTouchState(LAUREL_TOUCH_READY);
  DEBUG((DEBUG_INFO, "[LAUREL] FT3518 touchscreen ready (chip_id=0x%02x)\n", ChipId));

  mAbsPtr.Reset = TouchReset;
  mAbsPtr.GetState = TouchGetState;
  mAbsPtr.Mode = &mMode;
  Status = gBS->CreateEvent(EVT_NOTIFY_WAIT, TPL_CALLBACK, WaitForTouch, NULL, &mAbsPtr.WaitForInput);
  if (EFI_ERROR(Status)) { GeniQuiesce(); return Status; }

  Status = gBS->CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, TouchPoll, NULL, &mTimer);
  if (EFI_ERROR(Status)) goto ErrTimer;
  Status = gBS->SetTimer(mTimer, TimerPeriodic, 150000); // 15 ms
  if (EFI_ERROR(Status)) goto ErrSetTimer;

  Status = gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, TouchExitBootServices, NULL,
                              &gEfiEventExitBootServicesGuid, &mExit);
  if (EFI_ERROR(Status)) goto ErrExit;

  Status = gBS->InstallMultipleProtocolInterfaces(
    &Handle,
    &gEfiDevicePathProtocolGuid, &mPath,
    &gEfiAbsolutePointerProtocolGuid, &mAbsPtr,
    NULL);
  if (EFI_ERROR(Status)) goto ErrInstall;
  return EFI_SUCCESS;

ErrInstall:
  gBS->CloseEvent(mExit);
  mExit = NULL;
ErrExit:
ErrSetTimer:
  gBS->CloseEvent(mTimer);
  mTimer = NULL;
ErrTimer:
  gBS->CloseEvent(mAbsPtr.WaitForInput);
  mAbsPtr.WaitForInput = NULL;
  GeniQuiesce();
  return Status;
}
