#!/usr/bin/env python3
"""Read back the complete installed win volume in root recovery; never writes blocks."""
import argparse
import json
from pathlib import Path
import subprocess
from datetime import datetime,timezone
from laurelctl import adb,adb_identity,assert_gpt_matches,require


def verify(a):
    record=json.loads(a.journal.read_text())
    require(record['state'] in ('AWAITING_RECOVERY_ADB_READBACK','WIN_FLASH_FINISHED_READBACK_REQUIRED',
                               'READING_BACK_WIN'),'No completed win transfer to verify')
    serial=record['device']['serial']
    require(serial=='a085d4d6d474' and adb(serial,'get-state')=='recovery','Enrolled recovery required')
    require(adb_identity(serial)==record['device'],'Changed recovery identity')
    current=adb(serial,'exec-out','dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True)
    assert_gpt_matches(a.gpt_backup.read_bytes(),current)
    require(adb(serial,'shell','readlink -f /dev/block/by-name/win')=='/dev/block/sda17','Wrong readback target')
    require(int(adb(serial,'shell','blockdev --getsize64 /dev/block/by-name/win'))==record['partition']['size_bytes'],
            'Changed target size')
    record['state']='READING_BACK_WIN';a.journal.write_text(json.dumps(record,indent=2)+'\n')
    print('Reading the complete installed Windows volume SHA256',flush=True)
    # Hash the block device directly. A large dd-to-pipe transfer is needlessly
    # expensive in this recovery and adds no integrity check to SHA256.
    result=subprocess.run(['adb','-s',serial,'shell',
        'sha256sum /dev/block/by-name/win'],
        capture_output=True,text=True,check=True,timeout=2400)
    words=result.stdout.split()
    require(len(words)==2 and len(words[0])==64,'Incomplete device SHA256')
    record['readback_sha256']=words[0]
    record['readback_completed_utc']=datetime.now(timezone.utc).isoformat()
    record['state']='WIN_READBACK_VERIFIED' if words[0]==record['expanded_sha256'] else 'WIN_READBACK_MISMATCH'
    a.journal.write_text(json.dumps(record,indent=2)+'\n')
    require(record['state']=='WIN_READBACK_VERIFIED','Installed volume differs from prepared Windows image')
    print(json.dumps(record,indent=2),flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--journal',type=Path,required=True)
    p.add_argument('--gpt-backup',type=Path,required=True)
    a=p.parse_args()
    try:verify(a)
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
