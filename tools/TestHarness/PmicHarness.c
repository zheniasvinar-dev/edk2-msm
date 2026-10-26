// SPDX-License-Identifier: GPL-2.0-only
// Production driver included unchanged with EDK2 ABI; simulated SPMI channels.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/LaurelPmic.h>

static UINT8 Typec, Mode, SourceType, Otg, Owner, Pending;
static UINT8 UsbIn, OtgConfig, TypecOwner, RolePending;
static UINT8 AttachState, Subtype;
static UINT16 Offset[4];
static unsigned RoleWrites, OtgWrites;
static unsigned Writes, ReadCommands, Delays, Cases, MissingMap, FailRead;
static UINT32 ReadStatus, WriteStatus;
static BOOLEAN BadReadback;
static EFI_TPL CurrentTpl;
static EFI_TPL EFIAPI Raise(EFI_TPL New) {
  EFI_TPL Old=CurrentTpl;assert(New>=Old);CurrentTpl=New;return Old;
}
static VOID EFIAPI Restore(EFI_TPL Old) { assert(Old<=CurrentTpl);CurrentTpl=Old; }
static EFI_BOOT_SERVICES Services={.RaiseTPL=Raise,.RestoreTPL=Restore};
EFI_BOOT_SERVICES *gBS=&Services;
EFI_GUID gLaurelPmicProtocolGuid={0};
EFI_GUID gEfiSimpleTextInProtocolGuid={0};
EFI_GUID gEfiDevicePathProtocolGuid={0};
EFI_GUID gEfiEventExitBootServicesGuid={0};

UINT32 EFIAPI MmioRead32(UINTN Address) {
  assert(CurrentTpl==TPL_NOTIFY);
  if (Address>=0x01C40900 && Address<0x01C41100) {
    UINTN Apid=(Address-0x01C40900)/4;
    if (MissingMap==1 || (MissingMap==2 && Apid==7)) return 0;
    return Apid==7?(0x211U<<8):Apid==9?(0x215U<<8):Apid==11?(0x213U<<8):Apid==13?(0x201U<<8):0;
  }
  if (Address>=0x01C0A700 && Address<0x01C0AF00)
    return ((Address-0x01C0A700)/4)==7?Owner:((Address-0x01C0A700)/4)==9?TypecOwner:0;
  if (Address==0x01E70008 || Address==0x01E90008) return WriteStatus;
  for (unsigned I=0;I<4;I++) {
    UINTN Base=0x03E00000+0x80*(7+2*I);
    if (Address==Base+8) return FailRead==ReadCommands?3:ReadStatus;
    if (Address==Base+0x18) {
      if (!I) {
        if (Offset[I]==0x53) return OtgConfig;
        assert(Offset[I]==0x40);return BadReadback && Writes?(Otg^1U):Otg;
      }
      if (I==2) { assert(Offset[I]==0x10);return UsbIn; }
      if (I==3) { assert(Offset[I]==5);return Subtype; }
      if (Offset[I]==0x0B) return Typec;
      if (Offset[I]==9) return AttachState;
      if (Offset[I]==0x44) return Mode;
      assert(Offset[I]==8);return SourceType;
    }
  }
  fprintf(stderr,"Unknown PMIC read %llx\n",(unsigned long long)Address);abort();
}
UINT32 EFIAPI MmioWrite32(UINTN Address,UINT32 Value) {
  assert(CurrentTpl==TPL_NOTIFY);
  for (unsigned I=0;I<4;I++) if (Address==0x03E00000+0x80*(7+2*I)) {
    assert((Value & 0xF8000000U)==(1U<<27));
    assert((Value&0xF)==0);Offset[I]=(UINT16)((Value>>4)&0xFF);
    ReadCommands++;return Value;
  }
  if (Address==0x01E90010 || Address==0x01E90000) {
    assert(TypecOwner==0);
    if (Address==0x01E90010) RolePending=(UINT8)Value;
    else { assert(Value==0x440);Mode=RolePending;RoleWrites++; }
  } else if (Address==0x01E70010) { assert(Owner==0);Pending=(UINT8)Value; }
  else {
    assert(Owner==0 && Address==0x01E70000 && Value==0x400);
    // A timeout/error can occur after the PMIC accepted a write.
    Otg=Pending;OtgWrites++;
  }
  Writes++;return Value;
}
UINTN EFIAPI MicroSecondDelay(UINTN Us) { assert(Us==1);Delays++;return Us; }

#include "../../GPLDrivers/Drivers/LaurelButtonsDxe/LaurelButtons.c"

static void ResetState(void) {
  Typec=0x49;Mode=0;SourceType=8;Otg=0xA0;Owner=0;Pending=0;
  Writes=ReadCommands=Delays=MissingMap=FailRead=0;
  CurrentTpl=TPL_APPLICATION;ReadStatus=WriteStatus=1;BadReadback=FALSE;mStopped=FALSE;
  UsbIn=OtgConfig=TypecOwner=RolePending=0;RoleWrites=OtgWrites=0;
  AttachState=0x20;Subtype=0x25;
}
static void TypecMatrix(void) {
  for (unsigned V=0;V<256;V++) {
    ResetState();Typec=(UINT8)V;
    BOOLEAN Ready=(V&0x50)==0x40;
    EFI_STATUS Status=SetOtg(TRUE);
    if (Ready) assert(Status==EFI_SUCCESS && Writes==2 && Otg==0xA1);
    else assert(EFI_ERROR(Status) && !Writes && Otg==0xA0);
    assert(CurrentTpl==TPL_APPLICATION);Cases++;
  }
  for (unsigned V=0;V<32;V++) {
    ResetState();SourceType=(UINT8)V;
    EFI_STATUS Status=SetOtg(TRUE);
    if (V==4 || V==8) assert(Status==EFI_SUCCESS && Otg==0xA1);
    else assert(EFI_ERROR(Status) && !Writes && Otg==0xA0);
    assert(CurrentTpl==TPL_APPLICATION);Cases++;
  }
  for (unsigned V=0;V<8;V++) {
    ResetState();Mode=(UINT8)V;EFI_STATUS Status=SetOtg(TRUE);
    if (V&3) assert(Status==EFI_ACCESS_DENIED && !Writes);
    else assert(Status==EFI_SUCCESS && Otg==0xA1);
    Cases++;
  }
  for (unsigned V=0;V<256;V++) {
    ResetState();AttachState=(UINT8)V;
    EFI_STATUS Status=SetOtg(TRUE);
    if (V&0x20) assert(Status==EFI_SUCCESS && OtgWrites==1);
    else assert(Status==EFI_ACCESS_DENIED && !Writes);
    Cases++;
  }
  ResetState();Subtype=0x24;assert(SetOtg(TRUE)==EFI_ACCESS_DENIED && !Writes);Cases++;
  ResetState();UsbIn=0x10;assert(SetOtg(TRUE)==EFI_ACCESS_DENIED && !Writes);Cases++;
  ResetState();UsbIn=8;assert(SetOtg(TRUE)==EFI_ACCESS_DENIED && !Writes);Cases++;
  ResetState();OtgConfig=2;assert(SetOtg(TRUE)==EFI_ACCESS_DENIED && !Writes);Cases++;
}
static void OwnerMatrix(void) {
  for (unsigned V=0;V<8;V++) {
    ResetState();Owner=(UINT8)V;
    EFI_STATUS Status=SetOtg(TRUE);
    if (V==0) assert(Status==EFI_SUCCESS && Writes==2);
    else assert(Status==EFI_ACCESS_DENIED && !Writes);
    assert(CurrentTpl==TPL_APPLICATION);Cases++;
  }
  ResetState();MissingMap=1;
  assert(SetOtg(TRUE)==EFI_NOT_FOUND && !Writes && CurrentTpl==TPL_APPLICATION);Cases++;
  ResetState();MissingMap=2;
  assert(SetOtg(TRUE)==EFI_NOT_FOUND && !Writes && CurrentTpl==TPL_APPLICATION);Cases++;
}
static void ErrorMatrix(void) {
  for (unsigned V=0;V<16;V++) {
    ResetState();WriteStatus=V;EFI_STATUS Status=SetOtg(TRUE);
    assert(V==1?Status==EFI_SUCCESS:EFI_ERROR(Status));
    assert(CurrentTpl==TPL_APPLICATION && Delays<=1000);Cases++;
  }
  for (unsigned I=1;I<=9;I++) {
    ResetState();FailRead=I;
    assert(SetOtg(TRUE)==EFI_DEVICE_ERROR);
    assert(CurrentTpl==TPL_APPLICATION);
    if (I<9) assert(!Writes);
    Cases++;
  }
  ResetState();ReadStatus=0;
  assert(SetOtg(TRUE)==EFI_TIMEOUT && !Writes && Delays==1000);Cases++;
  ResetState();BadReadback=TRUE;
  assert(SetOtg(TRUE)==EFI_DEVICE_ERROR && CurrentTpl==TPL_APPLICATION);Cases++;
}
static void DisableMatrix(void) {
  for (unsigned V=0;V<256;V++) {
    ResetState();Typec=(UINT8)V;Otg=0xA1;
    assert(SetOtg(FALSE)==EFI_SUCCESS && Otg==0xA0 && CurrentTpl==TPL_APPLICATION);Cases++;
  }
  ResetState();mStopped=TRUE;
  assert(SetOtg(TRUE)==EFI_UNSUPPORTED && !Writes);Cases++;
  ResetState();UINT8 V;
  assert(PmicRead(16,0x1140,&V)==EFI_INVALID_PARAMETER);
  assert(PmicRead(2,0x1140,NULL)==EFI_INVALID_PARAMETER && CurrentTpl==TPL_APPLICATION);Cases++;
  mStopped=TRUE;assert(PmicRead(2,0x1140,&V)==EFI_INVALID_PARAMETER);Cases++;
  assert(ReadByte(MAX_APIDS,0x1140,&V)==EFI_INVALID_PARAMETER);
  assert(ReadByte(7,0x1140,NULL)==EFI_INVALID_PARAMETER);Cases++;
}
static void DrpMatrix(void) {
  ResetState();Mode=0xE2;Typec=0x82;SourceType=0;
  assert(SetDrp(TRUE)==EFI_SUCCESS && Mode==0xE0 && RoleWrites==1 && !OtgWrites);
  assert(SetOtg(TRUE)==EFI_ACCESS_DENIED && !OtgWrites); // unattached/non-source guard remains active
  assert(SetDrp(FALSE)==EFI_SUCCESS && Mode==0xE2 && RoleWrites==2 && !OtgWrites);Cases++;
  for (unsigned I=0;I<6;I++) {
    ResetState();Mode=2;Typec=0x82;
    switch(I) { case 0:UsbIn=0x10;break;case 1:UsbIn=8;break;case 2:OtgConfig=2;break;
      case 3:Otg|=1;break;case 4:Typec=0x09;break;case 5:Typec=0x10;break; }
    assert(SetDrp(TRUE)==EFI_ACCESS_DENIED && !Writes && CurrentTpl==TPL_APPLICATION);Cases++;
  }
  ResetState();Mode=2;Typec=0x82;TypecOwner=3;
  assert(SetDrp(TRUE)==EFI_ACCESS_DENIED && !Writes && CurrentTpl==TPL_APPLICATION);Cases++;
  ResetState();Mode=2;Subtype=0x24;
  assert(SetDrp(TRUE)==EFI_UNSUPPORTED && !Writes);Cases++;
  for (unsigned I=1;I<=8;I++) {
    ResetState();Mode=2;Typec=0x82;FailRead=I;
    assert(SetDrp(TRUE)==EFI_DEVICE_ERROR && CurrentTpl==TPL_APPLICATION);
    if (I<8) assert(!Writes);
    Cases++;
  }
  ResetState();Mode=2;Typec=0x82;WriteStatus=0;
  assert(SetDrp(TRUE)==EFI_TIMEOUT && !OtgWrites && CurrentTpl==TPL_APPLICATION);Cases++;
}
int main(int Argc,char **Argv) {
  assert(sizeof(EFI_STATUS)==8 && EFI_ERROR(EFI_DEVICE_ERROR));
  const char *Group=Argc>1?Argv[1]:"all";
  if (!strcmp(Group,"typec") || !strcmp(Group,"all")) TypecMatrix();
  if (!strcmp(Group,"owner") || !strcmp(Group,"all")) OwnerMatrix();
  if (!strcmp(Group,"errors") || !strcmp(Group,"all")) ErrorMatrix();
  if (!strcmp(Group,"disable") || !strcmp(Group,"all")) DisableMatrix();
  if (!strcmp(Group,"drp") || !strcmp(Group,"all")) DrpMatrix();
  assert(Cases>0);printf("[LAUREL PMIC HARNESS PASS] %s cases=%u EFI_STATUS=%zu\n",Group,Cases,sizeof(EFI_STATUS));
  return 0;
}
