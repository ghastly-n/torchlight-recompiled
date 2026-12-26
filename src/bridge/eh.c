/* C++ exceptions for the recompiled program: a DWARF unwinder over the game's 32-bit stack plus the
   GCC C++ exception runtime (__cxa_throw / begin_catch / end_catch / rethrow, _Unwind_Resume).

   Throwing: start from the frame that called __cxa_throw, then for each frame
     1. find its FDE (from __eh_frame, tabled in eh_tables.c), and in its LSDA the call-site entry for pc;
     2. walk the action chain; a catch clause matches if its type is the thrown type or one of its bases
        (GCC RTTI: __class_type_info / __si_class_type_info / __vmi_class_type_info);
     3. on a match, land: functions with catch blocks registered a TLFrame (setjmp) on entry with their
        CFA; restore the registers recovered by the unwinder, put the exception in EAX and the selector in
        EDX, and longjmp into that frame, which jumps to the landing pad;
     4. otherwise unwind one frame by running the CFI program (Darwin i386 numbering: 4 = EBP, 5 = ESP).
   Cleanup-only landing pads (destructors) of frames passed over are not run yet.

   Exception object layout (ours; only the bridge reads it): header of 64 bytes before the object
     [0] type_info, [4] destructor, [8] handlerCount, [12] adjusted ptr, [16] rethrown, [20] next caught;
   the "unwind header" handed to landing pads in EAX is object - 16. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "imports.h"
#include "rt_bridge.h"

typedef struct { uint32_t pc0, pc1, cie_s, cie_e, cfi_s, cfi_e; int32_t caf, daf; uint32_t ra, lsda; } TLFde;
extern const TLFde tl_fdes[]; extern const size_t tl_nfdes;
typedef struct TLFrame { jmp_buf jb; uint32_t cfa; struct TLFrame *prev; } TLFrame;
TLFrame *tl_eh_top; uint32_t tl_eh_lp;
void rt_call(uint32_t t);

static const int CPUOFF[9] = {0x0, 0x4, 0x8, 0xc, 0x14, 0x10, 0x18, 0x1c, -1};   /* DWARF reg -> CPU offset */
static uint32_t ti_class, ti_si, ti_vmi;     /* vtable+8 of the three RTTI classes */
static uint32_t caught;                       /* stack of caught exceptions (object addresses) */

static const TLFde *find_fde(uint32_t pc) {
  size_t lo = 0, hi = tl_nfdes;
  while (lo < hi) { size_t m = (lo + hi) / 2; if (tl_fdes[m].pc0 <= pc) lo = m + 1; else hi = m; }
  if (lo == 0) return NULL;
  const TLFde *f = &tl_fdes[lo - 1];
  return pc < f->pc1 ? f : NULL;
}
static uint32_t uleb(uint32_t *a) { uint32_t r = 0, s = 0; uint8_t c; do { c = MEM[(*a)++]; r |= (uint32_t)(c & 0x7f) << s; s += 7; } while (c & 0x80); return r; }
static int32_t sleb(uint32_t *a) { int32_t r = 0, s = 0; uint8_t c; do { c = MEM[(*a)++]; r |= (int32_t)(c & 0x7f) << s; s += 7; } while (c & 0x80);
  if (s < 32 && (c & 0x40)) r |= -(1 << s); return r; }
static uint32_t enc(uint32_t *a, uint8_t e) {
  if (e == 0xff) return 0;
  uint32_t at = *a, v;
  switch (e & 0x0f) {
    case 0x00: case 0x03: case 0x0b: v = rd32(at); *a += 4; break;
    case 0x01: v = uleb(a); break;
    case 0x09: v = (uint32_t)sleb(a); break;
    case 0x02: case 0x0a: v = MEM[at] | (MEM[at + 1] << 8); if ((e & 0x0f) == 0x0a) v = (uint32_t)(int16_t)v; *a += 2; break;
    default: fprintf(stderr, "[tl] eh: pointer encoding 0x%x\n", e); return 0;
  }
  if ((e & 0x70) == 0x10) v += at;
  if (e & 0x80) v = rd32(v);
  return v;
}

/* ---- CFI: compute CFA and where registers were saved, for the frame executing at pc ---------- */
typedef struct { int cfa_reg; int32_t cfa_off; int saved[9]; int32_t off[9]; } Rules;
static void run_cfi(uint32_t a, uint32_t end, const TLFde *f, uint32_t pc, Rules *r, const Rules *init, uint32_t *loc) {
  Rules stack[8]; int sp = 0;
  while (a < end && *loc <= pc) {
    uint8_t op = MEM[a++], hi = op & 0xc0, lo = op & 0x3f;
    if (hi == 0x40) { *loc += lo * (uint32_t)f->caf; continue; }
    if (hi == 0x80) { if (lo < 9) { r->saved[lo] = 1; r->off[lo] = (int32_t)uleb(&a) * f->daf; } else uleb(&a); continue; }
    if (hi == 0xc0) { if (lo < 9 && init) { r->saved[lo] = init->saved[lo]; r->off[lo] = init->off[lo]; } continue; }
    switch (op) {
      case 0x00: break;
      case 0x02: *loc += MEM[a++] * (uint32_t)f->caf; break;
      case 0x03: *loc += (MEM[a] | (MEM[a + 1] << 8)) * (uint32_t)f->caf; a += 2; break;
      case 0x04: *loc += rd32(a) * (uint32_t)f->caf; a += 4; break;
      case 0x05: { uint32_t reg = uleb(&a); int32_t o = (int32_t)uleb(&a) * f->daf; if (reg < 9) { r->saved[reg] = 1; r->off[reg] = o; } break; }
      case 0x06: case 0x08: { uint32_t reg = uleb(&a); if (reg < 9) r->saved[reg] = 0; break; }
      case 0x07: uleb(&a); break;
      case 0x09: uleb(&a); uleb(&a); break;
      case 0x0a: if (sp < 8) stack[sp++] = *r; break;
      case 0x0b: if (sp) { Rules t = stack[--sp]; r->cfa_reg = t.cfa_reg; r->cfa_off = t.cfa_off; memcpy(r->saved, t.saved, sizeof t.saved); memcpy(r->off, t.off, sizeof t.off); } break;
      case 0x0c: r->cfa_reg = (int)uleb(&a); r->cfa_off = (int32_t)uleb(&a); break;
      case 0x0d: r->cfa_reg = (int)uleb(&a); break;
      case 0x0e: r->cfa_off = (int32_t)uleb(&a); break;
      case 0x2e: uleb(&a); break;                       /* GNU_args_size */
      case 0x11: { uint32_t reg = uleb(&a); int32_t o = sleb(&a) * f->daf; if (reg < 9) { r->saved[reg] = 1; r->off[reg] = o; } break; }
      default: fprintf(stderr, "[tl] eh: CFI op 0x%x not handled\n", op); return;
    }
  }
}
typedef struct { uint32_t reg[9]; } Ctx;   /* DWARF numbering; reg[8] = pc */
static int unwind_step(Ctx *c, const TLFde *f, uint32_t *cfa_out) {
  Rules init = {0}, r; uint32_t loc = f->pc0;
  run_cfi(f->cie_s, f->cie_e, f, 0xffffffff, &init, NULL, &loc);
  r = init; loc = f->pc0;
  run_cfi(f->cfi_s, f->cfi_e, f, c->reg[8] - 1, &r, &init, &loc);
  uint32_t cfa = c->reg[r.cfa_reg] + (uint32_t)r.cfa_off;
  *cfa_out = cfa;
  Ctx n = *c;
  for (int i = 0; i < 9; i++) if (r.saved[i]) n.reg[i] = rd32(cfa + (uint32_t)r.off[i]);
  n.reg[5] = cfa;                                       /* caller's ESP is our CFA */
  n.reg[8] = r.saved[f->ra] ? rd32(cfa + (uint32_t)r.off[f->ra]) : 0;
  *c = n;
  return n.reg[8] != 0;
}
/* CFA of the frame at pc without moving */
static uint32_t frame_cfa(const Ctx *c, const TLFde *f) { Ctx t = *c; uint32_t cfa; unwind_step(&t, f, &cfa); return cfa; }

/* ---- type matching ----------------------------------------------------------------------------- */
static const char *tname(uint32_t ti) { return ti ? P(rd32(ti + 4)) : ""; }
static int derives(uint32_t t, uint32_t want, uint32_t obj, uint32_t *adj, int depth) {
  if (!t || depth > 32) return 0;
  if (t == want || !strcmp(tname(t), tname(want))) { *adj = obj; return 1; }
  uint32_t vt = rd32(t);
  if (vt == ti_si) return derives(rd32(t + 8), want, obj, adj, depth + 1);
  if (vt == ti_vmi) {
    uint32_t n = rd32(t + 12);
    for (uint32_t i = 0; i < n && i < 64; i++) {
      uint32_t base = rd32(t + 16 + 8 * i); int32_t of = (int32_t)rd32(t + 20 + 8 * i);
      uint32_t o = obj;
      if (of & 1) { int32_t vo = of >> 8; o = obj + (uint32_t)(int32_t)rd32(rd32(obj) + (uint32_t)vo); }   /* virtual base */
      else o = obj + (uint32_t)(of >> 8);
      if (derives(base, want, o, adj, depth + 1)) return 1;
    }
  }
  return 0;
}
int tl_rtti_derives(uint32_t t, uint32_t want, uint32_t obj, uint32_t *adj) { return derives(t, want, obj, adj, 0); }
/* look in this frame's LSDA: returns landing pad (0 = none) and sets selector/adjusted pointer */
static uint32_t find_handler(const TLFde *f, uint32_t pc, uint32_t thrown_ti, uint32_t obj, int32_t *sel, uint32_t *adj) {
  if (!f->lsda) return 0;
  uint32_t a = f->lsda, lpstart = f->pc0;
  uint8_t e = MEM[a++]; if (e != 0xff) lpstart = enc(&a, e);
  uint8_t tenc = MEM[a++]; uint32_t ttbase = 0;
  if (tenc != 0xff) { uint32_t off = uleb(&a); ttbase = a + off; }
  uint8_t cenc = MEM[a++]; uint32_t cl = uleb(&a), end = a + cl, acts = end;
  while (a < end) {
    uint32_t s = enc(&a, cenc), l = enc(&a, cenc), lp = enc(&a, cenc), act = uleb(&a);
    if (pc < f->pc0 + s) return 0;
    if (pc >= f->pc0 + s + l) continue;
    if (!lp || !act) return 0;               /* no landing pad, or cleanup only: not handled yet */
    uint32_t p = acts + act - 1;
    for (int k = 0; k < 64; k++) {
      int32_t filter = sleb(&p); uint32_t here = p; int32_t next = sleb(&p);
      if (filter > 0) {
        uint32_t ea = ttbase - (uint32_t)filter * 4;      /* type table entries are 4 bytes (sdata4/udata4) */
        uint32_t ti = enc(&ea, tenc);
        if (!ti || derives(thrown_ti, ti, obj, adj, 0)) { if (!ti) *adj = obj; *sel = filter; return lpstart + lp; }
      }
      if (!next) break;
      p = here + (uint32_t)next;
    }
    return 0;
  }
  return 0;
}

static void raise_from(uint32_t obj) {
  uint32_t hdr = obj - 64, ti = rd32(hdr);
  Ctx c; for (int i = 0; i < 8; i++) if (CPUOFF[i] >= 0) memcpy(&c.reg[i], CPU + CPUOFF[i], 4);
  c.reg[8] = rd32(c.reg[5]); c.reg[5] += 4;           /* as if the bridge function had returned */
  for (int depth = 0; depth < 4096; depth++) {
    const TLFde *f = find_fde(c.reg[8] - 1);
    if (!f) break;
    int32_t sel = 0; uint32_t adj = obj;
    uint32_t lp = find_handler(f, c.reg[8] - 1, ti, obj, &sel, &adj);
    if (lp) {
      uint32_t cfa = frame_cfa(&c, f);
      TLFrame *fr = tl_eh_top;
      while (fr && fr->cfa != cfa) fr = fr->prev;
      if (fr) {
        if (tl_trace) fprintf(stderr, "[tl] exception %s caught at 0x%x (frame cfa 0x%x)\n", tname(ti), lp, cfa);
        wr32(hdr + 12, adj);
        for (int i = 0; i < 8; i++) if (CPUOFF[i] >= 0) memcpy(CPU + CPUOFF[i], &c.reg[i], 4);
        uint32_t ue = obj - 16; memcpy(CPU + 0x0, &ue, 4); memcpy(CPU + 0x8, &sel, 4);
        tl_eh_top = fr; tl_eh_lp = lp;
        longjmp(fr->jb, 1);
      }
      fprintf(stderr, "[tl] exception handler at 0x%x has no registered frame; continuing search\n", lp);
    }
    uint32_t cfa;
    if (!unwind_step(&c, f, &cfa)) break;
  }
  fprintf(stderr, "\n[tl] uncaught C++ exception of type %s\n", tname(ti));
  if (!strncmp(tname(ti), "N4Ogre", 6)) {   /* Ogre exceptions carry a description: print it */
    for (int k = 1; k < 10; k++) {          /* print every member that looks like a std::string */
      uint32_t sp = rd32(obj + 4 * k);
      if (sp > 0x1000 && sp < 0xF0000000u && rd32(sp - 12) < 4096 && MEM[sp] >= 32 && MEM[sp] < 127)
        fprintf(stderr, "[tl]   +0x%x: %.*s\n", 4 * k, (int)rd32(sp - 12), (const char *)P(sp));
      else fprintf(stderr, "[tl]   +0x%x: 0x%x\n", 4 * k, sp);
    }
  }
  if (!strncmp(tname(ti), "N5CEGUI", 7)) {   /* CEGUI::Exception: vptr, String message, String file, int line */
    for (int k = 0; k < 2; k++) {
      uint32_t st = obj + 4 + 152 * k, n = rd32(st), res = rd32(st + 4);
      uint32_t buf = res > 32 ? rd32(st + 148) : st + 20;
      fprintf(stderr, "[tl]   %s: ", k ? "file" : "message");
      for (uint32_t i = 0; i < n && i < 400; i++) fputc((int)(rd32(buf + 4 * i) & 0x7f), stderr);
      fputc('\n', stderr);
    }
    fprintf(stderr, "[tl]   line: %u\n", rd32(obj + 4 + 304));
  }
  tl_report(); exit(7);
}

/* ---- __cxa runtime ---------------------------------------------------------------------- */
static void x_alloc(void) { uint32_t p = g_malloc(ARG(0) + 64); memset(P(p), 0, 64); RET(p + 64); }
static void x_free(void) { g_free(ARG(0) - 64); }
static void x_throw(void) {   /* (obj, type_info*, destructor) */
  uint32_t obj = ARG(0); wr32(obj - 64, ARG(1)); wr32(obj - 60, ARG(2)); wr32(obj - 56, 0); wr32(obj - 48, 0);
  if (tl_trace) fprintf(stderr, "[tl] throw %s from 0x%x\n", tname(ARG(1)), rd32(ESP()));
  raise_from(obj);
}
static void x_begin_catch(void) {
  uint32_t obj = ARG(0) + 16, hdr = obj - 64; int32_t hc = (int32_t)rd32(hdr + 8);
  if (rd32(hdr + 16)) { wr32(hdr + 16, 0); hc = hc < 0 ? -hc : hc; }
  if (hc == 0) { wr32(hdr + 20, caught); caught = obj; }
  wr32(hdr + 8, (uint32_t)(hc + 1));
  RET(rd32(hdr + 12) ? rd32(hdr + 12) : obj);
}
static void x_end_catch(void) {
  uint32_t obj = caught; if (!obj) return;
  uint32_t hdr = obj - 64; int32_t hc = (int32_t)rd32(hdr + 8) - 1;
  wr32(hdr + 8, (uint32_t)hc);
  if (hc <= 0) {
    caught = rd32(hdr + 20);
    if (!rd32(hdr + 16)) {
      uint32_t dtor = rd32(hdr + 4);
      if (dtor) {   /* destructor(obj): cdecl call into game code */
        uint32_t save = ESP(), sp = save - 64; wr32(sp + 4, obj); wr32(sp, 0xfeedf00d); set_ESP(sp);
        rt_call(dtor); set_ESP(save);
      }
      g_free(hdr);
    }
  }
}
static void x_rethrow(void) {
  uint32_t obj = caught; if (!obj) { fprintf(stderr, "[tl] rethrow with no exception\n"); tl_report(); exit(8); }
  wr32(obj - 64 + 16, 1);
  caught = rd32(obj - 64 + 20); wr32(obj - 64 + 8, 0);
  raise_from(obj);
}
static void x_resume(void) { raise_from(ARG(0) + 16); }
static void x_current_type(void) { RET(caught ? rd32(caught - 64) : 0); }

static const struct { const char *name; BridgeFn fn; } TE[] = {
  {"___cxa_allocate_exception", x_alloc}, {"___cxa_free_exception", x_free}, {"___cxa_throw", x_throw},
  {"___cxa_begin_catch", x_begin_catch}, {"___cxa_end_catch", x_end_catch}, {"___cxa_rethrow", x_rethrow},
  {"__Unwind_Resume", x_resume}, {"__Unwind_Resume_or_Rethrow", x_resume}, {"___cxa_current_exception_type", x_current_type},
};
BridgeFn bridge_lookup_eh(const char *name) {
  for (size_t i = 0; i < sizeof TE / sizeof TE[0]; i++) if (!strcmp(TE[i].name, name)) return TE[i].fn;
  return NULL;
}
void bridge_init_eh(void) {
  for (size_t i = 0; i < tl_nimports; i++) {
    const char *n = tl_imports[i].name;
    if (!strcmp(n, "__ZTVN10__cxxabiv117__class_type_infoE")) ti_class = tl_import_addr(i) + 8;
    if (!strcmp(n, "__ZTVN10__cxxabiv120__si_class_type_infoE")) ti_si = tl_import_addr(i) + 8;
    if (!strcmp(n, "__ZTVN10__cxxabiv121__vmi_class_type_infoE")) ti_vmi = tl_import_addr(i) + 8;
  }
}
