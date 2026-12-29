/* Every per-site indirect-call cache (recomp_types.h) that was ever filled.
 * A site registers on its first fill; a flush clears the keys and keeps the
 * fill counts, so the list holds each site once. */
static recomp_icache_t **icache_sites;
static size_t icache_count, icache_capacity;

/* Most indirect calls need one inline target and at most one four-way line.
 * Highly polymorphic sites (including the script interpreter) use a shared
 * 128 KiB table. Multiple sites calling the same VA reuse the same entry.
 * Keep native BS1 function pointers, with no dependency on a wrapper ABI. */
#define SITE_EXT 0x80000000u
#define SITE_SHARED 0x40000000u
#define SITE_INDEX 0x3FFFFFFFu
#define SITE_EXT_SLOTS 4u
#define SITE_EXT_MAX 65536u
#define SITE_TARGET_BITS 11u         /* 2,048 lines, 8,192 targets */
#define SITE_SHARED_AFTER 64u        /* and more than one miss in 16 hits: a miss costs far more than a look into the table */
typedef struct {
    uint32_t key[SITE_EXT_SLOTS];      /* ~VA as the inline key: 0 matches no target */
    uint32_t next, misses;
    uint64_t hits;
    recomp_func_t fn[SITE_EXT_SLOTS];
} site_ext;
_Static_assert(sizeof(site_ext) == 64, "an extension is one cache line");
static site_ext *site_exts;
static _Alignas(64) site_ext site_targets[1u << SITE_TARGET_BITS];
static uint32_t site_ext_used;
static int site_cache_mode = -1;

/* The entry of `key` in a line, or -1. No branch depends on the place: that changes from call to call. */
static inline __attribute__((always_inline)) int site_find(const site_ext *x, uint32_t key)
{
    int i = x->key[1] == key ? 1 : 0;
    i = x->key[2] == key ? 2 : i;
    i = x->key[3] == key ? 3 : i;
    return __builtin_expect(x->key[i] == key, 1) ? i : -1;
}

static void site_keep(site_ext *x, uint32_t va, recomp_func_t fn)
{
    const uint32_t slot = x->next;
    x->next = (slot + 1) & (SITE_EXT_SLOTS - 1);
    x->key[slot] = ~va;
    x->fn[slot] = fn;
}

static inline site_ext *site_shared_line(uint32_t va) { return &site_targets[(va * 0x9E3779B1u) >> (32 - SITE_TARGET_BITS)]; }

static void icache_flush(void)
{
    for (size_t i = 0; i < icache_count; ++i) icache_sites[i]->key = 0;
    if (!site_ext_used) return; /* startup dispatch overrides precede any extended or shared target */
    for (uint32_t i = 0; i < site_ext_used; ++i) memset(site_exts[i].key, 0, sizeof site_exts[i].key);
    for (uint32_t i = 0; i < (1u << SITE_TARGET_BITS); ++i) memset(site_targets[i].key, 0, sizeof site_targets[i].key);
}

/* The first fill: the site joins the flush list. */
static __attribute__((noinline)) recomp_func_t site_first(recomp_icache_t *site, uint32_t va)
{
    recomp_func_t fn = void_resolve(va);
    if (icache_count == icache_capacity) {
        size_t capacity = icache_capacity ? icache_capacity * 2 : 65536;
        recomp_icache_t **grown = (recomp_icache_t **)realloc(icache_sites, capacity * sizeof *grown);
        if (!grown) return fn;                 /* uncached: still correct */
        icache_sites = grown;
        icache_capacity = capacity;
    }
    icache_sites[icache_count++] = site;
    site->fills = 1;
    site->fn = fn;
    site->key = ~va;
    return fn;
}

/* A filled single-entry site missed: refill (after a flush or with
 * the pool used up) or move the new target into an extension. */
static __attribute__((noinline)) recomp_func_t site_second(recomp_icache_t *site, uint32_t va)
{
    recomp_func_t fn = void_resolve(va);
    if (site_cache_mode < 0) {
        const char *e = getenv("BIOSHOCK_SITE_CACHE");
        site_cache_mode = !(e && *e == '0');
    }
    if (site_cache_mode && site->key && !site_exts) {
        site_exts = (site_ext *)calloc(SITE_EXT_MAX + 1u, sizeof *site_exts);
        if (!site_exts) site_cache_mode = 0;
        else site_exts = (site_ext *)(((uintptr_t)site_exts + sizeof *site_exts - 1u) & ~(uintptr_t)(sizeof *site_exts - 1u));
    }
    if (site_cache_mode && site->key && site_ext_used < SITE_EXT_MAX) {
        const uint32_t index = site_ext_used++;
        site_keep(&site_exts[index], va, fn);
        site->fills = SITE_EXT | index;
        return fn;
    }
    if (site->fills >= RECOMP_ICACHE_FILLS) return fn;
    ++site->fills;
    site->fn = fn;
    site->key = ~va;
    return fn;
}

static __attribute__((noinline)) recomp_func_t site_ext_miss(recomp_icache_t *site, site_ext *x, uint32_t va)
{
    recomp_func_t fn = void_resolve(va);
    if (!site->key) {                          /* flushed: the inline entry first */
        site->fn = fn;
        site->key = ~va;
        return fn;
    }
    ++x->misses;
    if (x->misses >= SITE_SHARED_AFTER && x->misses * 16ull > x->hits) {
        site->fills = SITE_SHARED;
        x = site_shared_line(va);
        if (site_find(x, ~va) >= 0) return fn;
    }
    site_keep(x, va, fn);
    return fn;
}

static __attribute__((noinline)) recomp_func_t site_shared_miss(recomp_icache_t *site, site_ext *x, uint32_t va)
{
    recomp_func_t fn = void_resolve(va);
    if (!site->key) {
        site->fn = fn;
        site->key = ~va;
        return fn;
    }
    site_keep(x, va, fn);
    return fn;
}

recomp_func_t void_resolve_site(recomp_icache_t *site, uint32_t va)
{
    /* Call-time diagnostics/counts and invalid targets retain the original resolver. */
    if (__builtin_expect(count_thunks != 0 || !va || va == UINT32_MAX || resolve_diagnostic_va(va), 0))
        return void_resolve(va);
    const uint32_t fills = site->fills, key = ~va;
    if (fills & SITE_EXT) {
        site_ext *x = &site_exts[fills & SITE_INDEX];
        const int i = site_find(x, key);
        if (__builtin_expect(i >= 0, 1)) { ++x->hits; return x->fn[i]; }
        return site_ext_miss(site, x, va);
    }
    if (fills & SITE_SHARED) {
        site_ext *x = site_shared_line(va);
        const int i = site_find(x, key);
        if (__builtin_expect(i >= 0, 1)) return x->fn[i];
        return site_shared_miss(site, x, va);
    }
    if (!fills) return site_first(site, va);
    return site_second(site, va);
}
