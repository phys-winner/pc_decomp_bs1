"""BS1 leaf-state rewrite and a differential ARM64 run with the actual runtime macros."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import state_locals


BODY = """void sub_10900000(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x10900000u);
    eax = eax + edx; /* 0x10900000: add eax, edx */
    eax = eax ^ ecx;
    _xmm[3].u32[0] = eax;
    _mm[4] = ecx;
    RECOMP_BACKEDGE();
    eax += _xmm[3].u32[0];
    edx ^= (uint32_t)_mm[4];
    RECOMP_FLAGS_OUT(); esp += 4; { RECOMP_REGS_OUT(); return; }
    RECOMP_REGS_OUT();
}
"""

TARGETS = {12: "1091EBE0", 15: "109339D0", 16: "109343A0", 133: "10C18020", 204: "10DA4750"}
NDK = Path(os.environ.get("ANDROID_HOME", Path.home() / "AppData/Local/Android/Sdk")) / "ndk/30.0.16248370"
BIN = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin"
CLANG = BIN / "clang.exe"
FLAGS = ["--target=aarch64-linux-android26", "-O2", "-fno-strict-aliasing", "-fwrapv", "-ffp-contract=off",
         "-fno-math-errno", "-fPIC", "-DRECOMP_X87_WINDOW", "-DRECOMP_CALL_DIAG",
         "-DRECOMP_GUEST_STATE_SEPARATE", "-mllvm", "-basic-aa-separate-storage", "-Iandroid/runtime",
         "-include", "android/runtime/guest_state_prefix.h"]


def build_pair(folder, profile=None):
    """Build both forms separately. Rename symbols after compiling so PGO sees the same function names."""
    pieces = []
    for chunk, va in TARGETS.items():
        path = ROOT / f"generated/bioshock/functions_{chunk:04d}.c"
        pieces.append(next(m[0] for m in state_locals._FUNCTION.finditer(path.read_text()) if m[1] == va))
    source = folder / "bioshock/functions_0000.c"
    source.parent.mkdir()
    source.write_text("".join(pieces) + BODY)
    copies, receipt = state_locals.rewrite_sources(folder, [source], {}, folder / "statesrc", [])
    assert receipt["bodies"] == {"rewritten": 4, "short_scalar": 2}, receipt
    flags = list(FLAGS)
    if profile:
        flags.append("-fprofile-instr-use=" + str(profile))
    for name, path in (("original", source), ("local", copies[source])):
        subprocess.run([CLANG, *flags, "-w", "-c", path, "-o", folder / (name + ".o")], cwd=ROOT, check=True)
    names = [f"--redefine-sym=sub_{va}=local_{va}" for va in [*TARGETS.values(), "10900000"]]
    subprocess.run([BIN / "llvm-objcopy.exe", *names, folder / "local.o"], check=True)


HARNESS = r"""
uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi;
uint32_t g_flag_k, g_flag_a, g_flag_b, g_flag_cf, g_cur_func, g_backedges;
uint64_t g_mm[8];
xmm_t g_xmm[8];
static void on_yield(void) {
    g_eax ^= g_esi;
    g_xmm[3].u32[0] += g_eax;
    g_mm[4] ^= g_eax;
    g_backedges = 3;
}
void (*recomp_yield_hook)(void) = on_yield;
#define ITEMS(X) X(1091EBE0) X(109339D0) X(109343A0) X(10C18020) X(10DA4750) X(10900000)
#define DECL(id) void sub_##id(void); void local_##id(void);
#define ORIG(id) sub_##id,
#define LOCAL(id) local_##id,
ITEMS(DECL)
typedef void (*fn)(void);
fn const original[] = {ITEMS(ORIG)}, local[] = {ITEMS(LOCAL)};
void run_one(unsigned index, unsigned variant, unsigned n) {
    g_eax = n * 0x13579bdu; g_edx = 0xfedcba98u ^ n;
    g_ebx = 101; g_ebp = 102; g_esi = 103; g_edi = 104;
    g_ecx = 0x10000 + (n & 127); g_esp = 0x1f000;
    g_flag_k = FK_CMP; g_flag_a = n; g_flag_b = ~n; g_flag_cf = n & 1;
    g_backedges = RECOMP_YIELD_EVERY - 1;
    MEM32(g_ecx + 0x490) = n & 1; MEM32(g_ecx + 0x498) = n;
    MEM32(g_ecx + 0x2c) = 0x14000; MEM32(g_ecx + 0x44) = n & 31;
    MEM32(g_esp + 4) = 0x12000; MEM32(g_esp + 8) = 0x14000;
    MEM32(0x112bed08) = 0x18000; MEM32(0x112bed0c) = n & 31;
    (variant ? local : original)[index]();
}
"""


class StateLocalsTest(unittest.TestCase):
    def test_refuse_unknown_forms_calls_and_existing_local_unit(self):
        unsafe = ["asm(\"nop\");", "future_instruction();", "/* 0x10900010: foo eax */",
                  "RECOMP_CALL(sub_10900010);", "RECOMP_ICALL(0x10900010u);", "RECOMP_ITAIL(eax);",
                  "sub_10900010();", "RECOMP_EH_ENTER();", "void_lift_trap(0, 0);", "g_eax = 0;",
                  "_xmm[_i].u32[0] = 0;", "return;", "RECOMP_SPIN_WAIT();", "int *p = &eax;"]
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            path = folder / "bioshock/functions_0000.c"
            path.parent.mkdir()
            path.write_text("".join(BODY.replace("eax = eax ^ ecx;", line) for line in unsafe))
            hot = path.with_name("functions_0091.c")
            hot.write_text(BODY)
            self.assertEqual(state_locals.rewrite_sources(folder, [path, hot], {}, folder / "out", [])[0], {})
            path.write_text(BODY)
            self.assertEqual(state_locals.rewrite_sources(folder, [path], {}, folder / "out", [(0x10900000,)])[0], {})
            before = path.read_bytes()
            copies, _ = state_locals.rewrite_sources(folder, [path], {}, folder / "out", [])
            result = copies[path].read_text()
            self.assertIn("uint32_t eax = g_eax;", result)
            self.assertIn("RECOMP_BACKEDGE();", result)
            self.assertNotIn("RECOMP_BACKEDGE_COUNTER", result)
            self.assertNotIn("g_backedges", result)
            self.assertEqual(result.count("push_macro"), result.count("pop_macro"))
            self.assertEqual(path.read_bytes(), before)

    @unittest.skipUnless(CLANG.is_file() and (ROOT / "generated/bioshock/functions_0000.c").is_file(),
                         "Requires the NDK and prepared BioShock C")
    def test_arm64_production_leaves_and_yield(self):
        from elftools.elf.elffile import ELFFile
        import unicorn as uc
        from unicorn import arm64_const as arm
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            build_pair(folder)
            fixture = folder / "fixture.c"
            fixture.write_text(HARNESS)
            binary = folder / "test.elf"
            subprocess.run([CLANG, *FLAGS, "-nostdlib", "-static", "-Wl,-e,run_one", fixture,
                            folder / "original.o", folder / "local.o", "-o", binary], cwd=ROOT, check=True)
            cpu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
            with binary.open("rb") as stream:
                elf = ELFFile(stream)
                segments = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
                start = min(s["p_vaddr"] for s in segments) & -4096
                end = max(s["p_vaddr"] + s["p_memsz"] for s in segments)
                cpu.mem_map(start, (end - start + 4095) & -4096)
                for seg in segments:
                    cpu.mem_write(seg["p_vaddr"], seg.data())
                entry = elf.header.e_entry
                registers = [(s["st_value"], s["st_size"]) for s in elf.get_section_by_name(".symtab").iter_symbols()
                             if s.name.startswith("g_") and s["st_size"]]
            guest = 0x2000000000
            cpu.mem_map(guest + 0x10000, 0x10000)
            cpu.mem_map(guest + 0x112be000, 4096)
            cpu.mem_map(0x40000000, 0x10000)

            def execute(index, variant, n):
                for address, size in registers:
                    cpu.mem_write(address, bytes(size))
                cpu.mem_write(guest + 0x10000, bytes(0x10000))
                cpu.mem_write(guest + 0x14000, bytes(range(128)))
                cpu.reg_write(arm.UC_ARM64_REG_SP, 0x40010000)
                cpu.reg_write(arm.UC_ARM64_REG_LR, 0x40000000)
                for reg, value in zip([arm.UC_ARM64_REG_X0, arm.UC_ARM64_REG_X1, arm.UC_ARM64_REG_X2],
                                      [index, variant, n]):
                    cpu.reg_write(reg, value)
                cpu.emu_start(entry, 0x40000000, count=20000)
                self.assertEqual(cpu.reg_read(arm.UC_ARM64_REG_PC), 0x40000000)
                return ([cpu.mem_read(a, s) for a, s in registers], cpu.mem_read(guest + 0x10000, 0x10000))

            for index in range(len(TARGETS) + 1):
                for n in (0, 1, 2, 15, 31, 32, 63, 64, 127, 0xffffffff):
                    self.assertEqual(execute(index, 0, n), execute(index, 1, n), (index, n))


if __name__ == "__main__":
    unittest.main()
