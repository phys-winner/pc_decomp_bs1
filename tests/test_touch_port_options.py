"""Focused touch-option gates and original Flash captions, using production methods."""
from pathlib import Path
import os, shutil, subprocess, tempfile, unittest
from tests.test_mobile_shaders import function
ROOT=Path(__file__).resolve().parents[1]
JAVA=ROOT/'android/app/src/org/bioshock/port'
class TouchPortOptionsTest(unittest.TestCase):
 def test_flash_options(self):
  source=(ROOT/'android/flash/port_settings.as').read_text(encoding='utf-8')
  methods='\n'.join(function(source,'function '+x+'(') for x in ['PortText','PortSectionKeys','PortSectionSplit','PortChoices','PortCaption','PortBoolean'])
  program='''const assert=require('assert');global._root=global;PortRussian=false;
const values={ammoSwitchButton:'0',reloadAmmoLongPress:'1',weaponSwitch:'0'};
PortSliderValue=k=>values[k];
'''+methods+'''
for(const key of Object.keys(values)){assert(PortSectionKeys(5).includes(key));assert.deepEqual(PortChoices(key),['0','1']);}
assert.equal(PortSectionSplit(5),4);
assert.equal(PortCaption('ammoSwitchButton'),'Ammo switch button: Off');
assert.equal(PortCaption('reloadAmmoLongPress'),'Ammo hold: switch+reload: On');
assert.equal(PortCaption('weaponSwitch'),'Weapon switching: Current');
values.weaponSwitch='1';assert.equal(PortCaption('weaponSwitch'),'Weapon switching: Weapon list');
PortRussian=true;assert(PortCaption('weaponSwitch').includes('Список оружия'));
assert(PortCaption('reloadAmmoLongPress').includes('Вкл.'));
'''
  subprocess.run([shutil.which('node'),'-e',program],check=True,timeout=20)
 def test_ammo_visibility_and_longpress_gates(self):
  source=(JAVA/'GameControls.java').read_text(encoding='utf-8')
  methods='\n'.join(function(source,x) for x in ['private boolean ammoButtonVisible(', 'private float ammoButtonX(', 'private float ammoButtonY(', 'private boolean ammoButtonHit('])
  hold=source.split('private final Runnable ammoHold=',1)[1].split('\n    };',1)[0]+'\n    };'
  program='''package org.bioshock.port;
public class AmmoGateCheck {
 static final int HANDS_HOLDING=1<<16,HANDS_MELEE=1<<19,CONTEXT_CINEMATIC=1<<12;
 boolean ammoSwitchButton,playing=true,touchEnabled=true,editing,reloadAmmoLongPress=true,ios;
 int weaponSlots=HANDS_HOLDING,vehicleFlags,ammoId=2,swallowed=-1;float dp=1,scale=1,uiScale=1;
 boolean iosScheme(){return ios;}int getWidth(){return 1280;}int getHeight(){return 720;}
 static class TouchInput {static final int AMMO_DOWN=1<<19;int count;void pulse(int bit){assert bit==AMMO_DOWN;++count;}}
 static class HapticFeedbackConstants {static final int LONG_PRESS=2;}
 TouchInput input=new TouchInput();void haptic(int x){}
 Runnable ammoHold='''+hold+methods+'''
 public static void main(String[] args){AmmoGateCheck g=new AmmoGateCheck();
 assert !g.ammoButtonVisible();g.ammoSwitchButton=true;assert g.ammoButtonVisible();assert g.ammoButtonHit(300,660);assert !g.ammoButtonHit(100,660);
 g.ios=true;assert g.ammoButtonHit(980,56);g.weaponSlots|=HANDS_MELEE;assert !g.ammoButtonVisible();g.weaponSlots=HANDS_HOLDING;
 g.touchEnabled=false;assert !g.ammoButtonVisible();g.touchEnabled=true;g.editing=true;assert !g.ammoButtonVisible();g.editing=false;
 g.reloadAmmoLongPress=false;g.ammoHold.run();assert g.input.count==0&&g.ammoId==-1;
 g.ammoId=3;g.reloadAmmoLongPress=true;g.ammoHold.run();assert g.input.count==1&&g.ammoId==-1;
 g.ammoId=4;g.playing=false;g.ammoHold.run();assert g.input.count==1;
 }}'''
  with tempfile.TemporaryDirectory() as t:
   p=Path(t)/'AmmoGateCheck.java';p.write_text(program,encoding='utf-8');j=Path(os.environ['JAVA_HOME'])/'bin'
   subprocess.run([j/'javac.exe','-encoding','UTF-8','-d',t,p],check=True,timeout=30)
   subprocess.run([j/'java.exe','-ea','-cp',t,'org.bioshock.port.AmmoGateCheck'],check=True,timeout=20)
if __name__=='__main__':unittest.main()
