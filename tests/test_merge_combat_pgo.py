from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.merge_combat_pgo import difference, read_records, write_records


HOT = ("sub_10C15190", 42)
COLD = ("sub_10C14F80", 42)


class CombatPgoTest(unittest.TestCase):
    def test_difference_keeps_unchanged_functions_and_zero_counters(self):
        before = {HOT: (7, 3, 0), COLD: (5,)}
        after = {COLD: (5,), HOT: (12, 3, 2)}
        self.assertEqual(difference(before, after), {HOT: (5, 0, 2), COLD: (0,)})

    def test_difference_rejects_incompatible_or_empty_samples(self):
        for case, before, after in (
            ("missing function", {HOT: (1,), COLD: (0,)}, {HOT: (2,)}),
            ("extra function", {HOT: (1,)}, {HOT: (2,), COLD: (0,)}),
            ("changed hash", {HOT: (1,)}, {(HOT[0], 43): (2,)}),
            ("different lengths", {HOT: (1,)}, {HOT: (2, 0)}),
            ("counter decreased", {HOT: (1, 5)}, {HOT: (4, 4)}),
            ("negative counter", {HOT: (-1,)}, {HOT: (2,)}),
            ("empty tuple", {HOT: (1,), COLD: ()}, {HOT: (2,), COLD: ()}),
            ("unchanged", {HOT: (2,)}, {HOT: (2,)}),
            ("empty", {}, {}),
        ):
            with self.subTest(case=case), self.assertRaises(ValueError):
                difference(before, after)

    def test_llvm_text_round_trip(self):
        records = {HOT: (12, 0, 2), COLD: (0,)}
        with TemporaryDirectory() as folder:
            path = Path(folder) / "combat.proftext"
            write_records(path, records)
            self.assertEqual(read_records(path), records)

    def test_reader_rejects_duplicate_keys_and_incorrect_counter_counts(self):
        record = "sub_10C15190\n# Func Hash:\n42\n# Num Counters:\n2\n# Counter Values:\n7\n3\n"
        with TemporaryDirectory() as folder:
            path = Path(folder) / "invalid.proftext"
            for case, text in (
                ("duplicate", record + "\n" + record),
                ("missing counter", record.replace("\n2\n", "\n3\n")),
                ("extra counter", record.replace("\n2\n", "\n1\n")),
            ):
                with self.subTest(case=case):
                    path.write_text(text, encoding="utf-8")
                    with self.assertRaises(ValueError):
                        read_records(path)


if __name__ == "__main__":
    unittest.main()
