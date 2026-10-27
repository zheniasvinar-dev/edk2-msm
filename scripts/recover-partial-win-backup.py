#!/usr/bin/env python3
"""Recover a resumable raw prefix from the interrupted read-only win backup.

Host-only recovery of data, not verification of a restorable backup. A truncated
gzip member has no validated final CRC. The prefix and a subsequently captured
tail must pass full source/local SHA256 comparison before use for restoration.
"""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path

MIB=1024*1024


def recover(a):
    old=json.loads((a.backup/'manifest.json').read_text())
    if (old['device']['serial']!='a085d4d6d474' or old['partition']['size_bytes']!=0x600001000
        or old['logical_sector']!=4096 or old['state']!='INTERRUPTED_BY_OWNER_REQUESTED_SHUTDOWN'):
        raise ValueError('Expected the enrolled, interrupted Mi A3 win backup')
    if a.output.exists():raise ValueError('Preserve existing outputs; new directory required')
    a.output.mkdir(parents=True)
    raw=a.output/'win-original.img.partial'
    digest=hashlib.sha256();length=0;block=8*MIB;zero=bytes(block)
    with gzip.open(a.backup/'win-original.img.gz.partial','rb') as source,raw.open('xb') as output:
        try:
            while chunk:=source.read(block):
                if length+len(chunk)>old['partition']['size_bytes']:raise ValueError('Oversized archive')
                # Keep an integral MiB prefix for a subsequent bounded dd skip.
                if len(chunk)%MIB:chunk=chunk[:len(chunk)//MIB*MIB]
                if not chunk:break
                digest.update(chunk);length+=len(chunk)
                if chunk==zero[:len(chunk)]:output.seek(len(chunk),os.SEEK_CUR)
                else:output.write(chunk)
        except EOFError:
            pass # Expected for the explicitly interrupted compressed member.
        output.truncate(length)
    if not length or length%MIB:raise ValueError('No resumable full-MiB prefix recovered')
    state={'state':'RECOVERED_PREFIX_NOT_VERIFIED','device':old['device'],
           'disk_guid':old['disk_guid'],'partition':old['partition'],'logical_sector':4096,
           'source_sha256_before':old['source_sha256_before'],'prefix_bytes':length,
           'prefix_sha256':digest.hexdigest(),'raw_path':str(raw.resolve()),
           'source_archive':str((a.backup/'win-original.img.gz.partial').resolve()),
           'backup_usable_for_restore':False,'phone_access':False}
    (a.output/'manifest.json').write_text(json.dumps(state,indent=2)+'\n')
    print(json.dumps(state,indent=2))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--backup',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    try:recover(a)
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
