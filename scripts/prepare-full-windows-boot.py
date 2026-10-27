#!/usr/bin/env python3
"""Stage matching Microsoft ARM64 boot files and a dual-entry BCD on the PC.

No phone access or ESP modification. Existing WinPE files are not deleted.
The retained BCD entry expects the phone's existing sources/boot.wim.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

WORK=Path(__file__).resolve().parents[2]


def sha(path):
    with path.open('rb') as source:return hashlib.file_digest(source,'sha256').hexdigest()


def prepare(a):
    output=a.output.resolve()
    if (WORK/'artifacts').resolve() not in output.parents or output.exists():
        raise ValueError('New host artifacts directory required')
    media=json.loads(a.media_manifest.read_text());bcd=json.loads(a.bcd_manifest.read_text())
    if not media.get('boot_file_signatures_verified') or sha(a.wim)!=media['wim_sha256']:
        raise ValueError('Verified official ARM64 WIM required')
    if sha(a.bcd)!=bcd['output_sha256'] or not bcd['winpe_object_unchanged']:
        raise ValueError('Validated dual-entry BCD required')
    output.mkdir(parents=True);extract=output/'extracted'
    with (output/'extract.txt').open('w') as log:
        subprocess.run(['wimlib-imagex','extract',str(a.wim.resolve()),'1',
                        '/Windows/Boot/EFI','/Windows/Boot/Fonts','/Windows/Boot/Resources',
                        '--dest-dir='+str(extract),'--preserve-dir-structure','--check'],
                       check=True,stdout=log,stderr=subprocess.STDOUT,timeout=600)
    source=extract/'Windows/Boot';stage=output/'esp-files'
    boot=stage/'EFI/Microsoft/Boot'
    shutil.copytree(source/'EFI',boot)
    shutil.copytree(source/'Fonts',boot/'Fonts')
    shutil.copytree(source/'Resources',boot/'Resources')
    if sha(boot/'bootmgfw.efi')!=media['boot_files']['bootmgfw.efi']['sha256']:
        raise ValueError('Staged Boot Manager hash mismatch')
    shutil.copy2(a.bcd,boot/'BCD')
    fallback=stage/'EFI/BOOT/BOOTAA64.EFI';fallback.parent.mkdir(parents=True)
    shutil.copy2(boot/'bootmgfw.efi',fallback)
    files={str(p.relative_to(stage)):sha(p) for p in sorted(stage.rglob('*')) if p.is_file()}
    result={'state':'HOST_BOOT_FILES_VERIFIED','architecture':'ARM64',
            'phone_deployment':'NOT_STARTED','file_root':str(stage),
            'files':files,'total_bytes':sum(p.stat().st_size for p in stage.rglob('*') if p.is_file()),
            'default_entry':'FULL_WINDOWS','retained_entry':'EXISTING_WINPE',
            'winpe_wim_included':False,'deletes_existing_esp_files':False,
            'bcd_sha256':bcd['output_sha256'],'wim_sha256':media['wim_sha256'],
            'disk_guid':bcd['disk_guid'],'partition_guid':bcd['partition_guid'],
            'windows_boot_manager_validation':'UNTESTED'}
    (output/'manifest.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps(result,indent=2))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--wim',type=Path,required=True)
    p.add_argument('--media-manifest',type=Path,required=True)
    p.add_argument('--bcd',type=Path,required=True)
    p.add_argument('--bcd-manifest',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    try:prepare(a)
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
