"""Size-only runtime changes stay behaviour-compatible and actually shrink calls.

The audio-caller check is a log. Folding it on the function entry VA must delete
the compare from ordinary bodies even after an unknown call clobbers g_cur_func,
keep it for the two audio bodies, and come back when RECOMP_EXACT_AUDIO_DIAG is
set. A non-audio body with a real RECOMP_EH_ENTER must keep the original
dynamic predicate on the resume path: eh.c longjmps back with g_cur_func still
naming the funclet's caller. fp_window_recentre stays a local static: lld does
not drop the extra .text.unlikely copies of a weak definition.
"""
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NDK = Path.home() / "AppData/Local/Android/Sdk/ndk/30.0.16248370"
CLANG = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe"
NM = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-nm.exe"
OUT = ROOT / "build/size-g1/test"
HEADER = ROOT / "android/runtime"

FIXTURE = r"""
#define RECOMP_GENERATED_CODE
#include "recomp_types.h"
extern void clobber(void);
__attribute__((noinline, used)) void size_g1_normal(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x10901000u);
    clobber();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_IN();
    clobber();
    RECOMP_ICALL(0x10902000u);
    RECOMP_FLAGS_OUT();
}
__attribute__((noinline, used)) void size_g1_audio(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x109EAB20u);
    clobber();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_IN();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
}
__attribute__((noinline, used)) void size_g1_other_audio(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x10CE7D30u);
    clobber();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
}
"""

# Reviewer's shape: non-audio entry, real RECOMP_EH_ENTER, RECOMP_CALL only on
# the resume label. The normal return is not reachable from that label, so a
# fold that keys only off the lexical entry deletes void_bioshock_audio_return.
EH_FIXTURE = r"""
#define RECOMP_GENERATED_CODE
#include "recomp_types.h"
extern void clobber(void);
__attribute__((noinline, used)) void size_g1_eh_resume(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x10901000u);
    RECOMP_EH_ENTER();
    RECOMP_EH_LEAVE();
    return;
_ljump:
    switch (_itail_tgt) {
    case 0x10901040u: goto L_resume;
    default: break;
    }
    RECOMP_EH_LEAVE();
    return;
L_resume:
    clobber();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_IN();
    RECOMP_ICALL(0x10902000u);
    RECOMP_FLAGS_OUT();
    RECOMP_EH_LEAVE();
}
__attribute__((noinline, used)) void size_g1_eh_audio(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x109EAB20u);
    RECOMP_EH_ENTER();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
    RECOMP_EH_LEAVE();
    return;
_ljump:
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
    RECOMP_EH_LEAVE();
}
__attribute__((noinline, used)) void size_g1_eh_normal_only(void) {
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0, _itail_tgt = 0;
    int _df = 1;
    RECOMP_ENTER(0x10901000u);
    RECOMP_EH_ENTER();
    clobber();
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
    RECOMP_EH_LEAVE();
    return;
_ljump:
    RECOMP_EH_LEAVE();
    return;
}
"""

# LLVM prints the audio VAs as i32 decimals: 0x109EAB20, 0x10CE7D30.
AUDIO_VA = ("278833952", "281967920")

PUSH = r"""
#define RECOMP_GENERATED_CODE
#include "recomp_types.h"
__attribute__((noinline, used)) void size_g1_push(double v) { fp_push(v); fp_push(v); fp_pop(); }
"""


def compile_c(source, obj, extra=None):
    OUT.mkdir(parents=True, exist_ok=True)
    obj = Path(obj)
    path = OUT / obj.with_suffix(".c").name
    path.write_text(source)
    cmd = [
        str(CLANG), "--target=aarch64-linux-android26", "-O2", "-fno-strict-aliasing", "-fwrapv",
        "-fvisibility=hidden", "-fPIC", "-ffp-contract=off", "-fno-math-errno", "-g0",
        "-DRECOMP_X87_WINDOW", "-DRECOMP_CALL_DIAG", "-DRECOMP_GENERATED_CODE",
        "-I" + str(HEADER), "-w", "-c", str(path), "-o", str(OUT / obj),
    ]
    if extra:
        cmd[1:1] = extra
    result = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    assert result.returncode == 0, result.stderr
    return OUT / obj


def disassembly(obj):
    dump = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-objdump.exe"
    result = subprocess.run([str(dump), "-d", str(obj)], text=True, capture_output=True, check=True)
    return result.stdout


def optimized_ir(source, name, extra=None):
    OUT.mkdir(parents=True, exist_ok=True)
    path = OUT / name
    path.write_text(source)
    ll = OUT / (Path(name).stem + ".ll")
    cmd = [
        str(CLANG), "--target=aarch64-linux-android26", "-O2", "-fno-strict-aliasing", "-fwrapv",
        "-fvisibility=hidden", "-fPIC", "-ffp-contract=off", "-fno-math-errno", "-g0",
        "-DRECOMP_X87_WINDOW", "-DRECOMP_CALL_DIAG", "-DRECOMP_GENERATED_CODE",
        "-I" + str(HEADER), "-w", "-emit-llvm", "-S", str(path), "-o", str(ll),
    ]
    if extra:
        cmd[1:1] = extra
    result = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    assert result.returncode == 0, result.stderr
    return ll.read_text(encoding="utf-8")


def ir_function(ir, name):
    lines = []
    take = False
    for line in ir.splitlines():
        if line.startswith("define ") and f"@{name}(" in line:
            take = True
        if take:
            lines.append(line)
            if line == "}":
                break
    return "\n".join(lines)


def function_text(dump, name):
    lines = []
    take = False
    for line in dump.splitlines():
        if line.startswith("000") and f"<{name}>:" in line:
            take = True
            continue
        if take and line.startswith("000") and ">:" in line:
            break
        if take:
            lines.append(line)
    return "\n".join(lines)


def test_audio_check_folds_except_for_the_two_callers():
    obj = compile_c(FIXTURE, "audio.o")
    dump = disassembly(obj)
    normal = function_text(dump, "size_g1_normal")
    audio = function_text(dump, "size_g1_audio")
    other = function_text(dump, "size_g1_other_audio")
    assert normal, "normal function missing"
    assert "movk" not in normal or "0x10ce" not in normal
    assert "#0x10ce" not in normal and "#0x109e" not in normal.split("bl")[0]
    # The entry VA itself uses 0x1090, not the audio immediates.
    assert "#0x10ce" not in normal
    assert "0xab20" not in normal
    assert "#0x10ce" in audio or "void_bioshock_audio_return" in audio
    assert "#0x10ce" in other or "void_bioshock_audio_return" in other
    # The caller global is still restored: a store of the saved caller remains.
    assert "str" in normal


def test_eh_resume_keeps_the_dynamic_audio_call():
    """Non-audio entry + real RECOMP_EH_ENTER + RECOMP_CALL on the resume path.

    Optimized IR must still call void_bioshock_audio_return. The lexical fold
    compiled that call out. An audio entry with a landing pad keeps it too.
    """
    ir = optimized_ir(EH_FIXTURE, "eh-resume.ll.c")
    resume = ir_function(ir, "size_g1_eh_resume")
    audio = ir_function(ir, "size_g1_eh_audio")
    normal_only = ir_function(ir, "size_g1_eh_normal_only")
    assert resume, "eh resume function missing from IR"
    assert "call void @void_bioshock_audio_return(" in resume
    assert "call void @void_bioshock_audio_return(" in audio
    # Conditional on the saved caller (switch), both audio VAs, not a constant log.
    assert "switch i32" in resume
    assert all(va in resume for va in AUDIO_VA)
    assert "switch i32" in audio and all(va in audio for va in AUDIO_VA)
    # A call that the resume label cannot reach still folds.
    assert "call void @void_bioshock_audio_return(" not in normal_only
    obj = compile_c(EH_FIXTURE, "eh-resume.o")
    text = function_text(disassembly(obj), "size_g1_eh_resume")
    assert "#0x10ce" in text or "void_bioshock_audio_return" in text
    # The ordinary non-EH fixture still folds under the same header.
    normal = function_text(disassembly(compile_c(FIXTURE, "audio.o")), "size_g1_normal")
    assert "#0x10ce" not in normal
    assert "0xab20" not in normal


def test_exact_switch_restores_the_per_site_compare():
    obj = compile_c(FIXTURE, "audio-exact.o", ["-DRECOMP_EXACT_AUDIO_DIAG"])
    normal = function_text(disassembly(obj), "size_g1_normal")
    assert "#0x10ce" in normal


def test_recentre_stays_a_local_unexported_helper():
    """Cold recentre stays a local static. A weak alias is not merged by lld
    when the body sits in .text.unlikely, so sharing it is not a size win."""
    obj = compile_c(PUSH, "push.o")
    nm = subprocess.run([str(NM), str(obj)], text=True, capture_output=True, check=True)
    rows = [line for line in nm.stdout.splitlines() if "fp_window_recentre" in line]
    assert len(rows) == 1, rows
    kind = rows[0].split()[-2]
    assert kind == "t", rows
    dyn = subprocess.run(
        [str(NM), "-D", "--defined-only", str(obj)], text=True, capture_output=True, check=True
    )
    assert "fp_window_recentre" not in dyn.stdout


def test_call_after_an_unrestored_callee_checks_the_dynamic_identity():
    # Masked calls and falling through an indirect tail can leave the callee
    # in g_cur_func. Only the following ordinary call owns the audio hook.
    sites = {
        "masked_call": "RECOMP_CALL_P(clobber, 0xffu, 0xffu, 1, 0);",
        "masked_icall": "RECOMP_ICALL_P(0x10902000u, 0xffu, 0xffu, 1, 0);",
        "tail": "RECOMP_ITAIL(0x10902000u);",
        "masked_tail": "RECOMP_TAIL_P(clobber, 0xffu, 1);",
        "masked_itail": "RECOMP_ITAIL_P(0x10902000u, 0xffu, 1);",
    }
    source = ['#include "recomp_types.h"', 'extern void clobber(void);']
    for name, site in sites.items():
        source.append(f"""
void {name}(void) {{
    uint32_t _cf = 0, _flag_k = FK_NONE, _flag_a = 0, _flag_b = 0;
    int _df = 1;
    RECOMP_REGS_LOCALS
    RECOMP_ENTER(0x10901000u);
    {site}
    RECOMP_CALL(clobber);
    RECOMP_FLAGS_OUT();
}}
""")
    for label, flags in (("release", ["-DRECOMP_LOCAL_REGS"]), ("checked", ["-DRECOMP_LOCAL_REGS", "-DRECOMP_PROTOCOL_CHECK"])):
        ir = optimized_ir("\n".join(source), f"unrestored-{label}.c", flags)
        for name in sites:
            body = ir_function(ir, name)
            assert "call void @void_bioshock_audio_return(" in body, (label, name)
            assert all(va in body for va in AUDIO_VA), (label, name)
