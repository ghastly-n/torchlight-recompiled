#include <spawn.h>
/* Bridge: libSystem / libgcc / libz functions the game imports, implemented on the host.
   Every pointer the game passes is a 32-bit address into MEM; P(a) turns it into a host pointer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <zlib.h>
#include "imports.h"
#include "rt_bridge.h"

#define B(name) static void name(void)

/* ---- emulated FILE handles: a small block in game memory per open file --------------------- */
#define MAXF 256
static FILE *files[MAXF]; static uint32_t fileaddr[MAXF];
static uint32_t file_new(FILE *f) {
  for (int i = 0; i < MAXF; i++) if (!files[i]) { files[i] = f; if (!fileaddr[i]) fileaddr[i] = g_malloc(96); return fileaddr[i]; }
  return 0;
}
static FILE *host_file(uint32_t a) { for (int i = 0; i < MAXF; i++) if (files[i] && fileaddr[i] == a) return files[i]; return NULL; }
static void file_close(uint32_t a) { for (int i = 0; i < MAXF; i++) if (fileaddr[i] == a) files[i] = NULL; }
static uint32_t g_stdin, g_stdout, g_stderr;
FILE *bridge_host_file(uint32_t a) { return host_file(a); }
uint32_t bridge_file_new(FILE *f) { return file_new(f); }
void bridge_alias_file(uint32_t addr, FILE *f) { for (int i = 0; i < MAXF; i++) if (!files[i]) { files[i] = f; fileaddr[i] = addr; return; } }

/* macOS file systems ignore case and the game relies on it: resolve each path component
   case-insensitively against what exists (a no-op on the Mac itself). */
#include <dirent.h>
#include <strings.h>
/* Outside macOS the game is shown a Mac-style home folder (TL_GAME_HOME, e.g. /Users/name), because it
   takes the home folder's path apart assuming that shape (mods fail to load otherwise). Paths under it
   are files under the real folder, TL_HOME. Without TL_GAME_HOME nothing is mapped (the Mac build). */
static void map_prefix(char *p, const char *from, const char *to) {
  size_t n = strlen(from);
  if (!n || strncasecmp(p, from, n) || (p[n] && p[n] != '/')) return;   /* the game lower-cases paths at times */
  char b[2048]; snprintf(b, sizeof b, "%s%s", to, p + n); strcpy(p, b);
}
/* TL_APPSUPPORT, if set, is where the game's "Library/Application Support" really is (on Linux the
   XDG data folder, so saves end up in ~/.local/share/runic games/torchlight) */
static int map_prefix2(char *p, const char *from, const char *to) {
  char before[2048]; snprintf(before, sizeof before, "%s", p); map_prefix(p, from, to); return strcmp(before, p) != 0;
}
void tl_host_path(char *p) {
  const char *g = getenv("TL_GAME_HOME"), *h = getenv("TL_HOME"), *as = getenv("TL_APPSUPPORT");
  if (!g || !h) return;
  if (as) { char v[1024]; snprintf(v, sizeof v, "%s/Library/Application Support", g); if (map_prefix2(p, v, as)) return; }
  map_prefix(p, g, h);
}
void tl_game_path(char *p) {
  const char *g = getenv("TL_GAME_HOME"), *h = getenv("TL_HOME"), *as = getenv("TL_APPSUPPORT");
  if (!g || !h) return;
  /* TL_HOME is normally inside TL_APPSUPPORT (~/.local/share/torchlight-recompiled/home), so it must be tried
     first: otherwise a folder under it is taken for one under Application Support, and the game creates its
     save folder in the wrong place on a first run */
  if (map_prefix2(p, h, g)) return;
  if (as) { char v[1024]; snprintf(v, sizeof v, "%s/Library/Application Support", g); map_prefix(p, as, v); }
}
/* Finds a name in a folder whatever its case. The game asks about thousands of files that don't exist, each of which
   means reading the whole folder: remember the listings, as long as the folder hasn't changed since. */
typedef struct { char *dir, *names; size_t len; struct timespec mt; ino_t ino; unsigned used; } Listing;
static void match_in(const char *dir, char *comp, size_t n) {
  static Listing L[64]; static unsigned tick; struct stat st; if (stat(dir, &st)) return;
#ifdef __APPLE__
  struct timespec mt = st.st_mtimespec;
#else
  struct timespec mt = st.st_mtim;
#endif
  Listing *l = NULL, *old = &L[0];
  for (int i = 0; i < 64; i++) { if (L[i].dir && L[i].ino == st.st_ino && !strcmp(L[i].dir, dir)) { l = &L[i]; break; } if (L[i].used < old->used) old = &L[i]; }
  struct timespec now; clock_gettime(CLOCK_REALTIME, &now);
  if (!l || l->mt.tv_sec != mt.tv_sec || l->mt.tv_nsec != mt.tv_nsec || now.tv_sec - mt.tv_sec < 2) {   /* a folder changed just now may change again within the clock's grain */
    if (!l) l = old; DIR *d = opendir(dir); struct dirent *e; if (!d) return;
    free(l->dir); free(l->names); l->dir = strdup(dir); l->names = NULL; l->len = 0; size_t cap = 0;
    while ((e = readdir(d))) { size_t k = strlen(e->d_name) + 1; if (l->len + k > cap) l->names = realloc(l->names, cap = (cap + k) * 2); memcpy(l->names + l->len, e->d_name, k); l->len += k; }
    closedir(d); l->mt = mt; l->ino = st.st_ino;
  }
  l->used = ++tick;
  for (size_t i = 0; i < l->len; i += strlen(l->names + i) + 1) if (!strcasecmp(l->names + i, comp)) { snprintf(comp, n, "%s", l->names + i); return; }
}
/* game path -> host path: the home folder mapped, and each component matched without regard to case
   when the exact spelling is missing (macOS file systems ignore case; the game is not consistent) */
void tl_ci_fix(char *path) {
  extern void tl_note_file(const char *); tl_note_file(path);
  tl_host_path(path);
  char out[2048] = "", comp[512]; const char *p = path; size_t o = 0;
  if (*p == '/') { out[o++] = '/'; p++; }
  while (*p) {
    size_t k = 0; while (*p && *p != '/' && k < sizeof comp - 1) comp[k++] = *p++; comp[k] = 0;
    char trial[2048]; snprintf(trial, sizeof trial, "%.*s%s", (int)o, out, comp);
    struct stat st;
    if (stat(trial, &st) != 0) {
      match_in(o ? out : ".", comp, sizeof comp);
    }
    o += (size_t)snprintf(out + o, sizeof out - o, "%s", comp);
    if (*p == '/') { if (o + 1 < sizeof out) out[o++] = '/'; out[o] = 0; p++; }
  }
  out[o] = 0; strcpy(path, out);
}
/* game paths are Mac paths relative to the app; TL_ROOT points at the app's Resources if set */
static const char *hostpath(uint32_t a, char *buf, size_t n) {
  const char *p = P(a), *root = getenv("TL_ROOT");
  if (root && p[0] != '/') snprintf(buf, n, "%s/%s", root, p); else snprintf(buf, n, "%s", p);
  for (char *c = buf; *c; c++) if (*c == '\\') *c = '/';
  tl_ci_fix(buf);
  return buf;
}

/* ---- printf core reading arguments from the emulated stack -------------------------------- */
static int gfmt(char *out, size_t cap, const char *fmt, int wide_fmt, uint32_t fmtaddr, uint32_t *argp) {
  size_t o = 0; char spec[64]; char tmp[4096];
  #define FCH(i) (wide_fmt ? (char)rd32(fmtaddr + 4 * (i)) : fmt[i])
  for (size_t i = 0; FCH(i); i++) {
    char c = FCH(i);
    if (c != '%') { if (o + 1 < cap) out[o++] = c; continue; }
    size_t s = 0; spec[s++] = '%'; i++;
    while (strchr("-+ #0", FCH(i))) spec[s++] = FCH(i++);
    while (isdigit((unsigned char)FCH(i)) || FCH(i) == '.' || FCH(i) == '*') {
      if (FCH(i) == '*') { s += sprintf(spec + s, "%d", (int)rd32(*argp)); *argp += 4; i++; }
      else spec[s++] = FCH(i++);
    }
    int l = 0, h = 0, L = 0;
    while (strchr("lhLqjzt", FCH(i))) { char m = FCH(i++); if (m == 'l') l++; else if (m == 'h') h++; else if (m == 'L') L = 1; else if (m == 'q') l = 2; }
    char conv = FCH(i); int n = 0;
    switch (conv) {
      case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
        if (l >= 2) { uint64_t v = (uint64_t)rd32(*argp) | ((uint64_t)rd32(*argp + 4) << 32); *argp += 8;
          spec[s++] = 'l'; spec[s++] = 'l'; spec[s++] = conv; spec[s] = 0; n = snprintf(tmp, sizeof tmp, spec, v); }
        else { uint32_t v = rd32(*argp); *argp += 4; spec[s++] = conv; spec[s] = 0;
          n = (conv == 'd' || conv == 'i') ? snprintf(tmp, sizeof tmp, spec, (int)v) : snprintf(tmp, sizeof tmp, spec, v); }
        break;
      case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
        double v; memcpy(&v, MEM + *argp, 8); *argp += L ? 12 : 8;      /* long double is 12 bytes on i386 */
        spec[s++] = conv; spec[s] = 0; n = snprintf(tmp, sizeof tmp, spec, v); break; }
      case 'p': n = snprintf(tmp, sizeof tmp, "0x%x", rd32(*argp)); *argp += 4; break;
      case 's': case 'S': {
        uint32_t a = rd32(*argp); *argp += 4;
        int wide = conv == 'S' || l || (wide_fmt && conv == 's' && l);
        char sbuf[4096]; size_t k = 0;
        if (!a) strcpy(sbuf, "(null)");
        else if (wide) { for (; k < sizeof sbuf - 1 && rd32(a + 4 * k); k++) { uint32_t ch = rd32(a + 4 * k); sbuf[k] = ch < 128 ? (char)ch : '?'; } sbuf[k] = 0; }
        else snprintf(sbuf, sizeof sbuf, "%s", P(a));
        spec[s++] = 's'; spec[s] = 0; n = snprintf(tmp, sizeof tmp, spec, sbuf); break; }
      case '%': tmp[0] = '%'; n = 1; break;
      default: tmp[0] = '%'; tmp[1] = conv; n = 2;
    }
    for (int k = 0; k < n && k < (int)sizeof tmp; k++) if (o + 1 < cap) out[o++] = tmp[k];
  }
  out[o < cap ? o : cap - 1] = 0;
  return (int)o;
  #undef FCH
}

const char *bridge_hostpath(uint32_t a, char *buf, size_t n) { return hostpath(a, buf, n); }
int bridge_fmt(char *out, size_t cap, uint32_t fmtaddr, uint32_t *argp) { return gfmt(out, cap, P(fmtaddr), 0, fmtaddr, argp); }
/* ---- start-up and process ---------------------------------------------------------------- */
static uint32_t keymgr_vals[64];
B(b_keymgr_register) { RET(0); }
B(b_keymgr_get) { uint32_t k = ARG(0); RET(k < 64 ? keymgr_vals[k] : 0); }
B(b_keymgr_get2) { uint32_t k = ARG(0); if (ARG(1)) wr32(ARG(1), k < 64 ? keymgr_vals[k] : 0); RET(0); }
B(b_keymgr_set) { uint32_t k = ARG(0); if (k < 64) keymgr_vals[k] = ARG(1); RET(0); }
int tl_relaunch;   /* set by LSOpenApplication: the game restarts itself to apply new display settings */
B(b_exit) {
  fflush(NULL); fprintf(stderr, "[tl] game called exit(%d) from 0x%x\n", (int)ARG(0), rd32(ESP())); tl_report();
  if (tl_relaunch && !getenv("TL_NO_RELAUNCH")) {
    extern char **tl_argv; extern char tl_self[];
    fprintf(stderr, "[tl] restarting the game to apply the new settings\n\n"); fflush(NULL);
    unsetenv("TL_INPUT");   /* a test script runs once, not again in the restarted game */
    /* start a fresh process rather than exec-ing over this one: macOS keeps some per-process app state
       across exec (the restarted game logged "Task policy set failed") */
    extern char **environ; pid_t pid;
    int r = posix_spawn(&pid, tl_self, NULL, NULL, tl_argv, environ);
    if (r) fprintf(stderr, "[tl] could not restart (%s)\n", strerror(r));
  }
  exit((int)ARG(0));
}
void tl_backtrace(void) {   /* the game's call chain, from its frame pointers */
  uint32_t ebp; memcpy(&ebp, CPU + 0x14, 4);
  fprintf(stderr, "[tl] call chain: 0x%x", rd32(ESP()));
  for (int i = 0; i < 24 && ebp > 0x1000 && ebp < 0xF0000000u; i++) { fprintf(stderr, " 0x%x", rd32(ebp + 4)); uint32_t n = rd32(ebp); if (n <= ebp) break; ebp = n; }
  fprintf(stderr, "\n");
}
B(b_abort) { fprintf(stderr, "[tl] game called abort()\n"); tl_backtrace(); tl_report(); abort(); }
B(b_unwind_resume) { fprintf(stderr, "[tl] C++ exception thrown (_Unwind_Resume): not supported yet\n"); tl_report(); exit(7); }
B(b_system) { RET((uint32_t)-1); }
B(b_dlopen) { RET(0); }
B(b_dlsym) { RET(0); }
B(b_chdir) { char b[1024]; RET((uint32_t)chdir(hostpath(ARG(0), b, sizeof b))); }
B(b_time) { uint32_t t = (uint32_t)time(NULL); if (ARG(0)) wr32(ARG(0), t); RET(t); }
static uint32_t rnd_state = 1;
B(b_srand) { rnd_state = ARG(0); }
/* rand() as Mac OS X's libc does it (Park-Miller "minimal standard", RAND_MAX 0x7fffffff). The full range
   matters: Ogre and the particle systems compute rand() / RAND_MAX, so a 15-bit rand made every random
   spread ~0 and particle effects (portals, sparkles) collapsed into thin streaks. */
B(b_rand) {
  int32_t x = (int32_t)rnd_state; if (x == 0) x = 123459876;
  int32_t hi = x / 127773, lo = x % 127773; x = 16807 * lo - 2836 * hi; if (x < 0) x += 0x7fffffff;
  rnd_state = (uint32_t)x; RET((uint32_t)x % 0x80000000u);
}
B(b_atoi) { RET((uint32_t)atoi(P(ARG(0)))); }
static uint32_t strerr_buf;
B(b_strerror) { if (!strerr_buf) strerr_buf = g_malloc(256); snprintf(P(strerr_buf), 256, "%s", strerror((int)ARG(0))); RET(strerr_buf); }

/* ---- memory and strings --------------------------------------------------------------------- */
B(b_malloc) { RET(g_malloc(ARG(0))); }
B(b_calloc) { uint32_t n = ARG(0) * ARG(1), p = g_malloc(n); memset(P(p), 0, n); RET(p); }
B(b_free) { g_free(ARG(0)); }
B(b_realloc) {
  uint32_t old = ARG(0), n = ARG(1);
  if (!old) { RET(g_malloc(n)); return; }
  if (!n) { g_free(old); RET(0); return; }
  uint32_t p = g_malloc(n), os = g_size(old);
  memcpy(P(p), P(old), os < n ? os : n); g_free(old); RET(p);
}
B(b_memcpy) { memcpy(P(ARG(0)), P(ARG(1)), ARG(2)); RET(ARG(0)); }
B(b_memmove) { memmove(P(ARG(0)), P(ARG(1)), ARG(2)); RET(ARG(0)); }
B(b_memset) { memset(P(ARG(0)), (int)ARG(1), ARG(2)); RET(ARG(0)); }
B(b_memcmp) { RET((uint32_t)memcmp(P(ARG(0)), P(ARG(1)), ARG(2))); }
B(b_strlen) { RET((uint32_t)strlen(P(ARG(0)))); }
B(b_strcpy) { strcpy(P(ARG(0)), P(ARG(1))); RET(ARG(0)); }
B(b_strncpy) { strncpy(P(ARG(0)), P(ARG(1)), ARG(2)); RET(ARG(0)); }
B(b_toupper) { RET((uint32_t)toupper((int)ARG(0))); }
B(b_towlower) { RET((uint32_t)towlower((wint_t)ARG(0))); }
B(b_towupper) { RET((uint32_t)towupper((wint_t)ARG(0))); }
B(b_wcslen) { uint32_t a = ARG(0), n = 0; while (rd32(a + 4 * n)) n++; RET(n); }
static void wide_in(uint32_t a, wchar_t *buf, size_t cap) { size_t k = 0; for (; k + 1 < cap && rd32(a + 4 * k); k++) buf[k] = (wchar_t)rd32(a + 4 * k); buf[k] = 0; }
B(b_wcstod) { wchar_t b[512]; wchar_t *e; wide_in(ARG(0), b, 512); double v = wcstod(b, &e); if (ARG(1)) wr32(ARG(1), ARG(0) + 4 * (uint32_t)(e - b)); RETF(v); }
B(b_wcstol) { wchar_t b[512]; wchar_t *e; wide_in(ARG(0), b, 512); long v = wcstol(b, &e, (int)ARG(2)); if (ARG(1)) wr32(ARG(1), ARG(0) + 4 * (uint32_t)(e - b)); RET((uint32_t)v); }

/* ---- formatted output ----------------------------------------------------------------------- */
B(b_snprintf) { char buf[16384]; uint32_t ap = ESP() + 16; int n = gfmt(buf, sizeof buf, P(ARG(2)), 0, ARG(2), &ap);
  uint32_t cap = ARG(1); if (cap) { uint32_t k = (uint32_t)n < cap - 1 ? (uint32_t)n : cap - 1; memcpy(P(ARG(0)), buf, k); P(ARG(0))[k] = 0; } RET((uint32_t)n); }
B(b_fprintf) { char buf[16384]; uint32_t ap = ESP() + 12; int n = gfmt(buf, sizeof buf, P(ARG(1)), 0, ARG(1), &ap);
  FILE *f = host_file(ARG(0)); if (f) fputs(buf, f); RET((uint32_t)n); }
B(b_swprintf) {   /* swprintf(wchar_t *out, size_t n, const wchar_t *fmt, ...) */
  char buf[16384]; uint32_t ap = ESP() + 16; int n = gfmt(buf, sizeof buf, NULL, 1, ARG(2), &ap);
  uint32_t out = ARG(0), cap = ARG(1), k = 0;
  for (; k + 1 < cap && k < (uint32_t)n; k++) wr32(out + 4 * k, (uint8_t)buf[k]);
  if (cap) wr32(out + 4 * k, 0);
  RET((uint32_t)n < cap ? (uint32_t)n : (uint32_t)-1);
}
B(b_swscanf) {   /* swscanf(const wchar_t *in, const wchar_t *fmt, ...): narrow both and use sscanf */
  char in[4096], fm[512]; size_t k;
  for (k = 0; k < sizeof in - 1 && rd32(ARG(0) + 4 * k); k++) in[k] = (char)rd32(ARG(0) + 4 * k); in[k] = 0;
  for (k = 0; k < sizeof fm - 1 && rd32(ARG(1) + 4 * k); k++) fm[k] = (char)rd32(ARG(1) + 4 * k); fm[k] = 0;
  void *a[10]; for (int i = 0; i < 10; i++) a[i] = MEM + ARG(2 + i);
  RET((uint32_t)sscanf(in, fm, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]));
}

/* ---- files ---------------------------------------------------------------------------------- */
B(b_fopen) { char b[2048]; FILE *f = fopen(hostpath(ARG(0), b, sizeof b), P(ARG(1)));
  if (tl_trace) fprintf(stderr, "[tl]    fopen(\"%s\", \"%s\") -> %s\n", b, P(ARG(1)), f ? "ok" : "FAILED");
  RET(f ? file_new(f) : 0); }
B(b_fclose) { FILE *f = host_file(ARG(0)); RET(f ? (uint32_t)fclose(f) : (uint32_t)-1); file_close(ARG(0)); }
B(b_fread) { FILE *f = host_file(ARG(3)); RET(f ? (uint32_t)fread(P(ARG(0)), ARG(1), ARG(2), f) : 0); }
B(b_fwrite) { FILE *f = host_file(ARG(3)); RET(f ? (uint32_t)fwrite(P(ARG(0)), ARG(1), ARG(2), f) : 0); }
B(b_fseek) { FILE *f = host_file(ARG(0)); RET(f ? (uint32_t)fseek(f, (long)(int32_t)ARG(1), (int)ARG(2)) : (uint32_t)-1); }
B(b_ftell) { FILE *f = host_file(ARG(0)); RET(f ? (uint32_t)ftell(f) : (uint32_t)-1); }
B(b_feof) { FILE *f = host_file(ARG(0)); RET(f ? (uint32_t)feof(f) : 1); }
B(b_fflush) { FILE *f = ARG(0) ? host_file(ARG(0)) : NULL; RET((uint32_t)fflush(f)); }
B(b_remove) { char b[2048]; RET((uint32_t)remove(hostpath(ARG(0), b, sizeof b))); }
B(b_rename) { char a[2048], b[2048]; RET((uint32_t)rename(hostpath(ARG(0), a, sizeof a), hostpath(ARG(1), b, sizeof b))); }
B(b_stat) {   /* fills the 96-byte i386 Mac struct stat: mode at +8, size at +48 */
  char b[2048]; struct stat st; int r = stat(hostpath(ARG(0), b, sizeof b), &st);
  if (r == 0) { uint32_t a = ARG(1); memset(P(a), 0, 96); uint16_t m = (uint16_t)st.st_mode; memcpy(P(a + 8), &m, 2);
    uint64_t sz = (uint64_t)st.st_size; memcpy(P(a + 48), &sz, 8); uint32_t mt = (uint32_t)st.st_mtime; wr32(a + 32, mt); }
  RET((uint32_t)r);
}

/* ---- math (float/double args on the stack, result in ST0) ----------------------------------- */
B(b_sin) { RETF(sin(ARGD(0))); }   B(b_cos) { RETF(cos(ARGD(0))); }
B(b_sinf) { RETF(sinf(ARGF(0))); } B(b_cosf) { RETF(cosf(ARGF(0))); }
B(b_acosf) { RETF(acosf(ARGF(0))); }
B(b_atan2) { RETF(atan2(ARGD(0), ARGD(2))); } B(b_atan2f) { RETF(atan2f(ARGF(0), ARGF(1))); }
B(b_ceil) { RETF(ceil(ARGD(0))); } B(b_ceilf) { RETF(ceilf(ARGF(0))); }
B(b_floor) { RETF(floor(ARGD(0))); } B(b_floorf) { RETF(floorf(ARGF(0))); }
B(b_fmodf) { RETF(fmodf(ARGF(0), ARGF(1))); } B(b_powf) { RETF(powf(ARGF(0), ARGF(1))); }
B(b_log) { RETF(log(ARGD(0))); }
B(b_finite) { RET((uint32_t)isfinite(ARGD(0))); }

/* ---- zlib -------------------------------------------------------------------------------- */
B(b_compressBound) { RET((uint32_t)compressBound(ARG(0))); }
B(b_compress) { uLongf n = rd32(ARG(1)); int r = compress((Bytef *)P(ARG(0)), &n, (Bytef *)P(ARG(2)), ARG(3)); wr32(ARG(1), (uint32_t)n); RET((uint32_t)r); }
B(b_uncompress) { uLongf n = rd32(ARG(1)); int r = uncompress((Bytef *)P(ARG(0)), &n, (Bytef *)P(ARG(2)), ARG(3)); wr32(ARG(1), (uint32_t)n); RET((uint32_t)r); }

/* ---- registry ------------------------------------------------------------------------------ */
static const struct { const char *name; BridgeFn fn; } TABLE[] = {
  {"___keymgr_dwarf2_register_sections", b_keymgr_register}, {"__keymgr_get_and_lock_processwide_ptr", b_keymgr_get},
  {"__keymgr_get_and_lock_processwide_ptr_2", b_keymgr_get2}, {"__keymgr_set_and_unlock_processwide_ptr", b_keymgr_set},
  {"_exit", b_exit}, {"_abort", b_abort}, {"__Unwind_Resume", b_unwind_resume}, {"_system", b_system},
  {"_dlopen", b_dlopen}, {"_dlsym", b_dlsym}, {"_chdir", b_chdir}, {"_time", b_time}, {"_srand", b_srand}, {"_rand", b_rand},
  {"_atoi", b_atoi}, {"_strerror", b_strerror},
  {"_malloc", b_malloc}, {"_calloc", b_calloc}, {"_free", b_free}, {"_realloc", b_realloc},
  {"_memcpy", b_memcpy}, {"_memmove", b_memmove}, {"_memset", b_memset}, {"_memcmp", b_memcmp},
  {"_strlen", b_strlen}, {"_strcpy", b_strcpy}, {"_strncpy", b_strncpy}, {"_toupper", b_toupper},
  {"_towlower", b_towlower}, {"_towupper", b_towupper}, {"_wcslen", b_wcslen}, {"_wcstod", b_wcstod}, {"_wcstol", b_wcstol},
  {"_snprintf", b_snprintf}, {"_fprintf", b_fprintf}, {"_swprintf", b_swprintf}, {"_swscanf", b_swscanf},
  {"_fopen", b_fopen}, {"_fclose", b_fclose}, {"_fread", b_fread}, {"_fwrite", b_fwrite}, {"_fseek", b_fseek},
  {"_ftell", b_ftell}, {"_feof", b_feof}, {"_fflush", b_fflush}, {"_remove", b_remove}, {"_rename", b_rename}, {"_stat", b_stat},
  {"_sin", b_sin}, {"_cos", b_cos}, {"_sinf", b_sinf}, {"_cosf", b_cosf}, {"_acosf", b_acosf}, {"_atan2", b_atan2},
  {"_atan2f", b_atan2f}, {"_ceil", b_ceil}, {"_ceilf", b_ceilf}, {"_floor", b_floor}, {"_floorf", b_floorf},
  {"_fmodf", b_fmodf}, {"_powf", b_powf}, {"_log", b_log}, {"_finite", b_finite},
  {"_compressBound", b_compressBound}, {"_compress", b_compress}, {"_uncompress", b_uncompress},
};
extern BridgeFn bridge_lookup_cxx(const char *name);
extern BridgeFn bridge_lookup2(const char *name);
BridgeFn bridge_lookup(const char *name) {
  for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) if (!strcmp(TABLE[i].name, name)) return TABLE[i].fn;
  extern BridgeFn bridge_lookup_macos(const char *name);
  extern BridgeFn bridge_lookup_eh(const char *name);
  BridgeFn f = bridge_lookup_eh(name);
  { extern BridgeFn bridge_lookup_input(const char *name); if (!f) f = bridge_lookup_input(name); }
  { extern BridgeFn bridge_lookup_fmod(const char *name); if (!f) f = bridge_lookup_fmod(name); }
  { extern BridgeFn bridge_lookup_cfmore(const char *name); if (!f) f = bridge_lookup_cfmore(name); }
  if (!f) f = bridge_lookup2(name);
  if (!f) f = bridge_lookup_macos(name);
  { extern BridgeFn bridge_lookup_streams(const char *name); if (!f) f = bridge_lookup_streams(name); }
  { extern BridgeFn bridge_lookup_carbon(const char *name); if (!f) f = bridge_lookup_carbon(name); }
  { extern BridgeFn bridge_lookup_gl(const char *name); if (!f) f = bridge_lookup_gl(name); }
  { extern BridgeFn bridge_lookup_ns(const char *name); if (!f) f = bridge_lookup_ns(name); }
  { extern BridgeFn bridge_lookup_steam_fmod(const char *name); if (!f) f = bridge_lookup_steam_fmod(name); }
  return f ? f : bridge_lookup_cxx(name);
}

void bridge_init_data(void) {
  { extern void bridge_init_data2(void); bridge_init_data2(); }
  { extern void bridge_init_macos(void); bridge_init_macos(); }
  { extern void bridge_init_streams(void); bridge_init_streams(); }
  { extern void bridge_init_carbon(void); bridge_init_carbon(); }
  { extern void bridge_init_eh(void); bridge_init_eh(); }
  { extern void bridge_init_cfmore(void); bridge_init_cfmore(); }
  g_stdin = file_new(stdin); g_stdout = file_new(stdout); g_stderr = file_new(stderr);
  for (size_t i = 0; i < tl_nimports; i++) {
    if (!strcmp(tl_imports[i].name, "___stderrp")) wr32(tl_import_addr(i), g_stderr);
  }
}
