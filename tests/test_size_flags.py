"""Size flags that must not change lifted instruction bytes or the dynamic symbol set.

The shipping link targets API 26, where bionic supports packed Android relocations.
"""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_android
import build_apk
from elf_identity import runtime_identity

SDK = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
BIN = SDK / "ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin"
CLANG = BIN / "clang.exe"
READELF = BIN / "llvm-readelf.exe"
NM = BIN / "llvm-nm.exe"
OBJCOPY = BIN / "llvm-objcopy.exe"


def dynsym(path):
    result = subprocess.run([str(NM), "-D", "--defined-only", str(path)], text=True, capture_output=True, check=True)
    return sorted(line.split()[-1] for line in result.stdout.splitlines() if line.strip())


class SizeFlagsTest(unittest.TestCase):
    def test_lifted_cfi_flags(self):
        self.assertTrue(build_android.parse_args(["--shared"]).keep_lifted_cfi)
        self.assertFalse(build_android.parse_args(["--shared", "--drop-lifted-cfi"]).keep_lifted_cfi)
        for flag in ("--keep-lifted-cfi", "--diagnostics"):
            with self.subTest(flag=flag):
                self.assertTrue(build_android.parse_args(["--shared", flag]).keep_lifted_cfi)

    def test_release_link_inputs_drop_only_lifted_cfi(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "input.c"
            source.write_text("int entry(int a) { return a + 1; }", encoding="ascii")
            objects = [root / name / "input.o" for name in ("lifted", "host")]
            for obj in objects:
                obj.parent.mkdir()
                subprocess.run([str(CLANG), "--target=aarch64-linux-android26", "-O2", "-fPIC",
                                "-c", str(source), "-o", str(obj)], check=True)

            def sections(obj):
                return subprocess.check_output([str(READELF), "-SW", str(obj)], text=True)

            stage = root / "stage"
            lifted, host = build_android.link_objects(objects, {objects[0]}, root, stage, OBJCOPY, 1,
                                                       keep_lifted_cfi=False)
            self.assertEqual(host, objects[1])
            self.assertIn(".eh_frame", sections(host))
            self.assertIn(".eh_frame", sections(objects[0]))
            self.assertNotIn(".eh_frame", sections(lifted))
            for obj, name in ((objects[0], "original"), (lifted, "staged")):
                subprocess.run([str(OBJCOPY), f"--dump-section=.text={root / name}", str(obj)], check=True)
            self.assertEqual((root / "original").read_bytes(), (root / "staged").read_bytes())
            self.assertEqual(build_android.link_objects(objects, {objects[0]}, root, stage, OBJCOPY, 1,
                                                        keep_lifted_cfi=True), objects)

    def test_packed_relocs_keep_symbols_and_build_id(self):
        source = (
            "extern int getpid(void); extern char **environ;\n"
            "static int payload[4] = {1, 2, 3, 4};\n"
            "__attribute__((visibility(\"default\"))) int *slot[4096] = {" + "payload," * 4096 + "};\n"
            "__attribute__((visibility(\"default\"))) int Java_test_payload(void) { return payload[0] + getpid() + (environ != 0); }\n"
        )
        with tempfile.TemporaryDirectory(prefix="bioshock-pack-") as temporary:
            folder = Path(temporary)
            (folder / "pack.c").write_text(source, encoding="ascii")
            obj = folder / "pack.o"
            compiled = subprocess.run([str(CLANG), "--target=aarch64-linux-android26", "-O2", "-fPIC",
                                       "-fvisibility=hidden", "-c", str(folder / "pack.c"), "-o", str(obj)],
                                      text=True, capture_output=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            plain = folder / "plain.so"
            packed = folder / "packed.so"
            common = ["--target=aarch64-linux-android26", "-shared", "-Wl,-z,max-page-size=16384",
                      "-Wl,--build-id=sha1", "-Wl,-z,defs"]
            command = [str(CLANG), *common, str(obj)]
            subprocess.run([*command, "-o", str(plain)], check=True)
            self.assertTrue(build_android.link_shipping_library(command, packed))
            self.assertEqual(dynsym(plain), dynsym(packed))
            self.assertIn("Java_test_payload", dynsym(packed))
            self.assertIn("slot", dynsym(packed))
            dynamic = subprocess.run([str(READELF), "-d", str(packed)], text=True, capture_output=True, check=True).stdout
            plain_dynamic = subprocess.run([str(READELF), "-d", str(plain)], text=True, capture_output=True, check=True).stdout
            self.assertIn("ANDROID_RELA", dynamic)
            self.assertNotIn("RELR", dynamic)
            self.assertNotIn("ANDROID_RELA", plain_dynamic)
            notes = subprocess.run([str(READELF), "-n", str(packed)], text=True, capture_output=True, check=True).stdout
            self.assertIn("Build ID", notes)
            for path in (plain, packed):
                identity = runtime_identity(path.read_bytes())
                self.assertIn(".rela.dyn", identity["relocations"])

    def test_small_library_keeps_plain_link(self):
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            source = folder / "no_import.c"
            source.write_text("int Java_test_payload(void) { return 7; }", encoding="ascii")
            command = [str(CLANG), "--target=aarch64-linux-android26", "-shared",
                       "-Wl,-z,max-page-size=16384", "-Wl,--build-id=sha1", str(source)]
            control = folder / "control.so"
            result = folder / "result.so"
            subprocess.run([*command, "-o", str(control)], check=True)
            self.assertFalse(build_android.link_shipping_library(command, result))
            self.assertEqual(control.read_bytes(), result.read_bytes())

    def test_shipped_library_deflate_level(self):
        self.assertEqual(build_apk.SHIPPED_LIBRARY_COMPRESSLEVEL, 9)


if __name__ == "__main__":
    unittest.main()
