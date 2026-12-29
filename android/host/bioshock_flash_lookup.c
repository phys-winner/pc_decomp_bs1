/* gameswf member lookup. 10BF9DE0 uses the same 28-byte slots as BS2
 * 10D7C850, 10BFC280 uses 52-byte slots. Both call the same reverse hash
 * and MSVCR80 string comparison. No guest state changes before commit. */
#include "host.h"
#include <stdlib.h>
#include <string.h>

extern void sub_10BF9DE0(void), sub_10BFC280(void), sub_10BF3BA0(void);
enum {
    LOWER_IAT = 0x10FCC440, LOWER = 0x1001D25F,
    COMPARE_IAT = 0x10FCC5A0, COMPARE = 0x1001578D,
    CRT_LOCALE = 0x1009406C, MAX_CHARS = 256
};
static int mode = -1;

static int flash_enabled(void)
{
    if (mode < 0) {
        const char *exact = getenv("BIOSHOCK_EXECUTION_MODE");
        if (!exact) exact = getenv("UT3_EXECUTION_MODE");
        const char *s = getenv("BIOSHOCK_FLASH_LOOKUP");
        mode = s && *s >= '0' && *s <= '2' && !s[1] ? *s - '0' : 1;
        if (exact && !strcmp(exact, "exact")) mode = 0;
        void_log("[flash] lookup mode %d (0 original, 1 native, 2 compare)", mode);
    }
    return mode && MEM32(LOWER_IAT) == LOWER && !MEM32(CRT_LOCALE);
}

/* A guest call can overwrite the area below ESP with its saved registers
 * and nested arguments. Let the original handle any aliasing with it. */
static int readable(uint32_t p, uint32_t size)
{
    return p && (p >= g_esp || (uint64_t)p + size + 64u <= g_esp) &&
           void_vm_readable(p, size);
}

/* The lifted CRT folds only A-Z when its locale flag is clear. */
static inline uint32_t lower_byte(uint32_t c)
{
    return c - 'A' <= 'Z' - 'A' ? c + 32u : c;
}

static uint32_t reverse_hash(uint32_t data, uint32_t n, uint32_t seed, uint32_t *scratch)
{
    while (n) {
        *scratch = seed * 33u;
        seed = *scratch ^ lower_byte(MEM8(data + --n));
    }
    return seed;
}

/* A pending hand-off (including one requested by the audio thread) must
 * still run at a guest back edge. Never overwrite another thread's request. */
static int finish(void_fn original, uint32_t result, uint32_t cx, uint32_t dx,
                  uint32_t pop, uint32_t test, uint32_t edges)
{
    uint32_t before = __atomic_load_n(&g_backedges, __ATOMIC_RELAXED);
    if (before >= RECOMP_YIELD_EVERY || edges >= RECOMP_YIELD_EVERY - before) return 0;
    if (mode == 2) {
        static unsigned differences, checked;
        uint32_t sp = g_esp, bp = g_ebp, bx = g_ebx, si = g_esi, di = g_edi;
        original();
        if (g_eax != result || g_ecx != cx || g_edx != dx || g_esp != sp + pop ||
            g_ebp != bp || g_ebx != bx || g_esi != si || g_edi != di ||
            g_flag_k != FK_TEST || g_flag_a != test || g_flag_b != test || g_flag_cf) {
            if (++differences <= 8)
                void_log("[flash] %s: native eax/ecx/edx %08x/%08x/%08x, original %08x/%08x/%08x",
                         pop == 4 ? "hash" : original == sub_10BF9DE0 ? "lookup28" : "lookup52",
                         result, cx, dx, g_eax, g_ecx, g_edx);
        }
        ++checked;
        if (!(checked & (checked - 1))) void_log("[flash] checked %u, differences %u", checked, differences);
        return 1; /* Always keep the lifted result in comparison mode. */
    }
    if (!__atomic_compare_exchange_n(&g_backedges, &before, before + edges, 0,
                                     __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return 0;
    g_eax = result;
    g_ecx = cx;
    g_edx = dx;
    g_flag_k = FK_TEST;
    g_flag_a = g_flag_b = test;
    g_flag_cf = 0;
    g_esp += pop;
    return 1;
}

int void_bs1_flash_hash(void)
{
    if (!flash_enabled()) return 0;
    uint32_t data = ARG(0), n = ARG(1), seed = ARG(2), cx = g_ecx;
    if (!n || n > MAX_CHARS || !readable(data, n)) return 0;
    uint32_t hash = reverse_hash(data, n, seed, &cx);
    return finish(sub_10BF3BA0, hash, cx, g_edx, 4, 0, n);
}

/* The length includes the terminating NUL. Short strings live in the
 * 16-byte object, and an FF tag selects the heap representation. */
static uint32_t string_data(uint32_t key, uint32_t *length)
{
    uint32_t data = key + 1, bytes = MEM8(key);
    if (bytes == 0xff) {
        data = MEM32(key + 12);
        bytes = MEM32(key + 4);
        if (!bytes || bytes > MAX_CHARS + 1 || !readable(data, bytes)) return 0;
    } else if (!bytes || bytes > 15) return 0;
    *length = bytes - 1;
    return MEM8(data + *length) ? 0 : data;
}

static int lookup(uint32_t stride, void_fn original)
{
    if (!flash_enabled() || MEM32(COMPARE_IAT) != COMPARE) return 0;
    uint32_t owner = g_ecx, key = ARG(0);
    if (!readable(owner, 4)) return 0;
    uint32_t base = MEM32(owner);
    if (!base || !readable(base, 8) || !readable(key, 16)) return 0;
    uint32_t count = MEM32(base), mask = MEM32(base + 4);
    if (mask < 15 || (mask & (mask + 1)) || count > mask + 1 ||
        base + 8ull + stride * (mask + 1ull) > 0x100000000ull) return 0;
    uint32_t n, text = string_data(key, &n), cx = mask;
    if (!text) return 0;
    uint32_t hash = reverse_hash(text, n, 0x1505, &cx), index = hash & mask;
    uint32_t dx = index * (stride == 28 ? 7u : 52u), edges = n;
    cx = mask;
    for (unsigned step = 0; step < 16; ++step) {
        uint32_t slot = base + 8 + stride * index;
        if (!readable(slot, stride)) return 0;
        uint32_t next = MEM32(slot), stored = MEM32(slot + 4);
        if (next == UINT32_MAX - 1 || ((stored ^ hash) & mask)) {
            if (step) return 0; /* A linked slot must belong to this chain. */
            break;
        }
        if (step >= count) return 0;
        if (stored == hash) {
            uint32_t len, other = string_data(slot + 8, &len);
            if (!other || len != n) return 0;
            /* Leave genuine hash collisions and embedded NULs to _stricmp. */
            for (uint32_t i = 0; i < n; ++i) {
                uint32_t c = MEM8(text + i);
                if (!c || lower_byte(c) != lower_byte(MEM8(other + i))) return 0;
            }
            /* _stricmp leaves ECX zero and EDX one past the key's NUL.
             * Its C-locale prologue accounts for two more back edges. */
            return finish(original, index, 0, text + n + 1, 8, 0, edges + 2 + n);
        }
        if (next == UINT32_MAX) break;
        if (next > mask || step == 15) return 0;
        index = next;
        cx = index * (stride == 28 ? 7u : 52u);
        dx = owner;
        ++edges;
    }
    return finish(original, UINT32_MAX, cx, dx, 8, UINT32_MAX, edges);
}

int void_bs1_flash_lookup28(void) { return lookup(28, sub_10BF9DE0); }
int void_bs1_flash_lookup52(void) { return lookup(52, sub_10BFC280); }
