/* tests/test_r10_render_cache.py: r10_canon.h. A state and its one form must give the same pipeline: fixed() is what compile_pipeline() in
 * r10_vulkan.c hands to the driver, without the fields that the driver ignores. Returns the line of the first failure. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#define VOID_COM_H
typedef struct { int unused; } void_com_object, void_com_class;
#include "r10.h"
#include "r10_canon.h"
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef struct state { r10_blend_desc b; r10_depth_desc z; r10_raster_desc r; r10_element el[32]; uint32_t count, strides[R10_VB_SLOTS]; } state;
typedef struct made { uint32_t v[512]; } made;

static made fixed(const state *s, uint32_t targets, uint32_t no_alpha, int stencil, uint32_t inputs)
{
    made m; memset(&m, 0, sizeof m);
    uint32_t n = 0;
    for (uint32_t i = 0; i < targets; ++i) {
        const uint32_t mask = s->b.mask[i] & (no_alpha >> i & 1 ? 7u : 15u), on = s->b.enable[i] && mask;
        m.v[n++] = mask; m.v[n++] = on;
        if (on) { m.v[n++] = s->b.src; m.v[n++] = s->b.dst; m.v[n++] = s->b.op; }
        if (on && (mask & 8)) { m.v[n++] = s->b.src_alpha; m.v[n++] = s->b.dst_alpha; m.v[n++] = s->b.op_alpha; }
    }
    m.v[n++] = s->z.depth_enable != 0;
    if (s->z.depth_enable) { m.v[n++] = s->z.depth_write_mask != 0; m.v[n++] = s->z.depth_func; }
    m.v[n++] = s->z.stencil_enable && stencil;
    if (s->z.stencil_enable && stencil) {
        memcpy(&m.v[n], &s->z.front, sizeof s->z.front); n += 4; memcpy(&m.v[n], &s->z.back, sizeof s->z.back); n += 4;
        m.v[n++] = s->z.stencil_read_mask; m.v[n++] = s->z.stencil_write_mask;
    }
    m.v[n++] = s->r.fill; m.v[n++] = s->r.cull; m.v[n++] = s->r.front_ccw != 0; m.v[n++] = s->r.depth_clip != 0;
    const uint32_t bias = s->r.depth_bias || s->r.slope_scaled_depth_bias != 0.0f;
    m.v[n++] = bias;
    if (bias) { m.v[n++] = (uint32_t)s->r.depth_bias; memcpy(&m.v[n++], &s->r.depth_bias_clamp, 4); memcpy(&m.v[n++], &s->r.slope_scaled_depth_bias, 4); }
    for (uint32_t at = 0; at < 32; ++at) for (uint32_t i = 0; i < s->count; ++i) {
        const r10_element *e = &s->el[i];
        if (e->location != at || !(inputs >> at & 1)) continue;
        m.v[n++] = at; m.v[n++] = e->format; m.v[n++] = e->slot; m.v[n++] = e->offset; m.v[n++] = e->instanced != 0; m.v[n++] = s->strides[e->slot];
    }
    return m;
}

static void canon(state *s, uint32_t targets, uint32_t no_alpha, int stencil, uint32_t inputs)
{
    r10_canon_blend(&s->b, targets, no_alpha); r10_canon_depth(&s->z, stencil); r10_canon_raster(&s->r);
    r10_canon_inputs(s->el, &s->count, s->strides, inputs);
}

static uint32_t pick(uint32_t n) { return (uint32_t)rand() % n; }
static state any(void)
{
    state s; memset(&s, 0, sizeof s);
    for (int i = 0; i < 8; ++i) { s.b.enable[i] = pick(2); s.b.mask[i] = (uint8_t)(pick(2) ? 15 : pick(16)); }
    s.b.src = 1 + pick(3); s.b.dst = 1 + pick(3); s.b.op = 1 + pick(2); s.b.src_alpha = 1 + pick(2); s.b.dst_alpha = 1 + pick(2); s.b.op_alpha = 1; s.b.alpha_to_coverage = pick(2);
    s.z.depth_enable = pick(2); s.z.depth_write_mask = pick(2); s.z.depth_func = 1 + pick(8); s.z.stencil_enable = pick(2);
    s.z.stencil_read_mask = (uint8_t)pick(256); s.z.stencil_write_mask = (uint8_t)pick(256); s.z.pad[0] = (uint8_t)pick(2);
    s.z.front.fail = 1 + pick(3); s.z.front.pass = 1 + pick(3); s.z.front.depth_fail = 1; s.z.front.func = 1 + pick(8); s.z.back = s.z.front; s.z.back.pass = 1 + pick(3);
    s.r.fill = 2 + pick(2); s.r.cull = 1 + pick(3); s.r.front_ccw = pick(2); s.r.depth_bias = pick(2) ? 0 : -84; s.r.slope_scaled_depth_bias = pick(3) ? pick(2) ? 0.0f : -0.0f : -1.5f;
    s.r.depth_bias_clamp = pick(2) ? 0.0f : 1.0f; s.r.depth_clip = pick(2); s.r.scissor = pick(2); s.r.multisample = pick(2); s.r.antialiased_line = pick(2);
    uint32_t used = 0; s.count = pick(9);
    for (uint32_t i = 0; i < s.count; ++i) {
        uint32_t at; do at = pick(12); while (used >> at & 1);
        used |= 1u << at;
        s.el[i] = (r10_element){ at, 2 + pick(3), pick(4), 4 * pick(8), pick(2), pick(2) };
    }
    for (int i = 0; i < R10_VB_SLOTS; ++i) s.strides[i] = 4 * pick(16);
    return s;
}

int main(void)
{
    uint32_t merged = 0;
    srand(1);
    for (int i = 0; i < 400000; ++i) {
        const uint32_t targets = pick(3), no_alpha = pick(4), inputs = pick(4096); const int stencil = (int)pick(2);
        const state a = any(); state b = a, again;
        canon(&b, targets, no_alpha, stencil, inputs);
        const made x = fixed(&a, targets, no_alpha, stencil, inputs), y = fixed(&b, targets, no_alpha, stencil, inputs);
        CHECK(!memcmp(&x, &y, sizeof x));                   /* the driver gets the same */
        again = b; canon(&again, targets, no_alpha, stencil, inputs);
        CHECK(!memcmp(&again, &b, sizeof b));               /* once is enough */
        /* what the driver ignores changes nothing: another state with the same meaning has the same form */
        state c = a; const state r = any();
        if (!(c.z.stencil_enable && stencil)) { c.z.front = r.z.front; c.z.back = r.z.back; c.z.stencil_read_mask = r.z.stencil_read_mask; c.z.stencil_enable = stencil ? 0 : 1; }
        if (!c.r.depth_bias && c.r.slope_scaled_depth_bias == 0.0f) { c.r.slope_scaled_depth_bias = -c.r.slope_scaled_depth_bias; c.r.depth_bias_clamp = r.r.depth_bias_clamp; }
        if (targets && (no_alpha & 1)) c.b.mask[0] ^= 8;
        c.b.enable[7] = r.b.enable[7]; c.r.scissor ^= 1; c.b.alpha_to_coverage ^= 1;
        for (uint32_t e = 0; e < c.count; ++e) { c.el[e].step ^= 1; if (!(inputs >> c.el[e].location & 1)) c.el[e].offset ^= 4; }
        if (c.count > 1) { const r10_element t = c.el[0]; c.el[0] = c.el[c.count - 1]; c.el[c.count - 1] = t; }
        merged += memcmp(&a, &c, sizeof a) != 0;
        canon(&c, targets, no_alpha, stencil, inputs);
        CHECK(!memcmp(&b, &c, sizeof b));
    }
    printf("%u pairs of different states with the same form\n", merged);
    return merged > 300000 ? 0 : __LINE__;
}
