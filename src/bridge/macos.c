#include <pthread.h>
#include <sys/random.h>
#include <dirent.h>
/* Bridge: a small slice of Carbon CoreServices and CoreFoundation, enough for start-up paths.
   - FSRef (80 opaque bytes in game memory) holds a tag + index into a host-side table of paths.
   - CFString objects use the same 16-byte layout as the constant strings compiled into the game:
       { isa = &__CFConstantStringClassReference, flags, char *utf8, int32 length }
   - CFURL / CFBundle / other CF objects are small tagged blocks in game memory.
   TL_ROOT = the app's Contents/Resources folder; TL_HOME = where "~" lives (saves, preferences). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "imports.h"
#include "rt_bridge.h"
#define B(name) static void name(void)

static uint32_t cfstr_isa;                 /* address of __CFConstantStringClassReference */
enum { TAG_URL = 0x4c525554, TAG_BUNDLE = 0x4e554254, TAG_UUID = 0x44495554, TAG_MISC = 0x43534954 };

/* ---- paths ---------------------------------------------------------------------------------- */
static char *paths[4096]; static int npaths = 1;
static const char *home(void) {   /* as the game sees it: see tl_host_path */
  const char *g = getenv("TL_GAME_HOME"), *h = getenv("TL_HOME"); return g && h ? g : h ? h : "/tmp/torchlight_home"; }
static const char *root(void) { const char *r = getenv("TL_ROOT"); return r ? r : "."; }
void tl_ci_fix(char *path); void tl_game_path(char *p);
static const char *host(const char *p, char *b) { snprintf(b, 2048, "%s", p); tl_ci_fix(b); return b; }   /* b: 2048 bytes */
static void mkdirs(const char *p) {
  char b[2048]; snprintf(b, sizeof b, "%s", p); tl_ci_fix(b);
  for (char *c = b + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(b, 0755); *c = '/'; }
  mkdir(b, 0755);
}
static int path_id(const char *p) {
  for (int i = 1; i < npaths; i++) if (!strcmp(paths[i], p)) return i;
  if (npaths < 4096) { paths[npaths] = strdup(p); return npaths++; }
  return 0;
}
/* an FSRef names a file, not a spelling of its path: keep paths canonical (no "//", no trailing "/"), as
   the real FSRefMakePath returns them (the game builds child paths as parent + "/" + name) */
static void put_ref(uint32_t ref, const char *p) {
  char c[2048]; size_t n = 0;
  for (const char *s = p; *s && n < sizeof c - 1; s++) if (!(*s == '/' && n && c[n - 1] == '/')) c[n++] = *s;
  while (n > 1 && c[n - 1] == '/') n--;
  c[n] = 0;
  memset(P(ref), 0, 80); wr32(ref, 0x53464c54); wr32(ref + 4, (uint32_t)path_id(c));
}
static const char *ref_path(uint32_t ref) { if (!ref || rd32(ref) != 0x53464c54) return NULL; uint32_t i = rd32(ref + 4); return i && i < (uint32_t)npaths ? paths[i] : NULL; }

/* ---- CF strings and objects ------------------------------------------------------------- */
/* Strings, URLs and UUIDs the bridge creates carry a reference count after their usual fields, so
   CFRelease can free them: the game converts text through CFStrings constantly (about 300,000 per level
   load), and without this every level load kept ~13 MB, which would run out of memory in a long session.
   Objects without the count (constants, other kinds) are simply never freed, as before. */
static uint32_t cfstr_new(const char *s, size_t n) {
  uint32_t o = g_malloc(20), d = g_malloc((uint32_t)n + 1);
  memcpy(P(d), s, n); P(d)[n] = 0;
  wr32(o, cfstr_isa); wr32(o + 4, 0x7c8); wr32(o + 8, d); wr32(o + 12, (uint32_t)n); wr32(o + 16, 1);
  return o;
}
static int cf_live_heap(uint32_t o) { return o >= 0x24000008u && o < 0xBE000000u && (o & 7) == 0 && rd32(o - 8) < 128; }
static uint32_t cf_rc_off(uint32_t o) {   /* where the reference count is, or 0 for objects without one */
  if (!cf_live_heap(o)) return 0;
  uint32_t t = rd32(o), n = g_size(o);
  if (t == cfstr_isa && n == 20) return 16;
  if (t == 0x4c525554 && n == 20) return 16;   /* URL */
  if (t == 0x44495554 && n == 24) return 20;   /* UUID */
  return 0;
}
void tl_cf_retain(uint32_t o) { uint32_t k = cf_rc_off(o); if (k) wr32(o + k, rd32(o + k) + 1); }
void tl_cf_release(uint32_t o) {
  uint32_t k = cf_rc_off(o); if (!k) return;
  uint32_t rc = rd32(o + k);
  if (rc > 1) { wr32(o + k, rc - 1); return; }
  uint32_t t = rd32(o);
  if (t == cfstr_isa) g_free(rd32(o + 8)); else if (t == 0x4c525554) g_free(rd32(o + 4));
  wr32(o, 0); g_free(o);
}
static const char *cfstr(uint32_t o) { return o ? P(rd32(o + 8)) : ""; }
static uint32_t cflen(uint32_t o) { return o ? rd32(o + 12) : 0; }
static uint32_t url_new(const char *p) { uint32_t o = g_malloc(20), d = g_malloc((uint32_t)strlen(p) + 1); strcpy(P(d), p); wr32(o, TAG_URL); wr32(o + 4, d); wr32(o + 16, 1); return o; }
static const char *url_path(uint32_t o) { return (o && rd32(o) == TAG_URL) ? P(rd32(o + 4)) : NULL; }
static uint32_t main_bundle;

B(b_CFStringCreateWithCString) { const char *s = P(ARG(1)); RET(cfstr_new(s, strlen(s))); }
/* CFStringCreateWithBytes(alloc, bytes, numBytes, encoding, isExternalRep): strings are kept as UTF-8 */
B(b_CFStringCreateWithBytes) {
  const uint8_t *b = (const uint8_t *)P(ARG(1)); uint32_t n = ARG(2), enc = ARG(3);
  int unit = 0, be = 0;
  if (enc == 0x100 || enc == 0x14000100) unit = 2; else if (enc == 0x10000100) { unit = 2; be = 1; }
  else if (enc == 0x0c000100 || enc == 0x1c000100) unit = 4; else if (enc == 0x18000100) { unit = 4; be = 1; }
  if (!unit) { RET(cfstr_new((const char *)b, n)); return; }        /* UTF-8, ASCII, MacRoman, Latin-1: as is */
  uint32_t i = 0;
  if (n >= (uint32_t)unit && (enc == 0x100 || enc == 0x0c000100)) {  /* generic UTF-16/32: honour a BOM */
    uint32_t bom = unit == 2 ? (uint32_t)(b[0] | b[1] << 8) : (uint32_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
    if (bom == 0xfeff) i = unit; else if (bom == 0xfffe || bom == 0xfffe0000u) { be = 1; i = unit; }
  }
  char *out = malloc(n * 2 + 8); size_t k = 0;
  for (; i + unit <= n; i += unit) {
    uint32_t c = unit == 2 ? (be ? (uint32_t)(b[i] << 8 | b[i + 1]) : (uint32_t)(b[i] | b[i + 1] << 8))
                           : (be ? ((uint32_t)b[i] << 24 | b[i + 1] << 16 | b[i + 2] << 8 | b[i + 3]) : (b[i] | b[i + 1] << 8 | b[i + 2] << 16 | (uint32_t)b[i + 3] << 24));
    if (unit == 2 && c >= 0xd800 && c < 0xdc00 && i + 4 <= n) {      /* surrogate pair */
      uint32_t d = be ? (uint32_t)(b[i + 2] << 8 | b[i + 3]) : (uint32_t)(b[i + 2] | b[i + 3] << 8);
      if (d >= 0xdc00 && d < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); i += 2; }
    }
    if (c < 0x80) out[k++] = (char)c;
    else if (c < 0x800) { out[k++] = (char)(0xc0 | c >> 6); out[k++] = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { out[k++] = (char)(0xe0 | c >> 12); out[k++] = (char)(0x80 | (c >> 6 & 63)); out[k++] = (char)(0x80 | (c & 63)); }
    else { out[k++] = (char)(0xf0 | c >> 18); out[k++] = (char)(0x80 | (c >> 12 & 63)); out[k++] = (char)(0x80 | (c >> 6 & 63)); out[k++] = (char)(0x80 | (c & 63)); }
  }
  RET(cfstr_new(out, k)); free(out);
}
B(b_CFStringCreateMutable) { RET(cfstr_new("", 0)); }
B(b_CFStringAppendCString) {
  uint32_t o = ARG(0); const char *add = P(ARG(1)); uint32_t n = cflen(o), m = (uint32_t)strlen(add), d = g_malloc(n + m + 1);
  memcpy(P(d), cfstr(o), n); memcpy(P(d + n), add, m + 1); g_free(rd32(o + 8)); wr32(o + 8, d); wr32(o + 12, n + m);
}
B(b_CFStringCreateWithSubstring) { uint32_t s = ARG(1), loc = ARG(2), len = ARG(3); RET(cfstr_new(cfstr(s) + loc, len)); }
B(b_CFStringGetLength) { RET(cflen(ARG(0))); }
B(b_CFStringGetCString) { uint32_t n = cflen(ARG(0)), cap = ARG(2); if (n + 1 > cap) { RET(0); return; } memcpy(P(ARG(1)), cfstr(ARG(0)), n + 1); RET(1); }
B(b_CFStringGetCharacters) { uint32_t s = ARG(0), loc = ARG(1), len = ARG(2), out = ARG(3);
  for (uint32_t i = 0; i < len; i++) { uint16_t c = (uint8_t)cfstr(s)[loc + i]; memcpy(P(out + 2 * i), &c, 2); } }
B(b_CFStringHasSuffix) { uint32_t a = cflen(ARG(0)), b = cflen(ARG(1)); RET(b <= a && !memcmp(cfstr(ARG(0)) + a - b, cfstr(ARG(1)), b)); }
B(b_CFStringGetSystemEncoding) { RET(0); }
B(b_CFRelease) { tl_cf_release(ARG(0)); }
B(b_CFRetain) { tl_cf_retain(ARG(0)); RET(ARG(0)); }
B(b_CFGetRetainCount) { uint32_t k = cf_rc_off(ARG(0)); RET(k ? rd32(ARG(0) + k) : 1); }

B(b_CFBundleGetMainBundle) { RET(main_bundle); }
static uint32_t gl_bundle;
B(b_CFBundleGetBundleWithIdentifier) {
  const char *id = cfstr(ARG(0));
  if (!strcmp(id, "com.apple.opengl")) { if (!gl_bundle) { gl_bundle = g_malloc(8); wr32(gl_bundle, TAG_BUNDLE); wr32(gl_bundle + 4, 0xffffffff); } RET(gl_bundle); return; }
  RET(0);
}
/* Plugins (Ogre's RenderSystem_GL etc.) are linked into the program up front. CFBundleCreate on a
   plugin's path returns a bundle object naming that module; function lookups use its export table. */
B(b_CFBundleCreate) {
  const char *p = url_path(ARG(1)); if (!p) { RET(0); return; }
  for (size_t i = 0; i < tl_nmodexports; i++) {
    const char *mod = tl_modexports[i].module; size_t n = strlen(mod);
    const char *hit = strstr(p, mod);
    if (hit && (hit[n] == 0 || hit[n] == '.' || hit[n] == '/')) {
      uint32_t o = g_malloc(16); wr32(o, TAG_BUNDLE); wr32(o + 4, (uint32_t)i);
      if (tl_trace) fprintf(stderr, "[tl]    CFBundleCreate(%s) -> linked module %s\n", p, mod);
      RET(o); return;
    }
  }
  if (tl_trace) fprintf(stderr, "[tl]    CFBundleCreate(%s) -> not available\n", p);
  RET(0);
}
B(b_CFBundleLoadExecutable) { RET(ARG(0) ? 1 : 0); }
B(b_CFBundleGetFunctionPointerForName) {
  uint32_t b = ARG(0); const char *want = cfstr(ARG(1));
  if (b && b == gl_bundle) { extern uint32_t tl_gl_proc_address(const char *); RET(tl_gl_proc_address(want)); return; }
  if (!b || rd32(b) != TAG_BUNDLE || b == main_bundle) { RET(0); return; }
  const char *mod = tl_modexports[rd32(b + 4)].module;
  for (size_t i = 0; i < tl_nmodexports; i++)
    if (!strcmp(tl_modexports[i].module, mod) && tl_modexports[i].name[0] == '_' && !strcmp(tl_modexports[i].name + 1, want)) {
      RET(tl_modexports[i].addr); return; }
  if (tl_trace) fprintf(stderr, "[tl]    %s has no symbol %s\n", mod, want);
  RET(0);
}
B(b_CFBundleCopyBundleURL) { char b[2048]; snprintf(b, sizeof b, "%s/../..", root()); RET(url_new(b)); }
B(b_CFBundleCopyResourcesDirectoryURL) { RET(url_new(root())); }
B(b_CFBundleCopyResourceURL) {   /* (bundle, name, type, subdir) */
  char b[2048]; const char *sub = ARG(3) ? cfstr(ARG(3)) : NULL;
  snprintf(b, sizeof b, "%s/%s%s%s%s%s", root(), sub ? sub : "", sub ? "/" : "", cfstr(ARG(1)), ARG(2) ? "." : "", ARG(2) ? cfstr(ARG(2)) : "");
  struct stat st;
  if (stat(b, &st) == 0) { RET(url_new(b)); return; }
  for (size_t i = 0; i < tl_nmodexports; i++)          /* plugins linked into the program "exist" too */
    if (!strcmp(tl_modexports[i].module, cfstr(ARG(1)))) { RET(url_new(b)); return; }
  RET(0);
}
B(b_CFURLGetFileSystemRepresentation) { const char *p = url_path(ARG(0)); uint32_t cap = ARG(3);
  if (!p || strlen(p) + 1 > cap) { RET(0); return; } strcpy(P(ARG(2)), p); RET(1); }
B(b_CFURLCreateCopyAppendingPathComponent) { char b[2048]; const char *p = url_path(ARG(1)); snprintf(b, sizeof b, "%s/%s", p ? p : "", cfstr(ARG(2))); RET(url_new(b)); }
B(b_CFURLGetString) { char b[2048]; const char *p = url_path(ARG(0)); snprintf(b, sizeof b, "file://%s", p ? p : ""); RET(cfstr_new(b, strlen(b))); }
B(b_CFURLCreateWithBytes) { char b[2048]; uint32_t n = ARG(2) < 2047 ? ARG(2) : 2047; memcpy(b, P(ARG(1)), n); b[n] = 0; RET(url_new(b)); }
B(b_CFURLGetFSRef) { const char *p = url_path(ARG(0)); struct stat st; char hb[2048]; if (!p || stat(host(p, hb), &st)) { RET(0); return; } put_ref(ARG(1), p); RET(1); }
/* The game makes one for every object it creates, copies the ID straight away and never releases it. So a small ring
   of them is reused; taking new memory each time adds up in a long session. The bytes are random, as on a Mac:
   rand() without a seed gave the same IDs at every start, and those were already in the saves. */
B(b_CFUUIDCreate) {
  static uint32_t ring; static unsigned at; static uint8_t pool[4096]; static unsigned left; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&mu);
  if (!ring) ring = g_malloc(64 * 24);
  if (left < 16) {   /* getentropy gives at most 256 bytes at a time */
    for (int i = 0; i < 4096; i += 256) if (getentropy(pool + i, 256)) for (int k = 0; k < 256; k++) pool[i + k] = (uint8_t)rand();
    left = 4096;
  }
  uint32_t o = ring + 24 * (at++ & 63);
  left -= 16; memcpy(MEM + o + 4, pool + left, 16);
  MEM[o + 10] = (MEM[o + 10] & 15) | 0x40; MEM[o + 12] = (MEM[o + 12] & 63) | 0x80;   /* marked as a random (version 4) ID */
  wr32(o, TAG_UUID); wr32(o + 20, 0x40000000);   /* never freed */
  pthread_mutex_unlock(&mu);
  RET(o);
}
B(b_CFUUIDGetUUIDBytes) { /* returns a 16-byte struct through a hidden pointer */ memcpy(P(ARG(0)), P(ARG(1) + 4), 16); RET(ARG(0)); set_ESP(ESP() + 4); }
B(b_CFArrayCreate) { uint32_t o = g_malloc(8 + 4 * ARG(2)); wr32(o, TAG_MISC); wr32(o + 4, ARG(2)); memcpy(P(o + 8), P(ARG(1)), 4 * ARG(2));
  for (uint32_t i = 0; i < ARG(2); i++) tl_cf_retain(rd32(o + 8 + 4 * i)); RET(o); }   /* arrays keep what they hold */
B(b_CFDataCreate) { uint32_t o = g_malloc(12 + ARG(2)); wr32(o, TAG_MISC); wr32(o + 4, ARG(2)); memcpy(P(o + 12), P(ARG(1)), ARG(2)); RET(o); }

/* ---- File Manager -------------------------------------------------------------------------- */
B(b_FSFindFolder) {   /* (short vRefNum, OSType folderType, Boolean create, FSRef *out) */
  uint32_t t = ARG(1); char b[2048];
  const char *sub = t == 0x61737570 ? "Library/Application Support" : t == 0x70726566 ? "Library/Preferences" :
                    t == 0x646f6373 ? "Documents" : t == 0x63616368 ? "Library/Caches" : "";
  if (t == 0x74656d70 || t == 0x746d7020) snprintf(b, sizeof b, "/tmp"); else snprintf(b, sizeof b, "%s/%s", home(), sub);
  mkdirs(b); put_ref(ARG(3), b);
  if (tl_trace) fprintf(stderr, "[tl]    FSFindFolder('%c%c%c%c') -> %s\n", t >> 24, (t >> 16) & 255, (t >> 8) & 255, t & 255, b);
  RET(0);
}
B(b_FSRefMakePath) { const char *p = ref_path(ARG(0)); if (!p) { RET((uint32_t)-35); return; }
  if (strlen(p) + 1 > ARG(2)) { RET((uint32_t)-2110); return; } strcpy(P(ARG(1)), p); RET(0); }
B(b_FSPathMakeRef) { struct stat st; char p[2048]; snprintf(p, sizeof p, "%s", P(ARG(0))); tl_ci_fix(p); if (stat(p, &st)) { RET((uint32_t)-43); return; }
  tl_game_path(p); put_ref(ARG(1), p); if (ARG(2)) MEM[ARG(2)] = S_ISDIR(st.st_mode); RET(0); }
B(b_FSCompareFSRefs) { const char *a = ref_path(ARG(0)), *b = ref_path(ARG(1)); RET(a && b && !strcmp(a, b) ? 0 : (uint32_t)-1302); }
B(b_FSCreateDirectoryUnicode) {   /* (parent, nameLen, UniChar *name, whichInfo, catInfo, FSRef *newRef, FSSpec*, UInt32 *dirID) */
  const char *par = ref_path(ARG(0)); if (!par) { RET((uint32_t)-35); return; }
  char name[512]; uint32_t n = ARG(1) < 511 ? ARG(1) : 511;
  for (uint32_t i = 0; i < n; i++) { uint16_t c; memcpy(&c, P(ARG(2) + 2 * i), 2); name[i] = c < 128 ? (char)c : '_'; } name[n] = 0;
  char b[2048]; snprintf(b, sizeof b, "%s/%s", par, name); tl_ci_fix(b);
  int r = mkdir(b, 0755); tl_game_path(b); if (ARG(5)) put_ref(ARG(5), b);
  RET(r == 0 ? 0 : (uint32_t)-48);   /* dupFNErr if it exists */
}
B(b_FSDeleteObject) { const char *p = ref_path(ARG(0)); char hb[2048]; RET(p && (remove(host(p, hb)) == 0) ? 0 : (uint32_t)-43); }

B(b_FSSetCatalogInfo) { RET(0); }
/* Directory listing (the game finds its save files this way) */
static struct { DIR *d; char path[1024]; } fsit[16];
static void put_utc(uint32_t a, time_t t) {   /* UTCDateTime: seconds since 1904 as UInt16 high + UInt32 low, UInt16 fraction */
  uint64_t s = (uint64_t)t + 2082844800ull; uint16_t hi = (uint16_t)(s >> 32), fr = 0; uint32_t lo = (uint32_t)s;
  memcpy(P(a), &hi, 2); memcpy(P(a + 2), &lo, 4); memcpy(P(a + 6), &fr, 2);
}
static void fill_catinfo(uint32_t ci, const char *path) {
  struct stat st; char hb[2048]; memset(P(ci), 0, 144); if (stat(host(path, hb), &st)) return;
  uint16_t fl = S_ISDIR(st.st_mode) ? 0x10 : 0; memcpy(P(ci), &fl, 2);
  wr32(ci + 8, (uint32_t)st.st_ino);
  put_utc(ci + 16, st.st_ctime); put_utc(ci + 24, st.st_mtime); put_utc(ci + 32, st.st_mtime); put_utc(ci + 40, st.st_atime);
  uint64_t sz = S_ISDIR(st.st_mode) ? 0 : (uint64_t)st.st_size; memcpy(P(ci + 104), &sz, 8); memcpy(P(ci + 112), &sz, 8);
}
static void put_uniname(uint32_t o, const char *name) {   /* HFSUniStr255: length then UTF-16 (from UTF-8) */
  uint16_t len = 0; const unsigned char *s = (const unsigned char *)name;
  while (*s && len < 255) {
    uint32_t c = *s++;
    if (c >= 0xC0 && (*s & 0xC0) == 0x80) { int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; c &= 0x3F >> extra; while (extra-- && (*s & 0xC0) == 0x80) c = (c << 6) | (*s++ & 0x3F); }
    uint16_t u = c > 0xFFFF ? '?' : (uint16_t)c; memcpy(P(o + 2 + 2 * len), &u, 2); len++;
  }
  memcpy(P(o), &len, 2);
}
B(b_FSGetCatalogInfo) {   /* (ref, whichInfo, FSCatalogInfo *out, HFSUniStr255 *outName, FSSpec *, FSRef *parentRef) */
  const char *p = ref_path(ARG(0)); if (!p) { RET((uint32_t)-35); return; }
  char path[2048]; snprintf(path, sizeof path, "%s", p);
  size_t n = strlen(path); while (n > 1 && path[n - 1] == '/') path[--n] = 0;
  if (ARG(2)) fill_catinfo(ARG(2), path);
  const char *slash = strrchr(path, '/');
  if (ARG(3)) put_uniname(ARG(3), slash ? slash + 1 : path);
  if (ARG(5)) { char par[2048]; snprintf(par, sizeof par, "%.*s", slash && slash != path ? (int)(slash - path) : 1, path); put_ref(ARG(5), par); }
  RET(0);
}
/* time conversions used by the game's FindFirstFile/FindNextFile (file dates, e.g. to sort saves) */
#define SECS_1904_TO_2001 3061152000.0
B(b_UCConvertUTCDateTimeToCFAbsoluteTime) {   /* (const UTCDateTime *, CFAbsoluteTime *out) */
  uint16_t hi, fr; uint32_t lo; memcpy(&hi, P(ARG(0)), 2); memcpy(&lo, P(ARG(0) + 2), 4); memcpy(&fr, P(ARG(0) + 6), 2);
  double t = (double)(((uint64_t)hi << 32) | lo) - SECS_1904_TO_2001 + fr / 65536.0; memcpy(P(ARG(1)), &t, 8); RET(0); }
B(b_UCConvertCFAbsoluteTimeToSeconds) {   /* (CFAbsoluteTime by value, UInt32 *seconds since 1904) */
  double t; uint32_t a[2] = {ARG(0), ARG(1)}; memcpy(&t, a, 8); wr32(ARG(2), (uint32_t)(t + SECS_1904_TO_2001)); RET(0); }
B(b_FSOpenIterator) {   /* (const FSRef *container, FSIteratorFlags, FSIterator *out) */
  const char *p = ref_path(ARG(0));
  if (!p) { RET((uint32_t)-35); return; }
  for (int i = 0; i < 16; i++) if (!fsit[i].d) {
    char hb[2048]; fsit[i].d = opendir(host(p, hb)); if (!fsit[i].d) { RET((uint32_t)-43); return; }
    snprintf(fsit[i].path, sizeof fsit[i].path, "%s", p); wr32(ARG(2), 0xD2000000u + i); RET(0); return;
  }
  RET((uint32_t)-42);
}
B(b_FSCloseIterator) { uint32_t i = ARG(0) - 0xD2000000u; if (i < 16 && fsit[i].d) { closedir(fsit[i].d); fsit[i].d = NULL; } RET(0); }
B(b_FSGetCatalogInfoBulk) {   /* (it, max, *actual, *changed, whichInfo, catInfos[], refs[], specs[], names[]) */
  uint32_t i = ARG(0) - 0xD2000000u, max = ARG(1), n = 0;
  if (ARG(3)) MEM[ARG(3)] = 0;
  if (i >= 16 || !fsit[i].d) { if (ARG(2)) wr32(ARG(2), 0); RET((uint32_t)-1417); return; }
  struct dirent *e;
  while (n < max && (e = readdir(fsit[i].d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char full[2048]; snprintf(full, sizeof full, "%s/%s", fsit[i].path, e->d_name);
    if (ARG(5)) fill_catinfo(ARG(5) + 144 * n, full);
    if (ARG(6)) put_ref(ARG(6) + 80 * n, full);
    if (ARG(8)) put_uniname(ARG(8) + 512 * n, e->d_name);
    n++;
  }
  if (ARG(2)) wr32(ARG(2), n);
  RET(n < max ? (uint32_t)-1417 : 0);   /* errFSNoMoreItems once the folder is exhausted */
}
B(b_ResFail) { RET((uint32_t)-1); }
B(b_ResErr) { RET((uint32_t)-193); }
B(b_Zero) { RET(0); }

/* ---- Memory Manager handles: Handle = pointer to a master pointer ---------------------------- */
B(b_NewHandle) { uint32_t h = g_malloc(8), p = g_malloc(ARG(0) ? ARG(0) : 1); wr32(h, p); wr32(h + 4, ARG(0)); RET(h); }
B(b_DisposeHandle) { uint32_t h = ARG(0); if (h) { g_free(rd32(h)); g_free(h); } }
B(b_GetHandleSize) { RET(ARG(0) ? rd32(ARG(0) + 4) : 0); }
B(b_PtrAndHand) { uint32_t src = ARG(0), h = ARG(1), n = ARG(2), old = rd32(h + 4), np = g_malloc(old + n);
  memcpy(P(np), P(rd32(h)), old); memcpy(P(np + old), P(src), n); g_free(rd32(h)); wr32(h, np); wr32(h + 4, old + n); RET(0); }

/* ---- misc system ------------------------------------------------------------------------- */
B(b_Gestalt) { uint32_t sel = ARG(0), v = 0;
  if (sel == 0x73797376) v = 0x1068;                 /* 'sysv': report Mac OS X 10.6.8 */
  else if (sel == 0x73797331) v = 10; else if (sel == 0x73797332) v = 6; else if (sel == 0x73797333) v = 8;
  if (ARG(1)) wr32(ARG(1), v); RET(0); }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
B(b_UpTime) { RET64(now_ns()); }
B(b_AbsoluteToDuration) { uint64_t ns = (uint64_t)ARG(0) | ((uint64_t)ARG(1) << 32); RET((uint32_t)(ns / 1000000ull)); }
B(b_GetCurrentThread) { if (ARG(0)) wr32(ARG(0), 1); RET(0); }
B(b_c2pstrcpy) { const char *s = P(ARG(1)); size_t n = strlen(s); if (n > 255) n = 255; MEM[ARG(0)] = (uint8_t)n; memcpy(P(ARG(0) + 1), s, n); }
B(b_ReturnArg0) { RET(ARG(0)); }
B(b_Nop) { }

static const struct { const char *name; BridgeFn fn; } TM[] = {
  {"_CFStringCreateWithCString", b_CFStringCreateWithCString}, {"_CFStringCreateWithBytes", b_CFStringCreateWithBytes},
  {"_CFStringCreateMutable", b_CFStringCreateMutable}, {"_CFStringAppendCString", b_CFStringAppendCString},
  {"_CFStringCreateWithSubstring", b_CFStringCreateWithSubstring}, {"_CFStringGetLength", b_CFStringGetLength},
  {"_CFStringGetCString", b_CFStringGetCString}, {"_CFStringGetCharacters", b_CFStringGetCharacters},
  {"_CFStringHasSuffix", b_CFStringHasSuffix}, {"_CFStringGetSystemEncoding", b_CFStringGetSystemEncoding},
  {"_CFRelease", b_CFRelease}, {"_CFRetain", b_CFRetain}, {"_CFGetRetainCount", b_CFGetRetainCount},
  {"_CFBundleGetMainBundle", b_CFBundleGetMainBundle}, {"_CFBundleGetBundleWithIdentifier", b_CFBundleGetBundleWithIdentifier},
  {"_CFBundleCreate", b_CFBundleCreate}, {"_CFBundleLoadExecutable", b_CFBundleLoadExecutable},
  {"_CFBundleGetFunctionPointerForName", b_CFBundleGetFunctionPointerForName}, {"_CFBundleCopyBundleURL", b_CFBundleCopyBundleURL},
  {"_CFBundleCopyResourcesDirectoryURL", b_CFBundleCopyResourcesDirectoryURL}, {"_CFBundleCopyResourceURL", b_CFBundleCopyResourceURL},
  {"_CFURLGetFileSystemRepresentation", b_CFURLGetFileSystemRepresentation},
  {"_CFURLCreateCopyAppendingPathComponent", b_CFURLCreateCopyAppendingPathComponent}, {"_CFURLGetString", b_CFURLGetString},
  {"_CFURLCreateWithBytes", b_CFURLCreateWithBytes}, {"_CFURLGetFSRef", b_CFURLGetFSRef},
  {"_CFUUIDCreate", b_CFUUIDCreate}, {"_CFUUIDGetUUIDBytes", b_CFUUIDGetUUIDBytes}, {"_CFArrayCreate", b_CFArrayCreate},
  {"_CFDataCreate", b_CFDataCreate},
  {"_FSFindFolder", b_FSFindFolder}, {"_FSRefMakePath", b_FSRefMakePath}, {"_FSPathMakeRef", b_FSPathMakeRef},
  {"_FSCompareFSRefs", b_FSCompareFSRefs}, {"_FSCreateDirectoryUnicode", b_FSCreateDirectoryUnicode},
  {"_FSDeleteObject", b_FSDeleteObject}, {"_FSGetCatalogInfo", b_FSGetCatalogInfo}, {"_FSSetCatalogInfo", b_FSSetCatalogInfo},
  {"_FSOpenIterator", b_FSOpenIterator}, {"_UCConvertUTCDateTimeToCFAbsoluteTime", b_UCConvertUTCDateTimeToCFAbsoluteTime}, {"_UCConvertCFAbsoluteTimeToSeconds", b_UCConvertCFAbsoluteTimeToSeconds}, {"_FSCloseIterator", b_FSCloseIterator}, {"_FSGetCatalogInfoBulk", b_FSGetCatalogInfoBulk}, {"_FSOpenResFile", b_ResFail}, {"_FSOpenResourceFile", b_ResErr},
  {"_ResError", b_ResErr}, {"_Get1Resource", b_Zero}, {"_GetResource", b_Zero}, {"_Get1IndResource", b_Zero},
  {"_UseResFile", b_Nop}, {"_CloseResFile", b_Nop}, {"_HomeResFile", b_ResFail}, {"_ReleaseResource", b_Nop},
  {"_NewHandle", b_NewHandle}, {"_DisposeHandle", b_DisposeHandle}, {"_GetHandleSize", b_GetHandleSize},
  {"_PtrAndHand", b_PtrAndHand}, {"_HLock", b_Nop}, {"_HUnlock", b_Nop}, {"_MemError", b_Zero},
  {"_Gestalt", b_Gestalt}, {"_UpTime", b_UpTime}, {"_AbsoluteToDuration", b_AbsoluteToDuration},
  {"_GetCurrentThread", b_GetCurrentThread}, {"_c2pstrcpy", b_c2pstrcpy}, {"_Debugger", b_Nop},
  {"_NewDebugAssertOutputHandlerUPP", b_ReturnArg0}, {"_InstallDebugAssertOutputHandler", b_Nop},
};
BridgeFn bridge_lookup_macos(const char *name) {
  for (size_t i = 0; i < sizeof TM / sizeof TM[0]; i++) if (!strcmp(TM[i].name, name)) return TM[i].fn;
  return NULL;
}
/* Old crt1 start code calls dyld through a fixed address: _dyld_func_lookup(const char *name, void **addr) */
static void b_dyld_noop(void) { RET(0); }
static void b_dyld_func_lookup(void) {
  if (tl_trace) fprintf(stderr, "[tl]    dyld_func_lookup(\"%s\")\n", P(ARG(0)));
  wr32(ARG(1), tl_cb_addr(b_dyld_noop, "dyld function (no-op)")); RET(1);
}
void tl_fixed_addr(uint32_t a, BridgeFn fn);
void bridge_init_macos(void) {
  tl_fixed_addr(0x8fe01008u, b_dyld_func_lookup);
  for (size_t i = 0; i < tl_nimports; i++)
    if (!strcmp(tl_imports[i].name, "___CFConstantStringClassReference")) cfstr_isa = tl_import_addr(i);
  main_bundle = g_malloc(8); wr32(main_bundle, TAG_BUNDLE);
  mkdirs(home());
}
