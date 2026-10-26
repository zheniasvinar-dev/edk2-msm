"""Execute actual SimpleInit key-reader guard with freed/replaced protocols."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from firmware_harness import ROOT


class KeyboardLifetime(unittest.TestCase):
    def test_removed_and_replaced_protocols_are_not_dereferenced(self):
        source=(ROOT/'GPLDrivers/Library/SimpleInit/src/gui/drivers/uefi_keyboard.c').read_text()
        body=source[source.index('struct keyboard_data{'):source.index('static void keyboard_read')]
        harness=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#undef NULL
#include <Uefi.h>
#include <Protocol/SimpleTextIn.h>
#include <Library/UefiBootServicesTableLib.h>
static EFI_TPL Tpl=TPL_APPLICATION;
static EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Current;
static unsigned Reads;
EFI_GUID gEfiSimpleTextInProtocolGuid={0};
static EFI_TPL EFIAPI Raise(EFI_TPL New){assert(New==TPL_NOTIFY);EFI_TPL Old=Tpl;Tpl=New;return Old;}
static VOID EFIAPI Restore(EFI_TPL Old){assert(Tpl==TPL_NOTIFY);Tpl=Old;}
static EFI_STATUS EFIAPI Handle(EFI_HANDLE H,EFI_GUID *G,VOID **Out){
 assert(Tpl==TPL_NOTIFY && H==(VOID *)0x6125 && G==&gEfiSimpleTextInProtocolGuid);
 *Out=Current;return Current?EFI_SUCCESS:EFI_UNSUPPORTED;
}
static EFI_STATUS EFIAPI Read(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This,EFI_INPUT_KEY *Key){
 assert(Tpl==TPL_NOTIFY && This==Current);Reads++;Key->UnicodeChar='a';return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI Changed(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This,EFI_INPUT_KEY *Key){
 (void)This;(void)Key;assert(0);return EFI_NOT_READY;
}
static EFI_BOOT_SERVICES Services={.RaiseTPL=Raise,.RestoreTPL=Restore,.HandleProtocol=Handle};
EFI_BOOT_SERVICES *gBS=&Services;
'''+body+r'''
int main(void){
 EFI_INPUT_KEY Key;bool Gone;
 Current=calloc(1,sizeof(*Current));assert(Current);Current->ReadKeyStroke=Read;
 struct keyboard_data K={.handle=(VOID *)0x6125,.kbd=Current};
 assert(keyboard_get_key(&K,&Key,&Gone)==EFI_SUCCESS && !Gone && Reads==1 && Tpl==TPL_APPLICATION);
 Current->ReadKeyStroke=Changed;
 assert(keyboard_get_key(&K,&Key,&Gone)==EFI_NOT_FOUND && Gone && Reads==1 && Tpl==TPL_APPLICATION);
 free(Current);Current=NULL; // K.kbd is intentionally dangling; ASan must stay silent.
 assert(keyboard_get_key(&K,&Key,&Gone)==EFI_NOT_FOUND && Gone && Tpl==TPL_APPLICATION);
 EFI_SIMPLE_TEXT_INPUT_PROTOCOL Other={.ReadKeyStroke=Read};Current=&Other;
 assert(keyboard_get_key(&K,&Key,&Gone)==EFI_NOT_FOUND && Gone && Reads==1);
 assert(Tpl==TPL_APPLICATION);return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory);(p/'test.c').write_text(harness)
            subprocess.run(['gcc-15','-std=gnu11','-O2','-fshort-wchar','-Wall','-Wextra','-Werror',
                '-DEFIAPI=__attribute__((ms_abi))','-fsanitize=address,undefined',
                '-I'+str(ROOT/'Common/edk2/MdePkg/Include'),
                '-I'+str(ROOT/'Common/edk2/MdePkg/Include/X64'),str(p/'test.c'),'-o',str(p/'test')],
                check=True,capture_output=True,text=True)
            subprocess.run([str(p/'test')],check=True,capture_output=True,text=True)
