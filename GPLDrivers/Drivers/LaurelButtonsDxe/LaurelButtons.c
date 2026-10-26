// SPDX-License-Identifier: GPL-2.0-only
// Observer transactions follow the GPLv2 Linux Qualcomm SPMI arbiter driver
// (Linux Foundation, 2012-2018). See README.md for exact source/evidence.
// Default input mode never writes PMIC settings. The opt-in USB experiment
// exposes one restricted, checked OTG-enable operation. No reset/IRQ changes.
#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/LaurelPmic.h>
#include <Guid/EventGroup.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#define SPMI_CORE 0x01C40000U
#define SPMI_CONFIG 0x01C0A000U
#define SPMI_OBSERVER 0x03E00000U
#define MAX_APIDS 512
#define QUEUE_SIZE 16
STATIC UINT16 mPonApid, mGpioApid;
STATIC EFI_EVENT mTimer, mExit;
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL mInput;
STATIC EFI_INPUT_KEY mQueue[QUEUE_SIZE];
STATIC UINTN mHead, mTail;
STATIC UINT8 mCandidate, mStable, mSamples;
STATIC BOOLEAN mArmed, mStopped, mBackChord;

// The live FDT says EE 0. Prefer its APID, otherwise the first PPID mapping,
// matching Linux v5 selection. Read access is checked by the observer itself.
STATIC EFI_STATUS FindApid(UINT16 Ppid, UINT16 *Apid) {
  UINTN I;
  BOOLEAN Found = FALSE;
  for (I = 0; I < MAX_APIDS; I++) {
    UINT32 Map = MmioRead32(SPMI_CORE + 0x900 + 4 * I);
    if (Map == 0 || ((Map >> 8) & 0xFFF) != Ppid) continue;
    if (!Found || (MmioRead32(SPMI_CONFIG + 0x700 + 4 * I) & 7) == 0) {
      *Apid = (UINT16)I;
      Found = TRUE;
    }
  }
  return Found ? EFI_SUCCESS : EFI_NOT_FOUND;
}

STATIC EFI_STATUS ReadByte(UINT16 Apid, UINT16 Address, UINT8 *Value) {
  UINTN Channel, I;
  UINT32 Status;
  if (Apid >= MAX_APIDS || Value == NULL) return EFI_INVALID_PARAMETER;
  Channel = SPMI_OBSERVER + 0x80 * Apid; // EE 0, arbiter v5 only
  // One-byte EXT_READL: opcode 1, peripheral-local byte offset, count-minus-1=0.
  MmioWrite32(Channel, (1U << 27) | ((Address & 0xFF) << 4));
  for (I = 0; I < 1000; I++) {
    Status = MmioRead32(Channel + 8);
    if ((Status & 1) != 0) {
      if ((Status & 0xE) != 0) return EFI_DEVICE_ERROR;
      *Value = (UINT8)MmioRead32(Channel + 0x18);
      return EFI_SUCCESS;
    }
    MicroSecondDelay(1);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS ReadButtons(UINT8 *Buttons) {
  UINT8 Pon, Gpio;
  EFI_STATUS Status = ReadByte(mPonApid, 0x0810, &Pon);
  if (EFI_ERROR(Status)) return Status;
  Status = ReadByte(mGpioApid, 0xC410, &Gpio);
  if (EFI_ERROR(Status)) return Status;
  // PM6125 PON bits are asserted high; GPIO5 is active low.
  *Buttons = ((Gpio & 1) == 0 ? 1 : 0) | ((Pon & 2) != 0 ? 2 : 0) |
    ((Pon & 1) != 0 ? 4 : 0);
  return EFI_SUCCESS;
}

STATIC VOID QueueKey(UINT8 Buttons) {
  EFI_INPUT_KEY Key = {0, 0};
  UINTN Next = (mTail + 1) % QUEUE_SIZE;
  // The volume-only chord provides Back/Escape without a touchscreen or OTG.
  if (Buttons == 1) Key.ScanCode = SCAN_UP;
  else if (Buttons == 2) Key.ScanCode = SCAN_DOWN;
  else if (Buttons == 4) Key.UnicodeChar = CHAR_CARRIAGE_RETURN;
  else if (Buttons == 3) Key.ScanCode = SCAN_ESC;
  else return;
  if (Next == mHead) return;
  mQueue[mTail] = Key;
  mTail = Next;
  gBS->SignalEvent(mInput.WaitForKey);
}

STATIC VOID EFIAPI Poll(EFI_EVENT Event, VOID *Context) {
  UINT8 Buttons;
  EFI_STATUS Status;
  (VOID)Event; (VOID)Context;
  if (mStopped) return;
  Status = ReadButtons(&Buttons);
  if (EFI_ERROR(Status)) {
    // No repeated faulting transactions and no key on an unreadable PMIC.
    mStopped = TRUE;
    DEBUG((DEBUG_ERROR, "[LAUREL] Buttons read stopped: %r\n", Status));
    return;
  }
  if (Buttons != mCandidate) { mCandidate = Buttons; mSamples = 1; return; }
  if (mSamples < 3) mSamples++;
  if (mSamples < 3) return;
  if (!mArmed) {
    if (Buttons == 0) { mArmed = TRUE; mStable = 0; }
    return;
  }
  if (Buttons == mStable) return;
  mStable = Buttons;
  if (mBackChord) {
    // Release either volume key without accidentally moving the selection.
    if (Buttons == 0) mBackChord = FALSE;
    return;
  }
  if (Buttons == 3) mBackChord = TRUE;
  if (Buttons != 0) QueueKey(Buttons);
}

STATIC VOID EFIAPI ExitBoot(EFI_EVENT Event, VOID *Context) {
  (VOID)Event; (VOID)Context;
  mStopped = TRUE;
}
STATIC VOID EFIAPI WaitKey(EFI_EVENT Event, VOID *Context) {
  (VOID)Context;
  if (mHead != mTail) gBS->SignalEvent(Event);
}
STATIC EFI_STATUS EFIAPI Reset(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN Extended) {
  (VOID)This; (VOID)Extended;
  mHead = mTail = 0;
  mArmed = FALSE;
  mBackChord = FALSE;
  mSamples = 0;
  return mStopped ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI ReadKey(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key) {
  EFI_TPL Old;
  (VOID)This;
  if (Key == NULL) return EFI_INVALID_PARAMETER;
  Old = gBS->RaiseTPL(TPL_NOTIFY);
  if (mHead == mTail) {
    gBS->RestoreTPL(Old);
    return EFI_NOT_READY;
  }
  *Key = mQueue[mHead];
  mHead = (mHead + 1) % QUEUE_SIZE;
  gBS->RestoreTPL(Old);
  return EFI_SUCCESS;
}
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL mInput = {Reset, ReadKey, NULL};
#if LAUREL_USB_ENABLE
STATIC EFI_STATUS EFIAPI PmicRead(UINT8 Sid, UINT16 Address, UINT8 *Value) {
  UINT16 Apid;
  EFI_TPL Old;
  EFI_STATUS Status;
  if (mStopped || Sid > 15 || Value == NULL) return EFI_INVALID_PARAMETER;
  Old = gBS->RaiseTPL(TPL_NOTIFY);
  Status = FindApid(((UINT16)Sid << 8) | (Address >> 8), &Apid);
  if (!EFI_ERROR(Status)) Status = ReadByte(Apid, Address, Value);
  gBS->RestoreTPL(Old);
  return Status;
}
STATIC EFI_STATUS EFIAPI SetOtg(BOOLEAN Enable) {
  UINT16 Apid;
  UINT8 Value, Check, Typec, Mode, Source, State, Subtype, UsbIn, Config;
  UINTN Channel, I;
  UINT32 Transaction;
  EFI_STATUS Status;
  EFI_TPL Old;
  if (mStopped) return EFI_UNSUPPORTED;
  // Never source VBUS while attached as a sink to a PC/charger. Require a
  // PMI632 attached/source state, as used by its downstream attach handler.
  if (Enable) {
    Status = PmicRead(2, LAUREL_PMIC_SUBTYPE_REG, &Subtype);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_STATE_REG, &State);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_MISC_REG, &Typec);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_MODE_REG, &Mode);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_SOURCE_REG, &Source);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, 0x1310, &UsbIn);
    if (!EFI_ERROR(Status)) Status = PmicRead(2, 0x1153, &Config);
    if (EFI_ERROR(Status)) return Status;
    if (Subtype != LAUREL_PMI632_SUBTYPE || (UsbIn & 0x18) != 0 || (Config & 2) != 0 ||
        !LAUREL_TYPEC_SOURCE_READY(Typec, Mode, Source, State)) return EFI_ACCESS_DENIED;
  }
  Old = gBS->RaiseTPL(TPL_NOTIFY);
  Status = FindApid(0x211, &Apid); // SID2 PMI632 DCDC@1100
  if (EFI_ERROR(Status)) goto Done;
  if ((MmioRead32(SPMI_CONFIG + 0x700 + 4 * Apid) & 7) != 0) {
    Status = EFI_ACCESS_DENIED; goto Done;
  }
  Status = ReadByte(Apid, 0x1140, &Value);
  if (EFI_ERROR(Status)) goto Done;
  Value = (Value & ~1U) | (Enable ? 1 : 0);
  Channel = 0x01E00000U + 0x10000U * Apid;
  MmioWrite32(Channel + 0x10, Value);
  MmioWrite32(Channel, 0x40U << 4); // EXT_WRITEL opcode0, one byte, offset0x40
  Status = EFI_TIMEOUT;
  for (I = 0; I < 1000; I++) {
    Transaction = MmioRead32(Channel + 8);
    if (Transaction & 1) {
      Status = (Transaction & 0xE) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
      break;
    }
    MicroSecondDelay(1);
  }
  if (!EFI_ERROR(Status)) {
    Status = ReadByte(Apid, 0x1140, &Check);
    if (!EFI_ERROR(Status) && (Check & 1) != (Value & 1)) Status = EFI_DEVICE_ERROR;
  }
Done:
  gBS->RestoreTPL(Old);
  return Status;
}
STATIC EFI_STATUS EFIAPI SetDrp(BOOLEAN Enable) {
  UINT8 Otg, Config, UsbIn, Misc, Mode, Check, Desired, Subtype;
  UINT16 Apid;
  UINTN Channel, I;
  UINT32 Transaction;
  EFI_TPL Old;
  EFI_STATUS Status;
  if (mStopped) return EFI_UNSUPPORTED;
  // Same PMI632 registers/masks used by Mi A3's smblib_set_prop_typec_power_role.
  // Restrict this operation to the physically enrolled PMIC family.
  Status = PmicRead(2, LAUREL_PMIC_SUBTYPE_REG, &Subtype);
  if (EFI_ERROR(Status)) return Status;
  if (Subtype != LAUREL_PMI632_SUBTYPE) return EFI_UNSUPPORTED;
  Status = PmicRead(2, 0x1140, &Otg);
  if (!EFI_ERROR(Status)) Status = PmicRead(2, 0x1153, &Config);
  if (!EFI_ERROR(Status)) Status = PmicRead(2, 0x1310, &UsbIn);
  if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_MISC_REG, &Misc);
  if (!EFI_ERROR(Status)) Status = PmicRead(2, LAUREL_TYPEC_MODE_REG, &Mode);
  if (EFI_ERROR(Status)) return Status;
  Desired = Enable ? 0 : 2;
  if ((Mode & 0x1F) == Desired) return EFI_SUCCESS;
  if ((Otg & 1) != 0 || (Config & 2) != 0) return EFI_ACCESS_DENIED;
  if (Enable && ((Mode & 0x1F) != 2 || (UsbIn & 0x18) != 0 ||
      (Misc & 0x11) != 0)) return EFI_ACCESS_DENIED;
  if (!Enable && (Mode & 0x1F) != 0) return EFI_ACCESS_DENIED;
  Old = gBS->RaiseTPL(TPL_NOTIFY);
  Status = FindApid(0x215, &Apid);
  if (EFI_ERROR(Status)) goto DrpDone;
  if ((MmioRead32(SPMI_CONFIG + 0x700 + 4 * Apid) & 7) != 0) {
    Status = EFI_ACCESS_DENIED; goto DrpDone;
  }
  Status = ReadByte(Apid, LAUREL_TYPEC_MODE_REG, &Mode);
  if (EFI_ERROR(Status)) goto DrpDone;
  // Refuse a role change by another participant since the guarded snapshot.
  if ((Mode & 0x1F) != (Enable ? 2 : 0)) {
    Status = EFI_ACCESS_DENIED; goto DrpDone;
  }
  Channel = 0x01E00000U + 0x10000U * Apid;
  MmioWrite32(Channel + 0x10, (Mode & ~0x1FU) | Desired);
  MmioWrite32(Channel, 0x44U << 4);
  Status = EFI_TIMEOUT;
  for (I = 0; I < 1000; I++) {
    Transaction = MmioRead32(Channel + 8);
    if (Transaction & 1) {
      Status = (Transaction & 0xE) ? EFI_DEVICE_ERROR : EFI_SUCCESS; break;
    }
    MicroSecondDelay(1);
  }
  if (!EFI_ERROR(Status)) {
    Status = ReadByte(Apid, LAUREL_TYPEC_MODE_REG, &Check);
    if (!EFI_ERROR(Status) && (Check & 0x1F) != Desired) Status = EFI_DEVICE_ERROR;
  }
DrpDone:
  gBS->RestoreTPL(Old);
  return Status;
}
STATIC LAUREL_PMIC_PROTOCOL mPmic = {PmicRead, SetOtg, SetDrp};
#endif
STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mPath = {
  {{HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof(VENDOR_DEVICE_PATH), 0}},
    {0x6125a302,0x26e0,0x4ff2,{0x85,0x62,0x58,0x7b,0xa4,0xc1,0x32,0x01}}},
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {sizeof(EFI_DEVICE_PATH_PROTOCOL), 0}}
};

EFI_STATUS EFIAPI LaurelButtonsEntry(EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_HANDLE Handle = NULL;
  EFI_STATUS Status;
  UINT8 Initial;
  UINT32 Version = MmioRead32(SPMI_CORE);
  (VOID)Image; (VOID)SystemTable;
  DEBUG((DEBUG_ERROR, "[LAUREL] SPMI version=%08x\n", Version));
  // Exact revision was measured in this phone's recovery dmesg.
  if (Version != 0x50010000) return EFI_UNSUPPORTED;
  Status = FindApid(0x008, &mPonApid); // SID0 PON@800
  if (!EFI_ERROR(Status)) Status = FindApid(0x0C4, &mGpioApid); // SID0 GPIO5
  if (!EFI_ERROR(Status)) Status = ReadButtons(&Initial);
  DEBUG((DEBUG_ERROR, "[LAUREL] Buttons APID pon=%u gpio5=%u initial=%x: %r\n",
    mPonApid, mGpioApid, EFI_ERROR(Status) ? 0xFF : Initial, Status));
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->CreateEvent(EVT_NOTIFY_WAIT, TPL_CALLBACK, WaitKey, NULL, &mInput.WaitForKey);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, ExitBoot, NULL,
    &gEfiEventExitBootServicesGuid, &mExit);
  if (EFI_ERROR(Status)) goto Fail;
  Status = gBS->CreateEvent(EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Poll, NULL, &mTimer);
  if (EFI_ERROR(Status)) goto Fail;
  Status = gBS->SetTimer(mTimer, TimerPeriodic, 200000); // 20ms; 60ms debounce
  if (EFI_ERROR(Status)) goto Fail;
  Status = gBS->InstallMultipleProtocolInterfaces(&Handle,
    &gEfiSimpleTextInProtocolGuid, &mInput, &gEfiDevicePathProtocolGuid, &mPath,
#if LAUREL_USB_ENABLE
    &gLaurelPmicProtocolGuid, &mPmic,
#endif
    NULL);
  if (!EFI_ERROR(Status)) return EFI_SUCCESS;
Fail:
  if (mTimer != NULL) gBS->CloseEvent(mTimer);
  if (mExit != NULL) gBS->CloseEvent(mExit);
  gBS->CloseEvent(mInput.WaitForKey);
  return Status;
}
