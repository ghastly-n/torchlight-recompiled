#!/usr/bin/env python3
"""Regenerates the recompiled part of the Torchlight build kit from your own copy of the game.

  regen.py --app /path/to/TorchlightMac.app --kit /path/to/kit [--work DIR] [--ghidra DIR] [--jobs N]

Steps (each one is skipped when its output is already in the work folder, so an interrupted run
picks up where it stopped):
  1 extract   copy the 16 Mach-O images out of the app and keep their i386 slices
  2 analyze   Ghidra auto-analysis of each image at its run-time base, plus functions in every gap
              of __text; export the P-code of every function
  3 link      lay the images out like dyld would: image.bin and the import / fix-up tables
  4 discover  rounds of: find reachable code that is not a function entry yet, create functions
              there, export them; then exception-handling functions (with their landing pads), and
              re-export of functions whose earlier export stopped short; until nothing new turns up
  5 translate P-code -> C, one folder of units per image
  6 tables    dispatch table, import table, unwind table, entry point, image.bin into the kit
"""
import argparse, concurrent.futures as cf, hashlib, os, shutil, struct, subprocess, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from tl.modules import MODULES, GAPS, PAK_SHA256
from tl import macho, discover, pcodeidx, translate, eh_parse

def log(*a):
    print(time.strftime("[%H:%M:%S]"), *a, flush=True)

def thin_i386(data):
    if data[:4] != b"\xca\xfe\xba\xbe": return data
    for i in range(struct.unpack(">I", data[4:8])[0]):
        ct, cs, off, sz, al = struct.unpack(">5I", data[8 + 20 * i:28 + 20 * i])
        if ct == 7: return data[off:off + sz]
    raise SystemExit("no i386 slice in a universal binary")

class Ghidra:
    def __init__(self, home, work, maxmem):
        self.headless = os.path.join(home, "support", "analyzeHeadless")
        if not os.path.exists(self.headless): raise SystemExit(f"Ghidra not found at {home} (no support/analyzeHeadless)")
        self.work, self.maxmem = work, maxmem
    def run(self, name, args, logname):
        proj = f"{self.work}/ghidra/{name}"; os.makedirs(proj, exist_ok=True)
        env = dict(os.environ, GHIDRA_HEADLESS_MAXMEM=self.maxmem)
        cmd = [self.headless, proj, "P"] + args + ["-scriptPath", f"{HERE}/ghidra_scripts"]
        with open(f"{self.work}/logs/{logname}.log", "w") as lf:
            r = subprocess.run(cmd, stdout=lf, stderr=subprocess.STDOUT, env=env)
        out = open(f"{self.work}/logs/{logname}.log", errors="replace").read()
        if r.returncode != 0 or "ERROR REPORT SCRIPT ERROR" in out or "Script Error" in out:
            raise SystemExit(f"Ghidra failed for {name}; see {self.work}/logs/{logname}.log")
        return [l.split("TL: ", 1)[1].strip() for l in out.splitlines() if "TL: " in l]

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--app", required=True, help="TorchlightMac.app from the Steam Mac version")
    ap.add_argument("--kit", required=True, help="the build kit folder (has build.sh and src/bridge)")
    ap.add_argument("--work", default=None, help="scratch folder (default: <kit>/regen_work), needs ~3 GB")
    ap.add_argument("--ghidra", default=os.environ.get("GHIDRA_HOME"), help="Ghidra install folder (or set GHIDRA_HOME)")
    ap.add_argument("--jobs", type=int, default=2, help="Ghidra instances at once (each needs up to --maxmem)")
    ap.add_argument("--maxmem", default="3G", help="Java heap for each Ghidra instance")
    ap.add_argument("--objdump", default=None, help="LLVM objdump (default: llvm-objdump, else objdump if it is LLVM's)")
    ap.add_argument("--any-build", action="store_true", help="carry on even if the game files differ from the known build")
    a = ap.parse_args()
    kit = os.path.abspath(a.kit); app = os.path.abspath(a.app)
    work = os.path.abspath(a.work or f"{kit}/regen_work")
    if not os.path.isdir(f"{kit}/src/bridge"): raise SystemExit(f"{kit} is not the build kit (no src/bridge)")
    if not a.ghidra: raise SystemExit("say where Ghidra is: --ghidra DIR or GHIDRA_HOME")
    for d in ("bin", "pcode", "logs", "link", "lists"): os.makedirs(f"{work}/{d}", exist_ok=True)
    objdump = find_objdump(a.objdump)
    gh = Ghidra(os.path.abspath(a.ghidra), work, a.maxmem)
    t0 = time.time()

    # 1 extract ------------------------------------------------------------------------------------
    contents = app if os.path.basename(app) == "Contents" else os.path.join(app, "Contents")
    bad = []
    for name, rel, base, sha in MODULES:
        dst = f"{work}/bin/{name}"
        if not os.path.exists(dst):
            src = os.path.join(contents, rel)
            if not os.path.exists(src): raise SystemExit(f"missing in the app: {rel}")
            open(dst, "wb").write(thin_i386(open(src, "rb").read()))
        if hashlib.sha256(open(dst, "rb").read()).hexdigest() != sha: bad.append(name)
    if bad:
        msg = "these files differ from the Steam build the bridge was written for: " + ", ".join(bad)
        if not a.any_build: raise SystemExit(msg + "\n(--any-build to try anyway; expect problems)")
        log("warning:", msg)
    pak = os.path.join(contents, "Resources", "Pak.zip"); h = hashlib.sha256()
    if os.path.exists(pak):
        with open(pak, "rb") as f:
            while chunk := f.read(1 << 22): h.update(chunk)
    full = not bad and h.hexdigest() == PAK_SHA256
    if not full: log("note: this isn't the unchanged full version from Steam, so the game will run as the demo")
    log("1/6 extract: 16 images ready")
    mods = [macho.Module(n, f"{work}/bin/{n}", b) for n, _, b, _ in MODULES]

    # the switch tables: found here, not by Ghidra, whose own way needs its native decompiler (there is none for
    # Linux on ARM, for example); TLSwitches.java tells Ghidra about them before its analysis
    switches = discover.switch_map(mods, objdump, f"{work}/lists/switches.pkl")
    for n, tab in switches.items():
        open(f"{work}/lists/{n}.switches", "w").write("".join(f"{a:x} {t0:x} {n4:x} " + " ".join(f"{t:x}" for t in tg) + "\n" for a, (t0, n4, tg) in sorted(tab.items())))
    log(f"1/6 extract: {sum(map(len, switches.values()))} switch tables found")

    # 2 analyze ------------------------------------------------------------------------------------
    def analyze(name, base):
        stamp = f"{work}/pcode/{name}.r0.pcode"
        if os.path.exists(stamp): return
        pre = (["-preScript", "TLRebase.java", f"{base:x}"] if base else []) + ["-preScript", "TLSwitches.java", f"{work}/lists/{name}.switches"]
        mode = GAPS.get(name, "saved")
        fill = ["-postScript", "TLFillGaps.java", f"{work}/lists/{name}.gaps"] if mode == "saved" else []
        t = time.time()
        gh.run(name, ["-import", f"{work}/bin/{name}", "-overwrite"] + pre + fill +
               ["-postScript", "TLExportPcode.java", stamp + ".tmp", "ALL"], f"analyze_{name}")
        if mode == "separate":
            gh.run(name, ["-process", name, "-noanalysis", "-readOnly", "-postScript", "TLFillGaps.java", f"{work}/lists/{name}.gaps",
                          "-postScript", "TLExportPcode.java", f"{work}/pcode/{name}.gaps.pcode", "@@" + f"{work}/lists/{name}.gaps"], f"gaps_{name}")
        os.rename(stamp + ".tmp", stamp)
        log(f"  analyzed {name} in {time.time() - t:.0f}s")
    todo = [(n, b) for n, _, b, _ in sorted(MODULES, key=lambda m: -os.path.getsize(f"{work}/bin/{m[0]}"))]
    if any(not os.path.exists(f"{work}/pcode/{n}.r0.pcode") for n, b in todo):
        log("2/6 analyze: Ghidra auto-analysis of 16 images (the game executable alone takes 10-20 minutes)")
    parallel(analyze, todo, a.jobs)
    log("2/6 analyze: done")

    # 3 link ---------------------------------------------------------------------------------------
    if not os.path.exists(f"{work}/link/imports.c"):
        macho.link(f"{work}/link", mods)
    log("3/6 link: image.bin and import tables")

    # 4 discover -----------------------------------------------------------------------------------
    static = discover.static_candidates(mods, objdump, switches, f"{work}/link/static_candidates.pkl")
    tried = load_set(f"{work}/lists/tried.txt"); refixed = load_set(f"{work}/lists/refixed.txt")
    refixed_fde = load_set(f"{work}/lists/refixed_fde.txt")
    fde_range = {}                       # function start -> end, from the unwind tables
    for m in mods:
        for f in eh_parse.fdes(m, eh_parse.Img(m)): fde_range.setdefault(f["pc0"], f["pc1"])
    eh_done = os.path.exists(f"{work}/lists/eh.done")
    byname = {m.name: m for m in mods}
    rnd = 1 + max([int(f.split(".r")[1].split(".")[0]) for f in os.listdir(f"{work}/pcode") if ".r" in f and f.endswith(".pcode") and f.split(".r")[1].split(".")[0].isdigit()] + [0])
    while True:
        best = choose_best(work)
        miss = discover.missing(best, mods, f"{work}/link/imports.c", static, tried)
        total = sum(len(v) for v in miss.values())
        log(f"4/6 discover: {len(best)} functions so far; {total} reachable addresses still to make functions")
        if total:
            jobs = []
            for n, addrs in miss.items():
                lst = f"{work}/lists/{n}.r{rnd}"; open(lst, "w").write("".join(f"{x:x}\n" for x in addrs))
                jobs.append((n, ["-process", n, "-noanalysis", "-readOnly", "-postScript", "TLCreateFuncs.java", lst,
                                 "-postScript", "TLExportPcode.java", f"{work}/pcode/{n}.r{rnd}.pcode.tmp", "@@" + lst], f"r{rnd}_{n}"))
            run_jobs(gh, jobs, a.jobs, work)
            for addrs in miss.values(): tried.update(addrs)
            save_set(f"{work}/lists/tried.txt", tried); rnd += 1
            continue
        if not eh_done:
            jobs = []
            for m in mods:
                img = eh_parse.Img(m); rows = []
                for f in eh_parse.fdes(m, img):
                    lps = sorted(set(eh_parse.catches(img, f)))
                    if lps: rows.append(f"{f['pc0']:x} {f['pc1']:x} " + " ".join(f"{x:x}" for x in lps))
                if rows:
                    lst = f"{work}/lists/{m.name}.catch"; open(lst, "w").write("\n".join(rows) + "\n")
                    jobs.append((m.name, ["-process", m.name, "-noanalysis", "-readOnly", "-postScript", "TLExportEH.java", lst,
                                          f"{work}/pcode/{m.name}.eh.pcode.tmp"], f"eh_{m.name}"))
            log(f"4/6 discover: exporting exception-handling functions of {len(jobs)} images")
            run_jobs(gh, jobs, a.jobs, work)
            open(f"{work}/lists/eh.done", "w").write("ok\n"); eh_done = True
            continue
        # functions that run off their end into an address that is not a function: export them again,
        # on their own so functions created next to them do not cut them short; where the unwind
        # table gives the function's extent, by following its raw control flow over that range
        # (TLExportEH without landing pads), which also gets past Ghidra's mistakes about calls that
        # never return
        known = set(best)
        cut, cut_fde = {}, {}
        for e, r in best.items():
            if r.fall is None or r.fall in known or r.eh or r.n > 2500: continue
            if e in fde_range and e not in refixed_fde: cut_fde.setdefault(macho_module(e), []).append(e)
            elif e not in refixed and e not in fde_range: cut.setdefault(macho_module(e), []).append(e)
        if not cut and not cut_fde: break
        jobs = []
        for n, es in cut.items():
            lst = f"{work}/lists/{n}.r{rnd}"; open(lst, "w").write("".join(f"{x:x}\n" for x in sorted(es)))
            jobs.append((n, ["-process", n, "-noanalysis", "-readOnly", "-postScript", "TLCreateFuncs.java", lst,
                             "-postScript", "TLExportPcode.java", f"{work}/pcode/{n}.r{rnd}.pcode.tmp", "@@" + lst], f"r{rnd}_{n}_again"))
        for n, es in cut_fde.items():
            lst = f"{work}/lists/{n}.r{rnd}.fde"; open(lst, "w").write("".join(f"{x:x} {fde_range[x]:x}\n" for x in sorted(es)))
            jobs.append((n, ["-process", n, "-noanalysis", "-readOnly", "-postScript", "TLExportEH.java", lst,
                             f"{work}/pcode/{n}.r{rnd}.fde.pcode.tmp"], f"r{rnd}_{n}_fde"))
        log(f"4/6 discover: exporting {sum(len(v) for v in cut.values()) + sum(len(v) for v in cut_fde.values())} cut-short functions again")
        run_jobs(gh, jobs, a.jobs, work)
        for es in cut.values(): refixed.update(es)
        for es in cut_fde.values(): refixed_fde.update(es)
        save_set(f"{work}/lists/refixed.txt", refixed); save_set(f"{work}/lists/refixed_fde.txt", refixed_fde); rnd += 1
    log(f"4/6 discover: done, {len(best)} functions")

    # 5 translate ----------------------------------------------------------------------------------
    _, stubs = discover.code_ranges(mods)
    entries = sorted(e for e in best if not any(lo <= e < hi for lo, hi in stubs))
    known = set(entries)
    weak = translate.bridge_overrides(f"{kit}/src/bridge")
    shutil.rmtree(f"{kit}/src/weak", ignore_errors=True)    # small; rewritten in full
    names = {n for n, _, _, _ in MODULES}
    if os.path.isdir(f"{kit}/src/units"):                  # folders from another layout of the units
        for d in os.listdir(f"{kit}/src/units"):
            if d not in names: shutil.rmtree(f"{kit}/src/units/{d}", ignore_errors=True)
    per = {}
    for e in entries: per.setdefault(macho_module(e), []).append(best[e])
    log(f"5/6 translate: {len(entries)} functions to C ({len(weak)} of them also have native versions in the bridge)")
    with cf.ProcessPoolExecutor(max_workers=max(1, os.cpu_count() or 1)) as ex:
        futs = {ex.submit(translate.write_module, n, recs, known, weak, kit): n for n, recs in per.items()}
        for fu in cf.as_completed(futs):
            units, st = fu.result()
            log(f"  {futs[fu]}: {len(units)} units ({', '.join(f'{k} {v}' for k, v in sorted(st.items()))})")

    # 6 tables -------------------------------------------------------------------------------------
    b = f"{kit}/src/bridge"
    translate.write_dispatch(entries, f"{b}/dispatch.c")
    shutil.copy(f"{work}/link/imports.c", f"{b}/imports_linked.c")
    shutil.copy(f"{work}/link/image.bin", f"{kit}/image.bin")
    write_eh_tables(mods, f"{b}/eh_tables.c")
    exe = mods[-1]
    open(f"{b}/entry.h", "w").write(f"#define GAME_ENTRY 0x{entry_point(exe):x}u\n#define TL_FULL_GAME {int(full)}\n")
    log(f"6/6 tables: written. All done in {(time.time() - t0) / 60:.0f} minutes. Now run ./build.sh in {kit}")

# ----------------------------------------------------------------------------------------------------
def find_objdump(given):
    for c in ([given] if given else []) + ["llvm-objdump", "objdump"]:
        p = shutil.which(c)
        if p:
            v = subprocess.run([p, "--version"], capture_output=True, text=True).stdout
            if "LLVM" in v or "llvm" in v: return [p]
    p = shutil.which("xcrun")
    if p: return [p, "objdump"]
    raise SystemExit("needs LLVM's objdump: install the Xcode command line tools (macOS) or llvm (Linux)")

def macho_module(addr):
    from tl.modules import module_of
    return module_of(addr)

def parallel(fn, items, jobs):
    with cf.ThreadPoolExecutor(max_workers=jobs) as ex:
        for f in [ex.submit(fn, *it) for it in items]: f.result()

def run_jobs(gh, jobs, n, work):
    def one(name, args, logname):
        for msg in gh.run(name, args, logname): pass
        tmp = [x for x in args if x.endswith(".tmp")][0]
        if not os.path.exists(tmp): raise SystemExit(f"Ghidra wrote no output for {name}; see {work}/logs/{logname}.log")
        os.rename(tmp, tmp[:-4])
    parallel(one, jobs, n)

def choose_best(work):
    """for every function entry, the export to translate: an exception-handling export first, then
    the one that covers the most instructions"""
    best = {}
    for fn in sorted(os.listdir(f"{work}/pcode")):
        if not fn.endswith(".pcode"): continue
        for r in pcodeidx.index(f"{work}/pcode/{fn}"):
            if not r.n: continue     # Ghidra made the function but could not give it a body
            o = best.get(r.entry)
            if o is None or (r.eh, r.n) >= (o.eh, o.n): best[r.entry] = r
    return best

def load_set(p): return set(int(l, 16) for l in open(p) if l.strip()) if os.path.exists(p) else set()
def save_set(p, s): open(p, "w").write("".join(f"{x:x}\n" for x in sorted(s)))

def write_eh_tables(mods, path):
    rows = []
    for m in mods:
        img = eh_parse.Img(m)
        for f in eh_parse.fdes(m, img):
            c = f["cie"]
            rows.append((f["pc0"], f["pc1"], c["init"][0], c["init"][1], f["cfi"][0], f["cfi"][1], c["caf"], c["daf"], c["ra"], f["lsda"] or 0))
    rows.sort()
    with open(path, "w") as o:
        o.write("#include <stdint.h>\n#include <stddef.h>\ntypedef struct { uint32_t pc0, pc1, cie_s, cie_e, cfi_s, cfi_e; int32_t caf, daf; uint32_t ra, lsda; } TLFde;\nconst TLFde tl_fdes[] = {\n")
        for r in rows: o.write("  {0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,%d,%d,%d,0x%x},\n" % r)
        o.write("};\nconst size_t tl_nfdes = sizeof tl_fdes / sizeof tl_fdes[0];\n")

def entry_point(m):
    """eip of the executable's LC_UNIXTHREAD"""
    d, p = m.d, m.base + 28
    for _ in range(struct.unpack("<I", d[m.base + 16:m.base + 20])[0]):
        cmd, cs = struct.unpack("<2I", d[p:p + 8])
        if cmd == 5: return struct.unpack("<I", d[p + 56:p + 60])[0]
        p += cs
    raise SystemExit("no entry point in the executable")

if __name__ == "__main__":
    main()
