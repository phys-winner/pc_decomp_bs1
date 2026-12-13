/* Optional launcher cache (<game>/Content/port-textures.tvt: the launcher's texture card, android/texconv/
 * bioshock_tex.cpp, or tools/bioshock_textures.py on a PC); every miss continues through the normal DXT
 * decode. The native Direct3D 10 renderer looks levels up through android/render10/r10_pack.c. For a stored
 * ZIP played in place the game folder is the archive's sidecar folder (files.c maps C:\Games\BioShock there),
 * where the card writes the pack; a separate cache root of the launcher (PORT_TEXTURE_CACHE_ROOT, port.json
 * "textures": "separateCache") holds it as <root>/Content/port-textures.tvt. */
#include "host.h"
#include "../texconv/ut3tx.h"
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

static const uint8_t *pack;
static size_t pack_size;
static const utx_entry *entries;
static uint32_t count, family;
static tvtx_crc_tables tables;
_Static_assert(sizeof(tvtx_header)==72,"UTX3 header layout");
_Static_assert(sizeof(utx_entry)==48,"UTX3 entry layout");

/* Counters include process-wide major faults during find, not thread attribution.
 * Serialize accounting only: never hold this mutex across pack I/O or guest unlock. */
static pthread_mutex_t stats_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint64_t calls, results[5], find_ns, prefault_ns, prefault_calls;
    uint64_t find_max_ns, prefault_max_ns, slow, prefault_slow, major, last_log;
} stats;
static int verify_full;
static uint64_t cache_now(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec;
}
static void cache_log_locked(void)
{
    void_log("[textures] lookup totals=%llu matches=%llu key_miss=%llu metadata_miss=%llu short_chain=%llu content_miss=%llu verify=%s find_ms=%.3f find_max_ms=%.3f find_gt8=%llu find_majflt=%llu prefault_calls=%llu prefault_ms=%.3f prefault_max_ms=%.3f prefault_gt8=%llu",
        (unsigned long long)stats.calls,(unsigned long long)stats.results[0],
        (unsigned long long)stats.results[1],(unsigned long long)stats.results[2],
        (unsigned long long)stats.results[3],(unsigned long long)stats.results[4],verify_full?"full":"sample",
        stats.find_ns/1e6,stats.find_max_ns/1e6,(unsigned long long)stats.slow,
        (unsigned long long)stats.major,(unsigned long long)stats.prefault_calls,
        stats.prefault_ns/1e6,stats.prefault_max_ns/1e6,(unsigned long long)stats.prefault_slow);
}
static void cache_exit_log(void)
{
    pthread_mutex_lock(&stats_lock); cache_log_locked(); pthread_mutex_unlock(&stats_lock);
}
static void cache_maybe_log(uint64_t now)
{
    if(!stats.last_log||now-stats.last_log>=10000000000ull) {
        stats.last_log=now; cache_log_locked();
    }
}
void void_texture_cache_prefault_time(uint64_t ns)
{
    pthread_mutex_lock(&stats_lock);
    ++stats.prefault_calls; stats.prefault_ns+=ns;
    if(ns>stats.prefault_max_ns)stats.prefault_max_ns=ns;
    if(ns>8000000)++stats.prefault_slow;
    cache_maybe_log(cache_now()); pthread_mutex_unlock(&stats_lock);
}

/* The key hashes ALL guest bytes (CRC32 + CRC32C), with size/format checked
 * separately. For ~40k non-adversarial game textures an accidental key collision
 * also passing these 768 bytes is negligible. This is not an integrity check for
 * malicious/corrupt packs: BIOSHOCK_PACK_VERIFY=full restores full comparison.
 * Small mips are checked whole; subtraction is bounded before sampling. */
static int cache_raw_equal(const uint8_t *a,const uint8_t *b,size_t n)
{
    if(verify_full||n<=768)return !memcmp(a,b,n);
    return !memcmp(a,b,256)&&!memcmp(a+(n-256)/2,b+(n-256)/2,256)&&
           !memcmp(a+n-256,b+n-256,256);
}
/* Read-ahead is a hint, not a guarantee of one I/O or asynchronous completion. */
static void cache_willneed(const uint8_t *p,size_t n)
{
    size_t page=(size_t)sysconf(_SC_PAGESIZE);
    uintptr_t begin=(uintptr_t)p&~(uintptr_t)(page-1);
    madvise((void*)begin,(uintptr_t)p+n-begin,MADV_WILLNEED);
}

int void_texture_cache_family(void) { return pack ? (int)family : 0; }

void void_texture_cache_init(const char *game)
{
    char path[4096];
    const char *root=getenv("PORT_TEXTURE_CACHE_ROOT");
    int separate=root&&*root;
    if(pack||snprintf(path,sizeof(path),"%s/Content/" TVTX_FILE,separate?root:game)>=(int)sizeof(path))return;
    const char *off=getenv("BIOSHOCK_TEXTURE_PACK");   /* QA (perf-flags.env): 0 ignores the pack for A/B runs */
    if(off&&off[0]=='0') { void_log("[textures] BIOSHOCK_TEXTURE_PACK=0: the converted pack is not used");return; }
    char *resolved=separate?NULL:void_path_to_host("C:\\Games\\BioShock\\Content\\" TVTX_FILE);
    int fd=open(resolved?resolved:path,O_RDONLY|O_CLOEXEC);free(resolved);if(fd<0)return;
    struct stat st;tvtx_header h;
    if(fstat(fd,&st)||st.st_size<(off_t)sizeof(h)||pread(fd,&h,sizeof(h),0)!=sizeof(h)) { close(fd);return; }
    uint64_t size=(uint64_t)st.st_size;
    if(h.magic!=TVTX_MAGIC||h.version!=TVTX_VERSION||(h.family!=1&&h.family!=2)||h.count>2000000||
       h.index_offset<sizeof(h)||(h.index_offset&7)||h.index_offset>size||size>SIZE_MAX||
       (uint64_t)h.count*sizeof(utx_entry)!=size-h.index_offset) { close(fd);void_log("[textures] invalid cache header; using DXT");return; }
    const uint8_t *data=mmap(NULL,(size_t)size,PROT_READ,MAP_PRIVATE,fd,0);close(fd);
    if(data==MAP_FAILED)return;
    /* Keep normal readahead: MADV_RANDOM made payload reads serial page faults. */
    madvise((void*)data,(size_t)size,MADV_NORMAL);
    cache_willneed(data+h.index_offset,(size_t)(size-h.index_offset));
    pack_size=(size_t)size;
    const utx_entry *index=(const utx_entry*)(data+h.index_offset);
    for(uint32_t i=0;i<h.count;i++) {
        const utx_entry *e=index+i;
        uint32_t dxt=e->dxt==1?0x31545844u:e->dxt==3?0x33545844u:e->dxt==5?0x35545844u:0;
        uint32_t format=e->gl_format,levels=1,w=e->width,he=e->height;
        while(w>1||he>1) { w=w>1?w/2:1;he=he>1?he/2:1;levels++; }
        uint64_t encoded=0;w=e->width;he=e->height;
        for(unsigned l=0;l<e->levels&&l<16;l++){encoded+=tvtx_level_bytes(format,w,he);w=w>1?w/2:1;he=he>1?he/2:1;}
        if(!dxt||!e->width||!e->height||e->width>16384||e->height>16384||!e->levels||e->levels>levels||
           (h.family==TVTX_ASTC ? format!=TVTX_GL_ASTC_4x4 :
            (format!=TVTX_GL_ETC2_RGB8&&format!=TVTX_GL_ETC2_RGBA8))||
           e->raw_offset<sizeof(h)||e->raw_offset>h.index_offset||e->raw_bytes>h.index_offset-e->raw_offset||
           e->data_offset<sizeof(h)||e->data_offset>h.index_offset||e->data_bytes>h.index_offset-e->data_offset||
           e->raw_bytes!=utx_chain_size(dxt,e->width,e->height,e->levels)||e->data_bytes!=encoded||
           (i&&e->key<=index[i-1].key)) {
            munmap((void*)data,(size_t)size);void_log("[textures] invalid cache index; using DXT");return;
        }
    }
    const char *verify=getenv("BIOSHOCK_PACK_VERIFY");
    verify_full=verify&&!strcmp(verify,"full");
    atexit(cache_exit_log);
    tvtx_crc_init(&tables);pack=data;entries=index;count=h.count;family=h.family;
    void_log("[textures] optional %s cache: %u mip keys, %llu bytes",h.family==2?"ASTC":"ETC2",count,(unsigned long long)size);
}

const utx_entry *void_texture_cache_find(uint32_t format,uint32_t w,uint32_t h,uint32_t levels,const uint8_t *data,uint32_t pitch)
{
    if(!pack||!data||!w||!h||w>16384||h>16384||!levels||levels>15||
       (format!=0x31545844u&&format!=0x33545844u&&format!=0x35545844u)||
       pitch!=((w+3)/4)*(format==0x31545844u?8:16))return NULL;
    uint64_t start=cache_now();
    struct rusage before,after;
    int measured=getrusage(RUSAGE_SELF,&before)==0;
    uint64_t bytes=utx_level_size(format,w,h);
    const utx_entry *e=utx_find(entries,count,utx_key(&tables,format,w,h,data,(size_t)bytes));
    unsigned reason=0;
    if(!e)reason=1;
    else if(e->width!=w||e->height!=h||e->dxt!=(format==0x31545844u?1:format==0x33545844u?3:5))reason=2;
    else if(e->levels<levels)reason=3;
    else {
        const uint8_t *raw=pack+e->raw_offset;
        if(verify_full||bytes<=768)cache_willneed(raw,(size_t)bytes);
        else {
            cache_willneed(raw,256);
            cache_willneed(raw+((size_t)bytes-256)/2,256);
            cache_willneed(raw+(size_t)bytes-256,256);
        }
        if(!cache_raw_equal(data,pack+e->raw_offset,(size_t)bytes))reason=4;
    }
    uint64_t elapsed=cache_now()-start;
    measured=measured&&getrusage(RUSAGE_SELF,&after)==0;
    pthread_mutex_lock(&stats_lock);
    ++stats.calls; ++stats.results[reason]; stats.find_ns+=elapsed;
    if(elapsed>stats.find_max_ns)stats.find_max_ns=elapsed;
    if(elapsed>8000000)++stats.slow;
    if(measured&&after.ru_majflt>=before.ru_majflt)stats.major+=after.ru_majflt-before.ru_majflt;
    cache_maybe_log(cache_now()); pthread_mutex_unlock(&stats_lock);
    return reason?NULL:e;
}
/* Recover the full source chain when streaming supplies a lower mip first.
 * Never infer a chain by reading backwards without checking mapped bounds and
 * an indexed parent whose original payload contains this exact suffix. */
const utx_entry *void_texture_cache_chain(const utx_entry *e, uint32_t w, uint32_t h,
                                         uint32_t levels, uint32_t level)
{
    if (!pack || !e || level >= levels || e->dxt != 1) return NULL;
    uint64_t prefix = 0;
    uint32_t ww = w, hh = h;
    for (uint32_t i = 0; i < level; ++i) {
        prefix += utx_level_size(0x31545844u, ww, hh);
        ww = ww > 1 ? ww / 2 : 1; hh = hh > 1 ? hh / 2 : 1;
    }
    if (ww != e->width || hh != e->height || e->raw_offset < sizeof(tvtx_header) + prefix) return NULL;
    uint64_t at = e->raw_offset - prefix, bytes = utx_level_size(0x31545844u, w, h);
    if (at > pack_size || bytes > pack_size - at) return NULL;
    const utx_entry *parent = utx_find(entries, count, utx_key(&tables, 0x31545844u, w, h, pack + at, (size_t)bytes));
    if (!parent || parent->dxt != 1 || parent->width != w || parent->height != h || parent->levels < levels ||
        parent->raw_offset != at || prefix > parent->raw_bytes || e->raw_bytes > parent->raw_bytes - prefix) return NULL;
    return parent;
}

const uint8_t *void_texture_cache_raw(const utx_entry *e) { return pack+e->raw_offset; }
const uint8_t *void_texture_cache_data(const utx_entry *e) { return pack+e->data_offset; }

/* Bytes of the pack the caller has read and copied away (a level uploaded, a lookup's comparison): their pages
 * leave the process's mapping (MADV_DONTNEED of a read-only file mapping) and stay in the page cache, from where
 * a later read maps them again.  Mapped, every level the game had loaded stayed resident: with the ASTC pack the
 * Arcadia save kept 327 MiB of the pack in the process (Lenovo TB373FU, work/ha22-perf-20261122). The range
 * goes in whole 64 KiB windows: a fault maps the page cache's pages around it too (the kernel's fault-around,
 * 64 KiB), and with page-sized releases 110 MiB of such neighbours stayed mapped. The mapping is read-only, so a
 * page read again costs only a fault. */
void void_texture_cache_done(const uint8_t *p,size_t bytes)
{
    if(!pack||!p||!bytes||p<pack||p>=pack+pack_size)return;
    const uintptr_t window=65536;
    uintptr_t start=(uintptr_t)p&~(window-1),end=((uintptr_t)p+bytes+window-1)&~(window-1);
    if(start<(uintptr_t)pack)start=(uintptr_t)pack;
    if(end>(uintptr_t)(pack+pack_size))end=(uintptr_t)(pack+pack_size);
    uintptr_t index_page=(uintptr_t)entries&~((uintptr_t)sysconf(_SC_PAGESIZE)-1);
    if(end>index_page)end=index_page;
    if(end>start)madvise((void*)start,end-start,MADV_DONTNEED);
}
