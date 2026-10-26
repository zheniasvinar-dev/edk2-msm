"""Run the actual firmware C and EDK2 types through a simulated bus."""
from pathlib import Path
import tempfile
import unittest
from firmware_harness import compile_harness, run_harness


class PmicOtgTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        cls.executable = Path(cls.temp.name)/'test'
        compile_harness('PmicHarness.c', cls.executable)

    def test_typec(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "typec"))

    def test_owner(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "owner"))

    def test_errors(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "errors"))

    def test_disable(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "disable"))

    def test_drp_guards_and_bit_preservation(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "drp"))


if __name__ == "__main__":
    unittest.main()
