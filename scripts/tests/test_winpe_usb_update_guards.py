"""Reject invalid WinPE updates before even contacting the phone."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPTS))
spec = importlib.util.spec_from_file_location('winpe_usb_update', SCRIPTS/'deploy-winpe-usb-update.py')
update = importlib.util.module_from_spec(spec)
spec.loader.exec_module(update)


class WinpeUsbGuards(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        p = Path(self.temp.name)
        self.args = argparse.Namespace(serial='a085d4d6d474', manifest=p/'media.json',
            wim=p/'new.wim', previous_wim=p/'previous.wim', boot_manifest=p/'boot.json', journal=p/'journal.json')
        self.args.wim.write_bytes(b'new image')
        self.args.previous_wim.write_bytes(b'previous image')
        self.metadata = {'windows_architecture':'ARM64','windows_build':19041,
            'microsoft_signature_and_timestamp_verified':True,'wim_integrity_verified':True,
            'wpeinit_enabled':True,'files':{'sources/boot.wim':hashlib.sha256(b'new image').hexdigest()},
            'previous_boot_wim_sha256':hashlib.sha256(b'previous image').hexdigest()}
        self.args.manifest.write_text(json.dumps(self.metadata))

    def rejected(self):
        with patch.object(update, 'adb') as adb, patch.object(update, 'adb_identity') as identity:
            with self.assertRaises((update.Refusal, OSError, ValueError)):
                update.deploy(self.args)
            adb.assert_not_called()
            identity.assert_not_called()

    def test_modified_new_wim_never_contacts_phone(self):
        self.args.wim.write_bytes(b'altered new image')
        self.rejected()

    def test_wrong_previous_image_never_contacts_phone(self):
        self.args.previous_wim.write_bytes(b'wrong restore image')
        self.rejected()

    def test_foreign_boot_backup_never_contacts_phone(self):
        self.args.boot_manifest.write_text(json.dumps({'serial':'different-phone','product':'laurel_sprout'}))
        self.rejected()

    def test_missing_boot_backups_never_contacts_phone(self):
        self.rejected()

    def test_unsigned_base_never_contacts_phone(self):
        self.metadata['microsoft_signature_and_timestamp_verified'] = False
        self.args.manifest.write_text(json.dumps(self.metadata))
        self.rejected()

    def test_existing_journal_blocks_another_update(self):
        self.args.journal.write_text('{}')
        with patch.object(update, 'check_backup', return_value={}):
            self.rejected()


if __name__ == '__main__':
    unittest.main()
