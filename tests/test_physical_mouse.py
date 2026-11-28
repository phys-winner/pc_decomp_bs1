"""Host checks of the actual Android routing and PC input producers."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment
from tests import test_touch_controls

ROOT = Path(__file__).resolve().parents[1]
ROUTING = ROOT / "android/app/src/org/bioshock/port"


class PhysicalMouseTest(unittest.TestCase):
    def test_extended_keyboard_bindings_and_unknown_hid_scancodes(self):
        source = (ROUTING / "KeyboardBindings.java").read_text(encoding="utf-8")
        source = source[source.index("final class KeyboardBindings"):]
        # Compile Android's actual keycode constants from the same platform as the APK.
        source = source.replace("KeyEvent.KEYCODE_", "android.view.KeyEvent.KEYCODE_")
        source += r'''
class InputDevice {
    static final int KEYBOARD_TYPE_ALPHABETIC=2,SOURCE_KEYBOARD=0x101; int kind=2;boolean virtual;
    boolean supportsSource(int source){return false;}boolean[] hasKeys(int...keys){return new boolean[keys.length];}
    int getKeyboardType(){return kind;} boolean isVirtual(){return virtual;}
}
class KeyEvent {
    InputDevice device=new InputDevice();int code,scan;
    static boolean isGamepadButton(int key){return key>=96&&key<=110;}
    int getKeyCode(){return code;}int getScanCode(){return scan;}InputDevice getDevice(){return device;}
}
class ExtendedCheck {
    public static void main(String[] args){
        KeyEvent e=new KeyEvent();
        int[][] expected={{57,0xa4},{58,0xa5},{115,0x14},{143,0x90},{116,0x91},
            {122,0x24},{123,0x23},{92,0x21},{93,0x22},{124,0x2d},{112,0x2e},
            {70,0xbb},{55,0xbc},{76,0xbf},{71,0xdb},{72,0xdd},{73,0xdc},{74,0xba},{75,0xde},
            {155,0x6a},{157,0x6b},{159,0x6c},{156,0x6d},{158,0x6e},{154,0x6f},{160,0x0c}};
        for(int[] pair:expected){
            e.code=pair[0];assert KeyboardBindings.extraVk(e)==pair[1]:e.code;
        }
        for(e.code=144;e.code<=153;++e.code)assert KeyboardBindings.extraVk(e)==0x60+e.code-144;
        e.code=0;
        for(int[] pair:new int[][]{{17,'W'},{30,'A'},{31,'S'},{32,'D'},{18,'E'},{19,'R'},
                {33,'F'},{16,'Q'},{2,'1'},{10,'9'},{15,9},{1,27},{42,0xa0},{29,0xa2}}){
            e.scan=pair[0];assert KeyboardBindings.extraVk(e)==pair[1]:e.scan;
        }
        e.scan=17;e.device.kind=0;assert KeyboardBindings.extraVk(e)==0;
        e.device.kind=2;e.device.virtual=true;assert KeyboardBindings.extraVk(e)==0;
        e.device.virtual=false;
        for(int code:new int[]{3,4,24,25,26,79,85,164}){e.code=code;assert KeyboardBindings.extraVk(e)==0;}
    }
}
'''
        sdk = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
        java = Path(os.environ["JAVA_HOME"]) / "bin"
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "ExtendedCheck.java"
            path.write_text(source, encoding="utf-8")
            subprocess.run([java / "javac.exe", "--release", "8", "-cp", sdk / "platforms/android-37.2/android.jar",
                            "-d", temporary, path], check=True)
            subprocess.run([java / "java.exe", "-ea", "-cp", temporary, "ExtendedCheck"], check=True)

    def test_android_key_buttons_relative_and_capture(self):
        extract = test_touch_controls.TouchControlsTest._method
        mouse = (ROUTING / "PhysicalMouse.java").read_text(encoding="utf-8")
        activity = (ROUTING / "GameActivity.java").read_text(encoding="utf-8")
        keys = activity[activity.index("        if (key >= KeyEvent.KEYCODE_A"):
                        activity.index("        if (vk != 0")]
        program = r'''
class InputDevice {static final int SOURCE_TOUCHPAD=0x100008;}
class MotionEvent {
    static final int ACTION_DOWN=0,ACTION_UP=1,ACTION_MOVE=2,ACTION_CANCEL=3,
        ACTION_BUTTON_PRESS=11,ACTION_BUTTON_RELEASE=12,BUTTON_PRIMARY=1;
    int action,state,button;boolean touchpad;
    boolean isFromSource(int s){return touchpad&&s==InputDevice.SOURCE_TOUCHPAD;}
    MotionEvent(int action, int state, int button) { this.action=action; this.state=state; this.button=button; }
    int getButtonState(){return state;} int getActionMasked(){return action;} int getActionButton(){return button;}
    int getHistorySize(){return 1;} float getPressure(){return 0;}
    float getAxisValue(int axis){return axis==27?2.25f:100;}
    float getHistoricalAxisValue(int axis,int sample){return axis==27?0:-1.5f;}
}
class KeyEvent {
    static final int KEYCODE_A=29,KEYCODE_Z=54,KEYCODE_0=7,KEYCODE_9=16,KEYCODE_F1=131,KEYCODE_F12=142,
        KEYCODE_SPACE=62,KEYCODE_ENTER=66,KEYCODE_GRAVE=68,KEYCODE_TAB=61,KEYCODE_MINUS=69,
        KEYCODE_PERIOD=56,KEYCODE_DEL=67,KEYCODE_ESCAPE=111,KEYCODE_SHIFT_LEFT=59,KEYCODE_SHIFT_RIGHT=60,
        KEYCODE_CTRL_LEFT=113,KEYCODE_CTRL_RIGHT=114,KEYCODE_DPAD_LEFT=21,KEYCODE_DPAD_UP=19,
        KEYCODE_DPAD_RIGHT=22,KEYCODE_DPAD_DOWN=20;
}
public class MouseCheck {
    static int key(int key) {
        int vk = 0;
''' + keys + r'''
        return vk;
    }
''' + "\n".join(extract(mouse, signature) for signature in (
    "static boolean wantsCapture(", "static int buttonState(", "private static float sample(", "static float relative(", "static float uncapturedDelta(",
)) + r'''
    public static void main(String[] args) {
        assert key(51)=='W' && key(29)=='A' && key(47)=='S' && key(32)=='D' && key(33)=='E';
        assert key(111)==27 && key(7)=='0' && key(16)=='9' && key(62)==32 && key(61)==9;
        assert key(59)==0xA0 && key(60)==0xA1 && key(113)==0xA2 && key(114)==0xA3;
        assert key(131)==0x70 && key(142)==0x7B;
        for(int i=0;i<26;++i)assert key(29+i)=='A'+i;
        for(int i=0;i<10;++i)assert key(7+i)=='0'+i;
        for(int i=0;i<12;++i)assert key(131+i)==0x70+i;
        for(int[] pair:new int[][]{{66,13},{68,0xC0},{69,0xBD},{56,0xBE},{67,8},
                {21,0x25},{19,0x26},{22,0x27},{20,0x28}})
            assert key(pair[0])==pair[1];
        for (int bit=1; bit<=16; bit <<= 1) {
            assert buttonState(new MotionEvent(11,0,bit),0,true)==bit;
            assert buttonState(new MotionEvent(12,bit,bit),bit,true)==0;
        }
        assert buttonState(new MotionEvent(0,0,0),0,false)==1;
        assert buttonState(new MotionEvent(0,2,0),0,false)==2;
        assert buttonState(new MotionEvent(0,0,0),0,true)==0;
        assert buttonState(new MotionEvent(3,31,0),31,true)==0;
        MotionEvent event=new MotionEvent(2,0,0);
        assert relative(event,1,27,0)==2.25f && relative(event,0,27,0)==-1.5f;
        event.touchpad=true;assert relative(event,0,27,0)==0;
        assert uncapturedDelta(0,false,450,Float.NaN)==0 && uncapturedDelta(0,false,450,446)==4;
        assert uncapturedDelta(-12,true,0,0)==-12 && uncapturedDelta(0,true,450,446)==0;
        assert wantsCapture(true,true,6);
        assert !wantsCapture(true,true,7) && !wantsCapture(true,true,5);
        assert !wantsCapture(true,false,6) && !wantsCapture(false,true,6);
        assert wantsCapture(true,true,10);
    }
}
'''
        java = Path(os.environ["JAVA_HOME"]) / "bin"
        with tempfile.TemporaryDirectory(prefix="bioshock-mouse-java-") as temporary:
            source = Path(temporary) / "MouseCheck.java"
            source.write_text(program, encoding="utf-8")
            subprocess.run([java / "javac.exe", "--release", "8", "-d", temporary, source], check=True)
            subprocess.run([java / "java.exe", "-ea", "-cp", temporary, "MouseCheck"], check=True)

    def test_pc_mouse_queue_resolution_and_wheel(self):
        extract = test_touch_controls.TouchControlsTest._method
        main = (ROOT / "android/host/android_main.c").read_text(encoding="utf-8")
        present = (ROOT / "android/render10/r10_present.c").read_text(encoding="utf-8")
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory(prefix="bioshock-mouse-native-") as temporary:
            directory = Path(temporary)
            (directory / "physical_mouse_geometry.h").write_text(
                extract(present, "void r10_fit(") + "\n" + extract(main, "static int mouse_output_point("),
                encoding="utf-8")
            obj, exe = directory / "mouse.obj", directory / "mouse.exe"
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS",
                            "/clang:--target=x86_64-pc-windows-msvc", "/I" + temporary, "/c",
                            str(ROOT / "tests/test_physical_mouse.c"), "/Fo" + str(obj)],
                           cwd=ROOT, env=env, check=True)
            subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(exe)], env=env, check=True)
            subprocess.run([str(exe)], env=env, check=True, timeout=30)

    def test_confirmed_controller_unplug_allows_android_visibility_choice(self):
        extract = test_touch_controls.TouchControlsTest._method
        host = (ROOT / "android/host/bioshock_touch.c").read_text(encoding="utf-8")
        program = r'''
#include <assert.h>
#include <stdint.h>
static int physical, removed, owned=1, enabled=1;
static uint32_t latch;
static int void_machine_is_owned(void){return owned;}
static int pad_present(void){return physical;}
static int (*void_input_pad_present)(void)=pad_present;
static int void_bioshock_touch_enabled(void){return enabled;}
static int void_vm_writable(uint32_t address,uint32_t size){assert(address==0x11171E38 && size==4);return 1;}
#define MEM32(address) latch
int void_input_expected_pad_removal(void){return removed;}
''' + extract(host, "void void_bioshock_touch_xinput_state(") + r'''
int main(void){
    physical=1;void_bioshock_touch_xinput_state(0,1);
    latch=1;physical=0;void_bioshock_touch_xinput_state(0,0);assert(latch==1);
    removed=1;void_bioshock_touch_xinput_state(0,0);assert(latch==0);
    latch=1;void_bioshock_touch_xinput_state(1,0);assert(latch==1);
    owned=0;void_bioshock_touch_xinput_state(0,0);assert(latch==1);
    owned=1;physical=1;void_bioshock_touch_xinput_state(0,0);assert(latch==1);
    // A subsequent virtual controller in gameplay retains its ordinary loss semantics.
    physical=0;void_bioshock_touch_xinput_state(0,1);void_bioshock_touch_xinput_state(0,0);assert(latch==1);
    enabled=0;void_bioshock_touch_xinput_state(0,0);assert(latch==0);
}
'''
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source, obj, exe = directory/"unplug.c", directory/"unplug.obj", directory/"unplug.exe"
            source.write_text(program, encoding="utf-8")
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11", "/c", str(source), "/Fo"+str(obj)], env=env, check=True)
            subprocess.run([str(linker), "/nologo", str(obj), "/OUT:"+str(exe)], env=env, check=True)
            subprocess.run([str(exe)], env=env, check=True)
