#!/usr/bin/env python3
"""Brings src/weak/ up to date: which of the game's functions the bridge has its own version of (see write_module and
bridge_overrides in tools/tl/translate.py, which do the same when the game code is generated). Run by build.sh, so
that a new native version in the bridge needs no new translation, only a build."""
import os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(here, "..", "tools"))
from tl.translate import bridge_overrides
over, units, weak = bridge_overrides(f"{here}/bridge"), f"{here}/units", f"{here}/weak"
at = {}                                      # a unit holds the functions of one 64 KB stretch: its name ends in the address
for e in over: at.setdefault(e >> 16, []).append(e)
for mod in sorted(os.listdir(units)):
    if not os.path.isdir(f"{units}/{mod}"): continue
    for fn in sorted(os.listdir(f"{units}/{mod}")):
        m = re.fullmatch(r".*_([0-9a-f]{8})\.c", fn)
        if not m: continue
        path, text, want = f"{weak}/{mod}/{fn[:-2]}.h", None, at.get(int(m[1], 16) >> 16, [])
        if want: text = open(f"{units}/{mod}/{fn}").read()
        new = "".join(f"#define f_{e:x} orig_f_{e:x}\n" if over[e] else f"#pragma weak f_{e:x}\n" for e in sorted(want) if f"\nvoid f_{e:x}(void) {{" in text)
        old = open(path).read() if os.path.exists(path) else ""
        if new == old: continue
        print(f"  native versions changed in {mod}/{fn}")
        if new: os.makedirs(os.path.dirname(path), exist_ok=True); open(path, "w").write(new)
        else: os.remove(path); os.utime(f"{units}/{mod}/{fn}")          # so that build.sh compiles it again
