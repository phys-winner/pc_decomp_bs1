"""Compile the production sampled verifier using the existing native C pattern."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]


class TextureCacheVerify(unittest.TestCase):
    def test_native_verifier(self):
        source = (ROOT / 'android/host/texture_cache.c').read_text()
        start = source.index('static int cache_raw_equal(')
        end = source.index('\n}', start) + 2
        verifier = source[start:end]
        render = (ROOT / 'android/render10/r10_pack.c').read_text()
        start = render.index('static void pack_read_ahead(')
        end = render.index('\n}', start) + 2
        env, linker = environment('x64')
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            (out / 'texture-cache-verify.inc').write_bytes((verifier+'\n'+render[start:end]).encode())
            obj, exe = out / 'verify.obj', out / 'verify.exe'
            subprocess.run([str(CLANG), '/nologo', '/O2', '/std:c11',
                            '/clang:--target=x86_64-pc-windows-msvc', '/I'+str(out),
                            '/c', 'tests/test_texture_cache_verify.c', '/Fo'+str(obj)],
                           cwd=ROOT, env=env, check=True, timeout=60)
            subprocess.run([str(linker), '/nologo', str(obj), '/OUT:'+str(exe)],
                           env=env, check=True, timeout=60)
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
            self.assertIn('PASS sampled boundaries', result.stdout)


if __name__ == '__main__':
    unittest.main()
