# Indexes P-code export files (the line format TLExportPcode / TLExportEH write) without loading them:
# for every function, where its record starts, how many instructions it has, the addresses control
# can leave it for (calls, branches and fall-through to code outside its own instructions), and the
# address it falls off the end into, if it does.
import os, pickle

UNCOND = {b"BRANCH", b"RETURN", b"BRANCHIND"}
FLOW = {b"CALL", b"BRANCH", b"CBRANCH"}

class Rec:
    __slots__ = ("entry", "path", "off", "n", "eh", "fall", "outs")

def _scan(path):
    recs, cur, addrs, outs, last, prev_end = [], None, None, None, None, None
    eh = ".eh." in os.path.basename(path)
    def finish():
        if cur is None: return
        if last is not None and last[1] not in UNCOND: cur.fall = last[0]
        cur.outs = sorted(t for t in outs if t not in addrs)
        recs.append(cur)
    off = 0
    with open(path, "rb") as f:
        for line in f:
            if line.startswith(b"FUNC "):
                finish()
                cur = Rec(); cur.entry = int(line.split()[1], 16); cur.path = path; cur.off = off; cur.n = 0; cur.eh = eh
                cur.fall = None; addrs, outs, last, prev_end = set(), set(), None, None
            elif line.startswith(b"INS "):
                q = line.split(b" ", 3); a, ln = int(q[1], 16), int(q[2])
                # a gap between consecutive instructions that the previous one can fall through
                if prev_end is not None and prev_end != a and last[1] not in UNCOND: outs.add(prev_end)
                addrs.add(a); cur.n += 1; last = [a + ln, None]; prev_end = a + ln
            elif line.startswith(b"OP "):
                q = line.split(b" ", 4)
                if last is not None: last[1] = q[1]
                if q[1] in FLOW and len(q) > 3 and q[3].startswith(b"ram:"):
                    outs.add(int(q[3].split(b":")[1], 16))
            off += len(line)
    finish()
    return recs

def index(path):
    """records for a P-code file, cached next to it"""
    cache = path + ".idx"
    st = os.stat(path)
    if os.path.exists(cache):
        try:
            key, recs = pickle.load(open(cache, "rb"))
            if key == (st.st_size, int(st.st_mtime)): return recs
        except Exception: pass
    recs = _scan(path)
    pickle.dump(((st.st_size, int(st.st_mtime)), recs), open(cache, "wb"), protocol=pickle.HIGHEST_PROTOCOL)
    return recs

def read_record(rec):
    """the raw lines of one function's record"""
    out = []
    with open(rec.path, "rb") as f:
        f.seek(rec.off)
        first = True
        for line in f:
            if line.startswith(b"FUNC ") and not first: break
            if line.startswith(b"REG "): break
            first = False
            out.append(line.decode("latin1"))
    return out
