"""Conservative BioShock 1 variant of BioShock 2's state-locals pass.

Work on the final x87/seam copies. Keep frequently accessed registers local
to a leaf. Publish at every return and publish/reload
on yields. Leave calls, flag handling, diagnostics, 32-bit address arithmetic
and volatile guest memory as in BS1. No cross-function ABI assumptions.
"""
from collections import Counter
import hashlib
from pathlib import Path
import re


_FUNCTION = re.compile(r"^void sub_([0-9A-F]{8})\(void\) \{\n.*?^\}\n", re.M | re.S)
_COMMENT = re.compile(r"/\*.*?\*/", re.S)
_INSTRUCTION = re.compile(r"/\* 0x([0-9A-F]{8}): (\w+)")
_ENTER = re.compile(r"^    RECOMP_ENTER\(0x([0-9A-F]{8})u\);$", re.M)
_GPR = r"(?:eax|ecx|edx|ebx|esp|ebp|esi|edi)"
_WRITE = re.compile(rf"\b({_GPR})\s*(?:[+\-*/&|^]?=(?!=)|\+\+|--)|"
                    rf"\bSET_(?:HI8|LO8|LO16)\(({_GPR}),|\b(?:PUSH32|POP32_VAL)\((esp)\b")
_NAME = re.compile(r"\b[A-Za-z_]\w*")
_VECTOR = re.compile(r"\b(_xmm|_mm)\[([0-7])\]")
_LOCAL = re.compile(r"(?:L_[0-9A-F]{8}|_x87[si][0-9]+)$")

# A new instruction or generated helper needs review before its register
# aliases are changed. In particular there are no EH frames, asm, traps,
# guest register addresses, direct host calls or implicit register blocks.
_MNEMONICS = frozenset("""
adc add addps addss and andps call cdq cmova cmovb cmove cmovg cmovge cmovl cmovle cmovne
cmp cmpltps cmpneqss comiss cvtpi2ps cvtps2pi cvtsi2ss cvtss2si cvttps2pi cvttsd2si cvttss2si
dec emms f2xm1 fabs fadd faddp fchs fcom fcomi fcomp fcompi fcompp fcos fdiv fdivp fdivr fdivrp
fiadd fidiv fidivr fild fimul fistp fisub fisubr fld fld1 fldcw fldl2e fldz fmul fmulp fnstcw fnstsw
frndint fscale fsin fsqrt fst fstp fsub fsubp fsubr fsubrp fucom fucomp fucompi fucompp fxch
imul inc ja jae jb jbe je jg jge jl jle jmp jne jnp jns jp js lahf ldmxcsr lea leave mov movapd
movaps movd movhlps movlhps movlps movmskps movq movsb movsd movss movsw movsx movups movzx
mul mulps mulss neg nop not or packssdw packuswb pop popfd prefetchnta punpckhwd punpcklbw
punpcklwd push pushfd pxor rcpps rcpss rcr rep repe repz ret rol ror rsqrtss sar sbb seta setb
sete setg setge setl setle setne seto sets shl shld shr shrd shufps stmxcsr stosb stosd stosw
sub subps subss test ucomiss unpckhps unpcklps wait xchg xor xorps
""".split())
_WORDS = frozenset("""
ADDR CC_A CC_AE CC_B CC_BE CC_E CC_G CC_GE CC_L CC_LE CC_NE CC_NS CC_O CC_S
CMP_A CMP_AE CMP_B CMP_BE CMP_EQ CMP_G CMP_GE CMP_L CMP_LE CMP_NE CMP_NS CMP_S
FK_ADD FK_CMP FK_DEC FK_EFLAGS FK_INC FK_NARROW FK_NONE FK_TEST FPU_CMP FS_BASE
HI8 LO16 LO8 MEM16 MEM32 MEM64 MEM8 MEMSET16 MEMSET32 POP32_VAL PUSH32
RECOMP_BACKEDGE RECOMP_ENTER RECOMP_FLAGS_IN RECOMP_FLAGS_OUT
RECOMP_PF RECOMP_REGS_IN RECOMP_REGS_LOCALS RECOMP_REGS_OUT SET_HI8 SET_LO16 SET_LO8
SSE_COMI TEST_NZ TEST_Z X87_CHECK_ENTER X87_CHECK_EXIT X87_GPOP X87_GPUSH X87_SET X87_SET_I64 X87_XCH
_a _aa _ab _ac _b _cf _d _df _fl _flag_a _flag_b _flag_k _fpu_cmp _fpu_cw _i _itail_tgt _k _ljump
_mm _n _ov _q _r _rb _rn _rv _s _s0 _s1 _s2 _s3 _sa _sb _sc _st _t _tmp _v _xmm
break case cos default double eax ebp ebx ecx edi edx else esi esp f32 fabs float for fp_occupy
fp_pop fp_push fp_push_i64 fp_round_cw fp_xch g_mxcsr g_st_i64 goto if int int16_t int32_t int64_t int8_t
lift32_clear_c1 lift32_fist_status lift32_fscale lift32_imul lift32_read lift32_shadow_sign
lift32_status lift32_top lift32_write memset mmx_packssdw mmx_packuswb mmx_punpckhwd
mmx_punpcklbw mmx_punpcklwd pow recomp_carry recomp_cond recomp_cond_cf recomp_eflags
recomp_eflags_setcf recomp_flags_adc recomp_flags_pack recomp_flags_sbb return sin sqrt sqrtf
sse_cmp_pred sse_cvt_i32 sse_f32 sse_f64 switch u32 u64 uint16_t uint32_t uint64_t uint8_t void
while xmm_ld xmm_st xmm_t
""".split())


def _rewrite(match, seams, stats):
    body = match[0]

    def keep(reason):
        stats[reason] += 1
        return body

    entry = _ENTER.search(body)
    if (not entry or entry[1] != match[1] or body.count("RECOMP_ENTER(") != 1
            or body.count("RECOMP_REGS_LOCALS") != 1 or not body.endswith("    RECOMP_REGS_OUT();\n}\n")):
        return keep("shape")
    if "RECOMP_CALL(" in body or "RECOMP_ICALL(" in body or "RECOMP_ITAIL(" in body:
        return keep("call")
    for pc, op in _INSTRUCTION.findall(body):
        if pc in seams:
            return keep("seam")
        if op not in _MNEMONICS:
            return keep("instruction")
    code = _COMMENT.sub(" ", body[body.index("{"):])
    if ("#" in code or '"' in code or "\\" in code or "/*" in code
            or re.search(rf"&\s*{_GPR}\b|\(\s*\*|\b{_GPR}\s*\(", code)
            or code.count("return") != code.count("{ RECOMP_REGS_OUT(); return; }")):
        return keep("escape")
    words = set(_NAME.findall(code)) - _WORDS
    if any(not _LOCAL.fullmatch(word) for word in words):
        return keep("helper")
    # A missed write here merely leaves that register global throughout.
    writes = Counter(m[1] or m[2] or m[3] for m in _WRITE.finditer(code))
    vectors = Counter(_VECTOR.findall(code))
    if sum(vectors.values()) != code.count("_xmm") + code.count("_mm"):
        return keep("dynamic_vector")
    loop = "RECOMP_BACKEDGE(" in code
    # Clang already combines straight-line register writes without intervening
    # memory accesses. Two writes do not pay for a separate local on the BS1
    # scalar fast paths. The loop counter itself MUST stay global: threads.c
    # can request an early handover by setting g_backedges from another thread.
    regs = [r for r, count in writes.items() if count >= (2 if loop else 3)]
    if not vectors and (not regs or (not loop and "MEM" not in code)):
        return keep("short_scalar")
    # Undefine only the selected register aliases. All other registers still
    # refer to their globals. The runtime expands the same RECOMP_* macros,
    # with these two scoped publication/reload definitions, at every site.
    scoped = [*regs, "RECOMP_REGS_IN", "RECOMP_REGS_OUT"]
    state = [("uint32_t", r, "g_" + r) for r in regs]
    for reg, i in vectors:
        state.append(("xmm_t" if reg == "_xmm" else "uint64_t", f"sl{reg}{i}", f"g{reg}[{i}]"))
    prefix = "".join(f'#pragma push_macro("{r}")\n#undef {r}\n' for r in scoped)
    suffix = "".join(f'#pragma pop_macro("{r}")\n' for r in reversed(scoped))
    load = ", ".join(f"{r} = {g}" for _, r, g in state)
    store = ", ".join(f"{g} = {r}" for _, r, g in state)
    prefix += f"#define RECOMP_REGS_IN() ((void)({load}))\n#define RECOMP_REGS_OUT() ((void)({store}))\n"
    # RECOMP_ENTER may run a host probe. Snapshot only after it returns.
    decl = "".join(f"\n    {t} {r} = {g};" for t, r, g in state)
    tail = _VECTOR.sub(lambda m: f"sl{m[1]}{m[2]}", body[entry.end():])
    body = body[:entry.end()] + decl + tail
    stats["rewritten"] += 1
    return prefix + body + suffix


def rewrite_sources(generated, lifted, copies, folder, seams):
    """Return original -> final build copy and a receipt. Do not edit the inputs."""
    excluded = {f"{s[0]:08X}" for s in seams}
    stats = Counter()
    mapping = {}
    for source in lifted:
        if source.parent != generated / "bioshock" or not source.match("functions_*.c"):
            continue
        text = copies.get(source, source).read_text(encoding="utf-8")
        if source.name == "functions_0091.c":
            # The existing RECOMP_LOCAL_REGS translation unit has another ABI.
            stats["existing_local"] += len(_FUNCTION.findall(text))
            continue
        changed = _FUNCTION.sub(lambda m: _rewrite(m, excluded, stats), text)
        if changed != text:
            target = folder / source.relative_to(generated)
            target.parent.mkdir(parents=True, exist_ok=True)
            raw = changed.encode("utf-8")
            if not target.is_file() or target.read_bytes() != raw:
                target.write_bytes(raw)
            mapping[source] = target
    return mapping, {"sources": len(mapping), "bodies": dict(sorted(stats.items())),
                     "tool_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest()}
