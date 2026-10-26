"""Test the actual restricted SPMI write path, EE permissions and readback."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class PmicOtgTests(unittest.TestCase):
    def test_actual_pmic_guard_mask_owner_timeout_and_readback(self):
        source = (ROOT/'GPLDrivers/Drivers/LaurelButtonsDxe/LaurelButtons.c').read_text()
        implementation = source[source.index('STATIC EFI_STATUS EFIAPI PmicRead'):
                                source.index('STATIC LAUREL_PMIC_PROTOCOL mPmic')]
        harness = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t UINT8,BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef size_t UINTN,EFI_TPL;
typedef int EFI_STATUS;
#define STATIC static
#define EFIAPI
#define EFI_SUCCESS 0
#define EFI_UNSUPPORTED -3
#define EFI_INVALID_PARAMETER -2
#define EFI_ACCESS_DENIED -15
#define EFI_DEVICE_ERROR -7
#define EFI_TIMEOUT -18
#define EFI_ERROR(s) ((s)<0)
#define TPL_NOTIFY 16
#define SPMI_CONFIG 0x01c0a000
static unsigned mStopped,typec,owner,writes,timeout_mode,fail_mode,bad_readback,delays;
static UINT8 pmic_value;
static EFI_TPL tpl;
static EFI_TPL raise(EFI_TPL t) {EFI_TPL old=tpl;tpl=t;return old;}
static void restore(EFI_TPL t) {tpl=t;}
static struct {EFI_TPL (*RaiseTPL)(EFI_TPL);void (*RestoreTPL)(EFI_TPL);} services={raise,restore},*gBS=&services;
static EFI_STATUS FindApid(UINT16 ppid,UINT16 *apid) {
 assert(ppid==0x215 || ppid==0x211);*apid=7;return 0;
}
static EFI_STATUS ReadByte(UINT16 apid,UINT16 address,UINT8 *value) {
 assert(apid==7);
 if(address==0x150b)*value=(UINT8)typec;
 else {assert(address==0x1140);*value=bad_readback && writes?0xa0:pmic_value;}
 return 0;
}
static UINT32 MmioRead32(UINTN address) {
 if(address==SPMI_CONFIG+0x700+4*7)return owner;
 assert(address==0x01e00000+0x10000*7+8);
 return timeout_mode?0:fail_mode?3:1;
}
static void MmioWrite32(UINTN address,UINT32 value) {
 assert(tpl==TPL_NOTIFY && owner==0);
 if(address==0x01e00000+0x10000*7+0x10){
   assert((value&~1U)==0xa0);pmic_value=(UINT8)value;
 }else{assert(address==0x01e00000+0x10000*7 && value==0x400);}
 writes++;
}
static void MicroSecondDelay(UINTN us){assert(us==1);delays++;}
'''
        harness += implementation
        harness += r'''
static void reset(void){mStopped=0;typec=0x49;owner=writes=timeout_mode=fail_mode=bad_readback=delays=0;pmic_value=0xa0;tpl=0;}
int main(void){
 UINT8 v;
 reset();typec=0x09;assert(SetOtg(1)==EFI_ACCESS_DENIED && !writes && tpl==0);
 reset();typec=0;assert(SetOtg(1)==EFI_ACCESS_DENIED && !writes);
 reset();owner=3;assert(SetOtg(1)==EFI_ACCESS_DENIED && !writes && tpl==0);
 reset();assert(SetOtg(1)==0 && pmic_value==0xa1 && writes==2 && tpl==0);
 typec=0x09;assert(SetOtg(0)==0 && pmic_value==0xa0 && tpl==0);
 reset();timeout_mode=1;assert(SetOtg(1)==EFI_TIMEOUT && delays==1000 && tpl==0);
 reset();fail_mode=1;assert(SetOtg(1)==EFI_DEVICE_ERROR && tpl==0);
 reset();bad_readback=1;assert(SetOtg(1)==EFI_DEVICE_ERROR && tpl==0);
 reset();mStopped=1;assert(SetOtg(1)==EFI_UNSUPPORTED && !writes);
 reset();assert(PmicRead(16,0x1140,&v)==EFI_INVALID_PARAMETER && !writes);
 assert(PmicRead(2,0x1140,NULL)==EFI_INVALID_PARAMETER && !writes);
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)
            (path/'test.c').write_text(harness)
            result=subprocess.run(['gcc-15','-std=gnu11','-O2','-Wall','-Wextra','-Werror',
                                   str(path/'test.c'),'-o',str(path/'test')],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)
            result=subprocess.run([str(path/'test')],capture_output=True,text=True)
            self.assertEqual(result.returncode,0,result.stderr)


if __name__=='__main__':
    unittest.main()
