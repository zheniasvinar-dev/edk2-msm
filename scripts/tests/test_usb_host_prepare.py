"""Execute actual USB preparation C against controlled PMIC/MMIO responses."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class UsbHostTests(unittest.TestCase):
    def test_pc_guard_clock_guard_halt_failure_and_rollback(self):
        source = (ROOT / 'GPLDrivers/Application/LaurelMenu/UsbHost.c').read_text()
        implementation = source[source.index('#define USB_BASE'):source.rindex('#endif')]
        harness = r'''
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
typedef uint8_t UINT8,BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef size_t UINTN;
typedef void VOID;
typedef int EFI_STATUS;
#define STATIC static
#define TRUE 1
#define FALSE 0
#define EFI_SUCCESS 0
#define EFI_ACCESS_DENIED -15
#define EFI_NOT_READY -6
#define EFI_TIMEOUT -18
#define EFI_DEVICE_ERROR -7
#define EFI_ERROR(s) ((s)<0)
#define LAUREL_USB_STATE_ADDRESS 0x8ff70100U
#define LAUREL_USB_READY 0x58484349U
#define Print(...) do {} while(0)
typedef struct { EFI_STATUS (*Read)(UINT8,UINT16,UINT8*); EFI_STATUS (*SetOtg)(BOOLEAN); } LAUREL_PMIC_PROTOCOL;
static int gLaurelPmicProtocolGuid;
static UINT8 typec,otg;
static UINT32 master,sysaxi,gdsc,phypower,identity,gctl,phycfg,dctl,state,cap;
static unsigned register_reads,configuration_writes,otg_enable,otg_disable;
static int halt_ok,otg_error;
static EFI_STATUS PmicRead(UINT8 sid,UINT16 address,UINT8 *v) {
 assert(sid==2);
 if(address==0x150b)*v=typec;
 else if(address==0x1544)*v=0;
 else if(address==0x1140)*v=otg;
 else assert(0);
 return 0;
}
static EFI_STATUS PmicOtg(BOOLEAN on) {
 if(on){assert((typec&0x49)==0x49);otg_enable++;if(otg_error)return EFI_DEVICE_ERROR;otg=1;}
 else {otg_disable++;otg=0;}
 return 0;
}
static LAUREL_PMIC_PROTOCOL fake_pmic={PmicRead,PmicOtg};
static EFI_STATUS locate(void *g,void *r,void **out) {(void)g;(void)r;*out=&fake_pmic;return 0;}
static struct { EFI_STATUS (*LocateProtocol)(void*,void*,void**); } services={locate},*gBS=&services;
static UINT32 MmioRead32(UINTN address) {
 register_reads++;
 switch(address){
 case 0x0141a010:return master;
 case 0x0141a014:case 0x0141a018:return 1;
 case 0x0141a080:return sysaxi;
 case 0x0141a084:case 0x0141d008:return 1;
 case 0x0141a004:return gdsc;
 case 0x04e0c120:assert(master==1);return identity;
 case 0x016130b4:return phypower;
 case 0x04e0c110:return gctl;
 case 0x04e0c200:return phycfg;
 case 0x04e0c704:return dctl;
 case 0x04e0c70c:return halt_ok?(1U<<22):0;
 case 0x04e00000:return cap;
 case 0x04e00004:return 0x02000020;
 default:assert(0);return 0;
 }
}
static void MmioWrite32(UINTN address,UINT32 value) {
 if(address==LAUREL_USB_STATE_ADDRESS){state=value;return;}
 assert((typec&0x49)==0x49 && master==1);
 configuration_writes++;
 switch(address){
 case 0x04e0c110:gctl=value;break;
 case 0x04e0c200:phycfg=value;break;
 case 0x04e0c704:dctl=value;break;
 default:assert(0);
 }
}
static void MicroSecondDelay(UINTN n) {(void)n;}
'''
        harness += implementation
        harness += r'''
static void reset(void) {
 typec=0x49;otg=0;master=sysaxi=1;gdsc=0x80000000;phypower=0x20;identity=0x5533330a;
 gctl=0x2000;phycfg=0x140;dctl=0x80000000;state=99;cap=0x01000040;
 register_reads=configuration_writes=otg_enable=otg_disable=0;halt_ok=1;otg_error=0;
 mUsbChanged=0;mUsbPmic=NULL;
}
int main(void) {
 reset();typec=0x09; // PC/charger: local sink, never source VBUS
 assert(LaurelUsbHostPrepare()==EFI_ACCESS_DENIED);
 assert(!state && !register_reads && !configuration_writes && !otg_enable);
 reset();typec=0;assert(LaurelUsbHostPrepare()==EFI_ACCESS_DENIED && !configuration_writes);
 reset();master=0x80000000;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();phypower=1;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();sysaxi=0;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();gdsc=1;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();gctl|=1U<<11;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();phycfg|=1U<<31;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();identity=0;
 assert(LaurelUsbHostPrepare()==EFI_NOT_READY && !configuration_writes && !otg_enable);
 reset();halt_ok=0;
 assert(LaurelUsbHostPrepare()==EFI_TIMEOUT && !state && !otg_enable);
 assert(gctl==0x2000 && phycfg==0x140 && dctl==0x80000000);
 reset();cap=0;
 assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !state && !otg_enable);
 assert(gctl==0x2000 && phycfg==0x140 && dctl==0x80000000);
 reset();otg_error=1;
 assert(LaurelUsbHostPrepare()==EFI_DEVICE_ERROR && !state && otg_enable==1);
 assert(gctl==0x2000 && phycfg==0x140 && dctl==0x80000000);
 reset();
 assert(LaurelUsbHostPrepare()==0 && state==LAUREL_USB_READY && otg==1);
 assert(((gctl>>12)&3)==1 && (gctl&1) && !(phycfg&0x140));
 LaurelUsbHostCleanup();
 assert(!state && !otg && gctl==0x2000 && phycfg==0x140 && dctl==0x80000000);
 reset();otg=1;
 assert(LaurelUsbHostPrepare()==0);
 LaurelUsbHostCleanup();assert(otg==1 && !otg_disable);
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'test.c').write_text(harness)
            result = subprocess.run(['gcc-15', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                                     str(path / 'test.c'), '-o', str(path / 'test')],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(path / 'test')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
