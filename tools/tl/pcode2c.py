#!/usr/bin/env python3
"""Proof-of-concept P-code -> C translator for the Torchlight port.

Reads the line format written by TLExportPcode.java and emits one C function per
game function. Registers live in a byte array (Ghidra's register space), the
32-bit address space is MEM[0 .. 4 GB), and calls go through rt_call(). 10-byte
x87 values are stored as a C double in the first 8 bytes (good enough for the
float-return pattern the game uses; not bit-exact x87).
"""
import sys, re, collections

def parse(path):
    funcs, regs, cur, ins = [], {}, None, None
    for line in open(path):
        p = line.rstrip("\n").split(" ")
        if p[0] == "FUNC":
            cur = {"entry": int(p[1], 16), "name": p[2], "ins": []}; funcs.append(cur)
        elif p[0] == "INS":
            ins = {"addr": int(p[1], 16), "len": int(p[2]), "asm": " ".join(p[3:]), "ops": []}
            cur["ins"].append(ins)
        elif p[0] == "OP":
            vn = lambda s: None if s == "-" else (lambda a: (a[0], int(a[1], 16), int(a[2])))(s.split(":"))
            ins["ops"].append((p[1], vn(p[2]), [vn(x) for x in p[3:]]))
        elif p[0] == "REG":
            regs[p[1]] = (int(p[2], 16), int(p[3]))
    return funcs, regs

class Emitter:
    def __init__(self, f, known):
        self.f, self.known, self.out = f, known, []
        self.addrs = {i["addr"] for i in f["ins"]}
        # dense slots for unique-space temporaries
        self.uslot, size = {}, 0
        for i in f["ins"]:
            for _, o, ins in i["ops"]:
                for v in [o] + ins:
                    if v and v[0] == "unique" and v[1] not in self.uslot:
                        self.uslot[v[1]] = size; size += 16
        self.usize = max(size, 16)

    def rd(self, v):
        sp, off, sz = v
        if sp == "const": return f"0x{off:x}ULL"
        if sz > 8: raise ValueError(f"wide read {v}")
        if sp == "register": return f"RD{sz}(CPU+0x{off:x})"
        if sp == "unique": return f"RD{sz}(U+{self.uslot[off]})"
        if sp == "ram": return f"RD{sz}(MEM+0x{off:x})"
        raise ValueError(sp)

    def ptr(self, v):
        sp, off, sz = v
        return {"register": f"CPU+0x{off:x}", "unique": f"U+{self.uslot.get(off, 0)}",
                "ram": f"MEM+0x{off:x}"}[sp]

    def wr(self, v, expr):
        return f"WR{v[2]}({self.ptr(v)}, {expr});"

    def fl(self, v):   # read as floating point by size
        if v[2] == 4: return f"F32({self.rd(v)})"
        if v[2] == 8: return f"F64({self.rd(v)})"
        if v[2] == 10: return f"RDX({self.ptr(v)})"
        raise ValueError(v)

    def wfl(self, v, expr):
        if v[2] == 4: return self.wr(v, f"B32((float)({expr}))")
        if v[2] == 8: return self.wr(v, f"B64((double)({expr}))")
        if v[2] == 10: return f"WRX({self.ptr(v)}, (double)({expr}));"
        raise ValueError(v)

    def target(self, v, ia, k):
        if v[0] == "const":                       # relative branch inside one instruction's P-code
            return f"L_{ia:x}_{k + (v[1] if v[1] < 1 << (8 * v[2] - 1) else v[1] - (1 << (8 * v[2])))}"
        return f"L_{v[1]:x}_0" if v[1] in self.addrs else None

    def op(self, m, o, a, ia, k):
        B = {"INT_ADD": "+", "INT_SUB": "-", "INT_MULT": "*", "INT_AND": "&", "INT_OR": "|", "INT_XOR": "^",
             "BOOL_AND": "&", "BOOL_OR": "|", "BOOL_XOR": "^"}
        C = {"INT_EQUAL": "==", "INT_NOTEQUAL": "!=", "INT_LESS": "<", "INT_LESSEQUAL": "<="}
        S = {"INT_SLESS": "<", "INT_SLESSEQUAL": "<="}
        FB = {"FLOAT_ADD": "+", "FLOAT_SUB": "-", "FLOAT_MULT": "*", "FLOAT_DIV": "/"}
        FC = {"FLOAT_EQUAL": "==", "FLOAT_NOTEQUAL": "!=", "FLOAT_LESS": "<", "FLOAT_LESSEQUAL": "<="}
        if o and o[2] > 8 and m == "COPY": return f"memcpy({self.ptr(o)}, {self.ptr(a[0])}, {o[2]});"
        if o and o[2] == 16 and m in ("INT_XOR", "INT_AND", "INT_OR"):
            c = B[m]; return (f"WR8({self.ptr(o)}, RD8({self.ptr(a[0])}) {c} RD8({self.ptr(a[1])})); "
                              f"WR8({self.ptr(o)}+8, RD8({self.ptr(a[0])}+8) {c} RD8({self.ptr(a[1])}+8));")
        if m == "COPY": return self.wr(o, self.rd(a[0]))
        if m == "LOAD":
            if o[2] > 8: return f"memcpy({self.ptr(o)}, MEM+(uint32_t){self.rd(a[1])}, {o[2]});"
            return self.wr(o, f"RD{o[2]}(MEM+(uint32_t){self.rd(a[1])})")
        if m == "STORE":
            if a[2][2] > 8: return f"memcpy(MEM+(uint32_t){self.rd(a[1])}, {self.ptr(a[2])}, {a[2][2]});"
            return f"WR{a[2][2]}(MEM+(uint32_t){self.rd(a[1])}, {self.rd(a[2])});"
        if m in B: return self.wr(o, f"{self.rd(a[0])} {B[m]} {self.rd(a[1])}")
        if m in C: return self.wr(o, f"(uint64_t)(M{a[0][2]}({self.rd(a[0])}) {C[m]} M{a[1][2]}({self.rd(a[1])}))")
        if m in S: return self.wr(o, f"(uint64_t)(SX{a[0][2]}({self.rd(a[0])}) {S[m]} SX{a[1][2]}({self.rd(a[1])}))")
        if m == "INT_DIV": return self.wr(o, f"M{a[0][2]}({self.rd(a[0])}) / M{a[1][2]}({self.rd(a[1])})")
        if m == "INT_REM": return self.wr(o, f"M{a[0][2]}({self.rd(a[0])}) % M{a[1][2]}({self.rd(a[1])})")
        if m == "INT_SDIV": return self.wr(o, f"(uint64_t)(SX{a[0][2]}({self.rd(a[0])}) / SX{a[1][2]}({self.rd(a[1])}))")
        if m == "INT_SREM": return self.wr(o, f"(uint64_t)(SX{a[0][2]}({self.rd(a[0])}) % SX{a[1][2]}({self.rd(a[1])}))")
        if m == "INT_NEGATE": return self.wr(o, f"~{self.rd(a[0])}")
        if m == "INT_2COMP": return self.wr(o, f"-{self.rd(a[0])}")
        if m == "BOOL_NEGATE": return self.wr(o, f"!{self.rd(a[0])}")
        if m == "INT_LEFT": return self.wr(o, f"SHL({self.rd(a[0])}, {self.rd(a[1])})")
        if m == "INT_RIGHT": return self.wr(o, f"SHR(M{a[0][2]}({self.rd(a[0])}), {self.rd(a[1])})")
        if m == "INT_SRIGHT": return self.wr(o, f"(uint64_t)SAR(SX{a[0][2]}({self.rd(a[0])}), {self.rd(a[1])})")
        if m == "INT_ZEXT": return self.wr(o, f"M{a[0][2]}({self.rd(a[0])})")
        if m == "INT_SEXT": return self.wr(o, f"(uint64_t)SX{a[0][2]}({self.rd(a[0])})")
        if m == "INT_CARRY": return self.wr(o, f"(uint64_t)(M{a[0][2]}(M{a[0][2]}({self.rd(a[0])}) + M{a[0][2]}({self.rd(a[1])})) < M{a[0][2]}({self.rd(a[0])}))")
        if m == "INT_SCARRY": return self.wr(o, f"SCARRY{a[0][2]}({self.rd(a[0])}, {self.rd(a[1])})")
        if m == "INT_SBORROW": return self.wr(o, f"SBORROW{a[0][2]}({self.rd(a[0])}, {self.rd(a[1])})")
        if m == "POPCOUNT": return self.wr(o, f"(uint64_t)__builtin_popcountll(M{a[0][2]}({self.rd(a[0])}))")
        if m == "SUBPIECE":
            if a[0][2] > 8: return f"memcpy({self.ptr(o)}, {self.ptr(a[0])}+{a[1][1]}, {o[2]});"
            return self.wr(o, f"SHR(M{a[0][2]}({self.rd(a[0])}), {a[1][1] * 8})")
        if m == "PIECE": return self.wr(o, f"(SHL({self.rd(a[0])}, {a[1][2] * 8}) | M{a[1][2]}({self.rd(a[1])}))")
        if m in FB: return self.wfl(o, f"{self.fl(a[0])} {FB[m]} {self.fl(a[1])}")
        if m in FC: return self.wr(o, f"(uint64_t)({self.fl(a[0])} {FC[m]} {self.fl(a[1])})")
        if m == "FLOAT_NAN": return self.wr(o, f"(uint64_t)isnan({self.fl(a[0])})")
        if m == "FLOAT_NEG": return self.wfl(o, f"-{self.fl(a[0])}")
        if m == "FLOAT_ABS": return self.wfl(o, f"fabs({self.fl(a[0])})")
        if m == "FLOAT_SQRT": return self.wfl(o, f"sqrt({self.fl(a[0])})")
        if m in ("FLOAT_FLOOR", "FLOOR"): return self.wfl(o, f"floor({self.fl(a[0])})")
        if m in ("FLOAT_CEIL", "CEIL"): return self.wfl(o, f"ceil({self.fl(a[0])})")
        if m in ("FLOAT_ROUND", "ROUND"): return self.wfl(o, f"round({self.fl(a[0])})")
        if m in ("FLOAT_INT2FLOAT", "INT2FLOAT"): return self.wfl(o, f"(double)SX{a[0][2]}({self.rd(a[0])})")
        if m in ("FLOAT_FLOAT2FLOAT", "FLOAT2FLOAT"): return self.wfl(o, self.fl(a[0]))
        if m in ("FLOAT_TRUNC", "TRUNC"): return self.wr(o, f"(uint64_t)(int64_t)({self.fl(a[0])})")
        if m == "BRANCH":
            t = self.target(a[0], ia, k)
            return f"goto {t};" if t else f"rt_call(0x{a[0][1]:x}); return; /* tail call */"
        if m == "CBRANCH":
            t = self.target(a[0], ia, k)
            return f"if ({self.rd(a[1])}) goto {t};" if t else f"if ({self.rd(a[1])}) {{ rt_call(0x{a[0][1]:x}); return; }}"
        if m == "BRANCHIND": return f"rt_jump((uint32_t){self.rd(a[0])}); return;"
        if m == "CALL":
            t = a[0][1]
            nxt = next((i["addr"] + i["len"] for i in self.f["ins"] if i["addr"] == ia), None)
            if t == nxt: return "/* call-next PIC thunk: push already done */;"
            return f"f_{t:x}();" if t in self.known else f"rt_call(0x{t:x});"
        if m == "CALLIND": return f"rt_call((uint32_t){self.rd(a[0])});"
        if m == "RETURN": return "return;"
        if m == "CALLOTHER": return f"rt_unsupported(0x{ia:x}, \"CALLOTHER\");"
        raise ValueError(f"unhandled {m}")

    def emit(self):
        f = self.f
        L = [f"/* {f['name']} */", f"void f_{f['entry']:x}(void) {{", f"  uint8_t U[{self.usize}] = {{0}};"]
        for i in f["ins"]:
            L.append(f"  /* {i['addr']:08x}: {i['asm']} */")
            for k, (m, o, a) in enumerate(i["ops"]):
                L.append(f"  L_{i['addr']:x}_{k}: {self.op(m, o, a, i['addr'], k)}")
            L.append(f"  L_{i['addr']:x}_{len(i['ops'])}: ;")
        L.append("}")
        return "\n".join(L)

HEADER = r'''/* Generated by pcode2c.py from Ghidra P-code. Do not edit. */
#include <stdint.h>
#include <string.h>
#include <math.h>
extern uint8_t *MEM;                 /* the game's 32-bit address space */
extern uint8_t CPU[0x10000];         /* Ghidra x86 register space */
void rt_call(uint32_t target);
void rt_jump(uint32_t target);
void rt_unsupported(uint32_t at, const char *what);
static inline uint64_t RD1(const uint8_t *p){return *p;}
static inline uint64_t RD2(const uint8_t *p){uint16_t v;memcpy(&v,p,2);return v;}
static inline uint64_t RD4(const uint8_t *p){uint32_t v;memcpy(&v,p,4);return v;}
static inline uint64_t RD8(const uint8_t *p){uint64_t v;memcpy(&v,p,8);return v;}
static inline void WR1(uint8_t *p,uint64_t v){*p=(uint8_t)v;}
static inline void WR2(uint8_t *p,uint64_t v){uint16_t x=(uint16_t)v;memcpy(p,&x,2);}
static inline void WR4(uint8_t *p,uint64_t v){uint32_t x=(uint32_t)v;memcpy(p,&x,4);}
static inline void WR8(uint8_t *p,uint64_t v){memcpy(p,&v,8);}
static inline double RDX(const uint8_t *p){double d;memcpy(&d,p,8);return d;}
static inline void WRX(uint8_t *p,double d){memcpy(p,&d,8);memset(p+8,0,2);}
static inline float F32(uint64_t b){uint32_t x=(uint32_t)b;float f;memcpy(&f,&x,4);return f;}
static inline double F64(uint64_t b){double d;memcpy(&d,&b,8);return d;}
static inline uint64_t B32(float f){uint32_t x;memcpy(&x,&f,4);return x;}
static inline uint64_t B64(double d){uint64_t x;memcpy(&x,&d,8);return x;}
#define M1(v) ((uint64_t)(uint8_t)(v))
#define M2(v) ((uint64_t)(uint16_t)(v))
#define M4(v) ((uint64_t)(uint32_t)(v))
#define M8(v) ((uint64_t)(v))
#define SX1(v) ((int64_t)(int8_t)(v))
#define SX2(v) ((int64_t)(int16_t)(v))
#define SX4(v) ((int64_t)(int32_t)(v))
#define SX8(v) ((int64_t)(v))
static inline uint64_t SHL(uint64_t v,uint64_t s){return s>=64?0:v<<s;}
static inline uint64_t SHR(uint64_t v,uint64_t s){return s>=64?0:v>>s;}
static inline int64_t SAR(int64_t v,uint64_t s){return s>=64?(v<0?-1:0):v>>s;}
static inline uint64_t SCARRY1(uint64_t a,uint64_t b){int8_t r;return __builtin_add_overflow((int8_t)a,(int8_t)b,&r);}
static inline uint64_t SCARRY2(uint64_t a,uint64_t b){int16_t r;return __builtin_add_overflow((int16_t)a,(int16_t)b,&r);}
static inline uint64_t SCARRY4(uint64_t a,uint64_t b){int32_t r;return __builtin_add_overflow((int32_t)a,(int32_t)b,&r);}
static inline uint64_t SBORROW1(uint64_t a,uint64_t b){int8_t r;return __builtin_sub_overflow((int8_t)a,(int8_t)b,&r);}
static inline uint64_t SBORROW2(uint64_t a,uint64_t b){int16_t r;return __builtin_sub_overflow((int16_t)a,(int16_t)b,&r);}
static inline uint64_t SBORROW4(uint64_t a,uint64_t b){int32_t r;return __builtin_sub_overflow((int32_t)a,(int32_t)b,&r);}
'''

if __name__ == "__main__":
    funcs, regs = parse(sys.argv[1])
    known = {f["entry"] for f in funcs}
    out = [HEADER] + [f"void f_{f['entry']:x}(void);" for f in funcs]
    for f in funcs:
        out.append(Emitter(f, known).emit())
    open(sys.argv[2], "w").write("\n".join(out) + "\n")
    with open(sys.argv[2].rsplit(".", 1)[0] + "_regs.h", "w") as h:
        for n in ("EAX", "ECX", "EDX", "ESP", "EBP", "ST0", "XMM0"):
            if n in regs: h.write(f"#define REG_{n} 0x{regs[n][0]:x}\n")
    print(f"emitted {len(funcs)} functions")
