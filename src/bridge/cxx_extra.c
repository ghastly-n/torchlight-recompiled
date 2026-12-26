/* More libstdc++ runtime pieces: allocators, guards, std::list and std::map/set node helpers. */
#include <stdio.h>
#include <stdlib.h>
#include "imports.h"
#include "rt_bridge.h"
void x_nop(void) { }
void x_guard_acquire(void) { RET(MEM[ARG(0)] ? 0 : 1); }
void x_guard_release(void) { MEM[ARG(0)] = 1; }
void x_pure_virtual(void) { fprintf(stderr, "[tl] pure virtual function called\n"); tl_report(); exit(8); }
void x_terminate(void) { fprintf(stderr, "[tl] std::terminate()\n"); tl_report(); exit(8); }
void x_throw_msg(void) { fprintf(stderr, "[tl] libstdc++ threw: %s\n", P(ARG(0))); tl_report(); exit(7); }
void x_throw(void) {   /* __cxa_throw(obj, typeinfo, dtor): report what was thrown */
  uint32_t ti = ARG(1); const char *name = ti ? P(rd32(ti + 4)) : "?";
  fprintf(stderr, "[tl] C++ exception thrown: type %s (exception unwinding not supported yet)\n", name);
  tl_report(); exit(7);
}
void x_alloc_exception(void) { RET(g_malloc(ARG(0) + 64) + 64); }

/* std::_List_node_base { next; prev; } */
#define NX(n) rd32(n)
#define PV(n) rd32((n) + 4)
#define SNX(n, v) wr32(n, v)
#define SPV(n, v) wr32((n) + 4, v)
void x_list_hook(void) { uint32_t t = ARG(0), pos = ARG(1); SNX(t, pos); SPV(t, PV(pos)); SNX(PV(pos), t); SPV(pos, t); }
void x_list_unhook(void) { uint32_t t = ARG(0), n = NX(t), p = PV(t); SNX(p, n); SPV(n, p); }
void x_list_transfer(void) {
  uint32_t t = ARG(0), first = ARG(1), last = ARG(2);
  if (t != last) {
    SNX(PV(last), t); SNX(PV(first), last); SNX(PV(t), first);
    uint32_t tmp = PV(t); SPV(t, PV(last)); SPV(last, PV(first)); SPV(first, tmp);
  }
}

/* std::_Rb_tree_node_base { int color; parent; left; right; }  red = 0, black = 1 */
#define COL(x) rd32(x)
#define PAR(x) rd32((x) + 4)
#define LFT(x) rd32((x) + 8)
#define RGT(x) rd32((x) + 12)
#define SCOL(x, v) wr32(x, v)
#define SPAR(x, v) wr32((x) + 4, v)
#define SLFT(x, v) wr32((x) + 8, v)
#define SRGT(x, v) wr32((x) + 12, v)
enum { RED = 0, BLACK = 1 };
static uint32_t rb_inc(uint32_t x) {
  if (RGT(x)) { x = RGT(x); while (LFT(x)) x = LFT(x); }
  else { uint32_t y = PAR(x); while (x == RGT(y)) { x = y; y = PAR(y); } if (RGT(x) != y) x = y; }
  return x;
}
static uint32_t rb_dec(uint32_t x) {
  if (COL(x) == RED && PAR(PAR(x)) == x) x = RGT(x);
  else if (LFT(x)) { uint32_t y = LFT(x); while (RGT(y)) y = RGT(y); x = y; }
  else { uint32_t y = PAR(x); while (x == LFT(y)) { x = y; y = PAR(y); } x = y; }
  return x;
}
void x_rb_increment(void) { RET(rb_inc(ARG(0))); }
void x_rb_decrement(void) { RET(rb_dec(ARG(0))); }
static void rot_left(uint32_t x, uint32_t rootp) {
  uint32_t y = RGT(x); SRGT(x, LFT(y));
  if (LFT(y)) SPAR(LFT(y), x);
  SPAR(y, PAR(x));
  if (x == rd32(rootp)) wr32(rootp, y); else if (x == LFT(PAR(x))) SLFT(PAR(x), y); else SRGT(PAR(x), y);
  SLFT(y, x); SPAR(x, y);
}
static void rot_right(uint32_t x, uint32_t rootp) {
  uint32_t y = LFT(x); SLFT(x, RGT(y));
  if (RGT(y)) SPAR(RGT(y), x);
  SPAR(y, PAR(x));
  if (x == rd32(rootp)) wr32(rootp, y); else if (x == RGT(PAR(x))) SRGT(PAR(x), y); else SLFT(PAR(x), y);
  SRGT(y, x); SPAR(x, y);
}
void x_rb_insert_rebalance(void) {   /* (bool insert_left, node x, node p, header&) */
  uint32_t left = ARG(0) & 0xff, x = ARG(1), p = ARG(2), hdr = ARG(3), rootp = hdr + 4;
  SPAR(x, p); SLFT(x, 0); SRGT(x, 0); SCOL(x, RED);
  if (left) { SLFT(p, x); if (p == hdr) { SPAR(hdr, x); SRGT(hdr, x); } else if (p == LFT(hdr)) SLFT(hdr, x); }
  else { SRGT(p, x); if (p == RGT(hdr)) SRGT(hdr, x); }
  while (x != rd32(rootp) && COL(PAR(x)) == RED) {
    uint32_t xpp = PAR(PAR(x));
    if (PAR(x) == LFT(xpp)) {
      uint32_t y = RGT(xpp);
      if (y && COL(y) == RED) { SCOL(PAR(x), BLACK); SCOL(y, BLACK); SCOL(xpp, RED); x = xpp; }
      else { if (x == RGT(PAR(x))) { x = PAR(x); rot_left(x, rootp); }
             SCOL(PAR(x), BLACK); SCOL(xpp, RED); rot_right(xpp, rootp); }
    } else {
      uint32_t y = LFT(xpp);
      if (y && COL(y) == RED) { SCOL(PAR(x), BLACK); SCOL(y, BLACK); SCOL(xpp, RED); x = xpp; }
      else { if (x == LFT(PAR(x))) { x = PAR(x); rot_right(x, rootp); }
             SCOL(PAR(x), BLACK); SCOL(xpp, RED); rot_left(xpp, rootp); }
    }
  }
  SCOL(rd32(rootp), BLACK);
}
void x_rb_rebalance_for_erase(void) {   /* (node z, header&) -> node to free */
  uint32_t z = ARG(0), hdr = ARG(1), rootp = hdr + 4, leftmost = hdr + 8, rightmost = hdr + 12;
  uint32_t y = z, x = 0, xp = 0;
  if (!LFT(y)) x = RGT(y);
  else if (!RGT(y)) x = LFT(y);
  else { y = RGT(y); while (LFT(y)) y = LFT(y); x = RGT(y); }
  if (y != z) {
    SPAR(LFT(z), y); SLFT(y, LFT(z));
    if (y != RGT(z)) { xp = PAR(y); if (x) SPAR(x, PAR(y)); SLFT(PAR(y), x); SRGT(y, RGT(z)); SPAR(RGT(z), y); }
    else xp = y;
    if (rd32(rootp) == z) wr32(rootp, y); else if (LFT(PAR(z)) == z) SLFT(PAR(z), y); else SRGT(PAR(z), y);
    SPAR(y, PAR(z));
    uint32_t c = COL(y); SCOL(y, COL(z)); SCOL(z, c);
    y = z;
  } else {
    xp = PAR(y);
    if (x) SPAR(x, PAR(y));
    if (rd32(rootp) == z) wr32(rootp, x); else if (LFT(PAR(z)) == z) SLFT(PAR(z), x); else SRGT(PAR(z), x);
    if (rd32(leftmost) == z) { if (!RGT(z)) wr32(leftmost, PAR(z)); else { uint32_t m = x; while (LFT(m)) m = LFT(m); wr32(leftmost, m); } }
    if (rd32(rightmost) == z) { if (!LFT(z)) wr32(rightmost, PAR(z)); else { uint32_t m = x; while (RGT(m)) m = RGT(m); wr32(rightmost, m); } }
  }
  if (COL(y) != RED) {
    while (x != rd32(rootp) && (x == 0 || COL(x) == BLACK)) {
      if (x == LFT(xp)) {
        uint32_t w = RGT(xp);
        if (COL(w) == RED) { SCOL(w, BLACK); SCOL(xp, RED); rot_left(xp, rootp); w = RGT(xp); }
        if ((LFT(w) == 0 || COL(LFT(w)) == BLACK) && (RGT(w) == 0 || COL(RGT(w)) == BLACK)) { SCOL(w, RED); x = xp; xp = PAR(xp); }
        else {
          if (RGT(w) == 0 || COL(RGT(w)) == BLACK) { SCOL(LFT(w), BLACK); SCOL(w, RED); rot_right(w, rootp); w = RGT(xp); }
          SCOL(w, COL(xp)); SCOL(xp, BLACK); if (RGT(w)) SCOL(RGT(w), BLACK); rot_left(xp, rootp); break;
        }
      } else {
        uint32_t w = LFT(xp);
        if (COL(w) == RED) { SCOL(w, BLACK); SCOL(xp, RED); rot_right(xp, rootp); w = LFT(xp); }
        if ((RGT(w) == 0 || COL(RGT(w)) == BLACK) && (LFT(w) == 0 || COL(LFT(w)) == BLACK)) { SCOL(w, RED); x = xp; xp = PAR(xp); }
        else {
          if (LFT(w) == 0 || COL(LFT(w)) == BLACK) { SCOL(RGT(w), BLACK); SCOL(w, RED); rot_left(w, rootp); w = LFT(xp); }
          SCOL(w, COL(xp)); SCOL(xp, BLACK); if (LFT(w)) SCOL(LFT(w), BLACK); rot_right(xp, rootp); break;
        }
      }
    }
    if (x) SCOL(x, BLACK);
  }
  RET(y);
}
