/* Bridge: CoreFoundation collections and numbers, CoreGraphics display modes, imported k* constants,
   and the remaining small libstdc++ pieces (string accessors, runtime_error, dynamic_cast, ...). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imports.h"
#include "rt_bridge.h"
#define B(name) static void name(void)
void rt_call(uint32_t t);

enum { T_ARR = 0x52524154, T_DICT = 0x54434944, T_NUM = 0x4d554e54, T_BOOL = 0x4c4f4f42 };
static uint32_t cfstr_isa;
static uint32_t cfstring(const char *s) {   /* same 16-byte layout as compiled-in constant CFStrings */
  uint32_t o = g_malloc(16), d = g_malloc((uint32_t)strlen(s) + 1); strcpy(P(d), s);
  wr32(o, cfstr_isa); wr32(o + 4, 0x7c8); wr32(o + 8, d); wr32(o + 12, (uint32_t)strlen(s)); return o;
}
static int cf_is_str(uint32_t o) { return o && rd32(o) == cfstr_isa; }
static int cf_eq(uint32_t a, uint32_t b) { return a == b || (cf_is_str(a) && cf_is_str(b) && !strcmp(P(rd32(a + 8)), P(rd32(b + 8)))); }

/* arrays: { tag, count, cap, items* } */
static uint32_t arr_new(uint32_t cap) { uint32_t o = g_malloc(16); wr32(o, T_ARR); wr32(o + 4, 0); wr32(o + 8, cap ? cap : 8); wr32(o + 12, g_malloc(4 * (cap ? cap : 8))); return o; }
static void arr_add(uint32_t a, uint32_t v) {
  uint32_t n = rd32(a + 4), cap = rd32(a + 8);
  if (n == cap) { uint32_t ni = g_malloc(8 * cap); memcpy(P(ni), P(rd32(a + 12)), 4 * cap); g_free(rd32(a + 12)); wr32(a + 12, ni); wr32(a + 8, 2 * cap); }
  wr32(rd32(a + 12) + 4 * n, v); wr32(a + 4, n + 1);
}
B(b_CFArrayCreateMutable) { RET(arr_new(ARG(1))); }
B(b_CFArrayAppendValue) { extern void tl_cf_retain(uint32_t); tl_cf_retain(ARG(1)); arr_add(ARG(0), ARG(1)); }
B(b_CFArrayGetCount) { uint32_t a = ARG(0); RET(a && (rd32(a) == T_ARR) ? rd32(a + 4) : (a ? rd32(a + 4) : 0)); }
B(b_CFArrayGetValueAtIndex) { uint32_t a = ARG(0), i = ARG(1);
  if (rd32(a) == T_ARR) RET(rd32(rd32(a + 12) + 4 * i)); else RET(rd32(a + 8 + 4 * i)); }   /* also CFArrayCreate's layout */
static uint32_t sort_fn, sort_ctx;
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
static int sort_cmp(const void *x, const void *y) { uint32_t a[3] = {*(const uint32_t *)x, *(const uint32_t *)y, sort_ctx}; return (int)bridge_call_game(sort_fn, 3, a); }
B(b_CFArraySortValues) {   /* (array, CFRange{loc,len}, comparator, context) */
  uint32_t a = ARG(0), loc = ARG(1), len = ARG(2); sort_fn = ARG(3); sort_ctx = ARG(4);
  uint32_t *tmp = malloc(4 * len); memcpy(tmp, P(rd32(a + 12) + 4 * loc), 4 * len);
  qsort(tmp, len, 4, sort_cmp); memcpy(P(rd32(a + 12) + 4 * loc), tmp, 4 * len); free(tmp);
}
/* dictionaries: { tag, count, keys*, values* } */
static uint32_t dict_new(int n, const uint32_t *k, const uint32_t *v) {
  uint32_t o = g_malloc(16), ks = g_malloc(4 * n), vs = g_malloc(4 * n);
  for (int i = 0; i < n; i++) { wr32(ks + 4 * i, k[i]); wr32(vs + 4 * i, v[i]); }
  wr32(o, T_DICT); wr32(o + 4, (uint32_t)n); wr32(o + 8, ks); wr32(o + 12, vs); return o;
}
B(b_CFDictionaryGetValue) { uint32_t d = ARG(0), key = ARG(1);
  if (!d || rd32(d) != T_DICT) { RET(0); return; }
  for (uint32_t i = 0; i < rd32(d + 4); i++) if (cf_eq(rd32(rd32(d + 8) + 4 * i), key)) { RET(rd32(rd32(d + 12) + 4 * i)); return; }
  RET(0); }
/* numbers: { tag, pad, double } */
static uint32_t num_new(double v) { uint32_t o = g_malloc(16); wr32(o, T_NUM); memcpy(P(o + 8), &v, 8); return o; }
B(b_CFNumberGetValue) {   /* (number, type, void *out) */
  uint32_t n = ARG(0), t = ARG(1), out = ARG(2); double v = 0; if (n && rd32(n) == T_NUM) memcpy(&v, P(n + 8), 8);
  if (t == 12 || t == 5) { float f = (float)v; memcpy(P(out), &f, 4); }
  else if (t == 13 || t == 6) memcpy(P(out), &v, 8);
  else if (t == 4 || t == 11) { int64_t x = (int64_t)v; memcpy(P(out), &x, 8); }
  else if (t == 1 || t == 7) MEM[out] = (uint8_t)(int)v;
  else if (t == 2 || t == 8) { int16_t x = (int16_t)v; memcpy(P(out), &x, 2); }
  else wr32(out, (uint32_t)(int32_t)v);
  RET(1); }
static uint32_t cf_true, cf_false;
B(b_CFBooleanGetValue) { RET(ARG(0) == cf_true); }

/* CoreGraphics display modes: an array of dictionaries keyed by the imported kCGDisplay* strings */
static uint32_t k_width, k_height, k_bpp, k_refresh, k_mode, modes;
/* the usual 16:9/16:10/4:3 sizes, then sharper ones up to the screen's own pixel size (Retina) */
static int nmodes, mode_wh[32][2];
static void build_modes(void) {
  static const int base[][2] = {{800, 600}, {1024, 768}, {1280, 720}, {1280, 800}, {1280, 1024}, {1366, 768}, {1440, 900}, {1600, 900},
                                {1680, 1050}, {1920, 1080}, {1920, 1200}, {2048, 1280}, {2560, 1440}, {2560, 1600}, {2880, 1800},
                                {3024, 1964}, {3456, 2234}, {3840, 2160}, {5120, 2880}};
  extern void plat_screen_pixels(int *, int *); int sw = 0, sh = 0; plat_screen_pixels(&sw, &sh);
  if (sw < 800 || sh < 600) { sw = 1920; sh = 1200; }
  for (unsigned i = 0; i < sizeof base / sizeof base[0]; i++)
    if (i < 11 || (base[i][0] <= sw && base[i][1] <= sh)) { mode_wh[nmodes][0] = base[i][0]; mode_wh[nmodes][1] = base[i][1]; nmodes++; }
  int have = 0; for (int i = 0; i < nmodes; i++) if (mode_wh[i][0] == sw && mode_wh[i][1] == sh) have = 1;
  if (!have && nmodes < 32) { mode_wh[nmodes][0] = sw; mode_wh[nmodes][1] = sh; nmodes++; }   /* the panel itself */
  modes = arr_new(32);
  for (int i = 0; i < nmodes; i++) {
    uint32_t k[5] = {k_width, k_height, k_bpp, k_refresh, k_mode}, v[5] = {num_new(mode_wh[i][0]), num_new(mode_wh[i][1]), num_new(32), num_new(60), num_new(i)};
    arr_add(modes, dict_new(5, k, v));
  }
}
B(b_CGDisplayAvailableModes) { if (!modes) build_modes(); RET(modes); }
B(b_CGDisplayBestModeForParameters) {   /* (display, bpp, width, height, boolean_t *exact): the mode of that size */
  if (!modes) build_modes();
  if (ARG(4)) wr32(ARG(4), 1);
  uint32_t w = ARG(2), h = ARG(3);
  { extern int tl_game_w, tl_game_h; if (w >= 320 && h >= 200) { tl_game_w = (int)w; tl_game_h = (int)h; } }   /* full screen at this size */
  static uint32_t made[32][3]; static int nmade;
  for (int i = 0; i < nmodes; i++) if ((uint32_t)mode_wh[i][0] == w && (uint32_t)mode_wh[i][1] == h) { RET(rd32(rd32(modes + 12) + 4 * (uint32_t)i)); return; }
  for (int i = 0; i < nmade; i++) if (made[i][0] == w && made[i][1] == h) { RET(made[i][2]); return; }
  uint32_t k[5] = {k_width, k_height, k_bpp, k_refresh, k_mode}, v[5] = {num_new((int)w), num_new((int)h), num_new(32), num_new(60), num_new(100 + nmade)};
  uint32_t d = dict_new(5, k, v);
  if (nmade < 32) { made[nmade][0] = w; made[nmade][1] = h; made[nmade][2] = d; nmade++; }
  RET(d);
}

/* ---- small libstdc++ pieces ----------------------------------------------------------------- */
B(s_size) { uint32_t p = rd32(ARG(0)); RET(rd32(p - 12)); }
B(s_data) { RET(rd32(ARG(0))); }
B(s_index_const) { RET(rd32(ARG(0)) + ARG(1)); }
B(w_index_const) { RET(rd32(ARG(0)) + 4 * ARG(1)); }
B(s_empty_rep) { RET(0); }   /* replaced at init with the real empty rep address */
static uint32_t empty_rep_s, empty_rep_w;
B(s_empty_rep_s) { RET(empty_rep_s); }
B(w_empty_rep_w) { RET(empty_rep_w); }
B(rep_refdata) { RET(ARG(0) + 12); }
B(alloc_copy) { }
B(x_nop2) { }
B(x_throw_bad_alloc) { fprintf(stderr, "[tl] std::bad_alloc thrown\n"); tl_report(); exit(7); }
B(x_new_nothrow) { RET(g_malloc(ARG(0))); }
B(x_delete_nothrow) { g_free(ARG(0)); }
B(rb_decrement_const) { extern void x_rb_decrement(void); x_rb_decrement(); }
B(list_swap) {   /* static void swap(_List_node_base& x, _List_node_base& y) */
  uint32_t x = ARG(0), y = ARG(1), xn = rd32(x), yn = rd32(y);
  uint32_t ex = xn != x, ey = yn != y;
  uint32_t t0 = rd32(x), t1 = rd32(x + 4); wr32(x, rd32(y)); wr32(x + 4, rd32(y + 4)); wr32(y, t0); wr32(y + 4, t1);
  if (ey) { wr32(rd32(x + 4), x); wr32(rd32(x) + 4, x); } else { wr32(x, x); wr32(x + 4, x); }
  if (ex) { wr32(rd32(y + 4), y); wr32(rd32(y) + 4, y); } else { wr32(y, y); wr32(y + 4, y); }
}
/* std::runtime_error { vptr; std::string msg; }  vptr points at an imported vtable block */
static uint32_t vt_runtime_error;
B(re_ctor) { wr32(ARG(0), vt_runtime_error); uint32_t s = rd32(ARG(1)); wr32(ARG(0) + 4, tl_make_string(s, rd32(s - 12), 1)); }
B(re_what) { RET(rd32(ARG(0) + 4)); }
B(ios_not) { RET((rd32(ARG(0) + 20) & 5) != 0); }
B(x_get_exception_ptr) { RET(ARG(0) + 16); }
extern int tl_rtti_derives(uint32_t t, uint32_t want, uint32_t obj, uint32_t *adj);
B(x_dynamic_cast) {   /* (const void *src, src_type, dst_type, ptrdiff_t hint) */
  uint32_t src = ARG(0); if (!src) { RET(0); return; }
  uint32_t vp = rd32(src), whole = src + rd32(vp - 8), wt = rd32(vp - 4), adj = 0;
  RET(tl_rtti_derives(wt, ARG(2), whole, &adj) ? adj : 0);
}
/* ---- a few libSystem leftovers ------------------------------------------------------------- */
#include <ctype.h>
#include <wchar.h>
B(c_tolower) { RET((uint32_t)tolower((int)ARG(0))); } B(c_toupper) { RET((uint32_t)toupper((int)ARG(0))); }
B(c_isalnum) { RET(!!isalnum((int)ARG(0))); } B(c_isxdigit) { RET(!!isxdigit((int)ARG(0))); } B(c_isatty) { RET(0); }
B(c_atof) { extern double atof(const char *); RETF(atof(P(ARG(0)))); }
B(c_strncat) { strncat(P(ARG(0)), P(ARG(1)), ARG(2)); RET(ARG(0)); }
B(c_strspn) { RET((uint32_t)strspn(P(ARG(0)), P(ARG(1)))); }
B(c_strpbrk) { char *r = strpbrk(P(ARG(0)), P(ARG(1))); RET(r ? (uint32_t)(r - (char *)MEM) : 0); }
B(c_putchar) { putchar((int)ARG(0)); RET(ARG(0)); }
B(c_setlocale) { static uint32_t c; if (!c) { c = g_malloc(2); strcpy(P(c), "C"); } RET(c); }
B(c_wcsncmp) { uint32_t a = ARG(0), b = ARG(1), n = ARG(2);
  for (uint32_t i = 0; i < n; i++) { int32_t x = (int32_t)rd32(a + 4 * i), y = (int32_t)rd32(b + 4 * i); if (x != y) { RET(x < y ? (uint32_t)-1 : 1); return; } if (!x) break; } RET(0); }
B(c_fileno) { RET(2); }
B(ns_log) { fprintf(stderr, "[tl] NSLog called\n"); }

B(b_LSOpenApplication) {   /* only used by RelaunchTorchlight(): restart this program when the game exits */
  extern int tl_relaunch; tl_relaunch = 1; if (ARG(1)) wr32(ARG(1), 0); RET(0); }
static const struct { const char *name; BridgeFn fn; } TM[] = {
  {"_CFArrayCreateMutable", b_CFArrayCreateMutable}, {"_CFArrayAppendValue", b_CFArrayAppendValue},
  {"_CFArrayGetCount", b_CFArrayGetCount}, {"_CFArrayGetValueAtIndex", b_CFArrayGetValueAtIndex},
  {"_CFArraySortValues", b_CFArraySortValues}, {"_CFDictionaryGetValue", b_CFDictionaryGetValue},
  {"_CFNumberGetValue", b_CFNumberGetValue}, {"_CFBooleanGetValue", b_CFBooleanGetValue},
  {"_LSOpenApplication", b_LSOpenApplication}, {"_CGDisplayAvailableModes", b_CGDisplayAvailableModes}, {"_CGDisplayBestModeForParameters", b_CGDisplayBestModeForParameters},
  {"__ZNKSs4sizeEv", s_size}, {"__ZNKSs6lengthEv", s_size}, {"__ZNKSs5c_strEv", s_data}, {"__ZNKSs4dataEv", s_data},
  {"__ZNKSsixEm", s_index_const},
  {"__ZNKSbIwSt11char_traitsIwESaIwEE4sizeEv", s_size}, {"__ZNKSbIwSt11char_traitsIwESaIwEE5c_strEv", s_data},
  {"__ZNKSbIwSt11char_traitsIwESaIwEE7_M_dataEv", s_data}, {"__ZNKSbIwSt11char_traitsIwESaIwEEixEm", w_index_const},
  {"__ZNSbIwSt11char_traitsIwESaIwEE12_S_empty_repEv", w_empty_rep_w}, {"__ZNSs12_S_empty_repEv", s_empty_rep_s},
  {"__ZNSbIwSt11char_traitsIwESaIwEE4_Rep10_M_refdataEv", rep_refdata}, {"__ZNSs4_Rep10_M_refdataEv", rep_refdata},
  {"__ZNSaIcEC2ERKS_", alloc_copy}, {"__ZNSaIcEC1ERKS_", alloc_copy}, {"__ZNSt9exceptionD2Ev", x_nop2},
  {"__ZNSt13runtime_errorC2ERKSs", re_ctor}, {"__ZNSt13runtime_errorD2Ev", x_nop2}, {"__ZNKSt13runtime_error4whatEv", re_what},
  {"__ZSt17__throw_bad_allocv", x_throw_bad_alloc}, {"__ZnwmRKSt9nothrow_t", x_new_nothrow}, {"__ZdlPvRKSt9nothrow_t", x_delete_nothrow},
  {"__ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base", rb_decrement_const},
  {"__ZNSt15_List_node_base4swapERS_S0_", list_swap}, {"__ZNKSt9basic_iosIcSt11char_traitsIcEEntEv", ios_not},
  {"___cxa_get_exception_ptr", x_get_exception_ptr}, {"___dynamic_cast", x_dynamic_cast},
  {"___tolower", c_tolower}, {"___toupper", c_toupper}, {"_isalnum", c_isalnum}, {"_isxdigit", c_isxdigit}, {"_isatty", c_isatty},
  {"_atof", c_atof}, {"_strncat", c_strncat}, {"_strspn", c_strspn}, {"_strpbrk", c_strpbrk}, {"_putchar", c_putchar},
  {"_setlocale", c_setlocale}, {"_wcsncmp", c_wcsncmp}, {"_fileno", c_fileno}, {"_NSLog", ns_log},
};
BridgeFn bridge_lookup_cfmore(const char *name) {
  for (size_t i = 0; i < sizeof TM / sizeof TM[0]; i++) if (!strcmp(TM[i].name, name)) return TM[i].fn;
  return NULL;
}
void bridge_init_cfmore(void) {
  for (size_t i = 0; i < tl_nimports; i++)
    if (!strcmp(tl_imports[i].name, "___CFConstantStringClassReference")) cfstr_isa = tl_import_addr(i);
  for (size_t i = 0; i < tl_nimports; i++) {
    const char *n = tl_imports[i].name; uint32_t a = tl_import_addr(i);
    if (!tl_imports[i].is_data) continue;
    if (!strcmp(n, "_kCFBooleanTrue")) { cf_true = g_malloc(8); wr32(cf_true, T_BOOL); wr32(a, cf_true); continue; }
    if (!strcmp(n, "_kCFBooleanFalse")) { cf_false = g_malloc(8); wr32(cf_false, T_BOOL); wr32(a, cf_false); continue; }
    if (!strcmp(n, "_kCFAllocatorDefault")) continue;
    if (n[0] == '_' && n[1] == 'k' && n[2] >= 'A' && n[2] <= 'Z') {   /* CFStringRef constants: give each its own string */
      uint32_t s = cfstring(n + 1); wr32(a, s);
      if (!strcmp(n, "_kCGDisplayWidth")) k_width = s; else if (!strcmp(n, "_kCGDisplayHeight")) k_height = s;
      else if (!strcmp(n, "_kCGDisplayBitsPerPixel")) k_bpp = s; else if (!strcmp(n, "_kCGDisplayRefreshRate")) k_refresh = s;
      else if (!strcmp(n, "_kCGDisplayMode")) k_mode = s;
    }
    if (!strcmp(n, "__ZNSt8ios_base3appE")) wr32(a, 1);
    if (!strcmp(n, "__ZNSt8ios_base5truncE")) wr32(a, 32);
    if (!strcmp(n, "__ZNSt8ios_base6binaryE")) wr32(a, 4);
    if (!strcmp(n, "__ZNSt8ios_base2inE")) wr32(a, 8);
    if (!strcmp(n, "__ZNSt8ios_base3outE")) wr32(a, 16);
    if (!strcmp(n, "__ZTVSt13runtime_error")) vt_runtime_error = a + 8;
    if (!strcmp(n, "__ZNSs4_Rep20_S_empty_rep_storageE")) empty_rep_s = a;
    if (!strcmp(n, "__ZNSbIwSt11char_traitsIwESaIwEE4_Rep20_S_empty_rep_storageE")) empty_rep_w = a;
  }
  if (!k_width) k_width = cfstring("Width");
  if (!k_height) k_height = cfstring("Height");
  if (!k_bpp) k_bpp = cfstring("BitsPerPixel");
  if (!k_refresh) k_refresh = cfstring("RefreshRate");
  if (!k_mode) k_mode = cfstring("Mode");
}
