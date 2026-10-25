"""Compile the actual read wrapper and exercise chunking and error propagation."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ReadCompatibilityTests(unittest.TestCase):
    def test_real_c_wrapper_copy_boundaries_and_failure_paths(self):
        source = (ROOT / 'Silicon/Qualcomm/sm6125/Library/MsPlatformDevicesLib/ReadCompatibility.c').read_text()
        implementation = source[source.index('typedef struct {'):source.index('VOID InstallReadCompatibility')]
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef size_t UINTN;
typedef uint64_t UINT64, EFI_STATUS, EFI_PHYSICAL_ADDRESS, EFI_LBA;
typedef uint32_t UINT32;
typedef unsigned char UINT8, BOOLEAN;
typedef void VOID;
#define STATIC static
#define EFIAPI
#define TRUE 1
#define FALSE 0
#define SIZE_64KB 65536
#define MIN(a,b) ((a)<(b)?(a):(b))
#define EFI_SUCCESS 0
#define EFIERR(n) (UINT64_C(0x8000000000000000)|(n))
#define EFI_ERROR(s) (((s)>>63)!=0)
#define EFI_NOT_FOUND EFIERR(14)
#define EFI_NOT_READY EFIERR(6)
#define EFI_DEVICE_ERROR EFIERR(7)
#define EFI_BAD_BUFFER_SIZE EFIERR(4)
#define EFI_INVALID_PARAMETER EFIERR(2)
#define EFI_MEDIA_CHANGED EFIERR(13)
#define CopyMem memcpy
typedef struct { UINT32 MediaId,BlockSize,IoAlign; EFI_LBA LastBlock; BOOLEAN MediaPresent; } MEDIA;
typedef struct IO EFI_BLOCK_IO_PROTOCOL;
typedef EFI_STATUS (*EFI_BLOCK_READ)(EFI_BLOCK_IO_PROTOCOL*,UINT32,EFI_LBA,UINTN,VOID*);
struct IO { MEDIA *Media; };
'''
        harness += implementation
        harness += r'''
static unsigned calls, fail_call;
static unsigned char bounce[SIZE_64KB] __attribute__((aligned(4096)));
static unsigned char target[SIZE_64KB*3+4096+16] __attribute__((aligned(4096)));
static EFI_STATUS Original(EFI_BLOCK_IO_PROTOCOL *io,UINT32 id,EFI_LBA lba,UINTN n,VOID *p) {
  calls++;
  if(id!=io->Media->MediaId) return EFI_MEDIA_CHANGED;
  if(n%io->Media->BlockSize) return EFI_BAD_BUFFER_SIZE;
  if(n && (lba>io->Media->LastBlock || n/io->Media->BlockSize-1>io->Media->LastBlock-lba)) return EFI_INVALID_PARAMETER;
  if(fail_call==calls) return EFI_DEVICE_ERROR;
  if(n) assert(p==bounce && n<=SIZE_64KB);
  for(UINTN i=0;i<n;i++) ((UINT8*)p)[i]=(UINT8)((lba*4096+i)%251);
  return EFI_SUCCESS;
}
int main(void) {
  MEDIA media={7,4096,16,4095,TRUE}; EFI_BLOCK_IO_PROTOCOL io={&media};
  COMPAT_READER reader={&io,Original,(UINTN)bounce,FALSE};
  mReaders=&reader; mReaderCount=1;
  UINTN size=SIZE_64KB*3+4096;
  memset(target,0xcc,sizeof(target));
  assert(CompatRead(&io,7,3,size,target)==EFI_SUCCESS && calls==4);
  for(UINTN i=0;i<size;i++) assert(target[i]==(UINT8)((3*4096+i)%251));
  for(UINTN i=size;i<sizeof(target);i++) assert(target[i]==0xcc);
  calls=0;fail_call=2;
  assert(CompatRead(&io,7,3,SIZE_64KB*2,target)==EFI_DEVICE_ERROR && calls==2 && !reader.Busy);
  calls=0;fail_call=0;
  assert(CompatRead(&io,7,3,4095,target)==EFI_BAD_BUFFER_SIZE && calls==1);
  calls=0;
  assert(CompatRead(&io,7,3,0,target)==EFI_SUCCESS && calls==1);
  calls=0;
  assert(CompatRead(&io,7,4095,8192,target)==EFI_INVALID_PARAMETER && calls==1);
  calls=0;
  assert(CompatRead(&io,8,0,4096,target)==EFI_MEDIA_CHANGED && calls==1);
  calls=0;reader.Busy=TRUE;
  assert(CompatRead(&io,7,0,4096,target)==EFI_NOT_READY && calls==0);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'test.c').write_text(harness)
            subprocess.run(['gcc-15', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                            str(path / 'test.c'), '-o', str(path / 'test')], check=True, capture_output=True)
            subprocess.run([str(path / 'test')], check=True, capture_output=True)


if __name__ == '__main__':
    unittest.main()
