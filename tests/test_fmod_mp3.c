/* Differential test on Windows, built by test_fmod_mp3.py with the
 * generated BS1 getbits and III_dequantize_sample bodies. */
#include <assert.h>
#include <stdint.h>
static uint8_t *guest;
#define RECOMP_GENERATED_CODE
#define RECOMP_X87_WINDOW
#define VOID_GUEST_BASE ((uintptr_t)guest)
#include "recomp_types.h"
#define ARG(i) MEM32(g_esp + 4u + 4u * (uint32_t)(i))

uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_mxcsr;
uint32_t g_flag_k, g_flag_a, g_flag_b, g_flag_cf, g_cur_func, g_backedges, g_fs_base;
uint64_t g_mm[8], g_fp_round_mask = ~0ull, g_fp_store_mask = ~0ull;
double g_st_win[RECOMP_X87_SLOTS];
int64_t g_st_i64_win[RECOMP_X87_SLOTS];
int g_fp_sp = 128, g_fp_top, void_fpu_cmp = 1;
uint16_t g_fpu_cw = 0x27f, g_fpu_sw, g_fpu_tw = 0xffff;
unsigned g_fpu_top_bias;
void (*recomp_yield_hook)(void), (*recomp_spin_hook)(void);

static void void_log(const char *msg, ...) { (void)msg; }
void void_lift_trap(uint32_t address, const char *why) { fprintf(stderr, "%08X %s\n", address, why); abort(); }
void void_bioshock_audio_return(uint32_t caller, uint32_t value) { (void)caller; (void)value; }
static int void_vm_readable(uint32_t a, uint32_t n) { return a > 0 && (uint64_t)a + n <= 0x11434000u; }
static int void_vm_writable(uint32_t a, uint32_t n) { return void_vm_readable(a, n); }
static void dsp_put(uint32_t a, float v) { memcpy(GPTR(a), &v, 4); }
#include "bioshock_fmod_mp3.c"
#include "mp3_lifted.inc"

enum { LO = 0x100000, HI = 0x180000, FR = 0x100000, RS = 0x101000, BS = 0x110000, BS_N = 0x4000,
       GAIN = 0x118000, SP = 0x170000 };
#define IMG_LO 0x10900000u
#define IMG_HI 0x11434000u
#define TAB_LO 0x1130F000u
#define TAB_HI 0x1131E000u
static uint32_t XR, SCF, GR;
static uint32_t rng = 0x2c8u;
static uint32_t next(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static uint8_t *tables;

static void init_tables(const char *image) {
    FILE *f = fopen(image, "rb"); assert(f);
    assert(fread(GPTR(IMG_LO), 1, IMG_HI - IMG_LO, f) == IMG_HI - IMG_LO); fclose(f);
    /* 10E99393 (init_layer3): gainpow2, ispow, maps, mapends, limits. */
    for (int i = -256; i < 122; ++i) dsp_put(0x11310918u + (uint32_t)i * 4u, (float)pow(2.0, (i + 210) * -0.25));
    for (int i = 0; i < 8207; ++i) dsp_put(0x113115C0u + (uint32_t)i * 4u, (float)pow((double)i, 4.0 / 3.0));
    for (uint32_t j = 0, b = 0x111B1668u; j < 9; ++j, b += 288u) {
#define BAND(k) ((int32_t)MEM32(b + (k) * 4u))
#define ENTRY(n, o, w, c) do { MEM32(mp) = (n); MEM32(mp + 4) = (o); MEM32(mp + 8) = (w); MEM32(mp + 12) = (c); mp += 16; } while (0)
        uint32_t mp = 0x1131B930u + j * 152u * 4u; int i = 0;
        MEM32(0x1130FD50u + j * 12u) = mp;
        for (int cb = 0; cb < 8; ++cb) { ENTRY(BAND(23 + cb) >> 1, i, 3, cb); i += BAND(23 + cb); }
        for (int cb = 3; cb < 13; ++cb) {
            int l = BAND(59 + cb) >> 1;
            for (int w = 0; w < 3; ++w) ENTRY(l, i + w, w, cb);
            i += 6 * l;
        }
        MEM32(0x1131B838u + j * 12u) = mp;
        mp = 0x11319BF8u + j * 156u * 4u; i = 0;
        MEM32(0x1130FD54u + j * 12u) = mp;
        for (int cb = 0; cb < 13; ++cb) {
            int l = BAND(59 + cb) >> 1;
            for (int w = 0; w < 3; ++w) ENTRY(l, i + w, w, cb);
            i += 6 * l;
        }
        MEM32(0x1131B83Cu + j * 12u) = mp;
        mp = 0x1131B208u + j * 44u * 4u;
        MEM32(0x1130FD58u + j * 12u) = mp;
        for (int cb = 0; cb < 22; ++cb) { MEM32(mp) = BAND(23 + cb) >> 1; MEM32(mp + 4) = cb; mp += 8; }
        MEM32(0x1131B840u + j * 12u) = mp;
        for (int k = 0; k < 23; ++k) { int v = (BAND(k) + 7) / 18 + 1; MEM32(0x1130FDC0u + (j * 23u + k) * 4u) = v > 32 ? 32 : v; }
        for (int k = 0; k < 14; ++k) { int v = (BAND(45 + k) - 1) / 18 + 1; MEM32(0x11319620u + (j * 14u + k) * 4u) = v > 32 ? 32 : v; }
#undef ENTRY
#undef BAND
    }
    tables = malloc(TAB_HI - TAB_LO); assert(tables);
    memcpy(tables, GPTR(TAB_LO), TAB_HI - TAB_LO);
}

static unsigned trial_no;
static uint16_t test_cw;
/* One granule/channel with mpg123-like side info; edges by trial number. */
static void setup(unsigned t) {
    memset(GPTR(LO), 0x5a, HI - LO);
    unsigned d = t % 5u == 0 ? 0u : (next() & 0xf0u);
    XR = SP + 0x18u + d;                   /* caller frame: xr immediately above the args */
    SCF = XR + 0x900u + 0x10u; GR = SCF + 0x100u;
    for (uint32_t a = XR; a < XR + 0x900u; a += 4) MEM32(a) = next();
    for (unsigned i = 0; i < 64; ++i) MEM32(SCF + i * 4u) = t % 37u == 0 ? 15u : next() % 16u;
    for (uint32_t a = 0; a < BS_N; ++a)
        MEM8(BS + a) = t % 19u == 0 ? 0 : t % 23u == 0 ? 0xff : t % 29u == 0 ? (a & 1 ? 0x80 : 0x7f) : (uint8_t)next();
    unsigned sfreq = t % 9u, bt = (t / 9u) % 4u, mixed = bt == 2 && (t / 36u) % 2u;
    uint32_t b = 0x111B1668u + sfreq * 288u;
    uint32_t p23 = next() % 4096u, bv = t % 41u == 0 ? 288u : next() % 289u;
    uint32_t p2bits = t % 31u == 0 ? p23 + 1u + next() % 64u : next() % (p23 / 2u + 1u);
    uint32_t gg = 120u + next() % 136u, r1, r2;
    if (bt == 2) { r1 = 18; r2 = 288; }
    else {
        unsigned r0c = next() % 16u, r1c = next() % 8u;
        r1 = MEM32(b + (r0c + 1u) * 4u) >> 1;
        unsigned k = r0c + 1u + r1c + 1u; r2 = MEM32(b + (k > 22u ? 22u : k) * 4u) >> 1;
    }
    if (t % 43u == 0) { uint32_t x = r1; r1 = r2 + 1u; r2 = x; }    /* 10E9A59F error exit */
    for (uint32_t a = GR; a < GR + 0x68u; a += 4) MEM32(a) = next();
    MEM32(GR + 4) = p23; MEM32(GR + 8) = bv; MEM32(GR + 0x10) = bt; MEM32(GR + 0x14) = mixed;
    for (unsigned i = 0; i < 3; ++i) MEM32(GR + 0x18 + i * 4) = t % 7u == 0 ? 15u + 8u * i : next() % 32u;
    MEM32(GR + 0x44) = r1; MEM32(GR + 0x48) = r2;
    MEM32(GR + 0x4c) = next() & 1u; MEM32(GR + 0x50) = next() & 1u; MEM32(GR + 0x54) = next() & 1u;
    uint32_t pow2 = 0x11310518u + (256u - gg) * 4u;
    if (t % 17u == 0) {
        /* Gain cells with signed zeros, subnormals, Inf/NaN and huge values. */
        const uint32_t bits[] = { 0, 0x80000000u, 1, 0x80000001u, 0x7f800000u, 0xff800000u,
                                  0x7fc12345u, 0x7f812345u, 0x00800000u, 0x7f7fffffu, 0x3f800000u, 0x00400000u };
        for (unsigned i = 0; i < 256; ++i) MEM32(GAIN + i * 4u) = bits[next() % 12u];
        pow2 = GAIN;
    }
    MEM32(GR + 0x64) = pow2;
    for (unsigned i = 0; i < 3; ++i) MEM32(GR + 0x58 + i * 4) = pow2 + (next() % 8u) * 32u;
    MEM32(FR + 0xd8) = RS;
    MEM32(RS + 0x2470) = t & 7u; MEM32(RS + 0x2474) = BS + (next() % 0x1000u);
    g_esp = SP; g_ecx = FR; g_eax = 0xfeedface; g_edx = 0x12345678;
    g_ebx = 0xb1b1b1b1; g_esi = 0xb2b2b2b2; g_edi = 0xb3b3b3b3; g_ebp = 0xb4b4b4b4;
    g_flag_k = FK_NONE; g_flag_a = g_flag_b = g_flag_cf = 0;
    g_mxcsr = 0x1f80; g_fp_top = 0; g_fp_sp = 128; g_fpu_tw = 0xffff; g_fpu_top_bias = 0; g_fpu_sw = 0;
    memset(g_st_win, 0, sizeof g_st_win);
    if (t % 11u == 0) fp_push(1.25);
    g_fpu_cw = test_cw ? test_cw : t & 1u ? 0x37f : 0x27f;
    g_fpu_sw |= 0x200u; void_fpu_cmp = 0x10200;
    MEM32(SP) = 0x12345678; MEM32(SP + 4) = XR; MEM32(SP + 8) = SCF; MEM32(SP + 12) = GR;
    MEM32(SP + 16) = sfreq; MEM32(SP + 20) = p2bits;
}

typedef struct {
    uint32_t eax, k, a, b, cf, esp, ebx, esi, edi, ebp, mx;
    int cmp, fp_sp, fp_top; uint16_t cw, sw, tw; unsigned bias;
} test_exit;
static test_exit get_exit(void) {
    return (test_exit){g_eax, g_flag_k, g_flag_a, g_flag_b, g_flag_cf, g_esp, g_ebx, g_esi, g_edi, g_ebp, g_mxcsr,
                       void_fpu_cmp, g_fp_sp, g_fp_top, g_fpu_cw, g_fpu_sw, g_fpu_tw, g_fpu_top_bias};
}
static void set_exit(const test_exit *s) {
    g_eax = s->eax; g_flag_k = s->k; g_flag_a = s->a; g_flag_b = s->b; g_flag_cf = s->cf;
    g_esp = s->esp; g_ebx = s->ebx; g_esi = s->esi; g_edi = s->edi; g_ebp = s->ebp; g_mxcsr = s->mx;
    void_fpu_cmp = s->cmp; g_fp_sp = s->fp_sp; g_fp_top = s->fp_top;
    g_fpu_cw = s->cw; g_fpu_sw = s->sw; g_fpu_tw = s->tw; g_fpu_top_bias = s->bias;
}
static void check_exit(const test_exit *w, const char *path) {
    test_exit g = get_exit();
    if (g.eax != w->eax || g.k != w->k || g.a != w->a || g.b != w->b || g.cf != w->cf || g.esp != w->esp ||
        g.ebx != w->ebx || g.esi != w->esi || g.edi != w->edi || g.ebp != w->ebp || g.mx != w->mx ||
        g.cmp != w->cmp || g.fp_sp != w->fp_sp || g.fp_top != w->fp_top || g.cw != w->cw || g.sw != w->sw ||
        g.tw != w->tw || g.bias != w->bias) {
        fprintf(stderr, "exit %s trial=%u eax=%08X/%08X flags=%u,%08X,%08X,%u/%u,%08X,%08X,%u esp=%08X/%08X sw=%X/%X cmp=%X/%X sp=%d/%d\n",
                path, trial_no, g.eax, w->eax, g.k, g.a, g.b, g.cf, w->k, w->a, w->b, w->cf, g.esp, w->esp,
                g.sw, w->sw, g.cmp, w->cmp, g.fp_sp, w->fp_sp);
        exit(7);
    }
}
/* Everything but the dead callee frame [SP-0x1000, SP+0x18) must match. */
static unsigned compare(const uint8_t *expected, const char *path) {
    unsigned differences = 0;
    for (uint32_t a = LO; a < HI; a += 4) {
        if (a >= SP - 0x1000u && a < SP + 0x18u) continue;
        uint32_t w; memcpy(&w, expected + a - LO, 4);
        if (w != MEM32(a)) {
            if (differences < 20) fprintf(stderr, "%s trial=%u at=%08X lifted=%08X native=%08X\n", path, trial_no, a, w, MEM32(a));
            ++differences;
        }
    }
    if (memcmp(tables, GPTR(TAB_LO), TAB_HI - TAB_LO)) { fprintf(stderr, "%s trial=%u: image tables changed\n", path, trial_no); ++differences; }
    return differences;
}

static void expect_fallback(void) {
    uint8_t *before = malloc(HI - LO); assert(before);
    memcpy(before, GPTR(LO), HI - LO);
    test_exit start = get_exit();
    assert(!void_bs1_fmod_mp3());
    check_exit(&start, "guard");
    assert(!memcmp(before, GPTR(LO), HI - LO));
    free(before);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    guest = calloc(1, IMG_HI); assert(guest);
    init_tables(argv[1]);
    uint8_t *before = malloc(HI - LO), *expected = malloc(HI - LO); assert(before && expected);
    unsigned accepted = 0, success = 0, error = 0, blocks[4] = {0};
    for (trial_no = 0; trial_no < 512u; ++trial_no) {
        setup(trial_no);
        memcpy(before, GPTR(LO), HI - LO);
        test_exit start = get_exit();
        sub_10E9A54A();
        test_exit want = get_exit();
        assert(want.esp == SP + 24u);
        memcpy(expected, GPTR(LO), HI - LO);
        for (mp3_mode = 1; mp3_mode <= 2; ++mp3_mode) {
            memcpy(GPTR(LO), before, HI - LO);
            set_exit(&start); g_ecx = FR; g_edx = 0x12345678;
            if (!void_bs1_fmod_mp3()) {
                check_exit(&start, "fallback");
                assert(!memcmp(before, GPTR(LO), HI - LO));
                continue;
            }
            if (mp3_mode == 1) {
                ++accepted; ++blocks[MEM32(GR + 0x10) & 3u];
                if (want.eax) ++error; else ++success;
            }
            if (compare(expected, "native")) return 5;
            check_exit(&want, "native");
            if (trial_no % 11u == 0) assert(g_st[0] == 1.25);
        }
    }
    assert(accepted > 400 && success && error && blocks[0] && blocks[2]);
    assert(mp3_verified == accepted && mp3_differences == 0);
    mp3_mode = 0; setup(3); expect_fallback();
    mp3_mode = 1;
    setup(3); g_esp = 0; expect_fallback();
    setup(3); MEM32(SP + 16) = 9; expect_fallback();
    setup(3); MEM32(SP + 4) = SP - 4; expect_fallback();
    setup(3); MEM32(SP + 4) = XR + 2; expect_fallback();
    setup(3); MEM32(SP + 8) = XR; expect_fallback();
    setup(3); MEM32(RS + 0x2470) = 8; expect_fallback();
    setup(3); MEM32(RS + 0x2474) = UINT32_MAX - 1; expect_fallback();
    setup(3); MEM32(RS + 0x2474) = IMG_HI; expect_fallback();
    setup(3); MEM32(GR + 8) = 289; expect_fallback();
    setup(3); g_fpu_tw = 0; expect_fallback();
    printf("PASS FMOD MP3: native=%u verified=%u success=%u error=%u guards=11\n", accepted, mp3_verified, success, error);
    return 0;
}
