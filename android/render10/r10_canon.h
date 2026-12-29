/* One form for pipeline states that draw the same (r10_vulkan.c canon_recipe). The game leaves settings behind that nothing reads:
 * stencil operations with the stencil test off, blend factors with blending off, an alpha write mask on a target without alpha, a
 * slope bias of -0.0, vertex elements the shader does not declare. See tests/test_r10_canon.c. */
#ifndef R10_CANON_H
#define R10_CANON_H      /* include r10.h first */

/* Bit i of `no_alpha`: colour target i has no alpha channel. */
static inline void r10_canon_blend(r10_blend_desc *b, uint32_t targets, uint32_t no_alpha)
{
    uint32_t blends = 0, alpha = 0;
    b->alpha_to_coverage = 0;       /* never passed on */
    for (uint32_t i = 0; i < 8; ++i) {
        b->mask[i] = i < targets ? b->mask[i] & (no_alpha >> i & 1 ? 7 : 15) : 0;
        b->enable[i] = b->enable[i] && b->mask[i];
        blends |= b->enable[i];
        alpha |= b->enable[i] && (b->mask[i] & 8);
    }
    if (!blends) { b->src = D3D10_BLEND_ONE; b->dst = D3D10_BLEND_ZERO; b->op = D3D10_BLEND_OP_ADD; }
    if (!alpha) { b->src_alpha = D3D10_BLEND_ONE; b->dst_alpha = D3D10_BLEND_ZERO; b->op_alpha = D3D10_BLEND_OP_ADD; }
}

/* `stencil`: the depth target has a stencil part. The stencil reference is dynamic. */
static inline void r10_canon_depth(r10_depth_desc *z, int stencil)
{
    static const r10_stencil_op_desc keep = { 1, 1, 1, D3D10_COMPARISON_ALWAYS };
    if (z->depth_enable) { z->depth_enable = 1; z->depth_write_mask = z->depth_write_mask != 0; }
    else { z->depth_write_mask = 0; z->depth_func = D3D10_COMPARISON_LESS; }
    if (z->stencil_enable && stencil) z->stencil_enable = 1;
    else { z->stencil_enable = 0; z->stencil_read_mask = z->stencil_write_mask = 0xFF; z->front = z->back = keep; }
    z->pad[0] = z->pad[1] = 0;
}

/* The scissor rectangle is dynamic; it covers the target when the game's scissor test is off. */
static inline void r10_canon_raster(r10_raster_desc *r)
{
    if (!r->depth_bias && r->slope_scaled_depth_bias == 0.0f) r->slope_scaled_depth_bias = r->depth_bias_clamp = 0.0f;   /* also -0.0 */
    r->front_ccw = r->front_ccw != 0;
    r->depth_clip = r->depth_clip != 0;
    r->scissor = r->multisample = r->antialiased_line = 0;
}

/* The elements the vertex shader declares (bit = register), by register; strides of the buffers they read, 0 for the others. */
static inline void r10_canon_inputs(r10_element *el, uint32_t *count, uint32_t *strides, uint32_t inputs)
{
    uint32_t n = 0, slots = 0;
    for (uint32_t i = 0; i < *count; ++i) {
        r10_element e = el[i];
        if (e.location >= 32 || !(inputs >> e.location & 1)) continue;
        e.instanced = e.instanced != 0;
        e.step = 0;                 /* never passed on */
        uint32_t at = n++;
        for (; at && el[at - 1].location > e.location; --at) el[at] = el[at - 1];
        el[at] = e;
        slots |= 1u << e.slot;
    }
    if (n < *count) memset(el + n, 0, (*count - n) * sizeof *el);
    *count = n;
    for (uint32_t s = 0; s < R10_VB_SLOTS; ++s) if (!(slots >> s & 1)) strides[s] = 0;
}
#endif
