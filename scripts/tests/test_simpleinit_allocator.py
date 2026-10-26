"""Compile SimpleInit's real C allocator with LTO/ASan/UBSan, without hardware."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class AllocatorTests(unittest.TestCase):
    def test_null_overflow_resize_and_allocation_failure(self):
        source = (ROOT / 'GPLDrivers/Library/SimpleInit/libs/compatible/malloc.c').read_text()
        implementation = source[source.index('#define CPOOL_HEAD_SIGNATURE'):]
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
typedef uint8_t CHAR8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef void VOID;
typedef int EFI_STATUS;
typedef struct list {struct list *ForwardLink,*BackLink;} LIST_ENTRY;
#define INITIALIZE_LIST_HEAD_VARIABLE(x) {&(x),&(x)}
#define SIGNATURE_32(a,b,c,d) ((a)|((b)<<8)|((c)<<16)|((d)<<24))
#define BASE_CR(p,t,f) ((t*)((char*)(p)-offsetof(t,f)))
#define EFI_SUCCESS 0
#define EfiLoaderData 2
#define weak_decl
#define DEBUG(x) do {} while(0)
#define ASSERT assert
#define ZeroMem(p,n) memset(p,0,n)
#define CopyMem memcpy
static LIST_ENTRY *InsertTailList(LIST_ENTRY *h,LIST_ENTRY *n) {
 n->BackLink=h->BackLink;n->ForwardLink=h;h->BackLink->ForwardLink=n;h->BackLink=n;return n;
}
static LIST_ENTRY *RemoveEntryList(LIST_ENTRY *n) {
 n->BackLink->ForwardLink=n->ForwardLink;n->ForwardLink->BackLink=n->BackLink;return n;
}
static unsigned allocations,frees,fail_next;
static EFI_STATUS host_alloc(unsigned type,UINTN size,void **out) {
 assert(type==EfiLoaderData);allocations++;
 if(fail_next) {fail_next=0;*out=NULL;return -9;}
 *out=malloc(size);return *out?0:-9;
}
static EFI_STATUS host_free(void *p) {assert(p);frees++;free(p);return 0;}
static struct {EFI_STATUS (*AllocatePool)(unsigned,UINTN,void **);EFI_STATUS (*FreePool)(void *);}
 services={host_alloc,host_free},*gBS=&services;
void *si_malloc(size_t);
void *si_calloc(size_t,size_t);
void *si_realloc(void*,size_t);
void si_free(void*);
#define malloc si_malloc
#define calloc si_calloc
#define realloc si_realloc
#define free si_free
'''
        harness += implementation
        harness += r'''
int main(void) {
 unsigned calls;
 volatile void *nil=NULL;
 errno=19;
 si_free((void*)nil); assert(frees==0 && errno==19);
 assert(si_realloc(NULL,0)==NULL && frees==0);
 calls=allocations;
 assert(si_malloc(SIZE_MAX)==NULL && errno==ENOMEM && allocations==calls);
 assert(si_calloc(SIZE_MAX/2+1,2)==NULL && errno==ENOMEM && allocations==calls);
 unsigned char *p=si_malloc(8);assert(p);
 memset(p,0x5a,8);
 p=si_realloc(p,64);assert(p);
 for(unsigned i=0;i<8;i++)assert(p[i]==0x5a);
 p=si_realloc(p,4);assert(p);
 for(unsigned i=0;i<4;i++)assert(p[i]==0x5a);
 fail_next=1;
 assert(si_realloc(p,128)==NULL && errno==ENOMEM);
 for(unsigned i=0;i<4;i++)assert(p[i]==0x5a);
 assert(si_realloc(p,SIZE_MAX)==NULL && errno==ENOMEM);
 for(unsigned i=0;i<4;i++)assert(p[i]==0x5a);
 assert(si_realloc(p,0)==NULL);
 p=si_calloc(7,9);assert(p);
 for(unsigned i=0;i<63;i++)assert(p[i]==0);
 si_free(p);
 assert(MemPoolHead.ForwardLink==&MemPoolHead && MemPoolHead.BackLink==&MemPoolHead);
 assert(frees==4);
 return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / 'test.c').write_text(harness)
            result = subprocess.run(['gcc-15', '-std=gnu11', '-O2', '-flto',
                                     '-fsanitize=address,undefined', '-Wall', '-Wextra', '-Werror',
                                     str(path / 'test.c'), '-o', str(path / 'test')],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(path / 'test')], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
