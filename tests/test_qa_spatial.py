"""Compile and run the production QA spatial guards against a mock guest."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]


class QaSpatialTest(unittest.TestCase):
    def test_packer_and_guards(self):
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory(prefix="bioshock-qa-spatial-") as temporary:
            out = Path(temporary)
            obj = out / "qa.obj"
            exe = out / "qa.exe"
            subprocess.run([str(CLANG), "/nologo", "/W3", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS",
                            "/clang:--target=x86_64-pc-windows-msvc", "/c",
                            str(ROOT / "tests/test_qa_spatial.c"), "/Fo" + str(obj)],
                           cwd=ROOT, env=env, check=True)
            subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(exe)], env=env, check=True)
            subprocess.run([str(exe)], env=env, check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
