from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_android
import build_apk

USE = {"pgo": {"mode": "use", "profdata_sha256": "cdf3d040"}}


class PgoPackagingTests(unittest.TestCase):
    def test_profiled_receipt_is_accepted(self):
        self.assertEqual(build_apk.pgo_decision(USE), (True, None))

    def test_unprofiled_receipt_is_refused(self):
        for pgo in ({"mode": None, "profdata_sha256": None}, {"mode": "generate", "profdata_sha256": None}):
            with self.subTest(pgo=pgo):
                allowed, message = build_apk.pgo_decision({"pgo": pgo})
                self.assertFalse(allowed)
                self.assertIn("without a PGO profile", message)

    def test_overrides_warn_and_allow(self):
        receipt = {"pgo": {"mode": None, "profdata_sha256": None}}
        for kwargs, flag in (({"allow_no_pgo": True}, "--allow-no-pgo"), ({"diagnostics": True}, "--diagnostics")):
            with self.subTest(flag=flag):
                allowed, warning = build_apk.pgo_decision(receipt, **kwargs)
                self.assertTrue(allowed)
                self.assertIn(flag, warning)


class PgoDefaultTests(unittest.TestCase):
    def parse(self, *argv, exists=True):
        with mock.patch.object(Path, "is_file", return_value=exists):
            return build_android.parse_args(["--shared", *argv])

    def test_default_uses_the_pinned_profile(self):
        self.assertEqual(self.parse().pgo_use, build_android.DEFAULT_PGO_PROFILE.resolve())

    def test_opt_outs(self):
        self.assertIsNone(self.parse("--no-pgo").pgo_use)
        self.assertIsNone(self.parse("--pgo-generate").pgo_use)
        self.assertIsNone(self.parse("--diagnostics").pgo_use)

    def test_missing_default_profile_is_an_error(self):
        with self.assertRaises(SystemExit), mock.patch("sys.stderr"):
            self.parse(exists=False)


if __name__ == "__main__":
    unittest.main()
