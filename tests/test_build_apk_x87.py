import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_apk


class BuildApkX87Tests(unittest.TestCase):
    def test_enabled_receipt_is_accepted(self):
        self.assertEqual(build_apk.x87_locals_decision({"x87_locals": {"sources": 5128}}), (True, None))

    def test_missing_x87_locals_is_refused(self):
        for value in (None, False, 0):
            with self.subTest(value=value):
                allowed, message = build_apk.x87_locals_decision({"x87_locals": value})
                self.assertFalse(allowed)
                self.assertIn("without --x87-locals", message)

    def test_diagnostic_override_warns_and_allows(self):
        allowed, warning = build_apk.x87_locals_decision(
            {"x87_locals": None}, allow_no_x87_locals=True)
        self.assertTrue(allowed)
        self.assertIn("Warning:", warning)
        self.assertIn("--allow-no-x87-locals", warning)

    def test_current_native_receipt_is_accepted_when_present(self):
        receipt_path = ROOT / "build/android/libbioshock.json"
        if not receipt_path.is_file():
            self.skipTest("build/android/libbioshock.json is absent")
        receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
        self.assertTrue(build_apk.x87_locals_decision(receipt)[0])


if __name__ == "__main__":
    unittest.main()
