/* Classic's render-thread leaves. The offsets, calling conventions and
 * outgoing x86 register state here are specific to the BS1 executable.
 * The original symbols stay callable for unknown cases and differential QA. */
#include "host.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t ax, cx, dx, sp, kind, a, b, carry, edges;
} result;
typedef struct { uint32_t va, size; const void *value; } store;
typedef struct { unsigned checked, mismatches, refused; } tally;
static int mode = -1;
static __thread int verifying;

static int read_mode(void)
{
    const char *opt = getenv("BIOSHOCK_RHI_NATIVE"), *exec = getenv("BIOSHOCK_EXECUTION_MODE");
    if (!exec) exec = getenv("UT3_EXECUTION_MODE");
    mode = exec && !strcmp(exec, "exact") ? 0 : opt && !strcmp(opt, "0") ? 0 :
           opt && !strcmp(opt, "2") ? 2 : 1;
    void_log("[bs1-rhi] mode=%d", mode);
    return mode;
}

static inline int span(uint32_t p, uint32_t size)
{
    return p >= 0x10000 && p <= UINT32_MAX - size && !(p & 3);
}
static inline int overlap(uint32_t a, uint32_t b, uint32_t bytes)
{
    return a - b < bytes || b - a < bytes;
}
static inline void flags(result *r, uint32_t k, uint32_t a, uint32_t b)
{
    r->kind = k; r->a = a; r->b = b;
    r->carry = k == FK_CMP ? a < b : k == FK_ADD ? a + b < a : 0;
}
static inline void test(result *r, uint32_t v) { flags(r, FK_TEST, v, v); }

/* Verification executes the original once and keeps its output. The native
 * plan must have no externally visible effects until finish accepts it. */
static __attribute__((noinline)) void check(const result *r, const store *writes, unsigned n,
                                            void_fn original, tally *t, const char *name)
{
    const uint32_t saved[] = {g_ebx, g_esi, g_edi, g_ebp};
    verifying = 1;
    original();
    verifying = 0;
    const uint32_t now[] = {g_ebx, g_esi, g_edi, g_ebp};
    int bad = g_eax != r->ax || g_ecx != r->cx || g_edx != r->dx || g_esp != r->sp ||
        g_flag_k != r->kind || g_flag_a != r->a || g_flag_b != r->b || g_flag_cf != r->carry ||
        memcmp(saved, now, sizeof now);
    for (unsigned i = 0; i < n; ++i) {
        const void *got = writes[i].va ? GPTR(writes[i].va) : (void *)g_xmm;
        if (memcmp(got, writes[i].value, writes[i].size)) bad = 1;
    }
    ++t->checked;
    if (bad) ++t->mismatches;
    if (!(t->checked & (t->checked - 1)) || (bad && t->mismatches <= 4))
        void_log("[bs1-rhi] %s compared=%u mismatches=%u fallback=%u", name, t->checked, t->mismatches, t->refused);
}
static inline __attribute__((always_inline)) int finish(const result *r, const store *writes, unsigned n, void_fn original, tally *t, const char *name)
{
    if (r->edges) {
        uint32_t old = __atomic_load_n(&g_backedges, __ATOMIC_RELAXED);
        if (old >= RECOMP_YIELD_EVERY || r->edges >= RECOMP_YIELD_EVERY - old) return 0;
        if (!original && !__atomic_compare_exchange_n(&g_backedges, &old, old + r->edges,
                                                      0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return 0;
    }
    if (original) { check(r, writes, n, original, t, name); return 1; }
    /* Each call site has zero to three fixed-size stores. Keep the sizes
     * constant so the compiler emits direct loads/stores even at -O2. */
#define APPLY(i) do { \
    if (n > (i)) { \
        void *dst = writes[i].va ? GPTR(writes[i].va) : (void *)g_xmm; \
        memcpy(dst, writes[i].value, writes[i].size); \
    } \
} while (0)
    APPLY(0); APPLY(1); APPLY(2);
#undef APPLY
    g_eax = r->ax; g_ecx = r->cx; g_edx = r->dx; g_esp = r->sp;
    g_flag_k = r->kind; g_flag_a = r->a; g_flag_b = r->b; g_flag_cf = r->carry;
    return 1;
}
#define LEAF(fn) static inline __attribute__((always_inline)) int fn(void_fn original, tally *stats, const char *name)
#define RETURN_PLAN(w,n) finish(&r, (w), (n), original, stats, name)
#define WORD(addr,v) { (addr), 4, &(v) }

/* The renderer's own comparison is distinct from the MSVCR80 import.
 * The pointers stop at the differing byte and TEST uses the full positive
 * difference. Keep the same backedge count as the four-byte loop. */
LEAF(memcmp_rhi)
{
    uint32_t a = MEM32(g_esp + 4), b = MEM32(g_esp + 8), n = MEM32(g_esp + 12);
    if (n > RECOMP_YIELD_EVERY * 4u || a > UINT32_MAX - n || b > UINT32_MAX - n) return 0;
    result r = { .sp = g_esp + 4 };
    while (n >= 16 && (a & 4095) <= 4080 && (b & 4095) <= 4080 &&
           !memcmp(GPTR(a), GPTR(b), 16)) {
        a += 16; b += 16; n -= 16; r.edges += 4;
    }
    while (n >= 4 && !memcmp(GPTR(a), GPTR(b), 4)) {
        a += 4; b += 4; n -= 4; ++r.edges;
    }
    while (n && MEM8(a) == MEM8(b)) { ++a; ++b; --n; }
    r.cx = b; r.dx = a;
    uint32_t diff = n ? (uint32_t)MEM8(a) - MEM8(b) : 0;
    r.ax = (int32_t)diff < 0 ? UINT32_MAX : !!diff;
    test(&r, (int32_t)diff < 0 ? UINT32_MAX : diff);
    return RETURN_PLAN(NULL, 0);
}

/* FShaderCache-style 16-byte key. BS1 adds two halves with carry and
 * multiplies the high word by 23. Entries are six words, not BS2 records. */
LEAF(find16)
{
    const uint32_t self = g_ecx, key = MEM32(g_esp + 4);
    if (!span(self, 20) || !span(key, 16)) return 0;
    uint32_t k[4];
    memcpy(k, GPTR(key), sizeof k);
    uint32_t low = k[0] + k[2], hash = low + 23u * (k[1] + k[3] + (low < k[0]));
    uint32_t buckets = MEM32(self + 12), count = MEM32(self + 16);
    if (!count || count > 0x1000000 || !span(buckets, count * 4)) return 0;
    uint32_t i = MEM32(buckets + 4 * (hash & (count - 1)));
    result r = { .cx = self, .dx = buckets, .sp = g_esp + 8 };
    test(&r, 0);
    if (i == UINT32_MAX) return RETURN_PLAN(NULL, 0);
    uint32_t items = MEM32(self), size = MEM32(self + 4);
    if (size > 0x1000000 || !span(items, size * 24)) return 0;
    const uint32_t *rows = (const uint32_t *)GPTR(items);
    store arg[] = { WORD(g_esp + 4, items) };
    for (;;) {
        if (i >= size || r.edges >= 512) return 0;
        const uint32_t *row = rows + 6 * i;
        /* Most rejected entries already differ in word zero. Only the
         * last rejection needs to reproduce the outgoing guest registers. */
        if (__builtin_expect(row[1] == k[0], 0) && !memcmp(row + 2, k + 1, 12)) {
            r.ax = items + 24 * i + 20;
            r.cx = items;
            r.dx = k[3];
            flags(&r, FK_CMP, k[3], k[3]);
            break;
        }
        ++r.edges;
        if (row[0] == UINT32_MAX) {
            r.cx = items + 24 * i;
            for (unsigned word = 0; word < 4; ++word) {
                r.dx = row[word + 1];
                if (r.dx != k[word]) break;
            }
            break;
        }
        i = row[0];
    }
    return RETURN_PLAN(arg, 1);
}

/* The four BS1 GUID writes end in the same pair of unsigned shift helpers.
 * Do not turn either shift-by-64 into undefined C. */
enum guid_op { BITS, NUMBER, FLAG, POST5 };
static inline __attribute__((always_inline)) int pack_guid(enum guid_op op, void_fn original, tally *stats, const char *name)
{
    uint32_t self = g_ecx, block = self, width = 0, pos, value;
    if (!span(self, 24)) return 0;
    result r = { .sp = g_esp + (op == POST5 ? 20 : 12) };
    if (op == BITS) {
        value = MEM32(g_esp + 4); pos = MEM32(g_esp + 8);
    } else {
        if (op == POST5) {
            block = MEM32(g_esp + 12);
            if (!span(block, 24) || !span(self, 100) || MEM32(block)) return 0;
            uint32_t kind = MEM32(self + 8);
            uint32_t variant = MEM32(self + 28) ? kind : 0;
            value = (MEM32(self + 96) << 4) | ((kind == 3) << 3) | (variant << 1) | MEM32(self + 12);
            width = 5;
        } else if (op == FLAG) {
            if (MEM32(self)) return 0;
            width = 1; value = MEM32(g_esp + 8);
        } else {
            width = MEM32(g_esp + 8); value = MEM32(g_esp + 4);
        }
        pos = MEM32(block + 20);
        if (!width || width > 30 || value >= (1u << width) || pos > 128 - width) return 0;
        block += 4;
    }
    if (pos >= 128) return 0;
    uint64_t bits = (uint64_t)(int64_t)(int32_t)value;
    uint64_t lo = pos < 64 ? bits << pos : 0;
    uint64_t hi = pos >= 64 ? bits << (pos - 64) : pos ? bits >> (64 - pos) : 0;
    uint32_t data[5];
    memcpy(data, GPTR(block), 16);
    data[0] |= (uint32_t)lo; data[1] |= (uint32_t)(lo >> 32);
    data[2] |= (uint32_t)hi; data[3] |= (uint32_t)(hi >> 32);
    data[4] = pos + width;
    r.ax = (uint32_t)hi; r.dx = (uint32_t)(hi >> 32); r.cx = (uint32_t)(lo >> 32);
    if (op == BITS) test(&r, data[3]);
    else if (op == FLAG) { r.cx = 0; test(&r, 0); }
    else flags(&r, FK_ADD, pos, width);
    store writes[] = { { block, op == BITS ? 16 : 20, data } };
    return RETURN_PLAN(writes, 1);
}
LEAF(guid_bits)   { return pack_guid(BITS, original, stats, name); }
LEAF(guid_number) { return pack_guid(NUMBER, original, stats, name); }
LEAF(guid_flag)   { return pack_guid(FLAG, original, stats, name); }
LEAF(guid_post5)  { return pack_guid(POST5, original, stats, name); }

typedef float row4 __attribute__((vector_size(16)));
LEAF(matrix_product)
{
    uint32_t src = g_ecx, dst = MEM32(g_esp + 4), rhs = MEM32(g_esp + 8);
    if (!span(src, 64) || !span(dst, 64) || !span(rhs, 64) ||
        (dst != src && overlap(src, dst, 64))) return 0;
    float a[16];
    row4 b[4], out[4], x[8];
    memcpy(a, GPTR(src), 64);
    memcpy(b, GPTR(rhs), 64);
    /* Preserve the original SSE addition tree, including the live-out XMMs.
     * The Android build disables floating point contraction. */
    for (unsigned i = 0; i < 4; ++i) {
        x[6] = a[i*4] * b[0];
        x[1] = a[i*4+1] * b[1] + x[6];
        x[2] = a[i*4+2] * b[2];
        x[0] = (a[i*4+3] * b[3] + x[2]) + x[1];
        out[i] = x[0];
    }
    x[3] = b[1]; x[4] = b[2]; x[5] = b[3]; x[7] = (row4){ a[13], 0, 0, 0 };
    result r = { .ax = dst, .cx = src, .dx = g_edx, .sp = g_esp + 12 };
    flags(&r, FK_CMP, (g_esp - 12) & ~15u, 16);
    store writes[] = { {dst, 64, out}, {0, 128, x} };
    return RETURN_PLAN(writes, 2);
}

LEAF(matrix_copy)
{
    uint32_t self = g_ecx, a = MEM32(g_esp + 4), b = MEM32(g_esp + 8);
    if (!span(self, 0x6e4) || !span(a, 64) || !span(b, 64)) return 0;
    uint32_t block = MEM32(self + 0x6e0), first = self + 0x280;
    if (!span(block, 0x38) || overlap(first, block, 64)) return 0;
    uint32_t p = MEM32(block + 0x1c);
    if (!span(p, 128)) return 0;
    uint32_t second = p + 64;
    if (overlap(first, a, 64) || overlap(first, b, 64) || overlap(second, b, 64) ||
        overlap(first, second, 64) || overlap(second, block + 0x34, 64) ||
        overlap(second, a, 64) || overlap(block + 0x34, a, 64) || overlap(block + 0x34, b, 64)) return 0;
    uint32_t bits = (MEM32(block + 0x34) & ~2u) | 5u;
    result r = { .ax = block, .cx = bits, .dx = g_edx, .sp = g_esp + 12 };
    test(&r, bits);
    store writes[] = { {first, 64, GPTR(a)}, {second, 64, GPTR(b)}, WORD(block + 0x34, bits) };
    return RETURN_PLAN(writes, 3);
}

static inline int field_pairs(result *r, uint32_t a, uint32_t b)
{
    uint32_t count = MEM32(a + 128);
    if (count > 16) return 0;
    r->cx = a; r->ax = 0; test(r, 0);
    if (count != MEM32(b + 128)) return 1;
    r->dx = 0;
    for (; r->dx < count; ++r->dx) {
        r->cx = MEM32(a);
        if (r->cx != MEM32(b)) return 1;
        r->cx = MEM32(a + 4);
        if (r->cx != MEM32(b + 4)) return 1;
        ++r->edges; a += 8; b += 8;
    }
    r->ax = 1;
    if (count) flags(r, FK_CMP, count, count);
    return 1;
}
LEAF(compare_fields)
{
    uint32_t a = g_ecx, b = MEM32(g_esp + 4);
    result r = { .dx = g_edx, .sp = g_esp + 8 };
    if (!span(a, 132) || !span(b, 132) || !field_pairs(&r, a, b)) return 0;
    return RETURN_PLAN(NULL, 0);
}
LEAF(compare_records)
{
    uint32_t a = g_ecx, b = MEM32(g_esp + 4);
    if (!span(a, 0x844) || !span(b, 0x844)) return 0;
    uint32_t count = MEM32(a + 0x840), diff = b - a;
    if (count > 16) return 0;
    result r = { .ax = count == MEM32(b + 0x840), .cx = a, .dx = g_edx, .sp = g_esp + 8 };
    test(&r, 0);
    if (!r.ax || !count) return RETURN_PLAN(NULL, 0);
    store writes[] = { WORD(g_esp + 4, diff) };
    for (unsigned i = 0; i < count; ++i) {
        if (!field_pairs(&r, a + 132*i, b + 132*i)) return 0;
        if (!r.ax) return RETURN_PLAN(writes, 1);
        ++r.edges;
    }
    flags(&r, FK_CMP, count, count);
    return RETURN_PLAN(writes, 1);
}

/* Slots from the pinned Classic jump table at 1099FE88. Use the ordinal
 * directly to avoid a second indirect dispatch. test_bs1_rhi exercises all
 * 31 entries against the real PE table. Register order varies by slot. */
LEAF(render_state)
{
    uint32_t slot = MEM32(g_esp + 4), value = MEM32(g_esp + 8), self = g_ecx;
    if (slot > 30 || !span(self, 0x464)) return 0;
    result r = { .ax = slot, .cx = self, .dx = g_edx, .sp = g_esp + 12 };
    flags(&r, FK_CMP, slot, 30);
    unsigned shift, swapped = 0;
    uint32_t mask, dest = self + 0x39c, delta, word;
    uint64_t bits;
    switch (slot) {
    case  0: dest += 16; shift = 0; mask = 3; break;
    case  1: shift = 0; mask = 1; break;
    case  2: shift = 1; mask = 1; break;
    case  3: shift = 2; mask = 15; break;
    case 4: case 6: case 7: case 8: case 9: case 10: return RETURN_PLAN(NULL, 0);
    case  5: dest += 16; shift = 2; mask = 3; break;
    case 11: shift = 0; mask = 1; goto small;
    case 12: shift = 1; mask = 0x7e; r.dx = value; goto small;
    case 13: shift = 7; mask = 0x1f80; swapped = 1; goto small;
    case 14: shift = 13; mask = 0x2000; goto small;
    case 15: shift = 14; mask = 0xfc000; swapped = 1; goto small;
    case 16: shift = 20; mask = 0x3f00000; goto small;
    case 17: shift = 6;  mask = 1;  swapped = 1; break;
    case 18: shift = 7;  mask = 15; swapped = 1; break;
    case 19: shift = 11; mask = 15; swapped = 1; break;
    case 20: shift = 15; mask = 15; swapped = 1; break;
    case 21: shift = 19; mask = 15; swapped = 1; break;
    case 22: dest = self + 0x460; word = r.dx = value; goto write32;
    case 23: shift = 23; mask = 255; break;
    case 24: shift = 31; mask = 255; break;
    case 25: dest += 16; shift = 36; mask = 1; swapped = 1; break;
    case 26: shift = 39; mask = 1;  swapped = 1; break;
    case 27: shift = 52; mask = 15; swapped = 1; break;
    case 28: shift = 40; mask = 15; swapped = 1; break;
    case 29: shift = 48; mask = 15; swapped = 1; break;
    case 30: shift = 44; mask = 15; swapped = 1; break;
    default: return 0;
    }
    memcpy(&bits, GPTR(dest), 8);
    bits = (bits & ~((uint64_t)mask << shift)) | ((uint64_t)(value & mask) << shift);
    r.ax = swapped ? bits >> 32 : (uint32_t)bits;
    r.dx = swapped ? (uint32_t)bits : bits >> 32;
    test(&r, (uint32_t)(bits >> 32));
    store wide[] = { { dest, 8, &bits } };
    return RETURN_PLAN(wide, 1);
small:
    dest = self + 0x394;
    word = MEM32(dest);
    delta = (word ^ (value << shift)) & mask;
    word ^= delta;
    if (swapped) r.dx = delta; else r.ax = delta;
    test(&r, word);
write32:;
    store single[] = { WORD(dest, word) };
    return RETURN_PLAN(single, 1);
}

/* Keep comparison, logging and TLS entirely out of the production variant.
 * A constant NULL reference lets Clang discard scratch plans and emit the
 * stores directly. The QA variant retains the plan for the comparison. */
#define BS1_RHI(va, fn) \
    extern void sub_##va(void); \
    static __attribute__((noinline, cold)) void verify_##va(void) { \
        static tally stats; \
        if (!verifying) { \
            if (fn(sub_##va, &stats, #fn)) return; \
            ++stats.refused; \
        } \
        sub_##va(); \
    } \
    void void_bs1_wrap_##va(void) { \
        int selected = mode < 0 ? read_mode() : mode; \
        if (__builtin_expect(selected == 1, 1)) { \
            if (fn(NULL, NULL, NULL)) return; \
        } else if (selected == 2) { verify_##va(); return; } \
        sub_##va(); \
    }
#define BS1_FLASH(va, fn)
#define BS1_AUDIO(va, fn)
#include "bs1_native_leaves.h"
