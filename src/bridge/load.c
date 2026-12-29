// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 ghastly-n. Written after functions of zziplib: see CREDITS.md
/* Two things that took half the time of entering a level:
     - the archive (Pak.zip, 25,000 files) was searched from the top for every file asked about: use an index
     - collision shapes are sorted through a tree with a dozen calls for every triangle: do it directly
   TL_ORIGLOAD=1 uses the game's own code; TL_CHECKLOAD=1 runs both and reports differences. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rt_bridge.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
void orig_f_203c732e(void); void orig_f_203c5968(void); void orig_f_3a82f2(void);
static int mode_ = -1; static unsigned long n_cmp, n_bad;
static void report(void) { fprintf(stderr, "[load] %lu results compared, %lu different\n", n_cmp, n_bad); }
static int mode(void) { if (mode_ < 0) { mode_ = getenv("TL_ORIGLOAD") ? 1 : getenv("TL_CHECKLOAD") ? 2 : 0; if (mode_ == 2) atexit(report); } return mode_; }
static void check(const char *what, const char *name, long a, long b) { n_cmp++; if (a != b && n_bad++ < 20) fprintf(stderr, "[load] %s %s: %ld, original %ld\n", what, name, a, b); }

/* ---- archive index ------------------------------------------------------------------------------- */
/* zziplib keeps the archive's directory as records one after another: sizes at 0 and 4, record length at 0x10
   (0 at the last), method at 0x14, name at 0x15. Names compare without case, '\' equal to '/'. */
static inline uint8_t fold(uint8_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c == '\\' ? '/' : c; }
static uint32_t hash(const uint8_t *s) { uint32_t h = 2166136261u; for (; *s; s++) h = (h ^ fold(*s)) * 16777619u; return h ? h : 1; }
static int same(const uint8_t *a, const uint8_t *b) { for (; *a && *b; a++, b++) if (fold(*a) != fold(*b)) return 0; return *a == *b; }
typedef struct { uint32_t dir, first, last, n, mask, sum, used; uint32_t *slot; } Index;
static Index ix[8]; static uint32_t clock_;
static uint32_t rec_sum(uint32_t r) { return rd32(r) * 31 + rd32(r + 4) * 17 + rd32(r + 8) + rd32(r + 0xc) + hash(MEM + r + 0x15); }
static uint32_t *find_slot(Index *x, const uint8_t *name) {
  uint32_t i = hash(name) & x->mask; while (x->slot[i] && !same(MEM + x->slot[i] + 0x15, name)) i = (i + 1) & x->mask; return &x->slot[i]; }
static Index *index_of(uint32_t dir) {
  uint32_t first = rd32(dir + 0x18); if (!first) return NULL;
  Index *old = &ix[0];
  for (int k = 0; k < 8; k++) {
    if (ix[k].dir == dir && ix[k].first == first && ix[k].sum == rec_sum(first) + rec_sum(ix[k].last)) { ix[k].used = ++clock_; return &ix[k]; }
    if (ix[k].used < old->used) old = &ix[k];
  }
  uint32_t n = 1, r = first; uint16_t len; for (;; n++) { memcpy(&len, MEM + r + 0x10, 2); if (!len) break; r += len; }
  Index *x = old; free(x->slot); uint32_t cap = 64; while (cap < n * 3) cap *= 2;
  x->dir = dir; x->first = first; x->last = r; x->n = n; x->mask = cap - 1; x->slot = calloc(cap, 4); x->used = ++clock_; x->sum = rec_sum(first) + rec_sum(r);
  for (r = first;;) { uint32_t *s = find_slot(x, MEM + r + 0x15); if (!*s) *s = r;    /* the first of two equal names, as the search would find */
    memcpy(&len, MEM + r + 0x10, 2); if (!len) break; r += len; }
  return x;
}
void f_203c732e(void) {   /* int zzip_dir_stat(dir, name, ZZIP_STAT *out, flags): 0x8 ignore case, 0x400 ignore the path */
  uint32_t dir = ARG(0), out = ARG(2), fl = ARG(3); const uint8_t *name = MEM + ARG(1); Index *x;
  if (mode() == 1 || !(fl & 8) || (fl & 0x400) || !(x = index_of(dir))) { orig_f_203c732e(); return; }
  uint32_t r = *find_slot(x, name);
  if (mode_ == 2) { char b[200]; snprintf(b, sizeof b, "%s", (const char *)name); orig_f_203c732e(); uint32_t e; memcpy(&e, CPU, 4);
    check("find", b, r ? 0 : -1, (int32_t)e); if (r && !e) check("record", b, r + 0x15, rd32(out + 0xc)); return; }
  if (!r) { wr32(dir + 4, 0xffffefe4); RET((uint32_t)-1); }
  else { wr32(out, MEM[r + 0x14]); wr32(out + 4, rd32(r + 4)); wr32(out + 8, rd32(r)); wr32(out + 0xc, r + 0x15); RET(0); }
  set_ESP(ESP() + 4);
}
void f_203c5968(void) {   /* zzip_file_open(dir, name, flags): let the original start its search at the right record */
  uint32_t dir = ARG(0), fl = ARG(2), first; Index *x;
  if (mode() != 0 || !dir || !(fl & 0x1000) || (fl & 0x2000) || !(first = rd32(dir + 0x18)) || !(x = index_of(dir))) { orig_f_203c5968(); return; }
  uint32_t r = *find_slot(x, MEM + ARG(1)); if (!r) { orig_f_203c5968(); return; }
  wr32(dir + 0x18, r); orig_f_203c5968(); if (rd32(dir + 0x18) == r) wr32(dir + 0x18, first);
}

/* ---- CQuadtreeNode<unsigned>::sort(low, high, test, out): everything in the tree that touches an area --------- */
/* node: children 0x24 (if the flag at 0x20 is set), items 0x34, their lower corners 0x40 and upper corners 0x4c; own area:
   upper corner 8, lower corner 0x14. Only x and z count. */
static uint32_t *got; static uint32_t ngot, cgot;
static inline float rf(uint32_t a) { float f; memcpy(&f, MEM + a, 4); return f; }
static void add(uint32_t vec, uint32_t item) {
  if (mode_ == 2) { if (ngot == cgot) got = realloc(got, 4 * (cgot = cgot * 2 + 1024)); got[ngot++] = rd32(item); return; }
  uint32_t e = rd32(vec + 4); if (e != rd32(vec + 8)) { wr32(e, rd32(item)); wr32(vec + 4, e + 4); return; }
  uint32_t a[2] = {vec, item}; bridge_call_game(0x3f242, 2, a);      /* full: the game's push_back makes room */
}
typedef struct { float x0, z0, x1, z1; } Area;
static void sort(uint32_t n, const Area *q, int test, uint32_t vec) {
  uint32_t it = rd32(n + 0x34), cnt = (rd32(n + 0x38) - it) / 4, lo = rd32(n + 0x40), hi = rd32(n + 0x4c);
  for (uint32_t i = 0; i < cnt; i++) {
    uint32_t a = lo + 12 * i, b = hi + 12 * i;
    if (test && !(rf(b) >= q->x0 && rf(b + 8) >= q->z0 && q->x1 >= rf(a) && q->z1 >= rf(a + 8))) continue;
    add(vec, it + 4 * i);
  }
  if (!MEM[n + 0x20]) return;
  for (int k = 0; k < 4; k++) {
    uint32_t c = rd32(n + 0x24 + 4 * k);
    if (!test) { sort(c, q, 0, vec); continue; }
    float cx1 = rf(c + 8), cz1 = rf(c + 0x10), cx0 = rf(c + 0x14), cz0 = rf(c + 0x1c);
    if (q->x1 >= cx1 && q->z1 >= cz1 && cx0 >= q->x0 && cz0 >= q->z0) sort(c, q, 0, vec);                       /* all inside */
    else if (q->x1 >= cx0 && q->z1 >= cz0 && cx1 >= q->x0 && cz1 >= q->z0) sort(c, q, 1, vec);
  }
}
void f_3a82f2(void) {
  static int inside; if (mode() == 1 || inside) { orig_f_3a82f2(); return; }
  uint32_t n = ARG(0), a = ARG(1), b = ARG(2), vec = ARG(4); Area q = {rf(a), rf(a + 8), rf(b), rf(b + 8)}; int t = (ARG(3) & 0xff) != 0;
  if (mode_ == 2) {
    ngot = 0; sort(n, &q, t, vec); uint32_t was = (rd32(vec + 4) - rd32(vec)) / 4; inside = 1; orig_f_3a82f2(); inside = 0;
    uint32_t p = rd32(vec), m = (rd32(vec + 4) - p) / 4 - was; check("sort", "count", ngot, m); if (m == ngot) check("sort", "items", memcmp(got, MEM + p + 4 * was, 4 * m), 0);
    return;
  }
  sort(n, &q, t, vec); RET(0); set_ESP(ESP() + 4);
}

/* CDescriptor::LinkProperty(from, to): when `from` is set on an object, `to` is set again too. The game links its properties
   every time it sets up a scene, but the properties live as long as the game does, so each load added the same links once more
   and every later load repeated the work for each of them. A link that is already there is not added again
   (TL_KEEPLINKS=1: as the original does). */
void orig_f_92dd28(void);
void f_92dd28(void) {
  static int keep = -1; if (keep < 0) keep = getenv("TL_KEEPLINKS") != NULL;
  uint32_t a[2] = {ARG(0), ARG(1)}, b[2] = {ARG(0), ARG(2)}, from, to;
  bridge_call_game(0x92dccc, 2, a); memcpy(&from, CPU, 4); bridge_call_game(0x92dccc, 2, b); memcpy(&to, CPU, 4);
  if (from && to) for (uint32_t i = 0, l = rd32(from + 0x38), n = rd32(from + 0x3c); i < n; i++) if (rd32(l + 4 * i) == to) {
    if (keep) break; RET(0); set_ESP(ESP() + 4); return; }
  orig_f_92dd28();
}
