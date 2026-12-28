/* A compact Ogg Vorbis decoder (written from the Vorbis I specification) for the game's .ogg sounds and
   music. Whole file in memory, decoded on demand. Supports floor 1, residue 0/1/2, mapping 0. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "vorbis.h"

/* ---------------- bit reader (LSB first) ---------------- */
typedef struct { const uint8_t *p; size_t len, pos; int bit; int eof; } Bits;
static uint32_t getbits(Bits *b, int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; i++) {
    if (b->pos >= b->len) { b->eof = 1; return v; }
    v |= (uint32_t)((b->p[b->pos] >> b->bit) & 1) << i;
    if (++b->bit == 8) { b->bit = 0; b->pos++; }
  }
  return v;
}
static int getbit(Bits *b) {
  if (b->pos >= b->len) { b->eof = 1; return 0; }
  int v = (b->p[b->pos] >> b->bit) & 1;
  if (++b->bit == 8) { b->bit = 0; b->pos++; }
  return v;
}
static int ilog(uint32_t v) { int r = 0; while (v) { r++; v >>= 1; } return r; }
static float float32_unpack(uint32_t x) {
  double m = x & 0x1fffff; uint32_t e = (x & 0x7fe00000) >> 21;
  if (x & 0x80000000u) m = -m;
  return (float)ldexp(m, (int)e - 788);
}

/* ---------------- codebooks ---------------- */
typedef struct { int32_t child[2]; } Node;   /* child >= 0: node index; child < 0: leaf -(entry+1); 0 at a non-root means empty */
typedef struct {
  int dim, entries; uint8_t *len;
  Node *tree; int nnodes;
  int lookup; float *vq;   /* entries x dim, when lookup != 0 */
} Book;
static int book_build(Book *b) {
  uint32_t marker[33]; memset(marker, 0, sizeof marker);
  int cap = b->entries * 2 + 2; b->tree = calloc((size_t)cap, sizeof(Node)); b->nnodes = 1; if (!b->tree) return -1;
  int used = 0, last = -1;
  for (int i = 0; i < b->entries; i++) if (b->len[i]) { used++; last = i; }
  if (used == 1) { b->tree[0].child[0] = -(last + 1); b->tree[0].child[1] = -(last + 1); return 0; }
  for (int i = 0; i < b->entries; i++) {
    int length = b->len[i]; if (!length) continue;
    uint32_t entry = marker[length];
    if (length < 32 && (entry >> length)) return -1;   /* over-specified */
    /* insert codeword (MSB first) */
    int node = 0;
    for (int k = length - 1; k >= 0; k--) {
      int bit = (entry >> k) & 1;
      if (b->tree[node].child[bit] < 0 || (k == 0 && b->tree[node].child[bit])) return -1;   /* two codes collide */
      if (k == 0) { b->tree[node].child[bit] = -(i + 1); break; }
      if (!b->tree[node].child[bit]) {
        if (b->nnodes == cap) { Node *t = realloc(b->tree, (size_t)cap * 2 * sizeof(Node)); if (!t) return -1; memset(t + cap, 0, (size_t)cap * sizeof(Node)); b->tree = t; cap *= 2; }
        b->tree[node].child[bit] = b->nnodes++;
      }
      node = b->tree[node].child[bit];
    }
    for (int j = length; j > 0; j--) {
      if (marker[j] & 1) { if (j == 1) marker[1]++; else marker[j] = marker[j - 1] << 1; break; }
      marker[j]++;
    }
    for (int j = length + 1; j < 33; j++) {
      if ((marker[j] >> 1) == entry) { entry = marker[j]; marker[j] = marker[j - 1] << 1; } else break;
    }
  }
  return 0;
}
static int book_decode(const Book *b, Bits *bs) {
  int node = 0;
  for (int depth = 0; depth < 33; depth++) {
    int c = b->tree[node].child[getbit(bs)];
    if (bs->eof) return -1;
    if (c < 0) return -c - 1;
    if (c == 0) return -1;
    node = c;
  }
  return -1;
}
static int lookup1_values(int entries, int dim) {
  int r = (int)floor(exp(log((double)entries) / dim));
  while (pow(r + 1, dim) <= entries) r++;
  while (r > 0 && pow(r, dim) > entries) r--;
  return r;
}
static int book_read(Book *b, Bits *bs) {
  if (getbits(bs, 24) != 0x564342) return -1;
  b->dim = (int)getbits(bs, 16); b->entries = (int)getbits(bs, 24);
  if (bs->eof || (size_t)b->entries > (bs->len - bs->pos) * 8 + 65536) return -1;
  b->len = calloc((size_t)b->entries + 1, 1); if (!b->len) return -1;
  if (getbit(bs)) {   /* ordered */
    int cur = 0, l = (int)getbits(bs, 5) + 1;
    while (cur < b->entries) {
      if (l > 32) return -1;
      int n = (int)getbits(bs, ilog((uint32_t)(b->entries - cur)));
      for (int i = 0; i < n && cur < b->entries; i++) b->len[cur++] = (uint8_t)l;
      l++; if (bs->eof) return -1;
    }
  } else {
    int sparse = getbit(bs);
    for (int i = 0; i < b->entries; i++) {
      if (sparse && !getbit(bs)) continue;
      b->len[i] = (uint8_t)(getbits(bs, 5) + 1);
    }
  }
  b->lookup = (int)getbits(bs, 4);
  if (b->lookup == 1 || b->lookup == 2) {
    float mn = float32_unpack(getbits(bs, 32)), delta = float32_unpack(getbits(bs, 32));
    int vbits = (int)getbits(bs, 4) + 1, seq = getbit(bs);
    if (bs->eof || b->dim < 1 || (int64_t)b->entries * b->dim > 1 << 24) return -1;
    int nvals = b->lookup == 1 ? lookup1_values(b->entries, b->dim) : b->entries * b->dim;
    uint32_t *mult = malloc(sizeof(uint32_t) * (size_t)(nvals ? nvals : 1));
    for (int i = 0; i < nvals; i++) mult[i] = getbits(bs, vbits);
    b->vq = malloc(sizeof(float) * ((size_t)b->entries * b->dim + 1)); if (!mult || !b->vq) { free(mult); return -1; }
    for (int e = 0; e < b->entries; e++) {
      float last = 0; int div = 1;
      for (int i = 0; i < b->dim; i++) {
        int off = b->lookup == 1 ? (e / div) % (nvals ? nvals : 1) : e * b->dim + i;
        float v = (float)mult[off] * delta + mn + last;
        if (seq) last = v;
        b->vq[(size_t)e * b->dim + i] = v;
        if (b->lookup == 1) div *= nvals;
      }
    }
    free(mult);
  } else if (b->lookup != 0) return -1;
  if (bs->eof) return -1;
  return book_build(b);
}

/* ---------------- setup structures ---------------- */
typedef struct {
  int partitions; uint8_t pclass[32]; int cdim[16], csub[16], cmaster[16]; int subbooks[16][8];
  int mult; int nvalues; int X[65]; int sorted[65];
} Floor1;
typedef struct { int type, begin, end, psize, nclass, classbook; int books[64][8]; } Residue;
typedef struct { int submaps; int steps; int mag[256], ang[256]; int mux[256]; int floor[16], residue[16]; } Mapping;
typedef struct { int blockflag, mapping; } Mode;

struct VorbisDec {
  const uint8_t *data; size_t len;
  /* ogg */
  size_t page_pos;            /* next page to read */
  uint8_t *pkt; size_t pkt_len, pkt_cap; int pkt_done;
  uint8_t seg[255]; int nseg, segi; size_t seg_data; int page_eos; int64_t page_granule;
  int64_t last_granule;       /* granule position of the final page */
  /* stream */
  int channels, rate, bs[2];
  int nbooks; Book *books;
  int nfloors; int *floor_type; Floor1 *floors;
  int nres; Residue *res;
  int nmaps; Mapping *maps;
  int nmodes; Mode *modes;
  /* decode state */
  float *overlap[8]; int prev_n; int have_prev;
  float *outbuf; int out_len, out_pos;   /* decoded but not yet returned (interleaved) */
  int64_t produced; int error;
  float *win[2][2][2];                    /* unused cache */
  /* scratch */
  float *vec[8]; float *floorv[8]; int *flr_y;
};

/* ---- ogg page/packet layer ---- */
static int next_page(VorbisDec *v) {
  for (;;) {
    if (v->page_pos + 27 > v->len) return 0;
    const uint8_t *h = v->data + v->page_pos;
    if (memcmp(h, "OggS", 4)) { v->page_pos++; continue; }   /* resync */
    v->nseg = h[26];
    if (v->page_pos + 27 + v->nseg > v->len) { v->nseg = v->segi = 0; return 0; }
    memcpy(v->seg, h + 27, (size_t)v->nseg);
    uint64_t g = 0; for (int i = 7; i >= 0; i--) g = (g << 8) | h[6 + i];
    v->page_granule = (int64_t)g; v->page_eos = (h[5] & 4) != 0;
    v->segi = 0; v->seg_data = v->page_pos + 27 + v->nseg;
    size_t body = 0; for (int i = 0; i < v->nseg; i++) body += v->seg[i];
    v->page_pos = v->seg_data + body;
    if (v->page_pos > v->len) { v->nseg = v->segi = 0; return 0; }   /* cut off: nothing of it may be read */
    return 1;
  }
}
static int next_packet(VorbisDec *v) {   /* assembles the next packet into v->pkt */
  v->pkt_len = 0;
  for (;;) {
    if (v->segi >= v->nseg) { if (!next_page(v)) return 0; continue; }
    int s = v->seg[v->segi++];
    if (v->pkt_len + (size_t)s > v->pkt_cap) { v->pkt_cap = (v->pkt_len + s) * 2 + 4096; v->pkt = realloc(v->pkt, v->pkt_cap); }
    memcpy(v->pkt + v->pkt_len, v->data + v->seg_data, (size_t)s); v->pkt_len += (size_t)s; v->seg_data += (size_t)s;
    if (s < 255) return 1;
  }
}

/* ---- headers ---- */
static int read_headers(VorbisDec *v) {
  Bits b;
  if (!next_packet(v) || v->pkt_len < 30 || v->pkt[0] != 1 || memcmp(v->pkt + 1, "vorbis", 6)) return -1;
  v->channels = v->pkt[11]; v->rate = (int)(v->pkt[12] | v->pkt[13] << 8 | v->pkt[14] << 16 | (uint32_t)v->pkt[15] << 24);
  v->bs[0] = 1 << (v->pkt[28] & 15); v->bs[1] = 1 << (v->pkt[28] >> 4);
  if (v->channels < 1 || v->channels > 8 || v->bs[0] < 64 || v->bs[1] > 8192 || v->bs[0] > v->bs[1] || v->rate < 1) return -1;
  if (!next_packet(v) || v->pkt_len < 7 || v->pkt[0] != 3) return -1;                 /* comments */
  if (!next_packet(v) || v->pkt_len < 7 || v->pkt[0] != 5) return -1;                 /* setup */
  b.p = v->pkt; b.len = v->pkt_len; b.pos = 7; b.bit = 0; b.eof = 0;
  v->nbooks = (int)getbits(&b, 8) + 1; v->books = calloc((size_t)v->nbooks, sizeof(Book));
  for (int i = 0; i < v->nbooks; i++) if (book_read(&v->books[i], &b)) return -2;
  int ntime = (int)getbits(&b, 6) + 1; for (int i = 0; i < ntime; i++) if (getbits(&b, 16)) return -3;
  v->nfloors = (int)getbits(&b, 6) + 1; v->floor_type = calloc((size_t)v->nfloors, sizeof(int)); v->floors = calloc((size_t)v->nfloors, sizeof(Floor1));
  for (int i = 0; i < v->nfloors; i++) {
    v->floor_type[i] = (int)getbits(&b, 16);
    if (v->floor_type[i] != 1) return -4;   /* floor 0: not used by any encoder since 2002 */
    Floor1 *f = &v->floors[i]; int maxclass = -1;
    f->partitions = (int)getbits(&b, 5);
    for (int j = 0; j < f->partitions; j++) { f->pclass[j] = (uint8_t)getbits(&b, 4); if (f->pclass[j] > maxclass) maxclass = f->pclass[j]; }
    for (int c = 0; c <= maxclass; c++) {
      f->cdim[c] = (int)getbits(&b, 3) + 1; f->csub[c] = (int)getbits(&b, 2);
      if (f->csub[c]) f->cmaster[c] = (int)getbits(&b, 8);
      for (int k = 0; k < (1 << f->csub[c]); k++) { f->subbooks[c][k] = (int)getbits(&b, 8) - 1; if (f->subbooks[c][k] >= v->nbooks) return -5; }
      if (f->cmaster[c] >= v->nbooks) return -5;
    }
    f->mult = (int)getbits(&b, 2) + 1; int rb = (int)getbits(&b, 4);
    f->X[0] = 0; f->X[1] = 1 << rb; f->nvalues = 2;
    for (int j = 0; j < f->partitions; j++) for (int k = 0; k < f->cdim[f->pclass[j]]; k++) {
      if (f->nvalues >= 65) return -5;
      f->X[f->nvalues++] = (int)getbits(&b, rb);
    }
    for (int j = 0; j < f->nvalues; j++) f->sorted[j] = j;
    for (int a = 1; a < f->nvalues; a++) for (int c = a; c > 0 && f->X[f->sorted[c - 1]] > f->X[f->sorted[c]]; c--) { int t = f->sorted[c]; f->sorted[c] = f->sorted[c - 1]; f->sorted[c - 1] = t; }
  }
  v->nres = (int)getbits(&b, 6) + 1; v->res = calloc((size_t)v->nres, sizeof(Residue));
  for (int i = 0; i < v->nres; i++) {
    Residue *r = &v->res[i];
    r->type = (int)getbits(&b, 16); if (r->type > 2) return -6;
    r->begin = (int)getbits(&b, 24); r->end = (int)getbits(&b, 24); r->psize = (int)getbits(&b, 24) + 1;
    r->nclass = (int)getbits(&b, 6) + 1; r->classbook = (int)getbits(&b, 8);
    int casc[64];
    for (int c = 0; c < r->nclass; c++) { int lo = (int)getbits(&b, 3), hi = getbit(&b) ? (int)getbits(&b, 5) : 0; casc[c] = hi * 8 + lo; }
    for (int c = 0; c < r->nclass; c++) for (int k = 0; k < 8; k++) r->books[c][k] = (casc[c] >> k & 1) ? (int)getbits(&b, 8) : -1;
    if (r->classbook >= v->nbooks || v->books[r->classbook].dim < 1) return -6;
    for (int c = 0; c < r->nclass; c++) for (int k = 0; k < 8; k++) if (r->books[c][k] >= 0 && (r->books[c][k] >= v->nbooks || !v->books[r->books[c][k]].vq)) return -6;
  }
  v->nmaps = (int)getbits(&b, 6) + 1; v->maps = calloc((size_t)v->nmaps, sizeof(Mapping));
  for (int i = 0; i < v->nmaps; i++) {
    Mapping *m = &v->maps[i];
    if (getbits(&b, 16) != 0) return -7;
    m->submaps = getbit(&b) ? (int)getbits(&b, 4) + 1 : 1;
    if (getbit(&b)) {
      m->steps = (int)getbits(&b, 8) + 1; int bits = ilog((uint32_t)v->channels - 1);
      for (int s = 0; s < m->steps; s++) { m->mag[s] = (int)getbits(&b, bits); m->ang[s] = (int)getbits(&b, bits); if (m->mag[s] >= v->channels || m->ang[s] >= v->channels || m->mag[s] == m->ang[s]) return -7; }
    }
    if (getbits(&b, 2)) return -8;
    for (int c = 0; c < v->channels; c++) { m->mux[c] = m->submaps > 1 ? (int)getbits(&b, 4) : 0; if (m->mux[c] >= m->submaps) return -8; }
    for (int s = 0; s < m->submaps; s++) { getbits(&b, 8); m->floor[s] = (int)getbits(&b, 8); m->residue[s] = (int)getbits(&b, 8); if (m->floor[s] >= v->nfloors || m->residue[s] >= v->nres) return -8; }
  }
  v->nmodes = (int)getbits(&b, 6) + 1; v->modes = calloc((size_t)v->nmodes, sizeof(Mode));
  for (int i = 0; i < v->nmodes; i++) {
    v->modes[i].blockflag = getbit(&b); getbits(&b, 16); getbits(&b, 16); v->modes[i].mapping = (int)getbits(&b, 8); if (v->modes[i].mapping >= v->nmaps) return -9;
  }
  if (b.eof || !getbit(&b)) return -9;   /* framing bit */
  for (int c = 0; c < v->channels; c++) {
    v->overlap[c] = calloc((size_t)v->bs[1], sizeof(float));
    v->vec[c] = calloc((size_t)v->bs[1], sizeof(float)); v->floorv[c] = calloc((size_t)v->bs[1], sizeof(float));
  }
  v->outbuf = malloc(sizeof(float) * (size_t)v->bs[1] * (size_t)v->channels);
  return 0;
}

/* ---------------- floor 1 ---------------- */
static float inv_db[256];
static int render_point(int x0, int y0, int x1, int y1, int x) {
  int dy = y1 - y0, adx = x1 - x0, ady = abs(dy), err = ady * (x - x0), off = err / adx;
  return dy < 0 ? y0 - off : y0 + off;
}
static void render_line(int x0, int y0, int x1, int y1, int *v, int n) {
  int dy = y1 - y0, adx = x1 - x0, ady = abs(dy), base = dy / adx, x = x0, y = y0, err = 0;
  int sy = dy < 0 ? base - 1 : base + 1;
  ady -= abs(base) * adx;
  if (x < n) v[x] = y;
  for (x = x0 + 1; x < x1; x++) {
    err += ady;
    if (err >= adx) { err -= adx; y += sy; } else y += base;
    if (x < n) v[x] = y;
  }
}
/* returns 1 if the channel has a floor (nonzero), and fills out[0..n2) with the curve */
static int floor1_decode(VorbisDec *v, Floor1 *f, Bits *b, float *out, int n2) {
  if (!getbit(b)) return 0;
  static const int ranges[4] = {256, 128, 86, 64};
  int range = ranges[f->mult - 1], Y[65], fy[65]; uint8_t step2[65];
  int bits = ilog((uint32_t)range - 1);
  Y[0] = (int)getbits(b, bits); Y[1] = (int)getbits(b, bits);
  int off = 2;
  for (int i = 0; i < f->partitions; i++) {
    int c = f->pclass[i], cdim = f->cdim[c], cbits = f->csub[c], csub = (1 << cbits) - 1, cval = 0;
    if (cbits) { cval = book_decode(&v->books[f->cmaster[c]], b); if (cval < 0) return 0; }
    for (int j = 0; j < cdim; j++) {
      int book = f->subbooks[c][cval & csub]; cval >>= cbits;
      if (book >= 0) { int r = book_decode(&v->books[book], b); Y[off + j] = r < 0 ? 0 : r; } else Y[off + j] = 0;
    }
    off += cdim;
  }
  if (b->eof) return 0;
  step2[0] = step2[1] = 1; fy[0] = Y[0]; fy[1] = Y[1];
  for (int i = 2; i < f->nvalues; i++) {
    int lo = 0, hi = 1, lx = -1, hx = 1 << 30;
    for (int j = 0; j < i; j++) {
      if (f->X[j] < f->X[i] && f->X[j] > lx) { lx = f->X[j]; lo = j; }
      if (f->X[j] > f->X[i] && f->X[j] < hx) { hx = f->X[j]; hi = j; }
    }
    int pred = render_point(f->X[lo], fy[lo], f->X[hi], fy[hi], f->X[i]);
    int val = Y[i], highroom = range - pred, lowroom = pred, room = (highroom < lowroom ? highroom : lowroom) * 2;
    if (val) {
      step2[lo] = step2[hi] = 1; step2[i] = 1;
      if (val >= room) fy[i] = highroom > lowroom ? val - lowroom + pred : pred - val + highroom - 1;
      else fy[i] = (val & 1) ? pred - (val + 1) / 2 : pred + val / 2;
    } else { step2[i] = 0; fy[i] = pred; }
    if (fy[i] < 0) fy[i] = 0; else if (fy[i] >= range) fy[i] = range - 1;   /* only a damaged file goes outside */
  }
  int *line = v->flr_y;
  for (int i = 0; i < n2; i++) line[i] = 0;
  int lx = 0, ly = fy[0] * f->mult, hx = 0, hy = ly;
  for (int k = 1; k < f->nvalues; k++) {
    int i = f->sorted[k];
    if (!step2[i]) continue;
    hy = fy[i] * f->mult; hx = f->X[i];
    if (hx > lx) render_line(lx, ly, hx, hy, line, n2);
    lx = hx; ly = hy;
  }
  if (hx < n2) render_line(hx, hy, n2, hy, line, n2);
  for (int i = 0; i < n2; i++) { int idx = line[i]; if (idx < 0) idx = 0; if (idx > 255) idx = 255; out[i] = inv_db[idx]; }
  return 1;
}

/* ---------------- residue ---------------- */
static void residue_decode(VorbisDec *v, Residue *r, Bits *b, float **vecs, int nch, const int *dnd, int n2) {
  Book *cb = &v->books[r->classbook];
  int cpc = cb->dim;
  if (r->type == 2) {
    int any = 0; for (int c = 0; c < nch; c++) if (!dnd[c]) any = 1;
    if (!any) return;
    int total = n2 * nch;
    float *iv = calloc((size_t)total, sizeof(float));
    int lb = r->begin < total ? r->begin : total, le = r->end < total ? r->end : total;
    int nparts = (le - lb) / r->psize;
    if (nparts > 0) {
      int *cls = malloc(sizeof(int) * (size_t)(nparts + cpc));
      for (int pass = 0; pass < 8; pass++) {
        int pc = 0;
        while (pc < nparts) {
          if (pass == 0) {
            int t = book_decode(cb, b); if (t < 0) goto done2;
            for (int i = cpc - 1; i >= 0; i--) { cls[pc + i] = t % r->nclass; t /= r->nclass; }
          }
          for (int i = 0; i < cpc && pc < nparts; i++, pc++) {
            int bk = r->books[cls[pc]][pass];
            if (bk < 0) continue;
            Book *book = &v->books[bk]; int o = lb + pc * r->psize;
            for (int k = 0; k < r->psize;) {
              int e = book_decode(book, b); if (e < 0) goto done2;
              for (int d = 0; d < book->dim && k < r->psize; d++) iv[o + k++] += book->vq[(size_t)e * book->dim + d];
            }
          }
        }
      }
    done2:
      free(cls);
    }
    for (int i = 0; i < n2; i++) for (int c = 0; c < nch; c++) vecs[c][i] = iv[i * nch + c];
    free(iv);
    return;
  }
  int lb = r->begin < n2 ? r->begin : n2, le = r->end < n2 ? r->end : n2;
  int nparts = (le - lb) / r->psize;
  if (nparts <= 0) return;
  int *cls[8]; for (int c = 0; c < nch; c++) cls[c] = malloc(sizeof(int) * (size_t)(nparts + cpc));
  for (int pass = 0; pass < 8; pass++) {
    int pc = 0;
    while (pc < nparts) {
      if (pass == 0) for (int c = 0; c < nch; c++) {
        if (dnd[c]) continue;
        int t = book_decode(cb, b); if (t < 0) goto done;
        for (int i = cpc - 1; i >= 0; i--) { cls[c][pc + i] = t % r->nclass; t /= r->nclass; }
      }
      for (int i = 0; i < cpc && pc < nparts; i++, pc++) {
        for (int c = 0; c < nch; c++) {
          if (dnd[c]) continue;
          int bk = r->books[cls[c][pc]][pass];
          if (bk < 0) continue;
          Book *book = &v->books[bk]; int o = lb + pc * r->psize; float *vv = vecs[c];
          if (r->type == 0) {
            int step = r->psize / book->dim;
            for (int k = 0; k < step; k++) {
              int e = book_decode(book, b); if (e < 0) goto done;
              for (int d = 0; d < book->dim; d++) vv[o + k + d * step] += book->vq[(size_t)e * book->dim + d];
            }
          } else {
            for (int k = 0; k < r->psize;) {
              int e = book_decode(book, b); if (e < 0) goto done;
              for (int d = 0; d < book->dim && k < r->psize; d++) vv[o + k++] += book->vq[(size_t)e * book->dim + d];
            }
          }
        }
      }
    }
  }
done:
  for (int c = 0; c < nch; c++) free(cls[c]);
}

/* ---------------- inverse MDCT (via an N-point complex FFT) ---------------- */
static void fft(float *re, float *im, int n) {   /* in place, forward sign +i (inverse transform, unscaled) */
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
    if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int len = 2; len <= n; len <<= 1) {
    double ang = 2 * M_PI / len; float wr = (float)cos(ang), wi = (float)sin(ang);
    for (int i = 0; i < n; i += len) {
      float cr = 1, ci = 0;
      for (int k = 0; k < len / 2; k++) {
        int a = i + k, bb = a + len / 2;
        float tr = re[bb] * cr - im[bb] * ci, ti = re[bb] * ci + im[bb] * cr;
        re[bb] = re[a] - tr; im[bb] = im[a] - ti; re[a] += tr; im[a] += ti;
        float ncr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = ncr;
      }
    }
  }
}
/* y[n] = sum_k X[k] cos(2pi/N (n + N/4 + 1/2)(k + 1/2)), n < N, k < N/2 */
static void imdct(const float *X, float *y, int N) {
  static float *re, *im; static int cap;
  if (cap < N) { re = realloc(re, sizeof(float) * (size_t)N); im = realloc(im, sizeof(float) * (size_t)N); cap = N; }
  double n0 = N / 4.0 + 0.5;
  for (int k = 0; k < N; k++) {
    if (k < N / 2) { double a = 2 * M_PI * n0 * k / N; re[k] = (float)(X[k] * cos(a)); im[k] = (float)(X[k] * sin(a)); }
    else { re[k] = 0; im[k] = 0; }
  }
  fft(re, im, N);
  for (int n = 0; n < N; n++) {
    double a = M_PI * (n + n0) / N;
    y[n] = (float)(cos(a) * re[n] - sin(a) * im[n]);
  }
}
static float vwin(int i, int n) { double x = sin((i + 0.5) / n * M_PI / 2); return (float)sin(M_PI / 2 * x * x); }

/* ---------------- audio packets ---------------- */
static int decode_packet(VorbisDec *v) {   /* fills v->outbuf with frames; returns frames (0 = nothing yet), -1 at end */
  if (!next_packet(v)) return -1;
  Bits b = {v->pkt, v->pkt_len, 0, 0, 0};
  if (getbit(&b)) return 0;   /* not an audio packet */
  int mode = (int)getbits(&b, ilog((uint32_t)v->nmodes - 1));
  if (mode >= v->nmodes) return 0;
  Mode *md = &v->modes[mode]; Mapping *mp = &v->maps[md->mapping];
  int n = v->bs[md->blockflag], n2 = n / 2, prevw = 0, nextw = 0;
  if (md->blockflag) { prevw = getbit(&b); nextw = getbit(&b); }
  int nofloor[8], dnd[8];
  for (int c = 0; c < v->channels; c++) {
    int sub = mp->mux[c]; int fl = mp->floor[sub];
    nofloor[c] = !floor1_decode(v, &v->floors[fl], &b, v->floorv[c], n2);
    memset(v->vec[c], 0, sizeof(float) * (size_t)n2);
  }
  int noresidue[8]; for (int c = 0; c < v->channels; c++) noresidue[c] = nofloor[c];
  for (int s = 0; s < mp->steps; s++) if (!noresidue[mp->mag[s]] || !noresidue[mp->ang[s]]) noresidue[mp->mag[s]] = noresidue[mp->ang[s]] = 0;
  for (int sm = 0; sm < mp->submaps; sm++) {
    float *vecs[8]; int nch = 0;
    for (int c = 0; c < v->channels; c++) if (mp->mux[c] == sm) { dnd[nch] = noresidue[c]; vecs[nch++] = v->vec[c]; }
    residue_decode(v, &v->res[mp->residue[sm]], &b, vecs, nch, dnd, n2);
  }
  for (int s = mp->steps - 1; s >= 0; s--) {
    float *M = v->vec[mp->mag[s]], *A = v->vec[mp->ang[s]];
    for (int j = 0; j < n2; j++) {
      float m = M[j], a = A[j], nm, na;
      if (m > 0) { if (a > 0) { nm = m; na = m - a; } else { na = m; nm = m + a; } }
      else { if (a > 0) { nm = m; na = m + a; } else { na = m; nm = m - a; } }
      M[j] = nm; A[j] = na;
    }
  }
  float *blk = malloc(sizeof(float) * (size_t)n);
  int frames = v->have_prev ? v->prev_n / 4 + n / 4 : 0;
  int shift = v->prev_n / 4 - n / 4;   /* current block index = j - shift */
  /* window shape for this block */
  int ls, le, ln, rs, re_, rn;
  if (md->blockflag && !prevw) { ls = n / 4 - v->bs[0] / 4; le = n / 4 + v->bs[0] / 4; ln = v->bs[0] / 2; } else { ls = 0; le = n2; ln = n2; }
  if (md->blockflag && !nextw) { rs = n * 3 / 4 - v->bs[0] / 4; re_ = n * 3 / 4 + v->bs[0] / 4; rn = v->bs[0] / 2; } else { rs = n2; re_ = n; rn = n2; }
  for (int c = 0; c < v->channels; c++) {
    if (nofloor[c]) memset(blk, 0, sizeof(float) * (size_t)n);
    else {
      for (int j = 0; j < n2; j++) v->vec[c][j] *= v->floorv[c][j];
      imdct(v->vec[c], blk, n);
      for (int i = 0; i < n; i++) {
        float w;
        if (i < ls) w = 0; else if (i < le) w = vwin(i - ls, ln); else if (i < rs) w = 1;
        else if (i < re_) w = vwin(rn - 1 - (i - rs), rn); else w = 0;
        blk[i] *= w;
      }
    }
    if (v->have_prev) {
      for (int j = 0; j < frames; j++) {
        float s = j < v->prev_n / 2 ? v->overlap[c][j] : 0;
        int k = j - shift; if (k >= 0 && k < n) s += blk[k];
        v->outbuf[j * v->channels + c] = s;
      }
    }
    memcpy(v->overlap[c], blk + n2, sizeof(float) * (size_t)n2);
  }
  free(blk);
  v->prev_n = n; v->have_prev = 1;
  /* trim the very end to the last page's granule position */
  if (v->last_granule > 0 && v->produced + frames > v->last_granule) frames = (int)(v->last_granule - v->produced);
  if (frames < 0) frames = 0;
  v->produced += frames;
  return frames;
}

/* ---------------- public ---------------- */
VorbisDec *vorbis_open(const uint8_t *data, size_t len) {
  if (!inv_db[255]) for (int i = 0; i < 256; i++) inv_db[i] = (float)exp((i - 255) * (log(1.0 / 1.0649863e-07) / 255.0));
  if (len < 27) return NULL;
  VorbisDec *v = calloc(1, sizeof *v); v->data = data; v->len = len;
  /* last page's granule = total samples */
  for (size_t p = len >= 27 ? len - 27 : 0; ; p--) {
    if (!memcmp(data + p, "OggS", 4)) { uint64_t g = 0; for (int i = 7; i >= 0; i--) g = (g << 8) | data[p + 6 + i]; v->last_granule = (int64_t)g; break; }
    if (p == 0 || len - p > 70000) break;
  }
  if (read_headers(v)) { vorbis_close(v); return NULL; }
  v->flr_y = malloc(sizeof(int) * (size_t)v->bs[1]);
  return v;
}
int vorbis_channels(VorbisDec *v) { return v->channels; }
int vorbis_rate(VorbisDec *v) { return v->rate; }
long long vorbis_length(VorbisDec *v) { return v->last_granule; }
int vorbis_read(VorbisDec *v, float *out, int max_frames) {   /* interleaved floats; 0 at the end */
  int got = 0;
  while (got < max_frames) {
    if (v->out_pos < v->out_len) {
      int n = v->out_len - v->out_pos; if (n > max_frames - got) n = max_frames - got;
      memcpy(out + (size_t)got * v->channels, v->outbuf + (size_t)v->out_pos * v->channels, sizeof(float) * (size_t)n * v->channels);
      v->out_pos += n; got += n; continue;
    }
    int f = decode_packet(v);
    if (f < 0) break;
    v->out_len = f; v->out_pos = 0;
  }
  return got;
}
void vorbis_rewind(VorbisDec *v) {
  v->page_pos = 0; v->nseg = v->segi = 0; v->have_prev = 0; v->prev_n = 0; v->out_len = v->out_pos = 0; v->produced = 0;
  for (int i = 0; i < 3; i++) next_packet(v);   /* skip the headers */
}
void vorbis_close(VorbisDec *v) {
  if (!v) return;
  for (int i = 0; i < v->nbooks; i++) { free(v->books[i].len); free(v->books[i].tree); free(v->books[i].vq); }
  free(v->books); free(v->floor_type); free(v->floors); free(v->res); free(v->maps); free(v->modes);
  for (int c = 0; c < 8; c++) { free(v->overlap[c]); free(v->vec[c]); free(v->floorv[c]); }
  free(v->outbuf); free(v->pkt); free(v->flr_y); free(v);
}
