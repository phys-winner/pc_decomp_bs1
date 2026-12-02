"""Vulkan recipe merges must keep the GLES pair table, fallback recipes, and retained tail."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_shader_warmup as warmup

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "build_shader_warmup.py"


def recipe(tag):
    return struct.pack("<Q", tag).ljust(warmup.RECIPE_SIZE, b"\0")


def raw(records):
    return b"".join(struct.pack("<Q", frame) + body for frame, body in records)


def seed_for(version, retained_tags):
    pairs = [struct.pack("<QQ", 1, 2), struct.pack("<QQ", 3, 4)]
    fallback = [recipe(1), recipe(2), recipe(3)]
    retained = [recipe(tag) for tag in retained_tags]
    header = struct.pack("<4s5I", b"BSWP", version, len(pairs), len(fallback), warmup.RECIPE_SIZE, len(retained))
    return header + b"".join(pairs) + b"".join(fallback) + b"".join(retained)


def capture():
    # loaded_frame 10: frame 5 is loading; frame 20 bursts four records; frame 21 is one.
    return raw([
        (5, recipe(4)),
        (20, recipe(5)),
        (20, recipe(5)),
        (20, recipe(1)),
        (21, recipe(6)),
        (20, recipe(7)),
    ])


class VulkanWarmupMergeTest(unittest.TestCase):
    def test_v1_and_v2_append_dedupe_and_keep_tables(self):
        blob = capture()
        for version, retained_tags, priority, expect in (
            (1, (), False, [1, 2, 3, 5, 7, 6, 4]),
            (1, (), True, [5, 1, 7, 6, 4, 2, 3]),
            (2, (90, 91), False, [1, 2, 3, 5, 7, 6, 4]),
            (2, (90, 91), True, [5, 1, 7, 6, 4, 2, 3]),
        ):
            with self.subTest(version=version, priority=priority):
                seed = seed_for(version, retained_tags)
                pairs = seed[24:24 + 32]
                tail = seed[-len(retained_tags) * warmup.RECIPE_SIZE:] if retained_tags else b""
                out = warmup.merge_vulkan(seed, [(blob, 10)], priority)
                self.assertEqual(struct.unpack_from("<4s5I", out),
                                 (b"BSWP", version, 2, len(expect), warmup.RECIPE_SIZE, len(retained_tags)))
                self.assertEqual(out[24:24 + 32], pairs)
                body = out[24 + 32:]
                got = [struct.unpack_from("<Q", body, i * warmup.RECIPE_SIZE)[0] for i in range(len(expect))]
                self.assertEqual(got, expect)
                self.assertEqual(body[len(expect) * warmup.RECIPE_SIZE:], tail)
                self.assertEqual(warmup.merge_vulkan(out, [(blob, 10)], priority), out)

    def test_also_capture_orders_before_dedupe(self):
        first = raw([(30, recipe(8))])
        second = raw([(3, recipe(8)), (40, recipe(9)), (40, recipe(2))])
        seed = seed_for(2, (90,))
        out = warmup.merge_vulkan(seed, [(first, 0), (second, 10)], prioritize=False)
        body = out[24 + 32:]
        count = struct.unpack_from("<I", out, 12)[0]
        got = [struct.unpack_from("<Q", body, i * warmup.RECIPE_SIZE)[0] for i in range(count)]
        # Frame 40 has the larger gameplay burst, then frame 30, then loading recipe 8 (already seen).
        self.assertEqual(got, [1, 2, 3, 9, 8])
        self.assertEqual(body[count * warmup.RECIPE_SIZE:], recipe(90))

    def test_invalid_seed_and_raw_rejected_without_dropping(self):
        seed = seed_for(2, (90, 91))
        good = capture()
        truncated_raw = good[:-1]
        short_record = struct.pack("<Q", 1) + recipe(4)[:-1]
        cases = [
            (seed[:-1], [(good, 10)]),
            (seed + b"extra", [(good, 10)]),
            (seed[:20] + struct.pack("<I", 100) + seed[24:], [(good, 10)]),
            (struct.pack("<4s5I", b"BSWP", 1, 0, 0, warmup.RECIPE_SIZE, 1), [(good, 10)]),
            (seed, [(b"", 10)]),
            (seed, [(truncated_raw, 10)]),
            (seed, [(short_record, 10)]),
            (seed, [(good, 10), (b"\x00" * 7, 0)]),
        ]
        for bad_seed, captures in cases:
            with self.subTest(seed_len=len(bad_seed), raw=len(captures[-1][0])):
                with self.assertRaises(ValueError):
                    warmup.merge_vulkan(bad_seed, captures)
                self.assertEqual(bad_seed, bad_seed)

    def test_capacity_overflow_raises(self):
        fallback = b"".join(recipe(i + 1) for i in range(warmup.FULL_LIMIT))
        header = struct.pack("<4s5I", b"BSWP", 1, 0, warmup.FULL_LIMIT, warmup.RECIPE_SIZE, 0)
        seed = header + fallback
        fresh = raw([(1, recipe(warmup.FULL_LIMIT + 1))])
        with self.assertRaises(ValueError) as raised:
            warmup.merge_vulkan(seed, [(fresh, 0)])
        self.assertIn("capacity", str(raised.exception))
        self.assertEqual(len(seed), 24 + warmup.FULL_LIMIT * warmup.RECIPE_SIZE)

    def test_cli_merge_is_idempotent_and_rejects_bad_flags(self):
        gles = (b"GLES first use frame 20: vs 0000000000000007 ps 0000000000000008\n"
                b"GLES first use frame 2: vs 0000000000000005 ps 0000000000000006\n")
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            seed_path = directory / "seed.bin"
            raw_path = directory / "r10-pipelines.raw"
            other_path = directory / "more.raw"
            gles_path = directory / "gles.log"
            output = directory / "out.bin"
            seed = seed_for(2, (90, 91))
            seed_path.write_bytes(seed)
            raw_path.write_bytes(capture())
            other_path.write_bytes(raw([(50, recipe(11))]))
            gles_path.write_bytes(gles)
            output.write_bytes(b"UNTOUCHED")
            base = [sys.executable, "-X", "utf8", "-B", str(TOOL)]

            rejected = subprocess.run(
                base + [str(raw_path), "--loaded-frame", "10", "--merge-seed", str(seed_path),
                        "--output", str(output), "--full"],
                capture_output=True, text=True, encoding="utf-8")
            self.assertEqual(rejected.returncode, 2, rejected.stderr)
            self.assertEqual(seed_path.read_bytes(), seed)
            self.assertEqual(output.read_bytes(), b"UNTOUCHED")

            bad_raw = directory / "broken.raw"
            bad_raw.write_bytes(capture()[:-10])
            broken = subprocess.run(
                base + [str(bad_raw), "--loaded-frame", "10", "--merge-seed", str(seed_path),
                        "--output", str(output)],
                capture_output=True, text=True, encoding="utf-8")
            self.assertNotEqual(broken.returncode, 0)
            self.assertEqual(seed_path.read_bytes(), seed)
            self.assertEqual(output.read_bytes(), b"UNTOUCHED")

            mixed = subprocess.run(
                base + ["--prioritize-gles", "--merge-seed", str(seed_path), "--output", str(output),
                        str(raw_path), "--loaded-frame", "10"],
                capture_output=True, text=True, encoding="utf-8")
            self.assertEqual(mixed.returncode, 2, mixed.stderr)

            merged = subprocess.run(
                base + [str(raw_path), "--loaded-frame", "10", "--also", str(other_path), "0",
                        "--prioritize-vulkan", "--gles-capture", str(gles_path), "10",
                        "--merge-seed", str(seed_path), "--output", str(output)],
                capture_output=True, text=True, encoding="utf-8")
            self.assertEqual(merged.returncode, 0, merged.stderr)
            self.assertEqual(seed_path.read_bytes(), seed)
            out = output.read_bytes()
            again = directory / "again.bin"
            second = subprocess.run(
                base + [str(raw_path), "--loaded-frame", "10", "--also", str(other_path), "0",
                        "--prioritize-vulkan", "--gles-capture", str(gles_path), "10",
                        "--merge-seed", str(output), "--output", str(again)],
                capture_output=True, text=True, encoding="utf-8")
            self.assertEqual(second.returncode, 0, second.stderr)
            self.assertEqual(again.read_bytes(), out)
            magic, version, pairs, pipelines, stride, retained = struct.unpack_from("<4s5I", out)
            self.assertEqual((magic, version, pairs, stride, retained), (b"BSWP", 2, 4, warmup.RECIPE_SIZE, 2))
            self.assertGreater(pipelines, 3)
            self.assertEqual(out[24:24 + 64][:32], seed[24:24 + 32])  # old pairs still lead (no --prioritize-gles)
            self.assertEqual(out[-2 * warmup.RECIPE_SIZE:], recipe(90) + recipe(91))

            help_text = subprocess.run(base + ["--help"], capture_output=True, text=True, encoding="utf-8")
            self.assertEqual(help_text.returncode, 0, help_text.stderr)
            self.assertIn("--prioritize-vulkan", help_text.stdout)
            self.assertIn("r10-pipelines.raw", help_text.stdout)


if __name__ == "__main__":
    unittest.main()
