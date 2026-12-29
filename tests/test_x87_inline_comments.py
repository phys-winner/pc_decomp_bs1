"""Test x87 local slots, inline shadow comments and physical window boundaries."""
from collections import Counter
from types import SimpleNamespace
import unittest

from tools import x87_locals


# The hash table resize in sub_10C15190 divides log(n - 1) by log(2)
# and adds one. Keep this excerpt runnable without the game's generated files.
SOURCE = b"""void sub_10C15190(void) {
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x10C15190u);
    fp_push(*(float*)&MEM32(ebp + 0x8)); /* 0x10C151E2: fld dword ptr [ebp + 8] */
    { g_st_i64[0] = 0; /* invalidate FILD shadow */ _st[0] /= *(double*)ADDR(0x1103EF98); /* 0x10C151E5: fdiv qword ptr [0x1103ef98] */ }
    { float _v = (float)fp_pop(); *(float*)ADDR(ebp + 0x8) = _v; } /* 0x10C151EB: fstp dword ptr [ebp + 8] */
    fp_push(*(float*)&MEM32(ebp + 0x8)); /* 0x10C151EE: fld dword ptr [ebp + 8] */
    { g_st_i64[0] = 0; /* invalidate FILD shadow */ _st[0] += *(double*)ADDR(0x10FD46B0); /* 0x10C151F1: fadd qword ptr [0x10fd46b0] */ }
    { float _v = (float)fp_pop(); *(float*)ADDR(ebp + 0x8) = _v; } /* 0x10C151F7: fstp dword ptr [ebp + 8] */
}
"""


class X87InlineCommentsTest(unittest.TestCase):
    def setUp(self):
        info = {
            "c": 0, "p": 0,
            "depth": {"10C151E5": 1, "10C151EB": 1, "10C151F1": 1, "10C151F7": 1},
            "delta": {"10C151E2": 1, "10C151EB": -1, "10C151EE": 1, "10C151F7": -1},
        }
        self.plan = SimpleNamespace(info={"sub_10C15190": info}, stats=Counter())

    def test_hash_resize_arithmetic_targets_the_same_local_as_fstp(self):
        output = x87_locals.apply_x87(SOURCE, self.plan)
        self.assertEqual(self.plan.stats["rewritten"], 1)
        self.assertRegex(output, rb"_x87i0 = 0;\s+_x87s0 /= \*\(double\*\)ADDR\(0x1103EF98\);")
        self.assertRegex(output, rb"_x87i0 = 0;\s+_x87s0 \+= \*\(double\*\)ADDR\(0x10FD46B0\);")
        self.assertEqual(output.count(b"float _v = (float)_x87s0;"), 2)
        self.assertNotIn(b"_st[", output)
        self.assertNotIn(b"g_st_i64[", output)

    def test_comment_tokens_are_not_stack_operations(self):
        source = SOURCE.replace(b"invalidate FILD shadow", b"_st[7] fp_pop() g_st_i64[7]")
        source = source.replace(b"fadd qword ptr", b"fadd _st[0], qword ptr")
        output = x87_locals.apply_x87(source, self.plan)
        self.assertEqual(self.plan.stats["rewritten"], 1)
        self.assertIn(b"_x87s0 +=", output)
        self.assertIn(b"/* 0x10C151F1: fadd _st[0], qword ptr [0x10fd46b0] */", output)

    def test_global_access_after_annotation_keeps_entire_function_on_window(self):
        source = SOURCE.replace(b"[0x1103ef98] */ }", b"[0x1103ef98] */ _st[0] *= 2; }")
        self.assertEqual(x87_locals.apply_x87(source, self.plan), source)
        self.assertEqual(self.plan.stats["kept: untranslated global x87 operation"], 1)

    def test_helpers_requiring_physical_tags_or_unknown_state_keep_window(self):
        for helper in (b"lift32_fist_status", b"lift32_env", b"lift32_fninit", b"lift32_unknown"):
            with self.subTest(helper=helper):
                source = SOURCE.replace(b"RECOMP_REGS_LOCALS", b"RECOMP_REGS_LOCALS\n    " + helper + b"();")
                self.assertEqual(x87_locals.apply_x87(source, self.plan), source)

    def test_call_requires_every_live_slot_to_be_an_argument(self):
        start = SOURCE.index(b"{ g_st_i64[0]")
        end = SOURCE.index(b"\n", start)
        call = b"RECOMP_CALL(sub_10DA46FE);"
        source = SOURCE[:start] + call + b" /* 0x10C151E5: call 0x10da46fe */" + SOURCE[end:]
        info = self.plan.info["sub_10C15190"]
        # One value is live at depth 1. A callee taking no arguments could
        # observe the wrong TOP if that value stayed hidden in a local.
        info["calls"] = {"10C151E5": [0, 0]}
        self.assertEqual(x87_locals.apply_x87(source, self.plan), source)
        self.assertEqual(self.plan.stats["kept: hidden x87 slots at call"], 1)
        info["calls"] = {"10C151E5": [1, 1]}
        output = x87_locals.apply_x87(source, self.plan)
        self.assertIn(b"X87_GPUSH(_x87s0, _x87i0); " + call + b" X87_GPOP(_x87s0, _x87i0);", output)
        # An additional argument consumed at function entry counts as live, too.
        info.update(c=1, p=1)
        self.assertEqual(x87_locals.apply_x87(source, self.plan), source)
        self.assertEqual(self.plan.stats["kept: hidden x87 slots at call"], 2)


class X87LocalHelperTest(unittest.TestCase):
    def test_status_adjusts_only_top_including_consumed_arguments(self):
        for consumed, depth in ((0, 0), (0, 8), (2, 1), (2, -1)):
            with self.subTest(consumed=consumed, depth=depth):
                rw = x87_locals.Rewriter(-consumed)
                code, after = rw.code(b"SET_LO16(eax, lift32_status());", depth)
                self.assertEqual(after, depth)
                self.assertIn(b"lift32_status() & ~0x3800u", code)
                self.assertIn(b"((lift32_top() - %du) & 7u) << 11" % (depth + consumed), code)

    def test_fstp_live_destination_copies_shadow_and_clears_c1(self):
        rw = x87_locals.Rewriter(-1)
        source = b"_st[1] = _st[0]; g_st_i64[1] = g_st_i64[0]; fp_occupy(1); fp_pop();"
        code, after = rw.code(source, 1)
        self.assertEqual(after, 0)
        self.assertEqual(code, b"_x87m1 = _x87s0; _x87im1 = _x87i0; lift32_clear_c1(); _x87s0;")
        code, after = rw.code(b"lift32_shadow_sign(&g_st_i64[0], 1);", after)
        self.assertEqual(code, b"lift32_shadow_sign(&_x87im1, 1);")
        self.assertEqual(after, 0)

    def test_unproven_destinations_or_ambiguous_status_rejected(self):
        for depth, source in (
            (0, b"fp_occupy(0);"),
            (1, b"fp_occupy(1);"),
            (2, b"fp_occupy(i);"),
            (2, b"fp_pop(); fp_occupy(0);"),
            (2, b"fp_occupy(0); fp_occupy(1);"),
            (1, b"fp_pop(); lift32_status();"),
            (0, b"fp_push(1.0); lift32_status();"),
            (9, b"lift32_status();"),
        ):
            with self.subTest(depth=depth, source=source):
                with self.assertRaises(x87_locals.Unsupported):
                    x87_locals.Rewriter(0).code(source, depth)


if __name__ == "__main__":
    unittest.main()
