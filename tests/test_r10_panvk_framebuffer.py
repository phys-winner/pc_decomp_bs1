"""CLEAR, DONT_CARE, and LOAD passes must begin on the framebuffer's render pass."""
from pathlib import Path
import importlib.util
import re
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class PanvkFramebufferPassTest(unittest.TestCase):
    def test_begin_uses_framebuffer_pass(self):
        path = ROOT / "work/panvk-20261126/tools/test_passes.py"
        spec = importlib.util.spec_from_file_location("panvk_passes", path)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        old = """static VkFramebuffer framebuffer(VkRenderPass p, const VkImageView *v, uint32_t n, uint32_t w, uint32_t h)
{
    return HANDLE(VkFramebuffer, 1);
}"""
        new = """static VkRenderPass fb_passes[64];
static unsigned fb_count;
static VkFramebuffer framebuffer(VkRenderPass p, const VkImageView *v, uint32_t n, uint32_t w, uint32_t h)
{
    (void)v; (void)n; (void)w; (void)h;
    assert(fb_count < 64);
    fb_passes[fb_count++] = p;
    return HANDLE(VkFramebuffer, fb_count);
}"""
        self.assertIn(old, mod.MOCKS)
        mod.MOCKS = mod.MOCKS.replace(old, new, 1)
        extra = """
    unsigned saw_clear = 0, saw_dont = 0, saw_load = 0;
    assert(fb_count == submissions && submissions > 0);
    for (unsigned i = 0; i < submissions; ++i) {
        assert(began[i].renderPass == fb_passes[i]);
        unsigned p = (unsigned)(uintptr_t)began[i].renderPass;
        VkAttachmentLoadOp op = descriptions[p][0].loadOp;
        if (op == VK_ATTACHMENT_LOAD_OP_CLEAR) saw_clear = 1;
        else if (op == VK_ATTACHMENT_LOAD_OP_DONT_CARE) saw_dont = 1;
        else if (op == VK_ATTACHMENT_LOAD_OP_LOAD) saw_load = 1;
        else assert(0);
        assert(descriptions[p][0].initialLayout != VK_IMAGE_LAYOUT_UNDEFINED);
    }
    assert(saw_clear && saw_dont && saw_load);
"""
        self.assertIn("    return 0;\n}", mod.TEST)
        mod.TEST = mod.TEST.replace("    return 0;\n}", extra + "    return 0;\n}", 1)
        header = (ROOT / "android/render10/r10_panvk_options.h").read_text(encoding="utf-8")
        option_enum = re.search(r"enum panvk_option \{[^}]+\};", header)
        self.assertIsNotNone(option_enum)
        functions = ("render_pass_in render_pass "
                     "attachment_load targets_key render_extent begin_pass_area begin_pass pending_clear_flush is_attachment "
                     "image_in_pass pending_flush_conflicts prepare_clear pending_add pending_flush_resource pending_forget")
        parts = [mod.PREAMBLE, option_enum[0], mod.body("panvk_opt"),
                 *map(mod.declaration, ("vk_image", "vk_view", "pass_key", "pass_entry")), mod.MOCKS,
                 *map(mod.body, functions.split()), mod.TEST]
        out = ROOT / "build/tests/panvk-framebuffer-pass"
        out.mkdir(parents=True, exist_ok=True)
        include = mod.CLANG.parent.parent / "sysroot/usr/include"
        for folder in ("vulkan", "vk_video"):
            shutil.copytree(include / folder, out / folder, dirs_exist_ok=True)
        source = out / "test.c"
        source.write_text("\n\n".join(parts), encoding="utf-8")
        env, linker = mod.environment("x64")
        obj, exe = out / "test.obj", out / "test.exe"
        subprocess.run([str(mod.CLANG), "/nologo", "/O2", "/std:c11", "/I" + str(out),
                        "/clang:--target=x86_64-pc-windows-msvc", "/c", str(source), "/Fo" + str(obj)],
                       check=True, env=env)
        subprocess.run([str(linker), "/nologo", str(obj), "/OUT:" + str(exe)], check=True, env=env)
        subprocess.run([str(exe)], check=True, env=env, timeout=30)


if __name__ == "__main__":
    unittest.main()
