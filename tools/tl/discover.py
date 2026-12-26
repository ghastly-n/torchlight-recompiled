# Finds code addresses that must become recompiled functions but are not yet: anything the game can
# reach that Ghidra's analysis did not make a function entry. Sources:
#   * control flow that leaves an exported function (calls, branches, falling off its end)
#   * what the dyld-style linker found: stubs bound to real code, pointers bound to code, static
#     initializers, exported symbols
#   * the cases of switch tables (switch_tables below), which are normally part of their function already
#   * code addresses the executable takes as constants (callbacks): immediates and data words that
#     point at a "push %ebp" in __text
#   * symbols defined in code sections
#   * pointers into code that the loader slides (vtables, function tables) in the libraries
import re, struct, subprocess, os, pickle
from .modules import MODULES, CODE_SECTIONS

def code_ranges(mods):
    """{module: [(lo, hi)]} of code sections, and the list of import-stub ranges (never translated)"""
    rng, stubs = {}, []
    for m in mods:
        rng[m.name] = [(s["addr"] + m.slide, s["addr"] + s["size"] + m.slide) for s in m.secs if s["name"] in CODE_SECTIONS]
        stubs += [(s["addr"] + m.slide, s["addr"] + s["size"] + m.slide) for s in m.secs if s["type"] == 8]
    return rng, stubs

def link_candidates(imports_c):
    src = open(imports_c).read()
    sec = lambda name, end: src.split(name)[1].split(end)[0]
    lst = re.findall(r'\{0x([0-9a-f]+), 0x([0-9a-f]+)\}', sec('tl_localstubs[]', 'tl_nlocalstubs'))
    cand = set(int(t, 16) for a, t in lst)
    cand |= set(int(v) & 0xffffffff for a, i, v, pc in re.findall(r'\{0x([0-9a-f]+), (-?\d+), (-?\d+), (\d)\}', sec('tl_ptrfix[]', 'tl_nptrfix')) if i == '-1')
    cand |= set(int(x, 16) for x in re.findall(r'  0x([0-9a-f]+),\n', sec('tl_initfuncs[]', 'tl_ninitfuncs')))
    cand |= set(int(a, 16) for a in re.findall(r'", 0x([0-9a-f]+)\}', sec('tl_modexports[]', 'tl_nmodexports')))
    return cand

def _disasm(objdump, path):
    txt = subprocess.run(objdump + ["-d", "--no-show-raw-insn", path], capture_output=True, text=True).stdout
    ins = []
    for l in txt.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$", l)
        if m: ins.append((int(m.group(1), 16), m.group(2), m.group(3)))
    return ins, txt

def switch_tables(m, ins, rd32):
    """{address of the jump: (address of the table, its length, [case targets])} for the switch tables of a module, at run-time addresses.
    The compiler used these shapes:
      A  leal X(%ebx), %r; ... ; jmpl *%r                   entries relative to the table, which follows the jump
      B  movl D(%ebx,%i,4), %r; addl %ebx, %r; jmpl *%r     entries relative to the PIC base
      C  jmpl *T(,%i,4)                                     absolute table of absolute addresses
      D  as B, with the table's address worked out at the top of the function and kept in a stack slot
      E  as B, with the table's address made by leal X(%base), %r just before
    Tables sit in the middle of the code, so a straight disassembly loses its place after them; B is also
    looked for in the bytes in front of the jump."""
    out = {}
    pic = {}                                   # register -> PIC base, from "calll next; popl %reg"
    slots = {}                                 # stack slot -> table address, within the current function
    regs = ("eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi")
    num = r"(-?0x[0-9a-f]+|-?\d+)?"
    val = lambda t: int(t, 0) if t else 0
    byte = lambda a: rd32(m.slide + a - 3) >> 24
    def entries(table, base, lim, a):
        tg = []; top = None
        for i in range(lim):
            at = table + 4 * i
            if top is not None and at >= top: break          # the table ends where the nearest case begins
            e = rd32(m.slide + at)
            if e is None: break
            t = (base + e) & 0xffffffff
            if not (a - 0x40000 < t < a + 0x40000): break
            if t > table and (top is None or t < top): top = t
            tg.append(t)
        return tg
    for k, (a, op, arg) in enumerate(ins):
        if op == "popl" and k and ins[k - 1][1] == "calll" and ins[k - 1][2].startswith(f"0x{a:x}"):
            pic[arg.strip()] = a
        if op == "pushl" and arg.strip() == "%ebp": slots = {}
        if op == "movl":                       # leal X(%base), %q ... movl %q, slot
            mm = re.match(r"(%e\w\w), (-0x[0-9a-f]+\(%ebp\)|-\d+\(%ebp\))$", arg)
            if mm:
                slots.pop(mm.group(2), None)
                for b, op2, arg2 in reversed(ins[max(0, k - 14):k]):
                    if not arg2.endswith(", " + mm.group(1)): continue
                    m2 = re.match(num + r"\((%e\w\w)\), ", arg2)
                    if op2 == "leal" and m2 and m2.group(2) in pic: slots[mm.group(2)] = pic[m2.group(2)] + val(m2.group(1))
                    break
        if op != "jmpl" or not arg.startswith("*"): continue
        if k and ins[k - 1][1] in ("leave", "popl"): continue      # a call made as the function's last act
        N = None
        for b, op2, arg2 in reversed(ins[max(0, k - 14):k]):
            mm = re.match(r"\$(0x[0-9a-f]+|\d+), ", arg2)
            if op2 in ("cmpl", "cmpb") and mm and N is None: N = int(mm.group(1), 0) + 1
        lim = N if N and N < 4096 else 1024
        tg = []
        mc = re.match(r"\*(0x[0-9a-f]+)\(,%e\w\w,4\)", arg)
        table = None
        if mc: table = int(mc.group(1), 16); tg = entries(table, 0, lim, a)                         # C
        elif arg.startswith("*%e"):
            reg = arg[1:].split()[0]
            before = list(reversed(ins[max(0, k - 14):k]))
            table = base = X = None
            for j, (b, op2, arg2) in enumerate(before):
                mm = re.match(num + r"\(%ebx\), %e", arg2)
                if op2 == "leal" and mm and X is None: X = val(mm.group(1))
                mm = re.match(num + r"\((%e\w\w)(?:,(%e\w\w)(?:,(\d))?)?\), " + re.escape(reg) + "$", arg2)
                if op2 == "movl" and mm and table is None and mm.group(3):
                    adds = [x[2].split(",")[0] for x in before[:j] if x[1] == "addl" and x[2].endswith(", " + reg)]
                    if not adds or adds[0] not in pic: continue
                    base = pic[adds[0]]
                    for r in (mm.group(2), mm.group(3)):
                        if r in pic and pic[r] == base and (mm.group(4) == "4" and r == mm.group(2)): table = base + val(mm.group(1)); break      # B
                        for b3, op3, arg3 in before[j + 1:]:
                            if not arg3.endswith(", " + r): continue
                            m3 = re.match(num + r"\((%e\w\w)\), ", arg3)
                            if op3 == "leal" and m3 and m3.group(2) in pic: table = pic[m3.group(2)] + val(m3.group(1)) + val(mm.group(1))        # E
                            elif op3 == "movl" and m3 and arg3.split(", ")[0] in slots: table = slots[arg3.split(", ")[0]] + val(mm.group(1))    # D
                            break
                        if table is not None: break
            # B again, from the bytes: 8b 84 <4*index+base> disp32, 01 /r, ff e0+r
            if table is None and reg[1:] in regs and rd32(m.slide + a - 9) is not None:
                r = regs.index(reg[1:]); add = byte(a - 1); src = regs[(add >> 3) & 7]
                if byte(a - 2) == 0x01 and add & 0xc7 == 0xc0 | r and byte(a - 9) == 0x8b and byte(a - 8) == 0x84 | r << 3 \
                   and byte(a - 7) & 0xc7 == 0x80 | regs.index(src) and "%" + src in pic:
                    base = pic["%" + src]; table = (base + rd32(m.slide + a - 6)) & 0xffffffff
                    N = None; lim = 1024
            if table is not None: tg = entries(table, base, lim, a)
            elif X is not None:                                                     # A
                jend = a + 2 if arg.count("%") == 1 else a + 3
                table = (jend + 3) & ~3
                tg = entries(table, table - X, lim, a)
        if tg: out[m.slide + a] = (m.slide + table, len(tg), sorted(set(m.slide + t for t in tg)))
    return out

def switch_map(mods, objdump, path):
    """the switch tables of every module; kept in a file, for regen.py to pass on to TLSwitches.java"""
    if os.path.exists(path): return pickle.load(open(path, "rb"))
    img = {}
    for m in mods:
        for va, buf in m.image(): img[va] = buf
    out = {}
    for m in mods: out[m.name] = switch_tables(m, _disasm(objdump, m.path)[0], _reader(img))
    pickle.dump(out, open(path, "wb"))
    return out

def _reader(img):
    def rd32(a):
        for base, blob in img.items():
            if base <= a and a + 4 <= base + len(blob): return struct.unpack_from("<I", blob, a - base)[0]
        return None
    return rd32

def static_candidates(mods, objdump, switches, cache):
    """switch-table targets of every module and callback constants of the executable; these depend only
    on the binaries, so they are worked out once"""
    if os.path.exists(cache): return pickle.load(open(cache, "rb"))
    img = {}
    for m in mods:
        for va, buf in m.image(): img[va] = buf
    def rd32(a):
        for base, blob in img.items():
            if base <= a and a + 4 <= base + len(blob): return struct.unpack_from("<I", blob, a - base)[0]
        return None
    out = set()
    for m in mods:
        ins, txt = _disasm(objdump, m.path)
        for _, _, tg in switches[m.name].values(): out.update(tg)
        # every symbol the image defines in a code section (local ones too; with nop padding in front of
        # them they are often not where Ghidra put the function start)
        code = [(x["addr"] + m.slide, x["addr"] + x["size"] + m.slide) for x in m.secs if x["name"] in CODE_SECTIONS]
        for i in range(m.nsyms):
            nm, lib, ty, va = m.sym(i)
            if not ty & 0xe0 and (ty & 0x0e) == 0x0e and any(lo <= va + m.slide < hi for lo, hi in code): out.add(va + m.slide)
        # pointers the loader slides (vtables, function pointer tables, local non-lazy pointers)
        code = [(x["addr"] + m.slide, x["addr"] + x["size"] + m.slide) for x in m.secs if x["name"] in CODE_SECTIONS]
        for site in m.pointer_sites():
            v = rd32(site + m.slide)
            if v is not None and any(lo <= v < hi for lo, hi in code): out.add(v)
        if m.slide == 0 and m.filetype == 2:     # the executable: callbacks taken as constants
            text = [s for s in m.secs if s["name"] == "__text"][0]
            lo, hi = text["addr"], text["addr"] + text["size"]
            cand = set(int(v, 16) for v in re.findall(r"\$0x([0-9a-f]{5,8})", txt))
            for s in m.secs:
                if (s["name"] in ("__data", "__const", "__cfstring") or s["type"] in (6, 7)) and s["type"] != 1 and s["size"] and s["off"]:
                    d = m.d[m.base + s["off"]: m.base + s["off"] + s["size"]]
                    for k in range(0, len(d) - 3, 4): cand.add(struct.unpack_from("<I", d, k)[0])
            out |= set(a for a in cand if lo <= a < hi and m.d[m.base + text["off"] + (a - lo)] == 0x55)
    pickle.dump(out, open(cache, "wb"))
    return out

def missing(best, mods, imports_c, static, tried):
    """{module: sorted addresses} that are reachable code but not yet function entries"""
    rng, stubs = code_ranges(mods)
    known = set(best)
    cand = set(static) | link_candidates(imports_c)
    for r in best.values():
        cand.update(r.outs)
        if r.fall is not None: cand.add(r.fall)
    per = {}
    for n, R in rng.items():
        miss = sorted(a for a in cand if a not in known and a not in tried and any(lo <= a < hi for lo, hi in R)
                      and not any(lo <= a < hi for lo, hi in stubs))
        if miss: per[n] = miss
    return per
