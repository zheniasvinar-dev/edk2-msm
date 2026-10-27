#!/usr/bin/env python3
"""Install staged Microsoft boot files after verified win readback; keep WinPE.

Copies only EFI/Microsoft/Boot/* and EFI/BOOT/BOOTAA64.EFI on the enrolled ESP.
Backs up overwritten trees to the PC, stages/hashes all new files first, and
activates BCD last. No raw partition, GPT, userdata or Windows-volume writes.
"""
import argparse
import json
from pathlib import Path
import shlex
from datetime import datetime,timezone
from laurelctl import adb,adb_identity,assert_gpt_matches,check_backup,require,sha

MOUNT='/mnt/laurel_full_windows_esp'
RAM='/tmp/laurel_full_windows_efi'
ACTIVATE_LAST=['EFI/Microsoft/Boot/bootmgfw.efi','EFI/BOOT/BOOTAA64.EFI','EFI/Microsoft/Boot/BCD']


def kit_preflight(a):
    kit=json.loads(a.kit_manifest.read_text())
    require(kit['state']=='HOST_BOOT_FILES_VERIFIED' and kit['architecture']=='ARM64','Verified ARM64 boot kit required')
    root=Path(kit['file_root']).resolve()
    for name,digest in kit['files'].items():
        p=Path(name)
        require(not p.is_absolute() and '..' not in p.parts and '\\' not in name and
                (name.startswith('EFI/Microsoft/Boot/') or name=='EFI/BOOT/BOOTAA64.EFI'),
                'Boot kit contains an unapproved ESP path')
        path=(root/p).resolve()
        require(root in path.parents and path.is_file() and sha(path)==digest,'Staged EFI file changed: '+name)
    require(all(name in kit['files'] for name in ACTIVATE_LAST),'Incomplete BCD/Boot Manager kit')
    return kit,root


def install(a):
    kit,root=kit_preflight(a)
    record=json.loads(a.install_journal.read_text())
    require(record['state']=='WIN_READBACK_VERIFIED','Complete Windows-volume readback must pass first')
    serial=record['device']['serial'];require(serial=='a085d4d6d474','Wrong enrolled serial')
    check_backup(a.boot_manifest,serial)
    require(adb(serial,'get-state')=='recovery' and adb_identity(serial)==record['device'],'Root recovery required')
    require(not a.backup_dir.exists(),'Preserve previous ESP backup; new backup directory required')
    current=adb(serial,'exec-out','dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True)
    gpt=assert_gpt_matches(a.gpt_backup.read_bytes(),current)
    require(gpt['disk_guid']==kit['disk_guid'],'Foreign staged BCD disk identity')
    require(adb(serial,'shell','readlink -f /dev/block/by-name/esp')=='/dev/block/sda16','Wrong ESP block device')
    require(int(adb(serial,'shell','blockdev --getsize64 /dev/block/by-name/esp'))==4294963200,'Changed ESP size')
    mounted=adb(serial,'shell','while read dev rest; do if [ -b "$dev" ]; then readlink -f "$dev"; fi; done < /proc/mounts')
    require('/dev/block/sda16' not in mounted.splitlines(),'ESP must not already be mounted')
    expected_winpe=json.loads(a.winpe_manifest.read_text())['files']['sources/boot.wim']
    def command(text):return adb(serial,'shell',text)
    def digest(path):
        words=command('sha256sum '+shlex.quote(path)).split()
        require(len(words)>=2 and len(words[0])==64,'Missing file SHA256');return words[0]
    def verify_files(base,suffix=''):
        names=list(kit['files'])
        text=command('sha256sum '+' '.join(shlex.quote(base+'/'+name+suffix) for name in names))
        actual={line.split(None,1)[1]:line.split(None,1)[0] for line in text.splitlines() if line.strip()}
        require(all(actual.get(base+'/'+name+suffix)==kit['files'][name] for name in names),
                'EFI staging/readback hash mismatch')
    a.backup_dir.mkdir(parents=True)
    backup={'serial':serial,'created_utc':datetime.now(timezone.utc).isoformat(),
            'state':'BACKING_UP_ESP_FILES','files':{},'kit_manifest':str(a.kit_manifest.resolve())}
    journal=a.backup_dir/'manifest.json'
    def save():journal.write_text(json.dumps(backup,indent=2)+'\n')
    save();command('mkdir -p '+MOUNT)
    command('mount -t vfat -o ro /dev/block/by-name/esp '+MOUNT)
    try:
        require(digest(MOUNT+'/sources/boot.wim')==expected_winpe,'Working WinPE file changed')
        available,block=map(int,command("stat -f -c '%a %S' "+MOUNT).split())
        require(available*block>kit['total_bytes']+32*1024*1024,'Not enough ESP staging space')
        for name in ACTIVATE_LAST:backup['files'][name]=digest(MOUNT+'/'+name)
        parent=a.backup_dir/'files/EFI/Microsoft';parent.mkdir(parents=True)
        adb(serial,'pull',MOUNT+'/EFI/Microsoft/Boot',str(parent))
        fallback=a.backup_dir/'files/EFI/BOOT/BOOTAA64.EFI';fallback.parent.mkdir(parents=True)
        adb(serial,'pull',MOUNT+'/EFI/BOOT/BOOTAA64.EFI',str(fallback))
        for name,oldhash in backup['files'].items():
            require(sha(a.backup_dir/'files'/name)==oldhash,'Original boot-file backup mismatch')
    finally:command('umount '+MOUNT)
    backup['state']='ORIGINAL_BOOT_FILES_BACKED_UP';save()
    command('mkdir -p '+RAM)
    adb(serial,'push','-Z',str(root/'EFI'),RAM)
    verify_files(RAM)
    try:
        # A lost mount acknowledgement still enters the unmount cleanup path.
        command('mount -t vfat -o rw /dev/block/by-name/esp '+MOUNT)
        backup['state']='STAGING_EFI_FILES';save()
        for name in kit['files']:
            target=MOUNT+'/'+name
            command('mkdir -p '+shlex.quote(str(Path(target).parent))+' && cp '+
                    shlex.quote(RAM+'/'+name)+' '+shlex.quote(target+'.full-win-new'))
        command('sync');verify_files(MOUNT,'.full-win-new')
        backup['state']='STAGED_EFI_FILES_VERIFIED';save()
        for name in ACTIVATE_LAST:
            command('cp '+shlex.quote(MOUNT+'/'+name)+' '+shlex.quote(MOUNT+'/'+name+'.pre-full-windows'))
        order=[name for name in kit['files'] if name not in ACTIVATE_LAST]+ACTIVATE_LAST
        backup['state']='ACTIVATING_BCD_LAST';save()
        for name in order:
            command('mv '+shlex.quote(MOUNT+'/'+name+'.full-win-new')+' '+shlex.quote(MOUNT+'/'+name))
        command('sync')
    finally:command('umount '+MOUNT)
    command('mount -t vfat -o ro /dev/block/by-name/esp '+MOUNT)
    try:
        verify_files(MOUNT)
        require(digest(MOUNT+'/sources/boot.wim')==expected_winpe,'Preserved WinPE WIM readback mismatch')
        for name,oldhash in backup['files'].items():
            require(digest(MOUNT+'/'+name+'.pre-full-windows')==oldhash,'Retained original boot file mismatch')
    finally:command('umount '+MOUNT)
    backup.update(state='ESP_BOOT_FILES_INSTALLED_AND_VERIFIED',winpe_wim_sha256=expected_winpe,
                  completed_utc=datetime.now(timezone.utc).isoformat());save()
    record.update(state='WINDOWS_VOLUME_AND_BOOT_FILES_VERIFIED',esp_backup=str(journal.resolve()),
                  boot_kit=str(a.kit_manifest.resolve()),windows_boot='UNTESTED')
    a.install_journal.write_text(json.dumps(record,indent=2)+'\n')
    print(json.dumps(record,indent=2))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kit-manifest',type=Path,required=True)
    p.add_argument('--install-journal',type=Path,required=True)
    p.add_argument('--boot-manifest',type=Path,required=True)
    p.add_argument('--winpe-manifest',type=Path,required=True)
    p.add_argument('--gpt-backup',type=Path,required=True)
    p.add_argument('--backup-dir',type=Path,required=True)
    a=p.parse_args()
    try:install(a)
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
