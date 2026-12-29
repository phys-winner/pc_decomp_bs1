/* gameswf glyph packing, sub_10C19300. As in BS2, skip failed candidates
 * only. The original loop tests the selected point (last on failure), slides
 * left and updates the guest lists. All register/flag results are its own.
 * The machine lock serializes the lists and this cache, including teardown. */
#include "host.h"
#include <stdlib.h>
#include <string.h>

enum { EDGE = 512, LIMIT = 8192, COVERED = 0x112BED08, POINTS = 0x112BED14 };
typedef int32_t rect_t[4];
typedef int32_t point_t[2];
typedef struct {
    int rectangles, points, heights;
    rect_t covered[LIMIT];
    point_t point[LIMIT];
    uint16_t run[EDGE][EDGE], lowest[LIMIT];
    uint16_t first[EDGE][EDGE];
} atlas_t;
static atlas_t *atlas;
static int mode = -1;
static unsigned searches, fallback, differences;
static uint64_t started;

static int atlas_mode(void)
{
    if (mode < 0) {
        const char *exact = getenv("BIOSHOCK_EXECUTION_MODE");
        if (!exact) exact = getenv("UT3_EXECUTION_MODE");
        const char *s = getenv("BIOSHOCK_ATLAS_PACKER");
        mode = s && *s >= '0' && *s <= '2' && !s[1] ? *s - '0' : 1;
        if (exact && !strcmp(exact, "exact")) mode = 0;
    }
    return mode;
}

/* run[y][x] is the number of consecutive free pixels to the right,
 * starting at x. Each placement can only shorten runs. Recheck both
 * lists in full so a moved or edited rectangle cannot leave stale runs. */
static int update_lists(const rect_t *c, int cn, const point_t *p, int pn)
{
    if (!atlas) {
        atlas = malloc(sizeof *atlas);
        if (!atlas) return 0;
        atlas->rectangles = -1;
    }
    atlas_t *a = atlas;
    if (a->rectangles < 0 || cn < a->rectangles ||
        memcmp(c, a->covered, (size_t)a->rectangles * sizeof *c)) {
        for (int y = 0; y < EDGE; ++y)
            for (int x = 0; x < EDGE; ++x) a->run[y][x] = (uint16_t)(EDGE - x);
        a->rectangles = a->points = 0;
    }
    if (cn == a->rectangles && pn == a->points && !memcmp(p, a->point, (size_t)pn * sizeof *p))
        return 1;
    a->points = a->heights = 0;
    for (; a->rectangles < cn; ++a->rectangles) {
        const int32_t *r = c[a->rectangles];
        int x0 = r[0], x1 = r[1], y0 = r[2], y1 = r[3];
        if (x0 < 0 || x1 <= x0 || x1 > EDGE || y0 < 0 || y1 <= y0 || y1 > EDGE) return 0;
        memcpy(a->covered[a->rectangles], r, sizeof *c);
        for (int y = y0; y < y1; ++y) {
            uint16_t *row = a->run[y];
            for (int x = x0; x < x1; ++x) row[x] = 0;
            for (int x = x0 - 1; x >= 0 && row[x] > x0 - x; --x) row[x] = (uint16_t)(x0 - x);
        }
    }
    for (int i = 0; i < pn; ++i) {
        if ((unsigned)p[i][0] > EDGE || (unsigned)p[i][1] > EDGE) return 0;
        a->lowest[i] = EDGE;
    }
    memcpy(a->point, p, (size_t)pn * sizeof *p);
    a->points = pn;
    return 1;
}

/* For a given height the first point admitting width w also admits
 * every smaller width. Store only the first index at each width, so
 * repeated searches are O(1) after validating the snapshots. */
static int first_fit(int width, int height)
{
    atlas_t *a = atlas;
    for (; a->heights < height; ++a->heights) {
        uint16_t *first = a->first[a->heights];
        int filled = 0;
        for (int i = 0; i < a->points; ++i) {
            int x = a->point[i][0], y = a->point[i][1] + a->heights;
            uint16_t run = x < EDGE && y < EDGE ? a->run[y][x] : 0;
            if (run < a->lowest[i]) a->lowest[i] = run;
            while (filled < a->lowest[i]) first[filled++] = (uint16_t)i;
        }
        while (filled < EDGE) first[filled++] = (uint16_t)a->points;
    }
    return a->first[height - 1][width - 1];
}

/* Independent direct scan for QA mode, using the exact half-open tests
 * in sub_10C18020. No guest calls, writes or changes to the machine. */
static int scan(const rect_t *c, int cn, const point_t *p, int pn, int w, int h)
{
    for (int i = 0; i < pn; ++i) {
        int x = p[i][0], y = p[i][1];
        if (x + w > EDGE || y + h > EDGE) continue;
        int j = cn;
        while (j > 0) {
            const int32_t *r = c[j - 1];
            if (x < r[1] && x + w > r[0] && y < r[3] && y + h > r[2]) break;
            --j;
        }
        if (!j) return i;
    }
    return pn;
}

uint32_t void_bs1_atlas_start(uint32_t w, uint32_t h)
{
    if (!atlas_mode()) return 0;
    if (!searches++) started = void_perf_now_ns();
    uint32_t cn = MEM32(COVERED + 4), pn = MEM32(POINTS + 4);
    uint32_t cv = MEM32(COVERED), pv = MEM32(POINTS);
    if (!pn || !w || !h || w > EDGE || h > EDGE || cn > LIMIT || pn > LIMIT ||
        (cn && (!cv || (cv & 3) || !void_vm_readable(cv, cn * sizeof(rect_t)))) ||
        !pv || (pv & 3) || !void_vm_readable(pv, pn * sizeof(point_t))) {
        ++fallback;
        return 0;
    }
    const rect_t *c = (const rect_t *)GPTR(cv);
    const point_t *p = (const point_t *)GPTR(pv);
    if (!update_lists(c, (int)cn, p, (int)pn)) {
        ++fallback;
        return 0;
    }
    int fit = first_fit((int)w, (int)h);
    if (mode == 2) {
        int expected = scan(c, (int)cn, p, (int)pn, (int)w, (int)h);
        if (fit != expected && ++differences <= 8)
            void_log("[atlas] %ux%u: native %d, scan %d", w, h, fit, expected);
        return 0;
    }
    return (uint32_t)fit < pn ? (uint32_t)fit : pn - 1;
}

void void_bs1_atlas_done(void)
{
    if (searches && (searches >= 1000 || mode == 2 || fallback))
        void_log("[atlas] mode %d: %u searches, %u fallback, %u differences in %.1f ms",
                 mode, searches, fallback, differences, (void_perf_now_ns() - started) / 1e6);
    free(atlas);
    atlas = NULL;
    searches = fallback = differences = 0;
}
