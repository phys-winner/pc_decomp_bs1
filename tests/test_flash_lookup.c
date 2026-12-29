/* Only the integer guest operations used by these seven lifted bodies.
 * The fixed image addresses occupy the upper part of this test window. */
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VOID_HOST_H
typedef void (*void_fn)(void);
typedef struct {
    uint32_t ax, cx, dx, bx, sp, bp, si, di, kind, a, b, cf, edges;
} registers;
static registers r;
#define g_eax r.ax
#define g_ecx r.cx
#define g_edx r.dx
#define g_ebx r.bx
#define g_esp r.sp
#define g_ebp r.bp
#define g_esi r.si
#define g_edi r.di
#define g_flag_k r.kind
#define g_flag_a r.a
#define g_flag_b r.b
#define g_flag_cf r.cf
#define g_backedges r.edges
enum { FK_NONE, FK_ADD, FK_TEST, FK_CMP, FK_INC, FK_EFLAGS, CC_S, RECOMP_YIELD_EVERY = 65536 };
static uint32_t memory[0x200000 / 4];
#define GPTR(a) ((uint8_t *)memory + ((uint32_t)(a) & 0x1fffff))
#define MEM32(a) (*(uint32_t *)GPTR(a))
#define MEM8(a) (*GPTR(a))
#define ARG(i) MEM32(g_esp + 4 + 4 * (i))
static int void_vm_readable(uint32_t p, uint32_t size) { return p >= 4096 && (uint64_t)p + size <= 0x80000; }
static uint64_t void_perf_now_ns(void) { return 0; }
static unsigned mismatches;
static void void_log(const char *fmt, ...)
{
    if (strstr(fmt, "native eax") || strstr(fmt, "scan %d")) ++mismatches;
}
#include "../android/host/bioshock_flash_lookup.c"
#define mode atlas_setting
#include "../android/host/bioshock_flash_lookup_atlas.c"
#undef mode

#define eax g_eax
#define ecx g_ecx
#define edx g_edx
#define ebx g_ebx
#define esp g_esp
#define ebp g_ebp
#define esi g_esi
#define edi g_edi
#define LO8(x) ((uint8_t)(x))
#define SET_LO8(x,y) ((x) = ((x) & ~255u) | LO8(y))
#define PUSH32(s,v) do { uint32_t temp = (v); (s) -= 4; MEM32(s) = temp; } while (0)
#define POP32_VAL(s) ((s) += 4, MEM32((s) - 4))
#define CMP_A(a,b) ((a) > (b))
#define CMP_B(a,b) ((a) < (b))
#define CMP_EQ(a,b) ((a) == (b))
#define CMP_NE(a,b) ((a) != (b))
#define CMP_G(a,b) ((int32_t)(a) > (int32_t)(b))
#define CMP_GE(a,b) ((int32_t)(a) >= (int32_t)(b))
#define CMP_LE(a,b) ((int32_t)(a) <= (int32_t)(b))
#define TEST_Z(a,b) (((a) & (b)) == 0)
#define FK_NARROW(k,w) (k)
#define recomp_flags_pack(v,cf,a,b) (v)
#define recomp_cond(k,a,b,cc) (assert((k) == FK_ADD && (cc) == CC_S), (int32_t)((a) + (b)) < 0)
#define lift32_imul(x,y,w,ov) (*(ov) = 0, (x) * (y))
#define RECOMP_REGS_LOCALS
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_FLAGS_OUT() (g_flag_k = _flag_k, g_flag_a = _flag_a, g_flag_b = _flag_b, g_flag_cf = _cf)
#define RECOMP_FLAGS_IN() (_flag_k = g_flag_k, _flag_a = g_flag_a, _flag_b = g_flag_b, _cf = g_flag_cf)
#define RECOMP_ENTER(va) RECOMP_FLAGS_IN()
#define RECOMP_BACKEDGE() (++g_backedges)
#define RECOMP_CALL(fn) do { PUSH32(esp, 0xdead0000); RECOMP_FLAGS_OUT(); fn(); } while (0)
#define RECOMP_ICALL(va) do { assert((va) == LOWER); RECOMP_CALL(sub_1001D25F); } while (0)
#define RECOMP_ITAIL(va) do { assert((va) == COMPARE); RECOMP_FLAGS_OUT(); sub_1001578D(); } while (0)
#define sub_1000434C abort
#define sub_10008A70 abort
#define sub_100156BA abort
#define sub_1001D148 abort
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-label"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "lifted.inc"
#pragma GCC diagnostic pop

enum { OWNER = 0x2000, TABLE = 0x3000, KEY = 0x4000, DATA = 0x5000, OTHER = 0x6000,
       RECT = 0x7000, CS = 0x10000, PS = 0x40000, STACK = 0x70000 };
static uint32_t rng = 583;
static uint32_t next(void) { return (rng = rng * 1664525u + 1013904223u); }
static void reset(void)
{
    r = (registers){next(), OWNER, next(), next(), STACK, next(), next(), next(), FK_ADD, next(), next(), 1, 0};
    MEM32(LOWER_IAT) = LOWER;
    MEM32(COMPARE_IAT) = COMPARE;
    MEM32(CRT_LOCALE) = 0;
    MEM32(OWNER) = TABLE;
    MEM32(TABLE) = 2;
    MEM32(TABLE + 4) = 15;
    ARG(0) = KEY;
}

static void differential(void_fn original, int (*native)(void))
{
    registers initial = r;
    original();
    registers expected = r;
    r = initial;
    assert(native());
    assert(!memcmp(&r, &expected, sizeof r));
}

static void string_at(uint32_t key, uint32_t heap, unsigned n, int uppercase)
{
    uint32_t data = key + 1;
    if (n >= 15) {
        MEM8(key) = 255;
        MEM32(key + 4) = n + 1;
        data = MEM32(key + 12) = heap;
    } else MEM8(key) = (uint8_t)(n + 1);
    for (unsigned i = 0; i < n; ++i) MEM8(data + i) = (uint8_t)((uppercase ? 'A' : 'a') + i % 26);
    MEM8(data + n) = 0;
}

static uint32_t prepare(unsigned stride, unsigned n, int linked)
{
    reset();
    string_at(KEY, DATA, n, 0);
    registers saved = r;
    ARG(0) = n >= 15 ? DATA : KEY + 1;
    ARG(1) = n;
    ARG(2) = 0x1505;
    sub_10BF3BA0();
    uint32_t hash = g_eax, home = hash & 15, slot = TABLE + 8 + home * stride;
    r = saved;
    ARG(0) = KEY;
    if (linked) {
        uint32_t other = (home + 1) & 15;
        MEM32(slot) = other;
        MEM32(slot + 4) = hash ^ 0x10;
        slot = TABLE + 8 + other * stride;
    }
    MEM32(slot) = UINT32_MAX;
    MEM32(slot + 4) = hash;
    string_at(slot + 8, OTHER, n, 1);
    return slot;
}

static void lookup_test(void)
{
    for (unsigned n = 1; n <= 256; ++n) {
        reset();
        ARG(0) = DATA;
        ARG(1) = n;
        ARG(2) = next();
        for (unsigned i = 0; i < n; ++i) MEM8(DATA + i) = (uint8_t)next();
        differential(sub_10BF3BA0, void_bs1_flash_hash);
    }
    for (unsigned stride = 28; stride <= 52; stride += 24) {
        void_fn orig = stride == 28 ? sub_10BF9DE0 : sub_10BFC280;
        int (*native)(void) = stride == 28 ? void_bs1_flash_lookup28 : void_bs1_flash_lookup52;
        for (unsigned n = 0; n <= 256; ++n) {
            for (int link = 0; link < 2; ++link) {
                uint32_t slot = prepare(stride, n, link);
                registers start = r;
                differential(orig, native);
                r = start;
                MEM32(slot + 4) ^= 0x20;
                differential(orig, native);
                if (!link) {
                    r = start;
                    MEM32(slot + 4) ^= 1;
                    differential(orig, native);
                    r = start;
                    MEM32(slot) = UINT32_MAX - 1;
                    differential(orig, native);
                }
            }
        }
    }
}

static void reject(int (*native)(void))
{
    registers start = r;
    assert(!native() && !memcmp(&start, &r, sizeof r));
}

static void fallback_test(void)
{
    uint32_t slot = prepare(28, 4, 0);
    MEM32(CRT_LOCALE) = 1;
    reject(void_bs1_flash_lookup28);
    MEM32(CRT_LOCALE) = 0;
    MEM32(LOWER_IAT) = 0;
    reject(void_bs1_flash_hash);
    MEM32(LOWER_IAT) = LOWER;
    MEM32(COMPARE_IAT) = 0;
    reject(void_bs1_flash_lookup28);
    MEM32(COMPARE_IAT) = COMPARE;
    g_backedges = RECOMP_YIELD_EVERY - 3;
    reject(void_bs1_flash_lookup28);
    g_backedges = 0;
    MEM8(slot + 9) = 'z';
    reject(void_bs1_flash_lookup28);
    MEM32(slot + 4) ^= 0x10;
    MEM32(slot) = (slot - TABLE - 8) / 28;
    reject(void_bs1_flash_lookup28);
    MEM32(slot) = 16;
    reject(void_bs1_flash_lookup28);
    MEM32(TABLE + 4) = 16;
    reject(void_bs1_flash_lookup28);
    MEM32(OWNER) = 0xfffffff0;
    reject(void_bs1_flash_lookup28);
    slot = prepare(52, 18, 1);
    MEM32(slot) = UINT32_MAX - 1;
    reject(void_bs1_flash_lookup52);
    MEM32(KEY + 12) = STACK - 32;
    reject(void_bs1_flash_lookup52);
    ARG(0) = DATA; ARG(1) = 257;
    reject(void_bs1_flash_hash);
    ARG(1) = 4; ARG(0) = 0xfffffffe;
    reject(void_bs1_flash_hash);
}

static void atlas_test(int compare)
{
    reset();
    MEM32(COVERED) = CS;
    MEM32(POINTS) = PS;
    rect_t *c = (rect_t *)GPTR(CS);
    point_t *p = (point_t *)GPTR(PS);
    unsigned pn = MEM32(POINTS + 4) = 96;
    for (unsigned i = 0; i < pn; ++i) {
        p[i][0] = next() % 513;
        p[i][1] = next() % 513;
    }
    p[0][0] = p[0][1] = 512;
    p[1][0] = p[1][1] = 0;
    for (unsigned i = 0; i < 80; ++i) {
        int x = next() % 460, y = next() % 460;
        c[i][0] = x; c[i][1] = x + 52; c[i][2] = y; c[i][3] = y + 52;
    }
    for (unsigned round = 0; round < 90; ++round) {
        MEM32(COVERED + 4) = round < 80 ? round : 30;
        if (round >= 80) {
            c[0][0] = c[0][2] = 0;
            c[0][1] = c[0][3] = (round & 1) ? 512 : 1;
            p[3][0] = next() % 512;
        }
        for (int t = 0; t < 16; ++t) {
            unsigned w = t == 0 ? 512 : 1 + next() % 138;
            unsigned h = t == 0 ? 512 : 1 + next() % 109;
            unsigned expected = 0;
            for (; expected < pn; ++expected) {
                MEM32(RECT) = p[expected][0]; MEM32(RECT + 4) = p[expected][0] + w;
                MEM32(RECT + 8) = p[expected][1]; MEM32(RECT + 12) = p[expected][1] + h;
                g_esp = STACK; ARG(0) = RECT;
                sub_10C18020();
                if (g_eax & 255) break;
            }
            registers before = r;
            unsigned got = void_bs1_atlas_start(w, h);
            assert(!memcmp(&r, &before, sizeof r));
            assert(got == (compare ? 0 : expected < pn ? expected : pn - 1));
        }
    }
    assert(!fallback && !differences);
    p[0][0] = -1;
    assert(!void_bs1_atlas_start(1, 1));
    p[0][0] = 0;
    c[0][1] = c[0][0];
    assert(!void_bs1_atlas_start(1, 1));
    MEM32(POINTS) = 0xfffffff0u;
    assert(!void_bs1_atlas_start(1, 1));
    assert(fallback == 3);
    void_bs1_atlas_done();
    void_bs1_atlas_done();
    assert(!atlas);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "lookup")) lookup_test();
    else if (!strcmp(argv[1], "atlas")) atlas_test(0);
    else if (!strcmp(argv[1], "compare")) { lookup_test(); atlas_test(1); }
    else if (!strcmp(argv[1], "fallback")) fallback_test();
    else {
        prepare(52, 6, 0);
        reject(void_bs1_flash_lookup52);
        assert(!void_bs1_atlas_start(1, 1) && !atlas && !searches);
    }
    assert(!mismatches);
    printf("PASS %s\n", argv[1]);
}
