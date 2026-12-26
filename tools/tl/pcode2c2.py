#!/usr/bin/env python3
"""pcode2c v2: P-code -> C translator for the Torchlight port, built for fast optimized compiles.

Changes from v1:
  * x86 general registers and flags live in C local variables (the compiler can keep them in
    ARM64 registers); they are written back to the shared CPU state only around calls/returns.
  * P-code temporaries ("unique" space) become scalar locals instead of a byte buffer.
  * Labels are emitted only where something jumps, so the compiler sees a simple control-flow graph.
  * Switch tables (BRANCHIND) use the targets Ghidra recovered, as a C switch with direct gotos.
  * Calls through pointers (CALLIND, vtables) go through rt_call(), which looks the address up in a
    generated table of every recompiled function.
Functions v2 can't express fall back to the v1 emitter (byte-array style), so nothing is lost.
"""
import sys, collections
try: from . import pcode2c as v1
except ImportError: import pcode2c as v1

GPR = {0x0: "eax", 0x4: "ecx", 0x8: "edx", 0xc: "ebx", 0x10: "esp", 0x14: "ebp", 0x18: "esi", 0x1c: "edi"}

def parse(path):
    funcs, regs, cur, ins = [], {}, None, None
    for line in open(path):
        p = line.rstrip("\n").split(" ")
        t = p[0]
        if t == "OP":
            vn = lambda s: None if s == "-" else (lambda a: (a[0], int(a[1], 16), int(a[2])))(s.split(":"))
            ins["ops"].append((p[1], vn(p[2]), [vn(x) for x in p[3:]]))
        elif t == "INS":
            ins = {"addr": int(p[1], 16), "len": int(p[2]), "asm": " ".join(p[3:]), "ops": [], "tgt": []}
            cur["ins"].append(ins)
        elif t == "TGT":
            ins["tgt"] = [int(x, 16) for x in p[1:]]
        elif t == "LPS":
            cur["lps"] = [int(x, 16) for x in p[1:]]
        elif t == "FUNC":
            cur = {"entry": int(p[1], 16), "name": p[2], "ins": []}; funcs.append(cur)
        elif t == "REG":
            regs[p[1]] = (int(p[2], 16), int(p[3]))
    for f in funcs: normalize_order(f)
    return funcs, regs

UNCOND_OPS = {"BRANCH", "RETURN", "BRANCHIND"}
def normalize_order(f):
    """Instructions are emitted in address order, but Ghidra functions may include blocks that lie
    before the entry point, or blocks that are not contiguous. Make control flow explicit:
    start with a jump to the entry, and give every fall-through across a gap an explicit branch."""
    ins = f["ins"]
    if not ins: return
    for a, b in zip(ins, ins[1:]):
        if a["addr"] + a["len"] != b["addr"] and (not a["ops"] or a["ops"][-1][0] not in UNCOND_OPS):
            a["ops"].append(("BRANCH", None, [("ram", a["addr"] + a["len"], 4)]))
    if ins[0]["addr"] != f["entry"]:
        ins.insert(0, {"addr": 0xfffffff0, "len": 0, "asm": "(jump to entry)", "tgt": [],
                       "ops": [("BRANCH", None, [("ram", f["entry"], 4)])]})

class Unsupported(Exception): pass

class Emitter2:
    def __init__(self, f, known):
        self.f, self.known = f, known
        self.addrs = {i["addr"] for i in f["ins"]}
        self.next = {i["addr"]: i["addr"] + i["len"] for i in f["ins"]}
        self.gprs, self.flags, self.uniq, self.ubuf = set(), set(), {}, {}
        self.targets = set()
        for i in f["ins"]:
            for k, (m, o, a) in enumerate(i["ops"]):
                for v in [o] + a:
                    if not v: continue
                    sp, off, sz = v
                    if sp == "register":
                        if off < 0x20:
                            if off % 4 + sz > 4: raise Unsupported("gpr span")
                            self.gprs.add(off - off % 4)
                        elif 0x200 <= off < 0x300 and sz == 1:
                            self.flags.add(off)
                    elif sp == "unique":
                        if sz <= 8: self.uniq[off] = max(self.uniq.get(off, 0), sz)
                        else: self.ubuf[off] = max(self.ubuf.get(off, 0), sz)
                if m in ("BRANCH", "CBRANCH"):
                    t = self.target(a[0], i["addr"], k)
                    if t: self.targets.add(t)
            for t in i["tgt"]:
                if t in self.addrs: self.targets.add(f"L_{t:x}_0")
        self.lps = [lp for lp in f.get("lps", []) if lp in self.addrs]
        for lp in self.lps: self.targets.add(f"L_{lp:x}_0")
        # a unique offset used both narrow and wide would be ambiguous; let v1 handle that
        for off in set(self.uniq) & set(self.ubuf):   # used both narrow and wide: keep it as bytes
            self.ubuf[off] = max(self.ubuf[off], self.uniq.pop(off))

    # ---- varnode access -------------------------------------------------------------------
    def is_gpr(self, v): return v[0] == "register" and v[1] < 0x20
    def is_flag(self, v): return v[0] == "register" and 0x200 <= v[1] < 0x300 and v[2] == 1

    def rd(self, v):
        sp, off, sz = v
        if sp == "const": return f"0x{off:x}ULL"
        if sz > 8: raise Unsupported("wide read")
        if self.is_gpr(v):
            r, sh = GPR[off - off % 4], (off % 4) * 8
            return {4: f"(uint64_t){r}", 2: f"(uint64_t)(uint16_t)({r}>>{sh})", 1: f"(uint64_t)(uint8_t)({r}>>{sh})"}[sz]
        if self.is_flag(v): return f"(uint64_t)fl_{off:x}"
        if sp == "unique" and off in self.ubuf: return f"RD{sz}(ub_{off:x})"
        if sp == "unique": return f"M{sz}(u_{off:x})"
        if sp == "register": return f"RD{sz}(CPU+0x{off:x})"
        if sp == "ram": return f"RD{sz}(MEM+0x{off:x})"
        raise Unsupported(sp)

    def ptr(self, v):
        sp, off, sz = v
        if sp == "register" and not self.is_gpr(v) and not self.is_flag(v): return f"CPU+0x{off:x}"
        if sp == "unique" and off in self.ubuf: return f"ub_{off:x}"
        if sp == "ram": return f"MEM+0x{off:x}"
        raise Unsupported(f"no address for {v}")

    def wr(self, v, e):
        sp, off, sz = v
        if self.is_gpr(v):
            r, sh = GPR[off - off % 4], (off % 4) * 8
            if sz == 4: return f"{r} = (uint32_t)({e});"
            mask = (0xffff if sz == 2 else 0xff) << sh
            return f"{r} = ({r} & 0x{0xffffffff ^ mask:x}u) | ((uint32_t)(uint{sz*8}_t)({e}) << {sh});"
        if self.is_flag(v): return f"fl_{off:x} = (uint8_t)({e});"
        if sp == "unique" and sz <= 8 and off not in self.ubuf: return f"u_{off:x} = (uint64_t)({e});"
        return f"WR{sz}({self.ptr(v)}, {e});"

    def fl(self, v):
        if v[2] == 4: return f"F32({self.rd(v)})"
        if v[2] == 8: return f"F64({self.rd(v)})"
        if v[2] == 10: return f"RDX({self.ptr(v)})"
        raise Unsupported("float size")

    def wfl(self, v, e):
        if v[2] == 4: return self.wr(v, f"B32((float)({e}))")
        if v[2] == 8: return self.wr(v, f"B64((double)({e}))")
        if v[2] == 10: return f"WRX({self.ptr(v)}, (double)({e}));"
        raise Unsupported("float size")

    def target(self, v, ia, k):
        if v[0] == "const":
            return f"L_{ia:x}_{k + (v[1] if v[1] < 1 << (8 * v[2] - 1) else v[1] - (1 << (8 * v[2])))}"
        return f"L_{v[1]:x}_0" if v[1] in self.addrs else None

    # ---- spill / reload around anything that leaves this function ----------------------------
    def spill(self):
        s = [f"WR4(CPU+0x{o:x}, {GPR[o]});" for o in sorted(self.gprs)]
        s += [f"CPU[0x{o:x}] = fl_{o:x};" for o in sorted(self.flags)]
        return " ".join(s)

    def reload(self):
        s = [f"{GPR[o]} = (uint32_t)RD4(CPU+0x{o:x});" for o in sorted(self.gprs)]
        s += [f"fl_{o:x} = CPU[0x{o:x}];" for o in sorted(self.flags)]
        return " ".join(s)

    def call(self, what):
        return f"{{ {self.spill()} {what}; {self.reload()} }}"

    def leave(self, what):
        pop = "tl_eh_top = fr.prev; " if self.lps else ""
        return f"{{ {self.spill()} {pop}{what}; return; }}"

    # ---- one P-code op ----------------------------------------------------------------------
    def op(self, m, o, a, ins, k):
        ia = ins["addr"]
        B = {"INT_ADD": "+", "INT_SUB": "-", "INT_MULT": "*", "INT_AND": "&", "INT_OR": "|", "INT_XOR": "^",
             "BOOL_AND": "&", "BOOL_OR": "|", "BOOL_XOR": "^"}
        C = {"INT_EQUAL": "==", "INT_NOTEQUAL": "!=", "INT_LESS": "<", "INT_LESSEQUAL": "<="}
        S = {"INT_SLESS": "<", "INT_SLESSEQUAL": "<="}
        FB = {"FLOAT_ADD": "+", "FLOAT_SUB": "-", "FLOAT_MULT": "*", "FLOAT_DIV": "/"}
        FC = {"FLOAT_EQUAL": "==", "FLOAT_NOTEQUAL": "!=", "FLOAT_LESS": "<", "FLOAT_LESSEQUAL": "<="}
        r = self.rd
        if o and o[2] > 8:
            if m == "COPY": return f"memcpy({self.ptr(o)}, {self.ptr(a[0])}, {o[2]});"
            if m in ("INT_XOR", "INT_AND", "INT_OR") and o[2] == 16:
                c, po, p0, p1 = B[m], self.ptr(o), self.ptr(a[0]), self.ptr(a[1])
                return f"WR8({po}, RD8({p0}) {c} RD8({p1})); WR8({po}+8, RD8({p0}+8) {c} RD8({p1}+8));"
            if m == "LOAD": return f"memcpy({self.ptr(o)}, MEM+(uint32_t){r(a[1])}, {o[2]});"
            if m in ("FLOAT_FLOAT2FLOAT", "FLOAT2FLOAT", "FLOAT_INT2FLOAT", "INT2FLOAT") or m in FB \
               or m in ("FLOAT_NEG", "FLOAT_ABS", "FLOAT_SQRT", "FLOAT_FLOOR", "FLOOR", "FLOAT_CEIL", "CEIL", "FLOAT_ROUND", "ROUND"):
                pass  # 10-byte float results handled below via wfl
            elif m == "CALLOTHER":
                pass
            elif m == "INT_ZEXT" and o[2] == 16:
                return f"memset({self.ptr(o)}, 0, 16); WR{a[0][2]}({self.ptr(o)}, {r(a[0])});"
            else:
                raise Unsupported(f"wide {m}")
        if m == "COPY": return self.wr(o, r(a[0]))
        if m == "LOAD": return self.wr(o, f"RD{o[2]}(MEM+(uint32_t){r(a[1])})")
        if m == "STORE":
            if a[2][2] > 8: return f"memcpy(MEM+(uint32_t){r(a[1])}, {self.ptr(a[2])}, {a[2][2]});"
            return f"WR{a[2][2]}(MEM+(uint32_t){r(a[1])}, {r(a[2])});"
        if m in B: return self.wr(o, f"{r(a[0])} {B[m]} {r(a[1])}")
        if m in C: return self.wr(o, f"(M{a[0][2]}({r(a[0])}) {C[m]} M{a[1][2]}({r(a[1])}))")
        if m in S: return self.wr(o, f"(SX{a[0][2]}({r(a[0])}) {S[m]} SX{a[1][2]}({r(a[1])}))")
        if m == "INT_DIV": return self.wr(o, f"M{a[0][2]}({r(a[0])}) / M{a[1][2]}({r(a[1])})")
        if m == "INT_REM": return self.wr(o, f"M{a[0][2]}({r(a[0])}) % M{a[1][2]}({r(a[1])})")
        if m == "INT_SDIV": return self.wr(o, f"(uint64_t)(SX{a[0][2]}({r(a[0])}) / SX{a[1][2]}({r(a[1])}))")
        if m == "INT_SREM": return self.wr(o, f"(uint64_t)(SX{a[0][2]}({r(a[0])}) % SX{a[1][2]}({r(a[1])}))")
        if m == "INT_NEGATE": return self.wr(o, f"~{r(a[0])}")
        if m == "INT_2COMP": return self.wr(o, f"-{r(a[0])}")
        if m == "BOOL_NEGATE": return self.wr(o, f"!{r(a[0])}")
        if m == "INT_LEFT": return self.wr(o, f"SHL({r(a[0])}, {r(a[1])})")
        if m == "INT_RIGHT": return self.wr(o, f"SHR(M{a[0][2]}({r(a[0])}), {r(a[1])})")
        if m == "INT_SRIGHT": return self.wr(o, f"(uint64_t)SAR(SX{a[0][2]}({r(a[0])}), {r(a[1])})")
        if m == "INT_ZEXT": return self.wr(o, f"M{a[0][2]}({r(a[0])})")
        if m == "INT_SEXT": return self.wr(o, f"(uint64_t)SX{a[0][2]}({r(a[0])})")
        if m == "INT_CARRY":
            n = a[0][2]; return self.wr(o, f"(M{n}(M{n}({r(a[0])}) + M{n}({r(a[1])})) < M{n}({r(a[0])}))")
        if m == "INT_SCARRY": return self.wr(o, f"SCARRY{a[0][2]}({r(a[0])}, {r(a[1])})")
        if m == "INT_SBORROW": return self.wr(o, f"SBORROW{a[0][2]}({r(a[0])}, {r(a[1])})")
        if m == "POPCOUNT": return self.wr(o, f"(uint64_t)__builtin_popcountll(M{a[0][2]}({r(a[0])}))")
        if m == "SUBPIECE":
            if a[0][2] > 8: return self.wr(o, f"RD{o[2]}({self.ptr(a[0])}+{a[1][1]})")
            return self.wr(o, f"SHR(M{a[0][2]}({r(a[0])}), {a[1][1] * 8})")
        if m == "PIECE": return self.wr(o, f"(SHL({r(a[0])}, {a[1][2] * 8}) | M{a[1][2]}({r(a[1])}))")
        if m in FB: return self.wfl(o, f"{self.fl(a[0])} {FB[m]} {self.fl(a[1])}")
        if m in FC: return self.wr(o, f"({self.fl(a[0])} {FC[m]} {self.fl(a[1])})")
        if m == "FLOAT_NAN": return self.wr(o, f"isnan({self.fl(a[0])})")
        if m == "FLOAT_NEG": return self.wfl(o, f"-{self.fl(a[0])}")
        if m == "FLOAT_ABS": return self.wfl(o, f"fabs({self.fl(a[0])})")
        if m == "FLOAT_SQRT": return self.wfl(o, f"sqrt({self.fl(a[0])})")
        if m in ("FLOAT_FLOOR", "FLOOR"): return self.wfl(o, f"floor({self.fl(a[0])})")
        if m in ("FLOAT_CEIL", "CEIL"): return self.wfl(o, f"ceil({self.fl(a[0])})")
        if m in ("FLOAT_ROUND", "ROUND"): return self.wfl(o, f"round({self.fl(a[0])})")
        if m in ("FLOAT_INT2FLOAT", "INT2FLOAT"): return self.wfl(o, f"(double)SX{a[0][2]}({r(a[0])})")
        if m in ("FLOAT_FLOAT2FLOAT", "FLOAT2FLOAT"): return self.wfl(o, self.fl(a[0]))
        if m in ("FLOAT_TRUNC", "TRUNC"): return self.wr(o, f"(uint64_t)(int64_t)({self.fl(a[0])})")
        if m == "BRANCH":
            t = self.target(a[0], ia, k)
            return f"goto {t};" if t else self.leave(f"rt_call(0x{a[0][1]:x})")
        if m == "CBRANCH":
            t = self.target(a[0], ia, k)
            return f"if ({r(a[1])}) goto {t};" if t else f"if ({r(a[1])}) {self.leave(f'rt_call(0x{a[0][1]:x})')}"
        if m == "BRANCHIND":
            inner = [t for t in ins["tgt"] if t in self.addrs]
            cases = " ".join(f"case 0x{t:x}: goto L_{t:x}_0;" for t in sorted(set(inner)))
            return (f"{{ uint32_t jt = (uint32_t){r(a[0])}; switch (jt) {{ {cases} "
                    f"default: {self.leave('rt_jump(jt)')} }} }}")
        if m == "CALL":
            t = a[0][1]
            if t == self.next[ia]: return ";  /* call-next PIC thunk */"
            return self.call(f"f_{t:x}()" if t in self.known else f"rt_call(0x{t:x})")
        if m == "CALLIND": return f"{{ uint32_t ct = (uint32_t){r(a[0])}; {self.call('rt_call(ct)')} }}"
        if m == "RETURN": return self.leave("(void)0")
        if m == "CALLOTHER":
            asm = ins["asm"]
            if asm.startswith("CPUID"):          # report a CPU with no optional features: plain code paths
                return self.wr(o, "0") if o and o[2] <= 8 else (f"memset({self.ptr(o)}, 0, {o[2]});" if o else ";")
            if not o and "LOCK" in asm:          # LOCK/UNLOCK markers: single-threaded, nothing to do
                return ";  /* lock prefix */"
            return f"rt_unsupported(0x{ia:x}, \"{asm.split()[0]}\");"
        raise Unsupported(f"op {m}")

    def emit(self):
        f = self.f
        L = [f"/* {f['name']} */", f"void f_{f['entry']:x}(void) {{"]
        for o in sorted(self.gprs): L.append(f"  uint32_t {GPR[o]} = (uint32_t)RD4(CPU+0x{o:x});")
        for o in sorted(self.flags): L.append(f"  uint8_t fl_{o:x} = CPU[0x{o:x}];")
        for o in sorted(self.uniq): L.append(f"  uint64_t u_{o:x} = 0;")
        for o, sz in sorted(self.ubuf.items()): L.append(f"  uint8_t ub_{o:x}[{max(sz, 16)}] = {{0}};")
        if self.lps:   # this function catches exceptions: register a frame the unwinder can land in
            cases = " ".join(f"case 0x{lp:x}: goto L_{lp:x}_0;" for lp in self.lps)
            L.append("  TLFrame fr; fr.cfa = (uint32_t)RD4(CPU+0x10) + 4; fr.prev = tl_eh_top;")
            L.append(f"  if (setjmp(fr.jb)) {{ {self.reload()} tl_eh_top = &fr; switch (tl_eh_lp) {{ {cases} }} rt_unsupported(tl_eh_lp, \"landing pad\"); }}")
            L.append("  tl_eh_top = &fr;")
        for i in f["ins"]:
            L.append(f"  /* {i['addr']:08x}: {i['asm']} */")
            n = len(i["ops"])
            for k, (m, o, a) in enumerate(i["ops"]):
                lab = f"L_{i['addr']:x}_{k}"
                pre = f"{lab}: " if lab in self.targets else ""
                L.append(f"  {pre}{self.op(m, o, a, i, k)}")
            lab = f"L_{i['addr']:x}_{n}"
            if lab in self.targets: L.append(f"  {lab}: ;")
        # falling off the end of a function = jump to whatever follows it
        last = f["ins"][-1]
        L.append(f"  {self.leave('rt_call(0x%x)' % (last['addr'] + last['len']))}")
        L.append("}")
        return "\n".join(L)

def translate(funcs):
    known = {f["entry"] for f in funcs}
    bodies, stats = [], collections.Counter()
    for f in funcs:
        try:
            bodies.append(Emitter2(f, known).emit()); stats["v2"] += 1
        except Unsupported as e:
            bodies.append(v1.Emitter(f, known).emit()); stats["v1 fallback"] += 1; stats[f"why: {e}"] += 1
    return bodies, stats

RUNTIME_DECL = "\n".join([
    "#include <setjmp.h>",
    "typedef struct TLFrame { jmp_buf jb; uint32_t cfa; struct TLFrame *prev; } TLFrame;",
    "extern TLFrame *tl_eh_top; extern uint32_t tl_eh_lp;",
    "extern uint8_t *MEM;", "extern uint8_t CPU[0x10000];",
    "void rt_call(uint32_t target);", "void rt_jump(uint32_t target);",
    "void rt_unsupported(uint32_t at, const char *what);"])

def write_units(funcs, outdir, per_unit=150):
    import os
    os.makedirs(outdir, exist_ok=True)
    bodies, stats = translate(funcs)
    decls = "\n".join(f"void f_{f['entry']:x}(void);" for f in funcs)
    open(f"{outdir}/decls.h", "w").write("#pragma once\n" + decls + "\n")
    open(f"{outdir}/rt.h", "w").write("#pragma once\n" + v1.HEADER.split("extern uint8_t *MEM;")[0] + RUNTIME_DECL + "\n" +
                                      v1.HEADER.split("void rt_unsupported(uint32_t at, const char *what);")[1])
    n = 0
    for i in range(0, len(bodies), per_unit):
        open(f"{outdir}/unit{n:04d}.c", "w").write('#include "rt.h"\n#include "decls.h"\n' + "\n".join(bodies[i:i + per_unit]) + "\n")
        n += 1
    # dispatch table for rt_call / rt_jump
    with open(f"{outdir}/dispatch.c", "w") as d:
        d.write('#include <stdint.h>\n#include <stddef.h>\n#include "decls.h"\n')
        d.write("typedef struct { uint32_t addr; void (*fn)(void); } TLFunc;\n")
        d.write("const TLFunc tl_funcs[] = {\n")
        for f in sorted(funcs, key=lambda f: f["entry"]): d.write(f"  {{0x{f['entry']:x}, f_{f['entry']:x}}},\n")
        d.write("};\nconst size_t tl_nfuncs = sizeof tl_funcs / sizeof tl_funcs[0];\n")
    return n, stats

if __name__ == "__main__":
    funcs, regs = parse(sys.argv[1])
    n, stats = write_units(funcs, sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 150)
    print(f"{len(funcs)} functions -> {n} units in {sys.argv[2]}")
    for k, v in stats.most_common(12): print(f"  {k}: {v}")
