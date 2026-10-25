"""Compile real scanout detection with a fake MMIO source; never touch hardware."""
import ctypes
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
class Layout(ctypes.Structure):
    _fields_=[('Address',ctypes.c_uint64),('Width',ctypes.c_uint32),('Height',ctypes.c_uint32),('Stride',ctypes.c_uint32),('BitsPerPixel',ctypes.c_uint32)]
@unittest.skipUnless(shutil.which('gcc-15'), 'gcc-15 required')
class LayoutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory(); base=Path(cls.tmp.name); (base/'Library').mkdir()
        (base/'Base.h').write_text('''#ifndef BASE_H
#define BASE_H
#include <stdint.h>
#include <stddef.h>
typedef uint64_t UINT64; typedef uint32_t UINT32; typedef size_t UINTN;
typedef int RETURN_STATUS;
#define STATIC static
#define CONST const
#define RETURN_SUCCESS 0
#define RETURN_NOT_FOUND -14
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#endif
''')
        (base/'Library/IoLib.h').write_text('#include <Base.h>\nUINT32 MmioRead32(UINTN Address);\n')
        (base/'Library/PcdLib.h').write_text('''#define FixedPcdGet32(Name) VALUE_##Name
#define VALUE_PcdMipiFrameBufferAddress 0x5C000000
#define VALUE_PcdMipiFrameBufferWidth 720
#define VALUE_PcdMipiFrameBufferHeight 1560
#define VALUE_PcdMipiFrameBufferPixelBpp 32
''')
        header=ROOT/'Silicon/Qualcomm/QcomPkg/Include/Library/FrameBufferLayoutLib.h'
        (base/'Library/FrameBufferLayoutLib.h').write_text(header.read_text())
        harness='''#include <Base.h>
#include <string.h>
static UINT32 registers[3][32];
void Reset(void) { memset(registers,0,sizeof(registers)); }
void Set(UINT32 pipe,UINT32 addr,UINT32 pitch,UINT32 size,UINT32 fmt) {
registers[pipe][0]=size; registers[pipe][0x14/4]=addr;
registers[pipe][0x24/4]=pitch; registers[pipe][0x30/4]=fmt; }
UINT32 MmioRead32(UINTN address) { UINTN bases[]={0x05E05000,0x05E25000,0x05E27000};
for (UINTN i=0;i<3;i++) if(address>=bases[i] && address<bases[i]+128) return registers[i][(address-bases[i])/4];
return 0; }
'''
        (base/'mmio.c').write_text(harness)
        source=ROOT/'Silicon/Qualcomm/sm6125/Library/FrameBufferLayoutLib/FrameBufferLayoutLib.c'
        subprocess.run(['gcc-15','-std=gnu11','-shared','-fPIC','-Wall','-Werror','-I'+str(base),str(source),str(base/'mmio.c'),'-o',str(base/'layout.so')],check=True,capture_output=True)
        cls.lib=ctypes.CDLL(str(base/'layout.so')); cls.lib.GetPlatformFrameBuffer.argtypes=[ctypes.POINTER(Layout)]
    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()
    def setUp(self): self.lib.Reset()
    def inspect(self,pitch=2880,addr=0x5C000000,fmt=0x237FF,size=(1560<<16)|720):
        self.lib.Set(0,addr,pitch,size,fmt); out=Layout()
        return self.lib.GetPlatformFrameBuffer(ctypes.byref(out)),out
    def test_observed_mi_a3_registers(self):
        status,fb=self.inspect()
        self.assertEqual(status,0); self.assertEqual((fb.Address,fb.Stride,fb.BitsPerPixel),(0x5C000000,2880,32))
    def test_padded_stride_preserved(self):
        status,fb=self.inspect(pitch=3072)
        self.assertEqual(status,0); self.assertEqual(fb.Stride,3072); self.assertEqual(fb.Width,720)
    def test_rgb888_detected_without_claiming_32bit_gop(self):
        status,fb=self.inspect(pitch=2160,fmt=2<<9)
        self.assertEqual(status,0); self.assertEqual(fb.BitsPerPixel,24)
    def test_compressed_scanout_rejected(self):
        status,_=self.inspect(fmt=0x400237FF)
        self.assertNotEqual(status,0)
    def test_buffer_outside_reserved_display_rejected(self):
        status,_=self.inspect(addr=0x80000000)
        self.assertNotEqual(status,0)
    def test_short_pitch_rejected(self):
        status,_=self.inspect(pitch=1024)
        self.assertNotEqual(status,0)
if __name__=='__main__': unittest.main()
