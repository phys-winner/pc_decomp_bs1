"""The save/stream entry probes are QA diagnostics: off in normal sessions, allowlisted for QA profiles."""
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


class SaveTraceGate(unittest.TestCase):
    def setUp(self):
        self.core = (ROOT / "android/host/core.c").read_text(encoding="utf-8")
        start = self.core.index("void void_bioshock_save_entry(uint32_t va)")
        self.entry = self.core[start:self.core.index("\nint bioshock_sample_watch;", start)]

    def test_switch_is_allowlisted_for_qa_profiles(self):
        main = (ROOT / "android/host/android_main.c").read_text(encoding="utf-8")
        allowed = main[main.index("allowed[] = {"):main.index("char path[1100]")]
        self.assertIn('"BIOSHOCK_SAVE_TRACE"', allowed)

    def test_default_is_off(self):
        gate = self.core[self.core.index("static int save_trace_enabled(void)"):]
        gate = gate[:gate.index("\n}\n")]
        self.assertIn('getenv("BIOSHOCK_SAVE_TRACE")', gate)
        self.assertIn('!strcmp(value, "1")', gate)
        self.assertIn("static int enabled = -1;", gate)

    def test_every_save_probe_logs_only_when_enabled(self):
        logs = re.findall(r'void_log\("\[(save-(?:stage|thunk|event|direct)-entry|stream-init)\]', self.entry)
        self.assertEqual(sorted(set(logs)), ["save-direct-entry", "save-event-entry", "save-stage-entry",
                                             "save-thunk-entry", "stream-init"])
        for name in set(logs):
            at = self.entry.index('void_log("[%s]' % name)
            before = self.entry[max(0, at - 700):at]
            self.assertTrue("save_trace_enabled()" in before or "save_trace_active" in before, name)
        # The probe that arms the stage log must not arm it by default.
        self.assertIn("if (va == 0x10ACDD00u) save_trace_active = save_trace_enabled();", self.entry)
        self.assertNotIn("save_trace_active = 1;", self.core)

    def test_thumbnail_report_is_bounded(self):
        report = self.core[self.core.index("void void_bioshock_thumbnail_missing(void)"):]
        report = report[:report.index("\n}\n")]
        self.assertIn("reports++ < 4", report)
        self.assertIn("BioshockSaveImage.PNG", report)


if __name__ == "__main__":
    unittest.main()
