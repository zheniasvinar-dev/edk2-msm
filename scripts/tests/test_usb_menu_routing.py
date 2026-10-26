"""Execute the actual option callback: diagnostics must not launch Windows."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from firmware_harness import ROOT


class UsbMenuRouting(unittest.TestCase):
    def test_actual_callback_routes_and_failures(self):
        source=(ROOT/'GPLDrivers/Application/LaurelMenu/Profile.c').read_text()
        body=source[source.index('STATIC int RunUsbOption'):source.index('\n#endif',source.index('STATIC int RunUsbOption'))]
        harness=r'''
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#undef NULL
#include <Uefi.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
typedef struct { char ident[64],key[128]; } boot_config;
typedef int boot_main(boot_config *);
static unsigned Probes,Prepares,Cleanups,Boots,Stalls,FailCleanup;
static EFI_STATUS PrepareStatus;
static bool Flag,Prepared;
static int RunUsbDiagnostic(void) {Probes++;return 42;}
static bool confd_get_boolean_base(const char *Base,const char *Key,bool Default) {
 assert(strcmp(Base,"boot.configs.test.extra")==0);
 assert(strcmp(Key,"laurel_usb_host")==0 && !Default);return Flag;
}
static EFI_STATUS LaurelUsbHostPrepare(void) {Prepares++;Prepared=!EFI_ERROR(PrepareStatus);return PrepareStatus;}
static EFI_STATUS LaurelUsbHostCleanup(void) {
 Cleanups++;Prepared=false;return Cleanups==FailCleanup?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
static int Original(boot_config *Config) {(void)Config;Boots++;return 17;}
static boot_main *mOriginalUefiOption=Original;
static EFI_STATUS EFIAPI Stall(UINTN Us){assert(Us==8000000);Stalls++;return EFI_SUCCESS;}
static EFI_BOOT_SERVICES Services={.Stall=Stall};
EFI_BOOT_SERVICES *gBS=&Services;
UINTN EFIAPI Print(const CHAR16 *Format,...){(void)Format;return 0;}
'''+body+r'''
static boot_config Config;
static void Reset(const char *Id) {
 Probes=Prepares=Cleanups=Boots=Stalls=FailCleanup=0;Flag=Prepared=false;PrepareStatus=EFI_SUCCESS;
 strcpy(Config.ident,Id);strcpy(Config.key,"boot.configs.test.extra");
}
int main(void) {
 Reset("usb-diagnostics");assert(RunUsbOption(&Config)==42 && Probes==1 && !Prepares && !Boots);
 Reset("winpe-usb");assert(RunUsbOption(&Config)==17 && Prepares==1 && Boots==1 && Cleanups==2);
 Reset("winpe");assert(RunUsbOption(&Config)==17 && !Prepares && Boots==1 && Cleanups==1);
 Reset("custom");Flag=true;assert(RunUsbOption(&Config)==17 && Prepares==1 && Boots==1);
 Reset("winpe-usb");FailCleanup=1;assert(RunUsbOption(&Config)==-1 && !Prepares && !Boots && Stalls==1);
 Reset("winpe-usb");PrepareStatus=EFI_NOT_READY;assert(RunUsbOption(&Config)==-1 && Prepares==1 && !Boots && Stalls==1);
 Reset("winpe-usb");FailCleanup=2;assert(RunUsbOption(&Config)==-1 && Boots==1 && Stalls==1);
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory);(p/'test.c').write_text(harness)
            subprocess.run(['gcc-15','-std=gnu11','-O2','-fshort-wchar','-Wall','-Wextra','-Werror',
                '-fsanitize=address,undefined','-I'+str(ROOT/'Common/edk2/MdePkg/Include'),
                '-I'+str(ROOT/'Common/edk2/MdePkg/Include/X64'),str(p/'test.c'),'-o',str(p/'test')],
                check=True,capture_output=True,text=True)
            subprocess.run([str(p/'test')],check=True,capture_output=True,text=True)
