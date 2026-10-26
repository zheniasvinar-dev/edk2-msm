#!/usr/bin/env python3
"""Acquire official ARM64 Windows media and export one desktop image on the PC.

Never opens a physical disk or contacts ADB/Fastboot. Microsoft catalog hashes
are checked before WIM processing. No activation changes or driver injection.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

WORK=Path(__file__).resolve().parents[2]
CATALOG='https://go.microsoft.com/fwlink/?LinkId=841361'


def digest(path,algorithm='sha256'):
    with path.open('rb') as stream:return hashlib.file_digest(stream,algorithm).hexdigest()


def acquire(cache,edition,language):
    cache.mkdir(parents=True,exist_ok=True)
    cab=cache/'products-win10.cab'
    if not cab.exists():
        with urllib.request.urlopen(CATALOG,timeout=40) as response:
            if urllib.parse.urlsplit(response.url).hostname!='download.microsoft.com':
                raise ValueError('Unexpected catalog redirect')
            cab.write_bytes(response.read())
            (cache/'products-origin.json').write_text(json.dumps({'url':CATALOG,'resolved':response.url},indent=2)+'\n')
    subprocess.run(['cabextract','-q','-d',str(cache),str(cab)],check=True)
    xml=cache/'products.xml'
    rows=[{child.tag:(child.text or '').strip() for child in element}
          for element in ET.fromstring(xml.read_bytes()).iter('File')]
    candidates=[r for r in rows if r.get('Architecture')=='ARM64' and
                r.get('Edition')==edition and r.get('LanguageCode')==language]
    if not candidates:raise ValueError('No matching ARM64 desktop image in Microsoft catalog')
    selected=candidates[0]
    filename=selected['FileName']
    if Path(filename).name!=filename or not filename.lower().endswith('.esd'):
        raise ValueError('Unsafe catalog filename')
    url=selected['FilePath'];parts=urllib.parse.urlsplit(url)
    if parts.hostname!='dl.delivery.mp.microsoft.com' or parts.scheme not in ('http','https'):
        raise ValueError('Unexpected Microsoft image host')
    # This legacy catalog publishes HTTP CDN URLs. Do not disable certificate
    # checks for a broken HTTPS endpoint. Its authenticated catalog hash and
    # size are mandatory, followed by WIM resource/PE checks below.
    target=cache/filename;partial=target.with_suffix('.esd.partial');wanted=int(selected['Size'])
    if not target.exists():
        for attempt in range(3):
            start=partial.stat().st_size if partial.exists() else 0
            if start==wanted:break
            if start>wanted:raise ValueError('Oversized partial download; review before retry')
            request=urllib.request.Request(url,headers={'Range':f'bytes={start}-'} if start else {})
            try:
                with urllib.request.urlopen(request,timeout=60) as response:
                    if urllib.parse.urlsplit(response.url).hostname!='dl.delivery.mp.microsoft.com':
                        raise ValueError('Unexpected image redirect')
                    if start and response.status==206:
                        if not response.headers.get('Content-Range','').startswith(f'bytes {start}-'):
                            raise ValueError('Wrong resume range')
                        mode='ab'
                    else:start=0;mode='wb'
                    position=start;last=position//(128*1024*1024)
                    with partial.open(mode) as output:
                        while data:=response.read(1024*1024):
                            position+=len(data)
                            if position>wanted:raise ValueError('Image exceeds catalog size')
                            output.write(data)
                            if position//(128*1024*1024)!=last:
                                last=position//(128*1024*1024)
                                print(f'Download {position}/{wanted} bytes',flush=True)
                break
            except (OSError,urllib.error.URLError) as error:
                print(f'Download attempt{attempt+1}: {error}',flush=True)
                if attempt==2:raise
        if partial.stat().st_size!=wanted or digest(partial,'sha1')!=selected['Sha1'].lower():
            raise ValueError('Microsoft catalog size/SHA1 mismatch; download not activated')
        partial.rename(target)
    if target.stat().st_size!=wanted or digest(target,'sha1')!=selected['Sha1'].lower():
        raise ValueError('Cached image differs from Microsoft catalog')
    report={'catalog_url':CATALOG,'catalog_cab_sha256':digest(cab),'catalog_xml_sha256':digest(xml),
            'selected':selected,'esd_path':str(target.resolve()),'esd_sha256':digest(target),
            'catalog_size_and_sha1_verified':True,'phone_access':False}
    (cache/'acquisition.json').write_text(json.dumps(report,indent=2)+'\n')
    return target,report


def verify_boot_files(wim,output,ca):
    """Check architecture and Microsoft Authenticode, including timestamps."""
    if not ca.is_file():raise ValueError('Missing trusted Microsoft root bundle: '+str(ca))
    extracted=output/'pe-validation'
    subprocess.run(['wimlib-imagex','extract',str(wim),'1',
                    '/Windows/Boot/EFI/bootmgfw.efi','/Windows/System32/winload.efi',
                    '/Windows/System32/ntoskrnl.exe','--dest-dir='+str(extracted)],check=True)
    report={}
    for name in ('bootmgfw.efi','winload.efi','ntoskrnl.exe'):
        paths=list(extracted.rglob(name))
        if len(paths)!=1:raise ValueError('Missing unambiguous boot file: '+name)
        path=paths[0];data=path.read_bytes()
        if len(data)<64 or data[:2]!=b'MZ':raise ValueError('Invalid PE file: '+name)
        offset=struct.unpack_from('<I',data,0x3c)[0]
        if data[offset:offset+6]!=b'PE\0\0\x64\xaa':
            raise ValueError('Boot file is not ARM64: '+name)
        result=subprocess.run(['osslsigncode','verify','-CAfile',str(ca),
                               '-TSA-CAfile',str(ca),'-in',str(path)],
                              capture_output=True,text=True,timeout=60)
        (output/(name+'-signature.txt')).write_text(result.stdout+result.stderr)
        if result.returncode:raise ValueError('Authenticode verification failed: '+name)
        report[name]={'sha256':digest(path),'arm64':True,'authenticode_verified':True}
    (output/'pe-validation.json').write_text(json.dumps(report,indent=2)+'\n')
    return report


def prepare(esd,record,output,edition,ca):
    if output.exists():raise ValueError('Output exists; preserve prior preparation')
    if not ca.is_file():raise ValueError('Missing trusted Microsoft root bundle: '+str(ca))
    metadata=subprocess.check_output(['wimlib-imagex','info',str(esd),'--xml'])
    root=ET.fromstring(metadata)
    image=next((n for n in root.findall('IMAGE') if n.findtext('WINDOWS/EDITIONID')==edition
                and n.findtext('WINDOWS/ARCH')=='12' and n.findtext('WINDOWS/INSTALLATIONTYPE')=='Client'),None)
    if image is None:raise ValueError('No matching ARM64 client image in the verified ESD')
    output.mkdir(parents=True)
    (output/'esd-metadata.xml').write_bytes(metadata)
    wim=output/'install.wim'
    subprocess.run(['wimlib-imagex','export',str(esd),image.attrib['INDEX'],str(wim),
                    '--compress=LZX','--check','--threads=4'],check=True)
    subprocess.run(['wimlib-imagex','verify',str(wim)],check=True)
    boot_files=verify_boot_files(wim,output,ca)
    report={**record,'image_index_in_esd':int(image.attrib['INDEX']),
            'image_name':image.findtext('NAME'),'edition':edition,'architecture':'ARM64',
            'installation_type':'Client','wim_image_index':1,'wim_sha256':digest(wim),
            'wim_bytes':wim.stat().st_size,'wim_integrity_verified':True,
            'boot_files':boot_files,'boot_file_signatures_verified':True,
            'image_uncompressed_bytes':int(image.findtext('TOTALBYTES') or '0'),
            'native_ufs':'UNTESTED','phone_deployment':'NOT_STARTED','desktop_boot':'UNTESTED',
            'activation_modified':False,'drivers_injected':False}
    (output/'manifest.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report,indent=2),flush=True)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--cache',type=Path,default=WORK/'sources/windows-full')
    p.add_argument('--output',type=Path,default=WORK/'artifacts/windows-full')
    p.add_argument('--edition',choices=['Core','Professional'],default='Professional')
    p.add_argument('--language',default='en-us')
    p.add_argument('--ca-file',type=Path,default=WORK/'sources/winpe-official/microsoft-roots.pem')
    p.add_argument('--download-only',action='store_true')
    args=p.parse_args()
    try:
        esd,report=acquire(args.cache,args.edition,args.language)
        if args.download_only:print(json.dumps(report,indent=2))
        else:prepare(esd,report,args.output,args.edition,args.ca_file)
    except (OSError,ValueError,KeyError,subprocess.SubprocessError) as error:
        p.exit(1,str(error)+'\n')


if __name__=='__main__':main()
