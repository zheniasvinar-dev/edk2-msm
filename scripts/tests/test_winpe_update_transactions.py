"""Interrupt the real file updater against a fake recovery filesystem, never ADB."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shlex
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPTS=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(SCRIPTS))
spec=importlib.util.spec_from_file_location('usb_update_transactions',SCRIPTS/'deploy-winpe-usb-update.py')
update=importlib.util.module_from_spec(spec);spec.loader.exec_module(update)


class FakeRecovery:
    def __init__(self,old,fail_at=0,fail_prefix='',corrupt_pushes=0,corrupt_stage=False):
        self.old=old;self.files={update.CURRENT:old};self.calls=[];self.mount=None
        self.fail_at=fail_at;self.fail_prefix=fail_prefix;self.failed=False
        self.corrupt_pushes=corrupt_pushes;self.corrupt_stage=corrupt_stage

    def adb(self,serial,*args):
        assert serial=='test-phone'
        command=args[1] if args[0]=='shell' else 'push'
        self.calls.append(command)
        fail=not self.failed and (len(self.calls)==self.fail_at or
                                 (self.fail_prefix and command.startswith(self.fail_prefix)))
        # A mount may have succeeded when the USB acknowledgement is lost.
        if fail and command.startswith('mount -t vfat -o rw'):
            self.mount='rw'
        if fail:
            self.failed=True;raise update.Refusal('Injected recovery transport failure')
        if args[0]=='push':
            data=Path(args[-2]).read_bytes()
            if self.corrupt_pushes:self.corrupt_pushes-=1;data=b'!'+data[1:]
            self.files[args[-1]]=data;return ''
        p=shlex.split(command)
        if p[0]=='sha256sum':
            if p[1]=='/dev/block/by-name/boot_b':return 'boot-hash  '+p[1]
            return hashlib.sha256(self.files[p[1]]).hexdigest()+'  '+p[1]
        if p[0]=='mkdir':return ''
        if p[0]=='mount':assert self.mount is None;self.mount=p[4];return ''
        if p[0]=='umount':self.mount=None;return ''
        if p[0]=='if':return 'yes' if p[3] in self.files else 'no'
        if p[0]=='stat':return '100000000 1'
        if p[0]=='sync':return ''
        if p[0]=='rm':self.files.pop(p[-1],None);return ''
        assert self.mount=='rw',command
        if p[0]==':':self.files[p[2]]=b'';return ''
        if p[0]=='cat':
            data=self.files[p[1]]
            if self.corrupt_stage:data=b'?'+data[1:]
            self.files[p[3]]+=data;return ''
        if p[0]=='mv':self.files[p[2]]=self.files.pop(p[1]);return ''
        raise AssertionError(command)


class WinpeTransactions(unittest.TestCase):
    def exercise(self,device,new=b'new-WIM-data',expect_error=False,retained_tag=None):
        with tempfile.TemporaryDirectory() as directory:
            p=Path(directory);wim=p/'new.wim';wim.write_bytes(new)
            args=argparse.Namespace(serial='test-phone',wim=wim,previous_wim=p/'old.wim',journal=p/'journal.json',retained_tag=retained_tag)
            metadata={'files':{'sources/boot.wim':hashlib.sha256(new).hexdigest()},
                      'previous_boot_wim_sha256':hashlib.sha256(device.old).hexdigest()}
            boot={'partitions':{'boot_b':{'sha256':'boot-hash'}}}
            with patch.object(update,'preflight',return_value=(metadata,boot)), \
                 patch.object(update,'adb',side_effect=device.adb), \
                 patch.object(update,'adb_identity',return_value={'serial':'test-phone'}), \
                 patch.object(update.subprocess,'run'):
                if expect_error:
                    with self.assertRaises(update.Refusal):update.deploy(args)
                else:update.deploy(args)
            journal=json.loads(args.journal.read_text()) if args.journal.exists() else None
            return journal

    def test_chunk_retry_and_remounted_success(self):
        device=FakeRecovery(b'original',corrupt_pushes=2)
        journal=self.exercise(device)
        self.assertEqual(journal['state'],'INSTALLED_AND_READBACK_VERIFIED')
        self.assertEqual(device.files[update.SAVED],b'original')
        self.assertEqual(device.calls.count('push'),3)
        self.assertIsNone(device.mount)

    def test_corruption_and_repeated_push_failure_preserve_original(self):
        for options in [{'corrupt_stage':True},{'corrupt_pushes':3}]:
            with self.subTest(options=options):
                device=FakeRecovery(b'original',**options)
                journal=self.exercise(device,expect_error=True)
                self.assertEqual(device.files[update.CURRENT],b'original')
                self.assertEqual(journal['state'],'INTERRUPTED_REVIEW_REQUIRED')
                self.assertIsNone(device.mount)

    def test_interrupted_activation_keeps_old_wim(self):
        device=FakeRecovery(b'original',fail_prefix='mv '+update.STAGED)
        journal=self.exercise(device,expect_error=True)
        self.assertEqual(device.files[update.SAVED],b'original')
        self.assertNotIn(update.CURRENT,device.files)
        self.assertEqual(journal['interrupted_at'],'OLD_RETAINED')
        self.assertIsNone(device.mount)

    def test_cleanup_unmount_attempted_when_piece_removal_fails(self):
        device=FakeRecovery(b'original',fail_prefix='rm -f ')
        self.exercise(device,expect_error=True)
        self.assertIsNone(device.mount)

    def test_lost_rw_mount_acknowledgement_still_unmounts(self):
        device=FakeRecovery(b'original',fail_prefix='mount -t vfat -o rw')
        self.exercise(device,expect_error=True)
        self.assertIsNone(device.mount)
        self.assertEqual(device.files[update.CURRENT],b'original')

    def test_each_transport_failure_boundary_preserves_an_original(self):
        successful=FakeRecovery(b'original');self.exercise(successful)
        for boundary in range(1,len(successful.calls)+1):
            with self.subTest(boundary=boundary):
                device=FakeRecovery(b'original',fail_at=boundary)
                journal=self.exercise(device,expect_error=True)
                self.assertIn(b'original',[device.files.get(update.CURRENT),device.files.get(update.SAVED)])
                if journal:self.assertNotEqual(journal['state'],'INSTALLED_AND_READBACK_VERIFIED')

    def test_multiple_chunks_are_assembled_byte_for_byte(self):
        device=FakeRecovery(b'original')
        contents=bytes(range(256))*(32768+7)
        self.exercise(device,new=contents)
        self.assertEqual(device.calls.count('push'),2)
        self.assertEqual(device.files[update.CURRENT],contents)
        self.assertEqual(device.files[update.SAVED],b'original')

    def test_versioned_update_preserves_earlier_and_current_backups(self):
        device=FakeRecovery(b'current-WIM');device.files[update.SAVED]=b'earlier-WIM'
        journal=self.exercise(device,retained_tag='v35-storage-diag')
        self.assertEqual(journal['state'],'INSTALLED_AND_READBACK_VERIFIED')
        self.assertEqual(device.files[update.SAVED],b'earlier-WIM')
        self.assertEqual(device.files[update.CURRENT+'.pre-v35-storage-diag'],b'current-WIM')
        self.assertEqual(device.files[update.CURRENT],b'new-WIM-data')

    def test_versioned_interruption_preserves_current_original(self):
        device=FakeRecovery(b'current-WIM',fail_prefix='mv '+update.CURRENT+'.staged-v35-storage-diag')
        journal=self.exercise(device,retained_tag='v35-storage-diag',expect_error=True)
        self.assertEqual(journal['interrupted_at'],'OLD_RETAINED')
        self.assertEqual(device.files[update.CURRENT+'.pre-v35-storage-diag'],b'current-WIM')

    def test_invalid_tag_never_contacts_recovery(self):
        for tag in ['../../win','v35-bad;reboot','v35-','x'*80]:
            with self.subTest(tag=tag),patch.object(update,'adb') as adb:
                with self.assertRaises(update.Refusal):update.deploy(argparse.Namespace(retained_tag=tag))
                adb.assert_not_called()
