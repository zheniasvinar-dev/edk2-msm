#!/usr/bin/env python3
"""Prepare ARM64 WinPE from Microsoft's ADK 2004 add-on, with verified inputs.

No Windows executable is run. MSI tables and signed CABs are read on Linux.
The only WIM customization is the tracked diagnostic startnet.cmd script.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SETUP_LINK = 'https://go.microsoft.com/fwlink/?linkid=2120253'
ROOT_CERTIFICATES = (
    ('root2010', 'https://www.microsoft.com/pki/certs/MicRooCerAut_2010-06-23.crt', '3b1efd3a66ea28b16697394703a72ca340a05bd5'),
    ('root2011', 'https://www.microsoft.com/pki/certs/MicRooCerAut2011_2011_03_22.crt', '8f43288ad272f3103b6fb1428485ea3014c0bcfe'),
    ('tsroot2014', 'https://www.microsoft.com/pkiops/certs/Microsoft%20Time%20Stamp%20Root%20Certificate%20Authority%202014.crt', '0119e81be9a14cd8e22f40ac118c687ecba3f4d8'),
)


def digest(path, algorithm='sha256'):
    h = hashlib.new(algorithm)
    with path.open('rb') as file:
        for data in iter(lambda: file.read(1024 * 1024), b''):
            h.update(data)
    return h.hexdigest()


def command(argv):
    result = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    if result.returncode:
        raise RuntimeError(f'{argv[0]} failed: {result.stdout.decode(errors="replace")[-3000:]}')
    return result.stdout


def fetch(url, path):
    if not path.exists():
        partial = path.with_suffix(path.suffix + '.partial')
        with urllib.request.urlopen(url, timeout=120) as source, partial.open('wb') as target:
            if urllib.parse.urlparse(source.url).hostname not in ('go.microsoft.com', 'download.microsoft.com', 'www.microsoft.com'):
                raise ValueError('Unexpected Microsoft download redirect')
            shutil.copyfileobj(source, target)
        partial.rename(path)


def table(msi, name):
    lines = command(['msiinfo', 'export', str(msi), name]).decode().splitlines()
    return list(csv.DictReader([lines[0]] + lines[3:], delimiter='\t'))


def architecture(path):
    data = path.read_bytes()
    offset = struct.unpack_from('<I', data, 0x3c)[0]
    if data[:2] != b'MZ' or data[offset:offset + 6] != b'PE\0\0\x64\xaa':
        raise ValueError('Not an ARM64 PE binary: ' + str(path))


def prepare(cache, output):
    cache.mkdir(parents=True, exist_ok=True)
    with urllib.request.urlopen(urllib.request.Request(SETUP_LINK, method='HEAD'), timeout=30) as response:
        setup_url = response.url
    if urllib.parse.urlparse(setup_url).hostname != 'download.microsoft.com':
        raise ValueError('Setup did not resolve to the official download host')
    setup = cache / 'adkwinpesetup.exe'
    fetch(setup_url, setup)
    certificates = []
    for name, url, fingerprint in ROOT_CERTIFICATES:
        cert = cache / (name + '.crt')
        fetch(url, cert)
        if digest(cert, 'sha1') != fingerprint:
            raise ValueError('Root certificate fingerprint mismatch: ' + name)
        certificates.append(command(['openssl', 'x509', '-inform', 'DER', '-in', str(cert), '-outform', 'PEM']))
    ca = cache / 'microsoft-roots.pem'
    ca.write_bytes(b''.join(certificates))
    signature = command(['osslsigncode', 'verify', '-CAfile', str(ca), '-TSA-CAfile', str(ca), '-in', str(setup)])
    (cache / 'setup-signature-verification.txt').write_bytes(signature)
    bootstrap = cache / 'bootstrap'
    bootstrap.mkdir(exist_ok=True)
    command(['7z', 'x', '-y', '-o' + str(bootstrap), str(setup)])
    manifest = ET.fromstring((bootstrap / '0').read_bytes())
    payloads = {element.attrib['FilePath'].split('\\')[-1]: element.attrib
                for element in manifest.iter() if element.tag.endswith('Payload')}
    base_url = setup_url.rsplit('/', 1)[0] + '/'

    def payload(name):
        entry = payloads[name]
        path = cache / name
        fetch(base_url + urllib.parse.quote(entry['FilePath'].replace('\\', '/')), path)
        if path.stat().st_size != int(entry['FileSize']) or digest(path, 'sha1').upper() != entry['Hash']:
            raise ValueError('Signed setup manifest payload mismatch: ' + name)
        return path

    selected = []
    for name in ('Windows PE ARM ARM64-x86_en-us.msi', 'Windows PE ARM ARM64 wims-x86_en-us.msi'):
        msi = payload(name)
        directories = {row['Directory']: row for row in table(msi, 'Directory')}
        components = {row['Component']: row for row in table(msi, 'Component')}
        media = table(msi, 'Media')

        def directory(key):
            if key == 'WinPERoot':
                return ''
            row = directories[key]
            parent = row['Directory_Parent']
            return (directory(parent) + '/' if parent else '') + row['DefaultDir'].split('|')[-1]

        for row in table(msi, 'File'):
            path = (directory(components[row['Component_']]['Directory_']) + '/' + row['FileName'].split('|')[-1]).lstrip('/')
            if not (path.startswith('arm64/Media/') or path == 'arm64/en-us/winpe.wim'):
                continue
            cabinet = next(item['Cabinet'] for item in media if item['Cabinet'] and int(item['LastSequence']) >= int(row['Sequence']))
            selected.append({'id': row['File'], 'path': path, 'size': int(row['FileSize']), 'cab': cabinet})
    if not any(row['path'] == 'arm64/en-us/winpe.wim' for row in selected):
        raise ValueError('No ARM64 WinPE WIM in official MSI tables')
    extracted = cache / 'extracted'
    extracted.mkdir(exist_ok=True)
    for cabinet in sorted({row['cab'] for row in selected}):
        cab = payload(cabinet)
        relevant = [row for row in selected if row['cab'] == cabinet]
        if not all((extracted / row['id']).is_file() and (extracted / row['id']).stat().st_size == row['size'] for row in relevant):
            command(['cabextract', '-q', '-d', str(extracted), str(cab)])
    output.mkdir(parents=True, exist_ok=True)
    for row in selected:
        source = extracted / row['id']
        if source.stat().st_size != row['size']:
            raise ValueError('Extracted file size mismatch: ' + row['path'])
        relative = 'sources/boot.wim' if row['path'] == 'arm64/en-us/winpe.wim' else row['path'].removeprefix('arm64/Media/')
        target = output / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    shutil.copyfile(output / 'EFI/Boot/bootaa64.efi', output / 'EFI/Microsoft/Boot/bootmgfw.efi')
    architecture(output / 'EFI/Boot/bootaa64.efi')
    wim = output / 'sources/boot.wim'
    info = command(['wimlib-imagex', 'info', str(wim), '1']).decode()
    if not re.search(r'Architecture:\s+ARM64', info) or not re.search(r'Build:\s+19041\b', info):
        raise ValueError('Unexpected WinPE architecture or build')
    base_wim_sha256 = digest(wim)
    script = ROOT / 'tools/WinPE/startnet.cmd'
    command(['wimlib-imagex', 'update', str(wim), '1', '--check', '--threads=4',
             '--command=add "' + str(script) + '" "/Windows/System32/startnet.cmd"'])
    (cache / 'wim-verification.txt').write_bytes(command(['wimlib-imagex', 'verify', str(wim)]))
    validation = cache / 'pe-validation'
    command(['wimlib-imagex', 'extract', str(wim), '1', '/Windows/System32/Boot/winload.efi',
             '/Windows/System32/ntoskrnl.exe', '--dest-dir=' + str(validation)])
    for name in ('winload.efi', 'ntoskrnl.exe'):
        paths = list(validation.rglob(name))
        if len(paths) != 1:
            raise ValueError('Missing unambiguous Windows image: ' + name)
        architecture(paths[0])
    files = {str(path.relative_to(output)): digest(path) for path in sorted(output.rglob('*')) if path.is_file()}
    report = {'setup_link': SETUP_LINK, 'setup_url': setup_url, 'setup_sha256': digest(setup),
              'microsoft_signature_and_timestamp_verified': True, 'base_wim_sha256': base_wim_sha256,
              'wim_integrity_verified': True, 'windows_architecture': 'ARM64', 'windows_build': 19041,
              'customization': 'Only diagnostic startnet.cmd; boot manager, loader and kernel are Microsoft files',
              'startup_script_sha256': digest(script), 'files': files, 'hardware_boot': 'UNTESTED'}
    (output.parent / 'winpe-official-manifest.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        report = prepare(args.cache.resolve(), args.output.resolve())
    except Exception as error:
        parser.exit(1, f'Official WinPE preparation failed: {error}\n')
    print(json.dumps({key: value for key, value in report.items() if key != 'files'}, indent=2))
    print('Verified media files:', len(report['files']))


if __name__ == '__main__':
    main()
