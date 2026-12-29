"""Compile statically lifted BioShock code and the Win32 host for ARM64."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PGO_PROFILE = ROOT / "build/pgo/bioshock.profdata"
SDK = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
LAUNCHER = next((path.resolve() for path in (Path(os.environ["PORT_LAUNCHER"]) if os.environ.get("PORT_LAUNCHER") else None,
                                              ROOT.parent / "launcher", ROOT / "android/launcher")
                 if path is not None and (path / "tools/launcher.py").is_file()), None)
LAUNCHER_HEADERS = ("panvk_identity.h", "replacements/crash_marker.h", "replacements/crc32_ieee.h",
                    "replacements/renderer_failure.h", "replacements/vulkan_driver.h")
# BioShock renders with its Direct3D 10 renderer on android/render10; the Direct3D 9 renderers (the port's
# GLES layer, the DXVK adapter, MojoShader) are in work/removed-d3d9-dxvk-20261119.


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def launcher_native_inputs():
    return {name: sha(LAUNCHER / "native" / name) for name in LAUNCHER_HEADERS}


def x87_sources(generated, lifted, folder):
    """Generated sources with their x87 stack in C locals (tools/x87_locals.py).

    The plan is recomputed whenever a generated source or the tool changes;
    each rewritten source is compiled from `folder` (the original file stays
    untouched). Returns {original: rewritten copy} plus the plan's receipt."""
    sys.path.insert(0, str(ROOT / "tools"))
    import x87_locals
    inputs = hashlib.sha256((ROOT / "tools/x87_locals.py").read_bytes())
    for source in lifted:
        inputs.update(source.relative_to(ROOT).as_posix().encode())
        inputs.update(hashlib.sha256(source.read_bytes()).digest())
    inputs = inputs.hexdigest()
    stamp = x87_locals.OUT_DIR / "x87.stamp"
    if not x87_locals.X87_JSON.is_file() or not stamp.is_file() or stamp.read_text().strip() != inputs:
        x87_locals.analyse()
        stamp.write_text(inputs + "\n")
    plan = x87_locals.Plan()
    mapping = {}
    for source in lifted:
        if source == generated / "dispatch.c":
            continue
        text = source.read_bytes()
        rewritten = x87_locals.apply_x87(text, plan)
        if rewritten == text:
            continue
        target = folder / source.relative_to(generated)
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.is_file() or target.read_bytes() != rewritten:
            target.write_bytes(rewritten)
        mapping[source] = target
    return mapping, {"plan_sha256": sha(x87_locals.X87_JSON), "inputs_sha256": inputs,
                     "tool_sha256": sha(ROOT / "tools/x87_locals.py"), "sources": len(mapping),
                     "bodies": dict(sorted(plan.stats.items()))}


VK_SHADERS = ROOT / "build/render10/r10_vk_shaders.h"
SHADER_TOOLS = Path(os.environ.get("ANDROID_NDK_HOME", SDK / "ndk/30.0.16248370")) / "shader-tools/windows-x86_64"


FSR1_HEADER = ROOT / "reference/fsr1/ffx-fsr/ffx_fsr1.h"

# The helpers of AMD's ffx_a.h that the float EASU/RCAS kernels of ffx_fsr1.h use.
FSR1_PREAMBLE = r"""#define AP1 bool
#define AF1 float
#define AF2 vec2
#define AF3 vec3
#define AF4 vec4
#define AU1 uint
#define AU2 uvec2
#define AU4 uvec4
#define ASU2 ivec2
#define AF1_(x) float(x)
#define AF2_(x) vec2(x)
#define AF3_(x) vec3(x)
#define AF4_(x) vec4(x)
#define AF1_AU1(x) uintBitsToFloat(AU1(x))
#define AF2_AU2(x) uintBitsToFloat(AU2(x))
float ASatF1(float x) { return clamp(x, 0.0, 1.0); }
float ARcpF1(float x) { return 1.0 / x; }
float AMax3F1(float x, float y, float z) { return max(x, max(y, z)); }
vec3 AMax3F3(vec3 x, vec3 y, vec3 z) { return max(x, max(y, z)); }
float AMin3F1(float x, float y, float z) { return min(x, min(y, z)); }
vec3 AMin3F3(vec3 x, vec3 y, vec3 z) { return min(x, min(y, z)); }
float APrxLoRcpF1(float a) { return uintBitsToFloat(uint(0x7ef07ebb) - floatBitsToUint(a)); }
float APrxLoRsqF1(float a) { return uintBitsToFloat(uint(0x5f347d74) - (floatBitsToUint(a) >> uint(1))); }
float APrxMedRcpF1(float a) { float b = uintBitsToFloat(uint(0x7ef19fff) - floatBitsToUint(a)); return b * (-b * a + 2.0); }
"""


# The half helpers of ffx_a.h for FSR_EASU_H (explicit 16-bit types: Vulkan shaderFloat16 + shaderInt16).
FSR1_HALF_PREAMBLE = r"""#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#define AH1 float16_t
#define AH2 f16vec2
#define AH3 f16vec3
#define AH4 f16vec4
#define AH1_(x) float16_t(x)
#define AH2_(x) f16vec2(x)
#define AH3_(x) f16vec3(x)
#define AH4_(x) f16vec4(x)
float16_t ARcpH1(float16_t x) { return float16_t(1.0) / x; }
f16vec2 ARcpH2(f16vec2 x) { return f16vec2(1.0) / x; }
f16vec2 ASatH2(f16vec2 x) { return clamp(x, f16vec2(0.0), f16vec2(1.0)); }
float16_t APrxLoRcpH1(float16_t a) { return uint16BitsToFloat16(uint16_t(0x7784) - float16BitsToUint16(a)); }
float16_t APrxLoRsqH1(float16_t a) { return uint16BitsToFloat16(uint16_t(0x59a3) - (float16BitsToUint16(a) >> uint16_t(1))); }
"""


def fsr1_easu_half():
    """FSR_EASU_H of ffx_fsr1.h (positions in fp32, the filter in fp16) for the Vulkan backend."""
    source = FSR1_HEADER.read_text(encoding="utf-8")
    start = source.index("#if defined(A_GPU)&&defined(A_HALF)&&defined(FSR_EASU_H)")
    block = source[start:]
    block = block[len("#if defined(A_GPU)&&defined(A_HALF)&&defined(FSR_EASU_H)"):block.index("\n#endif", block.index("void FsrEasuH("))]
    head = ("#version 450\n" + FSR1_HALF_PREAMBLE.split("\n", 2)[0] + "\n" + FSR1_HALF_PREAMBLE.split("\n", 2)[1] + "\n"
            "layout(push_constant) uniform Fsr { uvec4 con0, con1, con2, con3; } pc;\n"
            "layout(set = 0, binding = 0) uniform sampler2D src;\nlayout(location = 0) out vec4 color;\n")
    return (head + FSR1_PREAMBLE + FSR1_HALF_PREAMBLE.split("\n", 2)[2] +
            "AH4 FsrEasuRH(AF2 p) { return AH4(textureGather(src, p, 0)); }\n"
            "AH4 FsrEasuGH(AF2 p) { return AH4(textureGather(src, p, 1)); }\n"
            "AH4 FsrEasuBH(AF2 p) { return AH4(textureGather(src, p, 2)); }\n" + block +
            "\nvoid main() {\n    AH3 c;\n    FsrEasuH(c, AU2(gl_FragCoord.xy), pc.con0, pc.con1, pc.con2, pc.con3);\n"
            "    color = vec4(vec3(c), 1.0);\n}\n")


# Measured slower than textureGather on Adreno 618 (16.2 vs 10.0 ms at 2400x1080), kept for other GPUs.
# EASU's input callbacks as four texel fetches per 2x2 footprint, shared by the R, G and B callbacks of the
# same position (FsrEasuF asks R, G and B of each footprint in a row): 16 reads per pixel instead of 12 gathers
# of 4.  The footprint is clamped to the scene's region (its last texel in con3.zw), so the upscale never reads
# the back buffer beyond the scene.
EASU_FETCH = r"""ivec2 easu_base = ivec2(-65536);
vec4 easu_t00, easu_t10, easu_t01, easu_t11;
void easu_fetch(vec2 p) {
    ivec2 last = ivec2(CON3.zw);
    ivec2 b = ivec2(floor(p * vec2(textureSize(src, 0)) - 0.5));
    if (b == easu_base) return;
    easu_base = b;
    ivec2 b0 = clamp(b, ivec2(0), last), b1 = clamp(b + ivec2(1), ivec2(0), last);
    easu_t00 = texelFetch(src, b0, 0);
    easu_t10 = texelFetch(src, ivec2(b1.x, b0.y), 0);
    easu_t01 = texelFetch(src, ivec2(b0.x, b1.y), 0);
    easu_t11 = texelFetch(src, b1, 0);
}
/* textureGather order: (i0,j1), (i1,j1), (i1,j0), (i0,j0) */
AF4 FsrEasuRF(AF2 p) { easu_fetch(p); return AF4(easu_t01.r, easu_t11.r, easu_t10.r, easu_t00.r); }
AF4 FsrEasuGF(AF2 p) { easu_fetch(p); return AF4(easu_t01.g, easu_t11.g, easu_t10.g, easu_t00.g); }
AF4 FsrEasuBF(AF2 p) { easu_fetch(p); return AF4(easu_t01.b, easu_t11.b, easu_t10.b, easu_t00.b); }
"""


def fsr1_shaders():
    """GLSL of AMD FSR1 (MIT, reference/fsr1) for the native renderer: EASU and RCAS fragment shaders as
    (vulkan_easu, vulkan_rcas, es_easu, es_rcas).  The source image is binding 0; the constants of
    FsrEasuCon/FsrRcasCon are push constants on Vulkan and uniforms on OpenGL ES."""
    source = FSR1_HEADER.read_text(encoding="utf-8")
    easu = source.split("#if defined(A_GPU)&&defined(FSR_EASU_F)")[1].split("#endif")[0]
    rcas = source.split("#if defined(A_GPU)&&defined(FSR_RCAS_F)")[1].split("/" * 128)[0].rsplit("#endif", 1)[0]
    heads = {
        "vk": ("#version 450\nlayout(push_constant) uniform Fsr { uvec4 con0, con1, con2, con3; } pc;\n"
               "layout(set = 0, binding = 0) uniform sampler2D src;\nlayout(location = 0) out vec4 color;\n"),
        "es": ("#version 320 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
               "uniform uvec4 con0, con1, con2, con3;\nuniform sampler2D src;\nlayout(location = 0) out vec4 color;\n"),
    }
    cons = {"vk": "pc.con0, pc.con1, pc.con2, pc.con3", "es": "con0, con1, con2, con3"}
    out = {}
    for api, head in heads.items():
        out[(api, "easu")] = (head + FSR1_PREAMBLE +
            "AF4 FsrEasuRF(AF2 p) { return textureGather(src, p, 0); }\n"
            "AF4 FsrEasuGF(AF2 p) { return textureGather(src, p, 1); }\n"
            "AF4 FsrEasuBF(AF2 p) { return textureGather(src, p, 2); }\n" + easu +
            "\nvoid main() {\n    AF3 c;\n    FsrEasuF(c, AU2(gl_FragCoord.xy), %s);\n    color = AF4(c, 1.0);\n}\n" % cons[api])
        out[(api, "rcas")] = (head + FSR1_PREAMBLE + "#define FSR_RCAS_LIMIT (0.25-(1.0/16.0))\n" +
            "AF4 FsrRcasLoadF(ASU2 p) { return texelFetch(src, p, 0); }\n"
            "void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}\n" + rcas +
            "\nvoid main() {\n    AF1 r, g, b;\n    FsrRcasF(r, g, b, AU2(gl_FragCoord.xy), %s);\n    color = AF4(r, g, b, 1.0);\n}\n"
            % ("pc.con0" if api == "vk" else "con0"))
    return out[("vk", "easu")], out[("vk", "rcas")], out[("es", "easu")], out[("es", "rcas")]


def c_string(text):
    """A C string literal of `text`, one source line per line."""
    return "\n".join('"%s\\n"' % line.replace("\\", "\\\\").replace('"', '\\"') for line in text.split("\n"))


def vulkan_port_shaders():
    """SPIR-V of android/render10/shaders (glslc of the NDK) as C arrays for r10_vulkan.c, and the
    FSR1 passes of both native backends (SPIR-V for Vulkan, GLSL ES text for r10_gles.c)."""
    sources = [("present.vert", "r10_present_vert"), ("present.frag", "r10_present_frag"), ("debug.frag", "r10_debug_frag"),
               ("fsr.vert", "r10_fsr_vert")]
    folder = ROOT / "android/render10/shaders"
    digest = hashlib.sha256()
    for name, _ in sources:
        digest.update((folder / name).read_bytes())
    digest.update(FSR1_HEADER.read_bytes())
    digest.update(FSR1_PREAMBLE.encode())
    digest.update(FSR1_HALF_PREAMBLE.encode())
    digest.update(EASU_FETCH.encode())
    digest.update(b"vulkan1.0 with optional vulkan1.1 FP16")
    glslc = SHADER_TOOLS / "glslc.exe"
    digest.update(bytes.fromhex(sha(glslc)))
    stamp = "/* inputs " + digest.hexdigest() + " */"
    if VK_SHADERS.is_file() and VK_SHADERS.read_text().startswith(stamp):
        return VK_SHADERS
    rows = [stamp, "/* Generated by tools/build_android.py from android/render10/shaders and AMD FSR1 (MIT, "
            "reference/fsr1); glslc of the NDK. */", "#pragma once", "#include <stdint.h>"]
    vk_easu, vk_rcas, es_easu, es_rcas = fsr1_shaders()
    work = ROOT / "build/render10/fsr1"
    work.mkdir(parents=True, exist_ok=True)
    (work / "fsr_easu.frag").write_text(vk_easu, encoding="utf-8")
    (work / "fsr_rcas.frag").write_text(vk_rcas, encoding="utf-8")
    (work / "fsr_easu_half.frag").write_text(fsr1_easu_half(), encoding="utf-8")
    jobs = [(folder / name, symbol) for name, symbol in sources] + [(work / "fsr_easu.frag", "r10_fsr_easu_frag"),
                                                                    (work / "fsr_rcas.frag", "r10_fsr_rcas_frag"),
                                                                    (work / "fsr_easu_half.frag", "r10_fsr_easu_half_frag")]
    for path, symbol in jobs:
        target = "1.1" if symbol == "r10_fsr_easu_half_frag" else "1.0"
        done = subprocess.run([str(glslc), "--target-env=vulkan" + target, "-O", "-mfmt=num",
                               str(path), "-o", "-"], capture_output=True, text=True)
        if done.returncode:
            raise RuntimeError("glslc %s:\n%s" % (path.name, done.stderr[-4000:]))
        rows.append("static const uint32_t %s[] = {%s};" % (symbol, done.stdout.strip().rstrip(",")))
    rows.append("static const char r10_fsr_easu_es[] =\n%s;" % c_string(es_easu))
    rows.append("static const char r10_fsr_rcas_es[] =\n%s;" % c_string(es_rcas))
    VK_SHADERS.parent.mkdir(parents=True, exist_ok=True)
    VK_SHADERS.write_text("\n".join(rows) + "\n")
    return VK_SHADERS


def native_dependencies(prepare=False):
    """The native libraries beside libbioshock.so: OpenAL Soft (audio), adrenotools with Mesa Turnip
    and Mesa PanVK (the custom Vulkan drivers of the native renderer).  No DXVK."""
    if prepare:
        for tool in ("build_native_audio.py", "build_turnip.py", "build_panvk_runtime.py"):
            subprocess.run([sys.executable, str(ROOT / "tools" / tool)], cwd=ROOT, check=True)
    pinned, runtime = {}, {}

    def pin(path, expected):
        if not path.is_file() or sha(path) != expected:
            raise ValueError(f"Native dependency hash mismatch or missing file: {path}")
        pinned[path] = expected

    def library(path, expected):
        pin(path, expected)
        data = path.read_bytes()[:20]
        if data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20], "little") != 183:
            raise ValueError(f"Native runtime must be little-endian AArch64 ELF64: {path}")
        if path.name in runtime and sha(runtime[path.name]) != expected:
            raise ValueError(f"Conflicting native runtime libraries: {path.name}")
        runtime[path.name] = path

    audio_manifest = ROOT / "dependencies-audio.json"
    audio = json.loads((ROOT / "build/native-audio/build-receipt.json").read_text())
    pin(audio_manifest, audio["manifest_sha256"])
    pin(ROOT / "tools/build_native_audio.py", audio["tool_sha256"])
    for name, expected in audio["runtime"].items():
        library(ROOT / "build/native-audio/runtime" / name, expected)
    licenses = []
    for name, expected in audio["licenses"].items():
        path = ROOT / "build/native-audio/licenses" / name
        pin(path, expected)
        licenses.append(path)
    turnip = json.loads((ROOT / "build/turnip-runtime/build-receipt.json").read_text())
    pin(ROOT / "tools/build_turnip.py", turnip["build_tool_sha256"])
    pin(ROOT / "dependencies-turnip.json", turnip["input_pins_sha256"])
    for item in turnip["outputs"]:
        library(ROOT / item["path"], item["sha256"])
    for item in turnip["licenses"]:
        path = ROOT / item["path"]
        pin(path, item["sha256"])
        licenses.append(path)
    panvk = json.loads((ROOT / "build/panvk-runtime/build-receipt.json").read_text())
    pin(ROOT / "dependencies-panvk.json", panvk["manifest_sha256"])
    pin(ROOT / "tools/build_panvk_runtime.py", panvk["tool_sha256"])
    for item in panvk["outputs"]:
        path = ROOT / item["path"]
        if path.suffix == ".so":
            library(path, item["sha256"])
        else:
            pin(path, item["sha256"])
            licenses.append(path)
    if set(runtime) != {"libopenal.so", "libc++_shared.so", "libadrenotools.so", "libhook_impl.so", "libmain_hook.so",
                        "libfile_redirect_hook.so", "libgsl_alloc_hook.so", "libut3_turnip.so",
                        "libvulkan_panfrost.so", "libvulkan_panfrost_jm.so"}:
        raise ValueError("Native bundle lacks the audio runtime or a custom Vulkan driver: %s" % sorted(runtime))
    # Build-time translators of the shader library (the APK holds their output, not their code).
    for path in (ROOT / "reference/dxvk/LICENSE", ROOT / "reference/spirv-cross/LICENSE"):
        pinned[path] = sha(path)
    licenses.append(ROOT / "reference/fsr1/license.txt")
    shaders = vulkan_port_shaders()
    pinned[shaders] = sha(shaders)
    return runtime, pinned, licenses


EXCLUDED_MODULES = {"d3dx9_33.dll"}   # the Direct3D 10 path never runs D3DX9; its imports bind to host shims

def link_shipping_library(command, out):
    """Pack relocations while preserving the ordinary link's executable code."""
    if __package__:
        from .elf_identity import _Elf
    else:
        from elf_identity import _Elf

    with tempfile.TemporaryDirectory(dir=out.parent) as temporary:
        folder = Path(temporary)
        plain = folder / "plain.so"
        packed = folder / "packed.so"
        subprocess.run([*command, "-o", str(plain)], cwd=ROOT, check=True)
        original = _Elf(plain.read_bytes())
        # APS2 shrinks .rela.dyn and removes one .dynamic tag. Keep the following
        # sections at their old page offsets so LLD places Cortex-A53 erratum
        # stubs at the same instructions and resolves GOT references identically.
        followers = ((".rela.plt", ".rela.dyn"), (".got", ".dynamic"))
        selected = plain
        if all(name in original.sections for pair in followers for name in pair):
            script = folder / "layout.ld"
            script.write_text("".join(
                f"SECTIONS {{ {name} (. + (({original.sections[name][3] % 16384} - .) & 0x3fff))"
                f" : {{ *({name}) }} }} INSERT AFTER {previous};\n"
                for name, previous in followers), encoding="ascii")
            subprocess.run([*command, "-Wl,--pack-dyn-relocs=android", "-Xlinker", "-T",
                            "-Xlinker", str(script), "-o", str(packed)], cwd=ROOT, check=True)
            candidate = _Elf(packed.read_bytes())

            def executable_sections(elf):
                return {name: (h[3] % 16384, elf.content(name)) for name, h in elf.sections.items()
                        if h[2] & 4}  # SHF_EXECINSTR

            if (len(candidate.data) < len(original.data) and
                    executable_sections(candidate) == executable_sections(original)):
                selected = packed
        selected.replace(out)
        return selected == packed


def filtered_generation(generated, out):
    """modules.inc and dispatch.c without EXCLUDED_MODULES (their lifted code is not compiled)."""
    out.mkdir(parents=True, exist_ok=True)
    specs = {row["file"]: row for row in json.loads((ROOT / "config/modules.json").read_text())["modules"]}
    excluded = [specs[name] for name in EXCLUDED_MODULES]
    lines = [line for line in (generated / "modules.inc").read_text().splitlines()
             if not any(line.strip().startswith('{"%s"' % spec["file"]) for spec in excluded)]
    modules = "\n".join(lines) + "\n"
    ranges = []
    for spec in excluded:
        base = int(spec["base"], 16)
        data = (generated / "input" / spec["file"]).read_bytes()
        lfanew = int.from_bytes(data[0x3C:0x40], "little")
        size = int.from_bytes(data[lfanew + 0x50:lfanew + 0x54], "little")
        ranges.append((base, base + size, spec["name"]))
    rows, count = [], 0
    for line in (generated / "dispatch.c").read_text().splitlines():
        s = line.strip()
        if s.startswith("#include") and any('"%s/' % name in s for _, _, name in ranges):
            continue
        if s.startswith("{0x") and s.endswith("},"):
            va = int(s[1:s.index("u,")], 16)
            if any(lo <= va < hi for lo, hi, _ in ranges):
                continue
            count += 1
        if s.startswith("const uint32_t recomp_dispatch_count"):
            line = "const uint32_t recomp_dispatch_count = %d;" % count
        rows.append(line)
    dispatch = "\n".join(rows) + "\n"
    for name, text in (("modules.inc", modules), ("dispatch.c", dispatch)):
        target = out / name
        if not target.is_file() or target.read_text() != text:
            target.write_text(text)
    return out / "modules.inc", out / "dispatch.c", count


# Call-site seams of the lifted Direct3D 10 renderer, applied to a copy of the generated source (as the
# x87 rewrite does): (address, original emission, replacement).
SEAMS = [
    # The original stream registration names the .blk and the exact byte range.
    (0x10B64EBB, "RECOMP_CALL(sub_10EC9E50); /* 0x10B64EBB: call 0x10ec9e50 */",
     "{ extern void void_bioshock_prefetch_bulk(uint32_t, uint32_t, uint32_t); "
     "void_bioshock_prefetch_bulk(MEM32(esp), MEM32(esp + 20), MEM32(esp + 24)); } "
     "RECOMP_CALL(sub_10EC9E50); /* 0x10B64EBB: call 0x10ec9e50 */"),
    (0x10B64F10, "RECOMP_CALL(sub_10953100); /* 0x10B64F10: call 0x10953100 */",
     "{ extern void void_bioshock_prefetch_bulk(uint32_t, uint32_t, uint32_t); "
     "void_bioshock_prefetch_bulk(MEM32(esp), MEM32(esp + 20), MEM32(esp + 24)); } "
     "RECOMP_CALL(sub_10953100); /* 0x10B64F10: call 0x10953100 */"),
    # The shadow map is R32_FLOAT color. Vulkan and GLES cannot use the NVIDIA D3D10 depth comparison path.
    (0x10983F04, "if (CMP_NE(_flag_a, _flag_b)) goto L_10983F16; /* 0x10983F04: jne 0x10983f16 */",
     "goto L_10983F16; /* 0x10983F04: use the original shader's float-texture shadow comparison */"),
    # BioshockSaveImage.PNG is the one thumbnail every save carries; the engine only reads it. When the file
    # manager cannot open it, 1091E417 read through the null archive and the save (a level change, as reported on
    # 0.3-dev (5), or a menu save) died with a guest null read. The save format allows a zero-byte thumbnail
    # (bioshock_save.c): write one, log why once (core.c), and serialize the rest of the save.
    (0x1091E417, "edx = MEM32(ebx); /* 0x1091E417: mov edx, dword ptr [ebx] */",
     "if (!ebx) { extern void void_bioshock_thumbnail_missing(void); void_bioshock_thumbnail_missing(); "
     "MEM32(edi + 0x14) = 0; goto L_1091E479; }\n"
     "    edx = MEM32(ebx); /* 0x1091E417: mov edx, dword ptr [ebx] */"),
    (0x1091E51D, "ecx = MEM32(ebx); /* 0x1091E51D: mov ecx, dword ptr [ebx] */",
     "ecx = MEM32(ebx); /* 0x1091E51D: mov ecx, dword ptr [ebx] */\n"
     "    if (!ecx) goto L_1091E548;"),
    # The overwrite and quicksave paths delete their old slot before calling the writer.
    # Defer those two deletions. DeleteSave is the separate, deliberate menu action.
    *[(va, instruction,
       "{ extern void void_bioshock_save_delete_intent(int); "
       f"void_bioshock_save_delete_intent({intent}); {instruction.split(' /*')[0]} "
       "void_bioshock_save_delete_intent(0); }\n    " + instruction[instruction.index("/*"):])
      for va, intent in ((0x10C656AE, 1), (0x10AD1CA3, 1), (0x10C657F9, 2))
      for instruction in (f"RECOMP_CALL(sub_10AC8510); /* 0x{va:08X}: call 0x10ac8510 */",)],
    *[(va, instruction,
       instruction + "\n    { extern void void_bioshock_save_overwrite_end(void); void_bioshock_save_overwrite_end(); }")
      for va in (0x10C656DF, 0x10AD1CB4)
      for instruction in (f"RECOMP_CALL(sub_10ACDD00); /* 0x{va:08X}: call 0x10acdd00 */",)],
    # The software shadow filter compares and interpolates individual texels itself.
    (0x109A120A, "MEM32(ebp + (-0x68)) = 0x94u; /* 0x109A120A: mov dword ptr [ebp - 0x68], 0x94 */",
     "MEM32(ebp + (-0x68)) = 0; /* 0x109A120A: D3D10_FILTER_MIN_MAG_MIP_POINT */"),
    # Scene-depth bindings set point min/mag but retain the previous sampler's mip filter.
    (0x10981711, "MEM32(ebx + esi * 4 + 0x3C8) = ecx; /* 0x10981711: mov dword ptr [ebx + esi*4 + 0x3c8], ecx */",
     "{ extern int void_r10_single_level_depth_srv(uint32_t); "
     "if ((ecx & 0x6000u) && !(MEM8(ebp + 0x10) & 3) && void_r10_single_level_depth_srv(MEM32(ebp + 0xC))) "
     "ecx &= ~0x6000u; } MEM32(ebx + esi * 4 + 0x3C8) = ecx; "
     "/* 0x10981711: raw scene depth requires point filtering at every level */"),
    # Keep authored particle fades. The globally forced backfade erases part of the cast effects.
    (0x10AAC3FA, "if (CMP_EQ(_flag_a, _flag_b)) goto L_10AAC4D4; /* 0x10AAC3FA: je 0x10aac4d4 */",
     "goto L_10AAC4D4; /* 0x10AAC3FA: use the emitter's authored fade */"),
    (0x109B7B69, "RECOMP_CALL(sub_109A66D0); /* 0x109B7B69: call 0x109a66d0 */",
     "{ extern void void_bioshock_resolve_quad10(void); RECOMP_CALL(void_bioshock_resolve_quad10); } "
     "/* 0x109B7B69: call 0x109a66d0; scene scale before HUD (bioshock_render10.c) */"),
    (0x1097F730, "ecx = MEM32(0x111BE304); /* 0x1097F730: mov ecx, dword ptr [0x111be304] */",
     "{ extern void void_bioshock_native_viewport(uint32_t); void_bioshock_native_viewport(ebp); } "
     "ecx = MEM32(0x111BE304); /* 0x1097F730: use native back-buffer size for the guest viewport */"),
    (0x10DA117B, "MEM32(edi + 0x88) = ecx; /* 0x10DA117B: mov dword ptr [edi + 0x88], ecx */\n"
     "    MEM32(edi + 0x8C) = eax; /* 0x10DA1181: mov dword ptr [edi + 0x8c], eax */",
     "{ extern void void_bioshock_store_fullscreen_mode(uint32_t, uint32_t, uint32_t); "
     "void_bioshock_store_fullscreen_mode(edi, ecx, eax); } "
     "/* 0x10DA117B: save the selected fullscreen mode before SaveConfig */"),
    (0x109B7B7C, "RECOMP_CALL(sub_109B9CE0); /* 0x109B7B7C: call 0x109b9ce0 */",
     "{ extern void void_bioshock_post_effect_context10(void); RECOMP_CALL(void_bioshock_post_effect_context10); } "
     "/* 0x109B7B7C: call 0x109b9ce0; post-tonemap effects use resolved extent */"),
    (0x10AFC8C9, "RECOMP_CALL(sub_10AF86B0); /* 0x10AFC8C9: call 0x10af86b0 */",
     "{ extern void void_bioshock_weapon_projection(uint32_t, uint32_t); "
     "void_bioshock_weapon_projection(ebx, esp); } "
     "RECOMP_CALL(sub_10AF86B0); /* 0x10AFC8C9: foreground perspective, keep the 4:3 framing */"),
    # FMOD Ex's DirectSound output description (FMOD_OUTPUTTYPE_DSOUND) describes the native AAudio
    # output plugin instead (bioshock_fmod_output.c); BIOSHOCK_FMOD_OUTPUT=dsound runs the original body.
    (0x10EAC923, "PUSH32(esp, esi); /* 0x10EAC923: push esi */",
     "{ extern int void_bioshock_fmod_output_description(void); RECOMP_REGS_OUT(); "
     "if (void_bioshock_fmod_output_description()) { RECOMP_REGS_IN(); { RECOMP_REGS_OUT(); return; } } } "
     "PUSH32(esp, esi); /* 0x10EAC923: push esi; FMOD output description, native AAudio plugin */"),
    # Bink's BinkOpenDirectSound (binkw32) hands Bink the native AAudio sound driver
    # (bioshock_bink_audio.c); BIOSHOCK_BINK_OUTPUT=dsound runs the original body.
    (0x1800F120, "eax = MEM32(0x18032A94); /* 0x1800F120: mov eax, dword ptr [0x18032a94] */",
     "{ extern int void_bioshock_bink_open_sound(void); RECOMP_REGS_OUT(); "
     "if (void_bioshock_bink_open_sound()) { RECOMP_REGS_IN(); { RECOMP_REGS_OUT(); return; } } } "
     "eax = MEM32(0x18032A94); /* 0x1800F120: mov eax, dword ptr [0x18032a94]; Bink sound driver, native AAudio */"),
    # The compact movie pack appends Russian ID 5. BinkOpen has read the actual track IDs here.
    (0x1800B132, "edi = MEM32(0x1802F068); /* 0x1800B132: mov edi, dword ptr [0x1802f068] */",
     "{ extern void void_bioshock_bink_select_track(uint32_t); void_bioshock_bink_select_track(ebp); } "
     "edi = MEM32(0x1802F068); /* 0x1800B132: read BinkOpen's track selection */"),
    (0x10BAC94D, "PUSH32(esp, edx); /* 0x10BAC94D: push edx */",
     "{ extern uint32_t void_bioshock_bink_volume_track(uint32_t, uint32_t); "
     "PUSH32(esp, void_bioshock_bink_volume_track(ecx, edx)); } "
     "/* 0x10BAC94D: apply the movie volume to the selected track */"),
    # The movie draw's Bink frame copy into the movie texture (r10_device.c): checks the frame planes and the mapped
    # texture, skips a copy that would fault (the PlasmiNow background movie, 25 November 2026) and explains the page.
    (0x109AF166, "RECOMP_ICALL(MEM32(0x10FCC924)); /* 0x109AF166: call dword ptr [0x10fcc924] */",
     "{ extern int void_bioshock_bink_copy_guard(uint32_t, uint32_t); "
     "if (void_bioshock_bink_copy_guard(esp, edi)) RECOMP_ICALL(MEM32(0x10FCC924)); "
     "else { RECOMP_FLAGS_OUT(); esp += 28; eax = 0; } } "
     "/* 0x109AF166: call dword ptr [0x10fcc924]; BinkCopyToBuffer, guarded */"),
    # QA: the FBinkMovie lifecycle in the log (files.c): BinkOpen's result, BinkClose, the viewport's movie tick.
    (0x10BAC904, "edx = MEM32(esi + 0x8); /* 0x10BAC904: mov edx, dword ptr [esi + 8] */",
     "{ extern void void_bioshock_bink_life(uint32_t, uint32_t, uint32_t); void_bioshock_bink_life(0, eax, esi); } "
     "edx = MEM32(esi + 0x8); /* 0x10BAC904: mov edx, dword ptr [esi + 8] */"),
    (0x10BAC8FE, "RECOMP_ICALL(MEM32(0x10FCC904)); /* 0x10BAC8FE: call dword ptr [0x10fcc904] */",
     "{ extern uint32_t void_bioshock_bink_open_flags(uint32_t); MEM32(esp + 4) = void_bioshock_bink_open_flags(MEM32(esp + 4)); } "
     "RECOMP_ICALL(MEM32(0x10FCC904)); /* 0x10BAC8FE: call dword ptr [0x10fcc904]; BinkOpen flags */"),
    (0x10BAC448, "RECOMP_ICALL(MEM32(0x10FCC918)); /* 0x10BAC448: call dword ptr [0x10fcc918] */",
     "{ extern void void_bioshock_bink_life(uint32_t, uint32_t, uint32_t); void_bioshock_bink_life(1, MEM32(esp), esi); } "
     "RECOMP_ICALL(MEM32(0x10FCC918)); /* 0x10BAC448: call dword ptr [0x10fcc918] */"),
    (0x10B91448, "RECOMP_CALL(sub_10BAC4D0); /* 0x10B91448: call 0x10bac4d0 */",
     "{ extern void void_bioshock_bink_life(uint32_t, uint32_t, uint32_t); void_bioshock_bink_life(2, ecx, eax); } "
     "RECOMP_CALL(sub_10BAC4D0); /* 0x10B91448: call 0x10bac4d0 */"),
    # QA: BinkDoFrame's entry once the HBINK is loaded (files.c): frame number and the last finished frame.
    (0x1800BAA8, "PUSH32(esp, esi); /* 0x1800BAA8: push esi */",
     "{ extern void void_bioshock_bink_doframe(uint32_t, uint32_t); void_bioshock_bink_doframe(ebp, esp); } "
     "PUSH32(esp, esi); /* 0x1800BAA8: push esi; BinkDoFrame entry, QA log */"),
    # QA: BinkDoFrame's call of the video decoder (files.c): a hash of each compressed frame per frame number.
    (0x1800BFA9, "RECOMP_CALL(sub_180162D0); /* 0x1800BFA9: call 0x180162d0 */",
     "{ extern void void_bioshock_bink_decode(uint32_t, uint32_t); void_bioshock_bink_decode(ebp, ebx); } "
     "RECOMP_CALL(sub_180162D0); /* 0x1800BFA9: call 0x180162d0; Bink video decode, frame hash */"),
    # D3DDrv10's FShaderCache on the native renderer's shader library (android/render10/r10_engine.c): the shader
    # getter's (sub_109AF8E0) call of Find is answered with tokens of library programs (SPIR-V and GLSL ES made on the
    # PC), Load does not read ShaderCache.pcs10; BIOSHOCK_R10_SHADERS=dxbc runs the original bodies.
    (0x109AFABE, "RECOMP_CALL(sub_10AF7D40); /* 0x109AFABE: call 0x10af7d40 */",
     "{ extern void void_bioshock_shader_cache_find10(void); RECOMP_CALL(void_bioshock_shader_cache_find10); } "
     "/* 0x109AFABE: call 0x10af7d40; FShaderCache::Find of the shader getter, native shader library */"),
    (0x10AF77F0, "PUSH32(esp, 0xFFFFFFFFu); /* 0x10AF77F0: push -1 */",
     "{ extern int void_bioshock_shader_cache_load(void); RECOMP_REGS_OUT(); "
     "if (void_bioshock_shader_cache_load()) { RECOMP_REGS_IN(); { RECOMP_REGS_OUT(); return; } } } "
     "PUSH32(esp, 0xFFFFFFFFu); /* 0x10AF77F0: push -1; FShaderCache::Load, native shader library */"),
    # UInventoryManager::CanReRoll refuses a Scrounger re-roll of a container that still holds an item
    # (bioshock_tweaks.c, port setting fixScrounger): the re-roll would discard it, Langford's safe included.
    (0x10CB85C0, "PUSH32(esp, 0xFFFFFFFFu); /* 0x10CB85C0: push -1 */",
     "{ extern int void_bioshock_reroll_blocked(void); RECOMP_REGS_OUT(); "
     "if (void_bioshock_reroll_blocked()) { RECOMP_REGS_IN(); { RECOMP_REGS_OUT(); return; } } } "
     "PUSH32(esp, 0xFFFFFFFFu); /* 0x10CB85C0: push -1; Scrounger re-roll guard */"),
    # The game loop has stored GDeltaTime. Both engine ticks load it from this point onward.
    (0x109142EA, "ecx = MEM32(esi + 0x4); /* 0x109142EA: mov ecx, dword ptr [esi + 4] */",
     "{ extern void void_bioshock_qa_frame_delta(void); void_bioshock_qa_frame_delta(); } "
     "ecx = MEM32(esi + 0x4); /* 0x109142EA: QA fixed delta before engine tick */"),
    # UObject::ProcessEvent reads the clock around each outermost script event only for GScriptCycles, which
    # nothing reads (android/host/bioshock_script_clock.c): appCycles() answers 0 and QueryPerformanceCounter's
    # LARGE_INTEGER is zeroed (stdcall: its argument is popped, EAX = TRUE).  BIOSHOCK_SCRIPT_CYCLES=1 calls them.
    # The generator also inlined the body into sub_109EF150 (the probe-masked event call that jumps into it), the
    # copy the game thread runs most: both copies get the seams.
    (0x1096792E, "RECOMP_CALL(sub_1093CD60); /* 0x1096792E: call 0x1093cd60 */",
     "{ extern int void_bioshock_script_clock(void); if (void_bioshock_script_clock()) RECOMP_CALL(sub_1093CD60); "
     "else { RECOMP_FLAGS_OUT(); eax = 0; } } /* 0x1096792E: call 0x1093cd60; GScriptCycles only, no clock */", 2),
    (0x10967A04, "RECOMP_ICALL(MEM32(0x10FCC28C)); /* 0x10967A04: call dword ptr [0x10fcc28c] */",
     "{ extern int void_bioshock_script_clock(void); if (void_bioshock_script_clock()) RECOMP_ICALL(MEM32(0x10FCC28C)); "
     "else { RECOMP_FLAGS_OUT(); MEM32(MEM32(esp)) = 0; MEM32(MEM32(esp) + 4u) = 0; esp += 4; eax = 1; } } "
     "/* 0x10967A04: call dword ptr [0x10fcc28c] (QueryPerformanceCounter); GScriptCycles only, no clock */", 2),
    (0x10C6F3B3, "MEM8(edi + 0x64) = (uint8_t)(1); /* 0x10C6F3B3: mov byte ptr [edi + 0x64], 1 */",
     "{ extern void void_bioshock_target_bar_top(uint32_t, uint32_t); "
     "void_bioshock_target_bar_top(edi, esp); } "
     "MEM8(edi + 0x64) = (uint8_t)(1); /* 0x10C6F3B3: projected health bar before its Canvas tiles */"),
]


for _crt_va, _first in {
    0x10014FB0: "PUSH32(esp, ebp); /* 0x10014FB0: push ebp */",
    0x10015320: "PUSH32(esp, ebp); /* 0x10015320: push ebp */",
    0x10014A20: "edx = MEM32(esp + 0xC); /* 0x10014A20: mov edx, dword ptr [esp + 0xc] */",
    0x100158E6: "PUSH32(esp, ebp); /* 0x100158E6: push ebp */",
    0x100144D0: "ecx = MEM32(esp + 0x4); /* 0x100144D0: mov ecx, dword ptr [esp + 4] */",
}.items():
    SEAMS.append((_crt_va, _first,
        "{ extern int void_bs1_crt_leaf(uint32_t); RECOMP_REGS_OUT(); "
        f"if (void_bs1_crt_leaf(0x{_crt_va:08X}u)) {{ RECOMP_REGS_IN(); RECOMP_FLAGS_IN(); "
        "RECOMP_FLAGS_OUT(); RECOMP_REGS_OUT(); return; } }\n    " + _first,
        2 if _crt_va == 0x100144D0 else 1))

_atlas_search = "    ebx = 0; /* 0x10C19307: xor ebx, ebx */"
_atlas_end = "    edi = MEM32(0x112BED0C); /* 0x10C19E44: mov edi, dword ptr [0x112bed0c] */"
SEAMS.extend([
    (0x10C19307, _atlas_search, _atlas_search + "\n    { extern uint32_t void_bs1_atlas_start(uint32_t, uint32_t); "
        "ebx = void_bs1_atlas_start(MEM32(ebp + 0x10), MEM32(ebp + 0x14)); }"),
    (0x10C19E44, _atlas_end, "    { extern void void_bs1_atlas_done(void); void_bs1_atlas_done(); }\n" + _atlas_end),
])


def route_native_leaves(generated, lifted, dispatch, copies, folder):
    """Keep the original symbols and branch profiles available for fallback and comparison."""
    # render_state uses the ordinal directly. Verify the table in the actual
    # rebased image as well as the original input hash in generated_sources.
    with (generated / "input/Bioshock.exe").open("rb") as image:
        image.seek(0x9FE88)  # 1099FE88 in the pinned Classic image
        if hashlib.sha256(image.read(31 * 4)).hexdigest() != "e15e6801658f93572f9c598dbdf9e98d63023afbbbd10a667e33ea46056eae02":
            raise ValueError("Unexpected Classic render-state jump table")
    header = (ROOT / "android/host/bs1_native_leaves.h").read_text()
    names = re.findall(r"^BS1_\w+\(([0-9A-F]{8}), \w+\)$", header, re.M)
    if not names or len(set(names)) != len(names):
        raise ValueError("Invalid native entry list")
    target = "|".join(names)
    call = re.compile(r"\b(RECOMP_CALL(?:_P)?\(\s*)sub_(" + target + r")\b")
    entries = re.compile(r"(\{0x(" + target + r")u, )sub_\2(?=\})")
    counts = dict.fromkeys(names, 0)
    for source in lifted:
        if source != dispatch and source.parent != generated / "bioshock":
            continue
        text = copies.get(source, source).read_text()
        used = set()

        def redirect(match):
            name = match[2]
            counts[name] += 1
            used.add(name)
            return match[1] + "void_bs1_wrap_" + name

        text = (entries if source == dispatch else call).sub(redirect, text)
        if source == dispatch and used != set(names):
            raise ValueError(f"Native entries missing from dispatch: {set(names) - used}")
        if used:
            target_file = folder / ("dispatch.c" if source == dispatch else source.name)
            target_file.parent.mkdir(parents=True, exist_ok=True)
            declarations = "".join(f"extern void void_bs1_wrap_{n}(void);\n" for n in sorted(used))
            if not target_file.exists() or target_file.read_text() != declarations + text:
                target_file.write_text(declarations + text)
            copies[source] = target_file
    return counts


def generated_sources(folder):
    if folder == ROOT / "build/host-smoke":
        return [folder / "dispatch.c"], {}
    specs = json.loads((ROOT / "config/modules.json").read_text())["modules"]
    included = [name for name in re.findall(r'^\s*\{\s*"([^"]+)"', (folder / "modules.inc").read_text(), re.M)
                if name not in EXCLUDED_MODULES]
    by_file = {row["file"]: row for row in specs}
    if not included or len(set(included)) != len(included) or set(included) - by_file.keys():
        raise ValueError("Generated module list is empty, duplicated or unknown")
    if not any(by_file[name].get("exe") for name in included):
        raise ValueError("Generated module list has no executable")
    sources, pinned = [folder / "dispatch.c"], {}
    for name in included:
        spec = by_file[name]
        directory = folder / spec["name"]
        report_path = directory / "report.json"
        report = json.loads(report_path.read_text())
        if report.get("status") != "GENERATED":
            raise ValueError(f"Static generation is incomplete: {name}")
        image = folder / "input" / spec["file"]
        if sha(image) != report.get("image_sha256") or report.get("original_sha256") != spec["sha256"]:
            raise ValueError(f"Generated input hash differs from its report: {name}")
        pinned[image] = sha(image)
        pinned[report_path] = sha(report_path)
        for relative in report["sources"]:
            source = (directory / relative).resolve()
            if source.parent != directory or source.suffix != ".c" or not source.is_file():
                raise ValueError(f"Invalid generated source: {relative}")
            sources.append(source)
    pinned[folder / "modules.inc"] = sha(folder / "modules.inc")
    pinned[folder / "dispatch.c"] = sha(folder / "dispatch.c")
    return sources, pinned


def link_objects(objects, lifted_objects, obj_root, stage, objcopy, jobs, *, keep_lifted_cfi):
    if keep_lifted_cfi:
        return objects

    # Keep compiler-generated prologues and frame pointers intact. Only the lifted
    # objects lose their FDEs. Host and renderer code still unwind in debuggerd.
    def stage_object(obj):
        if obj not in lifted_objects:
            return obj
        staged = stage / obj.relative_to(obj_root)
        staged.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([str(objcopy), "--remove-section=.eh_frame", str(obj), str(staged)], check=True)
        return staged

    stage.mkdir()
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        return list(pool.map(stage_object, objects))


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generated", type=Path, default=ROOT / "generated")
    parser.add_argument("--output", type=Path, default=ROOT / "build/android/bioshock-arm64")
    parser.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1))
    parser.add_argument("--shared", action="store_true", help="Build the APK's libbioshock.so")
    parser.add_argument("--diagnostics", action="store_true", help="Record guest function-entry rings for crash investigations")
    cfi = parser.add_mutually_exclusive_group()
    cfi.add_argument("--keep-lifted-cfi", action="store_true", default=True,
                     help="Keep lifted DWARF unwind tables (default)")
    cfi.add_argument("--drop-lifted-cfi", dest="keep_lifted_cfi", action="store_false",
                     help="Omit lifted DWARF unwind tables unless --diagnostics is enabled")
    parser.add_argument("--x87-locals", action="store_true",
                        help="Keep the x87 stack of every body with a known depth in C locals (tools/x87_locals.py)")
    parser.add_argument("--x87-check", action="store_true",
                        help="With --x87-locals: report every rewritten body whose x87 window effect differs (RECOMP_PROTOCOL_CHECK)")
    parser.add_argument("--cpu-tune", default="",
                        help="perf A/B: add -mtune=<cpu> to generated/bioshock/functions_*.c only (ISA unchanged)")
    parser.add_argument("--lto-host", action="store_true",
                        help="perf A/B: ThinLTO for android/host and android/render10 C objects (not guest_mem.c)")
    pgo = parser.add_mutually_exclusive_group()
    pgo.add_argument("--pgo-generate", action="store_true", help="Instrument lifted BioShock TUs")
    parser.add_argument("--state-locals", action="store_true", help="Localize proven guest register accesses after the x87 pass")
    pgo.add_argument("--pgo-use", type=Path, metavar="FILE",
                     help="Use a strict LLVM instrumentation profile (default: " + DEFAULT_PGO_PROFILE.relative_to(ROOT).as_posix() + ")")
    pgo.add_argument("--no-pgo", action="store_true",
                     help="Build lifted code without a profile (diagnostics, A/B or before retraining after a relift)")
    args = parser.parse_args(argv)
    # --diagnostics traces two lifted TUs, which no longer match the trained profile: no default PGO there.
    if not args.pgo_generate and not args.no_pgo and not args.diagnostics and args.pgo_use is None:
        # Shipped builds use PGO by default (owner decision 2026-12-10). A missing or stale profile is an
        # error, never a silent non-PGO build: retrain after any relift of generated/bioshock.
        if not DEFAULT_PGO_PROFILE.is_file():
            parser.error(f"default PGO profile not found: {DEFAULT_PGO_PROFILE}; "
                         "train one with --pgo-generate or build with --no-pgo")
        args.pgo_use = DEFAULT_PGO_PROFILE
    if args.state_locals and (not args.x87_locals or args.x87_check or args.diagnostics):
        parser.error("--state-locals requires --x87-locals and excludes --x87-check and --diagnostics")
    if args.pgo_use:
        args.pgo_use = args.pgo_use.resolve()
        if not args.pgo_use.is_file():
            parser.error(f"profile not found: {args.pgo_use}")
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    if LAUNCHER is None:
        parser.error("The launcher base is missing: set PORT_LAUNCHER or use the sibling launcher folder")
    args.keep_lifted_cfi |= args.diagnostics
    return args


def main():
    args = parse_args()
    launcher_headers = launcher_native_inputs()
    runtime, native_pinned, _ = native_dependencies(prepare=True)
    ndk = Path(os.environ.get("ANDROID_NDK_HOME", SDK / "ndk/30.0.16248370"))
    clang = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe"
    if not clang.is_file():
        parser.error(f"NDK compiler not found: {clang}")
    generated = args.generated.resolve()
    if not (generated / "modules.inc").is_file():
        parser.error(f"missing module list {generated / 'modules.inc'}")
    lifted, pinned = generated_sources(generated)
    pinned.update(native_pinned)
    out = args.output.resolve()
    if args.shared and out == ROOT / "build/android/bioshock-arm64":
        out = ROOT / "build/android/libbioshock.so"
    out.parent.mkdir(parents=True, exist_ok=True)
    filtered = out.parent / "gen"
    filtered_modules, filtered_dispatch, dispatch_count = filtered_generation(generated, filtered)
    lifted = [filtered_dispatch if source == generated / "dispatch.c" else source for source in lifted]
    compiler = subprocess.check_output([str(clang), "--version"], text=True)
    # RECOMP_PROFILE_HOT is diagnostic: it adds an out-of-line hot_profile.c call
    # to every lifted entry, call site and return (perf_optimization_295.md), so
    # only --diagnostics builds carry it.
    common = ["--target=aarch64-linux-android26", "-O2", "-fno-strict-aliasing", "-fwrapv",
              "-fvisibility=hidden", "-fPIC", "-ffp-contract=off", "-fno-math-errno", "-g0",
              "-DRECOMP_X87_WINDOW", "-DRECOMP_CALL_DIAG", "-DUT3_BIN=\"Builds/Release\"",
              "-Iandroid/runtime", "-Iandroid/host", "-I" + str(generated)]
    if args.diagnostics:
        common += ["-DRECOMP_TRACE", "-DRECOMP_PROFILE_HOT"]
    if args.shared:
        common.append("-DUT3_ANDROID_APP")
    # Lifted code includes only the runtime header and its own headers; the host also sees every header of
    # android/ (an edit of the renderer's headers does not rebuild the lifted code).
    def digest_of(paths):
        inputs = hashlib.sha256((str(clang) + compiler).encode())
        for path in paths:
            inputs.update(str(path).encode())
            inputs.update(path.read_bytes())
        return inputs.digest()
    generated_headers = sorted((ROOT / "android/runtime").glob("*.h")) + sorted(generated.rglob("*.h")) + [filtered_modules]
    generated_digest = digest_of(generated_headers)
    host_headers = sorted((ROOT / "android").rglob("*.h")) + [filtered_modules, ROOT / "reference/ut3/reference/dlmalloc/malloc.c", VK_SHADERS]
    host_headers.extend(LAUNCHER / "native" / name for name in launcher_headers)
    host_digest = digest_of(host_headers)
    pgo_sha256 = sha(args.pgo_use) if args.pgo_use else None
    tasks = []
    generated_flags = common + ["-w", "-DRECOMP_GENERATED_CODE", "-DRECOMP_GUEST_STATE_SEPARATE",
                                "-mllvm", "-basic-aa-separate-storage", "-include",
                                (ROOT / "android/runtime/guest_state_prefix.h").as_posix()]
    local_hot_flags = common + ["-w", "-DRECOMP_GENERATED_CODE", "-DRECOMP_LOCAL_REGS"]
    x87_map, x87_receipt = {}, None
    if args.x87_locals or args.x87_check:
        x87_map, x87_receipt = x87_sources(generated, lifted, out.parent / "x87src")
        x87_receipt["check"] = args.x87_check
        print(f"x87 locals: {x87_receipt['sources']} sources, {x87_receipt['bodies']}", flush=True)
    # The call-site seams of the renderer go into copies of their sources (after the x87 rewrite).
    seam_folder = out.parent / "seamsrc"
    for seam in SEAMS:
        # (address, before, after[, copies]): a body the generator also inlined into a caller (a tail jump
        # into it) is emitted once per copy, and every copy gets the seam.
        address, before, after = seam[:3]
        copies = seam[3] if len(seam) > 3 else 1
        marker = "/* 0x%08X:" % address
        hits = [s for s in lifted if s != filtered_dispatch and marker in s.read_text(errors="replace")]
        if len(hits) != copies:
            raise ValueError("seam %08X found in %d generated sources, expected %d" % (address, len(hits), copies))
        for source in hits:
            text = x87_map.get(source, source).read_text(errors="replace")
            if text.count(before) != 1:
                raise ValueError("seam %08X emission changed" % address)
            target = seam_folder / source.relative_to(generated)
            target.parent.mkdir(parents=True, exist_ok=True)
            patched = text.replace(before, after)
            if not target.is_file() or target.read_text(errors="replace") != patched:
                target.write_text(patched)
            x87_map[source] = target
    state_receipt = None
    if args.state_locals:
        import state_locals
        state_map, state_receipt = state_locals.rewrite_sources(generated, lifted, x87_map, out.parent / "statesrc", SEAMS)
        x87_map.update(state_map)
    native_entries = route_native_leaves(generated, lifted, filtered_dispatch, x87_map, out.parent / "nativesrc")
    for source in lifted:
        flags = (common + ["-w", "-DRECOMP_GENERATED_CODE"] if source == filtered_dispatch
                 else local_hot_flags if source == generated / "bioshock/functions_0091.c" else generated_flags)
        if source == filtered_dispatch:
            flags = flags + ["-I" + str(generated)]
        if args.diagnostics and source in {generated / "bioshock/functions_0008.c", generated / "bioshock/functions_0021.c"}:
            flags = flags + ["-DRECOMP_TRACE"]
        if args.cpu_tune and source.parent == generated / "bioshock" and source.name.startswith("functions_"):
            flags = flags + ["-mtune=" + args.cpu_tune]
        profiled = source.parent == generated / "bioshock" and source.match("functions_*.c")
        if profiled and args.pgo_generate:
            flags = flags + ["-fprofile-instr-generate"]
        if profiled and args.pgo_use:
            # -w hides even fatal profile diagnostics. Keep the two profile errors enabled.
            flags = [flag for flag in flags if flag != "-w"] + [
                "-Wno-everything", "-Werror=profile-instr-out-of-date", "-Werror=profile-instr-unprofiled",
                "-fprofile-instr-use=" + args.pgo_use.as_posix()]
        base_digest = generated_digest + (pgo_sha256.encode() if profiled and pgo_sha256 else b"")
        if source in x87_map:
            # The copy includes its module's headers by quoted name.
            flags = flags + ["-I" + str(source.parent)] + (["-DRECOMP_PROTOCOL_CHECK"] if args.x87_check else [])
            source = x87_map[source]
        tasks.append((source, flags, base_digest))
    lifted_sources = {source for source, _, _ in tasks}
    ut3_only_host = {"touch_game.c", "touch_menu.c", "ui_hud.c", "ui_camera.c", "ui_list_scale.c", "loading.c"}
    host_flags = ["-I" + str(filtered), "-I" + str(LAUNCHER / "native")] + common + [
        "-std=gnu11", "-Wall", "-Wno-unused-function", "-Wno-unused-variable"]
    if args.pgo_generate:
        host_flags = host_flags + ["-DBIOSHOCK_PGO_GENERATE"]
    for source in sorted((ROOT / "android/host").glob("*.c")):
        if source.name in ut3_only_host:
            continue
        flags = list(host_flags)
        if source.name == "openal.c":
            flags.append("-Ireference/openal-soft/source/include")
        # guest_mem.c defines an absolute asm symbol: it stays a regular object under --lto-host.
        if args.lto_host and source.name != "guest_mem.c":
            flags.append("-flto=thin")
        tasks.append((source, flags, host_digest))
    render_flags = host_flags + ["-Iandroid/render10", "-I" + str(VK_SHADERS.parent)]
    if args.lto_host:
        render_flags = render_flags + ["-flto=thin"]
    for source in sorted((ROOT / "android/render10").glob("*.c")):
        tasks.append((source, render_flags, host_digest))

    def compile_one(task):
        source, flags, base_digest = task
        relative = source.relative_to(ROOT)
        obj = out.parent / "obj" / relative.with_suffix(".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        stamp = obj.with_suffix(".json")
        included = {
            "core.c": ["android/host/callsite_cache.inc"],
        }
        extra = b"".join((ROOT / name).read_bytes() for name in included.get(source.name, ()))
        if source.name == "openal.c":
            extra = b"".join(header.read_bytes() for header in
                             sorted((ROOT / "reference/openal-soft/source/include").rglob("*.h")))
        digest = hashlib.sha256(base_digest + source.read_bytes() + json.dumps(flags).encode() + extra).hexdigest()
        if stamp.exists() and obj.exists():
            cached = json.loads(stamp.read_text())
            if cached.get("input") == digest and cached.get("object") == sha(obj):
                return obj, True, source in lifted_sources
        result = subprocess.run([str(clang), *flags, "-c", str(source), "-o", str(obj)],
                                cwd=ROOT, text=True, capture_output=True)
        if result.returncode:
            raise RuntimeError(f"compile failed: {relative}\n{result.stdout}{result.stderr}")
        if result.stderr:
            print(result.stderr.rstrip(), flush=True)
        stamp.write_text(json.dumps({"input": digest, "object": sha(obj)}))
        return obj, False, source in lifted_sources

    objects, cached = [], 0
    lifted_objects = set()
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(compile_one, task) for task in tasks]
        for index, future in enumerate(as_completed(futures), 1):
            try:
                obj, reused, is_lifted = future.result()
            except BaseException:
                for pending in futures:
                    pending.cancel()
                assert all(pending.running() or pending.done() for pending in futures), "compile failure left queued tasks"
                raise
            objects.append(obj)
            if is_lifted:
                lifted_objects.add(obj)
            cached += reused
            if index % 25 == 0 or index == len(tasks):
                print(f"compiled {index}/{len(tasks)} ({cached} cached)", flush=True)
    if any(sha(path) != digest for path, digest in pinned.items()):
        raise ValueError("Generated module report, dispatch or PE image changed during compilation")
    if launcher_headers != launcher_native_inputs():
        raise ValueError("Launcher headers changed during native compilation")
    objects.sort()
    response = out.parent / "link.rsp"
    response.write_text("\n".join('"' + p.as_posix() + '"' for p in objects))
    # A GNU build ID lets simpleperf/perfetto and llvm-symbolizer match a profile or a crash log to the
    # exact unstripped copy (wiki note 13, PF5c); the stripped shipping copy keeps the same note.
    packed = False
    with tempfile.TemporaryDirectory(prefix="link-", dir=out.parent) as temporary:
        link_dir = Path(temporary)
        # Keep the object order identical with and without CFI.
        inputs = link_objects(objects, lifted_objects, out.parent / "obj", link_dir / "lifted",
                              clang.with_name("llvm-objcopy.exe"), args.jobs,
                              keep_lifted_cfi=args.keep_lifted_cfi)
        if not args.keep_lifted_cfi:
            response = link_dir / "link.rsp"
            response.write_text("\n".join('"' + p.as_posix() + '"' for p in inputs))
        link = [str(clang), common[0], "-Wl,-z,max-page-size=16384", "-Wl,--build-id=sha1",
                *(["-shared", "-Wl,-z,defs"] if args.shared else []), "@" + str(response),
                "-lm", "-ldl", "-llog", "-landroid", "-lEGL", "-lGLESv3", "-laaudio", "-lz"]
        if args.pgo_generate:
            link += ["-fprofile-instr-generate"]
        if args.lto_host:
            link += ["-flto=thin", "-O2", "-Wl,--thinlto-jobs=1"]
        if args.shared:
            packed = link_shipping_library(link, out)
        else:
            subprocess.run([*link, "-o", str(out)], cwd=ROOT, check=True)
    receipt = {"output": str(out), "sha256": sha(out), "compiler": compiler,
               "target": common[0].split("=", 1)[1], "cflags": common, "generated_cflags": generated_flags,
               "excluded_modules": sorted(EXCLUDED_MODULES), "dispatch_entries": dispatch_count,
               "renderer": "OpenGL ES 3.2 and Vulkan 1.1 or 1.0 with VK_KHR_maintenance1 (android/render10)",
               "sources": len(tasks), "cached": cached, "packed_dynamic_relocations": packed,
               "keep_lifted_cfi": args.keep_lifted_cfi,
               "generated": str(generated), "shared": args.shared,
               "native_dependencies": {path.relative_to(ROOT).as_posix(): digest for path, digest in native_pinned.items()},
               "launcher_native_headers": launcher_headers,
               "x87_locals": x87_receipt,
               "native_entries": native_entries, "state_locals": state_receipt,
               "pgo": {"mode": "generate" if args.pgo_generate else "use" if args.pgo_use else None,
                       "profdata_sha256": pgo_sha256},
               "cpu_tune": args.cpu_tune or None, "lto_host": args.lto_host,
               "whole_game": "NOT YET VERIFIED"}
    out.with_suffix(".json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt, indent=2))


if __name__ == "__main__":
    main()
