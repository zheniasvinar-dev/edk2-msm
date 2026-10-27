#!/usr/bin/env python3
"""Mi A3 image inspection and guarded, serial-bound hardware operations.

Only boot_a/boot_b can be written. No unlock, erase, GPT, slot change or
critical-partition write command is exposed. Every subprocess has a timeout.
"""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import uuid
import zlib
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_WORK = ROOT.parent
BOOT_SIZE = 64 * 1024 * 1024
FD_BASE, FD_SIZE = 0x90000000, 0x800000

class Refusal(RuntimeError):
    pass

def require(ok, message):
    if not ok:
        raise Refusal(message)

def validate_gpt_primary(data, sector=4096):
    """Validate the actual GPT header/entry array, excluding partition payload.

    Qualcomm's captured disk starts usable storage at LBA6. A blanket34-sector
    comparison includes persist filesystem metadata and is not a GPT check.
    """
    require(sector==4096 and len(data)>=2*sector,'Incomplete enrolled4Kn GPT')
    header=bytearray(data[sector:2*sector])
    require(header[:8]==b'EFI PART','Missing GPT signature')
    size,wanted=struct.unpack_from('<II',header,12)
    require(92<=size<=sector,'Invalid GPT header size')
    struct.pack_into('<I',header,16,0)
    require(zlib.crc32(header[:size])==wanted,'Invalid GPT header CRC')
    current,alternate,first,last=struct.unpack_from('<4Q',header,24)
    array_lba,count,entry_size,crc=struct.unpack_from('<QIII',header,72)
    require(current==1 and first<=last<alternate,'Invalid GPT disk bounds')
    require(array_lba>=2 and 1<=count<=4096 and 128<=entry_size<=4096 and entry_size%128==0,
            'Invalid GPT entry geometry')
    begin=array_lba*sector;end=begin+count*entry_size
    require(end<=len(data) and end<=first*sector,'Truncated or overlapping GPT array')
    entries=data[begin:end]
    require(zlib.crc32(entries)==crc,'Invalid GPT array CRC')
    return {'disk_guid':str(uuid.UUID(bytes_le=bytes(header[56:72]))),
            'header_bytes':data[sector:sector+size],'mbr':data[:sector],
            'array_bytes':entries,'first_usable_lba':first,'entry_array_lba':array_lba,
            'entry_count':count,'entry_size':entry_size}

def assert_gpt_matches(enrolled,current):
    before=validate_gpt_primary(enrolled);after=validate_gpt_primary(current)
    require(all(before[key]==after[key] for key in ('mbr','header_bytes','array_bytes')),
            'Enrolled GPT header, partition entries or protective MBR changed')
    return {key:after[key] for key in ('disk_guid','first_usable_lba','entry_array_lba','entry_count','entry_size')}

def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()

def run(argv, timeout=20, binary=False):
    p = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       timeout=timeout, check=False)
    if binary:
        require(p.returncode == 0, p.stderr.decode(errors='replace'))
        return p.stdout
    output = (p.stdout + p.stderr).decode(errors='replace')
    require(p.returncode == 0, f'{argv[0]} failed: {output.strip()}')
    return output.strip()

def fastboot(serial, *args):
    require(bool(re.fullmatch(r'[A-Za-z0-9._:-]+', serial)), 'Invalid serial')
    return run(['fastboot', '-s', serial, *args], timeout=90)

def fbvar(serial, name):
    out = fastboot(serial, 'getvar', name)
    m = re.search(r'(?:\(bootloader\)\s*)?' + re.escape(name) + r':\s*([^\r\n]+)', out)
    require(m is not None, f'Fastboot did not return {name}: {out}')
    return m[1].strip()

def fb_identity(serial, powered=False):
    devices = run(['fastboot', 'devices']).splitlines()
    serials = [line.split()[0] for line in devices if line.split()]
    require(serials == [serial], 'Exactly the enrolled phone must be connected in Fastboot')
    product = fbvar(serial, 'product')
    require(product == 'laurel_sprout', f'Wrong product: {product}')
    require(fbvar(serial, 'unlocked') == 'yes', 'Bootloader is not unlocked')
    slot = fbvar(serial, 'current-slot')
    require(slot in ('a', 'b'), f'Unknown active slot: {slot}')
    for suffix in ('a', 'b'):
        require(int(fbvar(serial, 'partition-size:boot_' + suffix), 16) == BOOT_SIZE,
                'Unexpected boot partition size')
    battery = fbvar(serial, 'battery-soc-ok')
    if powered:
        require(battery == 'yes', 'Battery is below the bootloader safe threshold; charge in recovery')
    return dict(serial=serial, product=product, active_slot=slot, battery_soc_ok=battery)

def adb(serial, *args, binary=False):
    return run(['adb', '-s', serial, *args], timeout=120, binary=binary)

def adb_identity(serial):
    state = adb(serial, 'get-state')
    require(state in ('recovery', 'device'), f'ADB state does not allow shell: {state}')
    product = adb(serial, 'shell', 'getprop ro.product.device').strip()
    require(product == 'laurel_sprout', f'Wrong ADB product: {product}')
    require('uid=0(' in adb(serial, 'shell', 'id'), 'Root shell required for verified readback')
    slot = adb(serial, 'shell', 'getprop ro.boot.slot_suffix').strip().removeprefix('_')
    require(slot in ('a', 'b'), f'Invalid slot: {slot}')
    return dict(serial=serial, product=product, active_slot=slot)

def validate_image(path):
    d = Path(path).read_bytes()
    require(1660 <= len(d) <= BOOT_SIZE, 'Image size is not valid for boot_a/boot_b')
    require(d[:8] == b'ANDROID!', 'Missing Android boot magic')
    k, ka, r, ra, second, sa, tags, page, version, osv = struct.unpack_from('<10I', d, 8)
    require((ka, ra, tags, page, version) == (0x8000, 0x1000000, 0x100, 4096, 2),
            'Boot header differs from verified Mi A3 v2 profile')
    require(second == 0 and k > 0, 'Unexpected second-stage image')
    align = lambda n: (n + page - 1) // page * page
    rs, ro, hs = struct.unpack_from('<IQI', d, 1632)
    ds, da = struct.unpack_from('<IQ', d, 1648)
    require(rs == 0 and hs == 1660 and da == 0x1f00000, 'Unexpected v2 DTB layout')
    dtoff = page + align(k) + align(r)
    require(dtoff + ds <= len(d) and ds > 40, 'DTB is truncated')
    require(page + k <= len(d), 'Kernel payload is truncated')
    # Bound decompression to avoid accepting a compressed bomb as firmware.
    import zlib
    dec = zlib.decompressobj(16 + zlib.MAX_WBITS)
    payload = dec.decompress(d[page:page+k], FD_SIZE + 4096)
    require(dec.eof and not dec.unused_data and len(payload) <= FD_SIZE + 4096,
            'Malformed or oversized compressed firmware')
    require(payload[56:60] == b'ARMd' and payload[64:72] == b'EDK2-MSM', 'Missing Renegade BootShim')
    base, size = struct.unpack_from('<QQ', payload, 72)
    require((base, size) == (FD_BASE, FD_SIZE), 'BootShim relocation is wrong')
    shim_size = len(payload) - size
    require(88 <= shim_size <= 4096 and shim_size % 16 == 0, 'Invalid BootShim/FD sizes')
    fd = payload[shim_size:]
    require(fd[40:44] == b'_FVH', 'Missing firmware volume')
    fvsize = struct.unpack_from('<Q', fd, 32)[0]
    hsize = struct.unpack_from('<H', fd, 48)[0]
    require(fvsize == FD_SIZE and 56 <= hsize <= len(fd) and hsize % 2 == 0, 'Invalid FV header')
    require(sum(struct.unpack_from('<' + 'H' * (hsize // 2), fd)) & 0xffff == 0, 'FV checksum failed')
    # Verify boot ID exactly as AOSP mkbootimg v2 writes it.
    ident = hashlib.sha1()
    for contents in (d[page:page+k], d[page+align(k):page+align(k)+r], b'', b'', d[dtoff:dtoff+ds]):
        ident.update(contents)
        ident.update(struct.pack('<I', len(contents)))
    require(d[576:596] == ident.digest(), 'Android boot ID checksum failed')
    # Each DTB must be structurally readable; at least one must match Mi A3.
    import tempfile
    pos, matched, dtbs = dtoff, False, 0
    while pos < dtoff + ds:
        require(d[pos:pos+4] == b'\xd0\x0d\xfe\xed', 'Bad DTB concatenation')
        length = struct.unpack_from('>I', d, pos+4)[0]
        require(40 <= length <= dtoff + ds - pos, 'Invalid DTB length')
        with tempfile.NamedTemporaryFile(suffix='.dtb') as f:
            f.write(d[pos:pos+length]); f.flush()
            props = run(['fdtget', '-p', f.name, '/']).splitlines()
            if 'qcom,msm-id' in props and 'qcom,board-id' in props:
                soc = run(['fdtget', '-tx', f.name, '/', 'qcom,msm-id']).split()
                board = run(['fdtget', '-tx', f.name, '/', 'qcom,board-id']).split()
                # The captured v2 base tree is revision 0x10000, board 0.
                # ABL applies the existing slot DTBO (board 11), as in recovery.
                matched |= soc[:2] in (['18a', '0'], ['18a', '10000']) and board[:2] in (['b', '0'], ['0', '0'])
        dtbs += 1
        pos += length
    require(pos == dtoff + ds and matched, 'No SM6125 base tree for the existing Mi A3 DTBO found')
    return dict(image=str(Path(path).resolve()), sha256=sha(path), size=len(d),
                header_version=version, page_size=page, firmware_size=size,
                firmware_base=hex(base), dtbs=dtbs, hardware_boot='UNTESTED')

def backup(args):
    info = adb_identity(args.serial)
    destination = args.work / 'backups' / args.serial
    destination.mkdir(parents=True, exist_ok=True)
    manifest = dict(**info, captured_utc=datetime.now(timezone.utc).isoformat(), partitions={})
    # Read only: backups never use dd's of= option on the device.
    for name in ('boot_a', 'boot_b'):
        target = destination / (name + '.img')
        require(not target.exists(), f'Refusing to replace existing backup {target}')
        remote = '/dev/block/by-name/' + name
        block_size = int(adb(args.serial, 'shell', f'blockdev --getsize64 {remote}'))
        require(block_size == BOOT_SIZE, 'Unexpected partition size')
        response = adb(args.serial, 'shell', 'sha256sum ' + remote)
        require(bool(re.match(r'^[0-9a-f]{64}\s', response)), 'Missing device hash; USB may have disconnected')
        expected = response.split()[0]
        temp = target.with_suffix('.img.partial')
        with open(temp, 'wb') as f:
            p = subprocess.run(['adb', '-s', args.serial, 'exec-out', 'cat', remote], stdout=f,
                               stderr=subprocess.PIPE, timeout=120)
        require(p.returncode == 0 and temp.stat().st_size == block_size and sha(temp) == expected,
                f'Backup readback verification failed: {name}')
        temp.rename(target)
        manifest['partitions'][name] = dict(path=str(target.resolve()), size=block_size, sha256=expected)
    out = destination / 'manifest.json'
    out.write_text(json.dumps(manifest, indent=2) + '\n')
    return dict(manifest=str(out), **info)

def check_backup(path, serial):
    m = json.loads(Path(path).read_text())
    require(m.get('serial') == serial and m.get('product') == 'laurel_sprout', 'Backup belongs to another phone')
    for name in ('boot_a', 'boot_b'):
        entry = m.get('partitions', {}).get(name, {})
        p = Path(entry.get('path', '/nonexistent'))
        require(p.is_file() and p.stat().st_size == BOOT_SIZE and entry.get('size') == BOOT_SIZE
                and sha(p) == entry.get('sha256'), f'Missing or invalid backup for {name}')
    return m

def hardware(args):
    # Complete all local checks before the first hardware mutation.
    image_info = validate_image(args.image)
    require(args.manifest is not None, 'A device-bound verified backup manifest is required')
    check_backup(args.manifest, args.serial)
    info = fb_identity(args.serial, powered=args.command == 'flash')
    action = ['boot', str(args.image)]
    if args.command == 'flash':
        require(args.partition in ('boot_a', 'boot_b'), 'Only boot_a or boot_b may be written')
        action = ['flash', args.partition, str(args.image)]
    output = fastboot(args.serial, *action)
    report = dict(device=info, validated_image=image_info, command=action, fastboot_output=output,
                  result='TRANSFER_ONLY', uefi_execution='UNKNOWN')
    args.work.joinpath('logs').mkdir(parents=True, exist_ok=True)
    stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')
    (args.work / 'logs' / f'{args.command}-{stamp}.json').write_text(json.dumps(report, indent=2) + '\n')
    return report

def restore(args):
    require(args.partition in ('boot_a', 'boot_b'), 'Only boot_a/boot_b restoration is allowed')
    manifest = check_backup(args.manifest, args.serial)
    info = fb_identity(args.serial, powered=True)
    image = manifest['partitions'][args.partition]['path']
    # The original image is selected exclusively from the verified manifest.
    require(Path(image).read_bytes()[:8] == b'ANDROID!', 'Backup is not an Android boot image')
    output = fastboot(args.serial, 'flash', args.partition, image)
    return dict(device=info, restored_partition=args.partition,
                restored_sha256=sha(image), fastboot_output=output,
                result='WRITE_COMPLETED_READBACK_REQUIRED')

def collect(args):
    directory = args.work / 'logs' / datetime.now(timezone.utc).strftime('capture-%Y%m%dT%H%M%SZ')
    directory.mkdir(parents=True)
    errors = {}
    for label, argv in {
        'usb': ['lsusb'], 'adb-devices': ['adb', 'devices', '-l'],
        'fastboot-devices': ['fastboot', 'devices', '-l'],
    }.items():
        try: (directory / (label + '.txt')).write_text(run(argv))
        except (Refusal, subprocess.TimeoutExpired) as e: errors[label] = str(e)
    try:
        adb_identity(args.serial)
        for name, cmd in {'dmesg':'dmesg', 'iomem':'cat /proc/iomem', 'cmdline':'cat /proc/cmdline',
                          'battery':'cat /sys/class/power_supply/battery/uevent',
                          'partitions':'ls -l /dev/block/by-name', 'pstore-list':'ls -l /sys/fs/pstore'}.items():
            try: (directory / (name + '.txt')).write_text(adb(args.serial, 'shell', cmd))
            except Refusal as e: errors[name] = str(e)
        (directory / 'device.dtb').write_bytes(adb(args.serial, 'exec-out', 'cat', '/sys/firmware/fdt', binary=True))
        try: adb(args.serial, 'pull', '/sys/fs/pstore', str(directory / 'pstore'))
        except Refusal as e: errors['pstore'] = str(e)
    except (Refusal, subprocess.TimeoutExpired) as e:
        errors['adb'] = str(e)
        try: (directory / 'fastboot-all.txt').write_text(fastboot(args.serial, 'getvar', 'all'))
        except (Refusal, subprocess.TimeoutExpired) as e: errors['fastboot'] = str(e)
    (directory / 'errors.json').write_text(json.dumps(errors, indent=2))
    return dict(directory=str(directory), errors=errors)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, default=DEFAULT_WORK)
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('validate'); p.add_argument('image', type=Path)
    for cmd in ('probe', 'backup', 'collect', 'boot', 'flash', 'restore'):
        p = sub.add_parser(cmd); p.add_argument('--serial', required=True)
        if cmd in ('boot', 'flash'):
            p.add_argument('image', type=Path); p.add_argument('--manifest', type=Path, required=True)
        if cmd in ('flash', 'restore'): p.add_argument('--partition', choices=('boot_a', 'boot_b'), required=True)
        if cmd == 'restore': p.add_argument('--manifest', type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.command == 'validate': result = validate_image(args.image)
        elif args.command == 'probe':
            try: result = adb_identity(args.serial)
            except Refusal: result = fb_identity(args.serial)
        elif args.command == 'backup': result = backup(args)
        elif args.command == 'collect': result = collect(args)
        elif args.command == 'restore': result = restore(args)
        else: result = hardware(args)
        print(json.dumps(result, indent=2))
    except (Refusal, OSError, ValueError, struct.error, subprocess.TimeoutExpired) as e:
        print('REFUSED: ' + str(e), file=sys.stderr); return 1
    return 0

if __name__ == '__main__':
    sys.exit(main())
