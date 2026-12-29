#include <ctype.h>
/* Runtime for the recompiled game: emulated 32-bit memory, start-up binding (what dyld did),
   call routing between recompiled code and bridge functions, and a heap inside the 32-bit space. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "imports.h"
#include "rt_bridge.h"

#ifndef TL_MEM_BASE
uint8_t *MEM;
#endif
uint8_t CPU[0x10000];
typedef struct { uint32_t addr; void (*fn)(void); } TLFunc;
extern const TLFunc tl_funcs[]; extern const size_t tl_nfuncs;

static BridgeFn *impl;            /* per import: bridge implementation or NULL */
static unsigned long *calls;      /* per import: call count */
int tl_trace;

void rt_unsupported(uint32_t at, const char *what) {
  fprintf(stderr, "[tl] unsupported %s at 0x%x\n", what, at); exit(3);
}

static void (*find_func(uint32_t t))(void) {
  size_t lo = 0, hi = tl_nfuncs;
  while (lo < hi) { size_t m = (lo + hi) / 2; if (tl_funcs[m].addr < t) lo = m + 1; else hi = m; }
  return (lo < tl_nfuncs && tl_funcs[lo].addr == t) ? tl_funcs[lo].fn : NULL;
}
static long find_stub(const TLStub *tab, size_t n, uint32_t t) {
  size_t lo = 0, hi = n;
  while (lo < hi) { size_t m = (lo + hi) / 2; if (tab[m].addr < t) lo = m + 1; else hi = m; }
  return (lo < n && tab[lo].addr == t) ? (long)lo : -1;
}

static uint32_t watch_addr, watch_val; static int watch_on;
static void watch_check(const char *what) {
  if (!watch_on) return;
  uint32_t v = rd32(watch_addr);
  if (v != watch_val) { fprintf(stderr, "[tl] WATCH 0x%x: 0x%x -> 0x%x after %s\n", watch_addr, watch_val, v, what); watch_val = v; }
}
const char *tl_cb_current;   /* name of the bridge function or callback being run */
static void call_import(uint32_t i);
void rt_import(uint32_t i) {   /* a call to a bridge function, from a known place */
  if (__builtin_expect(tl_trace | watch_on | !impl[i], 0)) { call_import(i); return; }
  calls[i]++; tl_cb_current = tl_imports[i].name; impl[i](); set_ESP(ESP() + 4);
}
static void call_import(uint32_t i) {
  calls[i]++;
  { static int wi; if (!wi) { wi = 1; if (getenv("TL_WATCH")) { watch_addr = (uint32_t)strtoul(getenv("TL_WATCH"), NULL, 16); watch_on = 1; watch_val = rd32(watch_addr); } } }
  uint32_t ret = rd32(ESP());
  if (tl_trace) fprintf(stderr, "[tl] -> %s (%s) from 0x%x\n", tl_imports[i].name, tl_imports[i].lib, ret);
  if (watch_on && rd32(watch_addr) != watch_val) { static char b[256]; snprintf(b, sizeof b, "code before call to %s from 0x%x (prev ret 0x%x)", tl_imports[i].name, ret, rd32(ESP()+4)); watch_check(b); }
  if (!impl[i]) {
    /* system calls the bridge doesn't cover yet: answer 0 ("nothing"/"failed") and carry on, except for
       the C++ library, where a wrong answer would corrupt memory. TL_STRICT=1 stops on any of them. */
    if (strstr(tl_imports[i].lib, "libstdc++") || getenv("TL_STRICT")) {
      fprintf(stderr, "\n[tl] UNIMPLEMENTED import %s (%s), called from game code at 0x%x\n", tl_imports[i].name, tl_imports[i].lib, ret);
      tl_report(); exit(4);
    }
    if (calls[i] == 1) fprintf(stderr, "[tl] note: %s (%s) is not implemented; returning 0 (from 0x%x)\n", tl_imports[i].name, tl_imports[i].lib, ret);
    RET(0); set_ESP(ESP() + 4); return;
  }
  tl_cb_current = tl_imports[i].name;   /* so messages from shared handlers (e.g. untranslated GL) name the right function */
  impl[i]();
  set_ESP(ESP() + 4);          /* the bridge function "returns": pop the return address */
  watch_check(tl_imports[i].name);
}

/* bridge functions given game-callable addresses (fake vtable slots, callbacks) */
#define FAKE_CB_BASE 0xEC000000u
static BridgeFn cbs[4096]; static const char *cbname[4096]; static uint32_t ncb;
static unsigned long cbcalls[4096];
extern const char *tl_cb_current;   /* name of the bridge callback being run */
void tl_call_stats(void) {   /* which bridge functions the game used, with call counts */
  for (size_t i = 0; i < tl_nimports; i++) if (calls[i]) fprintf(stderr, "[stat] %lu %s\n", (unsigned long)calls[i], tl_imports[i].name);
  for (uint32_t i = 0; i < ncb; i++) if (cbcalls[i]) fprintf(stderr, "[stat] %lu (cb) %s\n", cbcalls[i], cbname[i] ? cbname[i] : "?");
}
uint32_t tl_cb_addr(BridgeFn fn, const char *name) {
  for (uint32_t i = 0; i < ncb; i++) if (cbs[i] == fn && (!name || !cbname[i] || !strcmp(cbname[i], name))) return FAKE_CB_BASE + 16 * i;
  cbs[ncb] = fn; cbname[ncb] = name ? strdup(name) : NULL; return FAKE_CB_BASE + 16 * ncb++;
}
/* how many drawing calls, texture uploads, shader loads and file operations so far (for the slowdown log) */
void tl_perf_counts(unsigned long out[4]) {
  static const char *groups[4][12] = {
    {"glDrawElements", "glDrawArrays", "glDrawRangeElements", "glDrawRangeElementsEXT", "glMultiDrawElements", "glBegin"},
    {"glTexImage2D", "glTexSubImage2D", "glCompressedTexImage2D", "glCompressedTexImage2DARB", "glCompressedTexSubImage2DARB", "gluBuild2DMipmaps"},
    {"glProgramStringARB", "glCompileShader", "glCompileShaderARB", "glLinkProgram", "glLinkProgramARB"},
    {"fopen", "open", "stat", "opendir", "ZNSt14basic_ifstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode", "ZNSt14basic_ifstreamIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode"}};
  static uint32_t imp[4][64], cb[4][64]; static int nimp[4], ncbg[4]; static uint32_t seen_cb;
  static int init; if (!init) { init = 1;
    for (uint32_t i = 0; i < tl_nimports; i++) { const char *n = tl_imports[i].name; while (*n == '_') n++;
      for (int g = 0; g < 4; g++) for (int k = 0; k < 12 && groups[g][k]; k++) if (!strcmp(n, groups[g][k]) && nimp[g] < 64) imp[g][nimp[g]++] = i; } }
  for (; seen_cb < ncb; seen_cb++) if (cbname[seen_cb]) for (int g = 0; g < 4; g++) for (int k = 0; k < 12 && groups[g][k]; k++)
    if (!strcmp(cbname[seen_cb], groups[g][k]) && ncbg[g] < 64) cb[g][ncbg[g]++] = seen_cb;
  for (int g = 0; g < 4; g++) { out[g] = 0; for (int k = 0; k < nimp[g]; k++) out[g] += calls[imp[g][k]]; for (int k = 0; k < ncbg[g]; k++) out[g] += cbcalls[cb[g][k]]; }
}
static uint32_t fixed_addr[16]; static BridgeFn fixed_fn[16]; static int nfixed;
void tl_fixed_addr(uint32_t a, BridgeFn fn) { fixed_addr[nfixed] = a; fixed_fn[nfixed++] = fn; }
typedef struct { uint32_t t, kind; union { BridgeFn fn; uint32_t v; } u; } CE;
enum { C_FUNC = 1, C_IMPORT, C_LOCALSTUB, C_FIXED, C_CB };
enum { CBITS = 18 };   /* 256K entries x 16 bytes: room for every target, small enough to stay in cache */
static CE *cache;
void rt_call(uint32_t t);
void rt_site(uint32_t t, uint32_t *last, void (**fn)(void)) {   /* a computed call that went somewhere new */
  if (cache) {
    uint32_t h = (t * 2654435761u) >> (32 - CBITS);
    while (cache[h].kind && cache[h].t != t) h = (h + 1) & ((1u << CBITS) - 1);
    if (cache[h].kind == C_FUNC) { *fn = cache[h].u.fn; *last = t; cache[h].u.fn(); return; }
  }
  rt_call(t);
}
void rt_call(uint32_t t) {
  /* where each call target leads, remembered for good in an open-addressing table that never evicts. It is
     checked first: every virtual call and import call comes through here, so this is the hottest path. */
  if (!cache) cache = calloc((size_t)1 << CBITS, sizeof *cache);
  uint32_t h = (t * 2654435761u) >> (32 - CBITS);
  while (cache[h].kind && cache[h].t != t) h = (h + 1) & ((1u << CBITS) - 1);
  switch (cache[h].kind) {
    case C_FUNC: cache[h].u.fn(); return;
    case C_IMPORT: call_import(cache[h].u.v); return;
    case C_LOCALSTUB: rt_call(cache[h].u.v); return;
    case C_FIXED: cache[h].u.fn(); set_ESP(ESP() + 4); return;
    case C_CB: { uint32_t i = cache[h].u.v;
      if (tl_trace) fprintf(stderr, "[tl] -> (bridge) %s from 0x%x\n", cbname[i], rd32(ESP()));
      cbcalls[i]++; tl_cb_current = cbname[i]; cbs[i](); set_ESP(ESP() + 4); return; }
  }
  for (int i = 0; i < nfixed; i++) if (fixed_addr[i] == t) { cache[h].t = t; cache[h].kind = C_FIXED; cache[h].u.fn = fixed_fn[i]; rt_call(t); return; }
  if (t >= FAKE_CB_BASE && t < FAKE_CB_BASE + 16 * ncb && (t & 15) == 0) {
    cache[h].t = t; cache[h].kind = C_CB; cache[h].u.v = (t - FAKE_CB_BASE) / 16; rt_call(t); return;
  }
  if (t >= FAKE_FN_BASE && t < FAKE_FN_BASE + 16 * tl_nimports && (t & 15) == 0) {   /* an import called through a pointer */
    cache[h].t = t; cache[h].kind = C_IMPORT; cache[h].u.v = (t - FAKE_FN_BASE) / 16; call_import(cache[h].u.v); return;
  }
  /* import stubs first: their raw bytes were patched by dyld at run time, never run them as code */
  long k = find_stub(tl_localstubs, tl_nlocalstubs, t);
  if (k >= 0) { cache[h].t = t; cache[h].kind = C_LOCALSTUB; cache[h].u.v = tl_localstubs[k].imp; rt_call(tl_localstubs[k].imp); return; }
  k = find_stub(tl_stubs, tl_nstubs, t);
  if (k >= 0) { cache[h].t = t; cache[h].kind = C_IMPORT; cache[h].u.v = tl_stubs[k].imp; call_import(tl_stubs[k].imp); return; }
  void (*fn)(void) = find_func(t);
  if (fn) { cache[h].t = t; cache[h].kind = C_FUNC; cache[h].u.fn = fn; fn(); return; }

  if (t >= FAKE_VT_BASE && t < FAKE_VT_BASE + (tl_nimports << 10)) {
    uint32_t i = (t - FAKE_VT_BASE) >> 10, slot = ((t - FAKE_VT_BASE) & 1023) / 4;
    fprintf(stderr, "\n[tl] UNIMPLEMENTED virtual call: slot %u of %s (%s), from 0x%x\n",
            slot, tl_imports[i].name, tl_imports[i].lib, rd32(ESP()));
    tl_report(); exit(5);
  }
  fprintf(stderr, "\n[tl] call to 0x%08x: not a recompiled function or known import (from 0x%x)\n", t, rd32(ESP()));
  { uint32_t r[8]; memcpy(r, CPU, 32); fprintf(stderr, "[tl] eax %x ecx %x edx %x ebx %x esp %x ebp %x esi %x edi %x\n", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]); }
  tl_report(); exit(2);
}
void rt_jump(uint32_t t) { rt_call(t); }

uint32_t tl_import_addr(uint32_t i) {
  return tl_imports[i].is_data ? FAKE_DATA_BASE + 4096 * i : FAKE_FN_BASE + 16 * i;
}

/* imported data that must hold real values rather than zeros */
static void tl_init_data(const char *n, uint32_t a) {
  /* std::ios_base constants (GCC 4 values): code that reads them from the library, e.g.
     ofstream(name, ios::out | ios::app) or setf(ios::fixed), would otherwise see 0 */
  if (!strcmp(n, "__ZNSt8ios_base3appE")) wr32(a, 1);
  else if (!strcmp(n, "__ZNSt8ios_base5truncE")) wr32(a, 32);
  else if (!strcmp(n, "__ZNSt8ios_base5fixedE")) wr32(a, 4);
  else if (!strcmp(n, "__DefaultRuneLocale")) {
    /* the C locale's character tables, which the inline isalpha/isspace/isdigit/... macros read directly:
       __runetype[256] at 52 (Apple _CTYPE_* flags), __maplower[256] at 1076, __mapupper[256] at 2100 */
    memcpy(P(a), "RuneMagA", 8); memcpy(P(a + 8), "NONE", 5); wr32(a + 48, 0xFFFD);
    for (uint32_t c = 0; c < 256; c++) {
      uint32_t f = 0;
      if (c < 128) {
        if (isalpha((int)c)) f |= 0x100; if (iscntrl((int)c)) f |= 0x200; if (isdigit((int)c)) f |= 0x400; if (isgraph((int)c)) f |= 0x800;
        if (islower((int)c)) f |= 0x1000; if (ispunct((int)c)) f |= 0x2000; if (isspace((int)c)) f |= 0x4000; if (isupper((int)c)) f |= 0x8000;
        if (isxdigit((int)c)) f |= 0x10000; if (c == ' ' || c == '\t') f |= 0x20000; if (isprint((int)c)) f |= 0x40000 | 0x40000000u;
        if (isdigit((int)c)) f |= c - '0'; else if (isxdigit((int)c)) f |= (uint32_t)(tolower((int)c) - 'a' + 10);
      }
      wr32(a + 52 + 4 * c, f);
      wr32(a + 1076 + 4 * c, c < 128 ? (uint32_t)tolower((int)c) : c);
      wr32(a + 2100 + 4 * c, c < 128 ? (uint32_t)toupper((int)c) : c);
    }
  }
}
void tl_bind(void) {
  impl = calloc(tl_nimports, sizeof *impl); calls = calloc(tl_nimports, sizeof *calls);
  size_t have = 0;
  for (size_t i = 0; i < tl_nimports; i++) {
    impl[i] = bridge_lookup(tl_imports[i].name);
    if (impl[i]) have++;
    if (tl_imports[i].is_data && !strncmp(tl_imports[i].name, "__ZTV", 5))   /* fake vtables */
      for (uint32_t s = 0; s < 256; s++) wr32(FAKE_DATA_BASE + 4096 * i + 4 * s, FAKE_VT_BASE + (i << 10) + 4 * s);
    if (tl_imports[i].is_data) tl_init_data(tl_imports[i].name, tl_import_addr(i));
  }
  for (size_t k = 0; k < tl_nptrfix; k++) {
    const TLPtrFix *p = &tl_ptrfix[k];
    uint32_t v = p->imp < 0 ? (uint32_t)p->addend : tl_import_addr(p->imp) + p->addend;
    if (p->pcrel) v -= p->addr + 4;
    wr32(p->addr, v);
  }
  bridge_init_data(); { extern void bridge_init_cxx(void); bridge_init_cxx(); }
  fprintf(stderr, "[tl] bound %zu imports (%zu implemented), %zu pointer slots\n", tl_nimports, have, tl_nptrfix);
}

void tl_report(void) {
  size_t used = 0, have = 0;
  for (size_t i = 0; i < tl_nimports; i++) { if (calls[i]) used++; if (impl[i]) have++; }
  fprintf(stderr, "[tl] imports implemented: %zu of %zu; distinct imports called this run: %zu\n", have, tl_nimports, used);
  if (getenv("TL_LISTMISSING")) for (size_t i = 0; i < tl_nimports; i++) if (!impl[i]) fprintf(stderr, "[missing] %s %s\n", tl_imports[i].name, tl_imports[i].lib);
}

/* ---- heap inside the 32-bit address space ------------------------------------------------- */
#define HEAP_LO 0x24000000u   /* the game image ends at 0x23675000 */
#define HEAP_HI 0xBE000000u
enum { NCLS = 128 };
static uint32_t brk_ = HEAP_LO, freelist[NCLS];
static uint64_t heap_live;   /* bytes in blocks currently handed out */
void tl_heap_stats(uint32_t *reserved_mb, uint32_t *live_mb) { *reserved_mb = (brk_ - HEAP_LO) >> 20; *live_mb = (uint32_t)(heap_live >> 20); }
/* block sizes: every 16 bytes up to 128, then four steps per doubling (160, 192, 224, 256, 320 ...). All are multiples of 16. */
static int cls(uint32_t n) { if (n <= 128) return n <= 16 ? 0 : (int)((n + 15) / 16) - 1; int k = 31 - __builtin_clz(n - 1); return 8 + (k - 7) * 4 + (int)(((n - 1) >> (k - 2)) & 3); }
static uint32_t csize(int c) { if (c < 8) return 16u * (c + 1); c -= 8; return (uint32_t)(5 + (c & 3)) << (c / 4 + 5); }
/* TL_HEAPPROF: remember who allocated each live block, to find leaks (tl_heap_dump prints the totals).
   Indexed directly by address (blocks are 16-byte aligned); covers the first 512 MB of the heap. */
static int heapprof = -1; static uint32_t *hp_caller, *hp_size; enum { HPBITS = 25 };
static void hp_put(uint32_t b, uint32_t caller, uint32_t sz) { uint32_t i = (b - HEAP_LO) >> 4; if (i < (1u << HPBITS)) { hp_caller[i] = caller; hp_size[i] = sz; } }
static void hp_del(uint32_t b) { uint32_t i = (b - HEAP_LO) >> 4; if (i < (1u << HPBITS)) hp_caller[i] = 0; }
void tl_heap_dump(const char *tag) {
  if (heapprof <= 0) return;
  enum { N = 1 << 20 }; static uint32_t c[N], bytes[N], cnt[N]; memset(c, 0, sizeof c); memset(bytes, 0, sizeof bytes); memset(cnt, 0, sizeof cnt);
  uint32_t used = 0;
  for (uint32_t h = 0; h < (1u << HPBITS); h++) if (hp_caller[h]) {
    uint32_t k = (hp_caller[h] * 2654435761u) >> 12; while (c[k] && c[k] != hp_caller[h]) k = (k + 1) & (N - 1);
    if (!c[k] && ++used > N / 2) break;
    c[k] = hp_caller[h]; bytes[k] += hp_size[h]; cnt[k]++;
  }
  FILE *f = fopen("/tmp/heapprof.txt", "a"); if (!f) return;
  for (int k = 0; k < N; k++) if (c[k]) fprintf(f, "%s 0x%x %u %u\n", tag, c[k], bytes[k], cnt[k]);
  fclose(f);
}
uint32_t g_malloc(uint32_t n) {
  if (n == 0) n = 1;
  if (n > 0x70000000u) { fprintf(stderr, "[tl] out of game heap (one block of %u bytes)\n", n); exit(6); }
  int c = cls(n + 8); uint32_t sz = csize(c);
  uint32_t b;
  if (freelist[c]) { b = freelist[c]; freelist[c] = rd32(b + 8); }   /* (header rewritten below clears the free mark) */
  else { b = brk_; if (sz > HEAP_HI - brk_) { fprintf(stderr, "[tl] out of game heap\n"); exit(6); } brk_ += sz; }
  wr32(b, (uint32_t)c); wr32(b + 4, n); heap_live += sz;
  if (heapprof < 0) { heapprof = getenv("TL_HEAPPROF") != NULL; if (heapprof) { hp_caller = calloc(1u << HPBITS, 4); hp_size = calloc(1u << HPBITS, 4); } }
  if (heapprof) { uint32_t caller = rd32(ESP()); if (caller >= 0xEC000000u || caller < 0x1000) caller = rd32(ESP() + 4); hp_put(b, caller, n); }
  { static long ht = -2; if (ht == -2) { const char *e = getenv("TL_HEAPTRACE"); ht = e ? (long)strtoul(e, 0, 16) : -1; }
    if (ht >= 0 && (uint32_t)ht >= b && (uint32_t)ht < b + sz) fprintf(stderr, "[heap] malloc(%u) -> 0x%x caller 0x%x/0x%x\n", n, b + 8, rd32(ESP()), rd32(ESP() + 4)); }
  return b + 8;
}
void g_free(uint32_t p) {
  if (!p) return;
  uint32_t b = p - 8; uint32_t c = rd32(b);
  if (c & 0x80000000u) {   /* already free */
    static int reported;
    if (reported++ < 5) { extern void tl_backtrace(void); fprintf(stderr, "[tl] DOUBLE FREE of 0x%x (caller 0x%x)\n", p, rd32(ESP())); tl_backtrace(); }
    return;
  }
  if (c >= NCLS) { fprintf(stderr, "[tl] free of non-heap pointer 0x%x (caller 0x%x)\n", p, rd32(ESP())); return; }
  { static int hi; static const char *e; if (!hi) { hi = 1; e = getenv("TL_HEAPTRACE"); } if (e) { uint32_t h = strtoul(e, 0, 16); if (h >= b && h < b + csize((int)c)) fprintf(stderr, "[heap] free(0x%x) caller 0x%x/0x%x\n", p, rd32(ESP()), rd32(ESP() + 4)); } }
  wr32(b, c | 0x80000000u); heap_live -= csize((int)c);
  if (heapprof > 0) hp_del(b);
  wr32(b + 8, freelist[c]); freelist[c] = b;
}
uint32_t g_size(uint32_t p) { return p ? rd32(p - 4) : 0; }
