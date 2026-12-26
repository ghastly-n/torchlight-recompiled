/* Bridge: GCC 4.0 libstdc++ iostreams (file and string streams), implemented natively but laid out
   exactly as the game's inlined code expects (offsets measured from the game's own call sites):

     kind   subobjects                                 buffer   basic_ios   (sizes as GCC 4.0 i386 Darwin)
     IFS    istream@0                                  +8       +528        filebuf is 520 bytes, 8-aligned
     OFS    ostream@0                                  +8       +528
     FS     istream@0 ostream@8                        +16      +536
     ISS    istream@0                                  +8       +48         stringbuf is 40 bytes
     OSS    ostream@0                                  +4       +44
     SS     istream@0 ostream@8                        +12      +52
   ios_base: vptr, precision@4, width@8, flags@12, exceptions@16, state@20, ..., word@104, locale@108;
   basic_ios<char>: tie@112, fill@116, streambuf*@120 (wchar_t: fill is 4 bytes, streambuf*@124).
   streambuf: vptr, in_beg@4, in_cur@8, in_end@12, out_beg@16, out_cur@20, out_end@24.
   Vtables are ours (built in game memory): [-12] virtual-base offset, [-8] offset-to-top, [-4] typeinfo,
   then the virtual slots, which point at bridge functions. Input data is exposed through the real
   in_beg/in_cur/in_end fields so the game's inlined sgetc()/sbumpc() read it directly. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "imports.h"
#include "rt_bridge.h"
#define B(name) static void name(void)

enum { IFS, OFS, FS, ISS, OSS, SS, NKINDS };
static const struct { int is_off, os_off, sb, ios; int is_file; } L[NKINDS] = {
  {0, -1, 8, 528, 1}, {-1, 0, 8, 528, 1}, {0, 8, 16, 536, 1},
  {0, -1, 8, 48, 0}, {-1, 0, 4, 44, 0}, {0, 8, 12, 52, 0},
};
enum { GOOD = 0, BAD = 1, EOFB = 2, FAIL = 4 };
enum { M_APP = 1, M_ATE = 2, M_BIN = 4, M_IN = 8, M_OUT = 16, M_TRUNC = 32 };   /* GCC _Ios_Openmode */
#define CHUNK 65536u

typedef struct St {
  uint32_t obj, sb, ios; int kind, cs;
  FILE *f;
  uint32_t buf, cap, len;    /* game-memory buffer: whole content (string streams) or a read chunk (files) */
  long chunk_pos;            /* file offset of buf[0] for file read chunks */
} St;
static St *tab[8192]; static int tabn;   /* all in use are below tabn */
static St *find_obj(uint32_t a) {   /* by complete object or streambuf address */
  for (int i = 0; i < tabn; i++) if (tab[i] && (tab[i]->obj == a || tab[i]->sb == a)) return tab[i];
  return NULL;
}
static St *from_sub(uint32_t sub) {  /* from any istream/ostream/ios subobject pointer: use offset-to-top */
  St *s = find_obj(sub); if (s) return s;
  uint32_t vp = rd32(sub); int32_t ott = (int32_t)rd32(vp - 8);
  s = find_obj(sub + (uint32_t)ott);
  if (!s) {
    fprintf(stderr, "[tl] stream op on unknown object 0x%x (vptr 0x%x, offset-to-top %d); known streams:", sub, vp, ott);
    for (int i = 0; i < 8192; i++) if (tab[i]) fprintf(stderr, " %d@0x%x(vt 0x%x)", tab[i]->kind, tab[i]->obj, rd32(tab[i]->obj));
    { uint32_t ebp; memcpy(&ebp, CPU + 0x14, 4); { uint32_t ce = rd32(ebp); fprintf(stderr, "\n[tl] dtor this=0x%x, caller EBP=0x%x, [callerEBP-0x104]=0x%x, [callerEBP-0xe0 + 12]=stream?\n", rd32(ebp + 8), ce, rd32(ce - 0x104)); } }
    tl_report(); exit(10); }
  return s;
}
static uint32_t STATE(St *s) { return rd32(s->ios + 20); }
static void st_setstate(St *s, uint32_t b) { wr32(s->ios + 20, STATE(s) | b); }
static void sb_set_get(St *s, uint32_t cur_off) {   /* expose buf[0..len) as the get area */
  wr32(s->sb + 4, s->buf); wr32(s->sb + 8, s->buf + cur_off * s->cs); wr32(s->sb + 12, s->buf + s->len * s->cs);
}
static uint32_t gpos(St *s) { return (rd32(s->sb + 8) - s->buf) / s->cs; }

/* ---- vtables -------------------------------------------------------------------------------- */
static uint32_t vt_main[NKINDS], vt_ostream_sub[NKINDS], vt_ios[NKINDS], vt_sb;
static void ios_dtor(void); static void ios_ddtor(void);
static void sb_underflow(void); static void sb_uflow(void); static void sb_overflow(void); static void sb_xsputn(void);
static void sb_xsgetn(void); static void sb_nop(void); static void sb_sync(void); static void sb_pbackfail(void);
static uint32_t make_vt(int32_t vbase, int32_t ott, int nslots, const uint32_t *slots) {
  uint32_t v = g_malloc(12 + 4 * nslots) + 12;
  wr32(v - 12, (uint32_t)vbase); wr32(v - 8, (uint32_t)ott); wr32(v - 4, 0);
  for (int i = 0; i < nslots; i++) wr32(v + 4 * i, slots[i]);
  return v;
}
static void init_vtables(void) {
  if (vt_sb) return;
  uint32_t d1 = tl_cb_addr(ios_dtor, "stream dtor"), d0 = tl_cb_addr(ios_ddtor, "stream deleting dtor");
  uint32_t ss[2] = {d1, d0};
  for (int k = 0; k < NKINDS; k++) {
    vt_main[k] = make_vt(L[k].ios, 0, 2, ss);
    if (L[k].os_off > 0) vt_ostream_sub[k] = make_vt(L[k].ios - L[k].os_off, -L[k].os_off, 2, ss);
    vt_ios[k] = make_vt(0, -L[k].ios, 2, ss);
  }
  uint32_t nop = tl_cb_addr(sb_nop, "streambuf nop");
  uint32_t sl[14] = {nop, nop, nop, nop, nop, nop, tl_cb_addr(sb_sync, "streambuf sync"), nop,
                     tl_cb_addr(sb_xsgetn, "streambuf xsgetn"), tl_cb_addr(sb_underflow, "streambuf underflow"),
                     tl_cb_addr(sb_uflow, "streambuf uflow"), tl_cb_addr(sb_pbackfail, "streambuf pbackfail"),
                     tl_cb_addr(sb_xsputn, "streambuf xsputn"), tl_cb_addr(sb_overflow, "streambuf overflow")};
  vt_sb = make_vt(0, 0, 14, sl);
}

static St *construct(uint32_t obj, int kind, int cs) {
  init_vtables();
  St *s = calloc(1, sizeof *s);
  if (tl_trace) fprintf(stderr, "[tl]    stream construct kind %d at 0x%x\n", kind, obj);
  s->obj = obj; s->kind = kind; s->cs = cs; s->sb = obj + L[kind].sb; s->ios = obj + L[kind].ios;
  wr32(obj, vt_main[kind]);
  if (L[kind].is_off >= 0) wr32(obj + L[kind].is_off + 4, 0);                 /* _M_gcount */
  if (L[kind].os_off > 0) wr32(obj + L[kind].os_off, vt_ostream_sub[kind]);
  memset(P(s->sb), 0, 32); wr32(s->sb, vt_sb);
  uint32_t io = s->ios;
  /* clear only through the streambuf pointer: the facet caches after it (ctype/num_put/num_get) are never read
     by the game, and an fstream on the game's stack is exactly 664 bytes, so clearing all 136 bytes ran 8 bytes
     past it and wiped the next local (this was the start-up "DOUBLE FREE" in copyFileTo) */
  memset(P(io), 0, 128); wr32(io, vt_ios[kind]);
  wr32(io + 4, 6); wr32(io + 12, 0x1002); wr32(io + 100, 8); wr32(io + 104, io + 36);
  if (cs == 1) { MEM[io + 116] = ' '; wr32(io + 120, s->sb); } else { wr32(io + 116, ' '); wr32(io + 124, s->sb); }
  for (int i = 0; i < 8192; i++) if (!tab[i]) { tab[i] = s; if (i >= tabn) tabn = i + 1; break; }
  return s;
}
static void destroy(St *s) {
  if (s->f) fclose(s->f);
  if (s->buf) g_free(s->buf);
  for (int i = 0; i < tabn; i++) if (tab[i] == s) tab[i] = NULL;
  while (tabn > 0 && !tab[tabn - 1]) tabn--;
  free(s);
}

/* ---- buffers --------------------------------------------------------------------------------- */
static void reserve(St *s, uint32_t n) {
  if (n <= s->cap) return;
  uint32_t cap = s->cap ? s->cap : 64; while (cap < n) cap *= 2;
  uint32_t off = s->buf ? gpos(s) : 0, nb = g_malloc(cap * s->cs);
  if (s->buf) { memcpy(P(nb), P(s->buf), s->len * s->cs); g_free(s->buf); }
  s->buf = nb; s->cap = cap; sb_set_get(s, off);
}
static int refill(St *s) {   /* file streams: read the next chunk into the get area */
  if (!s->f) return 0;
  long here = ftell(s->f);
  if (!s->buf) { s->buf = g_malloc(CHUNK); s->cap = CHUNK; }
  size_t n = fread(P(s->buf), 1, CHUNK, s->f);
  s->chunk_pos = here; s->len = (uint32_t)n; sb_set_get(s, 0);
  return n > 0;
}
static int peekc(St *s) {   /* -1 at end */
  uint32_t cur = rd32(s->sb + 8), end = rd32(s->sb + 12);
  if (cur >= end && !(s->f && refill(s))) return -1;
  cur = rd32(s->sb + 8);
  return s->cs == 1 ? MEM[cur] : (int)rd32(cur);
}
static int getc_(St *s) { int c = peekc(s); if (c >= 0) wr32(s->sb + 8, rd32(s->sb + 8) + s->cs); return c; }
static void put(St *s, const char *p, size_t n) {
  if (s->f) { fwrite(p, 1, n, s->f); return; }
  if (L[s->kind].is_file) { st_setstate(s, BAD); return; }
  reserve(s, s->len + (uint32_t)n);
  for (size_t i = 0; i < n; i++) { if (s->cs == 1) MEM[s->buf + s->len + i] = (uint8_t)p[i]; else wr32(s->buf + 4 * (s->len + (uint32_t)i), (uint8_t)p[i]); }
  uint32_t off = gpos(s); s->len += (uint32_t)n; sb_set_get(s, off);
}
static void set_content(St *s, uint32_t src, uint32_t n) {
  s->len = 0; reserve(s, n + 1);
  memcpy(P(s->buf), P(src), n * s->cs); s->len = n; sb_set_get(s, 0);
}

/* ---- formatting with the stream's own flags -------------------------------------------- */
static void put_formatted(St *s, const char *txt) {
  uint32_t w = rd32(s->ios + 8), fl = rd32(s->ios + 12); size_t n = strlen(txt);
  wr32(s->ios + 8, 0);
  if (w > n && !(fl & 32)) { char pad[256]; size_t k = w - n < 255 ? w - n : 255; memset(pad, s->cs == 1 ? MEM[s->ios + 116] : ' ', k); put(s, pad, k); }
  put(s, txt, n);
  if (w > n && (fl & 32)) { char pad[256]; size_t k = w - n < 255 ? w - n : 255; memset(pad, ' ', k); put(s, pad, k); }
}
static void fmt_int(St *s, long long v, int is_unsigned) {
  uint32_t fl = rd32(s->ios + 12); char b[64];
  if (fl & 8) snprintf(b, sizeof b, (fl & 16384) ? "%s%llX" : "%s%llx", (fl & 512) ? "0x" : "", (unsigned long long)v);
  else if (fl & 64) snprintf(b, sizeof b, "%s%llo", (fl & 512) ? "0" : "", (unsigned long long)v);
  else if (is_unsigned) snprintf(b, sizeof b, "%llu", (unsigned long long)v);
  else snprintf(b, sizeof b, (fl & 2048) ? "%+lld" : "%lld", v);
  put_formatted(s, b);
}
static void fmt_double(St *s, double v) {
  uint32_t fl = rd32(s->ios + 12); int prec = (int)rd32(s->ios + 4); char b[512];
  if ((fl & 260) == 4) snprintf(b, sizeof b, "%.*f", prec, v);
  else if ((fl & 260) == 256) snprintf(b, sizeof b, (fl & 16384) ? "%.*E" : "%.*e", prec, v);
  else snprintf(b, sizeof b, (fl & 1024) ? "%#.*g" : "%.*g", prec ? prec : 1, v);
  put_formatted(s, b);
}
static St *os_this(void) { return from_sub(ARG(0)); }

/* ostream members: this = ostream subobject; return *this */
B(os_int) { St *s = os_this(); fmt_int(s, (int32_t)ARG(1), 0); RET(ARG(0)); }
B(os_long) { St *s = os_this(); fmt_int(s, (int32_t)ARG(1), 0); RET(ARG(0)); }
B(os_ulong) { St *s = os_this(); fmt_int(s, ARG(1), 1); RET(ARG(0)); }
B(os_ll) { St *s = os_this(); fmt_int(s, (long long)((uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32)), 0); RET(ARG(0)); }
B(os_float) { St *s = os_this(); fmt_double(s, ARGF(1)); RET(ARG(0)); }
B(os_ull) { St *s = os_this(); fmt_int(s, (long long)((uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32)), 1); RET(ARG(0)); }
B(os_double) { St *s = os_this(); fmt_double(s, ARGD(1)); RET(ARG(0)); }
B(os_bool) { St *s = os_this(); uint32_t fl = rd32(s->ios + 12); put_formatted(s, (fl & 1) ? ((ARG(1) & 0xff) ? "true" : "false") : ((ARG(1) & 0xff) ? "1" : "0")); RET(ARG(0)); }
B(os_ptr) { St *s = os_this(); char b[32]; snprintf(b, sizeof b, "0x%x", ARG(1)); put_formatted(s, b); RET(ARG(0)); }
B(os_cstr) { St *s = os_this(); put_formatted(s, P(ARG(1))); RET(ARG(0)); }
B(os_char) { St *s = os_this(); char b[2] = {(char)ARG(1), 0}; put_formatted(s, b); RET(ARG(0)); }
B(os_string) { St *s = os_this(); uint32_t d = tl_string_data(ARG(1)), n = tl_string_len(ARG(1));
  char *tmp = malloc(n + 1); memcpy(tmp, P(d), n); tmp[n] = 0; put(s, tmp, n); free(tmp); RET(ARG(0)); }
B(os_write) { St *s = os_this(); put(s, P(ARG(1)), ARG(2)); RET(ARG(0)); }
B(os_flush) { St *s = os_this(); if (s->f) fflush(s->f); RET(ARG(0)); }
B(os_endl) { St *s = os_this(); put(s, "\n", 1); if (s->f) fflush(s->f); RET(ARG(0)); }
B(os_streambuf) {  /* operator<<(streambuf*): copy everything readable from the other stream */
  St *s = os_this(); St *src = find_obj(ARG(1)); int c;
  if (src) while ((c = getc_(src)) >= 0) { char ch = (char)c; put(s, &ch, 1); }
  RET(ARG(0)); }
B(os_tellp) {   /* returns std::fpos (136 bytes) through a hidden pointer; the callee pops it */
  uint32_t res = ARG(0); St *s = from_sub(ARG(1)); long long p = s->f ? (long long)ftell(s->f) : (long long)s->len;
  memset(P(res), 0, 136); memcpy(P(res), &p, 8); RET(res); set_ESP(ESP() + 4); }
B(os_seekp_off) { St *s = os_this(); long off = (long)(int32_t)ARG(1); int dir = (int)ARG(3);
  if (s->f) fseek(s->f, off, dir == 0 ? SEEK_SET : dir == 1 ? SEEK_CUR : SEEK_END); RET(ARG(0)); }
B(os_seekp_pos) { St *s = os_this(); if (s->f) fseek(s->f, (long)(int32_t)ARG(1), SEEK_SET); RET(ARG(0)); }
/* wide ostream (wstringstream) */
B(wos_int) { St *s = os_this(); fmt_int(s, (int32_t)ARG(1), 0); RET(ARG(0)); }
B(wos_ulong) { St *s = os_this(); fmt_int(s, ARG(1), 1); RET(ARG(0)); }
B(wos_ll) { St *s = os_this(); fmt_int(s, (long long)((uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32)), 0); RET(ARG(0)); }
B(wos_double) { St *s = os_this(); fmt_double(s, ARGD(1)); RET(ARG(0)); }

/* istream members: this = istream subobject */
static int skip_ws(St *s) { int c; while ((c = peekc(s)) >= 0 && isspace(c)) getc_(s); return c; }
static int read_token(St *s, char *b, size_t cap, const char *ok) {
  size_t n = 0; int c;
  if (skip_ws(s) < 0) { st_setstate(s, EOFB | FAIL); return 0; }
  while (n + 1 < cap && (c = peekc(s)) >= 0 && strchr(ok, c) && !isspace(c)) { b[n++] = (char)c; getc_(s); }
  b[n] = 0;
  if (peekc(s) < 0) st_setstate(s, EOFB);
  if (!n) st_setstate(s, FAIL);
  return (int)n;
}
#define NUMCH "+-0123456789xXabcdefABCDEF"
#define FLTCH "+-0123456789.eEinfaINFA"
/* integers honour the stream's basefield (std::hex / std::oct / std::dec; none set = detect from 0x/0 prefix),
   e.g. the game reads text colours like |cFFFFBA00 with  stream >> std::hex >> value */
static int stream_base(St *s) { uint32_t fl = rd32(s->ios + 12); return (fl & 8) ? 16 : (fl & 64) ? 8 : (fl & 2) ? 10 : 0; }
static int read_int_token(St *s, char *b, size_t cap) {
  int base = stream_base(s);
  return read_token(s, b, cap, base == 16 || base == 0 ? "+-0123456789xXabcdefABCDEF" : base == 8 ? "+-01234567" : "+-0123456789");
}
B(is_int) { St *s = from_sub(ARG(0)); char b[64]; if (read_int_token(s, b, sizeof b)) wr32(ARG(1), (uint32_t)strtoll(b, NULL, stream_base(s))); RET(ARG(0)); }
B(is_uint) { St *s = from_sub(ARG(0)); char b[64]; if (read_int_token(s, b, sizeof b)) wr32(ARG(1), (uint32_t)strtoull(b, NULL, stream_base(s))); RET(ARG(0)); }
B(is_float) { St *s = from_sub(ARG(0)); char b[64]; if (read_token(s, b, sizeof b, FLTCH)) { float f = strtof(b, NULL); memcpy(P(ARG(1)), &f, 4); } RET(ARG(0)); }
B(is_uchar) { St *s = from_sub(ARG(0)); int c = skip_ws(s); if (c < 0) st_setstate(s, EOFB | FAIL); else { getc_(s); MEM[ARG(1)] = (uint8_t)c; } RET(ARG(0)); }
/* operator>>(istream&, std::string&): a whitespace-delimited word */
B(is_string) {
  St *s = from_sub(ARG(0)); char buf[4096]; size_t n = 0; int c;
  if (skip_ws(s) < 0) { st_setstate(s, EOFB | FAIL); RET(ARG(0)); return; }
  while (n < sizeof buf && (c = peekc(s)) >= 0 && !isspace(c)) { buf[n++] = (char)c; getc_(s); }
  if (peekc(s) < 0) st_setstate(s, EOFB);
  uint32_t tmp = g_malloc((uint32_t)n + 1); memcpy(P(tmp), buf, n);
  uint32_t obj = ARG(1), old = rd32(obj);
  wr32(obj, tl_make_string(tmp, (uint32_t)n, 1)); g_free(tmp);
  (void)old;   /* old rep is released by the string's own refcounting rules: leaked here, small */
  RET(ARG(0));
}
/* std::getline(istream&, std::string&, char delim) */
B(is_getline_str) {
  St *s = from_sub(ARG(0)); uint32_t delim = ARG(2) & 0xff; char *buf = malloc(1 << 20); size_t n = 0; int c = 0, any = 0;
  while ((c = peekc(s)) >= 0) { getc_(s); any = 1; if ((uint32_t)c == delim) break; if (n < (1u << 20)) buf[n++] = (char)c; }
  if (c < 0) st_setstate(s, EOFB);
  if (!any) st_setstate(s, FAIL);
  uint32_t tmp = g_malloc((uint32_t)n + 1); memcpy(P(tmp), buf, n); free(buf);
  wr32(ARG(1), tl_make_string(tmp, (uint32_t)n, 1)); g_free(tmp);
  RET(ARG(0));
}
B(is_read) {
  St *s = from_sub(ARG(0)); uint32_t dst = ARG(1), n = ARG(2), got = 0; int c;
  while (got < n && (c = getc_(s)) >= 0) MEM[dst + got++] = (uint8_t)c;
  wr32(ARG(0) + 4, got); if (got < n) st_setstate(s, EOFB | FAIL); RET(ARG(0));
}
B(is_getline) {
  St *s = from_sub(ARG(0)); uint32_t dst = ARG(1), n = ARG(2), delim = ARG(3) & 0xff, got = 0, ext = 0; int c = 0;
  while (got + 1 < n) {
    c = peekc(s);
    if (c < 0) { st_setstate(s, EOFB); break; }
    getc_(s); ext++;
    if ((uint32_t)c == delim) break;
    MEM[dst + got++] = (uint8_t)c;
  }
  if (n) MEM[dst + got] = 0;
  if (got + 1 >= n && c >= 0 && (uint32_t)c != delim && n) st_setstate(s, FAIL);
  if (!ext) st_setstate(s, FAIL);
  wr32(ARG(0) + 4, ext); RET(ARG(0));
}
static long tell_(St *s) { return s->f ? s->chunk_pos + (long)gpos(s) : (long)gpos(s); }
static void seek_(St *s, long pos) {
  wr32(s->ios + 20, STATE(s) & ~(uint32_t)EOFB);
  if (s->f) { fseek(s->f, pos, SEEK_SET); s->len = 0; s->chunk_pos = pos; if (s->buf) sb_set_get(s, 0); }
  else sb_set_get(s, pos < 0 ? 0 : (uint32_t)pos > s->len ? s->len : (uint32_t)pos);
}
B(is_tellg) { /* returns std::fpos (136 bytes) through a hidden pointer */
  uint32_t res = ARG(0); St *s = from_sub(ARG(1)); long long p = (STATE(s) & (BAD | FAIL)) ? -1 : tell_(s);
  memset(P(res), 0, 136); memcpy(P(res), &p, 8); RET(res); set_ESP(ESP() + 4); }
B(is_seekg_pos) { St *s = from_sub(ARG(0)); seek_(s, (long)(int32_t)ARG(1)); RET(ARG(0)); }
B(is_seekg_off) { St *s = from_sub(ARG(0)); long off = (long)(int32_t)ARG(1); int dir = (int)ARG(3);
  long base = dir == 0 ? 0 : dir == 1 ? tell_(s) : 0;
  if (dir == 2) { if (s->f) { long h = ftell(s->f); fseek(s->f, 0, SEEK_END); base = ftell(s->f); fseek(s->f, h, SEEK_SET); } else base = s->len; }
  seek_(s, base + off); RET(ARG(0)); }

/* basic_ios */
B(ios_clear) { St *s = find_obj(ARG(0) - 0); uint32_t io = ARG(0); (void)s; wr32(io + 20, ARG(1)); }
B(ios_eof) { RET((rd32(ARG(0) + 20) & EOFB) != 0); }
B(ios_fail) { RET((rd32(ARG(0) + 20) & (FAIL | BAD)) != 0); }
B(ios_widen) { RET(ARG(1) & 0xff); }

/* constructors / destructors / open / close */
static void open_(St *s, const char *name, uint32_t mode) {
  extern const char *bridge_hostpath(uint32_t a, char *buf, size_t n);
  char path[2048]; (void)name;
  bridge_hostpath(ARG(1), path, sizeof path);
  const char *m = (mode & M_IN) && (mode & M_OUT) ? ((mode & M_TRUNC) ? "w+b" : "r+b") :
                  (mode & M_OUT) ? ((mode & M_APP) ? "ab" : "wb") : "rb";
  s->f = fopen(path, m);
  if (!s->f && (mode & M_IN) && (mode & M_OUT)) s->f = fopen(path, "w+b");
  if (tl_trace) fprintf(stderr, "[tl]    stream open(\"%s\", %s) -> %s\n", path, m, s->f ? "ok" : "FAILED");
  wr32(s->ios + 20, s->f ? GOOD : FAIL);
  s->len = 0; s->chunk_pos = 0; if (s->buf) sb_set_get(s, 0);
  if (s->f && (mode & M_ATE)) fseek(s->f, 0, SEEK_END);
}
B(ifs_ctor) { construct(ARG(0), IFS, 1); }
B(ifs_ctor_open) { St *s = construct(ARG(0), IFS, 1); open_(s, P(ARG(1)), ARG(2) | M_IN); }
B(ofs_ctor) { construct(ARG(0), OFS, 1); }
B(ofs_ctor_open) { St *s = construct(ARG(0), OFS, 1); open_(s, P(ARG(1)), ARG(2) | M_OUT); }
B(fs_ctor_open) { St *s = construct(ARG(0), FS, 1); open_(s, P(ARG(1)), ARG(2)); }
B(fstream_open) { St *s = from_sub(ARG(0)); if (s->f) { fclose(s->f); s->f = NULL; } open_(s, P(ARG(1)), ARG(2) | (s->kind == IFS ? M_IN : M_OUT)); }
B(fstream_close) { St *s = from_sub(ARG(0)); if (s->f) { fclose(s->f); s->f = NULL; } else st_setstate(s, FAIL); }
B(filebuf_is_open) { St *s = find_obj(ARG(0)); RET(s && s->f ? 1 : 0); }
B(iss_ctor_str) { St *s = construct(ARG(0), ISS, 1); set_content(s, tl_string_data(ARG(1)), tl_string_len(ARG(1))); }
B(oss_ctor) { construct(ARG(0), OSS, 1); }
B(ss_ctor) { construct(ARG(0), SS, 1); }
B(wss_ctor) { construct(ARG(0), SS, 4); }
B(stream_dtor) { St *s = find_obj(ARG(0)); if (s) destroy(s); }
static void ios_dtor(void) { St *s = from_sub(ARG(0)); destroy(s); }
static void ios_ddtor(void) { St *s = from_sub(ARG(0)); uint32_t o = s->obj; destroy(s); g_free(o); }
/* str() through a hidden result pointer (callee pops it) */
static void str_out(St *s, uint32_t res) { wr32(res, tl_make_string(s->buf, s->len, s->cs)); RET(res); set_ESP(ESP() + 4); }
B(stringbuf_str) { St *s = find_obj(ARG(1)); str_out(s, ARG(0)); }
B(stringstream_str) { St *s = find_obj(ARG(1)); str_out(s, ARG(0)); }
B(stringbuf_set) { St *s = find_obj(ARG(0)); set_content(s, tl_string_data(ARG(1)), tl_string_len(ARG(1))); }

/* streambuf virtuals (this = streambuf) */
static void sb_underflow(void) { St *s = find_obj(ARG(0)); int c = s ? peekc(s) : -1; RET((uint32_t)c); }
static void sb_uflow(void) { St *s = find_obj(ARG(0)); int c = s ? getc_(s) : -1; RET((uint32_t)c); }
static void sb_overflow(void) { St *s = find_obj(ARG(0)); int32_t c = (int32_t)ARG(1); if (s && c >= 0) { char ch = (char)c; put(s, &ch, 1); } RET((uint32_t)(c < 0 ? 0 : c)); }
static void sb_xsputn(void) { St *s = find_obj(ARG(0)); if (s) put(s, P(ARG(1)), ARG(2)); RET(ARG(2)); }
static void sb_xsgetn(void) { St *s = find_obj(ARG(0)); uint32_t n = 0; int c; while (s && n < ARG(2) && (c = getc_(s)) >= 0) MEM[ARG(1) + n++] = (uint8_t)c; RET(n); }
static void sb_pbackfail(void) { RET((uint32_t)-1); }
static void sb_sync(void) { St *s = find_obj(ARG(0)); if (s && s->f) fflush(s->f); RET(0); }
static void sb_nop(void) { RET(0); }

/* manipulators and a few more members */
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
B(os_setw) { St *s = from_sub(ARG(0)); wr32(s->ios + 8, ARG(1)); RET(ARG(0)); }
B(os_setfill) { St *s = from_sub(ARG(0)); MEM[s->ios + 116] = (uint8_t)ARG(1); MEM[s->ios + 117] = 1; RET(ARG(0)); }
B(os_manip) { uint32_t a = ARG(0); RET(bridge_call_game(ARG(1), 1, &a)); }        /* os << endl and friends */
B(st_iosmanip) { St *s = from_sub(ARG(0)); uint32_t a = s->ios, me = ARG(0); bridge_call_game(ARG(1), 1, &a); RET(me); }   /* << hex */
B(wiss_ctor_str) { St *s = construct(ARG(0), ISS, 4); set_content(s, tl_string_data(ARG(1)), tl_string_len(ARG(1))); }
B(ofs_is_open) { St *s = find_obj(ARG(0)); RET(s && s->f ? 1 : 0); }
static const struct { const char *name; BridgeFn fn; } TS[] = {
  {"__ZNSolsEi", os_int}, {"__ZNSolsEl", os_long}, {"__ZNSolsEm", os_ulong}, {"__ZNSolsEx", os_ll}, {"__ZNSolsEd", os_double},
  {"__ZNSolsEb", os_bool}, {"__ZNSolsEPKv", os_ptr}, {"__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKc", os_cstr},
  {"__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_c", os_char},
  {"__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKh", os_cstr}, {"__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKa", os_cstr},
  {"__ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_h", os_char}, {"__ZNSolsEj", os_ulong}, {"__ZNSolsEf", os_float},
  {"__ZNSolsEs", os_int}, {"__ZNSolsEt", os_ulong}, {"__ZNSolsEy", os_ull},
  {"__ZStlsIcSt11char_traitsIcESaIcEERSt13basic_ostreamIT_T0_ES7_RKSbIS4_S5_T1_E", os_string},
  {"__ZNSo5writeEPKci", os_write}, {"__ZNSo5flushEv", os_flush}, {"__ZSt4endlIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_", os_endl},
  {"__ZNSolsEPSt15basic_streambufIcSt11char_traitsIcEE", os_streambuf}, {"__ZNSo5tellpEv", os_tellp},
  {"__ZNSo5seekpExSt12_Ios_Seekdir", os_seekp_off}, {"__ZNSo5seekpESt4fposI11__mbstate_tE", os_seekp_pos},
  {"__ZNSt13basic_ostreamIwSt11char_traitsIwEElsEi", wos_int}, {"__ZNSt13basic_ostreamIwSt11char_traitsIwEElsEm", wos_ulong},
  {"__ZNSt13basic_ostreamIwSt11char_traitsIwEElsEx", wos_ll}, {"__ZNSt13basic_ostreamIwSt11char_traitsIwEElsEd", wos_double},
  {"__ZNSirsERi", is_int}, {"__ZNSirsERl", is_int}, {"__ZNSirsERj", is_uint}, {"__ZNSirsERm", is_uint}, {"__ZNSirsERf", is_float},
  {"__ZStrsISt11char_traitsIcEERSt13basic_istreamIcT_ES5_Rh", is_uchar}, {"__ZNSi4readEPci", is_read},
  {"__ZNSi7getlineEPcic", is_getline},
  {"__ZStrsIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_E", is_string},
  {"__ZSt7getlineIcSt11char_traitsIcESaIcEERSt13basic_istreamIT_T0_ES7_RSbIS4_S5_T1_ES4_", is_getline_str}, {"__ZNSi5tellgEv", is_tellg}, {"__ZNSi5seekgESt4fposI11__mbstate_tE", is_seekg_pos},
  {"__ZNSi5seekgExSt12_Ios_Seekdir", is_seekg_off},
  {"__ZNSt9basic_iosIcSt11char_traitsIcEE5clearESt12_Ios_Iostate", ios_clear}, {"__ZNKSt9basic_iosIcSt11char_traitsIcEE3eofEv", ios_eof},
  {"__ZNKSt9basic_iosIcSt11char_traitsIcEE4failEv", ios_fail}, {"__ZNKSt9basic_iosIcSt11char_traitsIcEE5widenEc", ios_widen},
  {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEEC1Ev", ifs_ctor}, {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode", ifs_ctor_open},
  {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEEC1Ev", ofs_ctor}, {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode", ofs_ctor_open},
  {"__ZNSt13basic_fstreamIcSt11char_traitsIcEEC1EPKcSt13_Ios_Openmode", fs_ctor_open},
  {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode", fstream_open},
  {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEE4openEPKcSt13_Ios_Openmode", fstream_open},
  {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEE5closeEv", fstream_close}, {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEE5closeEv", fstream_close},
  {"__ZNKSt13basic_filebufIcSt11char_traitsIcEE7is_openEv", filebuf_is_open},
  {"__ZNSt14basic_ifstreamIcSt11char_traitsIcEED1Ev", stream_dtor}, {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEED1Ev", stream_dtor},
  {"__ZNSt13basic_fstreamIcSt11char_traitsIcEED1Ev", stream_dtor},
  {"__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEEC1ERKSsSt13_Ios_Openmode", iss_ctor_str},
  {"__ZNSt19basic_istringstreamIcSt11char_traitsIcESaIcEED1Ev", stream_dtor},
  {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode", oss_ctor},
  {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEED1Ev", stream_dtor},
  {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEEC1ESt13_Ios_Openmode", ss_ctor},
  {"__ZNSt18basic_stringstreamIcSt11char_traitsIcESaIcEED1Ev", stream_dtor},
  {"__ZNSt18basic_stringstreamIwSt11char_traitsIwESaIwEEC1ESt13_Ios_Openmode", wss_ctor},
  {"__ZNSt18basic_stringstreamIwSt11char_traitsIwESaIwEED1Ev", stream_dtor},
  {"__ZNKSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strEv", stringbuf_str},
  {"__ZNKSt15basic_stringbufIwSt11char_traitsIwESaIwEE3strEv", stringbuf_str},
  {"__ZNSt15basic_stringbufIcSt11char_traitsIcESaIcEE3strERKSs", stringbuf_set},
  {"__ZNSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE3strERKSs", stringbuf_set},
  {"__ZNKSt18basic_stringstreamIcSt11char_traitsIcESaIcEE3strEv", stringstream_str},
  {"__ZNKSt19basic_ostringstreamIcSt11char_traitsIcESaIcEE3strEv", stringbuf_str},
  {"__ZStlsIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_St5_Setw", os_setw},
  {"__ZStlsIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_St8_SetfillIS3_E", os_setfill},
  {"__ZNSolsEPFRSoS_E", os_manip}, {"__ZNSolsEPFRSt8ios_baseS0_E", st_iosmanip}, {"__ZNSirsEPFRSt8ios_baseS0_E", st_iosmanip},
  {"__ZNSt13basic_istreamIwSt11char_traitsIwEErsERj", is_uint}, {"__ZNSt13basic_istreamIwSt11char_traitsIwEErsEPFRSt8ios_baseS4_E", st_iosmanip},
  {"__ZNSt19basic_istringstreamIwSt11char_traitsIwESaIwEEC1ERKSbIwS1_S2_ESt13_Ios_Openmode", wiss_ctor_str},
  {"__ZNSt19basic_istringstreamIwSt11char_traitsIwESaIwEED1Ev", stream_dtor},
  {"__ZNSt14basic_ofstreamIcSt11char_traitsIcEE7is_openEv", ofs_is_open},
};
BridgeFn bridge_lookup_streams(const char *name) {
  for (size_t i = 0; i < sizeof TS / sizeof TS[0]; i++) if (!strcmp(TS[i].name, name)) return TS[i].fn;
  return NULL;
}
void bridge_init_streams(void) {
  for (size_t i = 0; i < tl_nimports; i++) {
    const char *n = tl_imports[i].name; uint32_t a = tl_import_addr(i);
    if (!strcmp(n, "__ZNSt8ios_base5fixedE")) wr32(a, 4);
    if (!strcmp(n, "__ZSt4cerr")) {   /* std::cerr: an ostream writing to stderr */
      St *s = construct(a, OFS, 1); s->f = stderr;
    }
  }
}
