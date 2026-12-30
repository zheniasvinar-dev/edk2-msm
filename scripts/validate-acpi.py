#!/usr/bin/env python3
"""Check compiled SM6125 core tables against the observed Mi A3 resources."""
from pathlib import Path
import argparse
import json
import struct
p=argparse.ArgumentParser(); p.add_argument('build',type=Path)
p.add_argument('--expect-usb',action='store_true')
p.add_argument('--expect-native-ufs',action='store_true'); args=p.parse_args()
tables={}
for f in args.build.glob('FV/Ffs/*LaurelAcpiTables/*.raw'):
    b=f.read_bytes()
    if len(b) >= 4 and b[3] == 0x19: b=b[4:]  # EFI_SECTION_RAW header
    if b[:4] in (b'FACP',b'APIC',b'GTDT',b'DSDT'):
        size=struct.unpack_from('<I',b,4)[0]
        assert 36 <= size <= len(b), f
        b=bytearray(b[:size])  # GenFw may append a debug path after the table.
        # The existing AcpiPlatformDxe fills C table template checksums at install.
        if b[9] == 0: b[9]=(-sum(b))&255
        assert sum(b)%256==0, f'{f}: checksum'
        tables[b[:4].decode()]=bytes(b)
assert set(tables)=={'FACP','APIC','GTDT','DSDT'}, tables.keys()
m=tables['APIC']; pos=44; cpus=[]; distributor=[]; redistributor=[]
while pos<len(m):
    kind,length=m[pos:pos+2]; assert length>=2 and pos+length<=len(m)
    r=m[pos:pos+length]
    if kind==11: cpus.append((struct.unpack_from('<I',r,8)[0],struct.unpack_from('<Q',r,68)[0]))
    elif kind==12: distributor.append((struct.unpack_from('<Q',r,8)[0],r[20]))
    elif kind==14: redistributor.append(struct.unpack_from('<QI',r,4))
    pos+=length
assert cpus==list(enumerate([0,1,2,3,0x100,0x101,0x102,0x103])), cpus
assert distributor==[(0xf200000,3)],distributor
assert redistributor==[(0xf300000,0x100000)],redistributor
g=tables['GTDT']; timer_values=[struct.unpack_from('<I',g,off)[0] for off in (48,56,64,72)]
assert timer_values==[17,18,19,16],timer_values
f=tables['FACP']; assert struct.unpack_from('<I',f,112)[0] & (1<<20)
assert struct.unpack_from('<H',f,129)[0] & 1
usb=b'PNP0D10\0' in tables['DSDT']
if args.expect_usb:
    assert usb, 'USB experiment missing its compiled ACPI node'
if usb:
    # Compiled AML resources and ACPI NVS mailbox must match the board source.
    assert b'QCOM0304\0' in tables['DSDT']
    assert struct.pack('<II',0x04e00000,0x10000) in tables['DSDT']
    assert b'\x89\x06\x00\x09\x01'+struct.pack('<I',287) in tables['DSDT'], 'USB GSIV287 must be Level/ActiveHigh/Shared'
    assert struct.pack('<I',0x8ff70100) in tables['DSDT']
    assert struct.pack('<I',0x58484349) in tables['DSDT']
native_ufs=b'QCOM24A5\0' in tables['DSDT']
assert native_ufs == args.expect_native_ufs, 'Unexpected native UFS ACPI exposure'
if native_ufs:
    assert struct.pack('<II',0x04804000,0x14000) in tables['DSDT']
    assert b'\x89\x06\x00\x01\x01'+struct.pack('<I',388) in tables['DSDT'], 'UFS GSIV388 test contract: Level/ActiveHigh/Exclusive'
    assert b'DEV0' in tables['DSDT'], 'Missing UFS DEV0 child node'
    assert struct.pack('<I',0x8ff70104) in tables['DSDT']
    assert struct.pack('<I',0x55465349) in tables['DSDT']
print(json.dumps({'tables':{name:len(b) for name,b in tables.items()},'MPIDR':cpus,
                  'GICD':hex(distributor[0][0]),'GICR':hex(redistributor[0][0]),
                  'timer_GSIV':timer_values,'usb_xhci_experiment':usb,'native_ufs_experiment':native_ufs,
                  'status':'HOST_VALIDATED_HARDWARE_UNTESTED'},indent=2))
