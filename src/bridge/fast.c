// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 ghastly-n. Written after functions of OGRE 1.6 and zziplib: see CREDITS.md
/* Native versions of small, very hot library functions. Ogre (and the zziplib inside it) was shipped
   unoptimised, so in translated form these spent most of the start-up time stepping string iterators:
   every resource lookup matches names against wildcard patterns across ~25,000 archive entries. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "rt_bridge.h"
static void ret_(uint32_t v) { RET(v); set_ESP(ESP() + 4); }
static inline const uint8_t *sdata(uint32_t obj) { return (const uint8_t *)P(rd32(obj)); }        /* COW std::string */
static inline uint32_t slen(uint32_t obj) { return rd32(rd32(obj) - 12); }

/* bool Ogre::StringUtil::match(const String& str, const String& pattern, bool caseSensitive) — Ogre 1.6.5 logic */
void f_201b9a6e(void) {
  uint32_t so = ARG(0), po = ARG(1); int cs = ARG(2) & 0xff;
  const uint8_t *s0 = sdata(so), *p0 = sdata(po); uint32_t sn = slen(so), pn = slen(po);
  uint8_t sb[1024], pb[1024]; uint8_t *s = sn < sizeof sb ? sb : malloc(sn), *p = pn < sizeof pb ? pb : malloc(pn);
  for (uint32_t i = 0; i < sn; i++) s[i] = cs ? s0[i] : (uint8_t)tolower(s0[i]);
  for (uint32_t i = 0; i < pn; i++) p[i] = cs ? p0[i] : (uint8_t)tolower(p0[i]);
  uint32_t si = 0, pi = 0, last = pn; int r = -1;
  while (si < sn && pi < pn) {
    if (p[pi] == '*') {
      last = pi; pi++;
      if (pi == pn) si = sn;
      else while (si < sn && s[si] != p[pi]) si++;
    } else if (p[pi] != s[si]) {
      if (last != pn) { pi = last; last = pn; } else { r = 0; break; }
    } else { pi++; si++; }
  }
  if (r < 0) r = (pi == pn && si == sn);
  if (s != sb) free(s); if (p != pb) free(p);
  ret_((uint32_t)r);
}

/* zziplib's dirsep_strcasecmp: ASCII case-insensitive, '\\' equal to '/' */
void f_203c588e(void) {
  static const char mapping[] = "@abcdefghijklmnopqrstuvwxyz[/]^_";
  const uint8_t *a = (const uint8_t *)P(ARG(0)), *b = (const uint8_t *)P(ARG(1));
  while (*a && *b) {
    int c1 = *a, c2 = *b;
    if ((c1 & 0xE0) == 0x40) c1 = mapping[c1 & 0x1f];
    if ((c2 & 0xE0) == 0x40) c2 = mapping[c2 & 0x1f];
    if (c1 != c2) { ret_((uint32_t)(c1 - c2)); return; }
    a++; b++;
  }
  ret_((uint32_t)((int)*a - (int)*b));
}

/* std::map<unsigned, ...>::find (the game's localisation and data tables look up ids here constantly).
   Node: colour, parent, left @8, right @0xc, key @0x10; header at tree+4, root at tree+8. */
static void map_uint_find(void) {
  uint32_t tree = ARG(0), k = rd32(ARG(1)), end = tree + 4, y = end, x = rd32(tree + 8);
  while (x) { if (rd32(x + 0x10) < k) x = rd32(x + 0xc); else { y = x; x = rd32(x + 8); } }
  ret_((y == end || k < rd32(y + 0x10)) ? end : y);
}
void f_2897a8(void) { map_uint_find(); }
void f_22ab5e(void) { map_uint_find(); }
void f_4d3ada(void) { map_uint_find(); }
void f_4c6cbc(void) { map_uint_find(); }
void f_60bffa(void) { map_uint_find(); }

/* __gnu_cxx::hash_map<std::string, Node* or MovableObject*>::iterator::operator++ (Ogre's scene graph walks
   its child-node and object maps every frame). Iterator {node, table}; node {next, key string, value};
   table: buckets vector begin/end at +4/+8; bucket of a key = __stl_hash_string(key) % bucket count. */
/* These tables have at least 193 buckets, nearly all empty (a scene node usually has one child or none), so most of the
   time went on looking through zeros: look at sixteen at a time. */
static uint32_t first_used(uint32_t b0, uint32_t b, uint32_t n) {
  while (b < n && (b & 15)) { uint32_t v = rd32(b0 + 4 * b); if (v) return v; b++; }
  for (; b + 16 <= n; b += 16) { uint32_t w[16], any = 0; memcpy(w, MEM + b0 + 4 * b, 64); for (int i = 0; i < 16; i++) any |= w[i];
    if (any) { for (int i = 0; i < 16; i++) if (w[i]) return w[i]; } }
  for (; b < n; b++) { uint32_t v = rd32(b0 + 4 * b); if (v) return v; }
  return 0;
}
static void hash_iter_incr(void) {
  uint32_t it = ARG(0), cur = rd32(it), ht = rd32(it + 4);
  uint32_t next = rd32(cur);
  if (!next) {
    const char *k = (const char *)P(rd32(cur + 4)); uint32_t h = 0;
    for (; *k; k++) h = 5 * h + (uint32_t)(int32_t)(signed char)*k;
    uint32_t b0 = rd32(ht + 4), n = (rd32(ht + 8) - b0) / 4, b = n ? h % n : 0;
    next = first_used(b0, b + 1, n);
  }
  wr32(it, next);
  ret_(it);
}
void f_200ffd3e(void) { hash_iter_incr(); }
void f_200ffda2(void) { hash_iter_incr(); }
void f_20194d22(void) { hash_iter_incr(); }
void f_20194de6(void) { hash_iter_incr(); }
/* ...and hashtable::begin(): the first node of the first non-empty bucket; the iterator comes back in eax:edx */
static void hash_begin(void) {
  uint32_t ht = ARG(0), b0 = rd32(ht + 4), n = (rd32(ht + 8) - b0) / 4;
  uint32_t node = rd32(ht + 0x10) ? first_used(b0, 0, n) : 0;    /* 0x10: how many it holds */
  RET64(((uint64_t)ht << 32) | node); set_ESP(ESP() + 4);
}
void f_200fe9ce(void) { hash_begin(); }
void f_200fea26(void) { hash_begin(); }
void f_20194e72(void) { hash_begin(); }
void f_20194eca(void) { hash_begin(); }
void f_228057bc(void) { hash_begin(); }       /* the same, in the octree scene manager */

/* std::map<unsigned short, ...>::find */
void f_2009f2ca(void) {
  uint32_t tree = ARG(0), end = tree + 4, y = end, x = rd32(tree + 8); uint16_t k, v; memcpy(&k, MEM + ARG(1), 2);
  while (x) { memcpy(&v, MEM + x + 0x10, 2); if (v < k) x = rd32(x + 0xc); else { y = x; x = rd32(x + 8); } }
  if (y != end) { memcpy(&v, MEM + y + 0x10, 2); if (k < v) y = end; }
  ret_(y);
}
/* std::distance over a std::list: how long it is, counted link by link */
void f_200318a2(void) { uint32_t a = ARG(0), b = ARG(1), n = 0; while (a != b) { a = rd32(a); n++; } ret_(n); }

/* Matrix4 * Matrix4, Quaternion * Quaternion, Quaternion * Vector3: the result goes through a hidden first argument,
   which the callee removes */
static void ret_struct(uint32_t r, const float *v, int n) { memcpy(MEM + r, v, 4 * (size_t)n); RET(r); set_ESP(ESP() + 8); }
static void mat_mul(void) {
  float a[16], b[16], o[16]; memcpy(a, MEM + ARG(1), 64); memcpy(b, MEM + ARG(2), 64);
  for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) o[4 * r + c] = a[4 * r] * b[c] + a[4 * r + 1] * b[4 + c] + a[4 * r + 2] * b[8 + c] + a[4 * r + 3] * b[12 + c];
  ret_struct(ARG(0), o, 16);
}
void f_2201e510(void) { mat_mul(); }
void f_200246f8(void) { mat_mul(); }
void f_2014093e(void) {
  float a[4], b[4]; memcpy(a, MEM + ARG(1), 16); memcpy(b, MEM + ARG(2), 16);
  float o[4] = {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
                a[0] * b[2] + a[2] * b[0] + a[3] * b[1] - a[1] * b[3], a[0] * b[3] + a[3] * b[0] + a[1] * b[2] - a[2] * b[1]};
  ret_struct(ARG(0), o, 4);
}
void f_20141266(void) {
  float q[4], v[3]; memcpy(q, MEM + ARG(1), 16); memcpy(v, MEM + ARG(2), 12);
  float w = q[0], x = q[1], y = q[2], z = q[3];
  float ux = y * v[2] - z * v[1], uy = z * v[0] - x * v[2], uz = x * v[1] - y * v[0];
  float sx = y * uz - z * uy, sy = z * ux - x * uz, sz = x * uy - y * ux, w2 = 2 * w;
  float o[3] = {v[0] + ux * w2 + 2 * sx, v[1] + uy * w2 + 2 * sy, v[2] + uz * w2 + 2 * sz};
  ret_struct(ARG(0), o, 3);
}
