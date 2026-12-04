#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int verify_full;
#define __linux__ 1
#define _SC_PAGESIZE 30
#define MADV_WILLNEED 3
static long test_page=4096;
static uintptr_t advised_start;
static size_t advised_bytes;
static unsigned advice_calls;
static long sysconf(int name) { assert(name==_SC_PAGESIZE);return test_page; }
static int madvise(void *p,size_t n,int advice) {
    assert(advice==MADV_WILLNEED);advised_start=(uintptr_t)p;advised_bytes=n;++advice_calls;return 0;
}
#include "texture-cache-verify.inc"

int main(void)
{
    uint8_t a[8192], b[8192];
    for (size_t n=1;n<=sizeof a;++n) {
        memset(a,0x5a,n); memcpy(b,a,n);
        verify_full=0; assert(cache_raw_equal(a,b,n));
        size_t positions[]={0,n-1,(n-1)/2};
        for(unsigned i=0;i<3;++i) {
            b[positions[i]]^=1; assert(!cache_raw_equal(a,b,n)); b[positions[i]]^=1;
        }
        if(n<=768) {
            for(size_t i=0;i<n;++i) {
                b[i]^=1; assert(!cache_raw_equal(a,b,n)); b[i]^=1;
            }
        }
    }
    /* A synthetic corrupted pack with an unchanged key: deliberate unsampled
     * mutation passes sampling, but full verification must reject it. */
    memset(a,0x5a,sizeof a); memcpy(b,a,sizeof a); b[1024]^=1;
    verify_full=0; assert(cache_raw_equal(a,b,sizeof a));
    verify_full=1; assert(!cache_raw_equal(a,b,sizeof a));
    memcpy(b,a,sizeof a); assert(cache_raw_equal(a,b,sizeof a));
    pack_read_ahead((const uint8_t *)0x12345,256);
    assert(advice_calls==1&&advised_start==0x12000&&advised_bytes==0x445);
    pack_read_ahead((const uint8_t *)0x12345,0); assert(advice_calls==1);
    test_page=0;pack_read_ahead((const uint8_t *)0x12345,8192);
    assert(advice_calls==2&&advised_start==0x12000&&advised_bytes==0x2345);
    puts("PASS sampled boundaries, small mips, full-verify fallback");
    return 0;
}
