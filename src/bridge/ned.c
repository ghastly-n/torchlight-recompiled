/* Replaces Ogre's built-in nedmalloc pool functions with the bridge heap. These definitions override the
   recompiled ones (which are marked weak), so every allocation path inside Ogre lands here.
   Each function behaves like recompiled code: arguments on the game stack, result in EAX, then "ret". */
#include <string.h>
#include "rt_bridge.h"
#define ALIAS 0x7fffffffu   /* header marker for blocks handed out by memalign */
static void ret_(uint32_t v) { RET(v); set_ESP(ESP() + 4); }
static uint32_t ned_size(uint32_t p) { return rd32(p - 8) == ALIAS ? g_size(rd32(p - 4)) : g_size(p); }
static void ned_free(uint32_t p) { if (!p) return; if (rd32(p - 8) == ALIAS) g_free(rd32(p - 4)); else g_free(p); }
void f_20237e8c(void) { ret_(g_malloc(ARG(1))); }                                              /* nedpmalloc(pool, size) */
void f_20237d2e(void) { ned_free(ARG(1)); ret_(0); }                                          /* nedpfree(pool, ptr) */
void f_20238064(void) { uint32_t n = ARG(1) * ARG(2), p = g_malloc(n); memset(P(p), 0, n); ret_(p); }   /* nedpcalloc */
void f_20237f18(void) {                                                                        /* nedprealloc(pool, ptr, size) */
  uint32_t old = ARG(1), n = ARG(2);
  if (!old) { ret_(g_malloc(n)); return; }
  uint32_t p = g_malloc(n), os = ned_size(old); memcpy(P(p), P(old), os < n ? os : n); ned_free(old); ret_(p);
}
void f_20237c7a(void) {                                                                        /* nedpmemalign(pool, align, size) */
  uint32_t al = ARG(1) < 16 ? 16 : ARG(1), n = ARG(2), raw = g_malloc(n + al + 16);
  uint32_t p = (raw + 16 + al - 1) & ~(al - 1);
  wr32(p - 8, ALIAS); wr32(p - 4, raw); ret_(p);
}
void f_20234cf2(void) { ret_(ned_size(ARG(0))); }                                              /* nedblksize(ptr) */
