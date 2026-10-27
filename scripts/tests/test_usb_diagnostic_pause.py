"""Exercise the real pause: USB key ownership, disconnect and physical exit."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from firmware_harness import ROOT


class DiagnosticPause(unittest.TestCase):
    def test_usb_keys_do_not_fall_through_into_an_os(self):
        text=(ROOT/'GPLDrivers/Application/LaurelMenu/Profile.c').read_text()
        code=text[text.index('STATIC VOID WaitForUsbDiagnostic'):text.index('STATIC int RunUsbDiagnostic')]
        harness=r'''
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/UsbIo.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
EFI_GUID gEfiSimpleTextInProtocolGuid={.Data1=1},gEfiUsbIoProtocolGuid={.Data1=2};
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL Board,Usb,Splitter;
static EFI_USB_IO_PROTOCOL Io;
static EFI_STATUS LaurelUsbNativeReport(void) {return EFI_SUCCESS;}
static unsigned Mode,CurrentTpl,Polls,UsbReads,Resets,Freed,Keys,SplitterReads;
static EFI_TPL EFIAPI Raise(EFI_TPL New) {unsigned old=CurrentTpl;assert(New==TPL_NOTIFY);CurrentTpl=New;return old;}
static VOID EFIAPI Restore(EFI_TPL Old) {assert(CurrentTpl==TPL_NOTIFY);CurrentTpl=Old;}
static EFI_STATUS EFIAPI Handle(EFI_HANDLE H,EFI_GUID *G,VOID **Out) {
 assert(CurrentTpl==TPL_NOTIFY);
 if(H==(VOID *)2 && Mode==2 && Polls>=2)return EFI_UNSUPPORTED; // Unplugged.
 if(G->Data1==2) {if(H!=(VOID *)2)return EFI_UNSUPPORTED;*Out=&Io;return EFI_SUCCESS;}
 assert(G->Data1==1);*Out=H==(VOID *)1?&Board:H==(VOID *)2?&Usb:&Splitter;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Locate(EFI_LOCATE_SEARCH_TYPE Search,EFI_GUID *G,VOID *Key,UINTN *N,EFI_HANDLE **H) {
 assert(!CurrentTpl && Search==ByProtocol && G->Data1==1 && !Key);
 if(Mode==1){*N=0;*H=NULL;return EFI_NOT_FOUND;}
 *N=3;*H=malloc(3*sizeof(**H));assert(*H);
 (*H)[0]=(VOID *)3;(*H)[1]=(VOID *)1;(*H)[2]=(VOID *)2;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Reset(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This,BOOLEAN Extended) {
 assert(CurrentTpl==TPL_NOTIFY && !Extended && This);Resets++;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Read(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This,EFI_INPUT_KEY *Key) {
 assert(CurrentTpl==TPL_NOTIFY);memset(Key,0,sizeof(*Key));
 if(This==&Splitter){SplitterReads++;assert(0);}
 if(This==&Usb) {
  UsbReads++;
  if(!Keys){Keys++;Key->ScanCode=Mode==3?SCAN_ESC:Mode==4?0:SCAN_UP;
    Key->UnicodeChar=Mode==4?CHAR_CARRIAGE_RETURN:0;return EFI_SUCCESS;}
 } else if(Polls>=3){Key->UnicodeChar=CHAR_CARRIAGE_RETURN;return EFI_SUCCESS;}
 return EFI_NOT_READY;
}
static EFI_STATUS EFIAPI Stall(UINTN Us){assert(!CurrentTpl && (Us==20000 || Us==3000000));Polls++;assert(Polls<10);return EFI_SUCCESS;}
static EFI_BOOT_SERVICES Bs={.HandleProtocol=Handle,.LocateHandleBuffer=Locate,.RaiseTPL=Raise,.RestoreTPL=Restore,.Stall=Stall};
static EFI_SYSTEM_TABLE St;
EFI_BOOT_SERVICES *gBS=&Bs;EFI_SYSTEM_TABLE *gST=&St;
VOID EFIAPI FreePool(VOID *P){assert(!CurrentTpl && P);free(P);Freed++;}
UINTN EFIAPI Print(CONST CHAR16 *Format,...){assert(!CurrentTpl);(void)Format;return 0;}
'''+code+r'''
int main(void) {
 Board.Reset=Usb.Reset=Splitter.Reset=Reset;Board.ReadKeyStroke=Usb.ReadKeyStroke=Splitter.ReadKeyStroke=Read;St.ConIn=&Splitter;
 for(Mode=0;Mode<5;Mode++) {
  CurrentTpl=Polls=UsbReads=Resets=Freed=Keys=SplitterReads=0;
  WaitForUsbDiagnostic();assert(!CurrentTpl && !SplitterReads);
  if(Mode==1)assert(!UsbReads && Polls==1 && !Freed);
  else {assert(Keys==1 && Resets==3 && Freed==1);if(Mode!=3)assert(Polls>=3);}
 }
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as temporary:
            p=Path(temporary);(p/'test.c').write_text(harness)
            subprocess.run(['gcc-15','-std=gnu11','-O2','-fshort-wchar','-Wall','-Wextra','-Werror',
                '-DEFIAPI=__attribute__((ms_abi))','-fsanitize=address,undefined',
                '-I'+str(ROOT/'Common/edk2/MdePkg/Include'),
                '-I'+str(ROOT/'Common/edk2/MdePkg/Include/X64'),str(p/'test.c'),'-o',str(p/'test')],
                check=True,capture_output=True,text=True)
            subprocess.run([str(p/'test')],check=True,capture_output=True,text=True,timeout=10)
