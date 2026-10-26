#!/usr/bin/env python3
"""Run real AArch64 firmware C harnesses in a disposable RAM-only Linux VM."""
import argparse
import gzip
import hashlib
import importlib.util
import json
from pathlib import Path
import stat
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
WORK=ROOT.parent
sys.path.insert(0,str(ROOT/'scripts/tests'))
from firmware_harness import compile_harness


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel',type=Path,default=WORK/'sources/linux-efi/linux.efi')
    p.add_argument('--output',type=Path,default=WORK/'artifacts/vm-audit/linux')
    args=p.parse_args()
    expected='84b9c190bb4589c4a9527e3191fec051f9f115e88f0a3e8afae96ba0dfb4dfef'
    if hashlib.sha256(args.kernel.read_bytes()).hexdigest()!=expected:
        p.error('Expected the preserved checksum-verified Debian ARM64 kernel')
    if args.output.exists():p.error('Output exists; preserve prior evidence')
    args.output.mkdir(parents=True)
    spec=importlib.util.spec_from_file_location('linux_payload',ROOT/'scripts/prepare-linux-probe.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    init=args.output/'init'
    subprocess.run(['aarch64-linux-gnu-gcc','-static','-O2','-Wall','-Wextra','-Werror',
                    str(ROOT/'tools/TestHarness/vm-init.c'),'-o',str(init)],check=True)
    for source,name in [('UsbHostHarness.c','usb-host'),('PmicHarness.c','pmic')]:
        compile_harness(source,args.output/name,'aarch64-linux-gnu-gcc','AArch64',('-static',))
    archive=b''
    for i,name in enumerate(['.','dev','proc','sys'],1):
        archive+=module.entry(name,b'',stat.S_IFDIR|0o755,i)
    archive+=module.entry('dev/console',b'',stat.S_IFCHR|0o600,5,5,1)
    for i,name in enumerate(['init','usb-host','pmic'],6):
        archive+=module.entry(name,(args.output/name).read_bytes(),stat.S_IFREG|0o755,i)
    archive+=module.entry('TRAILER!!!',b'',0,9)
    initrd=args.output/'initrd.cpio.gz';initrd.write_bytes(gzip.compress(archive,mtime=0))
    command=['qemu-system-aarch64','-machine','virt,gic-version=3','-cpu','cortex-a53',
             '-accel','tcg,thread=multi','-smp','2','-m','512','-nographic','-monitor','none',
             '-no-reboot','-kernel',str(args.kernel),'-initrd',str(initrd),
             '-append','console=ttyAMA0 earlycon=pl011,0x09000000 rdinit=/init panic=-1 acpi=off']
    result=subprocess.run(command,capture_output=True,text=True,timeout=60)
    (args.output/'serial.txt').write_text(result.stdout+result.stderr)
    success=result.returncode==0 and '[LAUREL ARM64 VM TEST PASS] failures=0' in result.stdout
    record={'scope':'Actual AArch64 instructions and Linux VM; mocked Qualcomm MMIO/PMIC',
            'phone_access':False,'qemu_command':command,'exit_code':result.returncode,
            'kernel_sha256':expected,'result':'PASS' if success else 'FAIL',
            'files':{name:hashlib.sha256((args.output/name).read_bytes()).hexdigest()
                     for name in ['init','usb-host','pmic','initrd.cpio.gz','serial.txt']}}
    (args.output/'result.json').write_text(json.dumps(record,indent=2)+'\n')
    print(json.dumps(record,indent=2))
    if not success:p.exit(1,'VM did not report a successful userspace test\n')


if __name__=='__main__':main()
