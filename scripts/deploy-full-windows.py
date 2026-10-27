#!/usr/bin/env python3
"""Write only the enrolled Mi A3 win volume through standard Fastboot sparse IO.

Requires a verified original win backup, original recovery boot_b, unchanged
CRC-validated GPT, exact image hashes/4Kn geometry and serial/product checks.
No erase, GPT write, partition resize, slot switch or critical-partition write.
Successful Fastboot transfer is explicitly not a readback/boot verification.
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import time
import uuid
from datetime import datetime,timezone
from laurelctl import (adb,adb_identity,assert_gpt_matches,check_backup,
                       fb_identity,fbvar,require,sha,validate_gpt_primary)


def local_preflight(a):
    require(a.serial=='a085d4d6d474','Only the enrolled Mi A3 is supported')
    require(not a.journal.exists(),'Existing install journal requires review')
    check_backup(a.boot_manifest,a.serial)
    original=json.loads(a.backup_manifest.read_text())
    require(original.get('state')=='VERIFIED' and original.get('backup_usable_for_restore') is True,
            'A complete verified original win backup is required')
    require(original['device']['serial']==a.serial and original['device']['product']=='laurel_sprout',
            'Foreign Windows backup')
    require(original['raw_sha256']==original['source_sha256_before'], 'Original backup hash mismatch')
    old=Path(original['raw_path'])
    require(old.is_file() and old.stat().st_size==0x600001000 and original['raw_bytes']==0x600001000,
            'Missing complete original win backup')
    print('Rechecking the original win backup SHA256 before overwriting the phone volume',flush=True)
    require(sha(old)==original['raw_sha256'],'Original win backup file changed')
    image=json.loads(a.image_manifest.read_text())
    require(image['state']=='EXPANDED_HASH_VERIFIED' and image['block_size']==4096 and
            image['expanded_bytes']==0x600001000 and image['dont_care_chunks']==0 and
            image['all_expanded_bytes_explicitly_written'] is True,'Invalid sparse image contract')
    require(image['partition']==original['partition'] and image['disk_guid']==original['disk_guid'],
            'Image and backup refer to different GPT layouts')
    source=Path(image['image'])
    require(source.is_file() and source.stat().st_size==image['sparse_bytes'],'Missing exact sparse image')
    print('Verifying the complete prepared sparse image SHA256',flush=True)
    require(sha(source)==image['sparse_sha256'],'Prepared sparse image changed')
    return original,image,source


def recovery_preflight(a,original):
    require(adb(a.serial,'get-state')=='recovery','Root recovery ADB is required')
    identity=adb_identity(a.serial)
    require(identity['active_slot']=='b','Expected enrolled active slot b')
    require(int(adb(a.serial,'shell','cat /sys/class/power_supply/battery/capacity'))>=30,
            'Charge the phone before the large volume write')
    require(adb(a.serial,'shell','readlink -f /dev/block/by-name/win')=='/dev/block/sda17',
            'Unexpected win backing block device')
    require(int(adb(a.serial,'shell','blockdev --getsize64 /dev/block/by-name/win'))==0x600001000,
            'Changed win size')
    require(int(adb(a.serial,'shell','blockdev --getss /dev/block/by-name/win'))==4096,
            'Changed sector size')
    mounted=adb(a.serial,'shell','while read dev rest; do if [ -b "$dev" ]; then readlink -f "$dev"; fi; done < /proc/mounts')
    require('/dev/block/sda17' not in mounted.splitlines(),'win must be unmounted')
    current=adb(a.serial,'exec-out','dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True)
    gpt=assert_gpt_matches(a.gpt_backup.read_bytes(),current)
    require(gpt['disk_guid']==original['disk_guid'],'Changed disk identity')
    decoded=validate_gpt_primary(current)
    entry=decoded['array_bytes'][16*decoded['entry_size']:17*decoded['entry_size']]
    require(len(entry)>=128 and entry[56:128].decode('utf-16le').rstrip('\0')=='win','GPT17 is not win')
    first,last=struct.unpack_from('<QQ',entry,32)
    require(str(uuid.UUID(bytes_le=entry[16:32]))==original['partition']['partition_guid'] and
            first==original['partition']['first_lba'] and last==original['partition']['last_lba'],
            'Changed win GUID or physical bounds')
    boot=check_backup(a.boot_manifest,a.serial)
    require(adb(a.serial,'shell','sha256sum /dev/block/by-name/boot_b').split()[0]
            ==boot['partitions']['boot_b']['sha256'],'Original recovery boot_b must be restored first')
    return identity,gpt


def flash(a):
    original,image,source=local_preflight(a)
    identity,gpt=recovery_preflight(a,original)
    state={'state':'PREFLIGHT_VERIFIED','device':identity,'gpt':gpt,
           'target':'win','partition':image['partition'],'expanded_sha256':image['expanded_sha256'],
           'sparse_sha256':image['sparse_sha256'],'original_win_backup':str(a.backup_manifest.resolve()),
           'writes_gpt':False,'erases_userdata':False,'resizes_partitions':False,
           'started_utc':datetime.now(timezone.utc).isoformat()}
    def save():
        a.journal.parent.mkdir(parents=True,exist_ok=True)
        a.journal.write_text(json.dumps(state,indent=2)+'\n')
    save()
    adb(a.serial,'reboot','bootloader')
    for _ in range(30):
        devices=subprocess.check_output(['fastboot','devices'],text=True,timeout=5)
        if a.serial in devices.split():break
        time.sleep(1)
    else:raise RuntimeError('Fastboot did not enumerate; no Windows write attempted')
    fb_identity(a.serial,powered=True)
    require(int(fbvar(a.serial,'partition-size:win'),16)==image['expanded_bytes'],'Fastboot win size mismatch')
    state['state']='WIN_FLASH_IN_PROGRESS';save()
    command=['fastboot','-s',a.serial,'-S','128M','flash','win',str(source)]
    print('Writing full Windows to win; preserving GPT, userdata, boot_a and WinPE',flush=True)
    result=subprocess.run(command,timeout=2400)
    state['fastboot_exit_code']=result.returncode
    state['state']='WIN_FLASH_FINISHED_READBACK_REQUIRED' if result.returncode==0 else 'WIN_FLASH_FAILED_REVIEW_REQUIRED'
    save()
    require(result.returncode==0,'Fastboot write failed; verified original backup is retained')
    print('Fastboot transfer completed. Full recovery readback is still required.',flush=True)
    subprocess.run(['fastboot','-s',a.serial,'reboot','recovery'],check=True,timeout=30)
    state['state']='AWAITING_RECOVERY_ADB_READBACK';save()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--serial',required=True)
    p.add_argument('--image-manifest',type=Path,required=True)
    p.add_argument('--backup-manifest',type=Path,required=True)
    p.add_argument('--boot-manifest',type=Path,required=True)
    p.add_argument('--gpt-backup',type=Path,required=True)
    p.add_argument('--journal',type=Path,required=True)
    p.add_argument('--write-win',action='store_true',help='Execute the explicitly enrolled win-only write')
    a=p.parse_args()
    try:
        if a.write_win:flash(a)
        else:
            original,image,source=local_preflight(a)
            print(json.dumps({'state':'LOCAL_INPUTS_VERIFIED_NO_WRITE','image':str(source),
                              'target':'win','bytes':image['expanded_bytes']},indent=2))
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
