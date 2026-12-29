"""Run production program lookup/retirement against a deterministic GL lifetime model."""
from pathlib import Path
import subprocess
import unittest

from tests.host_environment import CLANG, environment
from tests.test_mobile_shaders import function

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/gles-program-reuse"


class GlesProgramReuseTest(unittest.TestCase):
    def test_shader_recreation_eviction_duplicates_and_shutdown(self):
        source = (ROOT / "android/render10/r10_gles.c").read_text(encoding="utf-8")
        declarations = source[source.index("typedef struct gl_program {"):source.index("static GLuint null_fragment")]
        shader_type = source[source.index("typedef struct gl_shader {"):source.index("typedef struct gl_program {")]
        methods = "\n".join(function(source, name) for name in (
            "static void gles_shader_destroy(", "static gl_program *program_for("))
        program = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned GLuint, GLenum;
typedef struct r10_lib_shader { int flags; } r10_lib_shader;
typedef struct r10_shader { uint64_t hash; void *be; r10_lib_shader *lib; } r10_shader;
typedef struct r10_device { uint64_t frame; struct { unsigned pipelines; } stats; } r10_device;
static r10_device device, *r10_dev=&device;
static struct { GLuint program; } draw_shadow;
static unsigned forgotten, links, compiles, binaries, next_id=100, failed_link;
static unsigned live[10000], deleted, buffers_deleted;
static GLuint allocate_id(void) { assert(next_id<10000);live[next_id]=1;return next_id++; }
static void draw_shadow_forget(void) { ++forgotten;draw_shadow.program=0; }
static void glDeleteProgram(GLuint id) { assert(id&&live[id]);live[id]=0;++deleted; }
static void glDeleteShader(GLuint id) { (void)id; }
static void glDeleteBuffers(int count,const GLuint *id) { assert(count==1&&*id);++buffers_deleted; }
static void gl_current(void) {}
static void quiet_log(const char *format,...) { (void)format; }
#define R10_LOG quiet_log
@SHADER_TYPE@
@DECLARATIONS@
static GLuint null_fragment[2]={1,2};
static int record_warm_programs;
typedef struct { uint64_t vs, ps; } r10_warm_pair;
static r10_warm_pair recorded;
static unsigned records;
static void gl_journal_record(r10_warm_pair pair) { recorded=pair;++records; }
static GLuint take_warm_program(uint64_t vs,uint64_t ps) { (void)vs;(void)ps;return 0; }
static const char *program_cache_path(char *path,uint64_t vs,uint64_t ps) { (void)path;(void)vs;(void)ps;return NULL; }
static GLuint load_program_binary(const char *path) { (void)path;++binaries;return 0; }
static int emulate_program_clip(const r10_lib_shader *lib) { (void)lib;return 0; }
static GLuint shader_id(const r10_shader *s,gl_shader *gs,int clip) {
    (void)s;if(!gs->id[clip]) { gs->id[clip]=next_id++;++compiles; }return gs->id[clip];
}
static GLuint link_program(GLuint v,GLuint f,const char *what,const char *cache) {
    (void)v;(void)f;(void)what;(void)cache;++links;
    if(failed_link) { failed_link=0;return 0; }return allocate_id();
}
static void save_program_binary(GLuint id,const char *path) { (void)id;(void)path; }
static void void_machine_lend_begin(void) {}
static void void_machine_lend_end(void) {}
static uint64_t r10_now_ns(void) { return 0; }
enum { VOID_PERF_PROGRAM_CACHE, VOID_PERF_PROGRAM_LINK };
static void void_perf_add(int kind,uint64_t ns,int bytes) { (void)kind;(void)ns;(void)bytes; }
@METHODS@
static r10_lib_shader lib;
static void shader(r10_shader *s,uint64_t hash) { *s=(r10_shader){hash,calloc(1,sizeof(gl_shader)),&lib};assert(s->be); }
static void destroy_pair(r10_shader *v,r10_shader *p) { gles_shader_destroy(&device,v);if(p)gles_shader_destroy(&device,p); }
static void empty(void) { release_game_programs();assert(!retired_program_count); }
int main(int argc,char **argv) {
    assert(argc==2);_putenv_s("BIOSHOCK_R10_PIPE_REUSE",argv[1]);int enabled=atoi(argv[1]);report_program_reuse(300);
    r10_shader v,p;shader(&v,11);shader(&p,22);
    GLuint first=program_for(&v,&p)->id;assert(links==1&&compiles==2);
    assert(records==1&&recorded.vs==11&&recorded.ps==22);
    assert(program_for(&v,&p)->id==first&&records==1);
    destroy_pair(&v,&p);assert(!v.be&&!p.be);
    shader(&v,11);shader(&p,22);GLuint second=program_for(&v,&p)->id;
    assert(enabled ? second==first&&links==1&&compiles==2&&retired_program_hits==1 : second!=first&&links==2&&compiles==4);
    destroy_pair(&v,&p);empty();
    /* Deleting shader-owned constants unbinds indexed UBOs; recycled names must rebind. */
    shader(&v,12);shader(&p,23);program_for(&v,&p);((gl_shader*)v.be)->icb=42;
    unsigned icb_before=forgotten;destroy_pair(&v,&p);
    assert(buffers_deleted==1&&forgotten>=icb_before+1);empty();
    /* Hash order and depth-only programs cannot alias each other. */
    shader(&v,22);shader(&p,11);GLuint reverse=program_for(&v,&p)->id;destroy_pair(&v,&p);
    shader(&v,22);GLuint depth=program_for(&v,NULL)->id;assert(depth!=reverse);destroy_pair(&v,NULL);empty();
    assert(recorded.vs==22&&!recorded.ps);
    /* Equivalent live objects share an executable; only its last active owner can retire it. */
    r10_shader v2,p2;shader(&v,33);shader(&p,44);shader(&v2,33);shader(&p2,44);
    first=program_for(&v,&p)->id;second=program_for(&v2,&p2)->id;
    assert(enabled ? first==second&&active_program_hits==1 : first!=second);
    destroy_pair(&v,&p);draw_shadow.program=second;unsigned before=forgotten;destroy_pair(&v2,&p2);
    assert(forgotten==before+(enabled?0:1));assert(enabled ? retired_program_count==1 : retired_program_count==0);
    if(enabled) { assert(take_retired_program(33,44)==first);delete_game_program(first); }
    empty();
    /* Shutdown also releases a still-shared active executable exactly once. */
    shader(&v,34);shader(&p,45);shader(&v2,34);shader(&p2,45);
    program_for(&v,&p);program_for(&v2,&p2);empty();destroy_pair(&v,&p);destroy_pair(&v2,&p2);
    /* Mixed stage ownership: one released VS removes several pairs, while an
     * equivalent surviving VS still owns the shared executable for one PS. */
    shader(&v,35);shader(&v2,35);shader(&p,46);shader(&p2,47);
    first=program_for(&v,&p)->id;GLuint other=program_for(&v,&p2)->id;
    second=program_for(&v2,&p)->id;assert(other!=first);
    gles_shader_destroy(&device,&v);assert(live[second]);
    if(enabled)assert(first==second&&live[first]&&retired_program_count==1);
    else assert(!live[first]&&!live[other]);
    gles_shader_destroy(&device,&p);gles_shader_destroy(&device,&v2);gles_shader_destroy(&device,&p2);empty();
    /* A failed link is not cached and cannot poison the next shader-object generation. */
    unsigned valid_records=records;
    shader(&v,55);shader(&p,66);failed_link=1;assert(!program_for(&v,&p)->id);destroy_pair(&v,&p);
    assert(records==valid_records);
    shader(&v,55);shader(&p,66);assert(program_for(&v,&p)->id);destroy_pair(&v,&p);empty();
    assert(records==valid_records+1&&recorded.vs==55&&recorded.ps==66);
    shader(&v,56);shader(&p,67);failed_link=1;assert(!program_for(&v,&p)->id);empty();destroy_pair(&v,&p);
    if(enabled) {
        GLuint ids[RETIRED_PROGRAM_MAX+1];
        for(unsigned i=0;i<RETIRED_PROGRAM_MAX;++i) {
            gl_program entry={0};entry.vs_hash=1000+i;entry.ps_hash=2000+i;entry.id=ids[i]=allocate_id();retire_program(&entry);
        }
        /* Refresh the oldest pair through duplicate retirement, then evict the second-oldest. */
        gl_program duplicate={0};duplicate.vs_hash=1000;duplicate.ps_hash=2000;duplicate.id=allocate_id();retire_program(&duplicate);
        gl_program extra={0};extra.vs_hash=9000;extra.ps_hash=9001;extra.id=allocate_id();retire_program(&extra);
        assert(retired_program_count==RETIRED_PROGRAM_MAX&&live[ids[0]]&&!live[ids[1]]&&retired_program_evicted==1);
        assert(!take_retired_program(1001,2001));assert(take_retired_program(1000,2000)==ids[0]);delete_game_program(ids[0]);
        /* Shutdown releases active and retired executables exactly once. */
        shader(&v,777);shader(&p,888);program_for(&v,&p);empty();destroy_pair(&v,&p);
    }
    for(unsigned i=100;i<next_id;++i)assert(!live[i]);assert(!binaries);
    printf("PASS production GLES reuse=%d: recreated objects, null PS/hash order, duplicates, bounded LRU, failed link, binding-name invalidation, shutdown\n",enabled);
    return 0;
}
'''.replace("@SHADER_TYPE@", shader_type).replace("@DECLARATIONS@", declarations).replace("@METHODS@", methods)
        OUT.mkdir(parents=True, exist_ok=True)
        c, obj, exe = (OUT / name for name in ("test.c", "test.obj", "test.exe"))
        c.write_text(program, encoding="utf-8")
        env, linker = environment("x64")
        subprocess.run([str(CLANG), "/nologo", "/O2", "/W4", "/std:c11", "/c", str(c), "/Fo"+str(obj)], env=env, check=True)
        subprocess.run([str(linker), "/nologo", str(obj), "/OUT:"+str(exe)], env=env, check=True)
        for mode in ("0", "1"):
            result = subprocess.run([str(exe), mode], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
