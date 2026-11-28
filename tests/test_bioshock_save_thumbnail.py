"""Exercise the exact lifted header serializer with guest archive doubles."""
from pathlib import Path
import subprocess

from tests.host_environment import CLANG, environment
from tests.test_bioshock_save import production_function
from tools.build_android import SEAMS


ROOT = Path(__file__).resolve().parents[1]


def test_save_thumbnail_archive(tmp_path):
    source = (ROOT / "generated/bioshock/functions_0012.c").read_text(encoding="utf-8")
    original = production_function(source, "void sub_1091E3E0(void)")
    fixed = original
    seams = {address: (before, after) for address, before, after, *_ in SEAMS}
    for address in (0x1091E417, 0x1091E51D):
        before, after = seams[address]
        assert fixed.count(before) == 1
        fixed = fixed.replace(before, after)

    env, linker = environment("x64")
    for name, body, expected in (("original", original, 42), ("fixed", fixed, 0)):
        (tmp_path / "save-thumbnail-production.inc").write_bytes(body.encode("utf-8"))
        obj, binary = tmp_path / f"{name}.obj", tmp_path / f"{name}.exe"
        subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11",
                        "/clang:--target=x86_64-pc-windows-msvc", "/I" + str(tmp_path), "/c",
                        "tests/test_bioshock_save_thumbnail.c", "/Fo" + str(obj)],
                       cwd=ROOT, env=env, check=True, timeout=60)
        subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(binary)],
                       env=env, check=True, timeout=60)
        result = subprocess.run([str(binary)], env=env, capture_output=True, text=True, timeout=30)
        assert result.returncode == expected, result.stdout + result.stderr
        if not expected:
            assert "PASS missing thumbnail, present thumbnail, and header load" in result.stdout
