"""Reload hold, double tap, and the wheel's pause/close state machine."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ReloadWheelTest(unittest.TestCase):
    def test_production_radial_script_latches_category_and_restores_physical_input(self):
        script = r'''
const fs=require('fs'),vm=require('vm'),assert=require('assert');
for(const mode of [0,1])for(const commit of [0,1])for(const autoSwap of [false,true]){
 let paused=false,look=true,equipped=[],opens=0;
 const root={AutoSwap:autoSwap,weaponSelected:'Pistol',abilitySelected:'ElectricBoltAbility',
  fscommand(command,args){
   if(args==='Command=ForceUnPause')paused=false;
   if(args==='Command=UnKillLook')look=true;
  },
  SelectedWeapon(name){equipped.push(name);},SelectedAbility(name){equipped.push(name);}};
 function icon(){return {_currentframe:2,gotoAndPlay(frame){this._currentframe=frame;if(frame===7){paused=true;look=false;}},gotoAndStop(frame){this._currentframe=frame;}};}
 root.HandsIcons={_visible:true,_alpha:100,
  weaponScrollBar:{slotsFilled:2,wpnMenu0:icon(),wpnMenu1:icon()},
  abilityScrollBar:{slotsFilled:2,abilityMenu0:icon(),abilityMenu1:icon()}};
 root.OpenWeaponMenu=()=>{++opens;root.weaponScrollActive=true;};
 root.OpenAbilityMenu=()=>{++opens;root.abilityScrollActive=true;};
 root._root=root;vm.runInNewContext(fs.readFileSync(process.argv[1],'utf8'),root);
 root.PortTouchRadialDrive(String(mode));assert(paused&&!look&&!root.AutoSwap);
 root.PortTouchRadialDrive(String(mode));assert.equal(opens,1);
 root.PortTouchRadialDrive(String(1-mode));assert.equal(opens,1);
 assert.equal(root.PortTouchRadialMode,String(mode));
 assert.equal(Boolean(root.weaponScrollActive),mode===0);
 assert.equal(Boolean(root.abilityScrollActive),mode===1);
 // Stale opposite-category active state must not affect the committed category.
 root.weaponScrollActive=root.abilityScrollActive=true;
 root.weaponSelectedByRadial=root.abilitySelectedByRadial=true;
 root.PortTouchRadialClose(String(commit));
 assert(!paused&&look&&root.AutoSwap===autoSwap&&!root.weaponScrollActive&&!root.abilityScrollActive);
 assert.equal(equipped.length,commit);assert.equal(root.HandsIcons._visible,false);
 if(commit)assert.equal(equipped[0],mode===0?'Pistol':'ElectricBoltAbility');
 root.PortTouchRadialClose('1');root.PortTouchRadialEnd(String(1-mode));assert.equal(equipped.length,commit);
 // A fresh gesture chooses its own category; the previous latch has gone.
 root.PortTouchRadialDrive(String(1-mode));assert.equal(opens,2);
 root.weaponSelectedByRadial=root.abilitySelectedByRadial=true;
 root.PortTouchRadialEnd(String(mode));assert.equal(equipped.at(-1),mode===0?'ElectricBoltAbility':'Pistol');
 assert.equal(root.AutoSwap,autoSwap);
}
console.log('PASS production radial AS: both latched rows, ignored mode change, commit/cancel/legacy end, repeat close, restored physical AutoSwap');
'''
        subprocess.run(['node', '-e', script, str(ROOT / 'android/flash/hud_touch.as')], check=True, timeout=10)

    def test_hold_double_tap_and_every_exit_clears_pause(self):
        java = Path(os.environ.get("JAVA_HOME", "C:/Portable/jdk-24.0.1")) / "bin"
        program = r'''
package org.bioshock.port;
public class ReloadWheelCheck {
    static void check(boolean condition, String message) { if (!condition) throw new AssertionError(message); }
    public static void main(String[] args) {
        check(ReloadGesture.HOLD_MS >= 200 && ReloadGesture.HOLD_MS <= 250, "hold");
        check(ReloadGesture.DOUBLE_MS >= ReloadGesture.HOLD_MS, "double window");
        ReloadGesture wheel = new ReloadGesture();
        wheel.radial = true;
        wheel.doubleTap = true;
        // A single tap reloads and does not open or toggle.
        check(wheel.down(10, 10, 0) == 0, "down");
        check(wheel.wantsHold(), "hold armed");
        check(wheel.up(10, 10, 80, 8, 1, false) == ReloadGesture.RELOAD, "tap reloads");
        check(wheel.state() == ReloadGesture.IDLE && !wheel.paused(), "tap idle");
        // The second tap toggles and does not reload. A later tap reloads again.
        check(wheel.down(10, 10, 100) == 0, "second down");
        check(wheel.up(12, 11, 160, 8, 1, false) == ReloadGesture.TOGGLE, "double tap toggles");
        check(wheel.down(10, 10, 500) == 0 && wheel.up(10, 10, 560, 8, 1, false) == ReloadGesture.RELOAD, "third reloads");
        // Holding opens the equipped wheel. Movement before the hold is the first aim.
        wheel.down(100, 100, 1000);
        wheel.move(20, 100, 1, false);
        check(wheel.holdMatured(false, 1) == ReloadGesture.OPENED, "open");
        check(wheel.paused() && wheel.open() && wheel.mode() == ReloadGesture.WEAPON, "inside the circle stays weapons");
        check(wheel.aimed() && wheel.stickX() < 0 && wheel.stickX() >= -1f, "west slot");
        check(wheel.move(-30, 100, 1, false) == 0, "past the rim");
        check(wheel.mode() == ReloadGesture.WEAPON && wheel.stickX() < 0, "left stays weapons");
        // Vertical aim also keeps the opening weapon category.
        int moved = wheel.move(90, 30, 1, false);
        check(moved == 0 && wheel.mode() == ReloadGesture.WEAPON && wheel.stickY() > 0, "vertical keeps mode");
        // Neither rightward aim inside the circle nor beyond its rim changes category.
        check(wheel.move(180, 100, 1, false) == 0 && wheel.mode() == ReloadGesture.WEAPON, "east weapon");
        check(wheel.move(230, 100, 1, false) == 0, "right stays weapons");
        check(wheel.mode() == ReloadGesture.WEAPON && wheel.stickX() > 0, "weapon half");
        // Release commits and clears the pause. A second close is a no-op.
        int closed = wheel.up(180, 100, 1400, 8, 1, false);
        check((closed & ReloadGesture.CLOSED) != 0 && (closed & ReloadGesture.COMMIT) != 0, "commit");
        check(!wheel.paused() && wheel.state() == ReloadGesture.IDLE, "unpaused");
        check(wheel.exit() == 0 && wheel.up(180, 100, 1500, 8, 1, false) == 0, "second close");
        // A late hold callback cannot reopen after the finger is gone.
        wheel.down(0, 0, 2000);
        check(wheel.exit() == 0, "exit before open");
        check(wheel.holdMatured(true, 1) == 0 && !wheel.paused() && !wheel.open(), "stale hold");
        // Focus loss, cancel, and a context change each close an open wheel without committing.
        for (int path = 0; path < 3; ++path) {
            wheel.down(50, 50, 3000 + path * 1000L);
            check(wheel.holdMatured(path == 2, 1) == ReloadGesture.OPENED, "reopen");
            wheel.move(50, 10, 1, path == 2);
            check(wheel.aimed(), "aimed");
            int flags = wheel.exit();
            check(flags == ReloadGesture.CLOSED && !wheel.paused() && !wheel.aimed(), "exit " + path);
            check(wheel.exit() == 0, "exit twice " + path);
        }
        // Returning to the dead zone keeps the selection that was aimed.
        wheel.down(100, 100, 8000);
        wheel.holdMatured(false, 1);
        wheel.move(-30, 100, 1, false);
        wheel.move(100, 100, 1, false);
        check(wheel.aimed() && wheel.stickX() == 0 && wheel.mode() == ReloadGesture.WEAPON, "center keeps aim");
        closed = wheel.up(100, 100, 8400, 8, 1, false);
        check((closed & ReloadGesture.COMMIT) != 0 && !wheel.paused(), "center commits");
        // Every sector and arbitrary overdrag distance stays in the opening category,
        // even when the last equipped-hands snapshot changes before move or final UP.
        for (int category = 0; category < 2; ++category)
            for (float density : new float[]{0.5f, 1f, 4f})
            for (float distance : new float[]{0.1f, 0.8f, 1.049f, 1.051f, 2f, 1000f})
            for (int direction = 0; direction < 16; ++direction)
            for (boolean beforeHold : new boolean[]{false, true}) {
                double angle = direction * Math.PI / 8;
                float x = 100 + (float)Math.cos(angle) * distance * ReloadGesture.RADIUS_DP * density;
                float y = 100 + (float)Math.sin(angle) * distance * ReloadGesture.RADIUS_DP * density;
                wheel.down(100, 100, 9000);
                if (beforeHold) wheel.move(x, y, density, category == 1);
                wheel.holdMatured(category == 1, density);
                check(wheel.mode() == category, "opening category");
                check(wheel.move(x, y, density, category != 1) == 0, "no category event");
                check(wheel.mode() == category && Math.hypot(wheel.stickX(), wheel.stickY()) <= 1.00001, "locked normalized aim");
                wheel.up(x, y, 11000, 8, density, category != 1);
                check(wheel.mode() == category && !wheel.paused(), "release category");
            }
        // The wheel setting off still reloads a long stationary press and ignores the hold.
        wheel.radial = false;
        wheel.down(0, 0, 9000);
        check(!wheel.wantsHold(), "no hold");
        check(wheel.holdMatured(false, 1) == 0 && !wheel.open() && !wheel.paused(), "off rejects late hold");
        check(wheel.up(0, 0, 9800, 8, 1, false) == ReloadGesture.RELOAD, "long press reloads");
        // A drag is not a tap, so it neither reloads nor toggles.
        wheel.doubleTap = true;
        wheel.down(0, 0, 10000);
        check(wheel.up(40, 0, 10040, 8, 1, false) == 0, "drag");
        System.out.println("PASS reload wheel state machine: tap, double tap, both wheels, commit, and every exit unpauses");
    }
}
'''
        with tempfile.TemporaryDirectory(prefix="reload-wheel-") as temporary:
            path = Path(temporary) / "ReloadWheelCheck.java"
            path.write_text(program, encoding="utf-8")
            subprocess.run([java / "javac.exe", "--release", "8", "-encoding", "UTF-8", "-d", temporary,
                            ROOT / "android/app/src/org/bioshock/port/ReloadGesture.java", path], check=True)
            subprocess.run([java / "java.exe", "-ea", "-cp", temporary, "org.bioshock.port.ReloadWheelCheck"], check=True)


if __name__ == "__main__":
    unittest.main()
