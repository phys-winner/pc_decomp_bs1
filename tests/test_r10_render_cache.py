"""Replay renderer cache decisions with host drivers and the production C functions."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment
from tests.test_callsite_cache import method

ROOT = Path(__file__).resolve().parents[1]
R10 = ROOT / "android/render10"


def section(source, start, stop):
    offset = source.index(start)
    return source[offset:source.index(stop, offset)]


class RenderCacheTest(unittest.TestCase):
    def run_host(self, name, **files):
        env, link = environment("x64")
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)
            for inc, body in files.items():
                (path / f"{inc}.inc").write_text(body, encoding="utf-8")
            for command in (
                [str(CLANG), "/nologo", "/O2", "/W3", "/WX", "/std:c11", "/D_CRT_SECURE_NO_WARNINGS",
                 "/clang:--target=x86_64-pc-windows-msvc", "/I" + str(R10), "/I" + str(ROOT / "android/host"),
                 "/I" + work, "/c", str(ROOT / "tests" / name), "/Fohost.obj"],
                [str(link), "/nologo", "host.obj", "/OUT:host.exe"], [str(path / "host.exe")],
            ):
                run = subprocess.run(command, cwd=path, env=env, capture_output=True, text=True, timeout=90)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            return run.stdout

    def test_pipeline_cache(self):
        vk = (R10 / "r10_vulkan.c").read_text(encoding="utf-8")
        helpers = (R10 / "r10_panvk_options.h").read_text(encoding="utf-8")
        code = "\n".join((
            method(helpers, "static inline int r10_pipeline_cache_header_matches("),
            method(helpers, "static inline int r10_pipeline_cache_path("),
            method(vk, "static int pipeline_cache_size_valid("),
            method(vk, "static void load_pipeline_cache(void)\n"),
            method(vk, "static void save_pipeline_cache(void)\n"),
        ))
        self.assertRegex(self.run_host("pipeline_cache_host.c", cache=code), r"PASS \d+ cases")

    def test_canonical_states(self):
        self.assertIn("same form", self.run_host("test_r10_canon.c"))

    def test_priority_preload(self):
        vk = (R10 / "r10_vulkan.c").read_text(encoding="utf-8")
        wait = "\n".join(method(vk, function) for function in (
            "static void warm_wait_priority(", "static void note_pipeline_result(",
            "static void warm_stop(void)\n", "static void vk_shutdown("))
        self.assertIn("PASS preload", self.run_host("test_r10_vk_preload.c", preload=wait))

    def test_vulkan_journal(self):
        vk = (R10 / "r10_vulkan.c").read_text(encoding="utf-8")
        journal = (R10 / "r10_journal.h").read_text(encoding="utf-8").replace("#include <unistd.h>", "")
        journal += section(vk, "#define LEARNED_MAX", "static warm_pipeline live_recipe(")
        self.assertIn("PASS Vulkan journal", self.run_host("test_r10_vk_journal.c", journal=journal))

    def test_gles_bindings(self):
        gl = (R10 / "r10_gles.c").read_text(encoding="utf-8")
        code = "\n".join((
            section(gl, "#define DRAW_UBO_BINDINGS", "/* threads.c calls this"),
            section(gl, "typedef struct gl_res {", "typedef struct gl_program {"),
            method(gl, "static gl_res *res_be("),
            method(gl, "static void gles_resource_update("),
            method(gl, "static void draw_bind_ubo("),
            method(gl, "static void bind_constant_buffers("),
            method(gl, "static void gles_layout_destroy("),
            section(gl, "static const r10_blend_desc default_blend", "static void apply_fixed_state("),
            "static void mock_draw(r10_device *d) { r10_state *st = &d->st;",
            section(gl, "if (st->dirty & R10_DIRTY_TARGETS) { bind_targets(d);", "gpu_timer_frame(d, 0);"),
            "apply_blend_state(d); applied.valid = 1; st->dirty = 0; }",
        ))
        self.assertIn("1000 changing UBO", self.run_host("test_r10_gles_bindings.c", bindings=code))


if __name__ == "__main__":
    unittest.main()
