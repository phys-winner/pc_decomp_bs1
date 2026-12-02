"""Compile and run the PanVK effective-option, cache-header, and linear-retry checks."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]


class PanvkEffectiveTest(unittest.TestCase):
    def test_effective_mask_cache_and_linear_limit(self):
        vulkan = (ROOT / "android/render10/r10_vulkan.c").read_text(encoding="utf-8")
        loader = (ROOT / "android/render10/r10_vk_loader.c").read_text(encoding="utf-8")
        self.assertIn("framebuffer(pass, views, n, w, h)", vulkan)
        self.assertNotIn("framebuffer(cur.pass", vulkan)
        self.assertNotIn('setenv("R10_PANVK_DEFER_OCCLUSION"', loader)
        self.assertNotIn("r10_panvk_linear_swapchain_retry", vulkan)
        defer = vulkan.index('setenv("R10_PANVK_DEFER_OCCLUSION"')
        linear = vulkan.index('setenv("MESA_GRALLOC_LINEAR", "1", 1)')
        create = vulkan.index("vkCreateDevice(gpu, &di, NULL, &device)")
        self.assertLess(defer, create)
        self.assertLess(linear, create)
        self.assertLess(defer, vulkan.index('r10_start_error("cannot set R10_PANVK_DEFER_OCCLUSION")'))
        self.assertLess(linear, vulkan.index('r10_start_error("cannot set MESA_GRALLOC_LINEAR")'))
        self.assertIn("VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL", vulkan)
        hints = (ROOT / "android/port.json").read_text(encoding="utf-8")
        self.assertEqual(hints.count("Measured on the supported Mali-G76 MC4 path."), 4)
        self.assertEqual(hints.count("Измерено для поддерживаемого Mali-G76 MC4."), 4)
        self.assertIn("Mali-G615 currently requires linear window buffers.", hints)
        self.assertIn("Mali-G615 сейчас требует линейные буферы окна.", hints)

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            source = Path(__file__).with_suffix(".c")
            exe = folder / "effective.exe"
            include = str(ROOT / "android/render10")
            env, linker = environment("x64")
            obj = folder / "effective.obj"
            subprocess.run([str(CLANG), "/nologo", "/O2", "/std:c11", "/WX", "/D_CRT_SECURE_NO_WARNINGS",
                            "/I" + include, "/clang:--target=x86_64-pc-windows-msvc",
                            "/c", str(source), "/Fo" + str(obj)], check=True, env=env)
            subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(exe)], check=True, env=env)
            subprocess.run([str(exe), str(folder)], check=True, timeout=15, env=env)
            self.assertEqual((folder / "r10-pipeline-cache-panvk.bin").read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    unittest.main()
