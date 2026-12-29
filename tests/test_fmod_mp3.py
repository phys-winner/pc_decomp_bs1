"""Compare the BS1 FMOD Layer III port to the lifted guest on a host machine."""
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

import pefile

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]
PIN = "7f2ee821ad60eaf08322b4bc6ebbf839d7fe010b4d0255ec12b5be4a2966f7f6"


def original(name):
    head = f"void sub_{name}(void) {{"
    for path in (ROOT / "generated/bioshock").glob("functions_*.c"):
        text = path.read_text()
        start = text.find(head)
        if start >= 0:
            return text[start:text.index("\n}\n", start) + 3]
    raise AssertionError(f"Missing generated function {name}")


class FmodMp3Test(unittest.TestCase):
    def test_native_against_lifted(self):
        image = (ROOT / "generated/input/Bioshock.exe").read_bytes()
        self.assertEqual(hashlib.sha256(image).hexdigest(), PIN)
        pe = pefile.PE(data=image, fast_load=True)
        size = pe.OPTIONAL_HEADER.SizeOfImage
        self.assertEqual((pe.OPTIONAL_HEADER.ImageBase, size), (0x10900000, 0xB34000))
        with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="fmod-mp3-") as temp:
            out = Path(temp)
            (out / "image.bin").write_bytes(pe.get_memory_mapped_image()[:size].ljust(size, b"\0"))
            bodies = (original("10E98078") + original("10E9A54A")).encode()
            variants = {"window": bodies}
            if (ROOT / "build/x87/x87.json").is_file():
                from tools import x87_locals
                local = x87_locals.apply_x87(bodies, x87_locals.Plan())
                if local != bodies:
                    variants["locals"] = local
            # Use the runtime's actual x87 window and flags on x64. Only the
            # architecture assertion and unused ARM timer are target-specific.
            runtime = ROOT / "android/runtime"
            header = (runtime / "recomp_types.h").read_text()
            header = re.sub(r'^#error "This header is the ARM64 runtime model.*$', '', header, flags=re.M)
            header = re.sub(r"static inline uint64_t __rdtsc\(void\) \{.*?\n\}", "", header, flags=re.S)
            (out / "recomp_types.h").write_text(header)
            (out / "host.h").write_text('#include "recomp_types.h"\n')
            port = (ROOT / "android/host/bioshock_fmod_mp3.c").read_bytes()
            (out / "bioshock_fmod_mp3.c").write_bytes(port)
            env, linker = environment("x64")
            commands = (
                [CLANG, "/nologo", "/O2", "/std:c11", "/w", "/clang:--target=x86_64-pc-windows-msvc",
                 "/clang:-ffp-contract=off", "/clang:-fno-strict-aliasing", "/clang:-fwrapv", "/I" + str(out),
                 "/I" + str(runtime), "/c", ROOT / "tests/test_fmod_mp3.c", "/Foprobe.obj"],
                [linker, "/nologo", "probe.obj", "/OUT:probe.exe"],
                [out / "probe.exe", "image.bin"],
            )
            for name, lifted in variants.items():
                with self.subTest(x87=name):
                    (out / "mp3_lifted.inc").write_bytes(lifted)
                    for command in commands:
                        run = subprocess.run(command, cwd=out, env=env, capture_output=True, text=True, timeout=60)
                        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                    self.assertIn("PASS FMOD MP3:", run.stdout)


if __name__ == "__main__":
    unittest.main()
