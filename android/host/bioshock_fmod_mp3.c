#include "host.h"

/* BioShock 1 FMOD Layer III. The BS2 10FED2C8 port has the same block
 * structure, but the frame, bit reader and every table moved. BS1's eight
 * refill loops use unsigned jb/jae. BIOSHOCK_FMOD_NATIVE selects the lifted
 * body (0), native execution (1, default), or comparison with the lift (2). */
extern void sub_10E9A54A(void);

static int mp3_mode = -1;
static _Thread_local int mp3_inner;
static unsigned mp3_verified, mp3_differences;

static int mp3_enabled(void)
{
    if (__builtin_expect(mp3_mode < 0, 0)) {
        const char *exact = getenv("BIOSHOCK_EXECUTION_MODE");
        if (!exact) exact = getenv("UT3_EXECUTION_MODE");
        const char *mode = getenv("BIOSHOCK_FMOD_NATIVE");
        mp3_mode = exact && !strcmp(exact, "exact") ? 0 : mode && *mode ? atoi(mode) : 1;
        void_log("[native-mp3] 10E9A54A mode %d", mp3_mode);
    }
    return mp3_mode == 1 || mp3_mode == 2;
}

enum { DSP_OK, DSP_RANGE };
static float dsp_f(uint32_t a) { float v; memcpy(&v, GPTR(a), 4); return v; }
static int dsp_apart(uint64_t a, uint64_t n, uint64_t b, uint64_t m)
{ return !n || !m || a + n <= b || b + m <= a; }
static int dsp_x87_slots(unsigned count)
{
    if (!count) return 1;
    if (g_fp_sp < 8 + (int)count || g_fp_sp > RECOMP_X87_SLOTS - 9) return 0;
    unsigned top = lift32_top();
    for (unsigned j = 1; j <= count; ++j)
        if (((g_fpu_tw >> (2u * ((top - j) & 7u))) & 3u) != 3u) return 0;
    return 1;
}

/* 10E9A54A: FMOD's mpg123-derived Layer III III_dequantize_sample(fr=ECX,
 * xr, scf, gr_info, sfreq, part2bits), ret 0x14. Huffman-decodes one
 * granule/channel into xr[576] and dequantizes ispow[x]*gain. Integer bit
 * reader; every float is (float)((double)ispow * (double)gain), exact in
 * double, so its single rounding equals the lift under any control word.
 * The lift keeps x87 in locals (bounded) or pushes/pops two balanced slots
 * (raw); its FLDZ clears C1 in status and tagged comparator on every path
 * except the early region1>region2 exit. Native runs on locals
 * and a private xr copy, then commits. Any xr write outside [xr, xr+0x900),
 * map/table walk leaving the PE image, max[lwin] with lwin > 3, or read that
 * could observe the lift's own writes (xr, bit-reader cells, its stack
 * frame) abandons the attempt before any guest mutation. */
#define MP3_IMG_LO 0x10900000u
#define MP3_IMG_HI 0x11434000u
#define MP3_ISPOW 0x113115C0u
typedef struct {
    uint32_t esp, fr, R, xr, scf, gr, sfreq, p2bits;
    uint32_t wp, bi, eax, k, a, b, cf, grv[5], grmask, dirty, fp;
    uint32_t buf[0x240];
} mp3_job;
static int mp3_img(uint32_t a, uint32_t n) { return a >= MP3_IMG_LO && (uint64_t)a + n <= MP3_IMG_HI; }
/* 1 when [a,a+n) could observe a write of the lifted body. */
static int mp3_hit(const mp3_job *j, uint32_t a, uint32_t n)
{
    return !dsp_apart(a, n, j->xr, 0x900u) || !dsp_apart(a, n, j->R + 0x2470u, 8u) ||
           !dsp_apart(a, n, j->esp - 0x100u, 0x118u);
}
static inline uint32_t mp3_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline uint32_t mp3_mul(uint32_t idx, uint32_t mask, float v)
{
    double s = (double)dsp_f(MP3_ISPOW + idx * 4u);
    if ((int32_t)mask < 0) s = -s;
    return mp3_bits((float)(s * (double)v));
}
/* The bit reader advances sequentially. Validate the first page once, then
 * check the next one only when a refill crosses a guest page boundary. */
#define MP3_REFILL() do { if (num < 24u) { \
        p2r += (uint32_t)-8 - (((23u - num) >> 3) << 3); \
        do { if (wp >= page_end) { \
                if (wp > UINT32_MAX - 4096u || !void_vm_readable(wp, 1u)) return DSP_RANGE; \
                page_end = wp + 4096u; \
             } \
             mask |= (uint32_t)MEM8(wp) << ((24u - num) & 31u); ++wp; num += 8u; \
        } while (num < 24u); \
    } } while (0)
#define MP3_WALK(tp, y) do { for (;;) { if (!mp3_img(tp, 2u)) return DSP_RANGE; y = (int32_t)(int16_t)MEM16(tp); if (y >= 0) break; \
        tp += 2u; if ((int32_t)mask < 0) tp += (uint32_t)(-y) * 2u; --num; mask <<= 1; } } while (0)
#define MP3_PUT(u) do { uint32_t o_ = xrpnt - j->xr; if (o_ >= 0x900u) return DSP_RANGE; \
        j->buf[o_ >> 2] = (u); } while (0)
/* Escape: value = 15 + linbits field; the sign bit is consumed with it. */
#define MP3_ESC(e) do { MP3_REFILL(); e = (mask >> ((32u - lin) & 31u)) + 15u; \
        num += (uint32_t)-1 - lin; mask <<= lin & 31u; \
        if (!mp3_img(MP3_ISPOW + e * 4u, 4u)) return DSP_RANGE; } while (0)
#define MP3_GAIN(addr) do { uint32_t g_ = (addr); \
        if (mp3_hit(j, g_, 4u) || !void_vm_readable(g_, 4u)) return DSP_RANGE; \
        v = dsp_f(g_); if (!isfinite(v)) return DSP_RANGE; } while (0)
#define MP3_SCF(out) do { if (mp3_hit(j, scf, 4u) || !void_vm_readable(scf, 4u)) return DSP_RANGE; \
        out = MEM32(scf); scf += 4u; } while (0)

static unsigned mp3_run(mp3_job *j)
{
    const uint32_t gr = j->gr, xr = j->xr, sf = j->sfreq;
    const uint32_t shift = (MEM32(gr + 0x50u) + 1u) & 31u;
    uint32_t wp = MEM32(j->R + 0x2474u), bi = MEM32(j->R + 0x2470u);
    uint32_t num = (0u - bi) & 7u, mask = 0, lo = wp, hi = wp;
    if (wp > UINT32_MAX - 4096u || !void_vm_readable(wp, num ? 3u : 1u)) return DSP_RANGE;
    uint32_t page_end = (wp | 4095u) + 1u;
    if (num) { /* getbits(num), 10E98078 */
        uint32_t r = (uint32_t)MEM8(wp) << 16 | (uint32_t)MEM8(wp + 1u) << 8 | MEM8(wp + 2u);
        r <<= bi & 31u; hi = wp + 3u;
        bi += num; wp += (uint32_t)((int32_t)bi >> 3); bi &= 7u;
        mask = ((r & 0xffffffu) >> ((24u - num) & 31u)) << ((32u - num) & 31u);
    }
    uint32_t p2r = MEM32(gr + 4u) - j->p2bits - num, xrpnt = xr, scf = j->scf;
    uint32_t bv = MEM32(gr + 8u), r1 = MEM32(gr + 0x44u), r2 = MEM32(gr + 0x48u);
    j->dirty = 0; j->grmask = 0; j->fp = 0;
    if ((int32_t)r1 > (int32_t)r2) { /* 10E9A59F, before FLDZ */
        j->eax = 0x13u; j->k = FK_CMP; j->a = r1; j->b = r2; j->cf = r1 < r2;
        goto bits;
    }
    uint32_t l[3], l3 = (uint32_t)((int32_t)(0x120u - bv) >> 1);
    if ((int32_t)bv <= (int32_t)r1) { l[0] = bv; l[1] = 0; l[2] = 0; }
    else if ((int32_t)bv <= (int32_t)r2) { l[0] = r1; l[1] = bv - r1; l[2] = 0; }
    else { l[0] = r1; l[1] = r2 - r1; l[2] = bv - r2; }
    for (unsigned i = 0; i < 3; ++i) if ((int32_t)l[i] < 0) l[i] = 0;
    uint32_t mc = 0, cb = 0, m, idx, tp, lin, e;
    int32_t y, x;
    float v = 0.0f;
    j->dirty = 1; j->fp = 1;
    if (MEM32(gr + 0x10u) == 2u) {
        /* Short/mixed: map entries {count, offset, window, band}. */
        uint32_t lwin = 3, step = 0, me;
        int32_t mx[4];
        memcpy(j->buf, GPTR(xr), 0x900u);
        if (MEM32(gr + 0x14u)) {
            mx[3] = -1; mx[0] = mx[1] = mx[2] = 2;
            m = MEM32(0x1130FD50u + sf * 12u); me = MEM32(0x1131B838u + sf * 12u);
        } else {
            mx[0] = mx[1] = mx[2] = mx[3] = -1;
            m = MEM32(0x1130FD54u + sf * 12u); me = MEM32(0x1131B83Cu + sf * 12u);
        }
#define MP3_SFETCH() do { if (!mp3_img(m, 16u)) return DSP_RANGE; \
        mc = MEM32(m); xrpnt = xr + MEM32(m + 4u) * 4u; lwin = MEM32(m + 8u); cb = MEM32(m + 12u); m += 16u; \
        if (lwin > 3u) return DSP_RANGE; \
        MP3_SCF(idx); idx <<= shift; \
        if (lwin == 3u) { step = 1; MP3_GAIN(MEM32(gr + 0x64u) + idx * 4u); } \
        else { step = 3; MP3_GAIN(MEM32(gr + lwin * 4u + 0x58u) + idx * 4u); } } while (0)
        for (unsigned i = 0; i < 2; ++i) {
            uint32_t lp = l[i], h = 0x111B3690u + MEM32(gr + 0x18u + i * 4u) * 8u;
            if (!lp) continue;
            if (!mp3_img(h, 8u) || !mp3_img(MEM32(h + 4u), 2u)) return DSP_RANGE;
            lin = MEM32(h);
            do {
                if (!mc) MP3_SFETCH();
                tp = MEM32(h + 4u);
                MP3_REFILL();
                MP3_WALK(tp, y);
                x = y >> 4; y &= 15;
                if (x == 15 && lin) {
                    mx[lwin] = (int32_t)cb; MP3_ESC(e);
                    MP3_PUT(mp3_mul(e, mask, v)); mask <<= 1;
                } else if (x) {
                    mx[lwin] = (int32_t)cb; MP3_PUT(mp3_mul((uint32_t)x, mask, v)); --num; mask <<= 1;
                } else MP3_PUT(0u);
                xrpnt += step * 4u;
                if (y == 15 && lin) {
                    mx[lwin] = (int32_t)cb; MP3_ESC(e);
                    MP3_PUT(mp3_mul(e, mask, v)); mask <<= 1;
                } else if (y) {
                    mx[lwin] = (int32_t)cb; MP3_PUT(mp3_mul((uint32_t)y, mask, v)); --num; mask <<= 1;
                } else MP3_PUT(0u);
                xrpnt += step * 4u;
                --mc;
            } while (--lp);
        }
        if (l3 && (int32_t)(p2r + num) > 0) {
            uint32_t hc = 0x111B3794u + MEM32(gr + 0x54u) * 8u;
            if (!mp3_img(hc, 4u) || !mp3_img(MEM32(hc), 2u)) return DSP_RANGE;
            do {
                if (xrpnt >= xr + 0x914u) { /* 10E9AABC */
                    j->eax = 0x13u; j->k = FK_CMP; j->a = xrpnt; j->b = xr + 0x914u; j->cf = 0;
                    goto bits;
                }
                tp = MEM32(hc);
                MP3_REFILL();
                MP3_WALK(tp, y);
                int32_t rem = (int32_t)(num + p2r);
                if (rem <= 0) { num = 0u - p2r; break; }
                for (unsigned i = 0; i < 4; ++i) {
                    if (!(i & 1u)) { if (!mc) MP3_SFETCH(); --mc; }
                    if (y & (8 >> i)) {
                        mx[lwin] = (int32_t)cb;
                        if (rem <= 0) break;
                        MP3_PUT(mp3_bits((int32_t)mask < 0 ? (float)-(double)v : v));
                        --num; --rem; mask <<= 1;
                    } else MP3_PUT(0u);
                    xrpnt += step * 4u;
                }
            } while (--l3 && (int32_t)(p2r + num) > 0);
        }
#undef MP3_SFETCH
        if ((int32_t)lwin < 3) for (;;) { /* zero the remaining short-window lines */
            for (; (int32_t)mc > 0; --mc) { MP3_PUT(0u); xrpnt += 12u; MP3_PUT(0u); xrpnt += 12u; }
            if (m >= me) break;
            if (!mp3_img(m, 12u)) return DSP_RANGE;
            mc = MEM32(m); xrpnt = xr + MEM32(m + 4u) * 4u;
            if (!MEM32(m + 8u)) break;
            m += 16u;
        }
        for (unsigned i = 0; i < 4; ++i) j->grv[i] = (uint32_t)mx[i] + 1u;
        int32_t all = mx[0] > mx[1] ? mx[0] : mx[1];
        all = all > mx[2] ? all : mx[2];
        uint32_t limit = (uint32_t)all + 1u ? 0x11319620u + (sf * 14u + (uint32_t)all + 1u) * 4u
                                 : 0x1130FDC4u + (sf * 23u + (uint32_t)mx[3]) * 4u;
        if (!mp3_img(limit, 4u)) return DSP_RANGE;
        j->grv[4] = MEM32(limit); j->grmask = 0x1fu;
    } else {
        /* Long: map entries {count, band}; band 21 has zero gain. */
        uint32_t pretab = MEM32(gr + 0x4cu) ? 0x111B37A0u : 0x1131CED8u;
        int32_t mxl = -1;
        m = MEM32(0x1130FD58u + sf * 12u);
#define MP3_LFETCH() do { if (!mp3_img(m, 8u)) return DSP_RANGE; \
        mc = MEM32(m); cb = MEM32(m + 4u); m += 8u; \
        if (cb == 21u) v = 0.0f; else { \
            if (!mp3_img(pretab, 4u)) return DSP_RANGE; \
            MP3_SCF(idx); idx = (idx + MEM32(pretab)) << shift; pretab += 4u; \
            MP3_GAIN(MEM32(gr + 0x64u) + idx * 4u); } } while (0)
        for (unsigned i = 0; i < 3; ++i) {
            uint32_t lp = l[i], h = 0x111B3690u + MEM32(gr + 0x18u + i * 4u) * 8u;
            if (!lp) continue;
            if (!mp3_img(h, 8u) || !mp3_img(MEM32(h + 4u), 2u)) return DSP_RANGE;
            lin = MEM32(h);
            do {
                if (!mc) MP3_LFETCH();
                tp = MEM32(h + 4u);
                MP3_REFILL();
                MP3_WALK(tp, y);
                x = y >> 4; y &= 15;
                if (x == 15 && lin) {
                    mxl = (int32_t)cb; MP3_ESC(e);
                    MP3_PUT(mp3_mul(e, mask, v)); mask <<= 1;
                } else if (x) {
                    mxl = (int32_t)cb; MP3_PUT(mp3_mul((uint32_t)x, mask, v)); --num; mask <<= 1;
                } else MP3_PUT(0u);
                xrpnt += 4u;
                if (y == 15 && lin) {
                    mxl = (int32_t)cb; MP3_ESC(e);
                    MP3_PUT(mp3_mul(e, mask, v)); mask <<= 1;
                } else if (y) {
                    mxl = (int32_t)cb; MP3_PUT(mp3_mul((uint32_t)y, mask, v)); --num; mask <<= 1;
                } else MP3_PUT(0u);
                xrpnt += 4u;
                --mc;
            } while (--lp);
        }
        if (l3 && (int32_t)(p2r + num) > 0) {
            uint32_t hc = 0x111B3794u + MEM32(gr + 0x54u) * 8u;
            if (!mp3_img(hc, 4u) || !mp3_img(MEM32(hc), 2u)) return DSP_RANGE;
            do {
                tp = MEM32(hc);
                MP3_REFILL();
                MP3_WALK(tp, y);
                int32_t rem = (int32_t)(num + p2r);
                if (rem <= 0) { num = 0u - p2r; break; }
                for (unsigned i = 0; i < 4; ++i) {
                    if (!(i & 1u)) { if (!mc) MP3_LFETCH(); --mc; }
                    if (y & (8 >> i)) {
                        mxl = (int32_t)cb;
                        if (rem <= 0) break;
                        MP3_PUT(mp3_bits((int32_t)mask < 0 ? (float)-(double)v : v));
                        --num; --rem; mask <<= 1;
                    } else MP3_PUT(0u);
                    xrpnt += 4u;
                }
            } while (--l3 && (int32_t)(p2r + num) > 0);
        }
#undef MP3_LFETCH
        uint32_t limit = 0x1130FDC0u + (sf * 23u + (uint32_t)mxl + 1u) * 4u;
        if (!mp3_img(limit, 4u)) return DSP_RANGE;
        j->grv[3] = (uint32_t)mxl + 1u; j->grv[4] = MEM32(limit); j->grmask = 0x18u;
    }
    /* 10E9AFAF: backbits(num), zero the tail, skip part2 stuffing. */
    if (wp < lo) return DSP_RANGE;
    hi = hi > wp ? hi : wp;
    bi -= num; wp += (uint32_t)((int32_t)bi >> 3); bi &= 7u;
    p2r += num;
    if (xrpnt < xr + 0x900u) {
        if (xrpnt < xr) return DSP_RANGE;
        memset(j->buf + ((xrpnt - xr) >> 2), 0, xr + 0x900u - xrpnt);
    }
    if ((int32_t)p2r > 16) {
        uint32_t n = ((p2r - 17u) >> 4) + 1u;
        p2r -= n * 16u;
        do { bi += 16u; wp += (uint32_t)((int32_t)bi >> 3); bi &= 7u; } while (--n);
    }
    if ((int32_t)p2r < 0) { j->eax = 0x13u; j->k = FK_CMP; j->a = p2r; j->b = 0; j->cf = 0; }
    else {
        if (p2r) { bi += p2r; wp += (uint32_t)((int32_t)bi >> 3); bi &= 7u; }
        j->eax = 0; j->k = FK_TEST; j->a = 0; j->b = 0; j->cf = 0;
    }
    j->wp = wp; j->bi = bi;
    return mp3_hit(j, lo, hi - lo) ? DSP_RANGE : DSP_OK;
bits:
    /* Error exits keep the bits consumed so far; no backbits or tail. */
    hi = hi > wp ? hi : wp;
    j->wp = wp; j->bi = bi;
    return wp < lo || mp3_hit(j, lo, hi - lo) ? DSP_RANGE : DSP_OK;
}
#undef MP3_REFILL
#undef MP3_WALK
#undef MP3_PUT
#undef MP3_ESC
#undef MP3_GAIN
#undef MP3_SCF

static void mp3_commit(const mp3_job *j)
{
    if (j->dirty) memcpy(GPTR(j->xr), j->buf, 0x900u);
    for (unsigned i = 0; i < 5; ++i)
        if (j->grmask & (1u << i)) MEM32(j->gr + 0x30u + i * 4u) = j->grv[i];
    MEM32(j->R + 0x2470u) = j->bi; MEM32(j->R + 0x2474u) = j->wp;
}

int void_bs1_fmod_mp3(void)
{
    if (mp3_inner || !mp3_enabled()) return 0;
    mp3_job j;
    j.esp = g_esp;
    if (j.esp < 0x1000u || j.esp > UINT32_MAX - 0x100u || !void_vm_readable(j.esp, 24u)) return 0;
    j.fr = g_ecx; j.xr = ARG(0); j.scf = ARG(1); j.gr = ARG(2); j.sfreq = ARG(3); j.p2bits = ARG(4);
    if (j.sfreq >= 9u || ((j.xr | j.scf | j.gr) & 3u) || j.xr > UINT32_MAX - 0x900u ||
        j.gr > UINT32_MAX - 0x68u || j.fr > UINT32_MAX - 0xdcu) return 0;
    if (!void_vm_readable(j.fr + 0xd8u, 4u)) return 0;
    j.R = MEM32(j.fr + 0xd8u);
    const uint32_t img = MP3_IMG_HI - MP3_IMG_LO, frame = j.esp - 0x100u;
    /* xr, the bit-reader cells and the frame must be disjoint from each other,
     * from the image (static tables) and from gr_info/fr->+D8 reads; gr_info
     * results are written after their last reader but before the tail reads fr. */
    if (j.R > UINT32_MAX - 0x2478u || !j.R ||
        !dsp_apart(j.xr, 0x900u, j.R + 0x2470u, 8u) || !dsp_apart(j.xr, 0x900u, frame, 0x118u) ||
        !dsp_apart(j.R + 0x2470u, 8u, frame, 0x118u) || !dsp_apart(j.xr, 0x900u, MP3_IMG_LO, img) ||
        !dsp_apart(j.R + 0x2470u, 8u, MP3_IMG_LO, img) || !dsp_apart(frame, 0x118u, MP3_IMG_LO, img) ||
        mp3_hit(&j, j.gr, 0x68u) || mp3_hit(&j, j.fr + 0xd8u, 4u) ||
        !dsp_apart(j.gr + 0x30u, 0x14u, j.fr + 0xd8u, 4u)) return 0;
    if (!void_vm_writable(j.xr, 0x900u) || !void_vm_writable(j.R + 0x2470u, 8u) ||
        !void_vm_writable(j.gr, 0x68u)) return 0;
    if (MEM32(j.R + 0x2470u) > 7u || MEM32(j.gr + 8u) > 288u ||
        MEM32(j.gr + 4u) > 4095u || j.p2bits > 4095u || MEM32(j.gr + 0x54u) > 1u) return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (MEM32(j.gr + 0x18u + 4u * i) >= 32u) return 0;
    /* Raw-lift parity: two physical slots, no window recentring. */
    if (!dsp_x87_slots(2)) return 0;
    unsigned why = mp3_run(&j);
    if (why) return 0;
    if (mp3_mode != 2) {
        mp3_commit(&j);
        if (j.fp) lift32_clear_c1();
        g_eax = j.eax; g_flag_k = j.k; g_flag_a = j.a; g_flag_b = j.b; g_flag_cf = j.cf;
        g_esp += 24u;
        return 1;
    }

    /* QA mode: the lifted body is authoritative. All proposed writes remain
     * private, so even a mismatch has no effect on the guest. */
    uint16_t sw = g_fpu_sw, tags = g_fpu_tw;
    int cmp = void_fpu_cmp, top = g_fp_top;
    if (j.fp) { sw &= ~0x200u; if (cmp >= 0x10000) cmp &= ~0x200; }
    mp3_inner = 1;
    sub_10E9A54A();
    mp3_inner = 0;
    int different = g_esp != j.esp + 24u || g_eax != j.eax || g_flag_k != j.k ||
        g_flag_a != j.a || g_flag_b != j.b || g_flag_cf != j.cf ||
        g_fpu_sw != sw || g_fpu_tw != tags || g_fp_top != top || void_fpu_cmp != cmp ||
        MEM32(j.R + 0x2470u) != j.bi || MEM32(j.R + 0x2474u) != j.wp ||
        (j.dirty && memcmp(GPTR(j.xr), j.buf, sizeof j.buf));
    for (unsigned i = 0; i < 5; ++i)
        if ((j.grmask & (1u << i)) && MEM32(j.gr + 0x30u + i * 4u) != j.grv[i]) different = 1;
    ++mp3_verified;
    mp3_differences += different;
    if (mp3_verified == 1 || !(mp3_verified & 1023u) || (different && mp3_differences <= 8u))
        void_log("[native-mp3] 10E9A54A compared=%u mismatches=%u", mp3_verified, mp3_differences);
    return 1;
}
