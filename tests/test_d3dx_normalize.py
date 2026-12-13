"""Exercise the production D3DX33 normalization seam at numeric boundaries."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment
from tests.test_mobile_shaders import function

ROOT = Path(__file__).resolve().parents[1]


class D3dxNormalizeTest(unittest.TestCase):
    def test_numeric_boundaries_and_guest_buffers(self):
        source = (ROOT / "android/host/bioshock_render10.c").read_text(encoding="utf-8")
        production = function(source, 'WINAPI_EXPORT("d3dx9_33.dll", D3DXVec3Normalize, 2)')
        program = r'''
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
static unsigned char memory[128];
static uint32_t args[2];
#define ARG(i) args[i]
#define GPTR(a) (memory + (a))
#define WINAPI_EXPORT(module, name, count) static uint32_t name(void)
static int void_vm_readable(uint32_t a, unsigned n) { return a <= sizeof(memory) - n; }
static int void_vm_writable(uint32_t a, unsigned n) { return void_vm_readable(a, n); }
/* PRODUCTION */
static void check(float x, float y, float z, unsigned mode, int overlap) {
    float input[3] = {x, y, z}, result[3];
    memset(memory, 0x5a, sizeof memory);
    args[0] = overlap ? 16 : 32; args[1] = 16;
    memcpy(GPTR(16), input, sizeof input);
    assert(D3DXVec3Normalize() == args[0]);
    memcpy(result, GPTR(args[0]), sizeof result);
    assert(memory[args[0] - 1] == 0x5a && memory[args[0] + 12] == 0x5a);
    if (mode == 0) {
        uint32_t bits[3]; memcpy(bits, result, sizeof bits);
        assert(bits[0] == 0 && bits[1] == 0 && bits[2] == 0);
    } else if (mode == 1) {
        assert(fabsf(result[0] - 0.6f) < 1e-6f);
        assert(fabsf(result[1] - 0.8f) < 1e-6f && result[2] == 0);
    } else if (mode == 2) {
        uint32_t bits[3]; memcpy(bits, result, sizeof bits);
        for (unsigned i = 0; i < 3; ++i) assert(bits[i] == 0xffc00000u);
    } else assert(result[0] == 1 && result[1] == 0 && result[2] == 0);
}
int main(void) {
    for (int overlap = 0; overlap < 2; ++overlap) {
        check(3, 4, 0, 1, overlap);
        check(0, -0.0f, 0, 0, overlap);
        check(FLT_EPSILON / 2, 0, 0, 0, overlap);
        check(FLT_EPSILON, 0, 0, 3, overlap);
        check(NAN, 1, 0, 0, overlap);
        check(INFINITY, 0, 0, 2, overlap);
        check(FLT_MAX, FLT_MAX, 0, 2, overlap);
    }
    const uint32_t invalid[][2] = {{0,16}, {32,0}, {120,16}, {32,120}};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned char before[128]; memset(memory, 0x5a, sizeof memory);
        memcpy(before, memory, sizeof memory); memcpy(args, invalid[i], sizeof args);
        assert(D3DXVec3Normalize() == 0 && !memcmp(before, memory, sizeof memory));
    }
    return 0;
}
'''.replace("/* PRODUCTION */", production)
        env, linker = environment("x64")
        with tempfile.TemporaryDirectory(prefix="d3dx-normalize-") as temporary:
            folder = Path(temporary)
            src, obj, exe = (folder / name for name in ("test.c", "test.obj", "test.exe"))
            src.write_text(program, encoding="utf-8")
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11",
                            "/clang:--target=x86_64-pc-windows-msvc", "/c", str(src),
                            "/Fo" + str(obj)], check=True, env=env)
            subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(exe)], check=True, env=env)
            subprocess.run([str(exe)], check=True, env=env, timeout=30)


if __name__ == "__main__":
    unittest.main()
