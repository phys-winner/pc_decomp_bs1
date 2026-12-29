"""Verify interception at both the indirect and the direct call boundary."""
from pathlib import Path
import re
import tempfile
import unittest

from tools import build_android


class NativeRoutesTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.src = self.root / "bioshock/functions_0000.c"
        self.src.parent.mkdir()
        self.src.write_text("void sub_109AF500(void) {}\n")
        self.dispatch = self.root / "dispatch.c"
        header = (build_android.ROOT / "android/host/bs1_native_leaves.h").read_text()
        self.names = re.findall(r"^BS1_\w+\(([0-9A-F]{8}),", header, re.M)
        self.dispatch.write_text("".join(f"{{0x{va}u, sub_{va}}},\n" for va in self.names))
        self.copies = {}
        self.image = self.root / "input/Bioshock.exe"
        self.image.parent.mkdir()
        original = build_android.ROOT / "generated/input/Bioshock.exe"
        if not original.is_file():
            self.skipTest("requires the generated Classic image")
        with original.open("rb") as src, self.image.open("wb") as dst:
            src.seek(0x9FE88)
            dst.seek(0x9FE88)
            dst.write(src.read(31 * 4))

    def route(self):
        return build_android.route_native_leaves(self.root, [self.src, self.dispatch],
                                                  self.dispatch, self.copies, self.root / "out")

    def test_routes_already_transformed_calls_and_preserves_original_symbols(self):
        prior = self.root / "prior.c"
        prior.write_text(self.src.read_text() +
                         "RECOMP_CALL(sub_109AF500); RECOMP_CALL_P( sub_109AF500, 7);\n"
                         "RECOMP_CALL(sub_109AF5000); RECOMP_CALL(sub_12345678);\n")
        self.copies[self.src] = prior
        counts = self.route()
        self.assertEqual(counts["109AF500"], 3)
        self.assertEqual(sum(counts.values()), len(self.names) + 2)
        emitted = self.copies[self.src].read_text()
        self.assertIn("void sub_109AF500(void) {}", emitted)
        self.assertIn("RECOMP_CALL(void_bs1_wrap_109AF500)", emitted)
        self.assertIn("RECOMP_CALL_P( void_bs1_wrap_109AF500, 7)", emitted)
        self.assertIn("RECOMP_CALL(sub_109AF5000)", emitted)
        self.assertIn("RECOMP_CALL(sub_12345678)", emitted)
        self.assertNotIn("void_bs1_wrap", prior.read_text() + self.dispatch.read_text())
        for va in self.names:
            self.assertIn(f"{{0x{va}u, void_bs1_wrap_{va}}}", self.copies[self.dispatch].read_text())

    def test_missing_dispatch_rejected(self):
        self.dispatch.write_text("")
        with self.assertRaisesRegex(ValueError, "missing from dispatch"):
            self.route()

    def test_changed_slot_order_rejected(self):
        self.image.write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "jump table"):
            self.route()
