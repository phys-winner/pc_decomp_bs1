"""Compile and execute the production host-independent core placement policy."""
from pathlib import Path
import subprocess
import unittest
from tests.host_environment import CLANG, environment
ROOT = Path(__file__).resolve().parents[1]
class CoreFightTest(unittest.TestCase):
    def test_production_policy(self):
        out = ROOT / "build/tests/core-fight"
        out.mkdir(parents=True, exist_ok=True)
        env, linker = environment("x64")
        objects = []
        for name in ("tests/test_core_fight.c", "android/host/core_fight.c"):
            obj = out / (Path(name).stem + ".obj")
            objects.append(str(obj))
            command = [str(CLANG), "/nologo", "/O2", "/W4", "/WX", "/D_CRT_SECURE_NO_WARNINGS", "/std:c11",
                       "/clang:--target=x86_64-pc-windows-msvc", "/Iandroid/host", "/c", name, "/Fo" + str(obj)]
            run = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        binary = out / "core-fight.exe"
        for command in ([str(linker), "/nologo", *objects, "/OUT:" + str(binary)], [str(binary)]):
            run = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("PASS core fight", run.stdout)
    def test_guest_pin_integration(self):
        from tests.test_callsite_cache import method
        source = (ROOT / "android/host/threads.c").read_text(encoding="utf-8")
        self.assertIn("if (borrowed) { t_borrowing = 1; pin_guest_thread_epoch(); return; }", source)
        pin = "\n".join(method(source, signature) for signature in (
            "static void core_abandon_locked(void)\n{", "static int core_apply_locked(void)\n{",
            "static void pin_guest_thread(void)\n{", "static void pin_guest_thread_epoch(void)\n{", "void void_guest_offload_begin(void)\n{",
            "void void_guest_offload_end(void)\n{"))
        fixture = (ROOT / "tests/test_core_fight_pin.c").read_text(encoding="utf-8")
        out = ROOT / "build/tests/core-fight"
        out.mkdir(parents=True, exist_ok=True)
        env, linker = environment("x64")
        built = subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11",
                                "/clang:--target=x86_64-pc-windows-msvc", "/c", "android/host/core_fight.c",
                                "/Fo" + str(out / "core_fight.obj")], cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        probe = out / "pin.c"
        probe.write_bytes(fixture.replace("/* PRODUCTION PIN */", pin).encode())
        env, linker = environment("x64")
        obj, binary = out / "pin.obj", out / "pin.exe"
        for command in ([str(CLANG), "/nologo", "/O2", "/W4", "/WX", "/D_CRT_SECURE_NO_WARNINGS", "/std:c11",
                         "/clang:--target=x86_64-pc-windows-msvc", "/Iandroid/host", "/c", str(probe), "/Fo" + str(obj)],
                        [str(linker), "/nologo", str(obj), str(out / "core_fight.obj"), "/OUT:" + str(binary)],
                        [str(binary)]):
            run = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
    def test_pool_refresh_integration(self):
        from tests.test_callsite_cache import method
        source = (ROOT / "android/host/threads.c").read_text(encoding="utf-8")
        body = "\n".join(method(source, signature) for signature in (
            "static void core_mask_text(", "static void core_maintenance(uint64_t now, int learn)\n{",
            "static void core_refresh_once(void)\n{"))
        out = ROOT / "build/tests/core-fight"
        out.mkdir(parents=True, exist_ok=True)
        probe, obj, policy, binary = out / "pool.c", out / "pool.obj", out / "pool-policy.obj", out / "pool.exe"
        fixture = (ROOT / "tests/test_core_fight_pool.c").read_text(encoding="utf-8")
        probe.write_bytes(fixture.replace("/* PRODUCTION POOL */", body).encode())
        env, linker = environment("x64")
        commands = []
        for src, dst in ((str(probe), str(obj)), ("android/host/core_fight.c", str(policy))):
            commands.append([str(CLANG), "/nologo", "/O2", "/W4", "/WX", "/D_CRT_SECURE_NO_WARNINGS", "/std:c11",
                             "/D_CRT_SECURE_NO_WARNINGS", "/clang:--target=x86_64-pc-windows-msvc", "/Iandroid/host", "/c", src, "/Fo" + dst])
        commands += [[str(linker), "/nologo", str(obj), str(policy), "/OUT:" + str(binary)], [str(binary)]]
        for command in commands:
            run = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
if __name__ == "__main__":
    unittest.main()
