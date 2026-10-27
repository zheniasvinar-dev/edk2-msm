#!/usr/bin/env python3
"""Capture the remaining win backup tail in recovery; verify the complete image.

Only reads the phone. A recovered prefix is not trusted until the full raw image
matches the independently captured original device SHA256. This validates that
prior snapshot, not an assertion that the present source has never changed.
"""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import subprocess
import threading
from datetime import datetime,timezone
from laurelctl import adb,adb_identity,check_backup,require,sha,assert_gpt_matches


def complete(a):
    journal=a.backup/'manifest.json';state=json.loads(journal.read_text())
    require(state['state'] in ('RECOVERED_PREFIX_NOT_VERIFIED','TAIL_CAPTURE_INTERRUPTED'),
            'Expected a recovered, unverified prefix')
    serial=state['device']['serial'];check_backup(a.boot_manifest,serial)
    identity=adb_identity(serial)
    require(identity==state['device'],'Changed device/slot identity')
    require(adb(serial,'shell','readlink -f /dev/block/by-name/win')=='/dev/block/sda17','Changed win backing')
    part=state['partition'];size=part['size_bytes'];prefix=state['prefix_bytes']
    require(state['logical_sector']==4096 and size==0x600001000 and prefix%(1024*1024)==0,
            'Changed backup geometry')
    require(int(adb(serial,'shell','blockdev --getsize64 /dev/block/by-name/win'))==size,'Changed partition size')
    require(int(adb(serial,'shell','blockdev --getss /dev/block/by-name/win'))==4096,'Changed logical sector')
    assert_gpt_matches(a.gpt_backup.read_bytes(),adb(serial,'exec-out',
        'dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True))
    mounts=adb(serial,'shell','cat /proc/mounts')
    require('/dev/block/sda17 ' not in mounts and '/dev/block/by-name/win ' not in mounts,'win is mounted')
    raw=Path(state['raw_path'])
    require(raw.resolve().parent==a.backup.resolve() and raw.name=='win-original.img.partial',
            'Unexpected local prefix path')
    require(raw.is_file() and raw.stat().st_size>=prefix,'Missing prefix')
    def save():journal.write_text(json.dumps(state,indent=2)+'\n')
    state.update(state='TAIL_CAPTURE',tail_expected_bytes=size-prefix,phone_block_writes=False);save()
    # Only a numeric offset, derived from the enrolled local record, is inserted.
    command=f'dd if=/dev/block/by-name/win bs=1048576 skip={prefix//1048576} 2>/tmp/laurel-win-tail-dd.log | gzip -1 -c'
    process=subprocess.Popen(['adb','-s',serial,'exec-out',command],stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    timer=threading.Timer(600,process.kill);timer.start()
    received=0
    try:
        with gzip.GzipFile(fileobj=process.stdout) as source,raw.open('r+b') as output:
            output.truncate(prefix);output.seek(prefix)
            zero=bytes(8*1024*1024)
            while chunk:=source.read(len(zero)):
                received+=len(chunk);require(prefix+received<=size,'Oversized backup tail')
                if chunk==zero[:len(chunk)]:output.seek(len(chunk),1)
                else:output.write(chunk)
            output.truncate(prefix+received)
        require(process.wait(timeout=30)==0,'ADB tail stream failed')
        require(prefix+received==size,'Truncated backup tail')
    except BaseException:
        process.kill();process.wait(timeout=30)
        state.update(state='TAIL_CAPTURE_INTERRUPTED',tail_received_bytes=received);save();raise
    finally:timer.cancel()
    state.update(state='VERIFYING_COMPLETE_RAW',tail_received_bytes=received);save()
    digest=sha(raw)
    require(digest==state['source_sha256_before'],'Complete backup differs from the original device snapshot')
    final=raw.with_suffix('');require(not final.exists(),'Verified backup path already exists')
    raw.rename(final)
    state.update(state='VERIFIED',phone_access=True,phone_block_writes=False,raw_path=str(final.resolve()),raw_bytes=size,raw_sha256=digest,
                 backup_usable_for_restore=True,verification='FULL_SHA256_MATCH_PRIOR_DEVICE_SNAPSHOT',
                 current_source_full_hash_verified=False,completed_utc=datetime.now(timezone.utc).isoformat())
    save();print(json.dumps(state,indent=2))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--backup',type=Path,required=True)
    p.add_argument('--boot-manifest',type=Path,required=True)
    p.add_argument('--gpt-backup',type=Path,required=True)
    a=p.parse_args()
    try:complete(a)
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
