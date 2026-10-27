"""Execute production AML against ACPICA simulated RAM, never physical memory."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]


@unittest.skipUnless(shutil.which('iasl') and shutil.which('acpiexec'), 'ACPICA tools unavailable')
class UsbAcpiExecution(unittest.TestCase):
    def compile_dsdt(self,path,enabled):
        # EDK2 uses the C ASL preprocessor; iasl -D only defines a bare symbol
        # and does not implement GCC's NAME=value syntax.
        subprocess.run(['gcc-15','-E','-P','-x','c','-DLAUREL_USB_ENABLE='+str(enabled),
                        str(ROOT/'Silicon/Qualcomm/sm6125/AcpiTables/Dsdt.asl'),
                        '-o',str(path/'preprocessed.asl')],check=True,capture_output=True,text=True)
        subprocess.run(['iasl','-p',str(path/'dsdt'),str(path/'preprocessed.asl')],
                        check=True,capture_output=True,text=True)
        return path/'dsdt.aml'

    def test_mailbox_rejects_zero_wrong_and_stale_then_accepts_ready(self):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory);dsdt=self.compile_dsdt(path,1)
            self.assertIn(b'\x89\x06\x00\x0b\x01'+struct.pack('<I',287),dsdt.read_bytes())
            source=path/'test.asl'
            source.write_text(r'''
DefinitionBlock ("", "SSDT", 2, "LAUREL", "USBTEST", 1) {
  External (\_SB.UHRD, FieldUnitObj)
  External (\_SB.XHC0._STA, MethodObj)
  Method (TSTA, 0, Serialized) {
    Store (Zero, \_SB.UHRD)
    If (\_SB.XHC0._STA () != Zero) { Return (0xE001) }
    Store (0xFFFFFFFF, \_SB.UHRD)
    If (\_SB.XHC0._STA () != Zero) { Return (0xE002) }
    Store (0x58484348, \_SB.UHRD)
    If (\_SB.XHC0._STA () != Zero) { Return (0xE003) }
    Store (0x58484349, \_SB.UHRD)
    If (\_SB.XHC0._STA () != 0x0F) { Return (0xE004) }
    Store (Zero, \_SB.UHRD)
    If (\_SB.XHC0._STA () != Zero) { Return (0xE005) }
    Return (0x6125)
  }
}
''')
            subprocess.run(['iasl','-p',str(path/'test'),str(source)],check=True,capture_output=True,text=True)
            # Test AML semantics, not the tool's optional namespace/cache tracker.
            result=subprocess.run(['acpiexec','-dt','-b','execute TSTA',str(dsdt),str(path/'test.aml')],
                                  check=True,capture_output=True,text=True,timeout=15)
            self.assertIn('0000000000006125',result.stdout,result.stdout+result.stderr)
            self.assertNotIn('ACPI Error',result.stdout+result.stderr)

    def test_non_usb_build_has_no_host_namespace_node(self):
        with tempfile.TemporaryDirectory() as directory:
            aml=self.compile_dsdt(Path(directory),0).read_bytes()
            self.assertNotIn(b'PNP0D10',aml)
            self.assertNotIn(b'XHC0',aml)
