"""Exercise the actual GLES journal and r10_journal.h on disk, without a GPU."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

RENDER = Path(__file__).resolve().parents[1] / "android/render10"
KEY = 0x1122334455667788
HEADER = struct.pack("<8sQ", b"BS1GLR1", KEY)
LIMIT = 16384


def pair(vs, ps=0):
    return struct.pack("<QQ", vs, ps)


class GlesJournalTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory(prefix="bioshock-gles-journal-")
        cls.addClassCleanup(work.cleanup)
        out = Path(work.name)
        source = (RENDER / "r10_gles.c").read_text(encoding="utf-8")
        begin = source.index("#define GL_JOURNAL_SLOTS")
        end = source.index("static void release_warm_programs(", begin)
        fixture = Path(__file__).with_suffix(".c").read_text(encoding="utf-8")
        probe = out / "journal.c"
        probe.write_text(fixture.replace("@JOURNAL@", source[begin:end]), encoding="utf-8")
        cls.exe = out / "journal.exe"
        if os.name == "nt":
            from tests.host_environment import CLANG, environment
            env, linker = environment("x64")
            # The fixture maps the POSIX calls to Windows CRT and Win32 before including the header.
            (out / "unistd.h").write_text("", encoding="ascii")
            subprocess.run([CLANG, "/nologo", "/W4", "/WX", "/O2", "/std:c11",
                            "/clang:--target=x86_64-pc-windows-msvc", "/I", out, "/I", RENDER,
                            "/c", probe], cwd=out, env=env, check=True, timeout=60)
            subprocess.run([linker, "/nologo", "journal.obj", "kernel32.lib", "/OUT:journal.exe"],
                           cwd=out, env=env, check=True, timeout=60)
        else:
            subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                            "-I", RENDER, probe, "-o", cls.exe], check=True, timeout=60)

    def check_file(self, mode, initial, expected):
        with tempfile.TemporaryDirectory(prefix="bioshock-gles-profile-") as tmp:
            file = Path(tmp) / f"r10-bs1-es-recipes-v1-{KEY:016x}.raw"
            if initial is not None:
                file.write_bytes(initial)
            run = subprocess.run([self.exe, mode], cwd=tmp, capture_output=True, text=True, timeout=15)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertEqual(list(Path(tmp).iterdir()), [] if expected is None else [file])
            if expected is not None:
                self.assertEqual(file.read_bytes(), expected)

    def test_create_pause_deduplicate_and_reopen(self):
        self.check_file("write", None, HEADER + pair(1, 65536) + pair(1, 98304) + pair(2))

    def test_short_write_disables_recording_until_reopen(self):
        self.check_file("short_write", None, HEADER + pair(1, 65536) + pair(1, 98304))

    def test_keep_valid_prefix_and_append_after_repair(self):
        prefix = HEADER + pair(2) + pair(2) + pair(1, 65536)
        for tail in (b"", pair(4)[:9], pair(0), pair(3, 1) + pair(4), pair(65536, 65536) + b"x"):
            with self.subTest(tail=tail):
                self.check_file("append", prefix + tail, prefix + pair(3))

    def test_header_replacement_and_failed_rename(self):
        for header in (b"", HEADER[:7], b"badmagic" + HEADER[8:], HEADER[:8] + struct.pack("<Q", KEY + 1)):
            with self.subTest(header=header):
                initial = header + pair(1) if len(header) == len(HEADER) else header
                self.check_file("replace", initial, HEADER + pair(3))
                self.check_file("deny", initial, initial)

    def test_bound_on_open_and_during_recording(self):
        full = HEADER + b"".join(pair(i) for i in range(1, LIMIT + 1))
        self.check_file("cap", full + pair(LIMIT + 1) + b"tail", full)
        self.check_file("fill", None, full)

    def test_unavailable_profile_or_library(self):
        self.check_file("disabled", None, None)


if __name__ == "__main__":
    unittest.main()
