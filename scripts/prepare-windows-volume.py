#!/usr/bin/env python3
"""Apply verified ARM64 Windows into a new host-only NTFS volume image.

Only a newly created regular file under workspace artifacts/ is formatted.
wimlib writes through a loop device whose backing file is verified first.
No ADB, Fastboot, phone partition, host physical disk or GPT is modified.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
from datetime import datetime,timezone

WORK=Path(__file__).resolve().parents[2]


def digest(path):
    with path.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()


def prepare(a):
    output=a.output.resolve();root=(WORK/'artifacts').resolve()
    if root not in output.parents or output.exists():raise ValueError('New artifacts/ output directory required')
    media=json.loads(a.manifest.read_text());layout=json.loads(a.layout.read_text())
    if media.get('architecture')!='ARM64' or media.get('edition')!='Professional' or not media.get('boot_file_signatures_verified'):
        raise ValueError('Verified official ARM64 Pro media required')
    if digest(a.wim)!=media['wim_sha256']:raise ValueError('WIM hash mismatch')
    matches=[p for p in layout['partitions'] if p['name']=='win']
    if len(matches)!=1 or layout['logical_sector']!=4096:raise ValueError('Unexpected enrolled win geometry')
    part=matches[0]
    if part['size_bytes']!=0x600001000 or part['number']!=17:raise ValueError('Changed target size/number')
    output.mkdir(parents=True)
    image=output/'windows-ntfs.img'
    with image.open('xb') as f:f.truncate(part['size_bytes'])
    record={'created_utc':datetime.now(timezone.utc).isoformat(),'state':'FORMATTING_HOST_FILE',
            'phone_access':False,'host_physical_disk_access':False,'disk_guid':layout['disk_guid'],
            'partition':part,'logical_sector':4096,'image':str(image),'wim_sha256':media['wim_sha256'],
            'windows_version':media['selected']['FileName'],'activation_modified':False,
            'drivers_injected':False,'phone_deployment':'NOT_STARTED','boot_configuration':'NOT_CREATED'}
    manifest=output/'manifest.json'
    def save():manifest.write_text(json.dumps(record,indent=2)+'\n')
    save()
    with (output/'mkntfs.txt').open('w') as log:
        subprocess.run(['mkntfs','--force','--quick','--sector-size','4096','--cluster-size','4096',
                        '--partition-start',str(part['first_lba']),'--label','Windows',str(image)],
                       check=True,stdout=log,stderr=subprocess.STDOUT,timeout=120)
    boot=image.open('rb').read(4096)
    if boot[3:11]!=b'NTFS    ' or struct.unpack_from('<H',boot,11)[0]!=4096:
        raise ValueError('Host NTFS geometry validation failed')
    loop=subprocess.check_output(['losetup','--find','--show','--sector-size','4096',str(image)],text=True).strip()
    try:
        device=Path(loop);info=device.stat()
        if not stat.S_ISBLK(info.st_mode) or os.major(info.st_rdev)!=7:raise ValueError('Expected loop block device')
        backing=Path('/sys/class/block')/device.name/'loop/backing_file'
        if Path(backing.read_text().strip()).resolve()!=image.resolve():raise ValueError('Wrong loop backing file')
        record.update(state='APPLYING_WINDOWS_TO_HOST_IMAGE',loop_device=loop);save()
        print('Applying official Windows ARM64 to host NTFS image',flush=True)
        with (output/'wimapply.txt').open('w') as log:
            subprocess.run(['wimlib-imagex','apply',str(a.wim),'1',loop,'--check','--strict-acls'],
                           check=True,stdout=log,stderr=subprocess.STDOUT,timeout=3600)
    finally:
        subprocess.run(['losetup','--detach',loop],check=True,timeout=30)
    record.update(state='VERIFYING_APPLIED_BOOT_FILES',loop_detached=True);save()
    boot_files={}
    for name,path in [('bootmgfw.efi','/Windows/Boot/EFI/bootmgfw.efi'),
                      ('winload.efi','/Windows/System32/winload.efi'),
                      ('ntoskrnl.exe','/Windows/System32/ntoskrnl.exe')]:
        data=subprocess.check_output(['ntfscat',str(image),path],timeout=120)
        actual=hashlib.sha256(data).hexdigest()
        if actual!=media['boot_files'][name]['sha256']:raise ValueError('Applied boot-file hash mismatch: '+name)
        boot_files[name]=actual
    with (output/'ntfsinfo.txt').open('w') as log:
        subprocess.run(['ntfsinfo','--mft',str(image)],check=True,stdout=log,stderr=subprocess.STDOUT,timeout=120)
    record.update(state='APPLIED_AND_BOOT_FILES_VERIFIED',boot_files=boot_files,
                  image_bytes=image.stat().st_size,image_sha256=digest(image),
                  finished_utc=datetime.now(timezone.utc).isoformat())
    save();print(json.dumps(record,indent=2),flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--wim',type=Path,required=True)
    p.add_argument('--manifest',type=Path,required=True)
    p.add_argument('--layout',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    try:prepare(a)
    except Exception as e:p.exit(1,str(e)+'\n')


if __name__=='__main__':main()
