import hashlib
import json
import struct
import sys
import tempfile
import unittest
from contextlib import nullcontext
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import add_lifted_functions as add
import lift_bioshock as lift
import lift_game
from pe.pe_analyze import Section

MODULES = json.loads((ROOT / "config/modules.example.json").read_text())["modules"]
SPEC = next(spec for spec in MODULES if spec["name"] == "bioshock")
CATALOG = ROOT / "config/bioshock.supplemental.json"


def address_digest(entries):
    return hashlib.sha256(b"".join(struct.pack("<I", value) for value in entries)).hexdigest()


class BioShockSupplementalTest(unittest.TestCase):
    def test_pinned_entries_and_catalog_checks(self):
        entries = lift.supplemental_entries(SPEC, SPEC["sha256"], set())
        self.assertEqual(len(entries), 482)
        self.assertEqual(address_digest(entries),
                         "7447e454e014a80da7897c940df5b896e1078537c9e0d22ef4d0beaff149a5ef")
        with self.assertRaisesRegex(ValueError, "pinned image"):
            lift.supplemental_entries(dict(SPEC, sha256="0" * 64), SPEC["sha256"], set())
        with self.assertRaisesRegex(ValueError, "pinned image"):
            lift.supplemental_entries(SPEC, "0" * 64, set())
        with self.assertRaisesRegex(ValueError, "data catalogs overlap"):
            lift.supplemental_entries(SPEC, SPEC["sha256"], {entries[-1]})

    def test_batch_order_and_uniqueness(self):
        catalog = json.loads(CATALOG.read_text())
        with tempfile.TemporaryDirectory() as temp, patch.object(lift, "ROOT", Path(temp)):
            for entries in ([], ["0x2", "0x1"], ["0x1", "0x1"]):
                lift.write_json(Path(temp) / "config" / CATALOG.name, dict(catalog, entries=entries))
                with self.assertRaisesRegex(ValueError, "sorted, unique"):
                    lift.supplemental_entries(SPEC, SPEC["sha256"], set())

    def test_generated_dispatch_matches_reference(self):
        path = ROOT / "generated/bioshock/report.json"
        if not path.exists():
            self.skipTest("Prepared Bioshock.exe report is unavailable")
        report = json.loads(path.read_text())
        entries = lift.supplemental_entries(SPEC, report["image_sha256"], set())
        self.assertEqual(report["supplemental_entries"], list(map(hex, entries)))
        dispatch = [int(value, 0) for value in report["dispatch_entries"]]
        self.assertEqual(len(dispatch), 38064)
        self.assertEqual(address_digest(dispatch),
                         "ec8e7e0681b97b22112be3e87adeb2ffeedea49c9d038d6b463301028590bc97")
        self.assertEqual(address_digest(sorted(set(dispatch) - set(entries))),
                         "60349308ce3ee799ec1959e5c3510ac9ee4fb639104e4f0b3f8086c89c14adc3")
        # Match the five C chunks added by the original, manual CLI invocation.
        supplemental = [name for name in report["sources"] if name.startswith("supplemental_")]
        self.assertEqual(supplemental, [f"supplemental_0001_{i:04d}.c" for i in range(5)])
        emitted = b"".join((path.parent / name).read_bytes().replace(b"\r\n", b"\n") for name in supplemental)
        self.assertEqual(hashlib.sha256(emitted).hexdigest(),
                         "061b5a5881a833f5139f8f7bff1b33a897083f688766bedcc4f0ce2af70a945d")

    def test_clean_and_repeat_emit_identical_separate_chunks(self):
        # A RET at every address lets us use the real decoder, chunk writer and
        # dispatcher for all 482 entries without needing the original game.
        entries = lift.supplemental_entries(SPEC, SPEC["sha256"], set())
        base = int(SPEC["base"], 0)
        raw = b"\xc3" * (entries[-1] - base + 64)
        spec = dict(SPEC, sha256=lift.digest(raw))
        catalog = dict(json.loads(CATALOG.read_text()),
                       original_sha256=spec["sha256"], image_sha256=spec["sha256"])
        pe = SimpleNamespace(OPTIONAL_HEADER=SimpleNamespace(ImageBase=base, Magic=0x10B),
                             FILE_HEADER=SimpleNamespace(Machine=0x14C), close=lambda: None)
        info = SimpleNamespace(image_base=base, entry_point_rva=0x1000, sections=[
            Section(".text", 0x1000, len(raw), 0, len(raw), 0x60000020),
        ])
        with (
            tempfile.TemporaryDirectory() as temp,
            patch.object(lift, "ROOT", Path(temp)),
            patch.object(sys, "argv", ["lift_bioshock.py"]),
            patch.object(lift.pefile, "PE", return_value=pe),
            patch.object(lift_game, "analyze_pe", return_value=info),
            patch.object(lift_game, "build_iat_map", return_value={}),
        ):
            root = Path(temp)
            source = root / spec["path"]
            source.parent.mkdir(parents=True)
            source.write_bytes(raw)
            lift.write_json(root / "config/inputs.json", {"source_root": temp})
            lift.write_json(root / "config/modules.json", {"modules": [spec]})
            lift.write_json(root / "config" / CATALOG.name, catalog)
            lift.main()
            generated = root / "generated"
            module = generated / "bioshock"
            report = json.loads((module / "report.json").read_text())
            expected = [f"supplemental_0001_{i:04d}.c" for i in range(5)]
            self.assertEqual(report["sources"], ["functions_0000.c", *expected])
            self.assertEqual(report["supplemental_headers"], ["supplemental_0001.h"])
            self.assertEqual(report["dispatch_entries"], list(map(hex, [base + 0x1000, *entries])))
            self.assertEqual(report["functions"], 483)
            self.assertEqual(report["emitted_instructions_with_overlap"], 483)
            self.assertEqual((module / "functions.h").read_text().count("void sub_"), 1)

            def snapshot():
                return {path: path.read_bytes() for path in [*module.iterdir(), generated / "dispatch.c"]}

            first = snapshot()
            (module / "supplemental_0001.h").write_text("stale")
            (module / expected[0]).write_text("stale")
            lift.main()
            self.assertEqual(snapshot(), first)

            # A later manual addition stays in a separate batch on regeneration.
            extra = base + 0x2000
            with (
                patch.object(sys, "argv", ["add_lifted_functions.py", hex(entries[0]), hex(extra)]),
                patch.object(add.pefile, "PE", side_effect=[pe, nullcontext(pe)]),
                patch.object(add, "analyze_pe", return_value=info),
                patch.object(add, "build_iat_map", return_value={}),
            ):
                add.main()
                add.main()
            manual = snapshot()
            lift.main()
            self.assertEqual(snapshot(), manual)
            updated = json.loads((module / "report.json").read_text())
            self.assertEqual(updated["sources"], report["sources"] + ["supplemental_0002_0000.c"])
            self.assertEqual(updated["dispatch_entries"].count(hex(extra)), 1)
            for name in report["sources"]:
                self.assertEqual((module / name).read_bytes(), first[module / name])


if __name__ == "__main__":
    unittest.main()
