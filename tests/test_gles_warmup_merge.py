"""GLES coverage changes must not alter Vulkan or discard loading-only programs."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_shader_warmup as warmup


class GlesWarmupMergeTest(unittest.TestCase):
    def test_v1_and_v2_preserve_vulkan_suffix_and_loading_pairs(self):
        pairs = [struct.pack("<QQ", 1, 2), struct.pack("<QQ", 3, 4)]
        trace = (b"GLES first use frame 2: vs 0000000000000005 ps 0000000000000006\n"
                 b"GLES first use frame 20: vs 0000000000000007 ps 0000000000000008\n"
                 b"GLES first use frame 20: vs 0000000000000001 ps 0000000000000002\n"
                 b"GLES first use frame 21: vs 0000000000000009 ps 0000000000000000\n")
        for version, retained in ((1, 0), (2, 2)):
            suffix = bytes(range(256)) * (warmup.RECIPE_SIZE * (3+retained) // 256) + bytes(range(warmup.RECIPE_SIZE * (3+retained) % 256))
            seed = struct.pack("<4s5I", b"BSWP", version, 2, 3, warmup.RECIPE_SIZE, retained) + b"".join(pairs) + suffix
            for priority in (False, True):
                with self.subTest(version=version, priority=priority):
                    out = warmup.merge_gles(seed, [(trace, 10)], priority)
                    self.assertEqual(struct.unpack_from("<4s5I", out), (b"BSWP", version, 5, 3, warmup.RECIPE_SIZE, retained))
                    observed = [struct.unpack_from("<QQ", out, 24+16*i) for i in range(5)]
                    self.assertEqual(observed, [(7, 8), (1, 2), (9, 0), (5, 6), (3, 4)] if priority else [(1, 2), (3, 4), (7, 8), (9, 0), (5, 6)])
                    self.assertEqual(out[24+5*16:], suffix)
                    self.assertEqual(warmup.merge_gles(out, [(trace, 10)], priority), out)

    def test_invalid_or_truncated_seed_and_empty_capture_are_rejected(self):
        seed = struct.pack("<4s5I", b"BSWP", 2, 0, 0, warmup.RECIPE_SIZE, 0)
        with self.assertRaises(ValueError): warmup.merge_gles(seed[:-1], [])
        with self.assertRaises(ValueError): warmup.merge_gles(seed, [(b"no first use trace", 0)])
        with self.assertRaises(ValueError): warmup.merge_gles(seed+b"extra", [])
