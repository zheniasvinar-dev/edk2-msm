"""ESP installation must refuse unverified inputs before mounting or writing."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
spec = importlib.util.spec_from_file_location('deploy_linux', SCRIPTS / 'deploy-linux-probe.py')
deploy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(deploy)


class LinuxDeployGuards(unittest.TestCase):
    def payload(self, directory):
        root = Path(directory)
        files = {}
        for name in ('linux.efi', 'initrd.cpio.gz'):
            (root / name).write_bytes(b'test fixture')
            files[name] = deploy.sha(root / name)
        (root / 'payload.json').write_text(json.dumps({'files': files}))
        return argparse.Namespace(payload=root, serial='enrolled-phone', manifest=root / 'absent.json')

    def test_altered_payload_never_calls_device(self):
        with tempfile.TemporaryDirectory() as directory:
            args = self.payload(directory)
            (args.payload / 'linux.efi').write_bytes(b'changed')
            with patch.object(deploy, 'adb') as adb:
                with self.assertRaisesRegex(deploy.Refusal, 'Invalid payload'):
                    deploy.deploy(args)
                adb.assert_not_called()

    def test_missing_backups_never_calls_device(self):
        with tempfile.TemporaryDirectory() as directory:
            args = self.payload(directory)
            with patch.object(deploy, 'adb') as adb:
                with self.assertRaises(FileNotFoundError):
                    deploy.deploy(args)
                adb.assert_not_called()

    def test_wrong_boot_readback_prevents_esp_mount(self):
        with tempfile.TemporaryDirectory() as directory:
            args = self.payload(directory)
            manifest = {'partitions': {'boot_b': {'sha256': 'expected'}}}
            with patch.object(deploy, 'check_backup', return_value=manifest), \
                    patch.object(deploy, 'adb_identity', return_value={}), \
                    patch.object(deploy, 'adb', return_value='different  /dev/block/by-name/boot_b') as adb:
                with self.assertRaisesRegex(deploy.Refusal, 'Original boot_b readback required'):
                    deploy.deploy(args)
                self.assertEqual(adb.call_count, 1)
                self.assertIn('sha256sum', adb.call_args.args[-1])


if __name__ == '__main__':
    unittest.main()
