"""Replay the Flash fast paths against the lifted BS1 bodies on a host CPU."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def original_functions():
    paths = [ROOT / f"generated/bioshock/functions_{n:04}.c" for n in (125, 127, 128, 133)]
    paths += [ROOT / f"generated/msvcr80/functions_{n:04}.c" for n in (5, 7)]
    if not all(path.exists() for path in paths):
        raise unittest.SkipTest("requires the generated BS1 and MSVCR80 bodies")
    source = "\n".join(path.read_text(encoding="utf-8") for path in paths)
    functions = []
    for va in ("1001D25F", "1001578D", "10BF3BA0", "10C1A230", "10BF9DE0", "10BFC280", "10C18020"):
        match = re.search(rf"^void sub_{va}\(void\) \{{.*?^\}}", source, re.M | re.S)
        if not match:
            raise AssertionError("Missing lifted sub_" + va)
        functions.append(match[0])
    return "\n".join(functions)


class FlashLookupTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory(prefix="bioshock-flash-")
        cls.addClassCleanup(scratch.cleanup)
        out = Path(scratch.name)
        (out / "lifted.inc").write_text(original_functions(), encoding="utf-8")
        fixture = Path(__file__).with_suffix(".c")
        cls.exe = out / "flash.exe"
        if os.name == "nt":
            from tests.host_environment import CLANG, environment
            env, link = environment("x64")
            subprocess.run([CLANG, "/nologo", "/O2", "/W3", "/WX", "/std:c11",
                            "/clang:--target=x86_64-pc-windows-msvc", "/I", out, "/c", fixture],
                           cwd=out, env=env, check=True, timeout=60)
            subprocess.run([link, "/nologo", "test_flash_lookup.obj", "/OUT:flash.exe"],
                           cwd=out, env=env, check=True, timeout=60)
        else:
            subprocess.run(["cc", "-O2", "-std=c11", "-fno-strict-aliasing", "-I", out,
                            fixture, "-o", cls.exe], check=True, timeout=60)

    def check_mode(self, name, mode, exact=False):
        env = os.environ.copy()
        env.update(BIOSHOCK_EXECUTION_MODE="exact" if exact else "normal",
                   BIOSHOCK_FLASH_LOOKUP=str(mode), BIOSHOCK_ATLAS_PACKER=str(mode))
        run = subprocess.run([self.exe, name], capture_output=True, text=True, timeout=60, env=env)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("PASS " + name, run.stdout)

    def test_hash_and_lookup_abi(self):
        self.check_mode("lookup", 1)

    def test_first_candidate_against_lifted_intersection(self):
        self.check_mode("atlas", 1)

    def test_rejected_inputs_do_not_commit(self):
        self.check_mode("fallback", 1)

    def test_original_and_comparison_modes(self):
        self.check_mode("disabled", 0)
        self.check_mode("disabled", 1, exact=True)
        self.check_mode("compare", 2)


if __name__ == "__main__":
    unittest.main()
