// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 ghastly-n. Written after functions of OGRE 1.6: see CREDITS.md
/* Two pieces of Ogre that ran thousands of times a frame, mostly to find that nothing had to be done:
     - controllers: every particle effect in the level has a timer that is ticked each frame, stopped or not
     - visibility: each object tested against the view first asked, through a dozen calls, whether the camera moved
   Only the common, plain cases are handled here; anything else goes to the original code (orig_f_...), which is
   still there. TL_ORIGSCENE=1 always uses the originals; TL_CHECKSCENE=1 runs both and reports differences. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "rt_bridge.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
void orig_f_2005eba4(void); void orig_f_20039490(void); void orig_f_20088476(void); void orig_f_20087d62(void);
void orig_f_200887dc(void); void orig_f_20088bb6(void);
static int mode_ = -1;
static inline int mode(void) { if (__builtin_expect(mode_ < 0, 0)) mode_ = getenv("TL_ORIGSCENE") ? 1 : getenv("TL_CHECKSCENE") ? 2 : 0; return mode_; }
static inline void done(uint32_t v) { RET(v); set_ESP(ESP() + 4); }
static inline float rf(uint32_t a) { float f; memcpy(&f, MEM + a, 4); return f; }
static unsigned long n_checked, n_wrong, c_all, c_idle, c_plain;
static void report(void) { fprintf(stderr, "[scene] %lu results compared, %lu different; timers: %lu ticks, %lu needed nothing, %lu went the original way\n", n_checked, n_wrong, c_all, c_idle, c_plain); }
static void compare(const char *what, uint32_t mine, uint32_t theirs) {
  n_checked++; if (mine != theirs && n_wrong++ < 20) fprintf(stderr, "[scene] %s: %u, original %u\n", what, mine, theirs);
  if (n_checked == 1) atexit(report);
}

/* ---- controllers -------------------------------------------------------------------------------- */
static uint32_t next_node(uint32_t x) {     /* std::set order: left 8, right 12, parent 4 */
  uint32_t r = rd32(x + 12), y;
  if (r) { x = r; while ((r = rd32(x + 8))) x = r; return x; }
  y = rd32(x + 4); while (x == rd32(y + 12)) { x = y; y = rd32(y + 4); }
  return rd32(x + 12) != y ? y : x;
}
/* The controllers live in a tree; following it touched some eight places in memory for each of the 2,000. Keep a plain
   list of them, made anew when one is added (the count grows) or removed (the two functions below). */
typedef struct { uint32_t node, c, src, dst, fn, ps; } Ctl;
static Ctl *cl; static uint32_t ncl, ccl, cl_count = ~0u, cl_self; static unsigned version, cl_version;
void orig_f_2005eb1a(void); void orig_f_2005eb60(void);
void f_2005eb1a(void) { version++; orig_f_2005eb1a(); }   /* destroyController */
void f_2005eb60(void) { version++; orig_f_2005eb60(); }   /* clearControllers */
static void relist(uint32_t self) {
  uint32_t end = self + 4; ncl = 0;
  for (uint32_t n = rd32(self + 0xc); n != end; n = next_node(n)) {
    if (ncl == ccl) cl = realloc(cl, (ccl = ccl * 2 + 1024) * sizeof *cl);
    uint32_t c = rd32(n + 0x10); Ctl *k = &cl[ncl++]; k->node = n; k->c = c; k->src = rd32(c + 8); k->dst = rd32(c + 0x18); k->fn = rd32(c + 0x28);
    k->ps = k->src && k->dst && k->fn && rd32(rd32(k->dst) + 0xc) == 0xb08ccc      /* ParticleSystemUpdateValue::setValue */
          && rd32(rd32(k->fn) + 8) == 0x20134040 && !MEM[k->fn + 4]                  /* passes its input on unchanged */
          && rd32(rd32(k->src) + 8) == 0x20133d08 ? rd32(k->dst + 4) : 0;             /* the frame's time */
  }
  cl_count = rd32(self + 0x14); cl_self = self; cl_version = version;
}
void f_2005eba4(void) {   /* ControllerManager::updateAllControllers() */
  if (mode() == 1) { orig_f_2005eba4(); return; }
  uint32_t self = ARG(0), root = bridge_call_game(0x20166efe, 0, NULL), frame = rd32(root + 0x8c);
  if (frame != rd32(self + 0x38)) {
    if (cl_self != self || cl_count != rd32(self + 0x14) || cl_version != version) relist(self);
    for (uint32_t i = 0; i < ncl; i++) {
      Ctl k = cl[i]; c_all++;
      if (i + 8 < ncl) { __builtin_prefetch(MEM + cl[i + 8].c + 0x18); if (cl[i + 8].ps) __builtin_prefetch(MEM + cl[i + 8].ps + 0x160); }
      if (!MEM[k.c + 0x34]) { c_idle++; continue; }                          /* switched off */
      if (k.ps && rd32(k.c + 8) == k.src && rd32(k.c + 0x18) == k.dst && rd32(k.c + 0x28) == k.fn) {
        uint32_t st = rd32(k.ps + 0x160);                                     /* the effect's state: 2 and 3 are stopped and paused, */
        if (st == 2 || st == 3) { c_idle++; continue; }                      /* for which setValue does nothing */
        uint32_t a[2] = {k.dst, rd32(k.src + 8)}; bridge_call_game(0xb08ccc, 2, a);
      } else { c_plain++; bridge_call_game(0x2006062c, 1, &k.c); }
      if (__builtin_expect(cl_version != version || cl_count != rd32(self + 0x14), 0)) {   /* it added or removed some: go on from here in the tree's order */
        uint32_t next = next_node(k.node); relist(self); for (i = 0; i < ncl && cl[i].node != next; i++) ; i--;
      }
    }
    wr32(self + 0x38, frame);
  }
  done(0);
}

/* ---- is the camera's information still right? ----------------------------------------------------- */
static inline int same4(uint32_t a, uint32_t b, int n) { for (int i = 0; i < n; i++) if (!(rf(a + 4 * i) == rf(b + 4 * i))) return 0; return 1; }
static inline int view_ok(uint32_t c, uint32_t vt) {   /* 1: Camera::isViewOutOfDate would do nothing and say no */
  uint32_t p; if (rd32(vt + 0x114) != 0x20039490 || MEM[c + 0x271] || MEM[c + 0x348]) return 0;
  if (!(p = rd32(c + 0x14))) { memmove(MEM + c + 0x418, MEM + c + 0x3e0, 16); memmove(MEM + c + 0x428, MEM + c + 0x3f0, 12); return 1; }   /* not on a node: its own place is the final one */
  if (MEM[p + 0x5c]) return 0;
  uint32_t pv = rd32(p); if (rd32(pv + 0xfc) != 0x200fbcf8 || rd32(pv + 0x100) != 0x200fbd1c) return 0;
  return same4(p + 0xa0, c + 0x154, 4) && same4(p + 0xb0, c + 0x164, 3);
}
static inline int planes_ok(uint32_t c, uint32_t vt) {  /* 1: Frustum::updateFrustumPlanes would do nothing */
  return rd32(vt + 0x100) == 0x20087d62 && rd32(vt + 0xf4) == 0x20087888 && rd32(vt + 0xf0) == 0x200878ba && rd32(vt + 0x118) == 0x20088476
      && !MEM[c + 0x272] && !MEM[c + 0x3b0] && !MEM[c + 0x270] && view_ok(c, vt);
}
void f_20039490(void) {   /* Camera::isViewOutOfDate() */
  uint32_t c = ARG(0);
  if (mode() != 1 && view_ok(c, rd32(c))) { if (mode_ == 2) { orig_f_20039490(); compare("view out of date", 0, CPU[0]); return; } done(0); return; }
  orig_f_20039490();
}
void f_20088476(void) {   /* Frustum::isFrustumOutOfDate() */
  uint32_t c = ARG(0);
  if (mode() != 1 && !MEM[c + 0x3b0]) { done(MEM[c + 0x270]); return; }
  orig_f_20088476();
}
void f_20087d62(void) {   /* Frustum::updateFrustumPlanes() */
  uint32_t c = ARG(0);
  if (mode() == 0 && planes_ok(c, rd32(c))) { done(0); return; }
  orig_f_20087d62();
}
static void fresh_planes(uint32_t c) { uint32_t vt = rd32(c); if (!planes_ok(c, vt)) bridge_call_game(rd32(vt + 0x100), 1, &c); }

/* ---- visibility ----------------------------------------------------------------------------------- */
/* six planes at +0xf4, 16 bytes each: normal and distance. The far plane (1) is ignored if there is no far distance. */
static uint32_t sphere_visible(uint32_t c, uint32_t s, uint32_t culled, int *plane) {
  (void)culled; fresh_planes(c);
  float r = rf(s), x = rf(s + 4), y = rf(s + 8), z = rf(s + 12); int nofar = rf(c + 0xd8) == 0;
  for (int i = 0; i < 6; i++) {
    if (i == 1 && nofar) continue;
    uint32_t p = c + 0xf4 + 16 * i;
    if (rf(p) * x + rf(p + 4) * y + rf(p + 8) * z + rf(p + 12) < -r) { *plane = i; return 0; }
  }
  return 1;
}
static uint32_t box_visible(uint32_t c, uint32_t b, int *plane) {
  uint32_t ext = rd32(b + 0x18); if (ext == 0) return 0; if (ext == 2) return 1;
  fresh_planes(c);
  float m[3], h[3]; for (int i = 0; i < 3; i++) { float lo = rf(b + 4 * i), hi = rf(b + 12 + 4 * i); m[i] = (hi + lo) * 0.5f; h[i] = (hi - lo) * 0.5f; }
  int nofar = rf(c + 0xd8) == 0;
  for (int i = 0; i < 6; i++) {
    if (i == 1 && nofar) continue;
    uint32_t p = c + 0xf4 + 16 * i; float a = rf(p), d = rf(p + 4), e = rf(p + 8);
    float dist = a * m[0] + d * m[1] + e * m[2] + rf(p + 12), reach = fabsf(a * h[0]) + fabsf(d * h[1]) + fabsf(e * h[2]);
    if (dist < -reach) { *plane = i; return 0; }
  }
  return 1;
}
void f_200887dc(void) {   /* Frustum::isVisible(const Sphere &, FrustumPlane *culledBy) */
  if (mode() == 1) { orig_f_200887dc(); return; }
  int pl = -1; uint32_t out = ARG(2), r = sphere_visible(ARG(0), ARG(1), out, &pl);
  if (mode_ == 2) { orig_f_200887dc(); compare("sphere visible", r, CPU[0]); return; }
  if (pl >= 0 && out) wr32(out, (uint32_t)pl);
  done(r);
}
void f_20088bb6(void) {   /* Frustum::isVisible(const AxisAlignedBox &, FrustumPlane *culledBy) */
  if (mode() == 1) { orig_f_20088bb6(); return; }
  int pl = -1; uint32_t out = ARG(2), r = box_visible(ARG(0), ARG(1), &pl);
  if (mode_ == 2) { orig_f_20088bb6(); compare("box visible", r, CPU[0]); return; }
  if (pl >= 0 && out) wr32(out, (uint32_t)pl);
  done(r);
}

/* CGenericModel::unloadModel(): the hero and the pet shown in the corner of the screen are built in small scenes of their own, but
   the game asks its main scene to delete them, which doesn't know them and does nothing: their entity and skeleton stayed in
   memory after every load. By now the game has taken them out of their scene and forgotten them, so the scene they really
   belong to deletes them here (TL_KEEPMODELS=1: as the original does). */
void orig_f_3001a2(void);
void f_3001a2(void) {
  static int keep = -1; if (keep < 0) keep = getenv("TL_KEEPMODELS") != NULL;
  uint32_t m = ARG(0), node = rd32(m + 0x44), first = rd32(m + 0x180), e = first ? first : rd32(m + 0x40);
  uint32_t own = e ? rd32(e + 0x10) : 0, asked = node ? rd32(node + 8) : 0;      /* MovableObject's scene; the one the game asks */
  orig_f_3001a2();
  if (keep || !own || !asked || own == asked) return;
  uint32_t a[2] = {own, e}; bridge_call_game(rd32(rd32(own) + 0x144), 2, a);      /* SceneManager::destroyMovableObject */
}
