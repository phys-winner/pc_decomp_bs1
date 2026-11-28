"""Kill the production save code at every phase of the engine's slot overwrite and check no save is lost."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest
import zipfile

from tests.test_bioshock_save import ROOT, make_save, production_source


class BioshockSaveSafetyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.runner = []
        if os.name == "nt":
            if not shutil.which("wsl"):
                raise unittest.SkipTest("requires a POSIX C compiler with zlib (WSL on Windows)")
            cls.runner = ["wsl", "--exec"]
        compiler = shlex.split(os.environ.get("CC", "cc")) if not cls.runner else ["cc"]
        check = subprocess.run(cls.runner + compiler + ["--version"], cwd=ROOT, capture_output=True, timeout=30)
        if check.returncode:
            raise unittest.SkipTest("requires a POSIX C compiler with zlib (WSL on Windows)")
        output_root = ROOT / "build" / "tests"
        output_root.mkdir(parents=True, exist_ok=True)
        folder = tempfile.TemporaryDirectory(prefix="safety-", dir=output_root)
        cls.addClassCleanup(folder.cleanup)
        cls.folder = Path(folder.name).relative_to(ROOT)
        cls.compiler = compiler

    def test_kill_at_every_phase_keeps_every_save(self):
        (ROOT / self.folder / "save-io-production.inc").write_bytes(production_source().encode("utf-8"))
        fixture = self.folder / "valid.bsb"
        (ROOT / fixture).write_bytes(make_save())
        data = self.folder / "profile"
        (ROOT / data).mkdir()
        binary = (self.folder / "save-safety").as_posix()
        command = self.runner + self.compiler + [
            "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-pthread", "-I" + self.folder.as_posix(),
            "tests/test_bioshock_save_safety.c", "android/host/bioshock_save.c", "-lz", "-o", binary,
        ]
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=120)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        result = subprocess.run(self.runner + [binary, data.as_posix(), fixture.as_posix()], cwd=ROOT,
                                capture_output=True, text=True, errors="replace", timeout=180)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("PASS production save safety", result.stdout)
        for phase in ("deleted", "header-staged", "header-written", "staged", "written", "validated", "synced",
                      "backup", "published", "renamed"):
            self.assertIn("kill at " + phase, result.stdout)

    def test_missing_deflated_thumbnail_sidecar(self):
        path = "Builds/Release/BioshockSaveImage.PNG"
        binary = (self.folder / "thumbnail-zip").as_posix()
        shim = self.folder / "obb-log.h"
        (ROOT / shim).write_bytes(b"#include <stdio.h>\nvoid void_log(const char *, ...);\n")
        command = self.runner + self.compiler + [
            "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-DVOID_HOST_H", "-include", shim.as_posix(),
            "tests/test_bioshock_thumbnail_zip.c",
            "android/host/data_obb.c", "-lz", "-o", binary,
        ]
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=120)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        expected = self.folder / "thumbnail.png"
        fixture = self.folder / "mixed.zip"
        content = b"PNG sidecar bytes" * 300
        with zipfile.ZipFile(ROOT / fixture, "w") as archive:
            archive.writestr("BioShock/Builds/Release/other.bin", b"stored")
            archive.writestr("BioShock/" + path.lower(), content, zipfile.ZIP_DEFLATED)
        archives = [(fixture, content)]
        for public in (ROOT / "pub").glob("BioShock-game-data*.zip"):
            with zipfile.ZipFile(public) as archive:
                archives.append((public.relative_to(ROOT), archive.read(path)))
        for archive, content in archives:
            with self.subTest(archive=archive):
                (ROOT / expected).write_bytes(content)
                result = subprocess.run(self.runner + [binary, archive.as_posix(), expected.as_posix()], cwd=ROOT,
                                        capture_output=True, text=True, errors="replace", timeout=20)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
