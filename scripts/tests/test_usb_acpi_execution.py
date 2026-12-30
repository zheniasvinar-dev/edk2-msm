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
            self.assertIn(b'\x89\x06\x00\x09\x01'+struct.pack('<I',287),dsdt.read_bytes())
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
            self.assertNotIn(b'QCOM0304',aml)
            self.assertNotIn(b'PNP0D10',aml)
            self.assertNotIn(b'XHC0',aml)

    def test_dsm_post_reset_and_register_access(self):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory);dsdt=self.compile_dsdt(path,1)
            aml=dsdt.read_bytes()
            self.assertIn(b'QCOM0304',aml)
            self.assertIn(b'PNP0D10',aml)
            source=path/'dsmtest.asl'
            source.write_text(r'''
DefinitionBlock ("", "SSDT", 2, "LAUREL", "DSMTEST", 1) {
  External (\_SB.UHRD, FieldUnitObj)
  External (\_SB.XHC0._DSM, MethodObj)
  External (\_SB.XHC0.GSB0, FieldUnitObj)
  External (\_SB.XHC0.GSB1, FieldUnitObj)
  External (\_SB.XHC0.GCTL, FieldUnitObj)
  External (\_SB.XHC0.GUC1, FieldUnitObj)
  External (\_SB.XHC0.GUCT, FieldUnitObj)
  External (\_SB.XHC0.GUC2, FieldUnitObj)
  External (\_SB.XHC0.PHYC, FieldUnitObj)
  External (\_SB.XHC0.PIPC, FieldUnitObj)
  External (\_SB.XHC0.GFLA, FieldUnitObj)
  External (\_SB.XHC0.QGEN, FieldUnitObj)
  Method (TDSM, 0, Serialized) {
    Local0 = \_SB.XHC0._DSM (ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899"), 0, 0, Package () {})
    If (DerefOf (Local0 [0]) != 0x43) { Return (0xE101) }
    Local2 = \_SB.XHC0._DSM (ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899"), 1, 0, Package () {})
    If (DerefOf (Local2 [0]) != 0x00) { Return (0xE10A) }
    Local1 = \_SB.XHC0._DSM (ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899"), 0, 6, Package () {})
    If (Local1 != 0x01) { Return (0xE102) }
    // When mailbox is not ready, Function 1 must not touch registers
    Store (Zero, \_SB.UHRD)
    Store (0x0000000E, \_SB.XHC0.GSB0)
    Store (0x00000300, \_SB.XHC0.GSB1)
    Store (0x2001, \_SB.XHC0.GCTL)
    Store (0x0140, \_SB.XHC0.PHYC)
    Store (0x00000002, \_SB.XHC0.PIPC)
    Store (0x00000010, \_SB.XHC0.GUCT)
    Store (0x00000020, \_SB.XHC0.GFLA)
    Store (Zero, \_SB.XHC0.GUC1)
    \_SB.XHC0._DSM (ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899"), 0, 1, Package () {})
    If (\_SB.XHC0.GSB0 != 0x0000000E) { Return (0xE111) }
    If (\_SB.XHC0.GSB1 != 0x00000300) { Return (0xE112) }
    If (\_SB.XHC0.GCTL != 0x2001) { Return (0xE103) }
    If (\_SB.XHC0.PIPC != 0x00000002) { Return (0xE10B) }
    If (\_SB.XHC0.GUCT != 0x00000010) { Return (0xE10D) }
    If (\_SB.XHC0.GFLA != 0x00000020) { Return (0xE10E) }
    // When mailbox is ready, Function 1 applies exact live-working SM6125 Linux DWC3 host register parity
    Store (0x58484349, \_SB.UHRD)
    Store (Zero, \_SB.XHC0.GUC2)
    Store (Zero, \_SB.XHC0.QGEN)
    \_SB.XHC0._DSM (ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899"), 0, 1, Package () {})
    If (\_SB.XHC0.GSB0 != 0x2222000E) { Return (0xE113) }
    If (\_SB.XHC0.GSB1 != 0x00001700) { Return (0xE114) }
    If (\_SB.XHC0.GCTL != 0x1000) { Return (0xE104) }
    If (\_SB.XHC0.PHYC != 0x00002400) { Return (0xE105) }
    If (\_SB.XHC0.PIPC != 0x030E0002) { Return (0xE10C) }
    If (\_SB.XHC0.GUCT != 0x0D00C010) { Return (0xE10F) }
    If (\_SB.XHC0.GFLA != 0x8C80C8A0) { Return (0xE110) }
    If (\_SB.XHC0.GUC1 != 0x850C1802) { Return (0xE106) }
    If (\_SB.XHC0.GUC2 != 0x00004000) { Return (0xE107) }
    If (\_SB.XHC0.QGEN != 0x00000009) { Return (0xE108) }
    Return (0x6126)
  }
}
''')
            subprocess.run(['iasl','-p',str(path/'dsmtest'),str(source)],check=True,capture_output=True,text=True)
            result=subprocess.run(['acpiexec','-dt','-b','execute TDSM',str(dsdt),str(path/'dsmtest.aml')],
                                  check=True,capture_output=True,text=True,timeout=15)
            self.assertIn('0000000000006126',result.stdout,result.stdout+result.stderr)
            self.assertNotIn('ACPI Error',result.stdout+result.stderr)
