#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <assert.h>
typedef int VkResult;
typedef struct {
    int type;
    void *next;
    int flags;
    size_t initialDataSize;
    const void *pInitialData;
} VkPipelineCacheCreateInfo;
#define VK_NULL_HANDLE 0
#define VK_SUCCESS 0
#define VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO 17
static int device=1, pipeline_cache=1;
static char pipeline_cache_path[1200];
static struct {
    uint32_t vendorID, deviceID, driverVersion;
    uint8_t pipelineCacheUUID[16];
} gpu_props={1,2,3,{0}};
static unsigned char buffer[96], saved[96];
static size_t logical, disk_size, allocation, write_size, read_size, initial[2];
static int exists, get_calls, creates, reads, writes, renames, allocations, frees, reject_driver, fail_get;
static int unlinks;
static int query_result, export_result, bad_header, io_error, fail_alloc, fail_create;
static size_t exported;
static unsigned char pending[96];
static char logs[8192];
static const char *void_data_dir(void) {
    return "mock";
}
static void log_message(const char *fmt, ...) {
    va_list ap;
    va_start(ap,fmt);
    vsnprintf(logs+strlen(logs),sizeof logs-strlen(logs),fmt,ap);
    va_end(ap);
}
#define R10_LOG log_message
static FILE *mock_open(const char *p,const char *m) {
    (void)p;
    if (m[0]=='w' && io_error==1) return NULL;
    return m[0]=='w'||exists ? (FILE *)buffer : NULL;
}
static int mock_seek(FILE *f,long n,int w) {
    assert(f==(FILE *)buffer);
    (void)n;
    (void)w;
    return io_error==5 ? -1 : 0;
}
static long mock_tell(FILE *f) {
    (void)f;
    return io_error==7 ? -1 : (long)disk_size;
}
static int mock_close(FILE *f) {
    (void)f;
    return io_error==3 ? -1 : 0;
}
static void *mock_alloc(size_t n) {
    allocation=n;
    ++allocations;
    memset(buffer,0,sizeof buffer);
    return fail_alloc ? NULL : buffer;
}
static void mock_free(void *p) { if(p) {
    assert(p==buffer);
        ++frees;
    }
}
static size_t mock_read(void *p,size_t s,size_t n,FILE *f) {
    (void)f;
    assert(s==1 && p==buffer && n==disk_size && allocation==n);
    ++reads;
    read_size=n;
    memcpy(p,saved,sizeof saved);
    return io_error==6 ? 0 : n;
}
static size_t mock_write(const void *p,size_t s,size_t n,FILE *f) {
    (void)f;
    assert(s==1 && p==buffer && n==exported && allocation==logical);
    ++writes;
    write_size=n;
    memcpy(pending,p,sizeof pending);
    return io_error==2 ? 0 : n;
}
static int mock_rename(const char *a,const char *b) {
    assert(strstr(a,".tmp") && !strstr(b,".tmp"));
    ++renames;
    if(io_error==4) return -1;
    exists=1;
    disk_size=write_size;
    memcpy(saved,pending,sizeof saved);
    return 0;
}
static int mock_unlink(const char *p) {
    assert(strstr(p,".tmp"));
    ++unlinks;
    return 0;
}
static int vkGetPipelineCacheData(int d,int c,size_t *n,void *p) {
    assert(d==device && c==pipeline_cache);
    ++get_calls;
    if(!p) {
        *n=logical;
        return query_result;
    }
    assert(*n==logical && allocation==logical && p==buffer);
    if(fail_get) return 5;
    memset(p,0xA7,sizeof buffer);
    { uint32_t header[4]={32,1,1,2};
        memcpy(p,header,16);
        memset((unsigned char *)p+16,0,16);
    }
    if(bad_header) ((unsigned char *)p)[bad_header-1] ^= 0xFF;
    *n=exported;
    return export_result;
}
static int vkCreatePipelineCache(int d,const VkPipelineCacheCreateInfo *ci,void *a,int *c) {
    (void)a;
    assert(d==device && creates<2);
    initial[creates++]=ci->initialDataSize;
    if(ci->initialDataSize) {
        assert(ci->initialDataSize==disk_size && ci->pInitialData==buffer);
        assert(!memcmp(ci->pInitialData,saved,sizeof saved));
    } else assert(!ci->pInitialData);
    if(fail_create || (reject_driver && creates==1)) {
        *c=-99;
        return -1;
    }
    *c=1;
    return VK_SUCCESS;
}
#define fopen mock_open
#define fseek mock_seek
#define ftell mock_tell
#define fclose mock_close
#define malloc mock_alloc
#define free mock_free
#define fread mock_read
#define fwrite mock_write
#define rename mock_rename
#define unlink mock_unlink
#include "cache.inc"

/* Logical lengths use bounded backing; only the header/payload prefix is modeled. */
static void reset(size_t n) {
    unlinks=0;
    query_result=export_result=bad_header=io_error=fail_alloc=fail_create=0;
    exported=n;
    logical=n;
    disk_size=allocation=write_size=read_size=0;
    exists=get_calls=creates=reads=writes=renames=allocations=frees=reject_driver=fail_get=0;
    initial[0]=initial[1]=0;
    logs[0]=0;
    pipeline_cache=1;
    strcpy(pipeline_cache_path,"mock/cache.bin");
}
static int checks;
static void old_file(void) {
    exists=1;
    disk_size=80;
    memset(saved,0xCC,sizeof saved);
}
static void preserved(void) {
    size_t i;
    assert(exists && disk_size==80 && writes==0 && renames==0);
    for(i=0;i<sizeof saved;++i) assert(saved[i]==0xCC);
    ++checks;
}
int main(void) {
    size_t sizes[]={0,31,32,256,67108863,67108864,67108865,72064260,99404036};
    size_t i;
    for(i=0;i<sizeof sizes/sizeof sizes[0];++i) {
        size_t n=sizes[i];
        int valid=n>=32 && n<67108864;
        reset(n);
        old_file();
        save_pipeline_cache();
        if(!valid) {
            assert(get_calls==1 && allocations==0);
            preserved();
        }
        else {
            assert(get_calls==2 && allocations==1 && allocation==n && frees==1);
            assert(writes==1 && renames==1 && disk_size==n && write_size==n);
            load_pipeline_cache();
            assert(creates==1 && initial[0]==n && reads==1);
            ++checks;
        }
        reset(n);
        exists=1;
        disk_size=n;
        load_pipeline_cache();
        assert(allocations==valid && reads==valid);
        if(!valid) {
            char expected[96];
            snprintf(expected,sizeof expected,"size out of range (%zu bytes",n);
            assert(strstr(logs,expected) && !strstr(logs,"truncated"));
        }
        ++checks;
    }
    for(i=1;i<=32;++i) {
        reset(256);
        save_pipeline_cache();
        saved[i-1]^=0xFF;
        load_pipeline_cache();
        assert(creates==1 && initial[0]==0 && strstr(logs,"rejected (header"));
        ++checks;
    }
    reset(256);
    exported=64;
    save_pipeline_cache();
    assert(allocation==256 && write_size==64 && disk_size==64);
    ++checks;
    for(i=0;i<4;++i) {
        size_t invalid[]={0,31,257,67108864};
        reset(256);
        old_file();
        exported=invalid[i];
        save_pipeline_cache();
        preserved();
        assert(frees==1);
    }
    for(i=1;i<=32;++i) {
        reset(256);
        old_file();
        bad_header=(int)i;
        save_pipeline_cache();
        preserved();
    }
    for(i=0;i<3;++i) {
        int results[]={5,-1,1};
        reset(256);
        old_file();
        query_result=results[i];
        save_pipeline_cache();
        preserved();
        assert(!allocations);
        reset(256);
        old_file();
        export_result=results[i];
        save_pipeline_cache();
        preserved();
        assert(frees==1);
    }
    reset(67108864);
    save_pipeline_cache();
    assert(!exists && !allocations && !writes);
    ++checks;
    reset(256);
    export_result=5;
    save_pipeline_cache();
    assert(!exists && !writes);
    ++checks;
    reset(256);
    old_file();
    fail_alloc=1;
    save_pipeline_cache();
    preserved();
    assert(get_calls==1);
    for(i=1;i<=4;++i) {
        reset(256);
        old_file();
        io_error=(int)i;
        save_pipeline_cache();
        assert(exists && disk_size==80 && saved[0]==0xCC && frees==1);
        assert(unlinks==(i==1?0:1));
        assert(!strstr(logs,"cache saved ("));
        ++checks;
    }
    for(i=5;i<=7;++i) {
        reset(256);
        old_file();
        io_error=(int)i;
        load_pipeline_cache();
        assert(creates==1 && initial[0]==0);
        if(i!=6) assert(strstr(logs,"load failed (seek/tell)") && !strstr(logs,"size out of range"));
        ++checks;
    }
    reset(256);
    load_pipeline_cache();
    assert(creates==1 && initial[0]==0);
    ++checks;
    reset(256);
    save_pipeline_cache();
    reject_driver=1;
    load_pipeline_cache();
    assert(creates==2 && initial[0]==256 && initial[1]==0);
    assert(strstr(logs,"0 initial bytes supplied to successful call, result 0"));
    ++checks;
    reset(256);
    save_pipeline_cache();
    fail_create=1;
    load_pipeline_cache();
    assert(creates==2 && pipeline_cache==VK_NULL_HANDLE && strstr(logs,"0 initial bytes supplied to successful call, result -1"));
    ++checks;
    reset(256);
    fail_create=1;
    load_pipeline_cache();
    assert(creates==1 && pipeline_cache==VK_NULL_HANDLE);
    ++checks;
    printf("PASS %d cases; bounded 96-byte backing; actual production load/save/helpers\n",checks);
    return 0;
}
