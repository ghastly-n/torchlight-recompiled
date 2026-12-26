// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 ghastly-n. Written after functions of OGRE 1.6: see CREDITS.md
/* Character animation: bends each model's vertices to its skeleton, every frame, on the processor. It was the
   busiest single function of the game while playing. This is Ogre's softwareVertexSkinning written directly
   for the host, four numbers at a time. (The game's own "hardware skinning" setting needs shader programs that the Mac version
   doesn't come with.) TL_ORIGSKIN=1 uses the game's version; TL_CHECKSKIN=1 runs both and compares. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "rt_bridge.h"
typedef float v4 __attribute__((vector_size(16), aligned(4)));
void orig_f_201006ae(void);
static inline v4 ld(const uint8_t *p) { v4 v; memcpy(&v, p, 16); return v; }
static inline v4 splat(float x) { return (v4){x, x, x, x}; }
static inline float dot3(v4 a, float x, float y, float z) { return a[0] * x + a[1] * y + a[2] * z; }

static void skin(void) {
  /* (this, srcPos, dstPos, srcNorm, dstNorm, weights, indices, matrices, strides: srcPos, dstPos, srcNorm, dstNorm, weights, indices; weights per vertex, vertices) */
  const uint8_t *sp = MEM + ARG(1), *sn = ARG(3) ? MEM + ARG(3) : NULL, *w = MEM + ARG(5), *ix = MEM + ARG(6);
  uint8_t *dp = MEM + ARG(2), *dn = MEM + ARG(4); uint32_t mats = ARG(7);
  uint32_t ssp = ARG(8), sdp = ARG(9), ssn = ARG(10), sdn = ARG(11), sw = ARG(12), si = ARG(13), nw = ARG(14), n = ARG(15);
  uint32_t mi[256]; memset(mi, 0, sizeof mi);          /* matrix addresses, fetched when first used */
  for (uint32_t i = 0; i < n; i++, sp += ssp, dp += sdp, w += sw, ix += si) {
    v4 r0 = {0}, r1 = {0}, r2 = {0};                     /* the blended bone matrix, by rows */
    for (uint32_t j = 0; j < nw; j++) {
      float f; memcpy(&f, w + 4 * j, 4); if (f == 0) continue;
      uint32_t b = ix[j], m = mi[b]; if (!m) m = mi[b] = rd32(mats + 4 * b);
      const uint8_t *q = MEM + m; v4 s = splat(f);
      r0 += ld(q) * s; r1 += ld(q + 16) * s; r2 += ld(q + 32) * s;
    }
    float v[3], o[3]; memcpy(v, sp, 12);
    o[0] = dot3(r0, v[0], v[1], v[2]) + r0[3]; o[1] = dot3(r1, v[0], v[1], v[2]) + r1[3]; o[2] = dot3(r2, v[0], v[1], v[2]) + r2[3];
    memcpy(dp, o, 12);
    if (sn) {
      memcpy(v, sn, 12);
      float x = dot3(r0, v[0], v[1], v[2]), y = dot3(r1, v[0], v[1], v[2]), z = dot3(r2, v[0], v[1], v[2]), l = sqrtf(x * x + y * y + z * z);
      if (l > 1e-08f) { l = 1.0f / l; x *= l; y *= l; z *= l; }
      o[0] = x; o[1] = y; o[2] = z; memcpy(dn, o, 12); sn += ssn; dn += sdn;
    }
  }
}
static void check(void) {
  uint32_t n = ARG(15), a[16]; for (int i = 0; i < 16; i++) a[i] = ARG(i);
  static double worst, worstn; static unsigned long verts, calls; float *keep = malloc((size_t)n * 24);
  skin();
  for (uint32_t i = 0; i < n; i++) { memcpy(keep + 6 * i, MEM + a[2] + i * a[9], 12); if (a[3]) memcpy(keep + 6 * i + 3, MEM + a[4] + i * a[11], 12); }
  orig_f_201006ae();
  for (uint32_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) { float f; memcpy(&f, MEM + a[2] + i * a[9] + 4 * k, 4); double d = fabs(f - keep[6 * i + k]); if (d > worst || d != d) worst = d;
    if (a[3]) { memcpy(&f, MEM + a[4] + i * a[11] + 4 * k, 4); d = fabs(f - keep[6 * i + 3 + k]); if (d > worstn || d != d) worstn = d; } }
  free(keep); verts += n;
  if (++calls % 500 == 0) fprintf(stderr, "[skin] %lu calls, %lu vertices: largest difference %.3g in position, %.3g in direction\n", calls, verts, worst, worstn);
}
void f_201006ae(void) {
  static int mode = -1; if (mode < 0) mode = getenv("TL_CHECKSKIN") ? 2 : getenv("TL_ORIGSKIN") ? 1 : 0;
  if (mode == 1) { orig_f_201006ae(); return; }
  if (mode == 2) { check(); return; }
  skin(); set_ESP(ESP() + 4);
}
