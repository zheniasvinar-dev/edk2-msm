#!/usr/bin/env python3
"""Create a host-side BCD with a GPT-bound Windows entry and retained WinPE.

Requires python3-hivex. No phone access. Native device serialization is based on
the BCD packet format documented by kupiakos/pybcd (pinned reference retained
under sources/windows-full/). Windows Boot Manager validation remains required.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import uuid
import hivex

BOOTMGR='{9dea862c-5cdd-4e70-acc1-f32b344d4795}'
WINPE='{7619dcc9-fafe-11d9-b411-000476eba25f}'


def qualified_device(disk,partition):
    # 16-byte options GUID, 16-byte packet header, 56-byte disk/partition data.
    # The binary GPT discriminator is0 (different from WMI PartitionStyle=1).
    body=uuid.UUID(partition).bytes_le+struct.pack('<II',0,0)+uuid.UUID(disk).bytes_le+bytes(16)
    return bytes(16)+struct.pack('<IIII',6,0,72,0)+body


def prepare(a):
    if a.output.exists():raise ValueError('Output exists; preserve earlier BCD')
    layout=json.loads(a.layout.read_text())
    win=[p for p in layout['partitions'] if p['name']=='win']
    if len(win)!=1 or win[0]['size_bytes']!=0x600001000 or layout['logical_sector']!=4096:
        raise ValueError('Unexpected enrolled Windows partition')
    backup=json.loads(a.esp_manifest.read_text())
    oldhash=hashlib.sha256(a.bcd.read_bytes()).hexdigest()
    if backup.get('serial')!='a085d4d6d474' or backup['files']['EFI/Microsoft/Boot/BCD']!=oldhash:
        raise ValueError('Current BCD differs from the serial-bound ESP backup')
    a.output.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(a.bcd,a.output)
    h=hivex.Hivex(str(a.output),write=True)
    objects=h.node_get_child(h.root(),'Objects')
    pe=h.node_get_child(objects,WINPE)
    if not pe:raise ValueError('Expected working WinPE object absent')
    native='{'+str(uuid.uuid5(uuid.UUID(layout['disk_guid']),'laurel-full-windows-19045'))+'}'
    if h.node_get_child(objects,native):raise ValueError('Native object already exists')
    target=h.node_add_child(objects,native)
    def clone(src,dst):
        for value in h.node_values(src):
            typ,data=h.value_value(value)
            h.node_set_value(dst,{'key':h.value_key(value),'t':typ,'value':data})
        for child in h.node_children(src):clone(child,h.node_add_child(dst,h.node_name(child)))
    clone(pe,target)
    elements=h.node_get_child(target,'Elements')
    def set_element(parent,name,typ,data):
        key=h.node_get_child(parent,name) or h.node_add_child(parent,name)
        h.node_set_value(key,{'key':'Element','t':typ,'value':data})
    def string(value):return (value+'\0').encode('utf-16le')
    device=qualified_device(layout['disk_guid'],win[0]['partition_guid'])
    set_element(elements,'11000001',3,device)
    set_element(elements,'21000001',3,device)
    set_element(elements,'12000002',1,string('\\Windows\\system32\\winload.efi'))
    set_element(elements,'12000004',1,string('Windows 10 Pro ARM64 - Mi A3 test'))
    set_element(elements,'22000002',1,string('\\Windows'))
    peflag=h.node_get_child(elements,'26000022')
    if not peflag:raise ValueError('Source object lacks WinPE mode flag')
    h.node_delete_child(peflag) # Native OS, not a Windows PE/minint boot.
    manager=h.node_get_child(h.node_get_child(objects,BOOTMGR),'Elements')
    set_element(manager,'23000003',1,string(native))
    set_element(manager,'24000001',7,(native+'\0'+WINPE+'\0\0').encode('utf-16le'))
    set_element(manager,'25000004',3,struct.pack('<Q',10))
    set_element(manager,'1600007e',3,b'\x01')
    h.commit(None)
    check=hivex.Hivex(str(a.output));obj=check.node_get_child(check.root(),'Objects')
    def values(tree,node):
        return {'name':tree.node_name(node),'values':[(tree.value_key(v),tree.value_value(v)) for v in tree.node_values(node)],
                'children':[values(tree,n) for n in tree.node_children(node)]}
    original=hivex.Hivex(str(a.bcd));oldobjs=original.node_get_child(original.root(),'Objects')
    if values(check,check.node_get_child(obj,WINPE))!=values(original,original.node_get_child(oldobjs,WINPE)):
        raise ValueError('Working WinPE object changed')
    report={'source_bcd_sha256':oldhash,'output_sha256':hashlib.sha256(a.output.read_bytes()).hexdigest(),
            'native_guid':native,'retained_winpe_guid':WINPE,'disk_guid':layout['disk_guid'],
            'partition_guid':win[0]['partition_guid'],'device_blob_hex':device.hex(),
            'default':'FULL_WINDOWS','timeout_seconds':10,'winpe_object_unchanged':True,
            'phone_deployment':'NOT_STARTED','windows_boot_manager_validation':'UNTESTED',
            'signing_policy_changed':False,'activation_changed':False}
    a.output.with_suffix('.manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2))


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bcd',type=Path,required=True)
    p.add_argument('--esp-manifest',type=Path,required=True)
    p.add_argument('--layout',type=Path,required=True)
    p.add_argument('--output',type=Path,required=True)
    a=p.parse_args()
    try:prepare(a)
    except Exception as e:p.exit(1,str(e)+'\n')


if __name__=='__main__':main()
