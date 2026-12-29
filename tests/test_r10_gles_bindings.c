/* Run the actual constant buffer ring selection against a tiny mock driver.
 * The first buffer changes per draw, the second is shared by the batch. */
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#define VOID_COM_H
typedef struct { int unused; } void_com_object, void_com_class;
#include "r10.h"
#include "r10_shaderlib.h"

typedef unsigned GLuint, GLenum, EGLSurface;
typedef int GLsizei, GLsizeiptr, GLintptr;
static struct { int max_units, max_draw_buffers; } caps;
enum { EGL_NO_CONTEXT, EGL_NO_SURFACE, GL_TEXTURE0, GL_UNIFORM_BUFFER, RING_SEGMENTS = 4,
       ring_buffer, GL_TEXTURE_BUFFER, ubo_align = 16, egl_context, egl_surface, egl_pbuffer };
static GLuint cb0_textures[2];
static unsigned current, acquisitions, binds[2], offset[2], writes, ring_generation = 1;
static uint8_t bytes[32768];
static const r10_lib_ubo ubos[] = {{0, 0}, {1, 1}};
const uint8_t *r10_lib = (const uint8_t *)ubos;
r10_device *r10_dev;
#define eglGetCurrentContext() current
#define eglMakeCurrent(d, s, r, c) (assert((s) == egl_surface), ++acquisitions, current = (c), 1)
#define void_fatal(...) abort()
#define glActiveTexture(...) ((void)0)
#define glBindTexture(...) abort()
#define glTexBufferRange(...) abort()
#define upload_level(...) ((void)0)
#define glGenBuffers(n, p) (*(p) = 7)
#define glBindBuffer(...) ((void)0)
#define glBufferData(...) ((void)0)
#define glBufferSubData(...) (++writes)
#define GPTR(x) ((void *)(uintptr_t)(x))
#define r10_buffer_shadow(...) NULL
static unsigned blend_on, blend_off, masks, factors;
static GLuint bound_fbo;
#define bind_targets(...) ((void)0)
#define glEnablei(cap, i) (blend_on |= 1u << (i))
#define glDisablei(cap, i) (blend_off |= 1u << (i))
#define glColorMaski(i, r, ...) ((void)(r), masks |= 1u << (i))
#define glBlendFuncSeparatei(...) ((void)0)
#define glBlendEquationSeparatei(...) ((void)0)
#define glEnable(...) ((void)0)
#define glDisable(...) ((void)0)
#define glBlendColor(...) (++factors)
static unsigned used;
static unsigned ring_alloc(unsigned n, unsigned align)
{
    unsigned at = used;
    used += n;
    assert(!(at % align) && used <= sizeof bytes);
    return at;
}
static void ring_write(unsigned at, const void *p, unsigned n) { memcpy(bytes + at, p, n); }
static void glBindBufferRange(unsigned target, unsigned binding, unsigned buffer, unsigned at, unsigned n)
{
    assert(target == GL_UNIFORM_BUFFER && buffer == ring_buffer && n == 16 && binding < 2);
    ++binds[binding];
    offset[binding] = at;
}
#include "bindings.inc"

static void check_blend(r10_device *d)
{
    r10_state_object blend = {0};
    r10_view targets[3] = {0};
    caps.max_draw_buffers = 8;
    d->st.blend = &blend;
    blend.d.blend.enable[0] = 1;
    d->st.rtv_count = 1;
    d->st.rtv[0] = &targets[0];
    d->st.dirty = R10_DIRTY_TARGETS;
    mock_draw(d);
    assert(masks == 1 && blend_on == 1 && !blend_off && factors == 1);
    masks = blend_on = 0;
    d->st.dirty = R10_DIRTY_BLEND_FACTOR;
    mock_draw(d);
    assert(!masks && !blend_on && !blend_off && factors == 2);
    d->st.rtv_count = 3;
    d->st.rtv[2] = &targets[2];
    d->st.dirty = R10_DIRTY_TARGETS;
    mock_draw(d);
    assert(masks == 5 && blend_on == 1 && blend_off == 4);
    masks = blend_on = blend_off = 0;
    d->st.rtv_count = 0;
    d->st.dirty = R10_DIRTY_TARGETS;
    mock_draw(d);
    assert(!masks && !blend_on && !blend_off);
}

int main(void)
{
    r10_device d = {0};
    gl_shader shader = {0};
    r10_lib_shader lib = {.ubo_count = 2};
    r10_shader vs = {.lib = &lib, .be = &shader};
    uint32_t value[2][4] = {{0}, {1234}};
    gl_res a = {.data = (uint8_t *)value[0]}, b = {.data = (uint8_t *)value[1]}, geom = {.id = 7};
    r10_resource first = {.desc = {.dim = R10_DIM_BUFFER, .width = 16, .bind = D3D10_BIND_CONSTANT_BUFFER}, .be = &a};
    r10_resource second = first, vb = {.desc = {.dim = R10_DIM_BUFFER, .bind = D3D10_BIND_VERTEX_BUFFER}, .be = &geom};
    second.be = &b;
    d.st.vs.cb[0] = &first;
    d.st.vs.cb[1] = &second;
    for (unsigned i = 1; i <= 1000; ++i) {
        current = 0;
        gles_resource_update(&d, &first, 0, 0, 0, 0, 4, 1, 1, &i, 4, 4);
        assert(!current);
        vb.desc.usage = i % 2 ? D3D10_USAGE_DYNAMIC : D3D10_USAGE_DEFAULT;
        gles_resource_update(&d, &vb, 0, 0, 0, 0, 4, 1, 1, &i, 4, 4);
        assert(current == egl_context);
        if (!draw_shadow.valid) draw_shadow_forget();
        bind_constant_buffers(&d.st.vs, &vs);
        assert(!memcmp(bytes + offset[0], &i, 4));
        assert(!memcmp(bytes + offset[1], value[1], 16));
        draw_shadow.valid = 1;
    }
    assert(acquisitions == 1000 && writes == 1000 && binds[0] == 1000 && binds[1] == 1);
    assert(draw_shadow.valid);
    r10_layout l = {0};
    draw_shadow.layout = &l;
    gles_layout_destroy(&d, &l);
    assert(!draw_shadow.layout);
    vb.desc.dim = R10_DIM_TEXTURE2D;
    gles_resource_update(&d, &vb, 0, 0, 0, 0, 4, 1, 1, &used, 4, 4);
    assert(!draw_shadow.valid);
    draw_shadow_forget();
    bind_constant_buffers(&d.st.vs, &vs);
    assert(binds[0] == 1001 && binds[1] == 2);
    check_blend(&d);
    ring_generation += RING_SEGMENTS;
    bind_constant_buffers(&d.st.vs, &vs);
    assert(binds[0] == 1002 && binds[1] == 3);
    puts("PASS: 1000 changing UBO ranges, 1 shared binding, texture and layout invalidation, sparse render targets");
}
