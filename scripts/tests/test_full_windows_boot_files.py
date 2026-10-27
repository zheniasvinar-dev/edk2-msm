"""Run the real ESP installer with failures against a simulated recovery tree."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shlex
import tempfile
import unittest
from unittest.mock import patch
from laurelctl import Refusal

spec=importlib.util.spec_from_file_location('boot_install',Path(__file__).parents[1]/'install-windows-boot-files.py')
install=importlib.util.module_from_spec(spec);spec.loader.exec_module(install)


class Recovery:
    def __init__(self,fail='',corrupt=False):
        self.mount=None;self.fail=fail;self.failed=False;self.corrupt=corrupt
        self.old={name:('old-'+name).encode() for name in install.ACTIVATE_LAST}
        self.files={install.MOUNT+'/'+name:value for name,value in self.old.items()}
        self.files[install.MOUNT+'/sources/boot.wim']=b'proven-PE'
        self.calls=[]

    def adb(self,serial,*args,**kwargs):
        assert serial=='a085d4d6d474'
        if args==('get-state',):return 'recovery'
        if args[0]=='exec-out':return b'validated separately'
        if args[0]=='push':
            source=Path(args[-2]);target=args[-1]+'/'+source.name
            for p in source.rglob('*'):
                if p.is_file():self.files[target+'/'+str(p.relative_to(source))]=p.read_bytes()
            return ''
        if args[0]=='pull':
            source,dest=args[-2],Path(args[-1])
            if source in self.files:dest.write_bytes(self.files[source])
            else:
                for name,data in list(self.files.items()):
                    if name.startswith(source+'/'):
                        p=dest/Path(source).name/name[len(source)+1:];p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(data)
            return ''
        command=args[1];self.calls.append(command)
        if self.fail and command.startswith(self.fail) and not self.failed:
            self.failed=True
            if command.startswith('mount -t vfat -o rw'):self.mount='rw'
            raise Refusal('Injected USB loss')
        if ' && ' in command:
            for part in command.split(' && '):self.adb(serial,'shell',part)
            return ''
        p=shlex.split(command)
        if p[0]=='readlink':return '/dev/block/sda16'
        if p[0]=='blockdev':return '4294963200'
        if p[0]=='while':return ''
        if p[0]=='mkdir':return ''
        if p[0]=='mount':assert self.mount is None;self.mount=p[4];return ''
        if p[0]=='umount':self.mount=None;return ''
        if p[0]=='stat':return '100000000 4096'
        if p[0]=='sha256sum':
            return '\n'.join(hashlib.sha256(self.files[name]).hexdigest()+'  '+name for name in p[1:])
        if p[0]=='sync':return ''
        assert self.mount=='rw',command
        if p[0]=='cp':
            self.files[p[2]]=self.files[p[1]]
            if self.corrupt and p[2].endswith('.full-win-new'):self.files[p[2]]=b'corrupted'
            return ''
        if p[0]=='mv':self.files[p[2]]=self.files.pop(p[1]);return ''
        raise AssertionError(command)


class BootFileInstall(unittest.TestCase):
    def exercise(self,device,error=False,state='WIN_READBACK_VERIFIED'):
        with tempfile.TemporaryDirectory() as folder:
            p=Path(folder);root=p/'kit';files={}
            for name in install.ACTIVATE_LAST+['EFI/Microsoft/Boot/Fonts/font.ttf']:
                file=root/name;file.parent.mkdir(parents=True,exist_ok=True);file.write_bytes(('new-'+name).encode())
                files[name]=hashlib.sha256(file.read_bytes()).hexdigest()
            kit={'state':'HOST_BOOT_FILES_VERIFIED','architecture':'ARM64','disk_guid':'disk',
                 'file_root':str(root),'files':files,'total_bytes':1000}
            kit_path=p/'kit.json';kit_path.write_text(json.dumps(kit))
            record={'state':state,'device':{'serial':'a085d4d6d474','product':'laurel_sprout','active_slot':'b'}}
            record_path=p/'install.json';record_path.write_text(json.dumps(record))
            winpe=p/'winpe.json';winpe.write_text(json.dumps({'files':{'sources/boot.wim':hashlib.sha256(b'proven-PE').hexdigest()}}))
            gpt=p/'gpt';gpt.write_bytes(b'enrollment')
            args=argparse.Namespace(kit_manifest=kit_path,install_journal=record_path,boot_manifest=p/'boot',
                winpe_manifest=winpe,gpt_backup=gpt,backup_dir=p/'backup')
            with patch.object(install,'adb',side_effect=device.adb), \
                 patch.object(install,'adb_identity',return_value=record['device']), \
                 patch.object(install,'check_backup'), \
                 patch.object(install,'assert_gpt_matches',return_value={'disk_guid':'disk'}):
                if error:
                    with self.assertRaises(Refusal):install.install(args)
                else:install.install(args)
            if not error:
                self.assertEqual(json.loads(record_path.read_text())['state'],'WINDOWS_VOLUME_AND_BOOT_FILES_VERIFIED')
            self.assertIsNone(device.mount)
            self.assertEqual(device.files[install.MOUNT+'/sources/boot.wim'],b'proven-PE')
            return json.loads(record_path.read_text())

    def test_full_activation_keeps_winpe_and_retained_originals(self):
        device=Recovery();self.exercise(device)
        for name in install.ACTIVATE_LAST:
            self.assertEqual(device.files[install.MOUNT+'/'+name],('new-'+name).encode())
            self.assertEqual(device.files[install.MOUNT+'/'+name+'.pre-full-windows'],device.old[name])
        activations=[x for x in device.calls if x.startswith('mv ')]
        self.assertTrue(activations[-1].endswith(install.MOUNT+'/EFI/Microsoft/Boot/BCD'))

    def test_bad_staging_never_replaces_original_bcd(self):
        device=Recovery(corrupt=True);self.exercise(device,error=True)
        self.assertEqual(device.files[install.MOUNT+'/EFI/Microsoft/Boot/BCD'],device.old['EFI/Microsoft/Boot/BCD'])

    def test_lost_rw_mount_acknowledgement_still_unmounts(self):
        device=Recovery(fail='mount -t vfat -o rw');self.exercise(device,error=True)
        self.assertEqual(device.files[install.MOUNT+'/EFI/Microsoft/Boot/BCD'],device.old['EFI/Microsoft/Boot/BCD'])

    def test_activation_interruption_preserves_original_loader(self):
        device=Recovery(fail='mv '+install.MOUNT+'/EFI/Microsoft/Boot/bootmgfw.efi')
        self.exercise(device,error=True)
        self.assertEqual(device.files[install.MOUNT+'/EFI/Microsoft/Boot/BCD'],device.old['EFI/Microsoft/Boot/BCD'])
        self.assertEqual(device.files[install.MOUNT+'/EFI/Microsoft/Boot/bootmgfw.efi.pre-full-windows'],
                         device.old['EFI/Microsoft/Boot/bootmgfw.efi'])

    def test_unverified_volume_never_contacts_phone(self):
        device=Recovery();self.exercise(device,error=True,state='READING_BACK_WIN')
        self.assertEqual(device.calls,[])
