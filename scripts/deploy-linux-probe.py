#!/usr/bin/env python3
"""Copy a verified Linux probe into a dedicated ESP directory through root ADB.

Requires original boot_b readback and the existing serial-bound boot backups.
Existing files in the destination directory are never replaced.
"""
import argparse
import json
from pathlib import Path
import sys
import subprocess

from laurelctl import Refusal, adb, adb_identity, check_backup, require, sha

MOUNT = '/mnt/laurel_linux_probe'
DEST = MOUNT + '/EFI/LaurelLinux'


def deploy(args):
    revision = getattr(args, 'revision', None)
    require(revision in (None, 'legacy-smccc', 'legacy-initrd'), 'Unknown payload revision')
    dest = DEST + ('/' + revision if revision else '')
    metadata = json.loads((args.payload / 'payload.json').read_text())
    for name in ('linux.efi', 'initrd.cpio.gz'):
        path = args.payload / name
        require(path.is_file() and sha(path) == metadata['files'][name], 'Invalid payload: ' + name)
    manifest = check_backup(args.manifest, args.serial)
    identity = adb_identity(args.serial)
    original = adb(args.serial, 'shell', 'sha256sum /dev/block/by-name/boot_b').split()[0]
    require(original == manifest['partitions']['boot_b']['sha256'], 'Original boot_b readback required before ESP deployment')
    adb(args.serial, 'shell', 'mkdir -p ' + MOUNT)
    adb(args.serial, 'shell', 'mount -t vfat -o rw /dev/block/by-name/esp ' + MOUNT)
    copied = {}
    try:
        # Refuse an existing directory before copying any data. Do not delete
        # partial results after an error: they are retained for inspection.
        adb(args.serial, 'shell', 'test ! -e ' + dest)
        available, unit = map(int, adb(args.serial, 'shell', "stat -f -c '%a %S' " + MOUNT).split())
        required = sum((args.payload / name).stat().st_size for name in ('linux.efi', 'initrd.cpio.gz'))
        require(available * unit > required + 16 * 1024 * 1024, 'Insufficient free ESP space')
        adb(args.serial, 'shell', 'mkdir -p ' + dest)
        for name in ('linux.efi', 'initrd.cpio.gz'):
            adb(args.serial, 'push', '-Z', str(args.payload / name), dest + '/' + name)
            digest = adb(args.serial, 'shell', 'sha256sum ' + dest + '/' + name).split()[0]
            require(digest == metadata['files'][name], 'Device file readback failed: ' + name)
            copied[name] = digest
        adb(args.serial, 'shell', 'sync')
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)
    return {'device': identity, 'original_boot_b_sha256': original,
            'destination': dest.removeprefix(MOUNT).replace('/', '\\'), 'verified_device_files': copied,
            'result': 'FILES_COPIED_AND_READBACK_VERIFIED', 'kernel_execution': 'UNKNOWN'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--payload', type=Path, required=True)
    parser.add_argument('--revision', choices=('legacy-smccc', 'legacy-initrd'))
    args = parser.parse_args()
    try:
        result = deploy(args)
    except (OSError, ValueError, KeyError, Refusal, subprocess.SubprocessError) as error:
        parser.exit(1, f'Linux probe deployment refused/failed: {error}\n')
    json.dump(result, sys.stdout, indent=2)
    print()


if __name__ == '__main__':
    main()
