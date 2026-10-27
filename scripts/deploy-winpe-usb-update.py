#!/usr/bin/env python3
"""Replace only ESP sources/boot.wim, retaining the current verified WinPE.

Uses 8-MiB RAM-staged chunks with individual hashes and a final remounted
readback. Does not write raw partitions, boot images, BCD or firmware files.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path
import shlex
import subprocess
import tempfile
from laurelctl import Refusal, adb, adb_identity, check_backup, require, sha

MOUNT = '/mnt/laurel_winpe_usb'
CURRENT = MOUNT + '/sources/boot.wim'
SAVED = CURRENT + '.pre-usb-diagnostic-v23'
STAGED = CURRENT + '.usb-diagnostic-staged'
PIECE = '/tmp/laurel-winpe-usb-piece'


def update_paths(args):
    tag=getattr(args,'retained_tag',None)
    require(tag is None or re.fullmatch(r'v[0-9]{1,4}-[a-z0-9-]{1,32}',tag),
            'Unsafe retained update tag')
    return (SAVED,STAGED) if tag is None else (CURRENT+'.pre-'+tag,CURRENT+'.staged-'+tag)


def preflight(args):
    update_paths(args)
    data = json.loads(args.manifest.read_text())
    require(data.get('windows_architecture') == 'ARM64' and data.get('windows_build') == 19041,
            'Expected verified ARM64 WinPE build19041')
    require(data.get('microsoft_signature_and_timestamp_verified') is True and
            data.get('wim_integrity_verified') is True and data.get('wpeinit_enabled') is True,
            'Publisher/WIM provenance and Wpeinit customization required')
    require(args.wim.is_file() and sha(args.wim) == data['files']['sources/boot.wim'],
            'New WIM hash mismatch')
    require(args.previous_wim.is_file() and sha(args.previous_wim) == data['previous_boot_wim_sha256'],
            'Current WinPE local backup mismatch')
    boot = check_backup(args.boot_manifest, args.serial)
    require(not args.journal.exists(), 'Existing update journal requires manual review')
    return data, boot


def deploy(args):
    retained,staged=update_paths(args)
    data, boot = preflight(args)
    subprocess.run(['wimlib-imagex', 'verify', str(args.wim)], check=True, stdout=subprocess.DEVNULL)
    identity = adb_identity(args.serial)
    wanted = data['files']['sources/boot.wim']
    old = data['previous_boot_wim_sha256']
    require(adb(args.serial, 'shell', 'sha256sum /dev/block/by-name/boot_b').split()[0] ==
            boot['partitions']['boot_b']['sha256'], 'Original boot_b readback required')
    journal = {'device': identity, 'state': 'PREFLIGHT', 'previous_wim_sha256': old,
               'new_wim_sha256': wanted, 'local_previous_wim': str(args.previous_wim.resolve()),
               'retained': retained, 'verified_bytes': 0, 'raw_partition_writes': False}

    def save():
        args.journal.parent.mkdir(parents=True, exist_ok=True)
        args.journal.write_text(json.dumps(journal, indent=2) + '\n')

    def exists(path):
        return adb(args.serial, 'shell', 'if [ -e ' + shlex.quote(path) +
                   ' ]; then echo yes; else echo no; fi') == 'yes'

    def remote_sha(path):
        result = adb(args.serial, 'shell', 'sha256sum ' + shlex.quote(path)).split()
        require(len(result) >= 2, 'Missing device file hash')
        return result[0]

    adb(args.serial, 'shell', 'mkdir -p ' + MOUNT)
    adb(args.serial, 'shell', 'mount -t vfat -o ro /dev/block/by-name/esp ' + MOUNT)
    try:
        require(remote_sha(CURRENT) == old, 'Installed WinPE differs from the provided backup')
        require(not exists(retained) and not exists(staged), 'Retained/staged update already exists')
        available, blocksize = map(int, adb(args.serial, 'shell', "stat -f -c '%a %S' " + MOUNT).split())
        require(available * blocksize > args.wim.stat().st_size + 16*1024*1024,
                'Not enough ESP space to preserve current WIM and stage replacement')
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)
    save()
    try:
        # A lost reply can mean the mount succeeded. Enter cleanup scope before
        # sending it, so an ambiguous transport failure still attempts unmount.
        adb(args.serial, 'shell', 'mount -t vfat -o rw /dev/block/by-name/esp ' + MOUNT)
        journal['state'] = 'STAGING'; save()
        adb(args.serial, 'shell', ': > ' + shlex.quote(staged))
        with tempfile.TemporaryDirectory() as directory, args.wim.open('rb') as stream:
            chunk = Path(directory) / 'piece.bin'
            while contents := stream.read(8*1024*1024):
                chunk.write_bytes(contents)
                expected = hashlib.sha256(contents).hexdigest()
                for attempt in range(3):
                    adb(args.serial, 'push', '-Z', str(chunk), PIECE)
                    if remote_sha(PIECE) == expected:
                        break
                else:
                    raise Refusal('Repeated transfer corruption; staged file retained, current WIM unchanged')
                adb(args.serial, 'shell', 'cat ' + PIECE + ' >> ' + shlex.quote(staged))
                journal['verified_bytes'] += len(contents); save()
        adb(args.serial, 'shell', 'sync')
        require(remote_sha(staged) == wanted, 'Assembled WIM hash mismatch')
        require(remote_sha(CURRENT) == old, 'Current WIM changed during staging')
        journal['state'] = 'STAGE_VERIFIED'; save()
        adb(args.serial, 'shell', 'mv ' + shlex.quote(CURRENT) + ' ' + shlex.quote(retained))
        journal['state'] = 'OLD_RETAINED'; save()
        adb(args.serial, 'shell', 'mv ' + shlex.quote(staged) + ' ' + shlex.quote(CURRENT))
        adb(args.serial, 'shell', 'sync')
        journal['state'] = 'ACTIVATED_READBACK_PENDING'; save()
    except Exception:
        journal['interrupted_at'] = journal['state']
        journal['state'] = 'INTERRUPTED_REVIEW_REQUIRED'; save()
        raise
    finally:
        try:
            adb(args.serial, 'shell', 'rm -f ' + PIECE)
        finally:
            # Failure to remove a RAM staging piece must not skip FAT unmount.
            adb(args.serial, 'shell', 'umount ' + MOUNT)
    adb(args.serial, 'shell', 'mount -t vfat -o ro /dev/block/by-name/esp ' + MOUNT)
    try:
        require(remote_sha(CURRENT) == wanted and remote_sha(retained) == old,
                'Remounted WIM or retained backup readback mismatch')
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)
    journal['state'] = 'INSTALLED_AND_READBACK_VERIFIED'; save()
    return journal


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--serial', required=True)
    p.add_argument('--boot-manifest', type=Path, required=True)
    p.add_argument('--manifest', type=Path, required=True)
    p.add_argument('--wim', type=Path, required=True)
    p.add_argument('--previous-wim', type=Path, required=True)
    p.add_argument('--journal', type=Path, required=True)
    p.add_argument('--retained-tag', help='Versioned backup/staging suffix, e.g. v35-storage-diag')
    args = p.parse_args()
    try:
        result = deploy(args)
    except (OSError, ValueError, KeyError, Refusal, subprocess.SubprocessError) as error:
        p.exit(1, str(error) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
