"""Pack pipeline recipes from a Vulkan capture and shader pairs from GLES draw traces."""

import argparse
from collections import Counter
from pathlib import Path
import re
import struct


ROOT = Path(__file__).resolve().parents[1]
RECIPE_SIZE = 1088  # android/render10/r10_vulkan.c, warm_pipeline
LIMIT = 512
# android/render10/r10_shaderlib.h R10_WARM_MAX: the background warm-up (2026-11-25) takes every recorded recipe.
FULL_LIMIT = 16384
DRAW = re.compile(rb"TRACE draw \d+: vs ([\da-f]{16}) ps ([\da-f]{16})")
GLES_FIRST_USE = re.compile(rb"GLES first use frame (\d+): vs ([\da-f]{16}) ps ([\da-f]{16})")


def build(captures: list[tuple[bytes, int]], traces: list[bytes], gles_captures: list[tuple[bytes, int]],
          limit: int = LIMIT, common_first: bool = False) -> bytes:
    stride = 8 + RECIPE_SIZE
    gameplay = []
    loading = []
    for capture, loaded_frame in captures:
        if not capture or len(capture) % stride:
            raise ValueError("Expected complete records from r10-pipelines.raw")
        records = [(struct.unpack_from("<Q", capture, at)[0], capture[at + 8:at + stride])
                   for at in range(0, len(capture), stride)]
        batches = Counter(frame for frame, _ in records)
        gameplay.extend((batches[frame], recipe) for frame, recipe in records if frame > loaded_frame)
        loading.extend(recipe for frame, recipe in records if frame <= loaded_frame)
    gameplay.sort(key=lambda item: -item[0])
    first_use = [recipe for _, recipe in gameplay]
    ordered = first_use + loading
    if common_first:
        # Sessions recorded at both ends of the graphics options: what every session made comes first, then the rest
        # in the usual order (gameplay recipes by the size of the burst their frame compiled, then loading ones).
        sets = [set(capture[at + 8:at + 8 + RECIPE_SIZE] for at in range(0, len(capture), 8 + RECIPE_SIZE))
                for capture, _ in captures]
        common = set.intersection(*sets) if sets else set()
        ordered = [r for r in ordered if r in common] + [r for r in ordered if r not in common]
    recipes = list(dict.fromkeys(ordered))[:limit]
    gles_pairs = []
    for capture, loaded_frame in gles_captures:
        records = [(int(frame), int(vs, 16), int(ps, 16)) for frame, vs, ps in GLES_FIRST_USE.findall(capture)]
        if not records:
            raise ValueError("Expected GLES first-use records in the log")
        batches = Counter(frame for frame, _, _ in records)
        gles_pairs.extend((batches[frame], struct.pack("<QQ", vs, ps))
                          for frame, vs, ps in records if frame > loaded_frame)
    gles_pairs.sort(key=lambda item: -item[0])
    pairs = [pair for _, pair in gles_pairs]
    pairs.extend(recipe[:16] for recipe in first_use)
    pairs.extend(struct.pack("<QQ", int(vs, 16), int(ps, 16))
                 for trace in traces for vs, ps in DRAW.findall(trace))
    pairs.extend(recipe[:16] for recipe in recipes)
    pairs = list(dict.fromkeys(pairs))[:limit]
    header = struct.pack("<4s5I", b"BSWP", 1, len(pairs), len(recipes), RECIPE_SIZE, 0)
    return b"".join([header, *pairs, *recipes])


def with_retained(seed: bytes, captures: list[bytes]) -> bytes:
    """Append a bounded list of recipes to keep alive; preserve the original fallback seed and GLES pairs."""
    magic, version, pairs, recipes, stride, reserved = struct.unpack_from("<4s5I", seed)
    base_size = 24 + 16 * pairs + recipes * stride
    if (magic, version, stride, reserved) != (b"BSWP", 1, RECIPE_SIZE, 0) or len(seed) != base_size:
        raise ValueError("Expected a complete version 1 warmup seed")
    selected = build([(raw, -1) for raw in captures], [], [], FULL_LIMIT)
    _, _, hot_pairs, count, _, _ = struct.unpack_from("<4s5I", selected)
    if count > 256:
        raise ValueError(f"{count} retained recipes exceed the device table capacity (256)")
    return struct.pack("<4s5I", magic, 2, pairs, recipes, stride, count) + seed[24:] + selected[24 + 16 * hot_pairs:]


def merge_gles(seed: bytes, captures: list[tuple[bytes, int]], prioritize: bool = False) -> bytes:
    """Merge actual GLES pairs; leave every Vulkan recipe/retained recipe byte-identical.

    Include loading pairs too: a cache-identity hit does not imply its GLES program pair was in the old seed.
    When requested, captured gameplay bursts lead the list, then captured loading pairs, then old coverage.
    The first 512 pairs are the startup fast path; the background worker visits the same ordered list.
    """
    if len(seed) < 24:
        raise ValueError("Expected a complete warmup seed")
    magic, version, count, recipes, stride, retained = struct.unpack_from("<4s5I", seed)
    if (magic != b"BSWP" or version not in (1, 2) or stride != RECIPE_SIZE or count > FULL_LIMIT
            or recipes > FULL_LIMIT or retained > 256 or (version == 1 and retained)
            or len(seed) != 24 + count * 16 + (recipes + retained) * stride):
        raise ValueError("Expected a complete version 1/2 warmup seed")
    old = [seed[24 + 16*i:24 + 16*(i+1)] for i in range(count)]
    gameplay, loading = [], []
    for capture, loaded_frame in captures:
        records = [(int(frame), int(vs, 16), int(ps, 16)) for frame, vs, ps in GLES_FIRST_USE.findall(capture)]
        if not records:
            raise ValueError("Expected GLES first-use records in the log")
        batches = Counter(frame for frame, _, _ in records)
        for frame, vs, ps in records:
            pair = struct.pack("<QQ", vs, ps)
            if frame > loaded_frame: gameplay.append((batches[frame], pair))
            else: loading.append(pair)
    gameplay.sort(key=lambda item: -item[0])
    observed = [pair for _, pair in gameplay] + loading
    pairs = list(dict.fromkeys(observed + old if prioritize else old + observed))
    if len(pairs) > FULL_LIMIT:
        raise ValueError("Merged GLES pairs exceed the device warmup capacity")
    return (struct.pack("<4s5I", magic, version, len(pairs), recipes, stride, retained)
            + b"".join(pairs) + seed[24 + count * 16:])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, nargs="?", help="Vulkan r10-pipelines.raw capture")
    parser.add_argument("--loaded-frame", type=int, help="Last frame recorded during the level load")
    parser.add_argument("--also", nargs=2, metavar=("CAPTURE", "LOADED_FRAME"), action="append", default=[])
    parser.add_argument("--gles-capture", nargs=2, metavar=("LOG", "LOADED_FRAME"), action="append", default=[])
    parser.add_argument("--gles-trace", type=Path, action="append", default=[])
    parser.add_argument("--output", type=Path, default=ROOT / "android/render10/bs_warmup.bin")
    parser.add_argument("--full", action="store_true",
                        help=f"keep up to {FULL_LIMIT} recipes and pairs, recipes of every capture first (background warm-up)")
    parser.add_argument("--retain-capture", type=Path, action="append", default=[],
                        help="capture restricted to measured foreground bursts whose handles should stay live")
    parser.add_argument("--merge-seed", type=Path, help="merge GLES captures into this existing v1/v2 seed")
    parser.add_argument("--prioritize-gles", action="store_true", help="put captured GLES gameplay/loading pairs before old coverage")
    options = parser.parse_args()
    if options.merge_seed:
        if options.capture or options.also or options.retain_capture or options.gles_trace or not options.gles_capture:
            parser.error("--merge-seed requires --gles-capture and no Vulkan/trace inputs")
        contents = merge_gles(options.merge_seed.read_bytes(),
                              [(Path(path).read_bytes(), int(frame)) for path, frame in options.gles_capture],
                              options.prioritize_gles)
        options.output.write_bytes(contents)
        print(f"Merged GLES coverage into {options.output}: {struct.unpack_from('<I', contents, 8)[0]} pairs")
        return
    if options.capture is None or options.loaded_frame is None:
        parser.error("capture and --loaded-frame are required unless using --merge-seed")
    captures = [(options.capture.read_bytes(), options.loaded_frame)]
    captures.extend((Path(path).read_bytes(), int(frame)) for path, frame in options.also)
    gles_captures = [(Path(path).read_bytes(), int(frame)) for path, frame in options.gles_capture]
    contents = build(captures, [path.read_bytes() for path in options.gles_trace], gles_captures,
                     FULL_LIMIT if options.full else LIMIT, options.full)
    if options.retain_capture:
        contents = with_retained(contents, [path.read_bytes() for path in options.retain_capture])
    options.output.write_bytes(contents)
    _, _, pairs, pipelines, _, retained = struct.unpack_from("<4s5I", contents)
    extra = f" plus {retained} retained recipes" if retained else ""
    print(f"Prepared {pairs} GLES programs and {pipelines} Vulkan pipelines{extra} in {options.output}")


if __name__ == "__main__":
    main()
