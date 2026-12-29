/* Host-side guest machine for the BS1 RHI leaves. Runtime flag helpers
 * and the render-state jump table are copied from the tested build's inputs. */
#define _CRT_SECURE_NO_WARNINGS
#define VOID_HOST_H
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flags.inc"

typedef void (*void_fn)(void);
typedef union { float f32[4]; uint32_t u32[4]; uint64_t u64[2]; } xmm_t;
typedef struct {
    uint32_t ax, cx, dx, bx, sp, bp, si, di, kind, a, b, cf, edges;
    xmm_t xmm[8];
} machine;
static machine cpu;
#define g_eax cpu.ax
#define g_ecx cpu.cx
#define g_edx cpu.dx
#define g_ebx cpu.bx
#define g_esp cpu.sp
#define g_ebp cpu.bp
#define g_esi cpu.si
#define g_edi cpu.di
#define g_flag_k cpu.kind
#define g_flag_a cpu.a
#define g_flag_b cpu.b
#define g_flag_cf cpu.cf
#define g_backedges cpu.edges
#define g_xmm cpu.xmm
enum { SELF = 0x11000, A = 0x13000, B = 0x15000, C = 0x17000, D = 0x18000,
       STACK = 0x1a000, RECOMP_YIELD_EVERY = 65536 };
static uint32_t memory[0x20000 / 4], initial[0x20000 / 4], expected[0x20000 / 4];
#define GPTR(a) ((uint8_t *)memory + ((uint32_t)(a) & 0x1ffff))
typedef uint32_t guest_word __attribute__((aligned(1), may_alias));
#define MEM32(a) (*(guest_word *)GPTR(a))
#define MEM8(a) (*GPTR(a))
#define ARG(i) MEM32(g_esp + 4 + 4 * (i))
static xmm_t xmm_ld(uint32_t addr) { xmm_t x; memcpy(&x, GPTR(addr), 16); return x; }
static void xmm_st(uint32_t addr, xmm_t x) { memcpy(GPTR(addr), &x, 16); }
static int errors;
static unsigned verified;
static void void_log(const char *fmt, ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (strstr(msg, "compared=1 ")) ++verified;
    if (strstr(msg, "mismatches=") && !strstr(msg, "mismatches=0")) {
        fprintf(stderr, "%s\n", msg);
        ++errors;
    }
}

static unsigned enters;
#define eax g_eax
#define ecx g_ecx
#define edx g_edx
#define ebx g_ebx
#define esp g_esp
#define ebp g_ebp
#define esi g_esi
#define edi g_edi
#define _xmm g_xmm
#define LO8(x) ((uint8_t)(x))
#define SET_LO8(x,y) ((x) = ((x) & ~255u) | LO8(y))
#define PUSH32(s,v) do { uint32_t pushed = (v); (s) -= 4; MEM32(s) = pushed; } while (0)
#define POP32_VAL(s) ((s) += 4, MEM32((s) - 4))
static uint64_t lift32_imul(uint32_t x, uint32_t y, int width, uint32_t *ov)
{
    int64_t product = (int64_t)(int32_t)x * (int32_t)y;
    assert(width == 32);
    *ov = product != (int32_t)product;
    return (uint64_t)product;
}
#define RECOMP_REGS_LOCALS
#define RECOMP_REGS_OUT() ((void)0)
#define RECOMP_FLAGS_OUT() (g_flag_k = _flag_k, g_flag_a = _flag_a, g_flag_b = _flag_b, g_flag_cf = _cf)
#define RECOMP_FLAGS_IN() (_flag_k = g_flag_k, _flag_a = g_flag_a, _flag_b = g_flag_b, _cf = g_flag_cf)
#define RECOMP_ENTER(va) (++enters, RECOMP_FLAGS_IN())
#define RECOMP_BACKEDGE() (++g_backedges)
#define RECOMP_CALL(fn) do { PUSH32(esp, 0xdead0000); RECOMP_FLAGS_OUT(); fn(); } while (0)
#define RECOMP_ITAIL(va) abort()
#define sub_1092AC00 abort
#define sub_10981360 abort
#define sub_10AF7F80 abort
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-label"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "lifted.inc"
#pragma GCC diagnostic pop
#undef eax
#undef ecx
#undef edx
#undef ebx
#undef esp
#undef ebp
#undef esi
#undef edi
#include "../android/host/bioshock_rhi.c"

static unsigned cases, selected_mode, native_calls;
static uint32_t seed = 833;
static uint32_t random_word(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    return seed ^= seed << 5;
}
static void reset(void)
{
    cpu = (machine){random_word(), SELF, random_word(), random_word(), STACK, random_word(),
                    random_word(), random_word(), FK_ADD, random_word(), random_word(), 1, 0};
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned j = 0; j < 4; ++j) g_xmm[i].u32[j] = random_word();
    for (unsigned i = 0; i < 32; ++i) {
        MEM32(SELF + i * 4) = random_word();
        MEM32(A + i * 4) = random_word();
        MEM32(B + i * 4) = random_word();
        MEM32(C + i * 4) = random_word();
    }
    MEM32(g_esp) = 0xdead0000;
    ARG(0) = A; ARG(1) = B; ARG(2) = C; ARG(3) = D;
}

static void compare_leaf(const char *va, void_fn lifted, void_fn wrapper, int expect_native)
{
    machine entry = cpu;
    memcpy(initial, memory, sizeof memory);
    lifted();
    machine want = cpu;
    memcpy(expected, memory, sizeof memory);
    memcpy(memory, initial, sizeof memory);
    cpu = entry;
    enters = 0;
    wrapper();
    ++cases;
    if (!enters) ++native_calls;
    if ((int)!enters != (selected_mode == 1 && expect_native)) {
        fprintf(stderr, "%s case %u: unexpected %s\n", va, cases, enters ? "fallback" : "native path");
        ++errors;
    }
    if (memcmp(&cpu, &want, sizeof cpu)) {
        static const char *names[] = {"eax","ecx","edx","ebx","esp","ebp","esi","edi","kind","a","b","cf","edges"};
        for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
            uint32_t got, value;
            memcpy(&got, (char *)&cpu + 4 * i, 4);
            memcpy(&value, (char *)&want + 4 * i, 4);
            if (got != value)
                fprintf(stderr, "%s case %u: %s %08x expected %08x\n", va, cases, names[i], got, value);
        }
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j)
                if (cpu.xmm[i].u32[j] != want.xmm[i].u32[j])
                    fprintf(stderr, "%s case %u: xmm%d[%d] %08x expected %08x\n", va, cases, i, j,
                            cpu.xmm[i].u32[j], want.xmm[i].u32[j]);
        ++errors;
    }
    /* Only the callee's discarded frame below entry ESP is scratch. */
    if (memcmp(expected, memory, entry.sp - 256) ||
        memcmp(expected + entry.sp / 4, memory + entry.sp / 4, sizeof memory - entry.sp)) {
        for (unsigned i = 0; i < sizeof memory / 4; ++i) {
            if (i * 4 >= entry.sp - 256 && i * 4 < entry.sp) continue;
            if (expected[i] != memory[i]) {
                fprintf(stderr, "%s case %u: [%x] %08x expected %08x\n", va, cases, i * 4, memory[i], expected[i]);
                break;
            }
        }
        ++errors;
    }
    if (errors > 10) exit(2);
}
#define RUN(va) compare_leaf(#va, sub_##va, void_bs1_wrap_##va, 1)
#define FALLBACK(va) compare_leaf(#va, sub_##va, void_bs1_wrap_##va, 0)

static void find_cases(void)
{
    for (unsigned i = 0; i < 64; ++i) {
        reset();
        MEM32(SELF) = C; MEM32(SELF + 4) = 5;
        MEM32(SELF + 12) = B; MEM32(SELF + 16) = 16;
        MEM32(A) = (i & 1) ? 0xfffffffeu : 7;
        MEM32(A + 8) = 15;
        uint64_t left, right;
        memcpy(&left, GPTR(A), 8); memcpy(&right, GPTR(A + 8), 8);
        uint64_t sum = left + right;
        unsigned bucket = (unsigned)(sum + 23 * (sum >> 32)) & 15;
        memset(GPTR(B), 255, 64);
        if (i % 4) MEM32(B + 4 * bucket) = 0;
        for (int j = 0; j < 5; ++j) {
            uint32_t at = C + 24 * j;
            MEM32(at) = j == 4 ? UINT32_MAX : (uint32_t)j + 1;
            memcpy(GPTR(at + 4), GPTR(A), 16);
            if (!((i % 4 == 1 && j == 0) || (i % 4 == 2 && j == 4)))
                MEM32(at + 4 + 4 * ((j + i) % 4)) ^= 1;
        }
        if (i == 63) {
            g_backedges = RECOMP_YIELD_EVERY - 1;
            FALLBACK(109AF500);
        } else RUN(109AF500);
    }
}

static void guid_cases(void)
{
    for (unsigned pos = 0; pos <= 128; ++pos) {
        reset();
        ARG(0) = random_word(); ARG(1) = pos;
        if (pos == 128) FALLBACK(10981300); else RUN(10981300);
        if (pos == 128) break;
        reset();
        unsigned width = 1 + random_word() % 30;
        if (width > 128 - pos) width = 128 - pos;
        MEM32(SELF + 20) = pos;
        ARG(0) = random_word() & ((1u << width) - 1);
        ARG(1) = width;
        RUN(109A8390);
        reset();
        MEM32(SELF) = 0;
        MEM32(SELF + 20) = pos;
        ARG(1) = pos & 1;
        RUN(10983110);
        if (pos > 123) continue;
        reset();
        MEM32(SELF + 8) = pos & 3;
        MEM32(SELF + 12) = (pos >> 2) & 1;
        MEM32(SELF + 28) = (pos >> 3) & 1;
        MEM32(SELF + 96) = (pos >> 4) & 1;
        MEM32(C) = 0;
        MEM32(C + 20) = pos;
        RUN(109B5680);
    }
}

static void state_cases(void)
{
    static const uint32_t table[] = {
#include "table.inc"
    };
    memcpy(GPTR(0x1099FE88), table, sizeof table);
    for (unsigned op = 0; op <= 32; ++op) {
        for (unsigned i = 0; i < 8; ++i) {
            reset();
            for (uint32_t j = 0x380; j < 0x3c0; j += 4) MEM32(SELF + j) = random_word();
            ARG(0) = op == 32 ? UINT32_MAX : op;
            ARG(1) = i == 0 ? 0 : i == 1 ? UINT32_MAX : random_word();
            if (op > 30) FALLBACK(1099FB30); else RUN(1099FB30);
        }
    }
}

static void matrix_cases(void)
{
    for (unsigned i = 0; i < 96; ++i) {
        reset();
        g_esp -= 4 * (i % 4);
        MEM32(g_esp) = 0xdead0000;
        for (unsigned j = 0; j < 16; ++j) {
            float left = i ? (float)(int32_t)random_word() / 1234567.0f : (float)(!(j % 5));
            float right = (float)(int32_t)random_word() / 654321.0f;
            memcpy(GPTR(SELF + 4 * j), &left, 4);
            memcpy(GPTR(B + 4 * j), &right, 4);
        }
        /* Disjoint output and both exact aliases are legal. A partial
         * overlap with the left matrix must respect guest write order. */
        ARG(0) = i % 4 == 1 ? SELF : i % 4 == 2 ? B : i % 4 == 3 ? SELF + 4 : A;
        ARG(1) = B;
        if (i % 4 == 3) FALLBACK(10981900); else RUN(10981900);
        reset();
        MEM32(SELF + 0x6e0) = C;
        MEM32(C + 0x1c) = D;
        if (i % 8 == 7) {
            ARG(0) = SELF + 0x27c;
            FALLBACK(109A5090);
        } else RUN(109A5090);
    }
}

static void comparison_cases(void)
{
    for (unsigned n = 0; n <= 16; ++n) {
        for (int change = 0; change < 4; ++change) {
            reset();
            MEM32(SELF + 0x80) = n;
            memcpy(GPTR(A), GPTR(SELF), 0x84);
            if (change == 1) MEM32(A + 0x80) ^= 1;
            if (n && change >= 2) MEM32(A + 8 * (n - 1) + 4 * (change - 2)) ^= 3;
            RUN(10979870);
            reset();
            MEM32(SELF + 0x840) = n;
            for (unsigned j = 0; j < n; ++j) MEM32(SELF + 0x84 * j + 0x80) = 4;
            memcpy(GPTR(A), GPTR(SELF), 0x844);
            if (change == 1) MEM32(A + 0x840) ^= 1;
            if (n && change >= 2) MEM32(A + 0x84 * (n - 1) + 4 * (change - 2)) ^= 3;
            RUN(109798D0);
        }
    }
}

static void byte_cases(void)
{
    static const unsigned larger[] = {127,128,255,256,1024,1025,4096};
    for (unsigned ix = 0; ix < 66 + sizeof larger / sizeof *larger; ++ix) {
        unsigned len = ix < 66 ? ix : larger[ix - 66];
        for (unsigned shift = 0; shift < 4; ++shift) {
            uint32_t left = A + shift, right = B + ((3 * shift) & 3);
            for (unsigned variant = 0; variant < (len ? 5u : 1u); ++variant) {
                reset();
                ARG(0) = left; ARG(1) = right; ARG(2) = len;
                memset(GPTR(left), 0x80, len);
                memset(GPTR(right), 0x80, len);
                unsigned common = variant == 0 ? len : variant == 1 ? 0 :
                                  variant == 2 ? len / 2 : len - 1;
                if (common < len) {
                    MEM8(left + common) = variant & 1 ? 0xff : 0;
                    MEM8(right + common) = variant & 1 ? 0 : 0xff;
                }
                RUN(1094F200);
                assert(g_eax == (variant == 0 ? 0u : variant & 1 ? 1u : UINT32_MAX));
                assert(g_ecx == right + common && g_edx == left + common && g_backedges == common / 4);
            }
        }
    }
    /* A completed dword advances the scheduler, even on the last comparison.
     * The exact boundary must let the original yield. A byte mismatch earlier
     * than that boundary must not count the unexamined tail. */
    for (unsigned variant = 0; variant < 3; ++variant) {
        reset();
        ARG(2) = 64;
        memset(GPTR(A), 7, 64);
        memset(GPTR(B), 7, 64);
        g_backedges = RECOMP_YIELD_EVERY - 16 - (variant == 0);
        if (variant == 2) MEM8(B + 63) = 1;
        if (variant == 1) FALLBACK(1094F200); else RUN(1094F200);
    }
    /* A 16-byte probe cannot run across a page boundary. Exercise each
     * pointer independently and check the last unequal byte on page two. */
    for (unsigned i = 1; i < 16; ++i) {
        reset();
        ARG(0) = A - i;
        ARG(1) = B - (16 - i);
        ARG(2) = 64;
        memset(GPTR(ARG(0)), 1, 64);
        memset(GPTR(ARG(1)), 1, 64);
        MEM8(ARG(1) + 63) = 2;
        RUN(1094F200);
    }
    reset();
    ARG(0) = ARG(1) = ARG(2) = 0;
    RUN(1094F200);
    reset();
    ARG(1) = A; ARG(2) = 64;
    RUN(1094F200);
    /* Large declared bounds, guaranteed mismatch in the first byte. */
    reset();
    MEM8(A) = 0; MEM8(B) = 255;
    ARG(2) = RECOMP_YIELD_EVERY * 4 + 1;
    FALLBACK(1094F200);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    selected_mode = (unsigned)atoi(argv[1]);
    find_cases();
    guid_cases();
    comparison_cases();
    matrix_cases();
    state_cases();
    byte_cases();
    assert(verified == (selected_mode == 2 ? 11u : 0u));
    if (errors) return 1;
    printf("PASS RHI %u cases, %u native\n", cases, native_calls);
}
