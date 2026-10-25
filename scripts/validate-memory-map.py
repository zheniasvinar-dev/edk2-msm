#!/usr/bin/env python3
"""Check the allocator/resource contract that caused the first real DXE assert."""
import json
from pathlib import Path
import re
ROOT=Path(__file__).resolve().parents[1]
def validate(root=ROOT):
    dsc=(root/'Platform/Qualcomm/sm6125/sm6125.dsc').read_text()
    source=(root/'Silicon/Qualcomm/sm6125/Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c').read_text()
    def pcd(name):
        m=re.search(r'\.'+name+r'\|\s*(0x[0-9a-fA-F]+)',dsc)
        if not m: raise ValueError('Missing '+name)
        return int(m[1],16)
    regions=[]
    pattern=r'\{"([^"]+)"\s*,\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)'
    for name,base,size in re.findall(pattern,source):
        base,size=int(base,16),int(size,16)
        if not size: continue
        if base%4096 or size%4096: raise ValueError('Unaligned '+name)
        regions.append((name,base,base+size))
    heap=next(r for r in regions if r[0]=='DXE Heap')
    start=pcd('PcdUefiMemPoolBase'); end=start+pcd('PcdUefiMemPoolSize')
    if not heap[1] <= start < end <= heap[2]:
        raise ValueError('PHIT pool extends beyond its DXE Heap resource HOB')
    for name,base,limit in regions:
        if name=='DXE Heap': continue
        if max(start,base)<min(end,limit): raise ValueError('Allocator overlaps '+name)
    for i,(name,base,limit) in enumerate(regions):
        for other,otherbase,otherlimit in regions[i+1:]:
            if max(base,otherbase)<min(limit,otherlimit): raise ValueError('MMU descriptors overlap: '+name+' / '+other)
    evidence=json.loads((root/'Platform/Xiaomi/sm6125/MemoryEvidence.json').read_text())
    banks=sorted((int(base,16),int(base,16)+int(size,16)) for base,size in evidence['banks'])
    merged=[]
    for base,limit in banks:
        if merged and base <= merged[-1][1]: merged[-1]=(merged[-1][0],max(limit,merged[-1][1]))
        else: merged.append((base,limit))
    conventional=[]
    for line in source.splitlines():
        if not re.search(r',\s*Conv\s*,',line): continue
        m=re.search(pattern,line)
        if not m: continue
        name,base,size=m.groups(); base=int(base,16); size=int(size,16)
        if not any(low <= base and base+size <= high for low,high in merged):
            raise ValueError('Free RAM outside observed banks: '+name)
        for reserve,rsize,_ in evidence['upper_reserved']:
            rb=int(reserve,16); re_=rb+int(rsize,16)
            if max(base,rb)<min(base+size,re_): raise ValueError('Free RAM overlaps sourced reservation: '+name)
        conventional.append(size)
    stack=next(r for r in regions if r[0]=='UEFI Stack')
    if not stack[1] <= pcd('PcdPrePiStackBase') < stack[2]: raise ValueError('Stack outside reserved range')
    return dict(pool_start=hex(start),pool_end=hex(end),pool_size=end-start,
                descriptors=len(regions),conventional_bytes=sum(conventional),status='HOST_VALIDATED')
if __name__=='__main__': print(json.dumps(validate(),indent=2))
