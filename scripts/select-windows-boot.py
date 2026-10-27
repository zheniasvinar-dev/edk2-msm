#!/usr/bin/env python3
"""Select the retained WinPE or installed Windows entry, preserving both.

Only changes the Boot Manager default element in an enrolled phone's BCD.
Requires original boot_b/root recovery; stages and verifies before activation.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import hivex
from laurelctl import adb, adb_identity, assert_gpt_matches, check_backup, require, sha

BOOTMGR='{9dea862c-5cdd-4e70-acc1-f32b344d4795}'
ENTRIES={'winpe':'{7619dcc9-fafe-11d9-b411-000476eba25f}',
         'windows':'{526e4f7a-c22f-5856-97f2-4439d4654155}'}
ELEMENT='Objects/'+BOOTMGR+'/Elements/23000003/Element'
MOUNT='/mnt/laurel_bcd_selection'
NAME='/EFI/Microsoft/Boot/BCD'


def contents(h):
    result={}
    def visit(n,path):
        for v in h.node_values(n):result[path+'/'+h.value_key(v)]=h.value_value(v)
        for child in h.node_children(n):visit(child,path+'/'+h.node_name(child))
    for child in h.node_children(h.root()):visit(child,h.node_name(child))
    return result


def prepare(source,output,entry):
    require(entry in ENTRIES,'Unknown boot selection')
    require(source.is_file() and not output.exists(),'Preserve input/existing BCD files')
    original=hivex.Hivex(str(source));before=contents(original)
    objects=original.node_get_child(original.root(),'Objects')
    for guid in ENTRIES.values():require(original.node_get_child(objects,guid),'Required retained entry missing')
    require(ELEMENT in before and before[ELEMENT][0]==1,'Expected BCD default element absent')
    output.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(source,output)
    h=hivex.Hivex(str(output),write=True);n=h.root()
    for part in ELEMENT.split('/')[:-1]:n=h.node_get_child(n,part)
    value=(ENTRIES[entry]+'\0').encode('utf-16le')
    h.node_set_value(n,{'key':'Element','t':1,'value':value});h.commit(None)
    after=contents(hivex.Hivex(str(output)))
    require(after[ELEMENT]==(1,value),'BCD default readback differs')
    require({k:v for k,v in before.items() if k!=ELEMENT}==
            {k:v for k,v in after.items() if k!=ELEMENT},'An unrelated BCD value changed')
    return {'default':entry,'guid':ENTRIES[entry],'previous_sha256':sha(source),'new_sha256':sha(output)}


def deploy(a,report):
    require(a.serial=='a085d4d6d474','Only the enrolled phone is allowed')
    require(re.fullmatch(r'v[0-9]{1,4}-[a-z0-9-]{1,32}',a.tag),'Unsafe backup tag')
    require(not a.journal.exists(),'Preserve previous selection journal')
    boot=check_backup(a.boot_manifest,a.serial)
    require(adb(a.serial,'get-state')=='recovery' and adb_identity(a.serial)==
            {'serial':a.serial,'product':'laurel_sprout','active_slot':'b'},'Root recovery required')
    def shell(command):return adb(a.serial,'shell',command)
    require(shell('sha256sum /dev/block/by-name/boot_b').split()[0]==
            boot['partitions']['boot_b']['sha256'],'Original recovery boot_b required')
    assert_gpt_matches(a.gpt_backup.read_bytes(),adb(a.serial,'exec-out',
                       'dd if=/dev/block/sda bs=4096 count=34 2>/dev/null',binary=True))
    require(shell('readlink -f /dev/block/by-name/esp')=='/dev/block/sda16','Wrong ESP')
    require(shell('blockdev --getsize64 /dev/block/by-name/esp')=='4294963200','Changed ESP bounds')
    mounted=shell('while read dev rest; do if [ -b "$dev" ]; then readlink -f "$dev"; fi; done < /proc/mounts')
    require('/dev/block/sda16' not in mounted.splitlines(),'ESP already mounted')
    current=MOUNT+NAME;saved=current+'.pre-'+a.tag;staged=current+'.staged-'+a.tag
    ram='/tmp/laurel-bcd-'+a.tag
    def digest(path):return shell('sha256sum '+path).split()[0]
    def save(state):
        report.update(state=state,serial=a.serial,retained=saved,raw_partition_writes=False)
        a.journal.parent.mkdir(parents=True,exist_ok=True)
        a.journal.write_text(json.dumps(report,indent=2)+'\n')
    shell('mkdir -p '+MOUNT)
    try:
        shell('mount -t vfat -o ro /dev/block/by-name/esp '+MOUNT)
        require(digest(current)==report['previous_sha256'],'Current BCD differs from the saved source')
        require(shell('if [ -e '+saved+' ] || [ -e '+staged+' ]; then echo exists; fi')=='',
                'Retained/staged BCD already exists')
    finally:shell('umount '+MOUNT)
    adb(a.serial,'push','-Z',str(a.output),ram)
    require(digest(ram)==report['new_sha256'],'RAM BCD transfer corrupted')
    save('STAGING')
    try:
        shell('mount -t vfat -o rw /dev/block/by-name/esp '+MOUNT)
        require(digest(current)==report['previous_sha256'],'BCD changed before staging')
        shell('cp '+ram+' '+staged+' && sync')
        require(digest(staged)==report['new_sha256'],'Staged BCD corrupted')
        shell('cp '+current+' '+saved+' && sync')
        require(digest(saved)==report['previous_sha256'],'Retained BCD copy corrupted')
        save('ACTIVATING');shell('mv '+staged+' '+current+' && sync')
    finally:shell('umount '+MOUNT)
    try:
        shell('mount -t vfat -o ro /dev/block/by-name/esp '+MOUNT)
        require(digest(current)==report['new_sha256'] and digest(saved)==report['previous_sha256'],
                'Remounted BCD or retained copy differs')
    finally:shell('umount '+MOUNT)
    shell('rm -f '+ram);save('INSTALLED_AND_READBACK_VERIFIED')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--entry',choices=ENTRIES,required=True);p.add_argument('--serial',required=True)
    p.add_argument('--boot-manifest',type=Path,required=True);p.add_argument('--gpt-backup',type=Path,required=True)
    p.add_argument('--tag',required=True);p.add_argument('--journal',type=Path,required=True)
    a=p.parse_args()
    try:
        report=prepare(a.source,a.output,a.entry);deploy(a,report);print(json.dumps(report,indent=2))
    except Exception as error:p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
