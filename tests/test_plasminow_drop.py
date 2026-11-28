"""PlasmiNow icon drops use the real touch classifier and native slot policy."""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]


class PlasmiNowDropTest(unittest.TestCase):
    def test_touch_drop_waits_for_release_and_keeps_other_gestures(self):
        program = r'''
package org.bioshock.port;
public final class PlasmiDropCheck {
 static final class Sink implements UiTouchInput.Sink {
  int kind=UiTouchInput.TAP|UiTouchInput.DROP|UiTouchInput.ROWS|UiTouchInput.OPTION,down,up,drops,ends,resets;float x,y;boolean fail;
  public boolean begin(float a,float b){x=a;y=b;return true;}
  public int control(){return kind;}
  public boolean pointer(float a,float b){x=a;y=b;return true;}
  public boolean button(boolean b){if(b)++down;else ++up;return true;}
  public boolean scroll(int n){if(n==65){assert (kind&10)==10;if(fail)return false;++drops;assert x==631&&y==468;}if(n==0)++ends;return true;}
  public void reset(){++resets;}
 }
 static void drain(UiTouchInput t){for(int i=0;i<50&&t.active();++i)t.poll();assert !t.active();}
 public static void main(String[] args){
  Sink s=new Sink();UiTouchInput t=new UiTouchInput(s);t.configure(8,24);
  assert t.begin(405,190);t.move(405,300);t.move(631,468);t.poll();
  assert s.down==0&&s.up==0&&s.drops==0; // A held icon never presses or equips its origin.
  t.end(631,468);drain(t);assert s.drops==1&&s.ends==1&&s.down==0&&s.up==0;
  assert t.begin(631,468);t.end(631,468);drain(t);
  assert s.down==1&&s.up==1&&s.drops==1; // One ordinary tap stays one original click.
  s.kind=UiTouchInput.TAP;assert t.begin(10,10);t.move(631,468);t.end(631,468);drain(t);
  assert s.down==1&&s.drops==1; // A swipe outside the offered icon is inert.
  s.kind=0;assert t.begin(405,190);t.move(631,468);t.end(631,468);assert t.active();
  s.kind=UiTouchInput.TAP|UiTouchInput.DROP|UiTouchInput.ROWS|UiTouchInput.OPTION;t.poll();drain(t);assert s.drops==2;
  assert t.begin(405,190);t.move(631,468);t.cancel();assert s.resets==1&&s.drops==2;
  s.kind=0;assert t.begin(405,190);t.end(631,468);assert t.begin(405,190);t.end(631,468);s.kind=UiTouchInput.TAP|UiTouchInput.DROP|UiTouchInput.ROWS|UiTouchInput.OPTION;drain(t);
  assert s.drops==4; // Delayed/queued contacts retain their own source and release point.
  s.kind=UiTouchInput.TAP|UiTouchInput.DRAG|UiTouchInput.FREE_DRAG;
  assert t.begin(10,10);t.move(10,50);assert s.down==2;t.end(10,60);drain(t);assert s.up==2;
  s.kind=UiTouchInput.TAP|UiTouchInput.DROP|UiTouchInput.ROWS|UiTouchInput.OPTION;s.fail=true;
  assert t.begin(405,190);t.end(631,468);assert !t.active()&&s.resets==2;
  System.out.println("PASS production touch drop: release only, no source press, one tap one click, other swipes inert, delayed/FIFO, cancel, failure and existing free drag");
 }
}
'''
        java = Path(os.environ["JAVA_HOME"]) / "bin"
        with tempfile.TemporaryDirectory(prefix="plasmi-drop-java-") as tmp:
            source = Path(tmp) / "PlasmiDropCheck.java"
            source.write_text(program, encoding="utf8")
            subprocess.run([java / "javac.exe", "--release", "8", "-d", tmp,
                            ROOT / "android/app/src/org/bioshock/port/UiTouchInput.java", source], check=True)
            subprocess.run([java / "java.exe", "-ea", "-cp", tmp,
                            "org.bioshock.port.PlasmiDropCheck"], check=True)

    def test_native_source_target_unlocked_context_cancel_and_mouse_release(self):
        # Keep the established bounded guest fixture and intercept only its
        # original-VM boundaries. All classifier/drop code is production C.
        fixture = (ROOT / "tests/test_bioshock_touch.c").read_text()
        fixture = fixture.replace('"touch_host_win.h"', '"' + (ROOT / "tests/touch_host_win.h").as_posix() + '"')
        fixture = fixture.replace('"../android/host/bioshock_touch.c"',
                                  '"' + (ROOT / "android/host/bioshock_touch.c").as_posix() + '"')
        fixture = fixture.replace("uint32_t void_call_guest_this(", "uint32_t fixture_guest_this(")
        fixture = fixture.replace("void void_bioshock_movie_call(", "void fixture_movie_call(")
        fixture = fixture.replace("int main(void)", "int baseline_main(void)")
        program = fixture + r'''
static int drop_test,equips,selected,frame=2,slot_mode=0,no_function,loadout,buy=1,description=1;
static float point_x=404.7f,point_y=189.85f,width=108,height=108;
uint32_t void_call_guest_this(uint32_t address,uint32_t self,int nargs,const uint32_t *args) {
 if(!drop_test||address!=0x10BF6690u)return fixture_guest_this(address,self,nargs,args);
 assert(owned&&self==SCENE&&nargs==1&&args[0]==AXIS_ARGS);
 const char *p=GPTR(args[0]);float value=NAN;const char *text=NULL;
 if(!strcmp(p,"_currentframe"))value=(float)frame;
 else if(!strcmp(p,"bSlotMode"))text=slot_mode?"true":"false";
 else if(!strcmp(p,"bNoFunction"))text=no_function?"true":"false";
 else if(!strcmp(p,"IsPlasmidLoadout"))text=loadout?"true":"false";
 else if(!strcmp(p,"buyClip._currentframe"))value=(float)buy;
 else if(!strcmp(p,"DescriptionPopUp._currentframe"))value=(float)description;
 else if(!strcmp(p,"_xmouse"))value=point_x;
 else if(!strcmp(p,"_ymouse"))value=point_y;
 else if(!strcmp(p,"CurrentPlasmid._x"))value=404.7f;
 else if(!strcmp(p,"CurrentPlasmid._y"))value=189.85f;
 else if(!strcmp(p,"CurrentPlasmid._width"))value=width;
 else if(!strcmp(p,"CurrentPlasmid._height"))value=height;
 else if(!strcmp(p,"realRowNumber"))value=0;
 else assert(!"Unexpected PlasmiNow property");
 if(text)snprintf(GPTR(AXIS_ARGS+256),64,"%s",text);else snprintf(GPTR(AXIS_ARGS+256),64,"%g",(double)value);
 memset(&live_regs,0xA5,sizeof live_regs);
#ifdef RECOMP_X87_WINDOW
 memset(g_st_win,0x5A,sizeof g_st_win);memset(g_st_i64_win,0xA5,sizeof g_st_i64_win);g_fp_sp=12;
#endif
 return AXIS_ARGS+256;
}
void void_bioshock_movie_call(uint32_t movie,const char *method,const char *key,const char *value) {
 if(!drop_test){fixture_movie_call(movie,method,key,value);return;}
 assert(movie==PAUSE);
 if(!strcmp(method,"SelectEquippedPlasmidSlot")){assert(key&&value);selected=atoi(key);}
 else if(!strcmp(method,"AcceptOrSelect")){assert(selected>=1&&selected<=6);++equips;}
 else assert(!"Unexpected PlasmiNow method");
}
static void source(void){point_x=404.7f;point_y=189.85f;}
static void target(void){point_x=631.1f;point_y=468.1f;}
static void reset_drop(void){void_touch_ui_scroll(INT32_MIN);equips=selected=0;menu_plasminow=1;menu_scene=PAUSE;put(SCENE+112,0);}
static void mouse_start(void){source();touch_plasminow_pointer(PAUSE);put(SCENE+112,1);touch_plasminow_pointer(PAUSE);}
static void mouse_end(void){target();put(SCENE+112,0);touch_plasminow_pointer(PAUSE);assert(!equips);touch_plasminow_pointer(PAUSE);}
int main(void) {
 assert(baseline_main()==0);drop_test=1;owned=1;menu_scene=PAUSE;menu_control=1;menu_brightness=0;menu_plasminow=1;
 touch_live_pawn=PAWN;put(PAUSE+268,SCENE);put(SCENE,ROOT_VTABLE);put(ROOT_VTABLE+88,0x10BF6690u);
 uint32_t object_kind=class("ObjectProperty",0),int_kind=class("IntProperty",0);
 uint32_t manager_class=class("PlasmidManager",0),track_class=class("PlasmidTrack",0);
 property(MEM32(PAWN+44),"PlasmidManager",object_kind,2440,0);put(PAWN+2440,0x1F2000);put(0x1F2000+44,manager_class);
 property(manager_class,"Tracks",object_kind,200,0);put(0x1F2000+204,0x1F3000);put(0x1F3000+44,track_class);
 property(track_class,"UnlockedSlots",int_kind,128,0);put(0x1F3000+128,2);
 void_regs expected;memset(&expected,0x3C,sizeof expected);live_regs=expected;
 double fp_saved[RECOMP_X87_SLOTS];int64_t ints_saved[RECOMP_X87_SLOTS];int sp_saved=g_fp_sp;
 memcpy(fp_saved,g_st_win,sizeof fp_saved);memcpy(ints_saved,g_st_i64_win,sizeof ints_saved);
 source();assert(void_touch_ui_control()==43&&!memcmp(&live_regs,&expected,sizeof expected)&&!allocations);
 target();assert(void_touch_ui_scroll(65)==0&&!equips);touch_plasminow_pointer(PAUSE);assert(void_touch_ui_scroll(65)==1);void_touch_ui_scroll(0);void_touch_ui_scroll(65);assert(equips==1&&selected==2);
 assert(!memcmp(&live_regs,&expected,sizeof expected)&&!allocations);
 assert(g_fp_sp==sp_saved&&!memcmp(fp_saved,g_st_win,sizeof fp_saved)&&!memcmp(ints_saved,g_st_i64_win,sizeof ints_saved));
 reset_drop();point_x=300;point_y=300;assert(void_touch_ui_control()==1);target();void_touch_ui_scroll(65);assert(!equips);
 reset_drop();source();assert(void_touch_ui_control()==43);point_x=702.1f;point_y=424.1f;void_touch_ui_scroll(65);assert(!equips); // Locked.
 reset_drop();source();assert(void_touch_ui_control()==43);point_x=675;point_y=500;void_touch_ui_scroll(65);assert(!equips); // Gap.
 reset_drop();source();assert(void_touch_ui_control()==43);target();void_touch_ui_scroll(INT32_MIN);void_touch_ui_scroll(65);assert(!equips);
 reset_drop();source();assert(void_touch_ui_control()==43);target();assert(void_touch_ui_scroll(65)==0);void_touch_ui_scroll(INT32_MIN);touch_plasminow_pointer(PAUSE);assert(!equips);
 reset_drop();source();assert(void_touch_ui_control()==43);++touch_epoch;target();void_touch_ui_scroll(65);assert(!equips);
 reset_drop();source();frame=1;assert(void_touch_ui_control()==1);frame=2;slot_mode=1;assert(void_touch_ui_control()==43);slot_mode=0;assert(void_touch_ui_control()==43);
 no_function=1;assert(void_touch_ui_control()==1);no_function=0;buy=2;assert(void_touch_ui_control()==1);buy=1;
 description=2;assert(void_touch_ui_control()==1);description=1;loadout=1;assert(void_touch_ui_control()==1);loadout=0;
 width=NAN;assert(void_touch_ui_control()==1);width=108;owned=0;assert(void_touch_ui_control()==1);owned=1;
 reset_drop();mouse_start();mouse_end();assert(equips==1&&selected==2);touch_plasminow_pointer(PAUSE);assert(equips==1);
 reset_drop();mouse_start();target();put(SCENE+112,0);touch_plasminow_pointer(PAUSE);void_touch_ui_scroll(INT32_MIN);touch_plasminow_pointer(PAUSE);assert(!equips);
 reset_drop();mouse_start();++touch_epoch;mouse_end();assert(!equips);
 reset_drop();target();touch_plasminow_pointer(PAUSE);put(SCENE+112,1);touch_plasminow_pointer(PAUSE);mouse_end();assert(!equips); // Ordinary click untouched.
 reset_drop();source();put(SCENE+112,1);touch_plasminow_pointer(PAUSE);mouse_end();assert(!equips); // No neutral DOWN transition.
 puts("PASS production PlasmiNow drop: offered source only, stage slot HIT geometry, locked/gap rejection, stale/cancel/modal/loadout guards, one touch commit, physical UP with empty queue, no duplicate ordinary click, guest state preserved");
 return 0;
}
'''
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory(prefix="plasmi-drop-native-") as tmp:
            out = Path(tmp)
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
            source = out / "drop.c"
            source.write_text(program, encoding="utf8")
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS", "/DRECOMP_X87_WINDOW",
                            "/clang:--target=x86_64-pc-windows-msvc", "/I" + str(out), "/c", str(source),
                            "/Fo" + str(out / "drop.obj")], cwd=ROOT, env=env, check=True)
            subprocess.run([str(linker), "/nologo", str(out / "drop.obj"), "/OUT:" + str(out / "drop.exe")], env=env, check=True)
            subprocess.run([str(out / "drop.exe")], env=env, check=True, timeout=30)

    def test_drop_target_geometry_matches_original_flash_hit_shapes(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import patch_native_minigames as native
        _, _, tags = native.parse(native.PLASMINOW_SOURCE.read_bytes())
        shape = next(t for t in tags if t["code"] == 2 and struct.unpack_from("<H", t["payload"])[0] == 165)
        bounds, _ = native.rect(shape["payload"], 2)
        self.assertEqual(bounds, (-820, 820, -700, 940))
        centers = []
        for ident in range(166, 172):
            button = next(t for t in tags if t["code"] == 34 and struct.unpack_from("<H", t["payload"])[0] == ident)
            records, _ = native.buttons(button["payload"])
            hit = next(r for r in records if r["flags"] & 8)
            self.assertEqual(hit["character"], 165)
            place = next(native.placed(t) for t in tags if t["code"] == 26 and t["payload"][0] & 2
                         and struct.unpack_from("<H", t["payload"], 3)[0] == ident)
            sx, sy, rx, ry, x, y = place["matrix"]
            self.assertEqual((sx, sy, rx, ry), (1, 1, 0, 0))
            centers.extend((x / 20, y / 20 + 6))
        c = (ROOT / "android/host/bioshock_touch.c").read_text()
        table = re.search(r"centers\[6\]\[2\] = (.*?);", c, re.S).group(1)
        actual = [float(v) for v in re.findall(r"(\d+\.\d+)f", table)]
        self.assertEqual(actual, centers)
