#!/usr/bin/env python3
"""Stage verified ARM64 WinPE on the existing ESP, preserving replaced files.

Requires serial-bound boot backups, matching original boot_b and a verified
full ESP tar backup. No partition-table or raw partition write is performed.
"""
import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import shlex
import subprocess
import sys
import tarfile
import tempfile
from laurelctl import Refusal, adb, adb_identity, check_backup, require, sha

MOUNT = '/mnt/laurel_winpe_install'
STAGE = MOUNT + '/LaurelWinPEStage'
SUFFIX = '.pre-codex-winpe19041'


def deploy(args):
    metadata = json.loads(args.media_manifest.read_text())
    require(metadata.get('windows_architecture') == 'ARM64' and metadata.get('windows_build') == 19041,
            'Expected the prepared ARM64 Windows 10 PE input')
    require(metadata.get('microsoft_signature_and_timestamp_verified') is True and
            metadata.get('wim_integrity_verified') is True, 'Publisher and WIM verification required')
    paths = metadata['files']
    require(0 < len(paths) <= 1000, 'Unexpected media file count')
    for relative, digest in paths.items():
        path = PurePosixPath(relative)
        require(not path.is_absolute() and '..' not in path.parts and '\\' not in relative,
                'Unsafe media path')
        require(not relative.lower().startswith('efi/laurellinux'), 'Linux probe directory is protected')
        local = args.media / relative
        require(local.is_file() and sha(local) == digest, 'Invalid media file: ' + relative)
    boot = check_backup(args.boot_manifest, args.serial)
    backup = json.loads(args.esp_backup.read_text())
    require(backup.get('serial') == args.serial and backup.get('result') == 'ESP_BACKUP_VERIFIED',
            'An enrolled verified ESP backup is required')
    archive = Path(backup['archive'])
    require(archive.is_file() and archive.stat().st_size == backup['size'] and
            sha(archive) == backup['host_sha256'] == backup['device_tar_sha256'], 'ESP backup integrity failure')
    if args.resume_staged:
        previous = json.loads(args.journal.read_text())
        require(previous.get('state') == 'INTERRUPTED_REVIEW_JOURNAL_AND_BACKUP' and
                previous.get('installed') == [] and previous.get('device', {}).get('serial') == args.serial,
                'Only an interrupted staging attempt with zero installed files can resume')
        args.journal.with_suffix('.first-attempt.json').write_text(json.dumps(previous, indent=2) + '\n')
    else:
        require(not args.journal.exists(), 'Refusing to overwrite an existing deployment journal')
    identity = adb_identity(args.serial)
    require(adb(args.serial, 'shell', 'sha256sum /dev/block/by-name/boot_b').split()[0] ==
            boot['partitions']['boot_b']['sha256'], 'Original boot_b readback required')
    adb(args.serial, 'shell', 'mkdir -p ' + MOUNT)
    adb(args.serial, 'shell', 'mount -t vfat -o ro /dev/block/by-name/esp ' + MOUNT)
    try:
        if args.resume_staged:
            # Staging added files and changed directory mtimes. Verify every
            # original file against the authenticated archive before activation.
            originals = {}
            with tarfile.open(archive) as source:
                for member in source:
                    if member.isfile():
                        name = str(PurePosixPath(member.name))
                        require(not PurePosixPath(name).is_absolute() and '..' not in PurePosixPath(name).parts,
                                'Unsafe ESP archive member')
                        originals[name] = hashlib.file_digest(source.extractfile(member), 'sha256').hexdigest()
            names = list(originals)
            for start in range(0, len(names), 64):
                selected = names[start:start + 64]
                output = adb(args.serial, 'shell', 'sha256sum ' +
                             ' '.join(shlex.quote(MOUNT + '/' + name) for name in selected))
                require(len(output.splitlines()) == len(selected), 'Incomplete original ESP readback')
                for line in output.splitlines():
                    digest, fullpath = line.split(None, 1)
                    relative = fullpath.removeprefix(MOUNT + '/')
                    require(originals.get(relative) == digest, 'Original ESP file changed: ' + relative)
        else:
            current = adb(args.serial, 'shell', 'tar -C ' + MOUNT + ' -cf - . | sha256sum').split()[0]
            require(current == backup['device_tar_sha256'], 'ESP changed since backup; take a new verified backup')
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)

    def exists(path):
        return adb(args.serial, 'shell', 'if [ -e ' + shlex.quote(path) +
                   ' ]; then echo present; else echo absent; fi') == 'present'

    journal = {'device': identity, 'esp_archive': str(archive), 'stage': STAGE,
               'backup_suffix': SUFFIX, 'state': 'PREFLIGHT', 'installed': []}

    def save():
        args.journal.parent.mkdir(parents=True, exist_ok=True)
        args.journal.write_text(json.dumps(journal, indent=2) + '\n')

    def remote_sha(path):
        return adb(args.serial, 'shell', 'sha256sum ' + shlex.quote(path)).split()[0]

    def push_verified(local, target, expected):
        if exists(target) and remote_sha(target) == expected:
            return
        adb(args.serial, 'push', '-Z', str(local), target)
        adb(args.serial, 'shell', 'sync')
        if remote_sha(target) == expected:
            return
        # Large USB transfers proved intermittently corrupt in this session.
        # Verify small pieces in recovery RAM before assembling the staged file.
        temporary = '/tmp/laurel-winpe-transfer-chunk'
        journal['chunked_transfer'] = {'file': str(local), 'verified_bytes': 0}; save()
        adb(args.serial, 'shell', ': > ' + shlex.quote(target))
        try:
            with tempfile.TemporaryDirectory() as directory, local.open('rb') as source:
                piece = Path(directory) / 'chunk.bin'
                while data := source.read(8 * 1024 * 1024):
                    piece.write_bytes(data)
                    wanted = hashlib.sha256(data).hexdigest()
                    for attempt in range(3):
                        adb(args.serial, 'push', '-Z', str(piece), temporary)
                        if remote_sha(temporary) == wanted:
                            break
                    else:
                        raise Refusal('Repeated USB chunk corruption; staged files retained for inspection')
                    adb(args.serial, 'shell', 'cat ' + temporary + ' >> ' + shlex.quote(target))
                    journal['chunked_transfer']['verified_bytes'] += len(data); save()
            adb(args.serial, 'shell', 'sync')
            actual = remote_sha(target)
            require(actual == expected, 'Assembled file readback mismatch: expected ' + expected + ' got ' + actual)
        finally:
            adb(args.serial, 'shell', 'rm -f ' + temporary)

    adb(args.serial, 'shell', 'mount -t vfat -o rw /dev/block/by-name/esp ' + MOUNT)
    try:
        require(exists(STAGE) == args.resume_staged, 'Staging directory state does not match the selected mode')
        for relative in paths:
            require(not exists(MOUNT + '/' + relative + SUFFIX), 'A preservation file already exists: ' + relative)
        available, blocksize = map(int, adb(args.serial, 'shell', "stat -f -c '%a %S' " + MOUNT).split())
        required = sum((args.media / relative).stat().st_size for relative in paths)
        require(available * blocksize > required + 16 * 1024 * 1024, 'Insufficient free ESP space')
        journal['state'] = 'STAGING'; save()
        for relative, digest in paths.items():
            target = STAGE + '/' + relative
            adb(args.serial, 'shell', 'mkdir -p ' + shlex.quote(str(PurePosixPath(target).parent)))
            push_verified(args.media / relative, target, digest)
        journal['state'] = 'STAGE_VERIFIED'; save()
        for relative in paths:
            target = MOUNT + '/' + relative
            adb(args.serial, 'shell', 'mkdir -p ' + shlex.quote(str(PurePosixPath(target).parent)))
            journal['current_operation'] = relative; save()
            if exists(target):
                adb(args.serial, 'shell', 'mv ' + shlex.quote(target) + ' ' + shlex.quote(target + SUFFIX))
            adb(args.serial, 'shell', 'mv ' + shlex.quote(STAGE + '/' + relative) + ' ' + shlex.quote(target))
            journal['installed'].append(relative); save()
        adb(args.serial, 'shell', 'sync')
    except Exception:
        journal['state'] = 'INTERRUPTED_REVIEW_JOURNAL_AND_BACKUP'; save()
        raise
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)
    adb(args.serial, 'shell', 'mount -t vfat -o ro /dev/block/by-name/esp ' + MOUNT)
    try:
        for relative, digest in paths.items():
            actual = adb(args.serial, 'shell', 'sha256sum ' + shlex.quote(MOUNT + '/' + relative)).split()[0]
            require(actual == digest, 'Installed file readback failed: ' + relative)
    finally:
        adb(args.serial, 'shell', 'umount ' + MOUNT)
    journal.pop('current_operation', None)
    journal['state'] = 'INSTALLED_AND_READBACK_VERIFIED'; save()
    return {'device': identity, 'files_verified': len(paths), 'esp_backup': str(archive),
            'journal': str(args.journal.resolve()), 'result': journal['state'], 'windows_execution': 'UNKNOWN'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--boot-manifest', type=Path, required=True)
    parser.add_argument('--esp-backup', type=Path, required=True)
    parser.add_argument('--media', type=Path, required=True)
    parser.add_argument('--media-manifest', type=Path, required=True)
    parser.add_argument('--journal', type=Path, required=True)
    parser.add_argument('--resume-staged', action='store_true',
                        help='Resume only staging with zero installed files; recheck all original ESP contents')
    args = parser.parse_args()
    try:
        result = deploy(args)
    except (OSError, ValueError, KeyError, Refusal, subprocess.SubprocessError) as error:
        parser.exit(1, f'WinPE deployment refused/failed: {error}\n')
    json.dump(result, sys.stdout, indent=2)
    print()


if __name__ == '__main__':
    main()
