#!/usr/bin/env python3
"""Validate Android sparse Windows image and replace skipped ranges with zeros.

Host files only. DONT_CARE chunks are not reliable zero writes in Fastboot;
convert them into explicit FILL(0), and hash the entire expanded volume.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib

MAGIC=0xed26ff3a
RAW,FILL,SKIP,CRC=0xcac1,0xcac2,0xcac3,0xcac4
BUFFER=8*1024*1024


def exact(source,size):
    data=source.read(size)
    if len(data)!=size:raise ValueError('Truncated sparse stream')
    return data


def normalize(source,output,expected_bytes,expected_sha):
    header=exact(source,28)
    magic,major,minor,file_header,chunk_header,block,blocks,chunks,checksum=struct.unpack('<I4H4I',header)
    if (magic,major,minor,file_header,chunk_header,block)!=(MAGIC,1,0,28,12,4096):
        raise ValueError('Expected Android sparse v1.0 / 4096-byte blocks')
    if blocks*block!=expected_bytes or chunks>blocks+1:raise ValueError('Sparse size/count mismatch')
    expanded=hashlib.sha256();packed=hashlib.sha256();crc=0;done=0
    counts={'raw':0,'fill':0,'skip_converted_to_zero_fill':0,'crc':0}
    def write(data):output.write(data);packed.update(data)
    def consume(data):
        nonlocal crc
        expanded.update(data);crc=zlib.crc32(data,crc)
    write(header)
    for _ in range(chunks):
        raw=exact(source,12)
        kind,reserved,count,total=struct.unpack('<2H2I',raw)
        length=count*block
        if reserved!=0 or done+length>expected_bytes:raise ValueError('Invalid chunk bounds')
        if kind==RAW:
            if count==0 or total!=12+length:raise ValueError('Invalid RAW chunk')
            counts['raw']+=1;write(raw)
            left=length
            while left:
                data=exact(source,min(left,BUFFER));write(data);consume(data);left-=len(data)
        elif kind in (FILL,SKIP):
            if count==0 or total!=(16 if kind==FILL else 12):raise ValueError('Invalid FILL/SKIP chunk')
            pattern=exact(source,4) if kind==FILL else bytes(4)
            counts['fill' if kind==FILL else 'skip_converted_to_zero_fill']+=1
            write(struct.pack('<2H2I',FILL,0,count,16)+pattern)
            data=pattern*(BUFFER//4);left=length
            while left:consume(data[:min(left,BUFFER)]);left-=min(left,BUFFER)
        elif kind==CRC:
            if count!=0 or total!=16:raise ValueError('Invalid CRC chunk')
            data=exact(source,4)
            if struct.unpack('<I',data)[0]!=crc:raise ValueError('Chunk CRC mismatch')
            counts['crc']+=1;write(raw+data)
        else:raise ValueError('Unknown sparse chunk type')
        done+=length
    if source.read(1) or done!=expected_bytes:raise ValueError('Trailing or missing sparse data')
    if checksum!=0 and checksum!=crc:raise ValueError('Sparse header CRC mismatch')
    if expanded.hexdigest()!=expected_sha:raise ValueError('Expanded image differs from verified NTFS image')
    return {'expanded_bytes':done,'expanded_sha256':expanded.hexdigest(),
            'sparse_sha256':packed.hexdigest(),'chunks':counts,'block_size':block,
            'dont_care_chunks':0,'all_expanded_bytes_explicitly_written':True}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input',type=Path,required=True)
    parser.add_argument('--volume-manifest',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    a=parser.parse_args()
    try:
        volume=json.loads(a.volume_manifest.read_text())
        if volume['state']!='APPLIED_AND_BOOT_FILES_VERIFIED' or volume['logical_sector']!=4096:
            raise ValueError('Verified host NTFS manifest required')
        if a.output.exists() or a.output.resolve()==a.input.resolve():raise ValueError('New output file required')
        with a.input.open('rb') as source,a.output.open('xb') as output:
            result=normalize(source,output,volume['image_bytes'],volume['image_sha256'])
        result.update(state='EXPANDED_HASH_VERIFIED',image=str(a.output.resolve()),
                      sparse_bytes=a.output.stat().st_size,phone_deployment='NOT_STARTED',
                      disk_guid=volume['disk_guid'],partition=volume['partition'])
        a.output.with_suffix('.manifest.json').write_text(json.dumps(result,indent=2)+'\n')
        print(json.dumps(result,indent=2))
    except Exception as error:parser.exit(1,str(error)+'\n')


if __name__=='__main__':main()
