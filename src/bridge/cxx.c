/* Bridge for libstdc++ (GCC 4.0-era, as shipped with Mac OS X 10.4/10.5) imports.
   std::string / std::wstring are implemented natively but keep GCC's exact copy-on-write layout,
   because the game's own inlined code reads and writes these objects directly:
     object  = one 32-bit pointer to the character data
     data-12 = _Rep { uint32 length; uint32 capacity; int32 refcount }  (refcount -1 = "leaked")
   The empty string points at _Rep::_S_empty_rep_storage + 12 (an imported data block). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imports.h"
#include "rt_bridge.h"

#define NPOS 0xffffffffu
static uint32_t EMPTY[5];        /* indexed by char size (1 or 4): data pointer of the empty rep */

static inline uint32_t rch(uint32_t a, int cs) { return cs == 1 ? (uint8_t)MEM[a] : rd32(a); }
static inline void wch(uint32_t a, int cs, uint32_t c) { if (cs == 1) MEM[a] = (uint8_t)c; else wr32(a, c); }
static uint32_t slen(uint32_t s, int cs) { uint32_t n = 0; while (rch(s + n * cs, cs)) n++; return n; }
static inline uint32_t LEN(uint32_t p) { return rd32(p - 12); }
static inline uint32_t CAP(uint32_t p) { return rd32(p - 8); }
static inline int32_t REF(uint32_t p) { return (int32_t)rd32(p - 4); }

static uint32_t rep_create(uint32_t cap, int cs) {
  uint32_t r = g_malloc(12 + (cap + 1) * cs);
  wr32(r, 0); wr32(r + 4, cap); wr32(r + 8, 0);
  return r + 12;
}
static void set_len(uint32_t p, uint32_t n, int cs) {
  if (p == EMPTY[cs]) return;
  wr32(p - 12, n); wr32(p - 4, 0); wch(p + n * cs, cs, 0);
}
static void dispose(uint32_t p, int cs) {
  if (p == EMPTY[cs]) return;
  if (p == 0) { extern void tl_backtrace(void); static int n; if (n++ < 3) { fprintf(stderr, "[tl] string with no data\n"); tl_backtrace(); } return; }
  int32_t r = REF(p);
  if (r <= 0) g_free(p - 12); else wr32(p - 4, (uint32_t)(r - 1));
}
static uint32_t make(uint32_t src, uint32_t n, int cs, uint32_t extra_cap) {   /* new rep holding src[0..n) */
  if (n == 0 && extra_cap == 0) return EMPTY[cs];
  uint32_t p = rep_create(n > extra_cap ? n : extra_cap, cs);
  if (n) memmove(MEM + p, MEM + src, n * cs);
  set_len(p, n, cs); return p;
}
static uint32_t share(uint32_t p, int cs) {   /* what copy-construction does */
  if (p == EMPTY[cs]) return p;
  if (REF(p) >= 0) { wr32(p - 4, (uint32_t)(REF(p) + 1)); return p; }
  return make(p, LEN(p), cs, 0);              /* leaked reps are cloned, never shared */
}
/* the core edit: replace [pos, pos+n1) of *obj with src[0..n2) */
static void replace_(uint32_t obj, uint32_t pos, uint32_t n1, uint32_t src, uint32_t n2, int cs) {
  uint32_t p = rd32(obj), len = LEN(p);
  if (pos > len) pos = len;
  if (n1 > len - pos) n1 = len - pos;
  uint32_t nl = len - n1 + n2, q = rep_create(nl, cs);
  if (pos) memcpy(MEM + q, MEM + p, pos * cs);
  if (n2) memmove(MEM + q + pos * cs, MEM + src, n2 * cs);   /* src may live inside p: p is still intact */
  if (len - pos - n1) memcpy(MEM + q + (pos + n2) * cs, MEM + p + (pos + n1) * cs, (len - pos - n1) * cs);
  set_len(q, nl, cs);
  if (nl == 0) { g_free(q - 12); q = EMPTY[cs]; }
  dispose(p, cs); wr32(obj, q);
}
static uint32_t unique_leak(uint32_t obj, int cs) {   /* non-const begin()/operator[]: own it and mark leaked */
  uint32_t p = rd32(obj);
  if (p == EMPTY[cs]) return p;
  if (REF(p) > 0) { uint32_t q = make(p, LEN(p), cs, 0); dispose(p, cs); wr32(obj, q); p = q; }
  wr32(p - 4, (uint32_t)-1);
  return p;
}
static int32_t cmp_(uint32_t a, uint32_t na, uint32_t b, uint32_t nb, int cs) {
  uint32_t n = na < nb ? na : nb;
  for (uint32_t i = 0; i < n; i++) {
    int32_t x = cs == 1 ? (int32_t)(uint8_t)MEM[a + i] : (int32_t)rd32(a + 4 * i);
    int32_t y = cs == 1 ? (int32_t)(uint8_t)MEM[b + i] : (int32_t)rd32(b + 4 * i);
    if (x != y) return x < y ? -1 : 1;
  }
  return (int32_t)(na - nb);
}
static uint32_t find_(uint32_t p, uint32_t s, uint32_t n, uint32_t pos, int cs) {
  uint32_t len = LEN(p);
  if (n == 0) return pos <= len ? pos : NPOS;
  for (uint32_t i = pos; n <= len && i <= len - n; i++)
    if (!memcmp(MEM + p + i * cs, MEM + s + 0, n * cs)) return i;
  return NPOS;
}
static uint32_t rfind_(uint32_t p, uint32_t s, uint32_t n, uint32_t pos, int cs) {
  uint32_t len = LEN(p);
  if (n > len) return NPOS;
  uint32_t i = len - n < pos ? len - n : pos;
  for (;; i--) { if (!memcmp(MEM + p + i * cs, MEM + s, n * cs)) return i; if (i == 0) break; }
  return NPOS;
}
static int in_set(uint32_t c, uint32_t set, uint32_t n, int cs) { for (uint32_t k = 0; k < n; k++) if (rch(set + k * cs, cs) == c) return 1; return 0; }

static uint32_t last_of(uint32_t p, uint32_t set, uint32_t n, uint32_t pos, int w, int want) {
  uint32_t len = LEN(p); if (!len) return NPOS; uint32_t i = pos < len - 1 ? pos : len - 1;
  for (;; i--) { if (in_set(rch(p + i * w, w), set, n, w) == want) return i; if (!i) break; } return NPOS;
}
uint32_t tl_make_string(uint32_t src, uint32_t n, int cs) { return make(src, n, cs, 0); }
uint32_t tl_string_data(uint32_t obj) { return rd32(obj); }
uint32_t tl_string_len(uint32_t obj) { return LEN(rd32(obj)); }
/* ---- the functions, written once for both widths ---------------------------------------- */
#define CS_FUNCS(W, cs)                                                                              \
static void W##_ctor(void) { wr32(ARG(0), EMPTY[cs]); }                                           \
static void W##_ctor_copy(void) { wr32(ARG(0), share(rd32(ARG(1)), cs)); }                          \
static void W##_ctor_cstr(void) { uint32_t s = ARG(1); wr32(ARG(0), make(s, slen(s, cs), cs, 0)); } \
static void W##_dtor(void) { dispose(rd32(ARG(0)), cs); }                                         \
static void W##_alloc_hider(void) { wr32(ARG(0), ARG(1)); }                                       \
static void W##_nop(void) { }                                                                     \
static void W##_ibegin(void) { RET(rd32(ARG(0))); }                                               \
static void W##_iend(void) { uint32_t p = rd32(ARG(0)); RET(p + LEN(p) * cs); }                    \
static void W##_replace_safe(void) { replace_(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), cs); RET(ARG(0)); } \
static void W##_set_len_sharable(void) { uint32_t r = ARG(0); if (r + 12 != EMPTY[cs]) set_len(r + 12, ARG(1), cs); } \
static void W##_S_create(void) { RET(rep_create(ARG(0), cs) - 12); }                               \
static void W##_S_construct_nc(void) { uint32_t n = ARG(0), c = ARG(1);                            \
  if (!n) { RET(EMPTY[cs]); return; } uint32_t p = rep_create(n, cs);                               \
  for (uint32_t i = 0; i < n; i++) wch(p + i * cs, cs, c); set_len(p, n, cs); RET(p); }             \
static void W##_append_str(void) { uint32_t o = ARG(0), s = rd32(ARG(1)), p = rd32(o);              \
  replace_(o, LEN(p), 0, s, LEN(s), cs); RET(o); }                                                  \
static void W##_append_cstr(void) { uint32_t o = ARG(0), s = ARG(1); replace_(o, LEN(rd32(o)), 0, s, slen(s, cs), cs); RET(o); } \
static void W##_append_cstrn(void) { uint32_t o = ARG(0); replace_(o, LEN(rd32(o)), 0, ARG(1), ARG(2), cs); RET(o); } \
static void W##_append_nc(void) { uint32_t o = ARG(0), n = ARG(1), c = ARG(2), t = g_malloc((n + 1) * cs); \
  for (uint32_t i = 0; i < n; i++) wch(t + i * cs, cs, c); replace_(o, LEN(rd32(o)), 0, t, n, cs); g_free(t); RET(o); } \
static void W##_assign_str(void) { uint32_t o = ARG(0), np = share(rd32(ARG(1)), cs); dispose(rd32(o), cs); wr32(o, np); RET(o); } \
static void W##_assign_cstr(void) { uint32_t o = ARG(0), s = ARG(1); replace_(o, 0, NPOS, s, slen(s, cs), cs); RET(o); } \
static void W##_begin(void) { RET(unique_leak(ARG(0), cs)); }                                      \
static void W##_end(void) { uint32_t p = unique_leak(ARG(0), cs); RET(p + LEN(p) * cs); }          \
static void W##_cbegin(void) { RET(rd32(ARG(0))); }                                                \
static void W##_cend(void) { uint32_t p = rd32(ARG(0)); RET(p + LEN(p) * cs); }                    \
static void W##_clear(void) { uint32_t o = ARG(0); dispose(rd32(o), cs); wr32(o, EMPTY[cs]); }       \
static void W##_compare_str(void) { uint32_t a = rd32(ARG(0)), b = rd32(ARG(1)); RET((uint32_t)cmp_(a, LEN(a), b, LEN(b), cs)); } \
static void W##_compare_cstr(void) { uint32_t a = rd32(ARG(0)), b = ARG(1); RET((uint32_t)cmp_(a, LEN(a), b, slen(b, cs), cs)); } \
static void W##_find_str(void) { uint32_t p = rd32(ARG(0)), s = rd32(ARG(1)); RET(find_(p, s, LEN(s), ARG(2), cs)); } \
static void W##_find_cstr(void) { uint32_t p = rd32(ARG(0)), s = ARG(1); RET(find_(p, s, slen(s, cs), ARG(2), cs)); } \
static void W##_find_c(void) { uint32_t p = rd32(ARG(0)), c = ARG(1), len = LEN(p);              \
  for (uint32_t i = ARG(2); i < len; i++) if (rch(p + i * cs, cs) == (cs == 1 ? (c & 0xff) : c)) { RET(i); return; } RET(NPOS); } \
static void W##_find_first_of(void) { uint32_t p = rd32(ARG(0)), s = ARG(1), n = slen(s, cs), len = LEN(p); \
  for (uint32_t i = ARG(2); i < len; i++) if (in_set(rch(p + i * cs, cs), s, n, cs)) { RET(i); return; } RET(NPOS); } \
static void W##_find_first_not_of(void) { uint32_t p = rd32(ARG(0)), s = ARG(1), n = slen(s, cs), len = LEN(p); \
  for (uint32_t i = ARG(2); i < len; i++) if (!in_set(rch(p + i * cs, cs), s, n, cs)) { RET(i); return; } RET(NPOS); } \
static void W##_rfind_cstr(void) { uint32_t p = rd32(ARG(0)), s = ARG(1); RET(rfind_(p, s, slen(s, cs), ARG(2), cs)); } \
static void W##_rfind_c(void) { uint32_t p = rd32(ARG(0)), c = ARG(1), len = LEN(p);             \
  if (!len) { RET(NPOS); return; } uint32_t i = ARG(2) < len - 1 ? ARG(2) : len - 1;                 \
  for (;; i--) { if (rch(p + i * cs, cs) == c) { RET(i); return; } if (!i) break; } RET(NPOS); }      \
static void W##_index(void) { uint32_t p = unique_leak(ARG(0), cs); RET(p + ARG(1) * cs); }         \
static void W##_push_back(void) { uint32_t o = ARG(0), t = g_malloc(8); wch(t, cs, ARG(1));         \
  replace_(o, LEN(rd32(o)), 0, t, 1, cs); g_free(t); }                                              \
static void W##_replace_str(void) { uint32_t s = rd32(ARG(3)); replace_(ARG(0), ARG(1), ARG(2), s, LEN(s), cs); RET(ARG(0)); } \
static void W##_replace_cstr(void) { uint32_t s = ARG(3); replace_(ARG(0), ARG(1), ARG(2), s, slen(s, cs), cs); RET(ARG(0)); } \
static void W##_reserve(void) { uint32_t o = ARG(0), p = rd32(o), n = ARG(1);                      \
  if (p != EMPTY[cs] && n <= CAP(p) && REF(p) <= 0) return;                                           \
  if (n == 0 && p == EMPTY[cs]) return;                                                               \
  uint32_t q = make(p, LEN(p), cs, n); dispose(p, cs); wr32(o, q); }                                \
static void W##_substr(void) {   /* returns by hidden pointer: callee pops it (Darwin i386) */     \
  uint32_t res = ARG(0), p = rd32(ARG(1)), pos = ARG(2), n = ARG(3), len = LEN(p);                   \
  if (pos > len) pos = len; if (n > len - pos) n = len - pos;                                         \
  wr32(res, make(p + pos * cs, n, cs, 0)); RET(res); set_ESP(ESP() + 4); }                          \
static void W##_erase(void) { replace_(ARG(0), ARG(1), ARG(2), 0, 0, cs); RET(ARG(0)); }           \
static void W##_find_first_of_str(void) { uint32_t p = rd32(ARG(0)), q = rd32(ARG(1)), len = LEN(p); \
  for (uint32_t i = ARG(2); i < len; i++) if (in_set(rch(p + i * cs, cs), q, LEN(q), cs)) { RET(i); return; } RET(NPOS); } \
static void W##_find_first_not_of_str(void) { uint32_t p = rd32(ARG(0)), q = rd32(ARG(1)), len = LEN(p); \
  for (uint32_t i = ARG(2); i < len; i++) if (!in_set(rch(p + i * cs, cs), q, LEN(q), cs)) { RET(i); return; } RET(NPOS); } \
static void W##_find_last_of(void) { uint32_t s = ARG(1); RET(last_of(rd32(ARG(0)), s, slen(s, cs), ARG(2), cs, 1)); } \
static void W##_find_last_not_of_str(void) { uint32_t q = rd32(ARG(1)); RET(last_of(rd32(ARG(0)), q, LEN(q), ARG(2), cs, 0)); } \
static void W##_at(void) { uint32_t p = unique_leak(ARG(0), cs); RET(p + ARG(1) * cs); }            \
static void W##_cat(void) { RET(rd32(ARG(0)) + ARG(1) * cs); }                                      \
static void W##_compare_sub_cstr(void) { uint32_t p = rd32(ARG(0)), pos = ARG(1), n = ARG(2), s = ARG(3), len = LEN(p); \
  if (pos > len) pos = len; if (n > len - pos) n = len - pos; RET((uint32_t)cmp_(p + pos * cs, n, s, slen(s, cs), cs)); } \
static void W##_compare_sub_str(void) { uint32_t p = rd32(ARG(0)), pos = ARG(1), n = ARG(2), q = rd32(ARG(3)), len = LEN(p); \
  if (pos > len) pos = len; if (n > len - pos) n = len - pos; RET((uint32_t)cmp_(p + pos * cs, n, q, LEN(q), cs)); } \
static void W##_assign_nc(void) { uint32_t o = ARG(0), n = ARG(1), c = ARG(2), t = g_malloc((n + 1) * cs); \
  for (uint32_t i = 0; i < n; i++) wch(t + i * cs, cs, c); replace_(o, 0, NPOS, t, n, cs); g_free(t); RET(o); } \
static void W##_insert_cstrn(void) { replace_(ARG(0), ARG(1), 0, ARG(2), ARG(3), cs); RET(ARG(0)); } \
static void W##_resize(void) { uint32_t o = ARG(0), n = ARG(1), c = ARG(2), len = LEN(rd32(o));       \
  if (n < len) replace_(o, n, NPOS, 0, 0, cs);                                                         \
  else if (n > len) { uint32_t k = n - len, t = g_malloc((k + 1) * cs);                                \
    for (uint32_t i = 0; i < k; i++) wch(t + i * cs, cs, c); replace_(o, len, 0, t, k, cs); g_free(t); } } \
static void W##_ctor_cstrn(void) { wr32(ARG(0), make(ARG(1), ARG(2), cs, 0)); }                     \
static void W##_swap(void) { uint32_t a = ARG(0), b = ARG(1), t = rd32(a); wr32(a, rd32(b)); wr32(b, t); }

CS_FUNCS(S, 1)
CS_FUNCS(Wd, 4)

static void x_exchange_and_add(void) { uint32_t a = ARG(0), old = rd32(a); wr32(a, old + ARG(1)); RET(old); }
static void x_atomic_add(void) { uint32_t a = ARG(0); wr32(a, rd32(a) + ARG(1)); }
static void x_new(void) { RET(g_malloc(ARG(0))); }
static void x_delete(void) { g_free(ARG(0)); }

#include "cxx_table.inc"   /* generated: mangled name -> function */

/* added by hand: more std::string members */
static void S_erase_it(void) {      /* erase(iterator first, iterator last) -> iterator */
  uint32_t o = ARG(0), p = unique_leak(o, 1), pos = ARG(1) - p, n = ARG(2) - ARG(1);
  replace_(o, pos, n, 0, 0, 1); RET(rd32(o) + pos);
}
static void S_replace_cstrn(void) { replace_(ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), 1); RET(ARG(0)); }
static void S_check_length(void) { }   /* lengths here never approach max_size */
static void x_logic_what(void) { RET(rd32(ARG(0) + 4)); }   /* logic_error: vptr, std::string message */
static void x_logic_ctor(void) { wr32(ARG(0) + 4, share(rd32(ARG(1)), 1)); }
static void x_logic_dtor(void) { dispose(rd32(ARG(0) + 4), 1); }
static void b_cxa_call_unexpected(void) {   /* a function broke its exception specification: like the real runtime, give up */
  extern void tl_backtrace(void); fprintf(stderr, "[tl] unexpected exception (std::unexpected); stopping\n"); tl_backtrace(); abort(); }
static const struct { const char *name; BridgeFn fn; } CXX2[] = {
  {"___cxa_call_unexpected", b_cxa_call_unexpected},
  {"__ZNSs5eraseEN9__gnu_cxx17__normal_iteratorIPcSsEES2_", S_erase_it},
  {"__ZNSs7replaceEmmPKcm", S_replace_cstrn},
  {"__ZNKSs15_M_check_lengthEmmPKc", S_check_length},
  {"__ZNKSt11logic_error4whatEv", x_logic_what},
  {"__ZNSt11logic_errorD2Ev", x_logic_dtor},
  {"__ZNSt12length_errorC1ERKSs", x_logic_ctor},
  {"__ZNSt12out_of_rangeC1ERKSs", x_logic_ctor},
};

BridgeFn bridge_lookup_cxx(const char *name) {
  for (size_t i = 0; i < sizeof CXX2 / sizeof CXX2[0]; i++) if (!strcmp(CXX2[i].name, name)) return CXX2[i].fn;
  for (size_t i = 0; i < sizeof CXX / sizeof CXX[0]; i++) if (!strcmp(CXX[i].name, name)) return CXX[i].fn;
  return NULL;
}
void bridge_init_cxx(void) {
  for (size_t i = 0; i < tl_nimports; i++) {
    if (!strcmp(tl_imports[i].name, "__ZNSs4_Rep20_S_empty_rep_storageE")) EMPTY[1] = tl_import_addr(i) + 12;
    if (!strcmp(tl_imports[i].name, "__ZNSbIwSt11char_traitsIwESaIwEE4_Rep20_S_empty_rep_storageE")) EMPTY[4] = tl_import_addr(i) + 12;
  }
}
