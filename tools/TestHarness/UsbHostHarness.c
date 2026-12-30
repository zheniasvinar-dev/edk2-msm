// SPDX-License-Identifier: BSD-2-Clause-Patent
// Real EDK2 types/ABI and unmodified production C; MMIO/PMIC are simulated.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/LaurelPmic.h>

typedef struct { UINTN Address; UINT32 Value; } REG;
static REG Regs[] = {
  {0x0141A010,1},{0x0141A014,1},{0x0141A018,1},
  {0x0141A080,1},{0x0141A084,1},{0x0141D008,1},{0x0141A004,0x80000000},
  {0x0141C000,0},{0x01613038,0x20},{0x016130B4,0x20},
  {0x01613080,0},{0x01613084,0},{0x01613088,0},{0x0161308C,0},
  {0x01613008,0},{0x0161300C,0},{0x01613010,0},{0x0161309C,0},
  {0x01613004,0},{0x0161301C,0},{0x01613018,0},
  {0x04E0C120,0x5533330A},
  {0x04E0C100,0x0000000E},{0x04E0C104,0x00000300},
  {0x04E0C110,0x2000},{0x04E0C11C,0},{0x04E0C12C,0x10},{0x04E0C19C,0},{0x04E0C200,0x140},{0x04E0C2C0,0x00000002},{0x04E0C630,0x20},{0x04E0C704,0x80000000},
  {0x04E0C70C,1U<<22},{0x04E00000,0x01000040},{0x04E00004,0x02000120},
  {0x04E00014,0x3000},{0x04E00018,0x2000},
  {LAUREL_USB_STATE_ADDRESS,0},{0x04EF8808,0}
  ,{0x0141A01C,0},{0x0141A020,0x108}
};
static UINT8 Typec, Mode, SourceType, Otg;
static UINT8 AttachState, Subtype;
static unsigned Reads, ControllerReads, Writes, Enables, Disables, PmicReads;
static unsigned FailRead, FailEnable, FailDisable, Cases;
static unsigned CacheCleans, Fences, MailboxFences;
static unsigned DrpEnables, DrpRestores, DrpFails, DrpRestoreFails, DrpAttach;
static EFI_STATUS LocateStatus;
static EFI_STATUS NativeStopStatus;
static unsigned ClockFailures, IgnoreClockRestore;
static unsigned HsWrites,HsFail;
static UINT32 InitialRoot;
static REG *Reg(UINTN Address) {
  for (unsigned I=0;I<sizeof(Regs)/sizeof(Regs[0]);I++)
    if (Regs[I].Address==Address) return &Regs[I];
  fprintf(stderr,"Unknown MMIO: %llx\n",(unsigned long long)Address);abort();
}
UINT32 EFIAPI MmioRead32(UINTN Address) {
  Reads++;
  if (Address>=0x04E00000 && Address<0x04F00000) ControllerReads++;
  return Reg(Address)->Value;
}
UINT32 EFIAPI MmioWrite32(UINTN Address, UINT32 Value) {
  if (Address!=LAUREL_USB_STATE_ADDRESS) Writes++;
  if (Address==0x0141D008) {
    if (IgnoreClockRestore && !(Value&1)) return Value;
    Reg(Address)->Value=(Value&~0x80000000U) | (((Value&1) && !(ClockFailures&1))?0:0x80000000U);
    return Value;
  }
  if (Address==0x0141A01C) {
    if (IgnoreClockRestore && !(Value&2)) return Value;
    Reg(Address)->Value=(Value&~0x80000000U) | ((Value&2)?((ClockFailures&2)?0x80000000U:0):(InitialRoot&0x80000000U));
    if ((Value&2) && !(ClockFailures&6) && (Reg(0x0141A010)->Value&1))
      Reg(0x0141A010)->Value&=~0x80000000U;
    return Value;
  }
  if (Address==0x0141A010) {
    Reg(Address)->Value=(Value&~0x80000000U) | (((Value&1) && !(ClockFailures&4) && !(Reg(0x0141A01C)->Value&0x80000000U))?0:0x80000000U);
    return Value;
  }
  if(Address==0x04EF8808 && ++HsWrites==HsFail)return Value;
  Reg(Address)->Value=Value;return Value;
}
UINTN EFIAPI MicroSecondDelay(UINTN Us) { return Us; }
UINTN EFIAPI Print(CONST CHAR16 *Format,...) { (void)Format;return 0; }
VOID *EFIAPI WriteBackDataCacheRange(VOID *Address,UINTN Length) {
  assert((UINTN)Address==LAUREL_USB_STATE_ADDRESS && Length==sizeof(UINT32));
  CacheCleans++;return Address;
}
VOID EFIAPI MemoryFence(VOID) { Fences++; if (CacheCleans > MailboxFences) MailboxFences++; }
static EFI_STATUS EFIAPI ReadPmic(UINT8 Sid,UINT16 Address,UINT8 *Value) {
  assert(Sid==2);PmicReads++;
  if (FailRead==PmicReads) return EFI_DEVICE_ERROR;
  switch(Address) {
    case 0x150B:*Value=Typec;break;
    case 0x1544:*Value=Mode;break;
    case 0x1508:*Value=SourceType;break;
    case 0x1140:*Value=Otg;break;
    case 0x1509:*Value=AttachState;break;
    case 0x0105:*Value=Subtype;break;
    case 0x1310:case 0x1153:*Value=0;break;
    default:assert(0);
  }
  return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI OtgPmic(BOOLEAN On) {
  if (On) { Enables++;Otg|=1;return FailEnable?EFI_DEVICE_ERROR:EFI_SUCCESS; }
  Disables++;if (FailDisable) return EFI_DEVICE_ERROR;
  Otg&=~1U;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI DrpPmic(BOOLEAN Enable) {
  if (Enable) {
    DrpEnables++;if (DrpFails) return EFI_ACCESS_DENIED;
    Mode=0;if (DrpAttach) { Typec=0xC0;SourceType=4;AttachState=0x20; }
  } else {
    DrpRestores++;if (DrpRestoreFails) return EFI_DEVICE_ERROR;
    Mode=2;
  }
  return EFI_SUCCESS;
}
static LAUREL_PMIC_PROTOCOL Pmic={ReadPmic,OtgPmic,DrpPmic};
static EFI_STATUS EFIAPI Locate(EFI_GUID *Guid,VOID *Registration,VOID **Out) {
  (void)Guid;(void)Registration;*Out=&Pmic;return LocateStatus;
}
static EFI_BOOT_SERVICES Services={.LocateProtocol=Locate};
EFI_BOOT_SERVICES *gBS=&Services;
EFI_GUID gLaurelPmicProtocolGuid={0};
EFI_STATUS LaurelUsbNativeStop(VOID) { return NativeStopStatus; }

#include "../../GPLDrivers/Application/LaurelMenu/UsbHost.c"

static void ResetState(void) {
  Typec=0x49;Mode=0;SourceType=8;Otg=0;
  AttachState=0x20;Subtype=0x25;
  Reads=ControllerReads=Writes=Enables=Disables=PmicReads=0;
  FailRead=FailEnable=FailDisable=0;LocateStatus=EFI_SUCCESS;
  Reg(0x04EF8808)->Value=0xA5A50000;
  NativeStopStatus=EFI_SUCCESS;
  CacheCleans=Fences=MailboxFences=0;
  Reg(0x0141C000)->Value=0; Reg(0x01613038)->Value=0x20;
  mQusbWoke=FALSE;
  DrpEnables=DrpRestores=DrpFails=DrpRestoreFails=DrpAttach=0;
  ClockFailures=IgnoreClockRestore=0;InitialRoot=0;HsWrites=HsFail=0;
  for (unsigned I=0;I<6;I++) Regs[I].Value=1;
  Reg(0x0141A004)->Value=0x80000000;
  Reg(0x016130B4)->Value=0x20;Reg(0x04E0C120)->Value=0x5533330A;
  Reg(0x04E0C100)->Value=0x0000000E;Reg(0x04E0C104)->Value=0x00000300;
  Reg(0x04E0C110)->Value=0x2001;Reg(0x04E0C11C)->Value=0x10;Reg(0x04E0C12C)->Value=0x00000010;Reg(0x04E0C19C)->Value=0x20;Reg(0x04E0C630)->Value=0x00000020;Reg(0x04E0C200)->Value=0x140;Reg(0x04E0C2C0)->Value=0x00000002;
  Reg(0x04E0C704)->Value=0x80000000;Reg(0x04E0C70C)->Value=1U<<22;
  Reg(0x04E00000)->Value=0x01000040;Reg(0x04E00004)->Value=0x02000120;
  Reg(0x04E00014)->Value=0x3000;Reg(0x04E00018)->Value=0x2000;
  Reg(LAUREL_USB_STATE_ADDRESS)->Value=123;
  Reg(0x0141A01C)->Value=0;Reg(0x0141A020)->Value=0x108;
  mUsbChanged=FALSE;mTypecChanged=FALSE;mUsbPmic=NULL;
  mClockChanges=0;
}
static void Restored(void) {
  assert(Reg(0x04E0C100)->Value==0x0000000E);
  assert(Reg(0x04E0C104)->Value==0x00000300);
  assert(Reg(0x04E0C110)->Value==0x2001);
  assert(Reg(0x04E0C11C)->Value==0x10);
  assert(Reg(0x04E0C12C)->Value==0x00000010);
  assert(Reg(0x04E0C19C)->Value==0x20);
  assert(Reg(0x04E0C630)->Value==0x00000020);
  assert(Reg(0x04E0C200)->Value==0x140);
  assert(Reg(0x04E0C2C0)->Value==0x00000002);
  assert(Reg(0x04E0C704)->Value==0x80000000);
  assert(Reg(LAUREL_USB_STATE_ADDRESS)->Value==0);
}
static void Smoke(void) {
  ResetState();assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  assert(Reg(LAUREL_USB_STATE_ADDRESS)->Value==LAUREL_USB_READY && Otg==1);
  assert(Reg(0x04E0C100)->Value==0x2222000EU);
  assert(Reg(0x04E0C104)->Value==0x00001700U);
  assert(Reg(0x04E0C110)->Value==0x1000U);
  assert(Reg(0x04E0C11C)->Value==0x850C1802U);
  assert(Reg(0x04E0C12C)->Value==0x0D00C010U);
  assert((Reg(0x04E0C19C)->Value & 0x00004000U)==0x00004000U);
  assert(Reg(0x04E0C200)->Value==0x00002400U);
  assert(Reg(0x04E0C2C0)->Value==0x030E0002U);
  assert(Reg(0x04E0C630)->Value==0x8C80C8A0U);
  assert(CacheCleans==2 && MailboxFences==2);
  LaurelUsbHostCleanup();Restored();assert(Otg==0);
  assert(CacheCleans==3 && MailboxFences==3);
  // Blocker 1 regression: QUSB2 cold wake (0x23 -> 0x22 + PLL lock) and cleanup back to 0x23
  ResetState(); Reg(0x016130B4)->Value=0x23; Reg(0x01613038)->Value=0x20;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  assert(Reg(0x016130B4)->Value==0x22 && Reg(0x01613080)->Value==0xc8 && Reg(0x01613018)->Value==0x00 && mQusbWoke);
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS);
  assert(Reg(0x016130B4)->Value==0x23 && !mQusbWoke);
  // Blocker 1 regression: QUSB2 PLL lock timeout must fail and restore 0x23
  ResetState(); Reg(0x016130B4)->Value=0x23; Reg(0x01613038)->Value=0x00;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY);
  assert(Reg(0x016130B4)->Value==0x23 && !mQusbWoke && Otg==0 && Reg(LAUREL_USB_STATE_ADDRESS)->Value==0);
  Cases++;
}
static void Repeated(void) {
  ResetState();assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  unsigned Before=Writes,BeforeEnables=Enables;
  assert(LaurelUsbHostPrepare()==EFI_ALREADY_STARTED);
  assert(Writes==Before && Enables==BeforeEnables);
  assert(Reg(LAUREL_USB_STATE_ADDRESS)->Value==LAUREL_USB_READY);
  LaurelUsbHostCleanup();Restored();assert(Otg==0);
  Before=Writes;LaurelUsbHostCleanup();assert(Writes==Before);Cases++;
}
static void TypecMatrix(void) {
  for (unsigned V=0;V<256;V++) {
    ResetState();Typec=(UINT8)V;
    BOOLEAN Ready=(V&0x50)==0x40;
    EFI_STATUS Status=LaurelUsbHostPrepare();
    if (!Ready) {
      assert(EFI_ERROR(Status));assert(!Writes && !Enables && !ControllerReads);
      assert(Reg(LAUREL_USB_STATE_ADDRESS)->Value==0);
    } else { assert(Status==EFI_SUCCESS);LaurelUsbHostCleanup();Restored(); }
    Cases++;
  }
  for (unsigned V=0;V<32;V++) {
    ResetState();SourceType=(UINT8)V;
    EFI_STATUS Status=LaurelUsbHostPrepare();
    if (V!=4 && V!=8) assert(EFI_ERROR(Status) && !Writes && !Enables && !ControllerReads);
    else { assert(Status==EFI_SUCCESS);LaurelUsbHostCleanup();Restored(); }
    Cases++;
  }
  for (unsigned V=0;V<8;V++) {
    ResetState();Mode=(UINT8)V;EFI_STATUS Status=LaurelUsbHostPrepare();
    if (V&3) assert(EFI_ERROR(Status) && !Writes && !Enables && !ControllerReads);
    else { assert(Status==EFI_SUCCESS);LaurelUsbHostCleanup();Restored(); }
    Cases++;
  }
  for (unsigned V=0;V<256;V++) {
    ResetState();AttachState=(UINT8)V;
    EFI_STATUS Status=LaurelUsbHostPrepare();
    if (V&0x20) { assert(Status==EFI_SUCCESS);LaurelUsbHostCleanup();Restored(); }
    else assert(Status==EFI_ACCESS_DENIED && !Writes && !ControllerReads && !Enables);
    Cases++;
  }
  ResetState();Subtype=0x24;
  assert(LaurelUsbHostPrepare()==EFI_UNSUPPORTED && !Writes && !ControllerReads && !Enables);Cases++;
}
static void FailureMatrix(void) {
  ResetState();LocateStatus=EFI_NOT_FOUND;
  assert(LaurelUsbHostPrepare()==EFI_NOT_FOUND && !Writes && !Reads);Cases++;
  for (unsigned I=1;I<=6;I++) {
    ResetState();FailRead=I;
    assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Writes && !Enables);Cases++;
  }
  for (unsigned I=1;I<5;I++) for (unsigned J=0;J<4;J++) {
    static UINT32 Values[]={0,0x80000000,0x80000001,0xFFFFFFFF};
    ResetState();Regs[I].Value=Values[J];
    assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Writes && !ControllerReads);Cases++;
  }
  const REG Bad[]={{0x0141A004,0},{0x0141A004,1},{0x0141A004,0x80000001},
                   {0x016130B4,1},{0x04E0C120,0},{0x04E0C110,0x2800},
                   {0x04E0C200,0x80000140}};
  for (unsigned I=0;I<sizeof(Bad)/sizeof(Bad[0]);I++) {
    ResetState();Reg(Bad[I].Address)->Value=Bad[I].Value;
    assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Writes && !Enables);Cases++;
  }
  ResetState();Reg(0x04E0C70C)->Value=0;
  assert(LaurelUsbHostPrepare()==EFI_TIMEOUT && !Enables);Restored();Cases++;
  ResetState();FailEnable=1;
  assert(EFI_ERROR(LaurelUsbHostPrepare()) && Otg==0);Restored();Cases++;
  ResetState();Otg=0xA1;assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  LaurelUsbHostCleanup();assert(Otg==0xA1 && !Disables);Restored();Cases++;
  ResetState();Reg(0x04E0C110)->Value=0x1000;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS);LaurelUsbHostCleanup();
  assert(Reg(0x04E0C110)->Value==0x1000 && !Otg);Cases++;
  ResetState();Reg(0x04E0C704)->Value=0;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS);LaurelUsbHostCleanup();
  assert(Reg(0x04E0C704)->Value==0 && !Otg);Cases++;
  ResetState();FailEnable=FailDisable=1;
  assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && mUsbChanged);
  assert(Reg(LAUREL_USB_STATE_ADDRESS)->Value==0);
  FailDisable=0;LaurelUsbHostCleanup();Restored();assert(!Otg);Cases++;
}
static void CapMatrix(void) {
  const UINT32 Caps[]={0,0xFFFF0040,0x009F0040,0x01210040,0x01000000,0x0100001F,0x01000081};
  for (unsigned I=0;I<sizeof(Caps)/sizeof(Caps[0]);I++) {
    ResetState();Reg(0x04E00000)->Value=Caps[I];
    assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables);Restored();Cases++;
  }
  ResetState();Reg(0x04E00004)->Value=0;
  assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables);Restored();Cases++;
  const UINT32 Params[]={0x02000020,0x02000100,0x0207FF20,0x00000120,0x11000120};
  for (unsigned I=0;I<sizeof(Params)/sizeof(Params[0]);I++) {
    ResetState();Reg(0x04E00004)->Value=Params[I];
    assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables);Restored();Cases++;
  }
  const UINT32 Offsets[]={0,0x40,0x8000,0xFFFFFFFC};
  for (unsigned I=0;I<sizeof(Offsets)/sizeof(Offsets[0]);I++) {
    for (unsigned J=0;J<2;J++) {
      ResetState();Reg(J?0x04E00018:0x04E00014)->Value=Offsets[I];
      assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables);Restored();Cases++;
    }
  }
  ResetState();Reg(0x04E00014)->Value=0x2000;
  assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables);Restored();Cases++;
}
static void CleanupFailure(void) {
  ResetState();assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  FailDisable=1;LaurelUsbHostCleanup();
  assert(Otg==1 && mUsbChanged && Reg(LAUREL_USB_STATE_ADDRESS)->Value==0);
  FailDisable=0;LaurelUsbHostCleanup();
  assert(Otg==0 && !mUsbChanged);Restored();Cases++;
  ResetState();Reg(0x0141D008)->Value=0x80000000;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  unsigned Before=Writes;NativeStopStatus=EFI_DEVICE_ERROR;
  assert(LaurelUsbHostCleanup()==EFI_DEVICE_ERROR && mUsbChanged && mClockChanges);
  assert(Writes==Before && !Disables && Otg==1);
  NativeStopStatus=EFI_SUCCESS;
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS && !mClockChanges && !Otg);Cases++;
}
static void DrpCases(void) {
  ResetState();Mode=2;Typec=0x82;SourceType=0;DrpAttach=1;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS && DrpEnables==1 && Mode==0 && Otg==1);
  LaurelUsbHostCleanup();Restored();assert(Mode==2 && !Otg && DrpRestores==1);Cases++;
  ResetState();Mode=2;Typec=0x82;SourceType=0;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Enables && !Writes && Mode==2);
  assert(DrpEnables==1 && DrpRestores==1);Cases++;
  ResetState();Mode=2;Typec=0x82;SourceType=0;DrpFails=1;
  assert(LaurelUsbHostPrepare()==EFI_ACCESS_DENIED && !Enables && Mode==2 && !mTypecChanged);Cases++;
  ResetState();Mode=2;Typec=0x82;SourceType=0;DrpAttach=1;Regs[1].Value=0;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Enables && Mode==2 && !mTypecChanged);Cases++;
  ResetState();Mode=2;Typec=0x82;SourceType=0;DrpRestoreFails=1;
  assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && mTypecChanged && !Enables);
  assert(LaurelUsbHostPrepare()==EFI_ALREADY_STARTED);
  DrpRestoreFails=0;LaurelUsbHostCleanup();assert(!mTypecChanged && Mode==2);Cases++;
}
static void ClockCases(void) {
  // HS-only clock switching preserves unrelated bits and restores its snapshot.
  ResetState();assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  assert(Reg(0x04EF8808)->Value==0xA5A50009 && mHsClockChanged);
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS && Reg(0x04EF8808)->Value==0xA5A50000);
  assert(!mHsClockChanged);Cases++;
  ResetState();Reg(0x04EF8808)->Value=0xA5A50009;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS && !mHsClockChanged);
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS && Reg(0x04EF8808)->Value==0xA5A50009);Cases++;
  ResetState();Reg(0x04EF8808)->Value=MAX_UINT32;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Enables && !mHsClockChanged);Cases++;

  for(unsigned F=1;F<=3;F++) {
    ResetState();HsFail=F;
    assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !Enables && !mHsClockChanged);
    assert(Reg(0x04EF8808)->Value==0xA5A50000 && !mUsbChanged);Cases++;
  }
  ResetState();assert(LaurelUsbHostPrepare()==EFI_SUCCESS);HsFail=4;
  assert(LaurelUsbHostCleanup()==EFI_DEVICE_ERROR && mHsClockChanged && mUsbChanged);
  HsFail=0;assert(LaurelUsbHostCleanup()==EFI_SUCCESS && !mHsClockChanged && !mUsbChanged);
  assert(Reg(0x04EF8808)->Value==0xA5A50000);Cases++;
  // Model independent read-only halt fields rather than echoing written data.
  ResetState();Reg(0x0141D008)->Value=0x80000000;
  Reg(0x0141A010)->Value=0x90002221;
  Reg(0x0141A01C)->Value=InitialRoot=0x80000000;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS && Otg==1 && mClockChanges==3);
  assert((Reg(0x0141D008)->Value&0x80000001)==1);
  assert((Reg(0x0141A010)->Value&0x80000001)==1);
  assert(Reg(0x0141A020)->Value==0x108); // mux/divider never touched
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS && !mClockChanges && !Otg);
  assert(Reg(0x0141D008)->Value==0x80000000);
  assert((Reg(0x0141A01C)->Value&2)==0);Cases++;
  ResetState();Reg(0x0141A010)->Value=0x80000000;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS && (mClockChanges&4));
  assert(LaurelUsbHostCleanup()==EFI_SUCCESS && !mClockChanges);
  assert((Reg(0x0141A010)->Value&1)==0);Cases++;
  for (unsigned F=1;F<=4;F<<=1) {
    ResetState();ClockFailures=F;Reg(0x0141D008)->Value=0x80000000;
    Reg(0x0141A010)->Value=0x90002221;Reg(0x0141A01C)->Value=InitialRoot=0x80000000;
    assert(LaurelUsbHostPrepare()==EFI_TIMEOUT && !ControllerReads && !Enables);
    assert(!mClockChanges && (Reg(0x0141D008)->Value&1)==0);
    assert((Reg(0x0141A01C)->Value&2)==0);Cases++;
  }
  const UINT32 BadCfg[]={0x700,0x300,0x1108,0x2108,0x3108,0xFFFFFFFF};
  for (unsigned I=0;I<sizeof(BadCfg)/sizeof(BadCfg[0]);I++) {
    ResetState();Reg(0x0141D008)->Value=0x80000000;Reg(0x0141A020)->Value=BadCfg[I];
    assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Writes && !ControllerReads && !Enables);Cases++;
  }
  ResetState();Reg(0x0141D008)->Value=0x80000000;Reg(0x0141A01C)->Value=1;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Writes && !ControllerReads);Cases++;
  ResetState();Reg(0x0141D008)->Value=0x80000000;Reg(0x04E0C120)->Value=0;
  assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !Enables && !mClockChanges);
  assert(Reg(0x0141D008)->Value==0x80000000);Cases++;
  ResetState();Reg(0x0141D008)->Value=0x80000000;
  assert(LaurelUsbHostPrepare()==EFI_SUCCESS);
  IgnoreClockRestore=1;
  assert(LaurelUsbHostCleanup()==EFI_DEVICE_ERROR && mClockChanges && !Otg);
  assert(LaurelUsbHostPrepare()==EFI_ALREADY_STARTED);
  IgnoreClockRestore=0;assert(LaurelUsbHostCleanup()==EFI_SUCCESS && !mClockChanges);Cases++;
}
int main(int Argc,char **Argv) {
  assert(sizeof(UINTN)==8 && sizeof(EFI_STATUS)==8);
  assert(EFI_ERROR(EFI_DEVICE_ERROR));
  const char *ModeName=Argc>1?Argv[1]:"all";
  if (!strcmp(ModeName,"smoke") || !strcmp(ModeName,"all")) Smoke();
  if (!strcmp(ModeName,"repeat") || !strcmp(ModeName,"all")) Repeated();
  if (!strcmp(ModeName,"typec") || !strcmp(ModeName,"all")) TypecMatrix();
  if (!strcmp(ModeName,"failures") || !strcmp(ModeName,"all")) FailureMatrix();
  if (!strcmp(ModeName,"caps") || !strcmp(ModeName,"all")) CapMatrix();
  if (!strcmp(ModeName,"cleanup-error") || !strcmp(ModeName,"all")) CleanupFailure();
  if (!strcmp(ModeName,"drp") || !strcmp(ModeName,"all")) DrpCases();
  if (!strcmp(ModeName,"clocks") || !strcmp(ModeName,"all")) ClockCases();
  assert(Cases>0);printf("[LAUREL USB HARNESS PASS] %s cases=%u pointer=%zu EFI_STATUS=%zu\n",
                           ModeName,Cases,sizeof(void*),sizeof(EFI_STATUS));
  return 0;
}
