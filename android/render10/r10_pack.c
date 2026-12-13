/* The launcher's converted texture pack for the native Direct3D 10 renderer.
 *
 * <game>/Content/port-textures.tvt (android/host/texture_cache.c) holds every BC1-3 mip level of the game's
 * packages and bulk files with its ASTC 4x4 or ETC2 copy, keyed by the level's own blocks (UTX3 v2, written by
 * the launcher's texture card through android/texconv/bioshock_tex.cpp or by tools/bioshock_textures.py on a PC).
 * A BC texture that the backend cannot sample (most mobile drivers have no BC, PowerVR's OpenGL ES has BC1
 * only) is created in the pack's GPU format, and every whole level the game writes is looked up: a hit uploads
 * the converted blocks.  The game thread decodes nothing, and the GPU stores a quarter (BC2/3) or an eighth
 * (BC1) of what decoded RGBA8 takes.
 *
 * Whatever the pack cannot follow - a level it lacks, a partial write, a copy it cannot express - first moves
 * the texture to the ordinary decoded storage: the levels it held are rewritten from the pack's copy of their
 * original blocks.  The picture never depends on the pack; only the speed does.  A texture that left the pack
 * stays decoded but keeps the original blocks of its levels, so copies between it and converted textures move
 * one level (decoded from the original blocks, or the pack's converted copy of them) and restore nobody: on the
 * RMX3371 restoring both sides of such copies spread the decoded storage through the texture pool, 48 restores
 * after four levels and 1006 after fifteen.
 *
 * D3DDrv10 (FD3DTexture2D10, Bioshock.exe 0x1099C700 / 0x1099CAA0 / 0x1099CCA0) keeps a pool of textures per
 * size and format (0x109ABA80).  A pooled texture is filled level by level with UpdateSubresource; streaming
 * creates a larger one, copies the lower levels from the old one with CopySubresourceRegion and writes the new
 * top levels.  Both stay converted: every level is its own key, and converted copies take their source's
 * blocks.  The uploaded bytes are the packages' own blocks (0x109B3F40 swaps bytes of RGBA8 formats only). */
#include "r10.h"
#include "../texconv/ut3tx.h"
#include <stdlib.h>
#include <time.h>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

/* android/host/texture_cache.c */
int void_texture_cache_family(void);
const utx_entry *void_texture_cache_find(uint32_t format, uint32_t w, uint32_t h, uint32_t levels, const uint8_t *data,
                                         uint32_t pitch);
const uint8_t *void_texture_cache_raw(const utx_entry *e);
const uint8_t *void_texture_cache_data(const utx_entry *e);
void void_texture_cache_done(const uint8_t *p, size_t bytes);   /* read and copied: the pages may leave the mapping */

const utx_entry *void_texture_cache_chain(const utx_entry *e, uint32_t w, uint32_t h, uint32_t levels, uint32_t level);
void void_texture_cache_prefault_time(uint64_t ns);
static void pack_prefault(const uint8_t *data, size_t bytes);
static void pack_mask_note(r10_resource *r, int astc);

/* Restore/copy callers may already be mutating renderer state: preserve the
 * machine ownership there. Batch raw I/O with a hint, without unlocking. */
static void pack_read_ahead(const uint8_t *data, size_t bytes)
{
#if defined(__linux__)
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) page = 4096;
    uintptr_t start = (uintptr_t)data & ~(uintptr_t)(page - 1);
    if (bytes) madvise((void *)start, (uintptr_t)data + bytes - start, MADV_WILLNEED);
#else
    (void)data; (void)bytes;
#endif
}

static struct {
    uint64_t textures, hits, misses, partial, copies, level_copies, restores, restored, converted_kb, decoded_kb, events;
} st;

static void pack_log(const char *what, const r10_resource *r, uint32_t sub)
{
    /* The first events, then at powers of two: a long session keeps a short log. */
    if (++st.events > 24 && (st.events & (st.events - 1))) return;
    R10_LOG("pack: %s %ux%u %s sub %u; textures %llu, hits %llu (%llu KiB converted for %llu KiB as RGBA8), "
            "misses %llu, partial writes %llu, copies %llu (%llu by level), restores %llu (%llu levels rewritten)",
            what, r->desc.width, r->desc.height, r->fmt ? r->fmt->name : "?", sub, (unsigned long long)st.textures,
            (unsigned long long)st.hits, (unsigned long long)st.converted_kb, (unsigned long long)st.decoded_kb,
            (unsigned long long)st.misses, (unsigned long long)st.partial, (unsigned long long)st.copies,
            (unsigned long long)st.level_copies, (unsigned long long)st.restores, (unsigned long long)st.restored);
}

int r10_pack_family(void)
{
    int family = void_texture_cache_family();
    return r10_dev && r10_dev->be && (r10_dev->be->pack_formats & family) ? family : 0;
}

static uint32_t dxt_fourcc(int bc) { return bc == 1 ? 0x31545844u : bc == 2 ? 0x33545844u : 0x35545844u; }

void r10_pack_prepare(r10_device *d, r10_resource *r)
{
    r->pack_eligible = r->converted = r->mask_fallback = 0;
    r->pack_raw = NULL;
    const r10_format *f = r->fmt;
    if (!f || f->kind != R10_FMT_BC || f->bc < 1 || f->bc > 3 || !d->be->resource_store) return;
    if (d->be->samples && d->be->samples(f)) return;          /* the device samples it as it is */
    int family = void_texture_cache_family();
    if (!family || !(d->be->pack_formats & family)) return;
    /* What the game loads from its packages: sampled 2D textures (cubes and arrays included) it fills itself. */
    if (r->desc.dim != R10_DIM_TEXTURE2D || r->desc.samples > 1 || r->desc.cpu ||
        (r->desc.usage != D3D10_USAGE_DEFAULT && r->desc.usage != D3D10_USAGE_IMMUTABLE) ||
        (r->desc.bind & ~(uint32_t)D3D10_BIND_SHADER_RESOURCE) || (r->desc.misc & D3D10_RESOURCE_MISC_GENERATE_MIPS))
        return;
    r->pack_raw = (const uint8_t **)calloc(r->subresources ? r->subresources : 1, sizeof *r->pack_raw);
    if (!r->pack_raw) return;
    r->pack_eligible = r->converted = 1;
    if (!st.textures++) R10_LOG("pack: %s textures of the game are stored as %s from the converted pack", f->name,
                                family == R10_PACK_ASTC ? "ASTC 4x4" : "ETC2 RGBA8");
}

void r10_pack_release(r10_resource *r)
{
    free(r->pack_raw);
    r->pack_raw = NULL;
    r->pack_eligible = r->converted = r->mask_fallback = 0;
}

/* Back to the decoded storage, the levels it held rewritten from the pack's copy of their blocks; `skip` is a
 * level the caller overwrites whole right after (UINT32_MAX: none). */
static void pack_restore(r10_device *d, r10_resource *r, uint32_t skip, const char *why)
{
    if (!r->converted) return;
    if (r->mask_fallback) pack_mask_note(r, 0);
    r->converted = 0;
    ++st.restores;
    if (!d->be->resource_store(d, r)) R10_LOG("pack: %ux%u %s: the decoded storage could not be created", r->desc.width,
                                              r->desc.height, r->fmt->name);
    for (uint32_t s = 0; s < r->subresources; ++s) {
        const uint8_t *raw = r->pack_raw ? r->pack_raw[s] : NULL;
        if (!raw || s == skip) continue;
        uint32_t w, h, depth;
        r10_subresource_size(r, s, &w, &h, &depth);
        uint32_t pitch = r10_format_row_pitch(r->fmt, w);
        pack_read_ahead(raw, (size_t)pitch * r10_format_rows(r->fmt, h));
        d->be->resource_update(d, r, s, 0, 0, 0, w, h, 1, raw, pitch, pitch * r10_format_rows(r->fmt, h));
        void_texture_cache_done(raw, (size_t)pitch * r10_format_rows(r->fmt, h));
        ++st.restored;
    }
    /* A texture that left the pack stays decoded (a pooled one too): it is never half converted.  It keeps the
     * original blocks of its levels (r10_texture_write and r10_texture_copy follow what later lands in them). */
    pack_log(why, r, skip);
}

/* The pack's entry of a whole level given as the game writes it, NULL when the pack lacks it. */
static const utx_entry *pack_find(const r10_resource *r, uint32_t w, uint32_t h, const uint8_t *data, uint32_t row, int log_miss)
{
    const r10_format *f = r->fmt;
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, tight = bw * f->bytes;
    /* The game's row pitch of levels narrower than a block is not the block row (0x109B3F40); the key covers
     * the level's blocks back to back. */
    const uint8_t *level = data;
    uint8_t *packed = NULL;
    if (bh > 1 && row != tight) {
        packed = (uint8_t *)malloc((size_t)tight * bh);
        if (!packed) return NULL;
        for (uint32_t i = 0; i < bh; ++i) memcpy(packed + (size_t)i * tight, data + (size_t)i * row, tight);
        level = packed;
    }
    const utx_entry *e = void_texture_cache_find(dxt_fourcc(f->bc), w, h, 1, level, tight);
    if (e) void_texture_cache_done(void_texture_cache_raw(e), (size_t)tight * bh);   /* the lookup's comparison read it */
    if (!e && log_miss) {
        /* The first misses name the level's key and blocks: tools/bioshock_textures.py --find-key places them. */
        static unsigned logged;
        static tvtx_crc_tables crc;
        if (logged++ < 32) {
            uint64_t key = utx_key(&crc, dxt_fourcc(f->bc), w, h, level, (size_t)tight * bh);
            R10_LOG("pack: level not in the pack: key %016llx %ux%u %s, blocks %02x%02x%02x%02x%02x%02x%02x%02x", (unsigned long long)key,
                    w, h, f->name, level[0], level[1], level[2], level[3], level[4], level[5], level[6], level[7]);
        }
    }
    free(packed);
    return e;
}

/* A whole level: the pack's blocks for it, 1 when uploaded. */
static int pack_upload(r10_device *d, r10_resource *r, uint32_t sub, uint32_t w, uint32_t h, const utx_entry *e);
static int pack_write(r10_device *d, r10_resource *r, uint32_t sub, uint32_t w, uint32_t h, const uint8_t *data, uint32_t row)
{
    const utx_entry *e = pack_find(r, w, h, data, row, 1);
    if (!e || !pack_upload(d, r, sub, w, h, e)) return 0;
    ++st.hits;
    st.converted_kb += ((uint64_t)((w + 3) / 4) * ((h + 3) / 4) * R10_PACK_BLOCK_BYTES) >> 10;
    st.decoded_kb += ((uint64_t)w * h * 4) >> 10;
    if (st.hits <= 4 || !(st.hits & (st.hits - 1))) pack_log("hit", r, sub);
    return 1;
}

#if defined(__linux__)
extern int void_machine_is_owned(void);
#endif

/* Historically MADV_RANDOM made shared-storage payload faults serial. The copy into the upload buffer ran with the machine held:
 * the texture streaming thread kept it 103-124 ms at a time (high texture detail, hold backtraces of 2026-11-25:
 * UpdateSubresource -> pack_upload -> upload_image), and the game thread and the audio producer waited. A level
 * whose pages are not all resident is read ahead and faulted in first with the machine released; nothing of the
 * renderer has been touched yet at this point. */
static void pack_prefault(const uint8_t *data, size_t bytes)
{
#if defined(__linux__)
    static long page;
    if (!page) page = sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096;
    uintptr_t start = (uintptr_t)data & ~(uintptr_t)(page - 1), end = ((uintptr_t)data + bytes + (uintptr_t)page - 1) & ~(uintptr_t)(page - 1);
    size_t pages = (end - start) / (size_t)page;
    if (!bytes) return;
    if (pages > 65536 || !void_machine_is_owned()) {
        madvise((void *)start, end - start, MADV_WILLNEED);
        return;
    }
    unsigned char resident[256];
    size_t missing = 0;
    for (size_t at = 0; at < pages && !missing; at += sizeof resident) {
        size_t n = pages - at < sizeof resident ? pages - at : sizeof resident;
        if (mincore((void *)(start + at * (size_t)page), n * (size_t)page, resident)) return;
        for (size_t i = 0; i < n; ++i) missing += !(resident[i] & 1);
    }
    if (!missing) {
        madvise((void *)start, end - start, MADV_WILLNEED);
        return;
    }
    void_blocking_begin();
    madvise((void *)start, end - start, MADV_WILLNEED);
    volatile uint8_t sink = 0;
    for (uintptr_t at = start; at < end; at += (uintptr_t)page) sink ^= *(const volatile uint8_t *)at;
    (void)sink;
    void_blocking_end();
#else
    (void)data; (void)bytes;
#endif
}

/* ETC2 RGB shares its intensity modifier between channels. A BC1 block with
 * an identically zero channel and a varying other channel is independent mask
 * data (RosieBody_ES is one example); recompression can light the zero mask.
 * At least half the blocks must match to identify channel-mask data rather than isolated
 * dark texels in a colour image. Select independent-channel storage, including old packs.
 * Test endpoints rather than names, dimensions, or the actor's current colour. */
static int pack_bc1_independent_mask(const uint8_t *raw, size_t blocks)
{
    const uint16_t masks[3] = { 0xf800, 0x07e0, 0x001f };
    size_t independent = 0;
    for (size_t i = 0; i < blocks; ++i, raw += 8) {
        uint16_t a = (uint16_t)(raw[0] | raw[1] << 8);
        uint16_t b = (uint16_t)(raw[2] | raw[3] << 8);
        if (a == b) continue;
        for (unsigned c = 0; c < 3; ++c)
            if (!((a | b) & masks[c])) { ++independent; break; }
    }
    return blocks && independent * 2 >= blocks;
}

/* Once at orderly session exit; counters describe resource-chain decisions,
 * including a later conservative downgrade after a pooled or partial write. */
static uint64_t mask_astc_chains, mask_rgba_chains, mask_approximated_blocks;
void r10_pack_mask_totals(void)
{
    static int logged;
    if (logged || (!mask_astc_chains && !mask_rgba_chains)) return;
    logged = 1;
    R10_LOG("etc2 mask fallback: astc=%llu rgba8=%llu approx_blocks=%llu", (unsigned long long)mask_astc_chains,
            (unsigned long long)mask_rgba_chains, (unsigned long long)mask_approximated_blocks);
}
static void pack_mask_note(r10_resource *r, int astc)
{
    static int registered;
    unsigned choice = astc ? 1u : 2u;
    if (r->mask_fallback == choice) return;
    if (!registered) { atexit(r10_pack_mask_totals); registered = 1; }
    if (r->mask_fallback == 1) --mask_astc_chains;
    if (r->mask_fallback == 2) --mask_rgba_chains;
    if (astc) ++mask_astc_chains; else ++mask_rgba_chains;
    r->mask_fallback = (uint8_t)choice;
}

static int pack_astc_level(r10_device *d, r10_resource *r, uint32_t sub,
                            uint32_t w, uint32_t h, const uint8_t *raw, int opaque)
{
    size_t count = (size_t)((w + 3) / 4) * ((h + 3) / 4);
    uint8_t *encoded = (uint8_t *)malloc(count * 16);
    if (!encoded) return 0;
    size_t approximated = 0;
    int ok = r10_bc1_astc_mode(raw, count, encoded, opaque, &approximated);
    if (ok) mask_approximated_blocks += approximated;
    if (ok) d->be->resource_update(d, r, sub, 0, 0, 0, w, h, 1, encoded, ((w + 3) / 4) * 16, (uint32_t)(count * 16));
    free(encoded);
    return ok;
}

/* A previously uploaded face/mip may originate in a different DDS chain.
 * Its own cached format decides whether alpha may be discarded, never the
 * current face's format. Unknown provenance preserves alpha conservatively. */
static int pack_raw_opaque(uint32_t w, uint32_t h, const uint8_t *raw)
{
    const utx_entry *source = void_texture_cache_find(0x31545844u, w, h, 1, raw, ((w + 3) / 4) * 8);
    return source && source->gl_format == TVTX_GL_ETC2_RGB8;
}

/* Decide on the complete indexed chain, even when streaming starts at a lower
 * mip. All layers share storage; validate previously uploaded layers as well.
 * Later incompatible writes restore the entire resource to RGBA8. */
static int pack_mask_astc(r10_device *d, r10_resource *r, uint32_t sub, const utx_entry *e)
{
    const utx_entry *chain = void_texture_cache_chain(e, r->desc.width, r->desc.height, r->desc.mips, sub % r->desc.mips);
    /* RGB8 is chosen only after the importer scans the entire source DDS for
     * alpha. It guarantees an opaque chain even if key deduplication shortened
     * its parent entry. All opaque BC1 palettes are now representable; validate
     * available data and previously uploaded levels, retaining uniform storage.
     * A later different/alpha-bearing pooled write still restores the resource. */
    if (!chain && e->gl_format == TVTX_GL_ETC2_RGB8) chain = e;
    const uint8_t *raw = chain ? void_texture_cache_raw(chain) : void_texture_cache_raw(e);
    uint32_t w = chain ? chain->width : e->width, h = chain ? chain->height : e->height;
    unsigned levels = chain ? chain->levels : 1;
    int mask = r->converted == R10_CONVERTED_BC1_ASTC;
    const uint8_t *at = raw;
    for (unsigned l = 0; l < levels; ++l) {
        size_t count = (size_t)((w + 3) / 4) * ((h + 3) / 4);
        mask |= pack_bc1_independent_mask(at, count);
        at += count * 8; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1;
    }
    if (!mask) return 0; /* keep the original ETC2 path */
    if (!chain || !(d->be->pack_formats & R10_PACK_ASTC) ||
        !r10_bc1_astc_mode(raw, chain->raw_bytes / 8, NULL, chain->gl_format == TVTX_GL_ETC2_RGB8, NULL)) {
        pack_mask_note(r, 0); return -1;
    }
    for (uint32_t s = 0; s < r->subresources; ++s) {
        if (!r->pack_raw[s] || s == sub) continue;
        uint32_t sw, sh, sd; r10_subresource_size(r, s, &sw, &sh, &sd);
        if (!r10_bc1_astc_mode(r->pack_raw[s], (size_t)((sw + 3) / 4) * ((sh + 3) / 4), NULL,
                              pack_raw_opaque(sw, sh, r->pack_raw[s]), NULL)) {
            pack_mask_note(r, 0); return -1;
        }
    }
    if (r->converted != R10_CONVERTED_BC1_ASTC) {
        r->converted = R10_CONVERTED_BC1_ASTC;
        if (!d->be->resource_store(d, r)) { pack_mask_note(r, 0); return -1; }
        for (uint32_t s = 0; s < r->subresources; ++s) {
            if (!r->pack_raw[s] || s == sub) continue;
            uint32_t sw, sh, sd; r10_subresource_size(r, s, &sw, &sh, &sd);
            if (!pack_astc_level(d, r, s, sw, sh, r->pack_raw[s], pack_raw_opaque(sw, sh, r->pack_raw[s]))) { pack_mask_note(r, 0); return -1; }
        }
    }
    pack_mask_note(r, 1);
    return 1;
}

/* The converted blocks of a pack entry into a level of a converted texture, which then holds that level's original. */
static int pack_upload(r10_device *d, r10_resource *r, uint32_t sub, uint32_t w, uint32_t h, const utx_entry *e)
{
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    const uint8_t *blocks = void_texture_cache_data(e);
    uint32_t count = bw * bh, bytes = count * R10_PACK_BLOCK_BYTES;
    if (e->dxt == 1 && (e->gl_format == TVTX_GL_ETC2_RGB8 || e->gl_format == TVTX_GL_ETC2_RGBA8)) {
        int choice = pack_mask_astc(d, r, sub, e);
        if (choice < 0) return 0;
        if (choice > 0) {
            if (!pack_astc_level(d, r, sub, w, h, void_texture_cache_raw(e), e->gl_format == TVTX_GL_ETC2_RGB8)) return 0;
            r->pack_raw[sub] = void_texture_cache_raw(e);
            return 1;
        }
    } else if (r->converted == R10_CONVERTED_BC1_ASTC) return 0;
    struct timespec begin, end;
    clock_gettime(CLOCK_MONOTONIC, &begin);
    pack_prefault(blocks, e->gl_format == TVTX_GL_ETC2_RGB8 ? (size_t)count * 8 : bytes);
    clock_gettime(CLOCK_MONOTONIC, &end);
    void_texture_cache_prefault_time((uint64_t)((int64_t)(end.tv_sec-begin.tv_sec)*1000000000ll+end.tv_nsec-begin.tv_nsec));
    uint8_t *expanded = NULL;
    if (e->gl_format == TVTX_GL_ETC2_RGB8) {
        /* Opaque ETC2 levels: the RGBA8 EAC storage takes them with an alpha block of base 255, multiplier 0. */
        static const uint8_t opaque[8] = { 0xFF, 0, 0, 0, 0, 0, 0, 0 };
        expanded = (uint8_t *)malloc(bytes);
        if (!expanded) return 0;
        for (uint32_t i = 0; i < count; ++i) {
            memcpy(expanded + 16 * (size_t)i, opaque, 8);
            memcpy(expanded + 16 * (size_t)i + 8, blocks + 8 * (size_t)i, 8);
        }
        blocks = expanded;
    } else if (e->gl_format != TVTX_GL_ASTC_4x4 && e->gl_format != TVTX_GL_ETC2_RGBA8) {
        return 0;
    }
    d->be->resource_update(d, r, sub, 0, 0, 0, w, h, 1, blocks, bw * R10_PACK_BLOCK_BYTES, bytes);
    void_texture_cache_done(void_texture_cache_data(e), e->gl_format == TVTX_GL_ETC2_RGB8 ? (size_t)count * 8 : bytes);
    free(expanded);
    r->pack_raw[sub] = void_texture_cache_raw(e);
    return 1;
}

void r10_texture_write(r10_device *d, r10_resource *r, uint32_t sub, uint32_t x, uint32_t y, uint32_t z, uint32_t w,
                       uint32_t h, uint32_t depth, const void *data, uint32_t row_pitch, uint32_t slice_pitch)
{
    if (r->pack_raw && sub < r->subresources) {
        uint32_t lw, lh, ld;
        r10_subresource_size(r, sub, &lw, &lh, &ld);
        int whole = !x && !y && !z && w == lw && h == lh && depth == 1;
        if (r->converted) {
            if (whole && pack_write(d, r, sub, lw, lh, (const uint8_t *)data, row_pitch)) return;
            if (whole) ++st.misses; else ++st.partial;
            pack_restore(d, r, whole ? sub : UINT32_MAX, whole ? "miss" : "partial write");
            r->pack_raw[sub] = NULL;
        } else {
            /* A texture that left the pack: what the level holds now, when the pack has it. */
            const utx_entry *e = whole ? pack_find(r, lw, lh, (const uint8_t *)data, row_pitch, 0) : NULL;
            r->pack_raw[sub] = e ? void_texture_cache_raw(e) : NULL;
        }
    }
    d->be->resource_update(d, r, sub, x, y, z, w, h, depth, data, row_pitch, slice_pitch);
}

void r10_texture_copy(r10_device *d, r10_resource *dst, uint32_t dst_sub, uint32_t x, uint32_t y, uint32_t z,
                      r10_resource *src, uint32_t src_sub, const uint32_t *box)
{
    if ((src->pack_raw || dst->pack_raw) && dst_sub < dst->subresources && src_sub < src->subresources &&
        dst->desc.dim != R10_DIM_BUFFER && src->desc.dim != R10_DIM_BUFFER) {
        uint32_t sw, sh, sd, dw, dh, dd;
        r10_subresource_size(src, src_sub, &sw, &sh, &sd);
        r10_subresource_size(dst, dst_sub, &dw, &dh, &dd);
        int whole = !x && !y && !z && sw == dw && sh == dh &&
                    (!box || (!box[0] && !box[1] && !box[2] && box[3] == sw && box[4] == sh && box[5] <= 1));
        /* The original blocks of the copied level, and whether the destination takes them as they are. */
        const uint8_t *raw = whole && src->pack_raw ? src->pack_raw[src_sub] : NULL;
        int same = raw && src->fmt && dst->fmt && src->fmt->kind == R10_FMT_BC && dst->fmt->kind == R10_FMT_BC &&
                   src->fmt->bc == dst->fmt->bc && dst->desc.usage != D3D10_USAGE_STAGING;
        if (src->converted && src->converted == dst->converted && whole && same) {
            /* Both hold the pack's blocks: the copy keeps them, and the level remembers its source's original. */
            dst->pack_raw[dst_sub] = src->pack_raw[src_sub];
            ++st.copies;
        } else if (src->converted && !dst->converted && same) {
            /* Into a decoded texture: the level's original blocks, decoded there; the source stays converted. */
            uint32_t pitch = r10_format_row_pitch(dst->fmt, dw);
            pack_read_ahead(raw, (size_t)pitch * r10_format_rows(dst->fmt, dh));
            d->be->resource_update(d, dst, dst_sub, 0, 0, 0, dw, dh, 1, raw, pitch, pitch * r10_format_rows(dst->fmt, dh));
            void_texture_cache_done(raw, (size_t)pitch * r10_format_rows(dst->fmt, dh));
            if (dst->pack_raw) dst->pack_raw[dst_sub] = raw;
            ++st.level_copies;
            return;
        } else if (dst->converted && same) {
            /* From a decoded texture whose level the pack has: the pack's converted copy of it. */
            pack_read_ahead(raw, (size_t)r10_format_row_pitch(dst->fmt, dw) * r10_format_rows(dst->fmt, dh));
            const utx_entry *e = pack_find(dst, dw, dh, raw, r10_format_row_pitch(dst->fmt, dw), 0);
            if (e && pack_upload(d, dst, dst_sub, dw, dh, e)) {
                ++st.level_copies;
                return;
            }
            pack_restore(d, dst, dst_sub, "copy into a converted texture");
        } else {
            pack_restore(d, src, UINT32_MAX, "copy from a converted texture");
            pack_restore(d, dst, whole ? dst_sub : UINT32_MAX, "copy into a converted texture");
        }
        /* A decoded destination that was in the pack follows what the copy puts into the level. */
        if (dst->pack_raw && !dst->converted) dst->pack_raw[dst_sub] = whole && src->pack_raw ? src->pack_raw[src_sub] : NULL;
    }
    d->be->copy(d, dst, dst_sub, x, y, z, src, src_sub, box);
}
