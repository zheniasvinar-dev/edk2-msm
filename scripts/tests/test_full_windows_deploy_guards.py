"""The full OS writer must refuse bad inputs and only ever flash enrolled win."""
import argparse
import importlib.util
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

spec=importlib.util.spec_from_file_location('full_deploy',Path(__file__).parents[1]/'deploy-full-windows.py')
deploy=importlib.util.module_from_spec(spec);spec.loader.exec_module(deploy)


class FullWindowsGuards(unittest.TestCase):
    def test_foreign_serial_never_contacts_the_phone(self):
        with patch.object(deploy,'adb') as adb:
            with self.assertRaises(deploy.require.__globals__['Refusal']):
                deploy.local_preflight(argparse.Namespace(serial='foreign'))
            adb.assert_not_called()

    def test_incomplete_or_foreign_original_backup_is_rejected(self):
        with tempfile.TemporaryDirectory() as folder:
            p=Path(folder);backup=p/'backup.json'
            a=argparse.Namespace(serial='a085d4d6d474',journal=p/'journal.json',
                                 boot_manifest=p/'boot.json',backup_manifest=backup)
            for data in [dict(state='TAIL_CAPTURE',backup_usable_for_restore=False),
                         dict(state='VERIFIED',backup_usable_for_restore=True,
                              device={'serial':'foreign','product':'laurel_sprout'})]:
                backup.write_text(json.dumps(data))
                with patch.object(deploy,'check_backup'),patch.object(deploy,'adb') as adb:
                    with self.assertRaises(deploy.require.__globals__['Refusal']):deploy.local_preflight(a)
                    adb.assert_not_called()

    def exercise(self,folder,exit_code=0,wrong_size=False):
        p=Path(folder);a=argparse.Namespace(serial='a085d4d6d474',journal=p/'journal.json')
        original={};image={'partition':{'name':'win','number':17},'expanded_sha256':'a'*64,
                          'sparse_sha256':'b'*64,'expanded_bytes':0x600001000}
        a.backup_manifest=p/'backup.json'
        with patch.object(deploy,'local_preflight',return_value=(original,image,p/'Windows image.sparse')), \
             patch.object(deploy,'recovery_preflight',return_value=({'serial':a.serial},{})), \
             patch.object(deploy,'adb') as adb,patch.object(deploy,'fb_identity') as identity, \
             patch.object(deploy,'fbvar',return_value='0x1' if wrong_size else '0x600001000'), \
             patch.object(deploy.subprocess,'check_output',return_value=a.serial+' fastboot'), \
             patch.object(deploy.subprocess,'run',return_value=SimpleNamespace(returncode=exit_code)) as run:
            if exit_code or wrong_size:
                with self.assertRaises(deploy.require.__globals__['Refusal']):deploy.flash(a)
            else:deploy.flash(a)
            calls=[x.args[0] for x in run.call_args_list]
            if wrong_size:self.assertEqual(calls,[])
            else:
                self.assertEqual(calls[0],['fastboot','-s',a.serial,'-S','128M','flash','win',str(p/'Windows image.sparse')])
                self.assertEqual(len(calls),1 if exit_code else 2)
            self.assertEqual(adb.call_args.args,(a.serial,'reboot','bootloader'))
            identity.assert_called_once_with(a.serial,powered=True)
        return json.loads(a.journal.read_text())

    def test_successful_transfer_still_requires_readback_and_boot(self):
        with tempfile.TemporaryDirectory() as folder:
            state=self.exercise(folder)
            self.assertEqual(state['state'],'AWAITING_RECOVERY_ADB_READBACK')
            self.assertFalse(state['writes_gpt']);self.assertFalse(state['erases_userdata'])

    def test_failed_transfer_is_never_marked_verified(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertEqual(self.exercise(folder,exit_code=1)['state'],'WIN_FLASH_FAILED_REVIEW_REQUIRED')

    def test_changed_fastboot_geometry_never_flashes(self):
        with tempfile.TemporaryDirectory() as folder:self.exercise(folder,wrong_size=True)
