"""Add just the play between two cumulative PGO dumps from one Android process."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


def read_records(path):
    """Read llvm-profdata merge --text output for front-end counter profiles."""
    records = {}
    for block in path.read_text(encoding="utf-8").strip().split("\n\n"):
        lines = block.splitlines()
        if len(lines) < 7 or lines[1:6:2] != ["# Func Hash:", "# Num Counters:", "# Counter Values:"]:
            raise ValueError(f"{path}: unsupported LLVM profile record {lines[:1]}")
        key = (lines[0], int(lines[2]))
        counts = tuple(map(int, lines[6:]))
        if key in records or len(counts) != int(lines[4]) or min(counts) < 0:
            raise ValueError(f"{path}: duplicate or invalid counters for {key}")
        records[key] = counts
    return records


def write_records(path, records):
    with path.open("w", encoding="utf-8", newline="\n") as out:
        for (name, fn_hash), counts in records.items():
            out.write(f"{name}\n# Func Hash:\n{fn_hash}\n# Num Counters:\n{len(counts)}\n# Counter Values:\n")
            out.write("\n".join(map(str, counts)) + "\n\n")


def difference(before, after):
    if before.keys() != after.keys():
        raise ValueError("Function sets or hashes differ between dumps")
    delta = {}
    for key, start in before.items():
        end = after[key]
        if not start or len(start) != len(end) or min(start) < 0:
            raise ValueError(f"Invalid counter layout for {key}")
        counts = tuple(b - a for a, b in zip(start, end))
        if min(counts) < 0:
            raise ValueError(f"Counters decreased for {key}, check dump order and process")
        delta[key] = counts
    if not any(any(counts) for counts in delta.values()):
        raise ValueError("No counter changed between dumps")
    return delta


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("base", "before", "after", "output"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--weight", type=int, default=1, help="Positive integer multiplier for the captured interval")
    parser.add_argument("--llvm-profdata", default="llvm-profdata")
    args = parser.parse_args()
    sources = (args.base, args.before, args.after)
    if args.weight < 1 or args.output.resolve() in {p.resolve() for p in sources}:
        parser.error("Use a positive weight and a new output path")

    def digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()

    args.output.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        folder = Path(tmp)
        text = folder / "counters.txt"

        def decode(path):
            subprocess.run([args.llvm_profdata, "merge", "--text", "-o", text, path], check=True)
            return read_records(text)

        delta = difference(decode(args.before), decode(args.after))
        base = decode(args.base)
        if base.keys() != delta.keys() or any(len(base[k]) != len(v) for k, v in delta.items()):
            raise ValueError("Rebuild the training APK and base profile from the same lifted sources")
        interval = folder / "interval.txt"
        write_records(interval, delta)
        merged = folder / "merged.profdata"
        subprocess.run([args.llvm_profdata, "merge", "-o", merged, args.base,
                        f"--weighted-input={args.weight},{interval}"], check=True)
        check = decode(merged)
        if check.keys() != base.keys():
            raise ValueError("Merged profile changed the function set")
        for k, counts in delta.items():
            if check[k] != tuple(x + args.weight * y for x, y in zip(base[k], counts)):
                raise ValueError(f"Unexpected merged counters for {k}")
        info = {
            "inputs_sha256": {str(p): digest(p) for p in sources},
            "weight": args.weight, "functions": len(base),
            "active_in_interval": sum(any(c) for c in delta.values()),
            "newly_active": sum(any(c) and not any(base[k]) for k, c in delta.items()),
            "counter_slots": sum(map(len, delta.values())),
            "base_count": sum(map(sum, base.values())),
            "interval_count": sum(map(sum, delta.values())),
            "output_sha256": digest(merged),
        }
        os.replace(merged, args.output)
        print(json.dumps(info, indent=2))


if __name__ == "__main__":
    main()
