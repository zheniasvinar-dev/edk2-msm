"""Run the actual firmware C and EDK2 types through a simulated bus."""
from pathlib import Path
import tempfile
import unittest
from firmware_harness import compile_harness, run_harness


class UsbHostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        cls.executable = Path(cls.temp.name)/'test'
        compile_harness('UsbHostHarness.c', cls.executable)

    def test_smoke(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "smoke"))

    def test_repeat(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "repeat"))

    def test_typec(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "typec"))

    def test_drp_transition_and_restore(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "drp"))

    def test_clock_enable_timeouts_and_retryable_restore(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "clocks"))

    def test_failures(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "failures"))

    def test_caps(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "caps"))

    def test_cleanup_error(self):
        self.assertIn("HARNESS PASS", run_harness(self.executable, "cleanup-error"))


if __name__ == "__main__":
    unittest.main()
