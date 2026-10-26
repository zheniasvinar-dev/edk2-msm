#!/usr/bin/env python3
"""Prepare an isolated, disposable ARM64 WinPE VM disk. Never uses ADB/phone disks."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

WORK = Path(__file__).resolve().parents[2]


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--media', type=Path, default=WORK/'artifacts/winpe-usb-media')
    parser.add_argument('--manifest', type=Path, default=WORK/'artifacts/winpe-usb-media-manifest.json')
    parser.add_argument('--output', type=Path, default=WORK/'artifacts/vm-audit/winpe')
    args = parser.parse_args()
    data = json.loads(args.manifest.read_text())
    if data.get('windows_architecture') != 'ARM64' or data.get('windows_build') != 19041:
        parser.error('Expected the preserved ARM64 WinPE19041 input')
    if not data.get('microsoft_signature_and_timestamp_verified') or not data.get('wim_integrity_verified'):
        parser.error('Verified Microsoft input required')
    for name, value in data['files'].items():
        path = Path(name)
        if path.is_absolute() or '..' in path.parts or '\\' in name:
            parser.error('Unsafe input path')
        if sha(args.media/path) != value:
            parser.error('Input hash mismatch: '+name)
    if args.output.exists():
        parser.error('Output already exists; preserve previous evidence')
    args.output.mkdir(parents=True)
    media = args.output/'media'
    shutil.copytree(args.media, media)
    (media/'LAUREL_VM_ONLY.TAG').write_text('Disposable VM disk, never phone ESP\n')
    startup = args.output/'startnet-vm.cmd'
    startup.write_bytes(b'@echo off\r\n'
        b'title LAUREL ARM64 VM AUDIT - not phone hardware\r\n'
        b'echo [LAUREL VM USERSPACE]\r\n'
        b'%SYSTEMROOT%\\System32\\laurel-usb-diag.exe\r\n'
        b'echo [LAUREL VM DIAGNOSTIC RETURNED] %ERRORLEVEL%\r\n'
        b'for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (\r\n'
        b' if exist %%D:\\LAUREL_VM_ONLY.TAG (\r\n'
        b'  copy /y X:\\laurel-usb-diag.log %%D:\\vm-usb-diag.log\r\n'
        b'  echo %NUMBER_OF_PROCESSORS% > %%D:\\vm-processors.txt\r\n'
        b'  ver > %%D:\\vm-version.txt\r\n'
        b'  echo Completed > %%D:\\vm-userspace-done.txt\r\n'
        b' )\r\n)\r\n'
        b'echo [LAUREL VM AUDIT FINISHED]\r\n')
    wim = media/'sources/boot.wim'
    subprocess.run(['wimlib-imagex','update',str(wim),'1','--check','--threads=4'],
        input=f'add "{startup.resolve()}" "/Windows/System32/startnet.cmd"\n',text=True,check=True)
    subprocess.run(['wimlib-imagex','verify',str(wim)],check=True)
    disk = args.output/'disposable-winpe.img'
    disk_bytes = 1024**3
    with disk.open('xb') as stream:
        stream.truncate(disk_bytes)
        mbr = bytearray(512)
        struct.pack_into('<I',mbr,440,0x6125A324)
        mbr[446:462] = struct.pack('<B3sB3sII',0x80,b'\0\2\0',0xEF,b'\xfe\xff\xff',
                                   2048,disk_bytes//512-2048)
        mbr[510:512] = b'\x55\xaa'
        stream.write(mbr)
    subprocess.run(['mkfs.vfat','-F','32','-n','LAUREL_VM','--offset','2048',str(disk)],check=True)
    subprocess.run(['mcopy','-i',str(disk)+'@@1048576','-s',
                    *[str(p) for p in sorted(media.iterdir())],'::/'],check=True)
    shutil.copyfile('/usr/share/AAVMF/AAVMF_VARS.fd',args.output/'AAVMF_VARS.fd')
    record={'scope':'VM software/API test only; no SM6125 emulation',
        'base_wim_sha256':data['files']['sources/boot.wim'],'vm_wim_sha256':sha(wim),
        'diagnostic_exe_sha256':data['diagnostic_exe_sha256'],
        'code_firmware':'/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd',
        'code_firmware_sha256':sha(Path('/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd')),
        'disk':str(disk.resolve()),'phone_access':False}
    (args.output/'preparation.json').write_text(json.dumps(record,indent=2)+'\n')
    print(json.dumps(record,indent=2))


if __name__ == '__main__':
    main()
