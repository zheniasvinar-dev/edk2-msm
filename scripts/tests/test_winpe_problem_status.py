"""Exercise production status reporting with controlled CM replies, not Win32."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WinpeProblemStatus(unittest.TestCase):
    def test_exact_hex_and_unavailable_values_are_distinguished(self):
        source = (ROOT / 'tools/WinPE/usb-diag.c').read_text()
        key = source[source.index('static const DEVPROPKEY problem_status_key'):
                     source.index('void *memset(')]
        functions = source[source.index('static void hex32('):
                           source.index('static BOOL prefix(')]
        prelude = r'''
#include <assert.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t ULONG, CONFIGRET, DEVINST, DEVPROPTYPE;
typedef unsigned char *PBYTE;
typedef ULONG *PULONG;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef struct { GUID fmtid; ULONG pid; } DEVPROPKEY;
#define CR_SUCCESS 0
#define DEVPROP_TYPE_NTSTATUS 0x18
static CONFIGRET (*node_property2)(DEVINST, const DEVPROPKEY *, DEVPROPTYPE *, PBYTE, PULONG, ULONG);
static char output[256];
static void text(const char *s) { assert(strlen(output)+strlen(s)<sizeof(output)); strcat(output,s); }
static void number(uint64_t n) { char b[24]; snprintf(b,sizeof(b),"%" PRIu64,n); text(b); }
static ULONG reply_type=DEVPROP_TYPE_NTSTATUS, reply_size=4, reply_status=0xc00000bb, calls;
static CONFIGRET reply_result;
static CONFIGRET query(DEVINST dev, const DEVPROPKEY *key, DEVPROPTYPE *type,
                       PBYTE data, PULONG size, ULONG flags) {
    static const uint8_t expected[8]={0x97,0x2c,0x7b,0x64,0x80,0x08,0xa5,0xa7};
    assert(dev==7 && flags==0 && *size==4);
    assert(key->fmtid.Data1==0x4340a6c5 && key->fmtid.Data2==0x93fa && key->fmtid.Data3==0x4706);
    assert(!memcmp(key->fmtid.Data4,expected,8) && key->pid==12);
    calls++; *type=reply_type; memcpy(data,&reply_status,4); *size=reply_size;
    return reply_result;
}
'''
        cases = r'''
int main(void) {
    problem_status(7);
    assert(!strcmp(output,"    ProblemStatus=unavailable API\r\n") && calls==0);
    node_property2=query; output[0]=0;
    problem_status(7); assert(!strcmp(output,"    ProblemStatus=0xC00000BB\r\n"));
    output[0]=0; reply_status=0;
    problem_status(7); assert(!strcmp(output,"    ProblemStatus=0x00000000\r\n"));
    output[0]=0; reply_status=0xffffffff;
    problem_status(7); assert(!strcmp(output,"    ProblemStatus=0xFFFFFFFF\r\n"));
    output[0]=0; reply_result=37;
    problem_status(7); assert(strstr(output,"unavailable CM=37") && !strstr(output,"FFFFFFFF"));
    output[0]=0; reply_result=0; reply_type=7;
    problem_status(7); assert(strstr(output,"unavailable CM=0 type=0x00000007 bytes=4"));
    output[0]=0; reply_type=DEVPROP_TYPE_NTSTATUS; reply_size=2;
    problem_status(7); assert(strstr(output,"unavailable") && strstr(output,"bytes=2"));
    output[0]=0; reply_size=8;
    problem_status(7); assert(strstr(output,"unavailable") && strstr(output,"bytes=8"));
    puts("PROBLEM STATUS PASS: exact NTSTATUS, zero context, missing API/property, wrong type/size");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'status.c').write_text(prelude + key + functions + cases)
            for compiler, flags, runner in [
                ('gcc-15', ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'], []),
                ('clang', ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'], []),
                ('aarch64-linux-gnu-gcc', ['-static'], ['qemu-aarch64']),
            ]:
                with self.subTest(compiler=compiler):
                    binary = path / compiler
                    subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                                    '-O2', *flags, str(path / 'status.c'), '-o', str(binary)],
                                   check=True, capture_output=True, text=True)
                    result = subprocess.run([*runner, str(binary)], check=True,
                                            capture_output=True, text=True, timeout=30)
                    self.assertIn('PROBLEM STATUS PASS', result.stdout)
