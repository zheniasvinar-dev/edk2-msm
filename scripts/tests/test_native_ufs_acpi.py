"""Execute optional storage AML against simulated NVS, not device MMIO."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which('iasl') and shutil.which('acpiexec'),'ACPICA required')
class NativeUfsAcpi(unittest.TestCase):
    def compile(self,path,enabled):
        subprocess.run(['gcc-15','-E','-P','-x','c','-DLAUREL_USB_ENABLE=0',
                        '-DLAUREL_NATIVE_UFS_ENABLE='+str(enabled),
                        str(ROOT/'Silicon/Qualcomm/sm6125/AcpiTables/Dsdt.asl'),
                        '-o',str(path/'dsdt.asl')],check=True,capture_output=True,text=True)
        subprocess.run(['iasl','-p',str(path/'dsdt'),str(path/'dsdt.asl')],
                       check=True,capture_output=True,text=True)
        return path/'dsdt.aml'

    def test_normal_firmware_does_not_expose_native_storage(self):
        with tempfile.TemporaryDirectory() as folder:
            aml=self.compile(Path(folder),0).read_bytes()
            self.assertNotIn(b'UFS0',aml)
            self.assertNotIn(b'PRP0001',aml)

    def test_resources_class_and_handoff_gate(self):
        with tempfile.TemporaryDirectory() as folder:
            p=Path(folder);aml=self.compile(p,1);data=aml.read_bytes()
            # Decode contract includes fixed HCI aperture and Edge/ActiveHigh/
            # Exclusive GSIV388; not Linux virtual IRQ13 or hex misread164.
            self.assertIn(b'\x86\x09\x00\x01'+struct.pack('<II',0x04804000,0x3000),data)
            self.assertIn(b'\x89\x06\x00\x03\x01'+struct.pack('<I',388),data)
            self.assertNotIn(b'QCOM24A5',data)
            test=p/'test.asl'
            test.write_text(r'''
DefinitionBlock ("", "SSDT", 2, "LAUREL", "UFSTEST", 1) {
  External (\_SB.UFRD, FieldUnitObj)
  External (\_SB.UFS0._STA, MethodObj)
  External (\_SB.UFS0._CLS, PkgObj)
  Method (TSTA, 0, Serialized) {
    Store (Zero, \_SB.UFRD)
    If (\_SB.UFS0._STA () != Zero) { Return (0xE001) }
    Store (0xFFFFFFFF, \_SB.UFRD)
    If (\_SB.UFS0._STA () != Zero) { Return (0xE002) }
    Store (0x55465348, \_SB.UFRD)
    If (\_SB.UFS0._STA () != Zero) { Return (0xE003) }
    Store (0x55465349, \_SB.UFRD)
    If (\_SB.UFS0._STA () != 0x0F) { Return (0xE004) }
    If (DerefOf (Index (\_SB.UFS0._CLS, Zero)) != One) { Return (0xE005) }
    If (DerefOf (Index (\_SB.UFS0._CLS, One)) != 9) { Return (0xE006) }
    If (DerefOf (Index (\_SB.UFS0._CLS, 2)) != One) { Return (0xE007) }
    Store (Zero, \_SB.UFRD)
    If (\_SB.UFS0._STA () != Zero) { Return (0xE008) }
    Return (0x6125)
  }
}
''')
            subprocess.run(['iasl','-p',str(p/'test'),str(test)],check=True,capture_output=True,text=True)
            result=subprocess.run(['acpiexec','-dt','-b','execute TSTA',str(aml),str(p/'test.aml')],
                                  check=True,capture_output=True,text=True,timeout=15)
            self.assertIn('0000000000006125',result.stdout,result.stdout+result.stderr)
            self.assertNotIn('ACPI Error',result.stdout+result.stderr)
