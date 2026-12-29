"""Execute production event classifiers, Activity routing and pad axis/button decoding."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from tests import test_touch_controls

ROOT = Path(__file__).resolve().parents[1]
JAVA = ROOT / 'android/app/src/org/bioshock/port'


class GamepadMouseRoutingTest(unittest.TestCase):
    def test_event_source_wins_over_composite_device_sources(self):
        extract = test_touch_controls.TouchControlsTest._method
        mouse = (JAVA / 'PhysicalMouse.java').read_text(encoding='utf-8')
        pad = (JAVA / 'GamepadInput.java').read_text(encoding='utf-8')
        activity = (JAVA / 'GameActivity.java').read_text(encoding='utf-8')
        keyboard = (JAVA / 'KeyboardBindings.java').read_text(encoding='utf-8')
        keyboard_methods = '\n'.join(extract(keyboard, x) for x in (
            'static boolean alphabeticDevice(KeyEvent', 'static boolean alphabeticDevice(InputDevice',
            'static int mislabeledVk(', 'static int scanVk('))
        mouse_methods = '\n'.join(extract(mouse, x) for x in (
            'static boolean mouseSource(', 'private static boolean isMouse(',
            'static boolean isMouseNavigation(', 'static boolean wantsCapture('))
        pad_methods = '\n'.join(extract(pad, x) for x in (
            'static boolean systemKeys(', 'static boolean hasPadControls(', 'static boolean isGamepad(',
            'private static boolean realController(', 'void lookAcceleration(', 'long openerDownTime(',
            'private static boolean padDirection(', 'private void submitConnected()',
            'private static int button(', 'private static float raw(', 'private static int stick(',
            'boolean key(', 'boolean motion(', 'private void submit()', 'void release(', 'void focus('))
        pad_methods += '\n' + extract(pad, 'private final Runnable dropVirtual') + ';'
        dispatch = extract(activity, '@Override public boolean dispatchGenericMotionEvent(').replace('android.view.', '')
        program = r'''
import java.util.*;
class InputDevice {
    static final int SOURCE_GAMEPAD=0x401,SOURCE_JOYSTICK=0x1000010,SOURCE_DPAD=0x201,
        SOURCE_MOUSE=0x2002,SOURCE_MOUSE_RELATIVE=0x20004,SOURCE_TOUCHPAD=0x100008;
    final int sources; boolean standard=true,axes=true,buttons=true,virtual;int keyboard;String name="pad";
    static final int KEYBOARD_TYPE_ALPHABETIC=2,SOURCE_KEYBOARD=0x101;
    boolean letterKeys;
    InputDevice(int sources){this.sources=sources;}
    boolean isVirtual(){return virtual;} int getKeyboardType(){return keyboard;} String getName(){return name;}
    boolean supportsSource(int source){return (sources&source)==source;}
    boolean[] hasKeys(int... codes){boolean[] supported=new boolean[codes.length];
        for(int i=0;i<codes.length;++i)supported[i]=codes[i]>=96?buttons:letterKeys;return supported;}
    Object getMotionRange(int axis,int source){return axes && (standard || (axis!=11&&axis!=14)) ? this:null;}
}
class InputEvent {
    int getDeviceId(){return device==null||device.isVirtual()?-1:4;}
    int source;InputDevice device;
    int getSource(){return source;}InputDevice getDevice(){return device;}
    boolean isFromSource(int type){return (source&type)==type;}
}
class MotionEvent extends InputEvent {
    static final int AXIS_X=0,AXIS_Y=1,AXIS_Z=11,AXIS_RZ=14,AXIS_RX=12,AXIS_RY=13,
        AXIS_HAT_X=15,AXIS_HAT_Y=16,AXIS_LTRIGGER=17,AXIS_RTRIGGER=18,AXIS_BRAKE=23,AXIS_GAS=22,
        ACTION_MOVE=2,TOOL_TYPE_MOUSE=3,TOOL_TYPE_STYLUS=2,TOOL_TYPE_ERASER=4;
    int tool=0,count=1;float[] axes=new float[30];
    MotionEvent(int source,InputDevice device){this.source=source;this.device=device;}
    int getPointerCount(){return count;}int getToolType(int i){return tool;}int getActionMasked(){return ACTION_MOVE;}
    float getAxisValue(int axis){return axes[axis];}
}
class KeyEvent extends InputEvent {
    static final int ACTION_DOWN=0,ACTION_UP=1,FLAG_CANCELED=32,
        KEYCODE_DPAD_UP=19,KEYCODE_DPAD_DOWN=20,KEYCODE_DPAD_LEFT=21,KEYCODE_DPAD_RIGHT=22,
        KEYCODE_BUTTON_START=108,KEYCODE_BUTTON_SELECT=109,KEYCODE_BUTTON_THUMBL=106,KEYCODE_BUTTON_THUMBR=107,
        KEYCODE_BUTTON_L1=102,KEYCODE_BUTTON_R1=103,KEYCODE_BUTTON_A=96,KEYCODE_BUTTON_B=97,
        KEYCODE_BUTTON_X=99,KEYCODE_BUTTON_Y=100,KEYCODE_BUTTON_L2=104,KEYCODE_BUTTON_R2=105,
        KEYCODE_BACK=4,KEYCODE_FORWARD=125,KEYCODE_Q=45,KEYCODE_A=29,KEYCODE_Z=54;
    int key,action,flags,repeat,scan; int getScanCode(){return scan;}
    long getDownTime(){return 1234L;}
    static boolean isGamepadButton(int code){return code>=96 && code<=110;}
    KeyEvent(int source,InputDevice device,int key,int action){this.source=source;this.device=device;this.key=key;this.action=action;}
    int getKeyCode(){return key;}int getAction(){return action;}int getFlags(){return flags;}int getRepeatCount(){return repeat;}
}
class Handler {
    Runnable pending;
    void postDelayed(Runnable r,long ms){pending=r;}
    void post(Runnable r){r.run();}
    void removeCallbacks(Runnable r){if(pending==r)pending=null;}
}
class KeyboardBindings { /* KEYBOARD */ }
class GameActivity {
    static int[] state;static int submissions;
    static void nativeGamepad(boolean present,boolean ps,int buttons,int lt,int rt,int lx,int ly,int rx,int ry){
        state=new int[]{present?1:0,buttons,lt,rt,lx,ly,rx,ry};++submissions;
    }
}
class PhysicalMouse {
    /* MOUSE */
    int events;
    // The remainder of motion deals with mouse coordinates; test its production admission predicate.
    boolean motion(MotionEvent e,boolean captured){if(!isMouse(e))return false;++events;return true;}
}
class GamepadInput {
    private static final int PAD_UP=1,PAD_DOWN=2,PAD_LEFT=4,PAD_RIGHT=8;
    private static final long RUMBLE_POLL_MS=40;
    Handler handler=new Handler();Runnable rumblePoll=()->{};
    int arrivals;Runnable connectionChanged=()->++arrivals;
    int keys,hat;float leftX,leftY,rightX,rightY,leftTrigger,rightTrigger,keyLeftTrigger,keyRightTrigger;
    boolean present,playStation,rumblePolling,focused=true,lookAcceleration,virtualActive;
    long openerDownTime;
    void note(InputEvent e){}void rumble(int motors){}static boolean attached(){return true;}
    /* PAD */
}
class Base {public boolean dispatchGenericMotionEvent(MotionEvent e){return false;}}
public class RoutingCheck extends Base {
    boolean started=true;PhysicalMouse mouse=new PhysicalMouse();GamepadInput gamepad=new GamepadInput();
    /* DISPATCH */
    static void state(int... expected){assert Arrays.equals(GameActivity.state,expected):Arrays.toString(GameActivity.state);}
    public static void main(String[] args){
        for(int sources:new int[]{InputDevice.SOURCE_GAMEPAD|InputDevice.SOURCE_JOYSTICK,
                InputDevice.SOURCE_GAMEPAD|InputDevice.SOURCE_JOYSTICK|InputDevice.SOURCE_MOUSE|InputDevice.SOURCE_TOUCHPAD}){
            RoutingCheck r=new RoutingCheck();InputDevice d=new InputDevice(sources);
            MotionEvent e=new MotionEvent(InputDevice.SOURCE_JOYSTICK,d);
            e.axes[0]=.5f;e.axes[1]=-1;e.axes[11]=-1;e.axes[14]=.25f;
            e.axes[17]=.25f;e.axes[23]=.75f;e.axes[18]=.5f;e.axes[22]=1;e.axes[15]=-1;e.axes[16]=1;
            assert r.dispatchGenericMotionEvent(e)&&r.mouse.events==0;
            state(1,6,191,255,16384,32767,-32767,-8192);
            r.gamepad.lookAcceleration(true);
            state(1,6,191,255,16384,32767,-32767,-20479);
            e.axes[11]=.1f;e.axes[14]=0;
            assert r.dispatchGenericMotionEvent(e);
            state(1,6,191,255,16384,32767,3277,0);
            r.gamepad.lookAcceleration(false);
            e.axes=new float[30];e.axes[0]=Float.NaN;e.axes[1]=Float.POSITIVE_INFINITY;
            assert r.dispatchGenericMotionEvent(e);state(1,0,0,0,0,0,0,0);
            d.standard=false;e.axes[12]=1;e.axes[13]=-1;
            assert r.dispatchGenericMotionEvent(e);state(1,0,0,0,0,0,32767,32767);
            KeyEvent k=new KeyEvent(InputDevice.SOURCE_GAMEPAD,d,96,0);
            assert r.gamepad.key(k);assert GameActivity.state[1]==0x1000;
            k.action=1;assert r.gamepad.key(k);assert GameActivity.state[1]==0;
            k.source=InputDevice.SOURCE_DPAD;k.key=19;k.action=0;
            assert r.gamepad.key(k);assert GameActivity.state[1]==1;
            k.action=1;assert r.gamepad.key(k);assert GameActivity.state[1]==0;
            k.source=InputDevice.SOURCE_GAMEPAD;k.key=4;
            assert !PhysicalMouse.isMouseNavigation(k)&&!r.gamepad.key(k);
            int[][] mapping={{19,1},{20,2},{21,4},{22,8},{108,16},{109,32},{106,64},{107,128},
                {102,256},{103,512},{96,4096},{97,8192},{99,16384},{100,32768}};
            for(int[] pair:mapping){
                k=new KeyEvent(InputDevice.SOURCE_GAMEPAD,d,pair[0],0);
                assert r.gamepad.key(k)&&GameActivity.state[1]==pair[1];
                k.action=1;assert r.gamepad.key(k)&&GameActivity.state[1]==0;
            }
            e.axes=new float[30];assert r.dispatchGenericMotionEvent(e);
            for(int code:new int[]{104,105}){
                k=new KeyEvent(InputDevice.SOURCE_GAMEPAD,d,code,0);
                assert r.gamepad.key(k)&&GameActivity.state[code==104?2:3]==255;
                k.action=1;assert r.gamepad.key(k)&&GameActivity.state[code==104?2:3]==0;
            }
            k=new KeyEvent(InputDevice.SOURCE_GAMEPAD,d,96,0);k.flags=KeyEvent.FLAG_CANCELED;
            assert r.gamepad.key(k)&&GameActivity.state[1]==0;
            k.flags=0;k.repeat=1;int repeatBefore=GameActivity.submissions;
            assert r.gamepad.key(k)&&GameActivity.submissions==repeatBefore;
            r.gamepad.focus(false);state(1,0,0,0,0,0,0,0);
            r.gamepad.release(false);state(0,0,0,0,0,0,0,0);
            int count=GameActivity.submissions;
            for(int source:new int[]{InputDevice.SOURCE_MOUSE,InputDevice.SOURCE_TOUCHPAD,InputDevice.SOURCE_MOUSE_RELATIVE}){
                MotionEvent m=new MotionEvent(source,d);
                assert r.dispatchGenericMotionEvent(m)&&GameActivity.submissions==count;
                KeyEvent back=new KeyEvent(source,d,4,0);assert PhysicalMouse.isMouseNavigation(back);
            }
            assert r.mouse.events==3;
            MotionEvent finger=new MotionEvent(0x1002,d);finger.tool=1;
            assert !r.dispatchGenericMotionEvent(finger);
        }
        assert !PhysicalMouse.wantsCapture(false,true,2); // pad-only device has no mouse sources
        assert PhysicalMouse.wantsCapture(true,true,2); // composite pointer is capture eligible
        assert !PhysicalMouse.wantsCapture(true,false,2)&&!PhysicalMouse.wantsCapture(true,true,3);
        InputDevice confusing=new InputDevice(InputDevice.SOURCE_GAMEPAD|InputDevice.SOURCE_DPAD|InputDevice.SOURCE_JOYSTICK);
        confusing.axes=false;confusing.keyboard=2;
        assert !GamepadInput.isGamepad(confusing);
        GamepadInput pad=new GamepadInput();int before=GameActivity.submissions;
        for(int source:new int[]{0x101,InputDevice.SOURCE_DPAD,confusing.sources}) {
            for(int code:new int[]{3,24,25,26,79,85,164,29,32,47,51,33,46,62,41,31,61,113,59,7,16})
                assert !pad.key(new KeyEvent(source,confusing,code,0));
            KeyEvent arrow=new KeyEvent(source,confusing,19,0);arrow.scan=103;assert !pad.key(arrow);
        }
        assert before==GameActivity.submissions && pad.arrivals==0;
        KeyEvent mislabeled=new KeyEvent(confusing.sources,confusing,96,0);mislabeled.scan=17;
        assert !pad.key(mislabeled) && KeyboardBindings.mislabeledVk(mislabeled)=='W';
        // A button-only BT pad can deliver its actual face buttons through a KEYBOARD source.
        assert pad.key(new KeyEvent(0x101,confusing,96,0)) && pad.arrivals==1;
        assert pad.openerDownTime()==1234;
        assert pad.key(new KeyEvent(0x101,confusing,96,1)) && pad.arrivals==1;
        confusing.keyboard=0;confusing.buttons=false;assert !GamepadInput.isGamepad(confusing);
        confusing.buttons=true;assert GamepadInput.isGamepad(confusing);
        for(String n:new String[]{"gpio-keys","gpio_keys","uinput-fpc-key","uinput-goodix-key","goodix-fingerprint"}) {
            confusing.name=n;assert !GamepadInput.isGamepad(confusing);
            assert !pad.key(new KeyEvent(InputDevice.SOURCE_GAMEPAD,confusing,96,0));
        }
        confusing.name="mouse";assert !GamepadInput.isGamepad(new InputDevice(InputDevice.SOURCE_MOUSE));
        InputDevice merged=new InputDevice(0x101|InputDevice.SOURCE_GAMEPAD|InputDevice.SOURCE_JOYSTICK);
        merged.keyboard=1;merged.letterKeys=true;assert !GamepadInput.isGamepad(merged);
        GamepadInput mergedPad=new GamepadInput();MotionEvent neutral=new MotionEvent(InputDevice.SOURCE_JOYSTICK,merged);
        assert mergedPad.motion(neutral)&&!mergedPad.present;
        neutral.axes[0]=.7f;assert mergedPad.motion(neutral)&&mergedPad.present;
        InputDevice virtual=new InputDevice(InputDevice.SOURCE_GAMEPAD);virtual.virtual=true;
        GamepadInput simulated=new GamepadInput();
        assert simulated.key(new KeyEvent(virtual.sources,virtual,96,0))&&!simulated.present;
        state(1,4096,0,0,0,0,0,0);
        assert simulated.key(new KeyEvent(virtual.sources,virtual,96,1))&&simulated.arrivals==0;
        simulated.handler.pending.run();state(0,0,0,0,0,0,0,0);
        assert simulated.key(new KeyEvent(virtual.sources,virtual,96,0));simulated.focus(false);
        state(0,0,0,0,0,0,0,0);
        System.out.println("PASS actual source classifiers/Activity routing and pad axes, aliases, hat, buttons, focus/disconnect; composite pad events bypass mouse");
    }
}
'''.replace('/* MOUSE */', mouse_methods).replace('/* PAD */', pad_methods).replace('/* DISPATCH */', dispatch).replace('/* KEYBOARD */', keyboard_methods)
        java = Path(os.environ.get('JAVA_HOME', 'C:/Portable/jdk-24.0.1')) / 'bin'
        with tempfile.TemporaryDirectory(prefix='bioshock-pad-mouse-') as temporary:
            source = Path(temporary) / 'RoutingCheck.java'
            source.write_text(program, encoding='utf-8')
            touch = test_touch_controls.touch_input_source(temporary)
            touch.write_text(touch.read_text(encoding="utf-8").replace("package org.bioshock.port;", ""), encoding="utf-8")
            subprocess.run([java / 'javac.exe', '--release', '8', '-d', temporary, source, touch], check=True)
            subprocess.run([java / 'java.exe', '-ea', '-cp', temporary, 'RoutingCheck'], check=True)
