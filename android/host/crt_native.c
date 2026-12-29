/* BioShock's pinned msvcr80 exports. Imports and direct CRT calls share the
 * same cdecl contract: result in EAX, caller pops arguments, saved registers
 * unchanged. ECX/EDX, flags and XMM scratch are caller-saved. */
#include "host.h"

enum {
    CRT_MEMCPY = 0x10014FB0u, CRT_MEMMOVE = 0x10015320u, CRT_MEMSET = 0x10014A20u,
    CRT_MEMCMP = 0x100158E6u, CRT_STRLEN = 0x100144D0u,
    CRT_LIMIT = 64u * 1024u * 1024u
};
static void_fn original_memcpy, original_memmove, original_memset, original_memcmp, original_strlen;
static int crt_mode = -1;

static __attribute__((cold, noinline)) int crt_mode_load(void)
{
    const char *mode = getenv("BIOSHOCK_EXECUTION_MODE");
    if (!mode) mode = getenv("UT3_EXECUTION_MODE");
    const char *enabled = getenv("BIOSHOCK_NATIVE_CRT");
    crt_mode = !((mode && !strcmp(mode, "exact")) || (enabled && *enabled == '0'));
    void_log("[native-crt] memcpy/memmove/memset/memcmp/strlen: mode %d", crt_mode);
    return crt_mode;
}

static inline int crt_native(void)
{
    return __builtin_expect(crt_mode >= 0, 1) ? crt_mode : crt_mode_load();
}

/* The lifted routine may push registers before reading the inputs. Keep its
 * frame and arguments out of native spans, including the read-only ones. */
static inline int crt_span(uint32_t address, uint32_t count, uint32_t stack)
{
    uint64_t end = (uint64_t)address + count;
    return !count || (end <= 0x100000000ull && (end <= stack - 64u || address >= stack + 16u));
}

static int crt_length(uint32_t address, uint32_t stack, uint32_t *result)
{
    /* A NUL in the last byte of a readable page must not require access
     * to the next page. Never let a scan wrap out of the guest window. */
    uint32_t size = 0;
    while (size < CRT_LIMIT && size <= UINT32_MAX - address) {
        uint32_t pos = address + size;
        uint32_t n = 4096u - (pos & 4095u);
        if (n > CRT_LIMIT - size) n = CRT_LIMIT - size;
        if (pos < stack - 64u && n > stack - 64u - pos) n = stack - 64u - pos;
        if (!crt_span(pos, n, stack) || !void_vm_readable(pos, n)) return 0;
        const uint8_t *start = GPTR(pos);
        const uint8_t *end = memchr(start, 0, n);
        if (end) {
            *result = size + (uint32_t)(end - start);
            return 1;
        }
        size += n;
    }
    return 0;
}

/* Return zero without changing guest state so a direct entry can continue
 * through the lifted body, or an import can call its saved original. */
static inline int crt_leaf(uint32_t va)
{
    uint32_t stack = g_esp, result;
    if (!crt_native() || stack < 64u || stack > UINT32_MAX - 16u) return 0;
    if (va == CRT_STRLEN) {
        if (!crt_length(ARG(0), stack, &result)) return 0;
    } else {
        if (va != CRT_MEMCPY && va != CRT_MEMMOVE && va != CRT_MEMSET && va != CRT_MEMCMP) return 0;
        uint32_t dst = ARG(0), src = ARG(1), count = ARG(2);
        if (count > CRT_LIMIT || !crt_span(dst, count, stack) ||
            (va != CRT_MEMSET && !crt_span(src, count, stack))) return 0;
        if (va == CRT_MEMCMP) {
            int cmp = count ? memcmp(GPTR(dst), GPTR(src), count) : 0;
            /* MSVCR80 returns exactly -1, 0 or +1, including short tails. */
            result = (uint32_t)((cmp > 0) - (cmp < 0));
        } else {
            if (count) {
                if (va == CRT_MEMSET) memset(GPTR(dst), (uint8_t)src, count);
                else memmove(GPTR(dst), GPTR(src), count); /* This memcpy accepts overlap. */
            }
            result = dst;
        }
    }
    g_eax = result;
    g_esp = stack + 4u;
    return 1;
}

int void_bs1_crt_leaf(uint32_t va) { return crt_leaf(va); }

static void crt_memcpy(void)  { if (!crt_leaf(CRT_MEMCPY))  original_memcpy(); }
static void crt_memmove(void) { if (!crt_leaf(CRT_MEMMOVE)) original_memmove(); }
static void crt_memset(void)  { if (!crt_leaf(CRT_MEMSET))  original_memset(); }
static void crt_memcmp(void)  { if (!crt_leaf(CRT_MEMCMP))  original_memcmp(); }
static void crt_strlen(void)  { if (!crt_leaf(CRT_STRLEN))  original_strlen(); }

static void crt_install(uint32_t va, void_fn wrapper, void_fn *original)
{
    void_fn fn = void_dispatch_find(va);
    if (fn == wrapper) return; /* Repeated initialization must keep the original. */
    if (!fn) {
        void_log("[native-crt] missing msvcr80 entry %08X", va);
        return;
    }
    *original = fn;
    void_dispatch_add(va, wrapper);
}

void void_crt_native_init(void)
{
    crt_install(CRT_MEMCPY, crt_memcpy, &original_memcpy);
    crt_install(CRT_MEMMOVE, crt_memmove, &original_memmove);
    crt_install(CRT_MEMSET, crt_memset, &original_memset);
    crt_install(CRT_MEMCMP, crt_memcmp, &original_memcmp);
    crt_install(CRT_STRLEN, crt_strlen, &original_strlen);
}
