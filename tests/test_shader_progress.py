"""Native snapshot and real Java card state, without a device or graphics driver."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]


class ShaderProgressTest(unittest.TestCase):
    def test_native_snapshot_and_movie_gate(self):
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory(prefix="shader-progress-") as temporary:
            out = Path(temporary)
            host = (ROOT / "android/host/host.h").read_text()
            runtime = (ROOT / "android/runtime/recomp_types.h").read_text()
            regs = host[host.index("typedef struct void_regs {"):host.index("} void_regs;") + len("} void_regs;")]
            end = runtime.index("} xmm_t;") + len("} xmm_t;")
            xmm = runtime[runtime.rindex("typedef union {", 0, end):end]
            slots = re.search(r"#define RECOMP_X87_SLOTS \d+", runtime).group()
            (out / "bioshock_guest_state_fixture.h").write_text(xmm + "\n" + regs + "\n" + slots + r'''
#define MEM8(address) (*(uint8_t *)ADDR(address))
extern double g_st_win[RECOMP_X87_SLOTS];
extern int64_t g_st_i64_win[RECOMP_X87_SLOTS];
extern int g_fp_sp;
void void_regs_save(void_regs *out);
void void_regs_load(const void_regs *in);
uint32_t void_galloc(uint32_t bytes);
uint32_t void_gstrdup(const char *text);
void void_gfree(uint32_t address);
uint32_t void_call_guest_this(uint32_t address,uint32_t self,int nargs,const uint32_t *args);
''')
            fixture = (ROOT / "tests/test_bioshock_touch.c").read_text()
            fixture = fixture.replace('"../android/host/bioshock_touch.c"', '"' + (ROOT / "android/host/bioshock_touch.c").as_posix() + '"')
            fixture = fixture.replace('uint32_t void_call_guest_this(', 'uint32_t fixture_call_guest_this(')
            (out / "movie_fixture.c").write_text(fixture)
            source = r'''
#define main existing_touch_fixture
#include "movie_fixture.c"
#undef main
static float exit_modal = 1;
uint32_t void_call_guest_this(uint32_t address,uint32_t self,int nargs,const uint32_t *args) {
    if(address==0x10BF6690u && !strcmp(GPTR(args[0]),"ConfirmExitToWindowsScreen._currentframe")) {
        snprintf(GPTR(args[0]),64,"ConfirmBox._currentframe");
        float previous=settings_modal;settings_modal=exit_modal;
        uint32_t result=fixture_call_guest_this(address,self,nargs,args);
        settings_modal=previous;return result;
    }
    return fixture_call_guest_this(address,self,nargs,args);
}
#include "android/host/shader_progress.h"
int main(void) {
    assert(existing_touch_fixture()==0);
    uint32_t out[4];
    put(GUI+284,1);put(GUI+280,MOVIES);put(MOVIES,HUD);
    put(HUD+228,RANGES);put(HUD+232,1);put(HUD+268,SCENE);put(HUD+256,0);
    owned=1;variable_failure=0;settings_frame=2;settings_modal=1;
    put(SCENE,ROOT_VTABLE);put(ROOT_VTABLE+88,0x10BF6690u);
    const char *names[]={"Pause","HUD","ProgressBar","Hacking","Maps","PlasmidEquip",
        "PCWeaponSelection","PlasmiNow","FadeIn"};
    for(unsigned i=0;i<sizeof names/sizeof *names;++i) {
        name(HUD,names[i]);read_context(out);
        assert(void_touch_shader_menu()==(i==0));
    }
    name(HUD,"Pause");read_context(out);assert(void_touch_shader_menu());
    // All non-root frames: Save/Load, Options, video/audio/controls, Credits,
    // difficulty, title/loading, and the port pages hosted on Options frames.
    for(int frame=1;frame<=24;++frame) {
        settings_frame=(float)frame;read_context(out);
        assert(void_touch_shader_menu()==(frame==2||frame==17));
    }
    for(int root=2;root<=17;root+=15) {
        settings_frame=(float)root;
        for(int modal=2;modal<=5;++modal) {
            settings_modal=exit_modal=(float)modal;read_context(out);
            assert(!void_touch_shader_menu());
        }
        settings_modal=exit_modal=1;
        for(int failure=1;failure<=2;++failure) {
            variable_failure=failure;read_context(out);assert(!void_touch_shader_menu());
        }
        variable_failure=0;settings_modal=exit_modal=NAN;
        read_context(out);assert(!void_touch_shader_menu());
        settings_modal=exit_modal=1;
        read_context(out);assert(void_touch_shader_menu());
    }
    settings_frame=NAN;read_context(out);assert(!void_touch_shader_menu());
    settings_frame=2;put(ROOT_VTABLE+88,0);read_context(out);assert(!void_touch_shader_menu());
    put(ROOT_VTABLE+88,0x10BF6690u);
    void_regs expected;memset(&expected,0x3C,sizeof expected);live_regs=expected;
    read_context(out);assert(void_touch_shader_menu());assert(!memcmp(&expected,&live_regs,sizeof expected));
    put(GUI+284,0);read_context(out);assert(!void_touch_shader_menu());
    put(GUI+284,1);name(HUD,"HUD");read_context(out);
    assert(out[0]==1 && !void_touch_shader_menu());
    uint64_t menu=UINT64_C(1)<<61, compiling=UINT64_C(1)<<60;
    uint32_t mask=(1u<<30)-1;
    assert(bioshock_shader_progress_pack(1,3,1,1)==(3|(UINT64_C(1)<<30)|menu|compiling));
    assert(bioshock_shader_progress_pack(9,3,1,0)==(3|(UINT64_C(3)<<30)));
    assert(bioshock_shader_progress_pack(UINT32_MAX,UINT32_MAX,1,1)==(mask|((uint64_t)mask<<30)|menu));
    assert(bioshock_shader_progress_pack(1,0,1,0)==0);
    assert(bioshock_shader_progress_pack(2,3,0,0)==(3|(UINT64_C(2)<<30)));
    puts("PASS shader snapshot clamp/bits/completion and input movie whitelist");
    return 0;
}
'''
            path = out / "check.c"
            path.write_text(source)
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS",
                            "/DRECOMP_X87_WINDOW", "/clang:--target=x86_64-pc-windows-msvc",
                            "/I" + str(out), "/I" + str(ROOT / "tests"), "/I" + str(ROOT), "/c", str(path), "/Fo" + str(out / "check.obj")],
                           cwd=ROOT, env=env, check=True)
            subprocess.run([str(linker), "/nologo", str(out / "check.obj"), "/OUT:" + str(out / "check.exe")], env=env, check=True)
            subprocess.run([str(out / "check.exe")], env=env, check=True, timeout=30)

    def test_backend_counter_sources(self):
        vk = (ROOT / "android/render10/r10_vulkan.c").read_text()
        gl = (ROOT / "android/render10/r10_gles.c").read_text()
        device = (ROOT / "android/render10/r10_device.c").read_text()
        # Counter increment is outside the success branch; a failed recipe is processed too.
        self.assertRegex(vk, r'if \(warm_recipe_make[^\n]+\n\s*__atomic_add_fetch\(&warm_processed, 1,')
        # Background rechecks include the startup prefix. Progress must neither
        # rewind when the worker begins nor count those same pairs a second time.
        self.assertIn('const uint32_t reported = __atomic_load_n(&gl_warm_done, __ATOMIC_RELAXED)', gl)
        self.assertIn('++i, __atomic_store_n(&gl_warm_done, i < reported ? reported : i, __ATOMIC_RELAXED)', gl)
        self.assertIn('if (!access(cache, F_OK)) { ++present; continue; }', gl)
        for source, prefix in ((vk, 'warm'), (gl, 'gl_warm')):
            self.assertIn(f'__atomic_store_n(&{prefix}_running, 0, __ATOMIC_RELEASE)', source)
            self.assertIn('return running && *done < *total;', source)
        self.assertIn('__atomic_store_n(&progress_backend, d->be, __ATOMIC_RELEASE)', device)
        self.assertIn('be->warm_progress(done, total)', device)
        native = (ROOT / "android/host/input.c").read_text()
        self.assertIn('r10_shader_warm_progress(uint32_t *done, uint32_t *total) __attribute__((weak))', native)
        self.assertIn('bioshock_shader_progress_pack(done, total, compiling, menu)', native)

    def test_real_java_state(self):
        java = Path(os.environ.get("JAVA_HOME", "C:/Portable/jdk-24.0.1")) / "bin"
        with tempfile.TemporaryDirectory(prefix="shader-progress-java-") as temporary:
            out = Path(temporary)
            stubs = {
                'Canvas': 'public void drawRoundRect(RectF r,float x,float y,Paint p){} public void drawText(String s,float x,float y,Paint p){}',
                'Paint': '''public static final int ANTI_ALIAS_FLAG=1,SUBPIXEL_TEXT_FLAG=2;
public Paint(int f){} public enum Style{FILL,STROKE} public enum Align{LEFT,RIGHT}
public static class FontMetrics {public float descent,ascent;}
public void setTypeface(Typeface t){} public void setTextSize(float f){} public float measureText(String s){return 0;}
public FontMetrics getFontMetrics(){return new FontMetrics();} public void setShader(Shader s){}
public void setStyle(Style s){} public void setColor(int c){} public void setStrokeWidth(float f){}
public void setTextAlign(Align a){} public void setAlpha(int a){}''',
                'RectF': 'public float top,bottom,left,right; public void set(float l,float t,float r,float b){left=l;top=t;right=r;bottom=b;} public float width(){return right-left;}',
                'Shader': 'public enum TileMode{CLAMP}',
                'LinearGradient': 'public LinearGradient(float a,float b,float c,float d,int e,int f,Shader.TileMode m){}',
                'Typeface': 'public static final int NORMAL=0; public static Typeface create(String s,int n){return new Typeface();}',
            }
            files = []
            for name, body in stubs.items():
                path = out / (name + '.java')
                extends = ' extends Shader' if name == 'LinearGradient' else ''
                path.write_text('package android.graphics; public class ' + name + extends + '{' + body + '}')
                files.append(path)
            path = out / 'ShaderProgress.java'
            path.write_bytes((ROOT / 'android/app/src/org/bioshock/port/ShaderProgress.java').read_bytes())
            files.append(path)
            path = out / 'Check.java'
            path.write_text(r'''
package org.bioshock.port;
public class Check {
    static long s(int done,int total,boolean compiling,boolean menu) {
        return total|((long)done<<30)|(compiling?ShaderProgress.COMPILING:0)|(menu?ShaderProgress.MENU:0);
    }
    public static void main(String[] args) {
        assert ShaderProgress.percent(s(1,3,true,true))==33;
        assert ShaderProgress.percent(s(2,3,true,true))==66;
        assert ShaderProgress.percent(s(3,3,false,true))==100;
        assert ShaderProgress.percent(s(0,0,true,true))==0;
        assert ShaderProgress.percent(s(9,3,true,true))==100;
        assert ShaderProgress.percent(s(1073741822,1073741823,true,true))==99;
        for(boolean menu:new boolean[]{false,true}) for(boolean running:new boolean[]{false,true}) {
            ShaderProgress p=new ShaderProgress();p.update(s(1,3,running,menu),1000);
            assert p.visible(1200)==(menu&&running);
        }
        ShaderProgress p=new ShaderProgress();p.update(s(1,3,true,true),1000);
        assert p.visible(1200);p.update(s(3,3,false,true),1300);
        assert p.visible(2899);p.update(s(3,3,false,true),2900);
        assert p.visible(2900);assert !p.visible(3080);
        // Completion outside a menu must never create a ready card when a menu opens later.
        p=new ShaderProgress();p.update(s(1,3,true,false),1000);
        p.update(s(3,3,false,false),1200);p.update(s(3,3,false,true),1300);assert !p.visible(1300);
        // Menu closing hides immediately, even halfway through fade-in or ready hold.
        for(boolean running:new boolean[]{false,true}) {
            p=new ShaderProgress();p.update(s(1,3,true,true),1000);assert p.visible(1200);
            if(!running)p.update(s(3,3,false,true),1250);
            p.update(s(1,3,running,false),1300);assert !p.visible(1300);assert !p.visible(1500);
        }
        p=new ShaderProgress();p.update(s(1,3,true,true),1000);p.update(s(1,3,true,false),1010);
        assert !p.visible(1010);
        System.out.println("PASS real ShaderProgress percentage, menu gating, ready hold and immediate close");
    }
}
''')
            files.append(path)
            subprocess.run([java / 'javac.exe', '--release', '8', '-encoding', 'UTF-8', '-d', out, *files], check=True)
            subprocess.run([java / 'java.exe', '-ea', '-cp', out, 'org.bioshock.port.Check'], check=True)


if __name__ == '__main__':
    unittest.main()
