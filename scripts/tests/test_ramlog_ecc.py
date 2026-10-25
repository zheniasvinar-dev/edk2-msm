"""Validate actual firmware parity against independent Reed-Solomon syndromes."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class RamLogEccTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which('gcc-15'), 'gcc-15 required')
    def test_kernel_console_parity_has_zero_syndromes(self):
        # Compile the actual two pure C routines, without the screen/UEFI glue.
        source = (ROOT / 'Silicon/Qualcomm/sm6125/Library/RamLogSerialPortLib/RamLogSerialPortLib.c').read_text()
        routines = source[source.index('STATIC UINT8 GfMultiply'):source.index('STATIC VOID AppendRamLog')]
        prefix = '#include <stdint.h>\n#include <stddef.h>\n#include <stdio.h>\ntypedef uint8_t UINT8; typedef size_t UINTN;\n#define STATIC static\n#define VOID void\n'
        harness = r'''
int main(void) {
  uint8_t data[128], parity[4];
  for (size_t n=0; n<128; n++) data[n] = (uint8_t)(n*7+3);
  EccEncode(data, 128, parity);
  fwrite(data, 1, 128, stdout); fwrite(parity, 1, 4, stdout);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as folder:
            p=Path(folder); (p/'test.c').write_text(prefix+routines+harness)
            subprocess.run(['gcc-15','-std=gnu11','-Wall','-Wextra','-Werror',str(p/'test.c'),'-o',str(p/'test')],check=True,capture_output=True)
            codeword=subprocess.check_output([str(p/'test')])
        # Independent log/antilog arithmetic and polynomial evaluation at alpha^0..3.
        exp=[]; value=1
        for _ in range(255):
            exp.append(value); value <<= 1
            if value & 256: value ^= 0x11d
        logs={value:index for index,value in enumerate(exp)}
        def mul(a,b): return 0 if not a or not b else exp[(logs[a]+logs[b])%255]
        def syndromes(words):
            result=[]
            for root in exp[:4]:
                acc=0
                for byte in words: acc=mul(acc,root)^byte
                result.append(acc)
            return result
        self.assertEqual(len(codeword),132)
        self.assertEqual(syndromes(codeword),[0,0,0,0])
        corrupted=bytearray(codeword); corrupted[6]^=0x40
        self.assertNotEqual(syndromes(corrupted),[0,0,0,0])

if __name__ == '__main__': unittest.main()
