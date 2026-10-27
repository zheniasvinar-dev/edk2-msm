#!/usr/bin/env python3
"""Read-only serial/GPT-bound backup of the existing Mi A3 win partition.

Streams gzip to the PC, verifies its full uncompressed length and SHA256 against
source hashes before/after, and creates a sparse raw mirror for NTFS inspection.
No phone block device is opened for writing. Interrupted output is retained.
"""
import argparse
import datetime
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time
from laurelctl import adb, adb_identity, check_backup, require, sha, assert_gpt_matches


def backup(args):
    require(not args.output.exists(), 'Backup output already exists')
    args.output.mkdir(parents=True)
    layout=json.loads(args.layout.read_text())
    matches=[p for p in layout['partitions'] if p['name']=='win']
    require(len(matches)==1 and matches[0]['number']==17, 'Unexpected win GPT identity')
    part=matches[0]
    require(layout['logical_sector']==4096 and part['size_bytes']==0x600001000,
            'Unexpected enrolled win geometry')
    check_backup(args.boot_manifest,args.serial)
    identity=adb_identity(args.serial)
    require(adb(args.serial,'shell','readlink -f /dev/block/by-name/win')=='/dev/block/sda17',
            'Unexpected win backing device')
    require(int(adb(args.serial,'shell','blockdev --getsize64 /dev/block/by-name/win'))==part['size_bytes'],
            'Changed win size')
    require(int(adb(args.serial,'shell','blockdev --getss /dev/block/by-name/win'))==4096,
            'Changed logical sector size')
    mounts=adb(args.serial,'shell','cat /proc/mounts')
    require(not any(p in mounts for p in ('/dev/block/sda17 ','/dev/block/by-name/win ')),
            'win must be unmounted for a consistent raw backup')
    actual=adb(args.serial,'exec-out','dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True)
    assert_gpt_matches(args.gpt_backup.read_bytes(), actual)
    state={'started_utc':datetime.datetime.now(datetime.timezone.utc).isoformat(),
           'device':identity,'disk_guid':layout['disk_guid'],'partition':part,
           'logical_sector':4096,'phone_writes':False,'state':'HASHING_SOURCE'}
    journal=args.output/'manifest.json'
    def save():journal.write_text(json.dumps(state,indent=2)+'\n')
    def source_sha():
        result=subprocess.run(['adb','-s',args.serial,'shell','sha256sum /dev/block/by-name/win'],
                              capture_output=True,text=True,check=True,timeout=1800)
        words=result.stdout.split()
        require(len(words)==2 and len(words[0])==64, 'Missing source SHA256')
        return words[0]
    save();print('Hashing original win partition',flush=True)
    state['source_sha256_before']=source_sha();state['state']='STREAMING_GZIP';save()
    archive=args.output/'win-original.img.gz.partial'
    # Remote diagnostics stay in recovery RAM, never in the binary ADB stream.
    command=('dd if=/dev/block/by-name/win bs=1048576 2>/tmp/laurel-win-backup-dd.log '
             '| gzip -1 -c 2>/tmp/laurel-win-backup-gzip.log')
    with archive.open('xb') as output, (args.output/'adb-stream-stderr.txt').open('wb') as errors:
        process=subprocess.Popen(['adb','-s',args.serial,'exec-out',command],stdout=subprocess.PIPE,stderr=errors)
        last=time.monotonic();total=0
        try:
            while chunk:=process.stdout.read(1024*1024):
                output.write(chunk);total+=len(chunk)
                if time.monotonic()-last>15:
                    state['compressed_bytes']=total;save()
                    print('Compressed bytes received:',total,flush=True);last=time.monotonic()
            require(process.wait(timeout=30)==0,'ADB gzip stream failed')
        except BaseException:
            process.terminate();process.wait(timeout=30);raise
    state['compressed_bytes']=archive.stat().st_size;state['state']='VERIFYING_LOCAL';save()
    print('Checking gzip and creating sparse raw mirror',flush=True)
    raw=args.output/'win-original.img.partial'
    digest=hashlib.sha256();total=0;zero=bytes(8*1024*1024)
    with gzip.open(archive,'rb') as source, raw.open('xb') as output:
        while chunk:=source.read(len(zero)):
            total+=len(chunk);require(total<=part['size_bytes'],'Backup expands beyond win size')
            digest.update(chunk)
            if chunk==zero[:len(chunk)]:output.seek(len(chunk),os.SEEK_CUR)
            else:output.write(chunk)
        output.truncate(total)
    require(total==part['size_bytes'],'Truncated source/backup stream')
    state['raw_bytes']=total;state['raw_sha256']=digest.hexdigest()
    require(state['raw_sha256']==state['source_sha256_before'],'Source/backup hash mismatch')
    state['state']='HASHING_SOURCE_AFTER';save()
    state['source_sha256_after']=source_sha()
    require(state['source_sha256_after']==state['raw_sha256'],'Source changed during backup')
    require(sha(raw)==state['raw_sha256'],'Sparse raw mirror readback mismatch')
    state['gzip_sha256']=sha(archive)
    final_archive=args.output/'win-original.img.gz';final_raw=args.output/'win-original.img'
    archive.rename(final_archive);raw.rename(final_raw)
    state.update(state='VERIFIED',gzip_path=str(final_archive.resolve()),raw_path=str(final_raw.resolve()),
                 completed_utc=datetime.datetime.now(datetime.timezone.utc).isoformat())
    save();print(json.dumps(state,indent=2),flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--serial',required=True)
    p.add_argument('--boot-manifest',type=Path,required=True)
    p.add_argument('--layout',type=Path,required=True)
    p.add_argument('--gpt-backup',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    try:backup(a)
    except Exception as e:p.exit(1,str(e)+'\n')


if __name__=='__main__':main()
