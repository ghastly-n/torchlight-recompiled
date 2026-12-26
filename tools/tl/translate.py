# Turns the chosen P-code record of every function into C units, one folder per module:
#   src/units/<Module>/<Module>_<address>.c  (one per 64 KB of original code), plus rt.h for the folder.
# Functions the bridge replaces with native code are listed in src/weak/<Module>/<unit>.h as
# "#pragma weak", so the bridge's definition wins at link time. Where the native version still wants the
# translated one (to fall back on, or to check itself against), that one is renamed to orig_f_<address> instead.
import os, re, shutil, collections
from . import pcode2c as v1, pcode2c2 as v2
from .pcodeidx import read_record

GENERATED = ("dispatch.c", "imports_linked.c", "eh_tables.c")      # written by regen.py, not part of the bridge proper

HERE = os.path.dirname(os.path.abspath(__file__))

def parse_lines(lines):
    cur = ins = None
    vn = lambda s: None if s == "-" else (lambda a: (a[0], int(a[1], 16), int(a[2])))(s.split(":"))
    for line in lines:
        p = line.rstrip("\n").split(" ")
        t = p[0]
        if t == "OP": ins["ops"].append((p[1], vn(p[2]), [vn(x) for x in p[3:]]))
        elif t == "INS":
            ins = {"addr": int(p[1], 16), "len": int(p[2]), "asm": " ".join(p[3:]), "ops": [], "tgt": []}; cur["ins"].append(ins)
        elif t == "TGT": ins["tgt"] = [int(x, 16) for x in p[1:]]
        elif t == "LPS": cur["lps"] = [int(x, 16) for x in p[1:]]
        elif t == "FUNC": cur = {"entry": int(p[1], 16), "name": p[2], "ins": []}
    v2.normalize_order(cur)
    return cur

CALL_RE = re.compile(r"\bf_([0-9a-f]+)\(\)")

def emit(f, known):
    if not f["ins"]:
        return f"void f_{f['entry']:x}(void) {{ rt_unsupported(0x{f['entry']:x}, \"empty function\"); }}", "empty"
    try: return v2.Emitter2(f, known).emit(), "v2"
    except v2.Unsupported: return v1.Emitter(f, known).emit(), "v1"

def write_if_changed(path, text):
    """leave files that come out the same untouched, so a rebuild only recompiles what changed"""
    try:
        if open(path).read() == text: return
    except OSError: pass
    open(path, "w").write(text)

def write_module(name, recs, known, weak, out):
    """recs: P-code records of the module's functions, in address order"""
    udir, wdir = f"{out}/src/units/{name}", f"{out}/src/weak/{name}"
    os.makedirs(udir, exist_ok=True)
    write_if_changed(f"{udir}/rt.h", open(f"{HERE}/unit_rt.h").read())
    stats = collections.Counter()
    units = []
    # one unit per 64 KB of original code, named after its address, so that a later run that finds a
    # few more functions only changes the units they fall in
    buckets = collections.OrderedDict()
    for r in recs: buckets.setdefault(r.entry >> 16, []).append(r)
    for key, rs in buckets.items():
        bodies = []
        for r in rs:
            body, kind = emit(parse_lines(read_record(r)), known)
            stats[kind] += 1; bodies.append((r.entry, body))
        own = set(f"{e:x}" for e, b in bodies)
        called = sorted(set(c for e, b in bodies for c in CALL_RE.findall(b)) | own, key=lambda x: int(x, 16))
        unit = f"{name}_{key << 16:08x}"
        write_if_changed(f"{udir}/{unit}.c", '#include "rt.h"\n' + "".join(f"void f_{c}(void);\n" for c in called) + "\n".join(b for e, b in bodies) + "\n")
        w = sorted(set(weak) & set(int(x, 16) for x in own))
        if w:
            os.makedirs(wdir, exist_ok=True)
            write_if_changed(f"{wdir}/{unit}.h", "".join(f"#define f_{e:x} orig_f_{e:x}\n" if weak[e] else f"#pragma weak f_{e:x}\n" for e in w))
        units.append(unit)
    for fn in os.listdir(udir):            # units left over from an earlier run with more units
        if fn.endswith(".c") and fn[:-2] not in units: os.remove(f"{udir}/{fn}")
    return units, stats

def write_dispatch(entries, path):
    with open(path, "w") as d:
        d.write('#include <stdint.h>\n#include <stddef.h>\n' + "".join(f"void f_{e:x}(void);\n" for e in entries))
        d.write('typedef struct { uint32_t addr; void (*fn)(void); } TLFunc;\nconst TLFunc tl_funcs[] = {\n' + "".join(f"  {{0x{e:x}, f_{e:x}}},\n" for e in entries))
        d.write("};\nconst size_t tl_nfuncs = sizeof tl_funcs / sizeof tl_funcs[0];\n")

def bridge_overrides(bridge_dir):
    """{address: whether the native version also uses the original} for the f_ functions the bridge defines natively"""
    src = "".join(open(f"{bridge_dir}/{fn}", errors="replace").read() for fn in sorted(os.listdir(bridge_dir))
                  if fn.endswith((".c", ".m")) and fn not in GENERATED)
    kept = set(int(x, 16) for x in re.findall(r"\borig_f_([0-9a-f]+)\b", src))
    return {e: e in kept for e in (int(x, 16) for x in re.findall(r"\bvoid\s+f_([0-9a-f]+)\s*\(void\)\s*\{", src))}
