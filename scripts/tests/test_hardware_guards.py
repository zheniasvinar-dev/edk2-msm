"""Tests that dangerous hardware actions are refused before a write is possible."""
import importlib.util
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import patch

source = Path(__file__).resolve().parents[1] / 'laurelctl.py'
spec = importlib.util.spec_from_file_location('laurelctl', source)
ctl = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ctl)

class GuardTests(unittest.TestCase):
    def identity(self, product='laurel_sprout', unlocked='yes', slot='b', battery='yes'):
        values = {'product':product, 'unlocked':unlocked, 'current-slot':slot,
                  'partition-size:boot_a':'0x4000000', 'partition-size:boot_b':'0x4000000',
                  'battery-soc-ok':battery}
        return values

    def test_wrong_product_never_reaches_flash(self):
        with patch.object(ctl, 'run', return_value='PHONE fastboot'), patch.object(ctl, 'fbvar', side_effect=lambda s,n:self.identity(product='other')[n]):
            with self.assertRaisesRegex(ctl.Refusal, 'Wrong product'):
                ctl.fb_identity('PHONE', powered=True)

    def test_two_devices_refused(self):
        with patch.object(ctl, 'run', return_value='PHONE fastboot\nOTHER fastboot'), patch.object(ctl, 'fbvar') as var:
            with self.assertRaises(ctl.Refusal): ctl.fb_identity('PHONE')
            var.assert_not_called()

    def test_locked_bootloader_refused(self):
        with patch.object(ctl, 'run', return_value='PHONE fastboot'), patch.object(ctl, 'fbvar', side_effect=lambda s,n:self.identity(unlocked='no')[n]):
            with self.assertRaisesRegex(ctl.Refusal, 'not unlocked'): ctl.fb_identity('PHONE')

    def test_unknown_slot_refused(self):
        with patch.object(ctl, 'run', return_value='PHONE fastboot'), patch.object(ctl, 'fbvar', side_effect=lambda s,n:self.identity(slot='?')[n]):
            with self.assertRaisesRegex(ctl.Refusal, 'Unknown active slot'): ctl.fb_identity('PHONE')

    def test_low_power_refuses_persistent_write(self):
        with patch.object(ctl, 'run', return_value='PHONE fastboot'), patch.object(ctl, 'fbvar', side_effect=lambda s,n:self.identity(battery='no')[n]):
            with self.assertRaisesRegex(ctl.Refusal, 'Battery'): ctl.fb_identity('PHONE', powered=True)

    def test_bad_image_prevents_all_device_calls(self):
        args = SimpleNamespace(image=Path('/invalid'), command='flash', serial='PHONE')
        with patch.object(ctl, 'validate_image', side_effect=ctl.Refusal('bad image')), patch.object(ctl, 'fastboot') as fb:
            with self.assertRaises(ctl.Refusal): ctl.hardware(args)
            fb.assert_not_called()

    def test_critical_partition_refused(self):
        args = SimpleNamespace(image=Path('/candidate'), command='flash', serial='PHONE',
                               manifest=Path('/backup'), partition='xbl_b')
        with patch.object(ctl, 'validate_image', return_value={}), patch.object(ctl, 'check_backup'), patch.object(ctl, 'fb_identity', return_value={}), patch.object(ctl, 'fastboot') as fb:
            with self.assertRaisesRegex(ctl.Refusal, 'Only boot'): ctl.hardware(args)
            fb.assert_not_called()

    def test_missing_backup_prevents_write(self):
        args = SimpleNamespace(image=Path('/candidate'), command='flash', serial='PHONE', manifest=None)
        with patch.object(ctl, 'validate_image', return_value={}), patch.object(ctl, 'fastboot') as fb:
            with self.assertRaisesRegex(ctl.Refusal, 'manifest'): ctl.hardware(args)
            fb.assert_not_called()

if __name__ == '__main__': unittest.main()
