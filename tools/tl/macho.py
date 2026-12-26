#!/usr/bin/env python3
"""Links several recompiled Mach-O modules into one 32-bit memory image, like dyld at load time.

  macho.py out_dir  Name=path@slidehex [Name=path@slidehex ...]   (libraries first, executable last)

For each module: loads segments at vmaddr+slide, applies local relocations (rebasing) and slides
local non-lazy pointers. Every import whose library is one of the loaded modules is bound to that
module's real exported symbol; the rest go to the bridge (function) or a data block. Writes:
  image.bin   segments of all modules, ready to copy into the 32-bit space
  imports.c   import table (+resolved address), stubs, pointer fixups, local stubs, initializers
"""
import struct, sys, re, os

DATA_C = {"___stderrp", "___stdoutp", "___stdinp", "_environ", "__DefaultRuneLocale", "___stack_chk_guard",
          "_NXArgc", "_NXArgv", "___progname", "__mh_execute_header", "_NSApp", "_kCFAllocatorDefault",
          "_errno", "_mach_init_routine", "__cthread_init_routine"}
def is_data(n):
    if n in DATA_C or n.startswith((".objc_class_name_", "__ZTV", "__ZTI", "__ZTS", "__ZTT", "__ZGV")): return True
    if re.match(r"^_k[A-Z]", n): return True
    if n.startswith("__ZN") and n.endswith("E") and not n.startswith("__ZNK"): return True
    return False

class Module:
    def __init__(self, name, path, slide):
        self.name, self.slide, self.path, d = name, slide, path, open(path, "rb").read()
        self.d = d
        off = 0
        if d[:4] == b"\xca\xfe\xba\xbe":                       # universal binary: take i386
            for i in range(struct.unpack(">I", d[4:8])[0]):
                ct, cs, o, sz, al = struct.unpack(">5I", d[8 + i * 20:28 + i * 20])
                if ct == 7: off = o
        self.base = off
        self.filetype = struct.unpack("<I", d[off + 12:off + 16])[0]
        ncmds = struct.unpack("<I", d[off + 16:off + 20])[0]
        p = off + 28
        self.segs, self.secs, self.libs = [], [], []
        while ncmds:
            cmd, cs = struct.unpack("<2I", d[p:p + 8])
            if cmd == 1:
                sn = d[p + 8:p + 24].rstrip(b"\0").decode()
                va, vs, fo, fs = struct.unpack("<4I", d[p + 24:p + 40])
                self.segs.append((sn, va, vs, fo, fs))
                for s in range(struct.unpack("<I", d[p + 48:p + 52])[0]):
                    q = p + 56 + s * 68
                    a, sz, o2, al, ro, nr, fl, r1, r2 = struct.unpack("<9I", d[q + 32:q + 68])
                    self.secs.append(dict(name=d[q:q + 16].rstrip(b"\0").decode(), addr=a, size=sz, off=o2,
                                          type=fl & 0xff, r1=r1, r2=r2))
            elif cmd == 2: self.symoff, self.nsyms, self.stroff, _ = struct.unpack("<4I", d[p + 8:p + 24])
            elif cmd == 0xb:
                v = struct.unpack("<18I", d[p + 8:p + 80])
                self.indoff, self.nind, self.extoff, self.next, self.locoff, self.nloc = v[12], v[13], v[14], v[15], v[16], v[17]
            elif cmd in (0xc, 0x80000018):
                no = struct.unpack("<I", d[p + 8:p + 12])[0]
                self.libs.append(d[p + no:p + cs].split(b"\0")[0].decode().split("/")[-1])
            p += cs; ncmds -= 1
        self.exports = {}; self.weak = {}
        for i in range(self.nsyms):
            name, lib, ty, va = self.sym(i)
            if not ty & 0xe0 and (ty & 0x0f) == 0x0f and self.desc(i) & 0x80: self.weak[name] = va + slide
            if not ty & 0xe0 and (ty & 0x0e) == 0x0e and ty & 1: self.exports[name] = va + slide

    def sym(self, i):
        d, b = self.d, self.base
        sx, ty, se, de, va = struct.unpack("<IBBhI", d[b + self.symoff + i * 12:b + self.symoff + i * 12 + 12])
        name = d[b + self.stroff + sx:b + self.stroff + sx + 300].split(b"\0")[0].decode("latin1")
        o = (de >> 8) & 0xff
        lib = self.libs[o - 1] if 0 < o <= len(self.libs) else ("@exe" if o == 0xff else "@any" if o == 0xfe else "?")
        return name, lib, ty, va
    def desc(self, i):
        return struct.unpack("<h", self.d[self.base + self.symoff + i * 12 + 6:][:2])[0] & 0xffff

    def ind(self, k): return struct.unpack("<I", self.d[self.base + self.indoff + 4 * k:][:4])[0]

    def pointer_sites(self):
        """addresses (unslid) of words that hold pointers into this image: local relocations and
        local non-lazy pointers, the ones the loader slides"""
        sites = set()
        for k in range(self.nloc):
            a, info = struct.unpack("<II", self.d[self.base + self.locoff + 8 * k:][:8])
            if a & 0x80000000:
                if (a >> 24) & 0xf == 0: sites.add(a & 0xffffff)
            elif (info >> 28) & 0xf == 0 and (info >> 25) & 3 == 2: sites.add(a)
        for s in self.secs:
            if s["type"] in (6, 7):
                for k in range(s["size"] // 4):
                    if self.ind(s["r1"] + k) & 0x80000000: sites.add(s["addr"] + 4 * k)
        return sites

    def image(self):
        """Segment bytes (slid), with local relocations and local non-lazy pointers applied."""
        mem = {}
        for sn, va, vs, fo, fs in self.segs:
            if fs and sn != "__LINKEDIT": mem[va] = bytearray(self.d[self.base + fo:self.base + fo + fs])
        def patch(addr, delta):
            for va, buf in mem.items():
                if va <= addr < va + len(buf) - 3:
                    o = addr - va; v = struct.unpack("<I", buf[o:o + 4])[0]
                    buf[o:o + 4] = struct.pack("<I", (v + delta) & 0xffffffff); return True
            return False
        done = set()
        if self.slide:
            for k in range(self.nloc):
                a, info = struct.unpack("<II", self.d[self.base + self.locoff + 8 * k:][:8])
                if a & 0x80000000:
                    typ, addr = (a >> 24) & 0xf, a & 0xffffff
                    if typ == 0: patch(addr, self.slide); done.add(addr)
                else:
                    if (info >> 28) & 0xf == 0 and (info >> 25) & 3 == 2: patch(a, self.slide); done.add(a)
            for s in self.secs:
                if s["type"] in (6, 7):
                    for k in range(s["size"] // 4):
                        if self.ind(s["r1"] + k) & 0x80000000 and s["addr"] + 4 * k not in done:
                            patch(s["addr"] + 4 * k, self.slide)
        return [(va + self.slide, bytes(buf)) for va, buf in mem.items()]

def link(outdir, mods):
    byname = {m.name: m for m in mods}
    imports, index = [], {}
    stubs, localstubs, ptrfix, inits = [], [], [], []
    stats = {}
    canon = {}   # weak definitions coalesce like dyld: the executable first, then images in load order
    for mm in [mods[-1]] + mods[:-1]:
        for n_, a_ in mm.weak.items(): canon.setdefault(n_, a_)
    stats["weak symbols coalesced"] = len(canon)
    def imp(m, i):
        name, lib, ty, va = m.sym(i)
        if (ty & 0x0e) == 0x0e:
            if (ty & 1) and name in canon: return ("local", canon[name])
            return ("local", va + m.slide)
        if name in canon:
            stats["bound to modules"] = stats.get("bound to modules", 0) + 1
            return ("local", canon[name])
        target = byname.get(lib)
        if lib == "@exe": target = mods[-1]
        if lib in ("@any", "?") and not target:
            target = next((mm for mm in mods if name in mm.exports and mm is not m), None)
        if target and name in target.exports:
            stats["bound to modules"] = stats.get("bound to modules", 0) + 1
            return ("local", target.exports[name])
        key = name
        if key not in index:
            index[key] = len(imports); imports.append((name, lib, is_data(name)))
        return index[key]
    for m in mods:
        for s in m.secs:
            if s["type"] == 8:
                for k in range(s["size"] // s["r2"]):
                    ii = m.ind(s["r1"] + k)
                    if ii & 0xC0000000: continue
                    r, a = imp(m, ii), s["addr"] + k * s["r2"] + m.slide
                    (localstubs.append((a, r[1])) if isinstance(r, tuple) else stubs.append((a, r)))
            elif s["type"] in (6, 7):
                for k in range(s["size"] // 4):
                    ii = m.ind(s["r1"] + k)
                    if ii & 0xC0000000: continue
                    r, a = imp(m, ii), s["addr"] + 4 * k + m.slide
                    ptrfix.append((a, -1, r[1], 0) if isinstance(r, tuple) else (a, r, 0, 0))
            elif s["type"] == 9:
                inits += [v + m.slide for v in struct.unpack(f"<{s['size'] // 4}I", m.d[m.base + s["off"]:][:s["size"]])]
        img = dict(m.image())
        def word(addr):
            for va, buf in img.items():
                if va <= addr < va + len(buf) - 3: return struct.unpack("<i", buf[addr - va:addr - va + 4])[0]
            return 0
        for k in range(m.next):
            ra, info = struct.unpack("<iI", m.d[m.base + m.extoff + 8 * k:][:8])
            if ra < 0: continue
            symnum, pcrel, length, ext = info & 0xffffff, (info >> 24) & 1, (info >> 25) & 3, (info >> 27) & 1
            if not ext or length != 2: continue
            r, a = imp(m, symnum), ra + m.slide
            ptrfix.append((a, -1, word(a) + r[1], pcrel) if isinstance(r, tuple) else (a, r, word(a), pcrel))
    os.makedirs(outdir, exist_ok=True)
    with open(f"{outdir}/image.bin", "wb") as f:
        for m in mods:
            for va, buf in m.image(): f.write(struct.pack("<II", va, len(buf)) + buf)
    stubs.sort(); localstubs.sort()
    with open(f"{outdir}/imports.c", "w") as f:
        f.write('#include <stdint.h>\n#include <stddef.h>\n#include "imports.h"\n')
        f.write("const TLImport tl_imports[] = {\n" + "".join(f'  {{"{n}", "{l}", {int(dd)}}},\n' for n, l, dd in imports) + "};\n")
        f.write("const size_t tl_nimports = sizeof tl_imports / sizeof tl_imports[0];\n")
        f.write("const TLStub tl_stubs[] = {\n" + "".join(f"  {{0x{a:x}, {i}}},\n" for a, i in stubs) + "};\n")
        f.write("const size_t tl_nstubs = sizeof tl_stubs / sizeof tl_stubs[0];\n")
        f.write("const TLPtrFix tl_ptrfix[] = {\n" + "".join(f"  {{0x{a:x}, {i}, {ad}, {pc}}},\n" for a, i, ad, pc in ptrfix) + "};\n")
        f.write("const size_t tl_nptrfix = sizeof tl_ptrfix / sizeof tl_ptrfix[0];\n")
        f.write("const TLStub tl_localstubs[] = {\n" + "".join(f"  {{0x{a:x}, 0x{t:x}}},\n" for a, t in localstubs) + "};\n")
        f.write("const size_t tl_nlocalstubs = sizeof tl_localstubs / sizeof tl_localstubs[0];\n")
        f.write("const uint32_t tl_initfuncs[] = {\n" + "".join(f"  0x{a:x},\n" for a in inits) + "  0};\n")
        f.write(f"const size_t tl_ninitfuncs = {len(inits)};\n")
        rows = [(m.name, n, a) for m in mods if m.filetype == 8 for n, a in sorted(m.exports.items())]
        f.write("const TLModExport tl_modexports[] = {\n" + "".join(f'  {{"{mn}", "{n}", 0x{a:x}}},\n' for mn, n, a in rows) + "};\n")
        f.write("const size_t tl_nmodexports = sizeof tl_modexports / sizeof tl_modexports[0];\n")
    nd = sum(1 for x in imports if x[2])
    print(f"modules: {', '.join(f'{m.name}@0x{m.slide:x}' for m in mods)}")
    print(f"bridge imports left: {len(imports)} ({nd} data, {len(imports) - nd} functions); "
          f"references bound to modules: {stats.get('bound to modules', 0)}")
    print(f"stubs: {len(stubs)} to bridge, {len(localstubs)} to real code; pointer fixups: {len(ptrfix)}; initializers: {len(inits)}")
    return imports

if __name__ == "__main__":
    mods = []
    for spec in sys.argv[2:]:
        name, rest = spec.split("=", 1); path, slide = rest.split("@")
        mods.append(Module(name, path, int(slide, 16)))
    imports = link(sys.argv[1], mods)
    open(f"{sys.argv[1]}/bridge_imports.txt", "w").write("\n".join(f"{l}\t{n}" for n, l, dd in imports) + "\n")
