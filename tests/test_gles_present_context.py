"""P0: the GLES present must swap with its context current after the frame limiter slept.

r10_pace_frame() waits for the FPS deadline inside void_blocking_begin(), which gives up the guest
machine; threads.c then releases the GL context of that thread (d3d_gl_thread_release). EGL 1.5
3.10.3: swapping a surface that is not bound to the calling thread's current context is
EGL_BAD_SURFACE. The frame was lost and every failure recreated the window surface (RMX3371: 463
failures in 60 s, POCO X3 NFC: 662). The production gl_current, d3d_gl_thread_release,
follow_window and gles_present of android/render10/r10_gles.c run here against an EGL model that
follows that rule.
"""
import json
from pathlib import Path
import subprocess
import unittest

from tests.host_environment import CLANG, environment
from tests.test_mobile_shaders import function
from tools import build_shaderlib10 as shaderlib

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/gles-present-context"

HARNESS = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned GLuint, GLenum; typedef int GLint; typedef float GLfloat; typedef unsigned char GLboolean;
typedef void *EGLDisplay, *EGLContext, *EGLSurface, *EGLConfig, *EGLNativeWindowType;
typedef int EGLint; typedef unsigned EGLBoolean;
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_SUCCESS 0x3000
#define EGL_BAD_SURFACE 0x300D
#define EGL_BAD_NATIVE_WINDOW 0x300B
#define EGL_CONTEXT_LOST 0x300E
#define EGL_SWAP_BEHAVIOR 0x3093
#define EGL_BUFFER_PRESERVED 0x3094
#define EGL_BUFFER_DESTROYED 0x3095
#define GL_TRUE 1
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR 0x1800
#define GL_SCISSOR_TEST 0x0C11
#define GL_DEPTH_TEST 0x0B71
#define GL_STENCIL_TEST 0x0B90
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_LINEAR 0x2601
#define GL_TRIANGLES 0x0004
#define DXGI_STATUS_OCCLUDED_ 0x087A0001u
#define R10_DIRTY_ALL 0xFFFFFFFFu
static unsigned logs, bad_surface_logs, new_surfaces, fatals;
#define R10_LOG(...) (++logs, printf("[r10] " __VA_ARGS__), printf("\n"))
static void void_fatal(const char *fmt, ...) { (void)fmt; ++fatals; }

/* EGL model of one game thread: a context is current on it with one surface, or nothing is. */
static int ctx_storage, pbuffer_storage, window_storage[64], next_window;
static EGLContext current_context; static EGLSurface current_surface; static EGLint egl_error = EGL_SUCCESS;
static unsigned swaps, swap_failures, destroyed, presented, behavior_queries;
static int fail_next_swap; static EGLint swap_error = EGL_BAD_SURFACE;
static EGLBoolean eglMakeCurrent(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext c)
{ (void)d; (void)read; current_context = c; current_surface = c ? draw : EGL_NO_SURFACE; return 1; }
static EGLContext eglGetCurrentContext(void) { return current_context; }
static EGLint eglGetError(void) { EGLint e = egl_error; egl_error = EGL_SUCCESS; return e; }
static EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s) { (void)d; (void)s; ++destroyed; return 1; }
static EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *a)
{ (void)d; (void)c; (void)w; (void)a; ++new_surfaces; return &window_storage[next_window++ & 63]; }
static EGLBoolean eglSwapInterval(EGLDisplay d, EGLint i) { (void)d; (void)i; return 1; }
static EGLBoolean eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint a, EGLint *v)
{
    (void)d; (void)s;
    if (a == EGL_SWAP_BEHAVIOR) { ++behavior_queries; *v = EGL_BUFFER_DESTROYED; }
    else *v = a == EGL_WIDTH ? 2400 : 1080;
    return 1;
}
static EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s)
{
    (void)d;
    if (fail_next_swap || current_context == EGL_NO_CONTEXT || current_surface != s) {
        fail_next_swap = 0; egl_error = current_context == EGL_NO_CONTEXT || current_surface != s ? EGL_BAD_SURFACE : swap_error; ++swap_failures; return 0;
    }
    ++swaps; return 1;
}
static void glBindFramebuffer(GLenum t, GLuint f) { (void)t; (void)f; }
static void glInvalidateFramebuffer(GLenum t, GLint n, const GLenum *a) { assert(0 && "discard disabled"); }
static void glDisable(GLenum c) { (void)c; }
static void glDisablei(GLenum c, GLuint i) { (void)c; (void)i; }
static void glColorMaski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)i; (void)r; (void)g; (void)b; (void)a; }
static void glViewport(GLint x, GLint y, GLint w, GLint h) { (void)x; (void)y; (void)w; (void)h; }
static void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; }
static void glClear(GLenum m) { (void)m; }
static void glUseProgram(GLuint p) { (void)p; }
static void glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { (void)l; (void)a; (void)b; (void)c; (void)d; }
static void glActiveTexture(GLenum t) { (void)t; }
static void glBindTexture(GLenum t, GLuint i) { (void)t; (void)i; }
static void glBindSampler(GLuint u, GLuint s) { (void)u; (void)s; }
static void glTexParameteri(GLenum t, GLenum p, GLint v) { (void)t; (void)p; (void)v; }
static void glDrawArrays(GLenum m, GLint f, GLint c) { (void)m; (void)f; (void)c; }
static GLenum glGetError(void) { return 0; }

/* Window bookkeeping of android_main.c: one live window, the serial changes when Android replaces it. */
static uint32_t window_serial = 1; static int window_object;
static void *void_android_window_current(uint32_t *serial, int wait) { (void)wait; *serial = window_serial; return &window_object; }
static void void_android_window_ack(uint32_t serial) { (void)serial; }
static void void_blocking_begin(void) {}
static void void_blocking_end(void) {}
/* threads.c Loans (2026-11-20): the urgent audio producer never touches the lender's GL context. */
static void void_machine_lend_begin(void) {}
static void void_machine_lend_end(void) {}
static int r10_swap_interval(void) { return 1; }
static int r10_env_int(const char *name, int fallback, int lo, int hi) { return fallback; }
static uint64_t gl_journal_flush_at;
static int gl_journal_dirty, journal_flushes;
static void r10_gles_journal_pause(void) { ++journal_flushes; gl_journal_dirty = 0; }

typedef struct { struct { uint32_t wait_us; } stats; uint64_t frame; struct { uint32_t dirty; } st; } r10_device;
typedef struct { struct { uint32_t width, height; } desc; void *be; } r10_resource;
typedef struct { GLuint id; } gl_res;
static gl_res *res_be(r10_resource *r) { return (gl_res *)r->be; }
static void r10_fit(uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{ (void)sw; (void)sh; *x = 0; *y = 0; *w = (int32_t)dw; *h = (int32_t)dh; }
static void gpu_timer_frame(r10_device *d, int begin) { (void)d; (void)begin; }
static void ring_next_segment(void) {}
static void r10_note_present(void) { ++presented; }
static void report_program_reuse(uint64_t frame) { (void)frame; }
/* r10_failure.c: the renderer failure policy (production parks the thread; here it is counted). */
static unsigned reported_lost, reported_start;
static void r10_renderer_failed(int lost, const char *reason) { (void)reason; if (lost) ++reported_lost; else ++reported_start; }
static int r10_renderer_has_presented(void) { return presented != 0; }
static uint64_t clock_ns;
static uint64_t r10_now_ns(void) { return clock_ns += 1000; }
static uint32_t bound_fbo; static struct { int valid; } applied; static GLuint present_program; static GLint present_rect_loc;
/* gles_draw's binding shadow (2026-11-25): every other entry point forgets it through gl_current(). */
static struct { int valid; } draw_shadow;
static unsigned flush_gen;

static EGLDisplay egl_display = (EGLDisplay)&ctx_storage;
static EGLContext egl_context = (EGLContext)&ctx_storage;
static EGLSurface egl_surface = EGL_NO_SURFACE, egl_pbuffer = (EGLSurface)&pbuffer_storage;
static EGLConfig egl_config;
static uint32_t egl_window_serial;

void d3d_gl_thread_release(void);
/* The frame limiter: a sleep inside void_blocking_begin hands the machine over (threads.c machine_release). */
static int limiter_sleeps;
static void r10_pace_frame(void) { if (limiter_sleeps) d3d_gl_thread_release(); }

/* PRODUCTION */

int main(void)
{
    r10_device device; memset(&device, 0, sizeof device);
    gl_res texture = { 7 };
    r10_resource back = { { 2400, 1080 }, &texture };
    /* A frame whose limiter does not sleep keeps its context. */
    draw_shadow.valid = 1;
    assert(gles_present(&device, &back, 1) == 0);
    assert(!draw_shadow.valid && "the present pass binds its own program and texture: draws must rebind");
    assert(swaps == 1 && swap_failures == 0 && new_surfaces == 1);
    /* Frames at the FPS cap sleep before the swap. */
    limiter_sleeps = 1;
    for (int frame = 0; frame < 120; ++frame) assert(gles_present(&device, &back, 1) == 0);
    printf("swaps=%u failures=%u surfaces=%u logs=%u\n", swaps, swap_failures, new_surfaces, logs);
    assert(swap_failures == 0 && "the swap after the limiter sleep must have the context current (EGL_BAD_SURFACE)");
    assert(swaps == 121 && new_surfaces == 1 && destroyed == 0 && "a lost swap recreated the window surface");
    assert(fatals == 0 && logs == 2 && behavior_queries == 1);
    /* Android replaces the window: exactly one new surface, and swaps continue. */
    ++window_serial;
    gl_journal_dirty = 1;
    clock_ns += 5000000000ull;
    for (int frame = 0; frame < 10; ++frame) assert(gles_present(&device, &back, 1) == 0);
    assert(swaps == 131 && swap_failures == 0 && new_surfaces == 2 && destroyed == 1);
    assert(behavior_queries == 2 && journal_flushes == 1);
    assert(presented == 131);
    fail_next_swap = 1;
    gles_present(&device, &back, 1);
    assert(swap_failures == 1 && presented == 131);
    gles_present(&device, &back, 1);
    assert(swaps == 132 && presented == 132);
    assert(reported_lost == 0 && reported_start == 0 && "a lost frame is no renderer failure");
    /* The launcher's renderer failure policy: a lost context ends the start as a device loss. */
    swap_error = EGL_CONTEXT_LOST; fail_next_swap = 1;
    gles_present(&device, &back, 1);
    assert(reported_lost == 1 && reported_start == 0);
    printf("PASS gles_present keeps its context across the limiter sleep\n");
    return 0;
}
'''


class GlesPresentContextTest(unittest.TestCase):
    def test_clip_sources_submitted_to_gl(self):
        vs = """#version 320 es
#extension GL_EXT_clip_cull_distance : require
out float gl_ClipDistance[1];
layout(location = 3) in vec4 pos;
layout(location = 15) out vec4 o15;
layout(location = 0) flat out uvec4 bs_o0;
#define o0 bs_o0.xy
void main()
{
    gl_Position = o15 = pos;
    o0 = uvec2(1u);
    gl_ClipDistance[0] = o15.x;
}
"""
        ps = """#version 320 es
precision highp float;
precision highp int;
layout(location = 15) in vec4 v15;
layout(location = 0) flat in uvec4 bs_v0;
#define v0 bs_v0.xy
layout(location = 0) out vec4 color;
void main() { color = v15 + vec4(float(v0.x)); }
"""
        packed_vs, _ = shaderlib.es_device_variants(vs)
        packed_ps, _ = shaderlib.es_device_variants(ps, pixel=True)
        source = (ROOT / "android/render10/r10_gles.c").read_text(encoding="utf-8")
        functions = [function(source, signature) for signature in (
            "static char *clip_stage_body(", "static const char *init_clip_distance(",
            "static GLuint compile(", "static GLuint compile_null_fragment(",
            "static int emulate_program_clip(", "static GLuint compile_game_shader(",
            "static const char *program_cache_path(")]
        harness = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include @HEADER@
typedef unsigned GLenum, GLuint;
typedef int GLsizei;
enum { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, VOID_PERF_SHADER_COMPILE };
static struct { int clip_distance, max_units; } caps = {1, 32};
static char *clip_fragment_test;
static int debug, gl_warm_thread;
static uint64_t foreground_compiles, foreground_compile_ns;
static r10_lib_shader vs = { .hash = 1, .type = 1, .flags = R10_LIB_CLIP_DISTANCE },
                      ps = { .hash = 2 }, plain_vs = { .hash = 3, .type = 1 };
static const char program_cache_dir[] = "ShaderCache";
static uint64_t program_driver_key = 57;
static uint64_t r10_shaderlib_key(void) { return 86; }
const r10_lib_shader *r10_shaderlib_by_hash(uint64_t hash, int type)
{ return !type ? NULL : hash == vs.hash ? &vs : hash == plain_vs.hash ? &plain_vs : NULL; }
uint32_t r10_shaderlib_count(void) { return 1; }
static const r10_lib_shader *r10_shaderlib_shader(uint32_t index) { return &vs; }
static char *r10_shaderlib_glsl(const r10_lib_shader *lib) { return _strdup(lib->type ? @VS@ : @PS@); }
static int r10_env_int(const char *name, int d, int lo, int hi) { return debug; }
static int shader_texture_cb0(const r10_lib_shader *lib) { return 0; }
static uint64_t r10_now_ns(void) { return 0; }
static void void_perf_add(int id, uint64_t time, unsigned count) {}
static GLuint compile_sources(GLenum stage, GLsizei n, const char *const *parts, const char *what)
{
    fputc('\f', stdout);
    for (int i = 0; i < n; ++i) fputs(parts[i], stdout);
    return 1;
}
@FUNCTIONS@
int main(void)
{
    init_clip_distance();
    assert(!emulate_program_clip(&vs));
    compile_game_shader(&vs, 0);
    compile_game_shader(&ps, 0);
    caps.clip_distance = 0;
    debug = 134217728;
    init_clip_distance();
    assert(!emulate_program_clip(&vs));
    compile_game_shader(&vs, 0);
    char qa_color[1280], qa_depth[1280], qa_plain[1280], path[1280];
    assert(program_cache_path(qa_color, vs.hash, ps.hash));
    assert(program_cache_path(qa_depth, vs.hash, 0));
    assert(program_cache_path(qa_plain, plain_vs.hash, ps.hash));
    debug = 0;
    init_clip_distance();
    assert(emulate_program_clip(&vs) && !emulate_program_clip(&plain_vs));
    assert(strcmp(qa_color, program_cache_path(path, vs.hash, ps.hash)) != 0);
    assert(strcmp(qa_depth, program_cache_path(path, vs.hash, 0)) != 0);
    assert(strcmp(qa_plain, program_cache_path(path, plain_vs.hash, ps.hash)) == 0);
    compile_game_shader(&vs, 1);
    compile_game_shader(&ps, 1);
    compile_null_fragment(1);
    compile_game_shader(&ps, emulate_program_clip(&plain_vs));
    free(clip_fragment_test);
    return 0;
}
'''
        header = (ROOT / "android/render10/r10_shaderlib.h").as_posix()
        harness = harness.replace("@HEADER@", json.dumps(header)).replace("@FUNCTIONS@", "\n".join(functions))
        harness = harness.replace("@VS@", json.dumps(packed_vs)).replace("@PS@", json.dumps(packed_ps))
        _, hw_vs, hw_ps, qa_vs, clip_vs, clip_ps, depth, plain_ps = self.run_harness(harness).split("\f")
        old_body = packed_vs.split("\n#if 0 // BS_CLIP_FALLBACK\n")[0].split("\n", 1)[1]
        self.assertEqual(qa_vs, "#version 320 es\n#define BS_CB0_UNIT 31\n" + old_body)
        self.assertEqual(hw_vs, qa_vs.replace("#define BS_CB0_UNIT", "#define BS_CLIP_DISTANCE\n#define BS_CB0_UNIT"))
        self.assertEqual(plain_ps, ps.replace("#version 320 es\n", "#version 320 es\n#define BS_CB0_UNIT 30\n"))
        self.assertEqual(hw_ps, plain_ps.replace("#define BS_CB0_UNIT", "#define BS_CLIP_DISTANCE\n#define BS_CB0_UNIT"))
        self.assertIn("layout(location = 3) in vec4 pos;", clip_vs)
        self.assertIn("layout(location = 0) out vec4 color;", clip_ps)
        self.assertIn("out vec4 bs_link_reg15;", clip_vs)
        self.assertIn("in vec4 bs_link_reg15;", clip_ps)
        self.assertIn("flat out uvec4 bs_link_reg0;", clip_vs)
        self.assertIn("flat in uvec4 bs_link_reg0;", clip_ps)
        self.assertNotIn("location = 15", clip_vs + clip_ps)
        self.assertIn("out highp float bs_clip_distances;", clip_vs)
        self.assertIn("bs_clip_distances = o15.x;", clip_vs)
        self.assertNotIn("gl_ClipDistance", clip_vs)
        for fragment in (clip_ps, depth):
            self.assertIn("in highp float bs_clip_distances;", fragment)
            self.assertIn("if (bs_clip_distances < 0.0) discard;", fragment)
        self.assertIn("bs_clip_test(); bs_unclipped_main();", clip_ps)
        self.assertIn("void main() { bs_clip_test(); }", depth)
        glslc = shaderlib.SHADER_TOOLS / "glslc.exe"
        for stage, text in (("vert", clip_vs), ("frag", clip_ps), ("frag", depth)):
            result = subprocess.run([str(glslc), "--target-env=opengl", "-fauto-map-locations",
                                     "-fshader-stage=" + stage, "-o", "-", "-"],
                                    input=text.encode(), capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr.decode())

    def test_precompiled_programs_load_before_cold_links(self):
        source = (ROOT / "android/render10/r10_gles.c").read_text(encoding="utf-8")
        start = source.index("static struct warm_program {")
        declarations = source[start:source.index("static FILE *gl_journal_file;", start)]
        declarations += "\n".join(function(source, name) for name in (
            "static unsigned gl_pair_hash(", "static int gl_pair_insert(", "static int gl_pair_valid("))
        # The background worker's state (2026-11-25); its thread body is replaced by the model below.
        worker_start = source.index("static struct {\n    r10_warm_pair *pairs;")
        declarations += source[worker_start:source.index("static void *gl_warm_worker(void *arg)", worker_start)]
        warmup = function(source, "static void warm_programs(void)\n{")
        harness = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef int pthread_t;
static int workers_started;
static void *gl_warm_worker(void *arg) { return arg; }
static int pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg)
{ (void)attr; (void)fn; (void)arg; *t = 1; ++workers_started; return 0; }
static int warmup_released;
static void r10_shaderlib_warmup_release(void) { ++warmup_released; }
typedef unsigned GLuint;
typedef struct { uint64_t vs, ps; } r10_warm_pair;
typedef struct { const unsigned char *pairs; unsigned pair_count; } r10_warmup;
typedef struct { int unused; } r10_lib_shader;
static const r10_warm_pair pairs[] = {{1, 0}, {2, 0}, {3, 0}};
static const r10_lib_shader shader;
static uint64_t clock_ns, pause_state;
static int preload_option, preload, link_count, pause_on_link;
static char linked[4];
static uint64_t void_audio_pause_state(void) { return pause_state; }
static void void_machine_lend_begin(void) {}
static void void_machine_lend_end(void) {}
static void gl_journal_open(void) {}
static const char program_cache_dir[] = "ShaderCache";
enum { R10_WARM_MAX=4, R10_DEBUG_RECORD_WARMUP=1, R10_DEBUG_NO_WARMUP=2 };
#define R10_LOG(...) ((void)0)
static uint64_t r10_now_ns(void) { return clock_ns; }
static int r10_env_int(const char *name, int fallback, int lo, int hi)
{
    if (!strcmp(name, "BIOSHOCK_R10_DEBUG")) return fallback;
    if (!strcmp(name, "PORT_OPTION_SHADER_PRELOAD"))
        return preload_option < 0 ? fallback : preload_option;
    assert(!strcmp(name, "BIOSHOCK_R10_PRELOAD"));
    preload = fallback;
    return preload;
}
static int r10_shaderlib_warmup(r10_warmup *seed)
{
    *seed = (r10_warmup){(const unsigned char *)pairs, sizeof pairs / sizeof *pairs};
    return 1;
}
static uint32_t r10_shaderlib_count(void) { return 1; }
static const r10_lib_shader *r10_shaderlib_by_hash(uint64_t hash, int type) { return hash ? &shader : NULL; }
static const char *program_cache_path(char path[1280], uint64_t vs, uint64_t ps)
{
    path[0] = (char)('0' + vs);
    path[1] = 0;
    return path;
}
static GLuint load_program_binary(const char *path) { return path[0] == '3' ? 33 : 0; }
static GLuint null_fragment[2] = { 10, 12 };
static int emulate_program_clip(const r10_lib_shader *vs) { return 1; }
static GLuint warm_shader(const r10_lib_shader *lib, GLuint *stages, int clip, unsigned *compiled)
{ assert(clip); ++*compiled; return (stages[clip] = 20); }
static GLuint link_program(GLuint vs, GLuint ps, const char *what, const char *cache)
{
    assert(*cache != '3' && vs == 20 && ps == 12 && link_count < 4);
    linked[link_count++] = *cache;
    clock_ns += preload ? 3000000000ull : 4000000000ull;
    if (pause_on_link) pause_state = 1;
    return 10 + (*cache - '0');
}
static void save_program_binary(GLuint id, const char *path) { assert(id == 10 + (*path - '0')); }
static void glDeleteShader(GLuint id) { assert(id == 20); }
@WARMUP@
int main(void)
{
    /* Explicitly disabled: load binaries only and leave cold pairs to the background worker. */
    uint32_t done, total;
    preload_option = 0;
    _putenv("BIOSHOCK_R10_WARM_THREADS=1");
    warm_programs();
    assert(warmed_count == 1 && warmed[0].id == 33);
    assert(!link_count);
    assert(workers_started == 1 && gl_warm.count == 3 && gl_warm.pairs[0].vs == 1 && warmup_released == 1);
    assert(gles_warm_progress(&done, &total) && total == 3);
    /* BIOSHOCK_R10_WARM_THREADS=0 (QA): the old startup links after the binaries. */
    warmed_count = 0;
    free(gl_warm.pairs);
    gl_warm.pairs = NULL;
    _putenv("BIOSHOCK_R10_WARM_THREADS=0");
    warm_programs();
    assert(warmed_count == 2 && warmed[0].id == 33 && warmed[1].id == 11);
    assert(workers_started == 1 && warmup_released == 2);
    assert(link_count == 1 && linked[0] == '1' && clock_ns == 4000000000ull);
    assert(!gles_warm_progress(&done, &total));
    /* A learned pair comes first. The next one is also in the seed and must be linked once.
     * Each link takes 3 s, so no third cold link may start at the 6 s deadline. */
    _putenv("BIOSHOCK_R10_WARM_THREADS=1");
    preload_option = -1; /* No launcher value: link priority pairs by default. */
    gl_journal[0] = (r10_warm_pair){4, 0};
    gl_journal[1] = (r10_warm_pair){1, 0};
    gl_journal_count = 2;
    warmed_count = link_count = clock_ns = 0;
    warm_programs();
    assert(workers_started == 2 && warmup_released == 3 && gl_warm.count == 4);
    assert(gl_warm.pairs[0].vs == 4 && gl_warm.pairs[1].vs == 1);
    assert(gl_warm.pairs[2].vs == 2 && gl_warm.pairs[3].vs == 3);
    assert(warmed_count == 3 && warmed[0].id == 33 && warmed[1].id == 14 && warmed[2].id == 11);
    assert(link_count == 2 && linked[0] == '4' && linked[1] == '1' && clock_ns == 6000000000ull);
    assert(gles_warm_progress(&done, &total) && done == 2 && total == 4);
    free(gl_warm.pairs);
    /* A pause inside the GL driver finishes this pair but defers the next one. */
    gl_warm.pairs = NULL;
    preload_option = 1;
    pause_on_link = 1;
    warmed_count = link_count = clock_ns = 0;
    warm_programs();
    assert(pause_state && link_count == 1 && linked[0] == '4' && clock_ns == 3000000000ull);
    assert(warmed_count == 2 && warmed[0].id == 33 && warmed[1].id == 14);
    assert(gles_warm_progress(&done, &total) && done == 1 && total == 4);
    free(gl_warm.pairs);
    gl_warm.pairs = NULL;
    warmed_count = link_count = clock_ns = 0;
    warm_programs();
    assert(!warmed_count && !link_count && !clock_ns);
    free(gl_warm.pairs);
    puts("PASS GLES binary warmup precedes cold links");
    return 0;
}
'''
        self.assertIn("PASS GLES binary warmup precedes cold links",
                      self.run_harness(harness.replace("@WARMUP@", declarations + warmup)))

    def test_invalid_gpu_durations_never_reach_frame_stats(self):
        source = (ROOT / "android/render10/r10_gles.c").read_text(encoding="utf-8")
        timer = function(source, "static void gpu_timer_frame(r10_device *d, int end)\n{")
        begin = source.index("static GLuint gpu_timer[4];")
        declarations = source[begin:source.index(timer, begin)]
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef unsigned GLuint, GLenum;
typedef int GLint;
typedef uint64_t GLuint64;
typedef struct { struct { unsigned gpu_us, gpu_frames; } stats; } r10_device;
static unsigned available = 1;
static int disjoint, reads;
static uint64_t sample = 2000000;
static void glGenQueries(int n, GLuint *q) { for (int i = 0; i < n; ++i) q[i] = i + 1; }
static void glBeginQuery(GLenum target, GLuint id) { assert(id); }
static void glEndQuery(GLenum target) {}
static void glGetQueryObjectuiv(GLuint query, GLenum pname, GLuint *value) { *value = available; }
static void glGetIntegerv(GLenum pname, GLint *value) { *value = disjoint; disjoint = 0; }
static void get_result(GLuint query, GLenum pname, GLuint64 *value) { ++reads; *value = sample; }
static void (*gl_query_u64)(GLuint, GLenum, GLuint64 *) = get_result;
@TIMER@
static void frame(r10_device *d) { gpu_timer_frame(d, 0); gpu_timer_frame(d, 1); }
int main(void)
{
    r10_device device = {0};
    for (int i = 0; i < 3; ++i) frame(&device);
    available = 0;
    disjoint = 1;
    frame(&device);
    assert(reads == 0 && !disjoint);
    available = 1;
    for (int i = 0; i < 4; ++i) frame(&device);
    assert(reads == 0 && device.stats.gpu_frames == 0);
    sample = UINT64_MAX;
    frame(&device);
    assert(reads == 1 && device.stats.gpu_frames == 0);
    sample = 2000000;
    frame(&device);
    assert(reads == 2 && device.stats.gpu_frames == 1 && device.stats.gpu_us == 2000);
    puts("PASS disjoint and invalid GPU durations discarded");
    return 0;
}
'''
        self.assertIn("PASS disjoint and invalid GPU durations discarded",
                      self.run_harness(harness.replace("@TIMER@", declarations + timer)))

    def test_swap_after_limiter_sleep_has_context(self):
        source = (ROOT / "android/render10/r10_gles.c").read_text(encoding="utf-8").replace("\r\n", "\n")
        present = function(source, "static uint32_t gles_present(")
        # The harness models the sleep in r10_pace_frame; the swap must follow it.
        self.assertLess(present.index("r10_pace_frame();"), present.index("eglSwapBuffers("))
        production = "\n".join([
            source[source.index("static int window_swap_queried,"):source.index("static uint64_t cleartime_now_ns(")],
            function(source, "static void gl_current_preserve_bindings(void)"),
            function(source, "static void gl_current(void)"),
            function(source, "void d3d_gl_thread_release(void)"),
            function(source, "static int follow_window(void)"),
            present,
        ])
        self.assertIn("PASS gles_present keeps its context",
                      self.run_harness(HARNESS.replace("/* PRODUCTION */", production)))

    def run_harness(self, harness):
        OUT.mkdir(parents=True, exist_ok=True)
        probe = OUT / "probe.c"
        probe.write_text(harness, encoding="utf-8")
        env, linker = environment("x64")
        obj, binary = OUT / "probe.obj", OUT / "probe.exe"
        for command in ([str(CLANG), "/nologo", "/Od", "/W3", "/std:c11", "/clang:--target=x86_64-pc-windows-msvc",
                         "-Wno-pointer-bool-conversion", "-Wno-unused-function", "/c", str(probe), "/Fo" + str(obj)],
                        [str(linker), "/nologo", str(obj), "/OUT:" + str(binary)],
                        [str(binary)]):
            result = subprocess.run(command, capture_output=True, text=True, env=env, timeout=120)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout


if __name__ == "__main__":
    unittest.main()
