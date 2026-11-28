"""The original imported enemy-health artwork stays visible at enlarged HUD scales."""
import shutil
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class HudHealthAnchorTest(unittest.TestCase):
    def test_original_controller_gauge_bounds_and_frozen_overlay(self):
        program = r"""
const fs=require('fs'),vm=require('vm'),assert=require('assert');
const r={PortSaved:1,PortStageWidth:1560,PortHudClear:109,PortHudMode:1,
 centerBox:{EnemyType:{},FrozenHealth:{}},rightBox:{},HandsIcons:{},PhotoDisplayBox:{},
 PortX_centerBox_EnemyType:479.3,PortY_centerBox_EnemyType:317.4,
 PortXS_centerBox_EnemyType:49.305725,PortYS_centerBox_EnemyType:49.305725,
 PortX_centerBox_FrozenHealth:479.3,PortY_centerBox_FrozenHealth:294.35,
 PortXS_centerBox_FrozenHealth:49.305725,PortYS_centerBox_FrozenHealth:49.305725};
r._root=r;vm.runInNewContext(fs.readFileSync(process.argv[1],'utf8'),r);
// Retail HUDRadial EnemyType -> iconHolder -> Darkener -> imported GlassCover,
// including the sharedlibrary.swf art bounds, in authored stage coordinates.
const top=-43.9+1.4-294.5+(-62)*1.695282;
const bottom=-43.9+1.4-294.5+62*1.695282;
const arc=-43.9+1.4-294.5;
let previous,previousScale;
for(const scale of [1,1.25,1.5,1.5,1]){
 r.PortHudScale=scale;r.PortLayout();
 const e=r.centerBox.EnemyType,f=r.centerBox.FrozenHealth;
 assert(Math.abs(e._y+arc*e._yscale/100-180)<1e-6,'health arc centre is not 25% down the stage');
 assert(e._y+top*e._yscale/100>=1,'health arc clips above the screen');
 assert(e._y+bottom*e._yscale/100<360,'health arc overlaps the reticle');
 assert(Math.abs((e._y-f._y)/scale-23.05)<1e-6,'frozen overlay drifts');
 const now=[e._x,e._y,e._xscale,e._yscale,f._y];
 if(previous&&scale===previousScale)assert.deepEqual(now,previous);
 previous=now;previousScale=scale;
}
console.log('PASS retail enemy arc is centred at 25% of stage height at 100-150% HUD scale; frozen overlay aligned');
"""
        subprocess.run([shutil.which("node"), "-e", program,
                        str(ROOT / "android/flash/hud_layout.as")], check=True)

    def test_pc_and_controller_gauges_keep_retail_horizontal_centres(self):
        program = r"""
const fs=require('fs'),vm=require('vm'),assert=require('assert');
for(const [x,y,s] of [[478.35,279.6,.37295532],[479.3,317.4,.49305725]])
for(const width of [960,1280,1560,1616])for(const scale of [1,1.5])
for(const clear of [0,109,400])for(const mode of [0,1]){
 const r={PortSaved:1,PortStageWidth:width,PortHudScale:scale,PortHudClear:clear,PortHudMode:mode,
  centerBox:{EnemyType:{}},rightBox:{},HandsIcons:{},PhotoDisplayBox:{},
  PortX_centerBox_EnemyType:x,PortY_centerBox_EnemyType:y,
  PortXS_centerBox_EnemyType:s*100,PortYS_centerBox_EnemyType:s*100};
 r._root=r;vm.runInNewContext(fs.readFileSync(process.argv[1],'utf8'),r);r.PortLayout();
 // Retail sharedlibrary GlassCover is symmetric about x=0. Its three ancestor
 // translations are +1,-9,-149 twips; preserve this authored subpixel offset.
 const artCentre=(1-9-149)/20;
 const actual=r._x+r.centerBox._x+r.centerBox.EnemyType._x+artCentre*r.centerBox.EnemyType._xscale/100;
 const retailOffset=x-480+artCentre*s;
 assert(Math.abs(actual-(width/2+retailOffset*scale))<1e-6,'enemy gauge drifts with aspect or Pause clearance');
 assert(Math.abs(actual-width/2)<8,'enemy gauge is not centred');
 const arc=-43.9+1.4-294.5;
 const top=arc-62*1.695282;
 const gauge=r.centerBox.EnemyType;
 assert(Math.abs(gauge._y+arc*gauge._yscale/100-180)<1e-6,'health arc centre is not 25% down the stage');
 assert(gauge._y+top*gauge._yscale/100>0,'PC or controller arc clips');
}
console.log('PASS retail PC/controller health is centred at 25% height and on the horizontal centre');
"""
        subprocess.run([shutil.which("node"), "-e", program,
                        str(ROOT / "android/flash/hud_layout.as")], check=True)
