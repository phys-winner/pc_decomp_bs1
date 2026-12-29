"""Exercise the actual HUD prompt script and the emitted photo overlay SWF records."""
import json
from pathlib import Path
import struct
import subprocess
import unittest

from tools.patch_hud_layout import add_controller_glyphs
from tools.patch_native_minigames import Bits, matrix, parse, placed, rect, tag_bytes, transformed


FLASH = Path(__file__).resolve().parents[1] / "android/flash"


def movie(tags):
    # Minimal 1280x720 HUD header, including the final End tag in tags.
    body = bytes.fromhex("80000320000001c20000180100") + tags
    return b"FWS\x06" + struct.pack("<I", len(body) + 8) + body


def background(ident):
    # Two frames from HUDRadial (421) or HUDPC (457), including the original Holder.
    return (struct.pack("<H", ident) +
            bytes.fromhex("02003f0302000000070040003f030200000007003f03020000000700bf0613000000360100") +
            struct.pack("<H", ident - 1) + bytes.fromhex("1be50464000100486f6c6465720040000000"))


class HudTransferTest(unittest.TestCase):
    def test_only_radial_xbox_use_has_a_separate_button_icon(self):
        js = r"""
const fs = require('fs'), vm = require('vm'), assert = require('node:assert/strict');
const root = {};
root._root = root;
vm.runInNewContext(fs.readFileSync(process.argv[1], 'utf8'), root);
root.PortTouchPromptMode = 2;
root.PortTouchLanguage = 'rus';
const use = msg => root.PortPrompt('UseFocus', msg);
assert.equal(use('ОБЫСКАТЬ (E)'), 'ОБЫСКАТЬ (A)');  // HUDPC uses the imported Cyrillic font.
assert.equal(use('Открыть двери'), 'Открыть двери (A)');
assert.equal(root.PortPrompt('HackFocus', 'ВЗЛОМАТЬ (V)'), 'ВЗЛОМАТЬ (X)');
assert.equal(root.PortPrompt('GathererSaveFocus', 'СПАСТИ (L)'), 'СПАСТИ (Y)');
assert.equal(root.PortPrompt('GathererKillFocus', 'СОБРАТЬ (K)'), 'СОБРАТЬ (X)');
root.PortRadialUseIcon = 1;
assert.equal(use('ОБЫСКАТЬ (E)'), 'ОБЫСКАТЬ');
assert.equal(use('ОБЫСКАТЬ'), 'ОБЫСКАТЬ');
assert.equal(use('ОБЫСКАТЬ (ЕЩЁ) (E)'), 'ОБЫСКАТЬ (ЕЩЁ)');
assert.equal(use(''), '');
assert.equal(root.PortPrompt('HackFocus', 'ВЗЛОМАТЬ (V)'), 'ВЗЛОМАТЬ (X)');
assert.equal(root.PortPrompt('GathererSaveFocus', 'СПАСТИ (L)'), 'СПАСТИ (Y)');
assert.equal(root.PortPrompt('Training', 'Нажмите (E)'), 'Нажмите (E)');
for (const [mode, suffix] of [[0,' (E)'],[1,' (тап по центру)'],[3,' \uE060'],[4,'']]) {
    root.PortTouchPromptMode = mode;
    assert.equal(use('ОБЫСКАТЬ (E)'), 'ОБЫСКАТЬ' + suffix);
}
"""
        subprocess.run(["node", "-e", js, FLASH / "hud_touch.as"], check=True, timeout=10)

    def read_rectangles(self, shape):
        """Decode straight edges and fills, since the advertised bounds alone do not draw anything."""
        self.assertEqual(struct.unpack_from("<H", shape)[0], 1000)
        bounds, offset = rect(shape, 2)
        self.assertEqual(shape[offset:offset+6], b"\x01\x00\x00\x00\x00\x00")  # black fill, no strokes
        bits = Bits(shape, offset + 6)
        self.assertEqual((bits.u(4), bits.u(4)), (1, 0))
        rectangles = []
        for change in (3, 1):  # MoveTo + FillStyle0, then MoveTo with the same fill
            self.assertEqual(bits.u(6), change)
            size = bits.u(5)
            x, y = bits.s(size), bits.s(size)
            if change == 3:
                self.assertEqual(bits.u(1), 1)
            corners = [(x, y)]
            for _ in range(4):
                self.assertEqual(bits.u(2), 3)  # straight edge
                size = bits.u(4) + 2
                self.assertEqual(bits.u(1), 1)
                dx, dy = bits.s(size), bits.s(size)
                self.assertNotEqual(dx == 0, dy == 0)
                x, y = x + dx, y + dy
                corners.append((x, y))
            self.assertEqual(corners.pop(), corners[0])
            xs, ys = zip(*corners)
            left, right, top, bottom = min(xs), max(xs), min(ys), max(ys)
            self.assertEqual(len(set(corners)), 4)
            self.assertEqual(set(corners), {(x, y) for x in (left, right) for y in (top, bottom)})
            self.assertTrue(bounds[0] <= left < right <= bounds[1] and bounds[2] <= top < bottom <= bounds[3])
            rectangles.append((left, right, top, bottom))
        self.assertEqual(bits.u(6), 0)
        self.assertEqual(bits.end(), len(shape))
        return sorted(rectangles)

    def test_photo_mattes_cover_edges_without_covering_the_photograph(self):
        js = """
const fs = require('fs'), vm = require('vm');
const root = {centerBox:{},rightBox:{},HandsIcons:{},PhotoDisplayBox:{}};
root._root = root;
vm.runInNewContext(fs.readFileSync(process.argv[1],'utf8'),root);
const screens = [[2400,1080],[2712,1220],[2340,1080],[3840,1080]];
console.log(JSON.stringify(screens.map(([w,h]) => {
    root.PortHudLayout(w * 720 / h, 1.5, 230, 1);
    return [w,h,root._x + root.PhotoDisplayBox._x];
})));
"""
        screens = json.loads(subprocess.check_output(["node", "-e", js, FLASH / "hud_layout.as"], timeout=10))
        for ident in (421, 457):
            payload = background(ident)
            before = parse(movie(payload[4:]))[2]
            source = movie(tag_bytes(39, payload, True) + tag_bytes(0, b""))
            tags = parse(add_controller_glyphs(source, ident))[2]
            self.assertEqual([t["code"] for t in tags], [2, 39, 0])
            self.assertEqual(tags[1]["payload"][:4], payload[:4])
            after = parse(movie(tags[1]["payload"][4:]))[2]
            self.assertEqual(after[:-4], before[:-3])  # frame 1 and action scripts untouched
            self.assertEqual(after[-2:], before[-2:])
            sides, holder = map(placed, after[-4:-2])
            self.assertEqual((sides["character"], sides["depth"], holder["depth"]), (1000, 1, 2))
            self.assertEqual(after[-3]["payload"], b"\x36\x02\x00" + before[-3]["payload"][3:])
            self.assertEqual(sides["matrix"], placed(before[-3])["matrix"])
            # Original BG and PhotoDisplayBox transforms from the two localized HUD movies.
            bg = matrix(bytes.fromhex("1e9d389900"), 0)[0]
            photo = matrix(bytes.fromhex("c8fff7400000"), 0)[0]
            left, right = [transformed(r, sides["matrix"], bg, photo)
                           for r in self.read_rectangles(tags[0]["payload"])]
            for w, h, offset in screens:
                with self.subTest(sprite=ident, width=w, height=h):
                    self.assertAlmostEqual(offset + 480, w * 360 / h)
                    self.assertLessEqual(left[0] + offset, 0)
                    self.assertGreaterEqual(right[1] + offset, w * 720 / h)
                    for side in (left, right):
                        self.assertLessEqual(side[2], 0)
                        self.assertGreaterEqual(side[3], 720)
                    # Preserve the central 840 px cutout and overlap the original 1280 px matte.
                    self.assertTrue(-160 < left[1] < 60)
                    self.assertTrue(900 < right[0] < 1120)

    def test_unexpected_or_ambiguous_photo_sprite_is_rejected(self):
        bg = background(421)
        sprite = tag_bytes(39, bg, True)
        for tags in (b"", sprite * 2, tag_bytes(39, bg.replace(b"Holder", b"Broken"), True)):
            with self.assertRaises(ValueError):
                add_controller_glyphs(movie(tags + tag_bytes(0, b"")), 421)
