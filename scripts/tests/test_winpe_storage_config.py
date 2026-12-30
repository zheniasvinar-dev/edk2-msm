"""Run production CM resource/registry readers against failure-injected APIs.

This exercises bounds and handle ownership; it is not a Windows runtime test.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WinpeStorageConfig(unittest.TestCase):
    def test_read_only_evidence_and_failure_cleanup(self):
        source = (ROOT / 'tools/WinPE/usb-diag.c').read_text()
        functions = source[source.index('// Read-only configuration evidence.'):
                           source.index('static void status_line(')]
        prelude = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
typedef uint32_t ULONG, DWORD, CONFIGRET, DEVINST, REGSAM, REGDISPOSITION, RESOURCEID;
typedef uint32_t *PULONG, *LPDWORD, *PRESOURCEID;
typedef uintptr_t LOG_CONF, RES_DES;
typedef LOG_CONF *PLOG_CONF;
typedef RES_DES *PRES_DES;
typedef void *PVOID, *HKEY;
typedef HKEY *PHKEY;
typedef int32_t LSTATUS;
typedef int BOOL;
typedef uint16_t WCHAR;
typedef const WCHAR *LPCWSTR;
typedef uint8_t BYTE, *LPBYTE;
typedef uint64_t ULONGLONG;
typedef struct { DWORD MD_Count, MD_Type; uint64_t MD_Alloc_Base, MD_Alloc_End;
                 DWORD MD_Flags, MD_Reserved; } MEM_DES;
typedef struct { DWORD IRQD_Count, IRQD_Type, IRQD_Flags, IRQD_Alloc_Num;
                 uint64_t IRQD_Affinity; } IRQ_DES;
#define WINAPI
#define TRUE 1
#define FALSE 0
#define CR_SUCCESS 0
#define CR_NO_MORE_RES_DES 15
#define ResType_All 0
#define ResType_Mem 1
#define ResType_IRQ 4
#define ALLOC_LOG_CONF 2
#define BOOT_LOG_CONF 3
#define ERROR_SUCCESS 0
#define REG_SZ 1
#define REG_DWORD 4
#define CM_DRP_LEGACYBUSTYPE 21
#define CM_REGISTRY_HARDWARE 0
#define CM_REGISTRY_SOFTWARE 1
#define RegDisposition_OpenExisting 1
#define KEY_QUERY_VALUE 1
#define HKEY_LOCAL_MACHINE ((HKEY)(uintptr_t)0x80000002)
static char output[32768];
static void text(const char *s) { assert(strlen(output)+strlen(s)<sizeof(output)); strcat(output,s); }
static void number(uint64_t n) { char b[24]; snprintf(b,sizeof(b),"%" PRIu64,n); text(b); }
static void hex32(uint32_t n) { char b[12]; snprintf(b,sizeof(b),"0x%08" PRIX32,n); text(b); }
static void wide(const WCHAR *s) { while (*s) { char b[2]={(char)*s++,0}; text(b); } }
static CONFIGRET (*node_property)(DEVINST,ULONG,PULONG,PVOID,PULONG,ULONG);
'''
        cases = r'''
static unsigned mode, produced, freed, configs_freed, read_calls, queries, keys_closed;
static int alive[33];
static CONFIGRET first(PLOG_CONF c, DEVINST d, ULONG k) {
  assert(d==7 && k==ALLOC_LOG_CONF); *c=100; return mode==1 ? 19 : 0;
}
static CONFIGRET next(PRES_DES out, RES_DES prev, RESOURCEID kind, PRESOURCEID t, ULONG flags) {
  assert(kind==ResType_All && flags==0);
  assert(prev==100 || (prev<=32 && alive[prev]));
  if (produced==(mode==5 ? 32u : 2u)) return CR_NO_MORE_RES_DES;
  *out=++produced; alive[*out]=1; *t=produced==1 ? ResType_Mem : ResType_IRQ; return 0;
}
static CONFIGRET size(PULONG size, RES_DES r, ULONG flags) {
  assert(alive[r] && flags==0); *size=mode==2 ? 2048 : mode==3 ? 1 :
    r==1 ? sizeof(MEM_DES) : sizeof(IRQ_DES); return 0;
}
static CONFIGRET data(RES_DES r, PVOID out, ULONG size, ULONG flags) {
  assert(alive[r] && size<=1024 && flags==0); read_calls++;
  if (mode==4) return 19;
  if (size==1) { *(BYTE *)out=0xff; return 0; }
  if (r==1) {
    MEM_DES m={0}; m.MD_Alloc_Base=0x04804000; m.MD_Alloc_End=0x04806fff; m.MD_Flags=1;
    memcpy(out,&m,sizeof(m));
  } else { IRQ_DES irq={0}; irq.IRQD_Alloc_Num=388; memcpy(out,&irq,sizeof(irq)); }
  return 0;
}
static CONFIGRET free_res(RES_DES r) { assert(r<=32 && alive[r]); alive[r]=0; freed++; return 0; }
static CONFIGRET free_conf(LOG_CONF c) {
  assert(c==100 && freed==produced); configs_freed++; return 0;
}
static ULONG reg_type=REG_DWORD, reg_size=4;
static LSTATUS reg_result;
static LSTATUS query(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE out, LPDWORD bytes) {
  assert(key==(HKEY)(uintptr_t)1 && name && reserved==NULL && *bytes==512);
  queries++; *type=reg_type; *bytes=reg_size;
  memset(out,0xff,512);
  if (reg_type==REG_DWORD) { uint32_t n=0x40000000; memcpy(out,&n,4); }
  return reg_result;
}
static LSTATUS close_reg(HKEY k) { assert(k==(HKEY)(uintptr_t)1); keys_closed++; return 0; }
static CONFIGRET open_node(DEVINST d, REGSAM access, ULONG profile, REGDISPOSITION disp, PHKEY k, ULONG flags) {
  assert(d==7 && access==KEY_QUERY_VALUE && profile==0 && disp==RegDisposition_OpenExisting);
  assert(flags==CM_REGISTRY_SOFTWARE || flags==CM_REGISTRY_HARDWARE);
  *k=(HKEY)(uintptr_t)1; return 0;
}
static CONFIGRET bus_property(DEVINST d, ULONG prop, PULONG type, PVOID out, PULONG size, ULONG flags) {
  assert(d==7 && prop==CM_DRP_LEGACYBUSTYPE && *size==4 && flags==0);
  *type=REG_DWORD; *(ULONG *)out=17; return 0;
}
static void reset_resources(unsigned which) {
  mode=which; produced=freed=configs_freed=read_calls=0; output[0]=0;
  memset(alive,0,sizeof(alive));
}
int main(void) {
  configuration_resources(7,ALLOC_LOG_CONF,"allocated");
  assert(strstr(output,"unavailable API"));
  first_config=first; next_resource=next; resource_size=size; resource_read=data;
  free_resource_handle=free_res; free_config_handle=free_conf;
  for (unsigned m=0;m<=5;m++) {
    reset_resources(m); configuration_resources(7,ALLOC_LOG_CONF,"allocated");
    assert(freed==produced && configs_freed==(m==1 ? 0u : 1u));
    if (m==0) assert(strstr(output,"base=0x0000000004804000") && strstr(output,"IRQ=388"));
    if (m==1) assert(strstr(output,"unavailable CM=19") && produced==0);
    if (m==2) assert(strstr(output,"bytes=2048 unavailable") && read_calls==0);
    if (m==3) assert(strstr(output,"undecoded (short"));
    if (m==4) assert(strstr(output,"unavailable CM=19") && !strstr(output,"base="));
    if (m==5) assert(produced==32 && strstr(output,"incomplete"));
  }
  query_value=query; close_key=close_reg; open_node_key=open_node; node_property=bus_property;
  output[0]=0; registry_value((HKEY)(uintptr_t)1,L"FeatureFlags","FeatureFlags",TRUE);
  assert(strstr(output,"FeatureFlags=0x40000000"));
  output[0]=0; reg_result=2; registry_value((HKEY)(uintptr_t)1,L"FeatureFlags","FeatureFlags",TRUE);
  assert(strstr(output,"unavailable error=2") && !strstr(output,"40000000"));
  output[0]=0; reg_result=0; reg_size=2; registry_value((HKEY)(uintptr_t)1,L"FeatureFlags","FeatureFlags",TRUE);
  assert(strstr(output,"invalid type="));
  output[0]=0; reg_type=REG_SZ; reg_size=4; registry_value((HKEY)(uintptr_t)1,L"InfPath","InfPath",FALSE);
  assert(strstr(output,"unterminated"));
  output[0]=0; reg_size=3; registry_value((HKEY)(uintptr_t)1,L"InfPath","InfPath",FALSE);
  assert(strstr(output,"invalid type="));
  output[0]=0; reg_size=514; registry_value((HKEY)(uintptr_t)1,L"InfPath","InfPath",FALSE);
  assert(strstr(output,"unavailable") && !strstr(output,"unterminated"));
  output[0]=0; reg_result=2; first_config=NULL;
  storage_configuration(7);
  assert(strstr(output,"LegacyBusType=17") && keys_closed==2 && queries==11);
  puts("STORAGE CONFIG PASS: bounds, failed APIs, typed values, read-only opens, handle cleanup");
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)
            (path / 'config.c').write_text(prelude + functions + cases)
            for compiler, flags, runner in [
                ('gcc-15', ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'], []),
                ('clang', ['-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'], []),
                ('aarch64-linux-gnu-gcc', ['-static'], ['qemu-aarch64']),
            ]:
                with self.subTest(compiler=compiler):
                    binary = path / compiler
                    subprocess.run([compiler, '-std=c11', '-fshort-wchar', '-Wall', '-Wextra',
                                    '-Werror', '-O2', *flags, str(path / 'config.c'), '-o', str(binary)],
                                   check=True, capture_output=True, text=True)
                    result = subprocess.run([*runner, str(binary)], check=True,
                                            capture_output=True, text=True, timeout=30)
                    self.assertIn('STORAGE CONFIG PASS', result.stdout)
