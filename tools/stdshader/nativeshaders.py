"""Compiles stdshader's Slang ports into the C++ table stdshader.dll hands to the shaderapis.

A <name>_<target>.slang file is a shader, everything else in the folder is a header. Its
STATIC/DYNAMIC lines are the ones from the .fxc it ports. Each combo becomes a specialization
constant (id = index in the combo table), so one compile covers every combo.

A combo that changes declarations (inputs, outputs, the entry point) can't be a constant. The port
marks those with // VARIANT: "NAME", they stay #defines and get a compile per value.

Varyings link by semantic like d3d9: the generator moves them to DxsoVaryingLocation's spots
after compiling, so native and translated shaders can pair up.

Each compile's result is kept in the work dir under a hash of everything that goes into it (the
wrapper, the shader and the headers it includes, this script, slangc), so a rebuild only compiles
what changed. With --blob the code goes into that file, for a resource, and the C++ table only
points into it; without, it's C++ arrays.

  nativeshaders.py --shaders <dir> --out <file.cpp> --work <dir> [--blob <file.bin>] [--targets spirv,glsl330,metal]
"""

import argparse
import hashlib
import itertools
import json
import os
import re
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxccombos

# file suffix -> (vcs suffix, define, stage)
SUFFIXES = {
    "vs20": [("vs20", "SHADER_MODEL_VS_2_0", "vertex")],
    "vs30": [("vs30", "SHADER_MODEL_VS_3_0", "vertex")],
    "ps20": [("ps20", "SHADER_MODEL_PS_2_0", "fragment")],
    "ps20b": [("ps20b", "SHADER_MODEL_PS_2_B", "fragment")],
    "ps2x": [("ps20", "SHADER_MODEL_PS_2_0", "fragment"), ("ps20b", "SHADER_MODEL_PS_2_B", "fragment")],
    "ps30": [("ps30", "SHADER_MODEL_PS_3_0", "fragment")],
}

# what a `// TARGETS: vs20 vs30` line can ask for, Valve builds one .fxc for several
SHADER_MODELS = {t[0]: t for v in SUFFIXES.values() for t in v}


def file_targets(path, suffix):
    for line in open(path, encoding="latin-1"):
        m = re.match(r"\s*//\s*TARGETS\s*:(.*)", line)
        if m:
            return [SHADER_MODELS[t] for t in m.group(1).split()]
    return SUFFIXES[suffix]

# combos the common headers read, fxc takes a missing one as 0
COMMON_COMBOS = ["CONVERT_TO_SRGB", "COMPRESSED_VERTS", "DECAL", "MORPHING"]

# D3DDECLUSAGE
USAGES = {
    "POSITION": 0, "BLENDWEIGHT": 1, "BLENDINDICES": 2, "NORMAL": 3, "PSIZE": 4, "TEXCOORD": 5,
    "TANGENT": 6, "BINORMAL": 7, "TESSFACTOR": 8, "POSITIONT": 9, "COLOR": 10, "FOG": 11, "DEPTH": 12,
    "SAMPLE": 13,
}

SAMPLER_TYPES = {"texture2D": 1, "textureCube": 2, "texture3D": 3}

TARGETS = ["spirv", "glsl330", "metal"]


# same table as DxsoVaryingLocation in vkdxso.cpp
def varying_location(usage, index):
    if usage == USAGES["COLOR"]:
        return index & 1
    if usage == USAGES["TEXCOORD"]:
        return 2 + (index & 15)
    if usage == USAGES["FOG"]:
        return 18
    if usage == USAGES["NORMAL"]:
        return 19
    if usage == USAGES["TANGENT"]:
        return 20
    if usage == USAGES["BINORMAL"]:
        return 21
    if usage == USAGES["POSITION"]:
        return 22 + (index & 3)
    if usage == USAGES["BLENDWEIGHT"]:
        return 26
    if usage == USAGES["BLENDINDICES"]:
        return 27
    if usage == USAGES["DEPTH"]:
        return 28
    if usage == USAGES["PSIZE"]:
        return 29
    return 30


def all_combo_names(path):
    names = []
    for line in open(path, encoding="latin-1"):
        m = re.match(r'\s*//\s*(STATIC|DYNAMIC)\s*:\s*"(\w+)"', line)
        if m and m.group(2) not in names:
            names.append(m.group(2))
    return names


def variant_names(path):
    out = []
    for line in open(path, encoding="latin-1"):
        m = re.match(r'\s*//\s*VARIANT\s*:\s*"(\w+)"', line)
        if m:
            out.append(m.group(1))
    return out


def depth_samplers(path):
    """Mask of the registers DX9_DEPTH_SAMPLER declares"""
    mask = 0
    for m in re.finditer(r"DX9_DEPTH_SAMPLER\(\s*(\d+)", open(path, encoding="latin-1").read()):
        mask |= 1 << int(m.group(1))
    if mask & (mask - 1):
        raise RuntimeError(path + ": more than one depth sampler, DepthSampler2D is one type per compile")
    return mask


def interface_locations(words, storage):
    """Locations of the Input (1) or Output (3) variables the module has"""
    var_storage, locs = {}, {}
    i = 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xFFFF
        if op == 59:  # OpVariable
            var_storage[words[i + 2]] = words[i + 3]
        elif op == 71 and words[i + 2] == 30:  # OpDecorate Location
            locs[words[i + 1]] = words[i + 3]
        i += count
    return {loc for var, loc in locs.items() if var_storage.get(var) == storage}


def varyings(var, kind, base=0):
    """(semantic, index, location) of every varying of this kind under a reflected parameter"""
    out = []
    binding = var.get("binding", {})
    loc = base + binding.get("index", 0) if binding.get("kind") == kind else base
    t = var.get("type", {})
    if t.get("kind") == "struct":
        for f in t["fields"]:
            out += varyings(f, kind, loc)
    elif binding.get("kind") == kind and "semanticName" in var:
        out.append((var["semanticName"].upper(), var.get("semanticIndex", 0), loc))
    return out


def remap_locations(words, storage, mapping):
    """Rewrites the Location of every Input (1) or Output (3) variable through mapping"""
    var_storage, decorations = {}, []
    i = 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xFFFF
        if op == 59:  # OpVariable
            var_storage[words[i + 2]] = words[i + 3]
        elif op == 71 and words[i + 2] == 30:  # OpDecorate Location
            decorations.append(i)
        elif op == 72 and words[i + 3] == 30:  # OpMemberDecorate Location
            raise RuntimeError("varyings in a block aren't handled")
        i += count
    for at in decorations:
        if var_storage.get(words[at + 1]) != storage:
            continue
        old = words[at + 3]
        if old not in mapping:
            raise RuntimeError("varying at location %d has no semantic" % old)
        words[at + 3] = mapping[old]


def invariant_position(words):
    """Multipass draws depth test against each other, every combo has to land on the same depth"""
    i = 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xFFFF
        if op == 71 and words[i + 2] == 11 and words[i + 3] == 0:  # OpDecorate BuiltIn Position
            words[i + count:i + count] = [(3 << 16) | 71, words[i + 1], 18]  # Invariant
            return
        i += count
    raise RuntimeError("no position output")


# what a d3d9 vs can write: oD0-1, oT0-9, oFog
D3D9_VS_OUTPUTS = [0, 1] + list(range(2, 12)) + [18]


def fill_outputs(words, written):
    """d3d9 gives a ps zeros for what the vs didn't write, white for colours and no fog for oFog.
    The missing ones become outputs with that as their initializer, so any vs links with any ps."""
    missing = [loc for loc in D3D9_VS_OUTPUTS if loc not in written]
    if not missing:
        return []
    bound = words[3]

    def new_id():
        nonlocal bound
        bound += 1
        return bound - 1

    float_t = vec4_t = ptr_t = None
    entry = first_func = last_deco = None
    i = 5
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 0xFFFF
        if op == 15 and entry is None:  # OpEntryPoint
            entry = i
        elif op in (71, 72, 332):  # decorations
            last_deco = i
        elif op == 22 and words[i + 2] == 32 and float_t is None:  # OpTypeFloat 32
            float_t = words[i + 1]
        elif op == 23 and words[i + 3] == 4 and words[i + 2] == float_t and vec4_t is None:  # OpTypeVector float 4
            vec4_t = words[i + 1]
        elif op == 32 and words[i + 2] == 3 and words[i + 3] == vec4_t and vec4_t is not None and ptr_t is None:
            ptr_t = words[i + 1]  # OpTypePointer Output vec4
        elif op == 54 and first_func is None:  # OpFunction
            first_func = i
        i += count

    types = []
    if float_t is None:
        float_t = new_id()
        types += [(3 << 16) | 22, float_t, 32]
    if vec4_t is None:
        vec4_t = new_id()
        types += [(4 << 16) | 23, vec4_t, float_t, 4]
    if ptr_t is None:
        ptr_t = new_id()
        types += [(4 << 16) | 32, ptr_t, 3, vec4_t]
    zero, one, ones = new_id(), new_id(), new_id()
    types += [(3 << 16) | 46, vec4_t, zero]
    types += [(4 << 16) | 43, float_t, one, 0x3F800000]
    types += [(7 << 16) | 44, vec4_t, ones, one, one, one, one]
    decos, ids = [], []
    for loc in missing:
        v = new_id()
        ids.append(v)
        types += [(5 << 16) | 59, ptr_t, v, 3, ones if loc in (0, 1, 18) else zero]
        decos += [(4 << 16) | 71, v, 30, loc]

    # back to front so the earlier indices stay right
    words[first_func:first_func] = types
    at = last_deco + (words[last_deco] >> 16)
    words[at:at] = decos
    n = words[entry] >> 16
    words[entry + n:entry + n] = ids
    words[entry] = ((n + len(ids)) << 16) | 15
    words[3] = bound
    return missing


_closures = {}
_closures_lock = threading.Lock()


def include_closure(path, dirs):
    """The file and every file its #includes reach, found in its own folder or dirs"""
    path = os.path.abspath(path)
    if path in _closures:
        return _closures[path]
    _closures[path] = [path]
    seen = [path]
    text = open(path, encoding="latin-1").read()
    for name in re.findall(r'^\s*#\s*include\s*"([^"]+)"', text, re.M):
        for d in [os.path.dirname(path)] + dirs:
            candidate = os.path.join(d, name)
            if os.path.exists(candidate):
                for f in include_closure(candidate, dirs):
                    if f not in seen:
                        seen.append(f)
                break
    _closures[path] = seen
    return seen


_tool_hash = None


def tool_hash(args):
    """This script, fxccombos and the compilers: a change in any of them compiles everything again"""
    global _tool_hash
    if _tool_hash is None:
        h = hashlib.sha256()
        here = os.path.dirname(os.path.abspath(__file__))
        for f in (os.path.join(here, "nativeshaders.py"), os.path.join(here, "fxccombos.py")):
            h.update(open(f, "rb").read())
        for tool in (args.slangc, args.spirv_val, args.spirv_cross):
            st = os.stat(tool)
            h.update(("%s %d %d" % (tool, st.st_size, int(st.st_mtime))).encode())
        h.update(",".join(sorted(args.targets)).encode())
        _tool_hash = h.hexdigest()
    return _tool_hash


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(" ".join(cmd) + "\n" + r.stdout + r.stderr)
    return r.stdout


def compile_variant(args, src, base, define, stage, combos, fixed):
    """One slangc run. fixed: name -> value for the VARIANT combos and the absent ones."""
    wrapper = ["// generated by nativeshaders.py", "#define %s 1" % define]
    for name, value in fixed.items():
        wrapper.append("#define %s %d" % (name, value))
    for i, c in enumerate(combos):
        if c.name not in fixed:
            wrapper.append("[vk::constant_id(%d)] const int %s = %d;" % (i, c.name, c.lo))
    wrapper.append('#include "%s"' % os.path.abspath(src).replace("\\", "/"))
    text = "\n".join(wrapper) + "\n"

    key = hashlib.sha256()
    key.update(tool_hash(args).encode())
    key.update(text.encode())
    with _closures_lock:
        closure = include_closure(src, [args.shaders] + args.include)
    for f in closure:
        key.update(f.encode())
        key.update(open(f, "rb").read())
    key = key.hexdigest()
    cache = base + ".result.json"
    if os.path.exists(cache):
        try:
            kept = json.load(open(cache))
            if kept.get("key") == key:
                result = kept["result"]
                # JSON gives back lists where the table wants tuples
                result["inputs"] = [tuple(i) for i in result["inputs"]]
                result["samplers"] = [tuple(x) for x in result["samplers"]]
                return result
        except (ValueError, KeyError):
            pass

    with open(base + ".gen.slang", "w", newline="\n") as f:
        f.write(text)

    includes = [x for d in [args.shaders] + args.include for x in ("-I", d)]
    run([args.slangc, base + ".gen.slang", *includes, "-entry", "main", "-stage", stage,
         "-target", "spirv", "-warnings-disable", "30081,39001", "-o", base + ".spv", "-reflection-json", base + ".json"])
    refl = json.load(open(base + ".json"))
    data = open(base + ".spv", "rb").read()
    words = list(int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4))

    ep = refl["entryPoints"][0]
    bPixel = stage == "fragment"
    inputs, mask, mapping = [], 0, {}
    if bPixel:
        for p in ep.get("parameters", []):
            for sem, idx, loc in varyings(p, "varyingInput"):
                mapping[loc] = varying_location(USAGES[sem], idx)
    else:
        for p in ep.get("parameters", []):
            for sem, idx, loc in varyings(p, "varyingInput"):
                inputs.append((loc, USAGES[sem], idx))
        # reflection has every VS_INPUT field, the module only the ones the code reads
        used = interface_locations(words, 1)
        inputs = [i for i in inputs if i[0] in used]
        if "result" in ep:
            for sem, idx, loc in varyings(ep["result"], "varyingOutput"):
                mapping[loc] = varying_location(USAGES[sem], idx)
    if len(set(mapping.values())) != len(mapping):
        raise RuntimeError(base + ": two varyings share a semantic")
    for loc in mapping.values():
        mask |= 1 << loc
    remap_locations(words, 1 if bPixel else 3, mapping)
    if not bPixel:
        invariant_position(words)
        for loc in fill_outputs(words, set(mapping.values())):
            mask |= 1 << loc

    # the shadow depth sampler is declared twice on one binding, plain and comparing
    samplers = {}
    first = 3 if bPixel else 19
    lamps = False
    for p in refl["parameters"]:
        b, t = p.get("binding", {}), p.get("type", {})
        lamps = lamps or b.get("space") == 1
        # those in another set aren't the game's
        if b.get("kind") == "descriptorTableSlot" and not b.get("space") and t.get("kind") == "resource":
            samplers.setdefault(b["index"] - first, SAMPLER_TYPES[t["baseShape"]])

    spv = base + ".remapped.spv"
    with open(spv, "wb") as f:
        f.write(b"".join(w.to_bytes(4, "little") for w in words))
    run([args.spirv_val, "--target-env", "vulkan1.3", spv])

    code = {"spirv": words}
    if "glsl330" in args.targets:
        code["glsl330"] = run([args.spirv_cross, spv, "--version", "330", "--no-es"])
    if "metal" in args.targets:
        code["metal"] = run([args.spirv_cross, spv, "--msl", "--msl-version", "30000"])
    result = {"inputs": inputs, "samplers": sorted(samplers.items()), "varyings": mask, "lamps": lamps, "code": code}
    with open(cache, "w") as f:
        json.dump({"key": key, "result": result}, f)
    return result


def build(args, src, name, target, define, stage):
    statics, dynamics, _ = fxccombos.parse(src, target)
    scales, ndyn, total = fxccombos.scales(statics, dynamics)
    combos = dynamics + statics
    active = {c.name for c in combos}

    absent = {n: 0 for n in all_combo_names(src) + COMMON_COMBOS if n not in active}
    # a combo with one value is a plain define, #if works on it
    absent.update({c.name: c.lo for c in combos if c.lo == c.hi})
    vnames = [n for n in variant_names(src) if n in active]
    vcombos = [next(i for i, c in enumerate(combos) if c.name == n) for n in vnames]
    ranges = [range(combos[i].lo, combos[i].hi + 1) for i in vcombos]

    # a ps with a depth sampler compiles again for a depth texture there, right after the plain one
    depth = depth_samplers(src) if stage == "fragment" else 0

    os.makedirs(args.work, exist_ok=True)
    variants = []
    # first variant combo fastest
    for values in itertools.product(*reversed(ranges)):
        values = tuple(reversed(values))
        fixed = dict(absent)
        fixed.update(zip(vnames, values))
        suffix = "".join("_%s%d" % (n.lower(), v) for n, v in zip(vnames, values))
        for mask in ([0, depth] if depth else [0]):
            fixed["DX9_DEPTH_SAMPLERS"] = mask
            base = os.path.join(args.work, name + suffix + ("_depth" if mask else ""))
            variants.append(compile_variant(args, src, base, define, stage, combos, fixed))

    return {
        "name": name, "pixel": stage == "fragment", "combos": [(c.name, c.lo, c.hi, scales[c.name]) for c in combos],
        "ndyn": ndyn, "total": total, "vcombos": vcombos, "variants": variants, "depth": depth,
        "lamps": any(v["lamps"] for v in variants),
    }


def c_string(text):
    out = []
    for line in text.splitlines(True):
        out.append('"' + line.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"')
    return "\n\t".join(out) or '""'


def emit(shaders, blob=None):
    """The C++ table. blob: a bytearray the code goes into instead of C++ arrays, each piece 16-byte aligned, for
    g_NativeCodeFixups to point the table into once it's loaded"""
    o = ["// Generated by tools/nativeshaders.py from stdshader/shaders, don't edit", "",
         '#include "inativeshaders.h"', ""]
    fixups = []

    def place(data):
        while len(blob) % 16:
            blob.append(0)
        at = len(blob)
        blob.extend(data)
        return at

    for s in shaders:
        n = s["name"]
        for vi, v in enumerate(s["variants"]):
            vn = "%s_v%d" % (n, vi)
            words = v["code"]["spirv"]
            if blob is not None:
                spirv = b"".join(w.to_bytes(4, "little") for w in words)
                fixups.append(("%s_variants[%d].code[NATIVE_TARGET_SPIRV]" % (n, vi), place(spirv)))
                for t, target in (("glsl330", "NATIVE_TARGET_GLSL330"), ("metal", "NATIVE_TARGET_METAL")):
                    if t in v["code"]:
                        fixups.append(("%s_variants[%d].code[%s]" % (n, vi, target), place(v["code"][t].encode() + b"\0")))
            else:
                o.append("static const uint32_t %s_spirv[] = {" % vn)
                for i in range(0, len(words), 8):
                    o.append("\t" + ", ".join("0x%08x" % w for w in words[i:i + 8]) + ",")
                o.append("};")
                for t in ("glsl330", "metal"):
                    if t in v["code"]:
                        o.append("static const char %s_%s[] =\n\t%s;" % (vn, t, c_string(v["code"][t])))
            if v["inputs"]:
                o.append("static const NativeShaderInput_t %s_inputs[] = {" % vn)
                o += ["\t{ %d, %d, %d }," % i for i in v["inputs"]]
                o.append("};")
            if v["samplers"]:
                o.append("static const NativeShaderSampler_t %s_samplers[] = {" % vn)
                o += ["\t{ %d, %d }," % x for x in v["samplers"]]
                o.append("};")
        o.append("static %sNativeShaderVariant_t %s_variants[] = {" % ("" if blob is not None else "const ", n))
        for vi, v in enumerate(s["variants"]):
            vn = "%s_v%d" % (n, vi)
            if blob is not None:
                code = ["{ nullptr, %d }" % (4 * len(v["code"]["spirv"]))]
                for t in ("glsl330", "metal"):
                    code.append("{ nullptr, %d }" % len(v["code"][t].encode()) if t in v["code"] else "{ nullptr, 0 }")
            else:
                code = ["{ %s_spirv, sizeof( %s_spirv ) }" % (vn, vn)]
                for t in ("glsl330", "metal"):
                    code.append("{ %s_%s, sizeof( %s_%s ) - 1 }" % (vn, t, vn, t) if t in v["code"] else "{ nullptr, 0 }")
            arr = lambda key: ("%s_%s, %d" % (vn, key, len(v[key]))) if v[key] else "nullptr, 0"
            o.append("\t{ %s, %s, 0x%08x, { %s } }," % (arr("inputs"), arr("samplers"), v["varyings"], ", ".join(code)))
        o.append("};")
        if s["combos"]:
            o.append("static const NativeShaderCombo_t %s_combos[] = {" % n)
            o += ['\t{ "%s", %d, %d, %d },' % c for c in s["combos"]]
            o.append("};")
        if s["vcombos"]:
            o.append("static const int %s_vcombos[] = { %s };" % (n, ", ".join(str(i) for i in s["vcombos"])))
        o.append("")

    o.append("extern const NativeShader_t g_NativeShaders[] = {")
    for s in shaders:
        n = s["name"]
        combos = "%s_combos, %d" % (n, len(s["combos"])) if s["combos"] else "nullptr, 0"
        vcombos = "%s_vcombos, %d" % (n, len(s["vcombos"])) if s["vcombos"] else "nullptr, 0"
        o.append('\t{ "%s", %s, %s, %d, %d, %s, 0x%x, %s_variants, %d, %s },' % (
            n, "true" if s["pixel"] else "false", combos, s["ndyn"], s["total"], vcombos, s["depth"], n, len(s["variants"]), "true" if s["lamps"] else "false"))
    o.append("};")
    o.append("extern const int g_nNativeShaders = %d;" % len(shaders))
    if blob is not None:
        o.append("")
        o.append("// where each piece of code starts in the blob")
        o.append("extern const NativeCodeFixup_t g_NativeCodeFixups[] = {")
        o += ["\t{ &%s, %d }," % f for f in fixups]
        o.append("};")
        o.append("extern const int g_nNativeCodeFixups = %d;" % len(fixups))
    return "\n".join(o) + "\n"


def main():
    sdk_bin = os.path.join(os.environ.get("VULKAN_SDK", ""), "Bin")
    ap = argparse.ArgumentParser()
    ap.add_argument("--shaders", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--blob", help="the code goes into this file instead of the C++, for a resource")
    ap.add_argument("--targets", default="spirv")
    ap.add_argument("--slangc", default=os.path.join(sdk_bin, "slangc.exe"))
    ap.add_argument("--spirv-val", default=os.path.join(sdk_bin, "spirv-val.exe"))
    ap.add_argument("--spirv-cross", default=os.path.join(sdk_bin, "spirv-cross.exe"))
    ap.add_argument("--only", help="comma separated shader names, for iterating on a port")
    ap.add_argument("--include", action="append", default=[], help="more include dirs, the stock shaders when porting somewhere else")
    args = ap.parse_args()
    args.targets = args.targets.split(",")
    for t in args.targets:
        if t not in TARGETS:
            ap.error("unknown target " + t)

    jobs = []
    for f in sorted(os.listdir(args.shaders)):
        m = re.match(r"(.+)_(\w+)\.slang$", f)
        if not m or m.group(2) not in SUFFIXES:
            continue
        for vcs, define, stage in file_targets(os.path.join(args.shaders, f), m.group(2)):
            name = m.group(1) + "_" + vcs
            if args.only and name not in args.only.split(","):
                continue
            jobs.append((os.path.join(args.shaders, f), name, vcs, define, stage))

    failed = False
    shaders = []
    with ThreadPoolExecutor() as pool:
        futures = [(j[1], pool.submit(build, args, *j)) for j in jobs]
        for name, fut in futures:
            try:
                shaders.append(fut.result())
            except Exception as e:
                print("nativeshaders: %s failed\n%s" % (name, e), file=sys.stderr)
                failed = True
    if failed:
        sys.exit(1)

    blob = bytearray() if args.blob else None
    text = emit(shaders, blob)
    old = open(args.out).read() if os.path.exists(args.out) else None
    if text != old:
        with open(args.out, "w", newline="\n") as f:
            f.write(text)
    if blob is not None:
        old = open(args.blob, "rb").read() if os.path.exists(args.blob) else None
        if bytes(blob) != old:
            with open(args.blob, "wb") as f:
                f.write(blob)
    print("nativeshaders: %d shaders, %d compiles" % (len(shaders), sum(len(s["variants"]) for s in shaders)))


if __name__ == "__main__":
    main()
