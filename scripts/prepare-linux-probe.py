#!/usr/bin/env python3
"""Build a RAM-only AArch64 PID 1 and package a checksum-verified EFI kernel."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import shutil
import stat
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def entry(name, data, mode, inode, major=0, minor=0):
    name = name.encode() + b'\0'
    fields = (inode, mode, 0, 0, 1, 0, len(data), 0, 0, major, minor, len(name), 0)
    record = b'070701' + b''.join(f'{value:08x}'.encode() for value in fields) + name
    record += b'\0' * (-len(record) % 4)
    record += data + b'\0' * (-len(data) % 4)
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, required=True)
    origin = parser.add_mutually_exclusive_group(required=True)
    origin.add_argument('--checksums', type=Path)
    origin.add_argument('--built-kernel-manifest', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        digest = sha(args.kernel)
        if args.checksums:
            expected = [line.split()[0] for line in args.checksums.read_text().splitlines()
                        if line.endswith('netboot/debian-installer/arm64/linux')]
            origin_info = {'kernel_url': 'https://deb.debian.org/debian/dists/bookworm/main/installer-arm64/current/images/netboot/debian-installer/arm64/linux',
                           'kernel_checksum_manifest': str(args.checksums.resolve())}
        else:
            origin_info = json.loads(args.built_kernel_manifest.read_text())
            expected = [origin_info['kernel_sha256']]
        if expected != [digest]:
            raise ValueError('Kernel checksum does not match the selected origin manifest')
        kernel = args.kernel.read_bytes()
        pe_offset = int.from_bytes(kernel[0x3c:0x40], 'little')
        if (kernel[:2] != b'MZ' or kernel[56:60] != b'ARMd' or
                kernel[pe_offset:pe_offset + 6] != b'PE\0\0\x64\xaa'):
            raise ValueError('Kernel is not an ARM64 Image with an AArch64 EFI entry point')
        args.output.mkdir(parents=True, exist_ok=True)
        init = args.output / 'init'
        subprocess.run(['aarch64-linux-gnu-gcc', '-static', '-Os', '-s', '-Wall', '-Wextra', '-Werror',
                        '-Wl,--build-id=none', str(ROOT / 'tools/LinuxProbe/init.c'), '-o', str(init)], check=True)
        archive = b''
        for inode, name in enumerate(('.', 'dev', 'proc', 'sys'), 1):
            archive += entry(name, b'', stat.S_IFDIR | 0o755, inode)
        archive += entry('dev/console', b'', stat.S_IFCHR | 0o600, 5, 5, 1)
        archive += entry('init', init.read_bytes(), stat.S_IFREG | 0o755, 6)
        archive += entry('TRAILER!!!', b'', 0, 7)
        (args.output / 'initrd.cpio.gz').write_bytes(gzip.compress(archive, mtime=0))
        shutil.copyfile(args.kernel, args.output / 'linux.efi')
        files = {name: sha(args.output / name) for name in ('linux.efi', 'initrd.cpio.gz', 'init')}
        (args.output / 'SHA256SUMS').write_text(''.join(f'{digest}  {name}\n' for name, digest in files.items()))
        report = {'origin': origin_info, 'files': files,
                  'init_mode': 'RAM-only PID 1; no phone block device opened or mounted',
                  'hardware_status': 'UNTESTED'}
        (args.output / 'payload.json').write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report, indent=2))
    except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        parser.exit(1, f'Linux probe preparation failed: {error}\n')


if __name__ == '__main__':
    main()
