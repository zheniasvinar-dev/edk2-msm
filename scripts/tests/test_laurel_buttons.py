"""Run the real PMIC observer and debouncer with simulated MMIO, without USB."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ButtonsTests(unittest.TestCase):
    def test_observer_mapping_faults_and_real_key_queue(self):
        source = (ROOT / 'GPLDrivers/Drivers/LaurelButtonsDxe/LaurelButtons.c').read_text()
        implementation = source[source.index('#define SPMI_CORE'):source.index('STATIC struct {')]
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t UINT8, BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef size_t UINTN, EFI_TPL;
typedef int EFI_STATUS;
typedef void VOID;
typedef void *EFI_EVENT;
typedef struct { UINT16 ScanCode, UnicodeChar; } EFI_INPUT_KEY;
typedef struct INPUT EFI_SIMPLE_TEXT_INPUT_PROTOCOL;
struct INPUT {
 EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, BOOLEAN);
 EFI_STATUS (*ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL *, EFI_INPUT_KEY *);
 EFI_EVENT WaitForKey;
};
#define STATIC static
#define EFIAPI
#define TRUE 1
#define FALSE 0
#define EFI_SUCCESS 0
#define EFI_INVALID_PARAMETER -2
#define EFI_DEVICE_ERROR -7
#define EFI_NOT_FOUND -14
#define EFI_NOT_READY -6
#define EFI_TIMEOUT -18
#define EFI_ERROR(s) ((s)<0)
#define SCAN_UP 1
#define SCAN_DOWN 2
#define SCAN_ESC 23
#define CHAR_CARRIAGE_RETURN 13
#define TPL_NOTIFY 16
#define DEBUG(x) do {} while(0)
static unsigned signals, writes, reads, delays, mode;
static UINT8 pon, gpio=1;
static UINT32 maps[512], owners[512];
static UINTN last_channel;
static EFI_STATUS signal(EFI_EVENT e) { (void)e; signals++; return 0; }
static EFI_TPL raise(EFI_TPL t) { (void)t; return 0; }
static void restore(EFI_TPL t) { (void)t; }
static struct { EFI_STATUS (*SignalEvent)(EFI_EVENT); EFI_TPL (*RaiseTPL)(EFI_TPL); void (*RestoreTPL)(EFI_TPL); }
 services={signal,raise,restore}, *gBS=&services;
static UINT32 MmioRead32(UINTN address) {
 reads++;
 if(address>=0x01c40900 && address<0x01c41100) return maps[(address-0x01c40900)/4];
 if(address>=0x01c0a700 && address<0x01c0af00) return owners[(address-0x01c0a700)/4];
 assert(address==last_channel+8 || address==last_channel+0x18);
 if(address==last_channel+8) return mode==1?0:mode==2?5:1;
 return last_channel==0x03e00000+0x80*2?pon:gpio;
}
static void MmioWrite32(UINTN address,UINT32 value) {
 assert(address>=0x03e00000 && address<0x03e10000 && (address-0x03e00000)%0x80==0);
 assert(value==((1U<<27)|0x100)); // exactly READL byte at local offset0x10
 writes++; last_channel=address;
}
static void MicroSecondDelay(UINTN us) { assert(us==1); delays++; }
'''
        harness += implementation
        harness += r'''
static void ticks(unsigned n) { while(n--) Poll(NULL,NULL); }
static EFI_INPUT_KEY take(void) {
 EFI_INPUT_KEY k;
 assert(ReadKey(&mInput,&k)==EFI_SUCCESS);
 return k;
}
int main(void) {
 UINT16 apid=999; UINT8 value;
 maps[2]=(0x008<<8)|1; owners[2]=0;
 maps[6]=(0x008<<8)|1; owners[6]=2;
 maps[8]=(0x008<<8)|1; owners[8]=0;
 assert(FindApid(0x008,&apid)==0 && apid==8);
 assert(FindApid(0x0ff,&apid)==EFI_NOT_FOUND);
 mPonApid=2; mGpioApid=3;
 assert(ReadByte(512,0x0810,&value)==EFI_INVALID_PARAMETER);
 mode=1; delays=0;
 assert(ReadByte(2,0x0810,&value)==EFI_TIMEOUT && delays==1000);
 mode=2;
 assert(ReadByte(2,0x0810,&value)==EFI_DEVICE_ERROR);
 mode=0;
 pon=0; gpio=1; assert(ReadButtons(&value)==0 && value==0);
 pon=1; assert(ReadButtons(&value)==0 && value==4);
 pon=2; assert(ReadButtons(&value)==0 && value==2);
 pon=0; gpio=0; assert(ReadButtons(&value)==0 && value==1);
 // A key held at boot cannot select or move anything before release.
 ticks(20); assert(!mArmed && mHead==mTail);
 gpio=1; ticks(3); assert(mArmed);
 gpio=0; ticks(2); assert(mHead==mTail);
 gpio=1; ticks(3); assert(mHead==mTail); // transient bounce ignored
 gpio=0; ticks(3); assert(take().ScanCode==SCAN_UP);
 ticks(100); assert(mHead==mTail); // no repeats on hold
 gpio=1; ticks(3); pon=2; ticks(3); assert(take().ScanCode==SCAN_DOWN);
 pon=0; ticks(3); pon=1; ticks(3); assert(take().UnicodeChar==13);
 pon=0; ticks(3); pon=3; ticks(3); assert(mHead==mTail); // chord ignored
 pon=0; ticks(3);
 gpio=0; pon=2; ticks(3); assert(take().ScanCode==SCAN_ESC);
 ticks(20); assert(mHead==mTail); // hold Back without repeats
 pon=0; ticks(3); assert(mHead==mTail); // partial release is not Up
 gpio=1; ticks(3);
 gpio=0; ticks(3); assert(take().ScanCode==SCAN_UP);
 gpio=1; ticks(3); WaitKey(NULL,NULL);
 assert(ReadKey(&mInput,NULL)==EFI_INVALID_PARAMETER);
 assert(Reset(&mInput,0)==0 && !mArmed);
 mode=2; Poll(NULL,NULL); assert(mStopped);
 unsigned before=writes; ticks(100); assert(writes==before);
 assert(Reset(&mInput,0)==EFI_DEVICE_ERROR);
 ExitBoot(NULL,NULL); assert(mStopped);
 assert(signals==5 && writes>0 && reads>0);
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'test.c').write_text(harness)
            result = subprocess.run(['gcc-15', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                                     '-Wno-unused-variable', str(path / 'test.c'), '-o', str(path / 'test')],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            subprocess.run([str(path / 'test')], check=True, capture_output=True)


if __name__ == '__main__':
    unittest.main()
