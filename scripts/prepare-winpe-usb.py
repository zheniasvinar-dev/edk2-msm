#!/usr/bin/env python3
"""Extend the preserved verified WinPE with tracked ARM64 USB/PnP diagnostics."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT.parent


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def prepare(args):
    metadata = json.loads(args.base_manifest.read_text())
    if not metadata.get('microsoft_signature_and_timestamp_verified') or not metadata.get('wim_integrity_verified'):
        raise ValueError('Verified Microsoft WinPE base required')
    if metadata.get('windows_architecture') != 'ARM64' or metadata.get('windows_build') != 19041:
        raise ValueError('Wrong base architecture/build')
    for relative, expected in metadata['files'].items():
        p = Path(relative)
        if p.is_absolute() or '..' in p.parts or '\\' in relative:
            raise ValueError('Unsafe base manifest path')
        if digest(args.base_media / p) != expected:
            raise ValueError('Base media hash mismatch: ' + relative)
    if args.output.exists():
        raise ValueError('Refusing to overwrite output: ' + str(args.output))
    subprocess.run(['bash', str(ROOT / 'scripts/build-winpe-usb-diag.sh'), str(args.diagnostic_dir)], check=True)
    exe = args.diagnostic_dir / 'laurel-usb-diag.exe'
    b = exe.read_bytes()
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    if b[:2] != b'MZ' or b[pe:pe+4] != b'PE\0\0' or struct.unpack_from('<H', b, pe+4)[0] != 0xaa64:
        raise ValueError('Diagnostic is not ARM64 PE')
    shutil.copytree(args.base_media, args.output)
    wim = args.output / 'sources/boot.wim'
    script = ROOT / 'tools/WinPE/startnet-usb.cmd'
    commands = f'add "{exe.resolve()}" "/Windows/System32/laurel-usb-diag.exe"\n'
    commands += f'add "{script}" "/Windows/System32/startnet.cmd"\n'
    subprocess.run(['wimlib-imagex', 'update', str(wim), '1', '--check', '--threads=4'],
                   input=commands, text=True, check=True)
    subprocess.run(['wimlib-imagex', 'verify', str(wim)], check=True)
    metadata['previous_boot_wim_sha256'] = metadata['files']['sources/boot.wim']
    metadata['files'] = {str(p.relative_to(args.output)): digest(p)
                         for p in sorted(args.output.rglob('*')) if p.is_file()}
    metadata['customization'] = 'Tracked startnet-usb.cmd and own ARM64 USB diagnostic; Microsoft boot manager/loader/kernel unchanged'
    metadata['diagnostic_exe_sha256'] = digest(exe)
    metadata['diagnostic_script_sha256'] = digest(script)
    metadata['usb_hardware_status'] = 'UNTESTED'
    metadata['wpeinit_enabled'] = True
    args.output.with_name(args.output.name + '-manifest.json').write_text(json.dumps(metadata, indent=2) + '\n')
    print(json.dumps({'output': str(args.output), 'wim_sha256': digest(wim), 'usb_status': 'UNTESTED'}, indent=2))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--base-media', type=Path, default=WORK/'artifacts/v18-official-winpe/winpe-media')
    p.add_argument('--base-manifest', type=Path, default=WORK/'artifacts/v18-official-winpe/winpe-official-manifest.json')
    p.add_argument('--diagnostic-dir', type=Path, default=WORK/'artifacts/winpe-usb-diag')
    p.add_argument('--output', type=Path, default=WORK/'artifacts/winpe-usb-media')
    args = p.parse_args()
    try:
        prepare(args)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        p.exit(1, str(error) + '\n')


if __name__ == '__main__':
    main()
