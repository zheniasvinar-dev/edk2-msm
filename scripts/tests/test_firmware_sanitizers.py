"""Compiler/sanitizer/ISA coverage; QEMU user mode is not a hardware emulator."""
from pathlib import Path
import shutil
import tempfile
import unittest
from firmware_harness import compile_harness, run_harness


class FirmwareCompilerTests(unittest.TestCase):
    def check(self, compiler, flags=(), architecture='X64', prefix=()):
        with tempfile.TemporaryDirectory() as directory:
            for source in ['UsbHostHarness.c', 'PmicHarness.c', 'UsbNativeHarness.c','UfsHandoffHarness.c']:
                executable=Path(directory)/source.removesuffix('.c')
                compile_harness(source, executable, compiler, architecture,
                                (*flags, '-DLAUREL_NATIVE_UFS_ENABLE=1') if source=='UfsHandoffHarness.c' else flags)
                self.assertIn('HARNESS PASS', run_harness(executable, prefix=prefix))

    def test_gcc_address_and_undefined_sanitizers(self):
        self.check('gcc-15', ('-fsanitize=address,undefined', '-fno-omit-frame-pointer'))

    @unittest.skipUnless(shutil.which('clang'), 'Optional clang compiler unavailable')
    def test_clang_address_and_undefined_sanitizers(self):
        self.check('clang', ('-fsanitize=address,undefined', '-fno-omit-frame-pointer'))

    @unittest.skipUnless(shutil.which('qemu-aarch64') and shutil.which('aarch64-linux-gnu-gcc'),
                         'Optional AArch64 emulator/cross compiler unavailable')
    def test_real_aarch64_instructions_under_qemu_user(self):
        self.check('aarch64-linux-gnu-gcc', ('-static',), 'AArch64', ('qemu-aarch64',))
