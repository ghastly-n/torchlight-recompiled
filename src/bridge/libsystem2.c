#define _GNU_SOURCE
/* Bridge, part 2: more libSystem functions (needed once Ogre is linked in). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <fnmatch.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/stat.h>
#include "imports.h"
#include "rt_bridge.h"

void rt_call(uint32_t t);
#define B(name) static void name(void)

/* call a game function (cdecl) from the bridge: used for qsort/bsearch comparators */
static uint32_t call_game(uint32_t fn, int nargs, const uint32_t *args) {
  uint32_t save = ESP(), sp = save - 64 - 4 * nargs;            /* stay clear of the caller's frame */
  for (int i = 0; i < nargs; i++) wr32(sp + 4 + 4 * i, args[i]);
  wr32(sp, 0xfeedf00d); set_ESP(sp);
  uint32_t ebx, esi, edi, ebp; memcpy(&ebx, CPU + 0xc, 4); memcpy(&ebp, CPU + 0x14, 4); memcpy(&esi, CPU + 0x18, 4); memcpy(&edi, CPU + 0x1c, 4);
  rt_call(fn);
  uint32_t r; memcpy(&r, CPU, 4);
  memcpy(CPU + 0xc, &ebx, 4); memcpy(CPU + 0x14, &ebp, 4); memcpy(CPU + 0x18, &esi, 4); memcpy(CPU + 0x1c, &edi, 4);
  set_ESP(save);
  return r;
}

uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args) { return call_game(fn, nargs, args); }
/* ---- strings and ctype ------------------------------------------------------------------- */
B(b_strcmp) { RET((uint32_t)strcmp(P(ARG(0)), P(ARG(1)))); }
B(b_strncmp) { RET((uint32_t)strncmp(P(ARG(0)), P(ARG(1)), ARG(2))); }
B(b_strcasecmp) { RET((uint32_t)strcasecmp(P(ARG(0)), P(ARG(1)))); }
B(b_strncasecmp) { RET((uint32_t)strncasecmp(P(ARG(0)), P(ARG(1)), ARG(2))); }
B(b_strcat) { strcat(P(ARG(0)), P(ARG(1))); RET(ARG(0)); }
B(b_strchr) { char *r = strchr(P(ARG(0)), (int)ARG(1)); RET(r ? (uint32_t)(r - (char *)MEM) : 0); }
B(b_strrchr) { char *r = strrchr(P(ARG(0)), (int)ARG(1)); RET(r ? (uint32_t)(r - (char *)MEM) : 0); }
B(b_strstr) { char *r = strstr(P(ARG(0)), P(ARG(1))); RET(r ? (uint32_t)(r - (char *)MEM) : 0); }
B(b_memchr) { void *r = memchr(P(ARG(0)), (int)ARG(1), ARG(2)); RET(r ? (uint32_t)((char *)r - (char *)MEM) : 0); }
B(b_strcspn) { RET((uint32_t)strcspn(P(ARG(0)), P(ARG(1)))); }
B(b_strdup) { uint32_t n = (uint32_t)strlen(P(ARG(0))) + 1, p = g_malloc(n); memcpy(P(p), P(ARG(0)), n); RET(p); }
static uint32_t tok_next;
B(b_strtok) {
  uint32_t s = ARG(0) ? ARG(0) : tok_next; const char *d = P(ARG(1));
  if (!s) { RET(0); return; }
  s += (uint32_t)strspn(P(s), d);
  if (!*P(s)) { tok_next = 0; RET(0); return; }
  uint32_t e = s + (uint32_t)strcspn(P(s), d);
  if (*P(e)) { *P(e) = 0; tok_next = e + 1; } else tok_next = 0;
  RET(s);
}
B(b_strtod) { char *e; double v = strtod(P(ARG(0)), &e); if (ARG(1)) wr32(ARG(1), (uint32_t)(e - (char *)MEM)); RETF(v); }
B(b_strtol) { char *e; long v = strtol(P(ARG(0)), &e, (int)ARG(2)); if (ARG(1)) wr32(ARG(1), (uint32_t)(e - (char *)MEM)); RET((uint32_t)v); }
B(b_atol) { RET((uint32_t)atol(P(ARG(0)))); }
B(b_tolower) { RET((uint32_t)tolower((int)ARG(0))); }
B(b_isspace) { RET((uint32_t)!!isspace((int)ARG(0))); }
B(b_isupper) { RET((uint32_t)!!isupper((int)ARG(0))); }
B(b_swab) { swab(P(ARG(0)), P(ARG(1)), (ssize_t)ARG(2)); }

/* Mac ctype: _DefaultRuneLocale.__runetype[256] at +52, maplower at +1076, mapupper at +2100 */
static uint32_t rune_locale;
static uint32_t ctype_bits(int c) {
  uint32_t m = 0;
  if (isalpha(c)) m |= 0x100; if (iscntrl(c)) m |= 0x200; if (isdigit(c)) m |= 0x400 | 0x8000000;
  if (isgraph(c)) m |= 0x800; if (islower(c)) m |= 0x1000; if (ispunct(c)) m |= 0x2000;
  if (isspace(c)) m |= 0x4000; if (isupper(c)) m |= 0x8000; if (isxdigit(c)) m |= 0x10000;
  if (c == ' ' || c == '\t') m |= 0x20000; if (isprint(c)) m |= 0x40000;
  return m;
}
B(b_maskrune) { uint32_t c = ARG(0); RET(c < 256 ? rd32(rune_locale + 52 + 4 * c) & ARG(1) : 0); }
static uint32_t errno_cell;
B(b_error) { RET(errno_cell); }

/* ---- 64-bit arithmetic helpers from libgcc ------------------------------------------------ */
static uint64_t a64(int i) { return (uint64_t)ARG(i) | ((uint64_t)ARG(i + 1) << 32); }
B(b_divdi3) { int64_t b = (int64_t)a64(2); RET64(b ? (uint64_t)((int64_t)a64(0) / b) : 0); }
B(b_udivdi3) { uint64_t b = a64(2); RET64(b ? a64(0) / b : 0); }

/* ---- math ------------------------------------------------------------------------------- */
B(b_acos) { RETF(acos(ARGD(0))); } B(b_asinf) { RETF(asinf(ARGF(0))); } B(b_atanf) { RETF(atanf(ARGF(0))); }
B(b_exp) { RETF(exp(ARGD(0))); } B(b_expf) { RETF(expf(ARGF(0))); } B(b_fmod) { RETF(fmod(ARGD(0), ARGD(2))); }
B(b_logf) { RETF(logf(ARGF(0))); } B(b_pow) { RETF(pow(ARGD(0), ARGD(2))); } B(b_tan) { RETF(tan(ARGD(0))); }
B(b_tanf) { RETF(tanf(ARGF(0))); } B(b_ldexp) { RETF(ldexp(ARGD(0), (int)ARG(2))); }
B(b_frexp) { int e; double m = frexp(ARGD(0), &e); wr32(ARG(2), (uint32_t)e); RETF(m); }
B(b_lrintf) { RET((uint32_t)lrintf(ARGF(0))); }
B(b_div) { int a = (int)ARG(0), b = (int)ARG(1); RET64((uint64_t)(uint32_t)(b ? a / b : 0) | ((uint64_t)(uint32_t)(b ? a % b : 0) << 32)); }

/* ---- sorting and searching (callbacks into game code) ---------------------------------- */
static uint32_t cmp_fn;
static uint8_t *sort_base_host; static uint32_t sort_base_game;
static int sort_cmp(const void *a, const void *b) {
  uint32_t args[2] = { (uint32_t)((const uint8_t *)a - MEM), (uint32_t)((const uint8_t *)b - MEM) };
  return (int)call_game(cmp_fn, 2, args);
}
B(b_qsort) { uint32_t save = cmp_fn; cmp_fn = ARG(3); qsort(P(ARG(0)), ARG(1), ARG(2), sort_cmp); cmp_fn = save; }
B(b_bsearch) { uint32_t save = cmp_fn; cmp_fn = ARG(4);
  void *r = bsearch(P(ARG(0)), P(ARG(1)), ARG(2), ARG(3), sort_cmp); cmp_fn = save;
  RET(r ? (uint32_t)((uint8_t *)r - MEM) : 0); }
B(b_lfind) { uint32_t key = ARG(0), base = ARG(1), n = rd32(ARG(2)), w = ARG(3), fn = ARG(4);
  for (uint32_t i = 0; i < n; i++) { uint32_t args[2] = {key, base + i * w}; if (call_game(fn, 2, args) == 0) { RET(base + i * w); return; } }
  RET(0); }

/* ---- time ------------------------------------------------------------------------------ */
B(b_clock) { RET((uint32_t)clock()); }
B(b_gettimeofday) { struct timeval tv; gettimeofday(&tv, NULL); if (ARG(0)) { wr32(ARG(0), (uint32_t)tv.tv_sec); wr32(ARG(0) + 4, (uint32_t)tv.tv_usec); } RET(0); }
B(b_getrusage) { memset(P(ARG(1)), 0, 72); RET(0); }
static uint32_t tm_buf;
static void put_tm(struct tm *t) {   /* i386 Mac struct tm: 9 ints, long tm_gmtoff, char *tm_zone */
  if (!tm_buf) tm_buf = g_malloc(48);
  int v[9] = {t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday, t->tm_isdst};
  for (int i = 0; i < 9; i++) wr32(tm_buf + 4 * i, (uint32_t)v[i]);
  wr32(tm_buf + 36, (uint32_t)t->tm_gmtoff); wr32(tm_buf + 40, 0);
  RET(tm_buf);
}
B(b_gmtime) { time_t t = (time_t)(int32_t)rd32(ARG(0)); put_tm(gmtime(&t)); }
B(b_localtime) { time_t t = (time_t)(int32_t)rd32(ARG(0)); put_tm(localtime(&t)); }
B(b_mktime) { struct tm t = {0}; uint32_t a = ARG(0);
  t.tm_sec = (int)rd32(a); t.tm_min = (int)rd32(a + 4); t.tm_hour = (int)rd32(a + 8); t.tm_mday = (int)rd32(a + 12);
  t.tm_mon = (int)rd32(a + 16); t.tm_year = (int)rd32(a + 20); t.tm_isdst = (int)rd32(a + 32); RET((uint32_t)mktime(&t)); }

/* ---- process / threads (single-threaded for now) --------------------------------------- */
B(b_getenv) { RET(0); }
B(b_getpagesize) { RET(4096); }
B(b_sysconf) { RET(ARG(0) == 29 ? 4096 : (uint32_t)-1); }
B(b_signal) { RET(0); }
B(b_sched_yield) { RET(0); }
B(b_pthread_self) { RET(1); }
static uint32_t tls[256]; static uint8_t tls_used[256];
B(b_key_create) { for (uint32_t k = 1; k < 256; k++) if (!tls_used[k]) { tls_used[k] = 1; tls[k] = 0; wr32(ARG(0), k); RET(0); return; } RET(11); }
B(b_key_delete) { if (ARG(0) < 256) tls_used[ARG(0)] = 0; RET(0); }
B(b_getspecific) { RET(ARG(0) < 256 ? tls[ARG(0)] : 0); }
B(b_setspecific) { if (ARG(0) < 256) tls[ARG(0)] = ARG(1); RET(0); }
B(b_setjmp) { RET(0); }
B(b_longjmp) { fprintf(stderr, "[tl] longjmp called (not supported yet)\n"); tl_report(); exit(9); }
/* mmap: (addr, len, prot, flags, fd, off64). File mappings are copied in with pread (read-only use is all
   the game does: zziplib maps pieces of Pak.zip). Blocks come from the game heap so pointers stay 32-bit. */
static uint32_t mm_p[256], mm_raw[256];
B(b_mmap) {
  uint32_t n = ARG(1), fl = ARG(3); int fd = (int)ARG(4); int64_t off = (int64_t)a64(5);
  uint32_t raw = g_malloc(n + 4096), p = (raw + 4095) & ~4095u;
  memset(P(p), 0, n);
  if (!(fl & 0x1000) && fd >= 0) {
    ssize_t got = pread(fd, P(p), n, (off_t)off);
    if (got < 0) { g_free(raw); RET(0xffffffffu); return; }
  }
  for (int i = 0; i < 256; i++) if (!mm_p[i]) { mm_p[i] = p; mm_raw[i] = raw; break; }
  RET(p);
}
B(b_munmap) { for (int i = 0; i < 256; i++) if (mm_p[i] == ARG(0)) { g_free(mm_raw[i]); mm_p[i] = 0; break; } RET(0); }

/* ---- stdio and files -------------------------------------------------------------------- */
extern FILE *bridge_host_file(uint32_t a);
extern uint32_t bridge_file_new(FILE *f);
extern int bridge_fmt(char *out, size_t cap, uint32_t fmtaddr, uint32_t *argp);
extern const char *bridge_hostpath(uint32_t a, char *buf, size_t n);
B(b_printf) { char buf[16384]; uint32_t ap = ESP() + 8; int n = bridge_fmt(buf, sizeof buf, ARG(0), &ap); fputs(buf, stdout); RET((uint32_t)n); }
B(b_sprintf) { char buf[16384]; uint32_t ap = ESP() + 12; int n = bridge_fmt(buf, sizeof buf, ARG(1), &ap); memcpy(P(ARG(0)), buf, (size_t)n + 1); RET((uint32_t)n); }
B(b_vsprintf) { char buf[16384]; uint32_t ap = ARG(2); int n = bridge_fmt(buf, sizeof buf, ARG(1), &ap); memcpy(P(ARG(0)), buf, (size_t)n + 1); RET((uint32_t)n); }
B(b_puts) { puts(P(ARG(0))); RET(1); }
B(b_putc) { FILE *f = bridge_host_file(ARG(1)); RET(f ? (uint32_t)fputc((int)ARG(0), f) : (uint32_t)-1); }
B(b_fputs) { FILE *f = bridge_host_file(ARG(1)); RET(f ? (uint32_t)fputs(P(ARG(0)), f) : (uint32_t)-1); }
B(b_fgetc) { FILE *f = bridge_host_file(ARG(0)); RET(f ? (uint32_t)fgetc(f) : (uint32_t)-1); }
B(b_fgets) { FILE *f = bridge_host_file(ARG(2)); RET(f && fgets(P(ARG(0)), (int)ARG(1), f) ? ARG(0) : 0); }
B(b_sscanf) { void *a[12]; for (int i = 0; i < 12; i++) a[i] = MEM + ARG(2 + i);
  RET((uint32_t)sscanf(P(ARG(0)), P(ARG(1)), a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11])); }
B(b_fscanf) { FILE *f = bridge_host_file(ARG(0)); void *a[12]; for (int i = 0; i < 12; i++) a[i] = MEM + ARG(2 + i);
  RET(f ? (uint32_t)fscanf(f, P(ARG(1)), a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]) : (uint32_t)-1); }
B(b_open) { char b[2048]; int fl = (int)ARG(1), hf = (fl & 3) | ((fl & 0x200) ? O_CREAT : 0) | ((fl & 0x400) ? O_TRUNC : 0) | ((fl & 8) ? O_APPEND : 0);
  RET((uint32_t)open(bridge_hostpath(ARG(0), b, sizeof b), hf, 0644)); }
B(b_close) { RET((uint32_t)close((int)ARG(0))); }
B(b_read) { RET((uint32_t)read((int)ARG(0), P(ARG(1)), ARG(2))); }
B(b_write) { RET((uint32_t)write((int)ARG(0), P(ARG(1)), ARG(2))); }
B(b_lseek) { /* off_t is 64-bit: (fd, lo, hi, whence) */ off_t r = lseek((int)ARG(0), (off_t)(int64_t)a64(1), (int)ARG(3)); RET64((uint64_t)r); }
B(b_fstat) { struct stat st; int r = fstat((int)ARG(0), &st);
  if (r == 0) { uint32_t a = ARG(1); memset(P(a), 0, 96); uint16_t m = (uint16_t)st.st_mode; memcpy(P(a + 8), &m, 2);
    uint64_t sz = (uint64_t)st.st_size; memcpy(P(a + 48), &sz, 8); }
  RET((uint32_t)r); }
/* directories: i386 Mac struct dirent { u32 d_ino; u16 d_reclen; u8 d_type; u8 d_namlen; char d_name[256]; } */
static DIR *dirs[64]; static uint32_t dirent_buf;
B(b_opendir) { char b[2048]; DIR *d = opendir(bridge_hostpath(ARG(0), b, sizeof b));
  if (!d) { RET(0); return; } for (int i = 1; i < 64; i++) if (!dirs[i]) { dirs[i] = d; RET(0xD1000000u + i); return; } closedir(d); RET(0); }
B(b_readdir) { uint32_t h = ARG(0) - 0xD1000000u; if (h >= 64 || !dirs[h]) { RET(0); return; }
  struct dirent *e = readdir(dirs[h]); if (!e) { RET(0); return; }
  if (!dirent_buf) dirent_buf = g_malloc(264);
  memset(P(dirent_buf), 0, 264); wr32(dirent_buf, (uint32_t)e->d_ino); MEM[dirent_buf + 6] = e->d_type;
  size_t n = strlen(e->d_name); MEM[dirent_buf + 7] = (uint8_t)n; memcpy(P(dirent_buf + 8), e->d_name, n + 1);
  uint16_t rl = 264; memcpy(P(dirent_buf + 4), &rl, 2); RET(dirent_buf); }
B(b_closedir) { uint32_t h = ARG(0) - 0xD1000000u; if (h < 64 && dirs[h]) { closedir(dirs[h]); dirs[h] = NULL; } RET(0); }
B(b_fnmatch) { RET((uint32_t)fnmatch(P(ARG(0)), P(ARG(1)), (int)ARG(2))); }


/* ---- zlib for the image codecs (32-bit z_stream in game memory <-> the host's zlib) ---------- */
#include <zlib.h>
typedef struct { uint32_t g; z_stream z; } ZS; static ZS zs[256];
static ZS *zs_find(uint32_t g, int make) {
  for (int i = 0; i < 256; i++) if (zs[i].g == g) { if (make) { inflateEnd(&zs[i].z); memset(&zs[i].z, 0, sizeof zs[i].z); } return &zs[i]; }
  if (make) for (int i = 0; i < 256; i++) if (!zs[i].g) { memset(&zs[i], 0, sizeof zs[i]); zs[i].g = g; return &zs[i]; } return NULL; }
/* game layout: next_in 0, avail_in 4, total_in 8, next_out 12, avail_out 16, total_out 20, msg 24, state 28,
   zalloc 32, zfree 36, opaque 40, data_type 44, adler 48, reserved 52 */
static void zs_in(ZS *s) { uint32_t g = s->g;
  s->z.next_in = rd32(g) ? (Bytef *)P(rd32(g)) : Z_NULL; s->z.avail_in = rd32(g + 4);
  s->z.next_out = rd32(g + 12) ? (Bytef *)P(rd32(g + 12)) : Z_NULL; s->z.avail_out = rd32(g + 16); }
static void zs_out(ZS *s) { uint32_t g = s->g;
  if (s->z.next_in) wr32(g, (uint32_t)((uint8_t *)s->z.next_in - MEM)); wr32(g + 4, s->z.avail_in); wr32(g + 8, (uint32_t)s->z.total_in);
  if (s->z.next_out) wr32(g + 12, (uint32_t)((uint8_t *)s->z.next_out - MEM)); wr32(g + 16, s->z.avail_out); wr32(g + 20, (uint32_t)s->z.total_out);
  wr32(g + 24, 0); wr32(g + 28, 0x5A535431); wr32(g + 44, (uint32_t)s->z.data_type); wr32(g + 48, (uint32_t)s->z.adler); }
B(b_inflateInit_) { ZS *s = zs_find(ARG(0), 1); if (!s) { RET((uint32_t)Z_MEM_ERROR); return; }
  zs_in(s); int r = inflateInit(&s->z); zs_out(s); RET((uint32_t)r); }
B(b_inflateInit2_) { ZS *s = zs_find(ARG(0), 1); if (!s) { RET((uint32_t)Z_MEM_ERROR); return; }
  zs_in(s); int r = inflateInit2(&s->z, (int)ARG(1)); zs_out(s); RET((uint32_t)r); }
B(b_inflate) { ZS *s = zs_find(ARG(0), 0); if (!s) { RET((uint32_t)Z_STREAM_ERROR); return; }
  zs_in(s); int r = inflate(&s->z, (int)ARG(1)); zs_out(s); RET((uint32_t)r); }
B(b_inflateReset) { ZS *s = zs_find(ARG(0), 0); if (!s) { RET((uint32_t)Z_STREAM_ERROR); return; } int r = inflateReset(&s->z); zs_out(s); RET((uint32_t)r); }
B(b_inflateEnd) { ZS *s = zs_find(ARG(0), 0); if (!s) { RET((uint32_t)Z_STREAM_ERROR); return; } int r = inflateEnd(&s->z); s->g = 0; RET((uint32_t)r); }
/* the copy of zlib built into Ogre (the archive and PNG images go through it): the same, by the host's zlib */
static void fin(void) { set_ESP(ESP() + 4); }
void f_2030dc5f(void) { b_inflateInit_(); fin(); } void f_2030dabc(void) { b_inflateInit2_(); fin(); } void f_2030b488(void) { b_inflateReset(); fin(); }
void f_2030b6a5(void) { b_inflate(); fin(); } void f_2030d73d(void) { b_inflateEnd(); fin(); }
void f_2030dc88(void) { ZS *s = zs_find(ARG(0), 0); if (!s) RET((uint32_t)Z_STREAM_ERROR); else { zs_in(s); int r = inflateSync(&s->z); zs_out(s); RET((uint32_t)r); } fin(); }
B(b_crc32) { RET((uint32_t)crc32(ARG(0), ARG(1) ? (const Bytef *)P(ARG(1)) : Z_NULL, ARG(2))); }
B(b_rewind) { extern FILE *bridge_host_file(uint32_t); FILE *f = bridge_host_file(ARG(0)); if (f) rewind(f); }

static const struct { const char *name; BridgeFn fn; } T2[] = {
  {"_inflateInit_", b_inflateInit_}, {"_inflateInit2_", b_inflateInit2_}, {"_inflate", b_inflate}, {"_inflateReset", b_inflateReset},
  {"_inflateEnd", b_inflateEnd}, {"_crc32", b_crc32}, {"_rewind", b_rewind},
  {"_strcmp", b_strcmp}, {"_strncmp", b_strncmp}, {"_strcasecmp", b_strcasecmp}, {"_strncasecmp", b_strncasecmp},
  {"_strcat", b_strcat}, {"_strchr", b_strchr}, {"_strrchr", b_strrchr}, {"_strstr", b_strstr}, {"_memchr", b_memchr},
  {"_strcspn", b_strcspn}, {"_strdup", b_strdup}, {"_strtok", b_strtok}, {"_strtod", b_strtod}, {"_strtol", b_strtol},
  {"_atol", b_atol}, {"_tolower", b_tolower}, {"_isspace", b_isspace}, {"_isupper", b_isupper}, {"_swab", b_swab},
  {"___maskrune", b_maskrune}, {"___error", b_error}, {"___divdi3", b_divdi3}, {"___udivdi3", b_udivdi3},
  {"_acos", b_acos}, {"_asinf", b_asinf}, {"_atanf", b_atanf}, {"_exp", b_exp}, {"_expf", b_expf}, {"_fmod", b_fmod},
  {"_logf", b_logf}, {"_pow", b_pow}, {"_tan", b_tan}, {"_tanf", b_tanf}, {"_ldexp", b_ldexp}, {"_frexp", b_frexp},
  {"_lrintf", b_lrintf}, {"_div", b_div}, {"_qsort", b_qsort}, {"_bsearch", b_bsearch}, {"_lfind", b_lfind},
  {"_clock", b_clock}, {"_gettimeofday", b_gettimeofday}, {"_getrusage", b_getrusage}, {"_gmtime", b_gmtime},
  {"_localtime", b_localtime}, {"_mktime", b_mktime}, {"_getenv", b_getenv}, {"_getpagesize", b_getpagesize},
  {"_sysconf", b_sysconf}, {"_signal", b_signal}, {"_sched_yield", b_sched_yield}, {"_pthread_self", b_pthread_self},
  {"_pthread_key_create", b_key_create}, {"_pthread_key_delete", b_key_delete}, {"_pthread_getspecific", b_getspecific},
  {"_pthread_setspecific", b_setspecific}, {"_setjmp", b_setjmp}, {"_longjmp", b_longjmp}, {"_mmap", b_mmap}, {"_munmap", b_munmap},
  {"_printf", b_printf}, {"_sprintf", b_sprintf}, {"_vsprintf", b_vsprintf}, {"_puts", b_puts}, {"_putc", b_putc},
  {"_fputc", b_putc}, {"_fputs", b_fputs}, {"_fgetc", b_fgetc}, {"_fgets", b_fgets}, {"_sscanf", b_sscanf}, {"_fscanf", b_fscanf},
  {"_open", b_open}, {"_close", b_close}, {"_read", b_read}, {"_write", b_write}, {"_lseek", b_lseek}, {"_fstat", b_fstat},
  {"_opendir", b_opendir}, {"_readdir", b_readdir}, {"_closedir", b_closedir}, {"_fnmatch", b_fnmatch},
};
BridgeFn bridge_lookup2(const char *name) {
  for (size_t i = 0; i < sizeof T2 / sizeof T2[0]; i++) if (!strcmp(T2[i].name, name)) return T2[i].fn;
  return NULL;
}
void bridge_init_data2(void) {
  errno_cell = g_malloc(4); wr32(errno_cell, 0);
  for (size_t i = 0; i < tl_nimports; i++) {
    const char *n = tl_imports[i].name;
    if (!strcmp(n, "__DefaultRuneLocale")) {
      rune_locale = tl_import_addr(i);
      for (int c = 0; c < 256; c++) {
        wr32(rune_locale + 52 + 4 * c, ctype_bits(c));
        wr32(rune_locale + 1076 + 4 * c, (uint32_t)tolower(c)); wr32(rune_locale + 2100 + 4 * c, (uint32_t)toupper(c));
      }
    }
    if (!strcmp(n, "___sF")) {   /* stdin, stdout, stderr are __sF[0..2], 88 bytes each */
      extern void bridge_alias_file(uint32_t addr, FILE *f);
      uint32_t a = tl_import_addr(i);
      bridge_alias_file(a, stdin); bridge_alias_file(a + 88, stdout); bridge_alias_file(a + 176, stderr);
    }
  }
}
