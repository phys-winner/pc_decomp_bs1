"""Compare each BS1 RHI wrapper with its generated x86 body and original jump table."""
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "android/host"
TARGETS = (
    "109AF500", "10981300", "109A8390", "10983110", "109B5680",
    "10981900", "109A5090", "10979870", "109798D0", "1099FB30", "1094F200",
)


def prepare(folder):
    header = (HOST / "bs1_native_leaves.h").read_text(encoding="utf-8")
    registered = re.findall(r"^BS1_RHI\(([0-9A-F]{8}),", header, re.M)
    if sorted(registered) != sorted(TARGETS):
        raise AssertionError("Update the RHI equivalence cases for the registered leaves")
    shards = [ROOT / f"generated/bioshock/functions_{n:04}.c" for n in (21, 30, 31, 32, 35, 36, 38, 39, 204)]
    image = ROOT / "generated/input/Bioshock.exe"
    if not image.is_file() or not all(p.is_file() for p in shards):
        raise unittest.SkipTest("requires the generated BS1 game bodies and input image")
    import pefile
    with pefile.PE(str(image), fast_load=True) as pe:
        raw = pe.get_data(0x1099FE88 - pe.OPTIONAL_HEADER.ImageBase, 31 * 4)
    entries = struct.unpack("<31I", raw)
    source = "\n".join(p.read_text(encoding="utf-8") for p in shards)
    parts = []
    for va in ("10DA4750", "10DA4780", *TARGETS):
        match = re.search(rf"^void sub_{va}\(void\) \{{.*?^\}}", source, re.M | re.S)
        if not match:
            raise AssertionError(f"Missing generated function sub_{va}")
        if va == "1099FB30":
            labels = {int(x, 16) for x in re.findall(r"case 0x([0-9A-F]+)u:", match[0])}
            if labels != set(entries):
                raise AssertionError("Render-state cases no longer match the game image")
        parts.append(match[0])
    (folder / "lifted.inc").write_text("\n".join(parts), encoding="utf-8")
    runtime = (ROOT / "android/runtime/recomp_types.h").read_text(encoding="utf-8")
    flags = runtime[runtime.index("#define CMP_EQ("):runtime.index("static inline uint32_t recomp_flags_sbb(")]
    (folder / "flags.inc").write_text(flags, encoding="utf-8")
    (folder / "table.inc").write_text(", ".join(hex(x) for x in entries), encoding="ascii")


class RhiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory(prefix="bioshock-rhi-")
        cls.addClassCleanup(scratch.cleanup)
        out = Path(scratch.name)
        prepare(out)
        fixture = Path(__file__).with_suffix(".c")
        cls.exe = out / "rhi.exe"
        if os.name == "nt":
            from tests.host_environment import CLANG, environment
            env, link = environment("x64")
            subprocess.run([CLANG, "/nologo", "/O2", "/W3", "/WX", "/std:c11", "/clang:-ffp-contract=off",
                            "/clang:--target=x86_64-pc-windows-msvc", "/I", out, "/c", fixture],
                           cwd=out, env=env, check=True, timeout=60)
            subprocess.run([link, "/nologo", "test_bs1_rhi.obj", "/OUT:rhi.exe"],
                           cwd=out, env=env, check=True, timeout=60)
        else:
            subprocess.run(["cc", "-O2", "-std=c11", "-ffp-contract=off", "-fno-strict-aliasing",
                            "-I", out, fixture, "-o", cls.exe], check=True, timeout=60)

    def run_mode(self, mode, exact=False):
        env = dict(os.environ, BIOSHOCK_EXECUTION_MODE="exact" if exact else "normal",
                   BIOSHOCK_RHI_NATIVE=str(mode))
        run = subprocess.run([self.exe, "0" if exact else str(mode)], capture_output=True, text=True,
                             timeout=60, env=env)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("PASS RHI", run.stdout)

    def test_native(self):
        self.run_mode(1)

    def test_lifted(self):
        self.run_mode(0)

    def test_compare(self):
        self.run_mode(2)

    def test_exact_overrides_native(self):
        self.run_mode(1, exact=True)


if __name__ == "__main__":
    unittest.main()
