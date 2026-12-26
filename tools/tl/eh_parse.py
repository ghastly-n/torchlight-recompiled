# Parses __eh_frame (CIE/FDE) and LSDAs of a Mach-O module; yields per-function landing pads.
import struct

def uleb(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1; r |= (c & 0x7f) << s; s += 7
        if not c & 0x80: return r, i
def sleb(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1; r |= (c & 0x7f) << s; s += 7
        if not c & 0x80:
            if c & 0x40: r -= 1 << s
            return r, i

class Img:
    def __init__(self, m):
        self.m = m; self.segs = [(va, buf) for va, buf in m.image()]   # slid addresses
    def rd(self, a, n):
        for va, buf in self.segs:
            if va <= a < va + len(buf): return buf[a - va:a - va + n]
        return b"\0" * n

def enc_ptr(img, a, enc):
    """read a DW_EH_PE-encoded pointer at address a; returns (value, new_address)"""
    if enc == 0xff: return None, a
    fmt = enc & 0x0f; app = enc & 0x70
    if fmt in (0x00, 0x03, 0x0b): v = struct.unpack('<I' if fmt != 0x0b else '<i', img.rd(a, 4))[0]; n = a + 4
    elif fmt == 0x01:
        b = img.rd(a, 10); v, k = uleb(b, 0); n = a + k
    elif fmt == 0x09:
        b = img.rd(a, 10); v, k = sleb(b, 0); n = a + k
    elif fmt in (0x02, 0x0a): v = struct.unpack('<H' if fmt == 2 else '<h', img.rd(a, 2))[0]; n = a + 2
    else: raise ValueError(hex(enc))
    if app == 0x10: v += a
    v &= 0xffffffff
    if enc & 0x80: v = struct.unpack('<I', img.rd(v, 4))[0]
    return v, n

def fdes(m, img):
    sec = next((s for s in m.secs if s['name'] == '__eh_frame'), None)
    if not sec: return
    a, end = sec['addr'] + m.slide, sec['addr'] + sec['size'] + m.slide
    cies = {}
    while a < end:
        ln = struct.unpack('<I', img.rd(a, 4))[0]
        if ln == 0: break
        start = a + 4; nxt = start + ln
        cid = struct.unpack('<I', img.rd(start, 4))[0]
        if cid == 0:   # CIE
            b = img.rd(start + 4, ln - 4); i = 1
            aug = b[i:b.index(0, i)].decode(); i = b.index(0, i) + 1
            caf, i = uleb(b, i); daf, i = sleb(b, i); rar = b[i]; i += 1
            info = {'caf': caf, 'daf': daf, 'ra': rar, 'fenc': 0, 'lenc': 0xff, 'pers': None}
            if aug.startswith('z'):
                al, i = uleb(b, i); j = i
                for ch in aug[1:]:
                    if ch == 'R': info['fenc'] = b[j]; j += 1
                    elif ch == 'L': info['lenc'] = b[j]; j += 1
                    elif ch == 'P':
                        pe = b[j]; v, na = enc_ptr(img, start + 4 + j + 1, pe); info['pers'] = v; j = na - (start + 4)
                i += al
            info['init'] = (start + 4 + i, nxt)
            cies[a] = info
        else:          # FDE
            cie = cies.get(start - cid)
            if cie:
                p = start + 4
                pc0, p = enc_ptr(img, p, cie['fenc']); rng, p = enc_ptr(img, p, cie['fenc'] & 0x0f)
                lsda = None
                b = img.rd(p, 10); al, k = uleb(b, 0); p2 = p + k
                if cie['lenc'] != 0xff and al:
                    lsda, _ = enc_ptr(img, p2, cie['lenc'])
                    if lsda == 0: lsda = None
                yield {'pc0': pc0, 'pc1': pc0 + rng, 'lsda': lsda, 'cie': cie, 'cfi': (p2 + al, nxt)}
        a = nxt

def landing_pads(img, fde):
    """call-site table of the FDE's LSDA: list of (start, len, lp, action)"""
    if not fde['lsda']: return []
    a = fde['lsda']; b = img.rd(a, 1)[0]; a += 1
    lpstart = fde['pc0']
    if b != 0xff: lpstart, a = enc_ptr(img, a, b)
    tenc = img.rd(a, 1)[0]; a += 1
    if tenc != 0xff: _, a = uleb(img.rd(a, 10), 0)[0], a + uleb(img.rd(a, 10), 0)[1]
    cenc = img.rd(a, 1)[0]; a += 1
    cl, k = uleb(img.rd(a, 10), 0); a += k
    end = a + cl; out = []
    while a < end:
        s, a = enc_ptr(img, a, cenc); l, a = enc_ptr(img, a, cenc); lp, a = enc_ptr(img, a, cenc)
        act, k = uleb(img.rd(a, 10), 0); a += k
        out.append((fde['pc0'] + s, l, (lpstart + lp) if lp else 0, act))
    return out

def catches(img, fde):
    """landing pads that can catch (some action has filter > 0), with their call-site ranges"""
    if not fde['lsda']: return []
    a = fde['lsda']; b = img.rd(a, 1)[0]; a += 1
    if b != 0xff: _, a = enc_ptr(img, a, b)
    tenc = img.rd(a, 1)[0]; a += 1
    if tenc != 0xff: v, k = uleb(img.rd(a, 10), 0); a += k
    cenc = img.rd(a, 1)[0]; a += 1
    cl, k = uleb(img.rd(a, 10), 0); a += k
    acts = a + cl
    out = []
    for s, l, lp, act in landing_pads(img, fde):
        if not lp or not act: continue
        p = acts + act - 1; ok = False
        for _ in range(64):
            buf = img.rd(p, 20); f, k = sleb(buf, 0); nx, k2 = sleb(buf, k)
            if f > 0: ok = True; break
            if nx == 0: break
            p = p + k + nx
        if ok: out.append(lp)
    return out
