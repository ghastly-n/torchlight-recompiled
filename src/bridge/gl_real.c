#include <math.h>
/* Bridge: the game's OpenGL, AGL, CGL and CoreGraphics display calls, on a real OpenGL context.
   OpenGL calls are forwarded with their pointers translated from the game's 32-bit space. Buffer objects
   keep a copy in game memory, because the game writes through the pointer glMapBuffer returns (which
   has to be a 32-bit game address); glUnmapBuffer uploads that copy. Replaces gl_null.c in window builds. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "imports.h"
#include "rt_bridge.h"
#include "plat.h"
/* the texture unit the game wants and the one OpenGL has: passed on when a call depends on it (gl_filter.inc) */
static uint32_t want_unit, real_unit, want_cunit, real_cunit;
static void gl_sync(void); static void fl_known_off(uint32_t cap);
static inline void GLSYNC(void) { if (__builtin_expect(want_unit != real_unit || want_cunit != real_cunit, 0)) gl_sync(); }
#define B(name) static void name##_(void); static void name(void) { GLSYNC(); name##_(); } static void name##_(void)

static void gl_missing(void) { }
static void *gl_need(const char *name) {
  void *f = plat_getproc(name);
  if (!f) { fprintf(stderr, "[tl] GL: %s is not available; ignoring it\n", name); f = (void *)gl_missing; }
  return f;
}
static void gl_sync(void) {
  static void (*a)(uint32_t), (*c)(uint32_t); if (!a) { a = (void (*)(uint32_t))gl_need("glActiveTextureARB"); c = (void (*)(uint32_t))gl_need("glClientActiveTextureARB"); }
  if (want_unit != real_unit) { a(0x84C0 + want_unit); real_unit = want_unit; }
  if (want_cunit != real_cunit) { c(0x84C0 + want_cunit); real_cunit = want_cunit; }
}
static void *gp(uint32_t a) { return a ? (void *)P(a) : NULL; }

/* ---- buffer objects ------------------------------------------------------------------- */
enum { T_ARRAY, T_ELEMENT, T_PACK, T_UNPACK };
static int tslot(uint32_t t) { return t == 0x8892 ? T_ARRAY : t == 0x8893 ? T_ELEMENT : t == 0x88EB ? T_PACK : T_UNPACK; }
static uint32_t bound[4];
typedef struct { uint32_t mem, size; } Shadow;
static Shadow *sh; static uint32_t nsh;
static Shadow *shadow(uint32_t id) {
  if (!id) return NULL;
  if (id >= nsh) { uint32_t n = id * 2 + 64; sh = realloc(sh, n * sizeof *sh); memset(sh + nsh, 0, (n - nsh) * sizeof *sh); nsh = n; }
  return &sh[id];
}
static const void *gp_array(uint32_t a) { return bound[T_ARRAY] ? (const void *)(uintptr_t)a : gp(a); }
static const void *gp_index(uint32_t a) { return bound[T_ELEMENT] ? (const void *)(uintptr_t)a : gp(a); }
static const void *gp_unpack(uint32_t a) { return bound[T_UNPACK] ? (const void *)(uintptr_t)a : gp(a); }
static void *gp_pack(uint32_t a) { return bound[T_PACK] ? (void *)(uintptr_t)a : gp(a); }

typedef void (*PGenBuffers)(int32_t, uint32_t *);
typedef void (*PBindBuffer)(uint32_t, uint32_t);
typedef void (*PBufferData)(uint32_t, intptr_t, const void *, uint32_t);
typedef void (*PBufferSubData)(uint32_t, intptr_t, intptr_t, const void *);
typedef void (*PDeleteBuffers)(int32_t, const uint32_t *);
static PGenBuffers pGen; static PBindBuffer pBind; static PBufferData pData; static PBufferSubData pSub; static PDeleteBuffers pDel;
static void buf_procs(void) {
  if (pGen) return;
  pGen = (PGenBuffers)gl_need("glGenBuffers"); pBind = (PBindBuffer)gl_need("glBindBuffer");
  pData = (PBufferData)gl_need("glBufferData"); pSub = (PBufferSubData)gl_need("glBufferSubData");
  pDel = (PDeleteBuffers)gl_need("glDeleteBuffers");
}
B(gl_GenBuffers) { buf_procs(); int32_t n = (int32_t)ARG(0); uint32_t ids[256];
  for (int32_t k = 0; k < n; k += 256) { int32_t m = n - k < 256 ? n - k : 256; pGen(m, ids); for (int32_t j = 0; j < m; j++) wr32(ARG(1) + 4 * (k + j), ids[j]); } }
B(gl_BindBuffer) { buf_procs(); bound[tslot(ARG(0))] = ARG(1); pBind(ARG(0), ARG(1)); }
B(gl_BufferData) {   /* (target, size, data, usage) */
  buf_procs(); Shadow *s = shadow(bound[tslot(ARG(0))]); uint32_t n = ARG(1);
  pData(ARG(0), (intptr_t)n, gp(ARG(2)), ARG(3));
  if (!s) return;
  if (s->size < n || !s->mem) { if (s->mem) g_free(s->mem); s->mem = g_malloc(n ? n : 1); }
  s->size = n;
  if (ARG(2)) memcpy(P(s->mem), P(ARG(2)), n); else memset(P(s->mem), 0, n);
}
B(gl_BufferSubData) {   /* (target, offset, size, data) */
  buf_procs(); Shadow *s = shadow(bound[tslot(ARG(0))]);
  pSub(ARG(0), (intptr_t)ARG(1), (intptr_t)ARG(2), gp(ARG(3)));
  if (s && s->mem && ARG(1) + ARG(2) <= s->size) memcpy(P(s->mem + ARG(1)), P(ARG(3)), ARG(2));
}
B(gl_GetBufferSubData) { Shadow *s = shadow(bound[tslot(ARG(0))]); if (s && s->mem && ARG(1) + ARG(2) <= s->size) memcpy(P(ARG(3)), P(s->mem + ARG(1)), ARG(2)); }
B(gl_MapBuffer) { Shadow *s = shadow(bound[tslot(ARG(0))]); RET(s ? s->mem : 0); }
B(gl_UnmapBuffer) {
  buf_procs(); uint32_t t = ARG(0); Shadow *s = shadow(bound[tslot(t)]);
  if (s && s->mem && s->size && t != 0x88EB) pSub(t, 0, (intptr_t)s->size, P(s->mem));
  RET(1);
}
B(gl_DeleteBuffers) {
  buf_procs(); int32_t n = (int32_t)ARG(0);
  for (int32_t k = 0; k < n; k++) {
    uint32_t id = rd32(ARG(1) + 4 * k); Shadow *s = shadow(id);
    if (s && s->mem) { g_free(s->mem); s->mem = 0; s->size = 0; }
    for (int b = 0; b < 4; b++) if (bound[b] == id) bound[b] = 0;
    pDel(1, &id);
  }
}

/* ---- strings, GLU ------------------------------------------------------------------------ */
static uint32_t strs[8];
B(gl_GetString) {
  typedef const char *(*PGetString)(uint32_t); static PGetString f; if (!f) f = (PGetString)gl_need("glGetString");
  uint32_t n = ARG(0); int k = n == 0x1F00 ? 0 : n == 0x1F01 ? 1 : n == 0x1F02 ? 2 : n == 0x1F03 ? 3 : n == 0x8B8C ? 4 : 5;
  if (!strs[k]) {
    const char *s = f(n); if (!s) s = "";
    if (k == 3 && getenv("TL_GL_EXTS")) s = getenv("TL_GL_EXTS");
    strs[k] = g_malloc((uint32_t)strlen(s) + 1); strcpy(P(strs[k]), s);
    if (k < 3) fprintf(stderr, "[tl] GL %s: %s\n", k == 0 ? "vendor" : k == 1 ? "renderer" : "version", s);
  }
  RET(strs[k]);
}
B(glu_ErrorString) { static uint32_t s; if (!s) { s = g_malloc(16); strcpy(P(s), "GL error"); } RET(s); }
B(glu_Ortho2D) {   /* (left, right, bottom, top) as doubles */
  typedef void (*POrtho)(double, double, double, double, double, double); static POrtho f; if (!f) f = (POrtho)gl_need("glOrtho");
  f(ARGD(0), ARGD(2), ARGD(4), ARGD(6), -1.0, 1.0);
}

static int win_w = 1280, win_h = 800, opened;
int tl_window_open(void);
int tl_game_w, tl_game_h;   /* the resolution the game asked for (its window, or its full-screen mode) */
/* The game draws at its own resolution into an off-screen framebuffer; each frame is then scaled to fill the
   window, whatever its real pixel size (Retina screens have twice as many pixels as the window's size). */
static unsigned long tl_frames;
static uint32_t fbo, fb_cur;   /* our framebuffer; what the game believes is bound (0 = the window) */
typedef void (*PFBind)(uint32_t, uint32_t);
static PFBind pFBind;
static uint32_t rb[2];
static int fsaa_req;   /* anti-aliasing samples the game asked for (Settings > Antialiasing) */
static int fsaa; static uint32_t fbo_res, rb_res;   /* multisampled drawing + a plain buffer to resolve into */
static void fb_storage(int w, int h) {
  typedef void (*PRbStore)(uint32_t, uint32_t, int32_t, int32_t); typedef void (*PRbStoreMS)(uint32_t, int32_t, uint32_t, int32_t, int32_t);
  PFBind br = (PFBind)plat_getproc("glBindRenderbufferEXT"); PRbStore rs = (PRbStore)plat_getproc("glRenderbufferStorageEXT");
  if (fsaa > 1) {
    PRbStoreMS rm = (PRbStoreMS)plat_getproc("glRenderbufferStorageMultisampleEXT");
    br(0x8D41, rb[0]); rm(0x8D41, fsaa, 0x8058, w, h); br(0x8D41, rb[1]); rm(0x8D41, fsaa, 0x88F0, w, h);
    br(0x8D41, rb_res); rs(0x8D41, 0x8058, w, h);
  } else {
    br(0x8D41, rb[0]); rs(0x8D41, 0x8058, w, h);   /* RGBA8 */
    br(0x8D41, rb[1]); rs(0x8D41, 0x88F0, w, h);   /* DEPTH24_STENCIL8 */
  }
  br(0x8D41, 0);
}
static void fb_setup(void) {
  int dw = 0, dh = 0; plat_drawable_size(&dw, &dh);
  if (getenv("TL_NO_FBO") || (dw <= 0 && dh <= 0)) return;
  typedef void (*PGen)(int32_t, uint32_t *); typedef void (*PRbStore)(uint32_t, uint32_t, int32_t, int32_t);
  typedef void (*PFbRb)(uint32_t, uint32_t, uint32_t, uint32_t); typedef uint32_t (*PCheck)(uint32_t);
  PGen gf = (PGen)plat_getproc("glGenFramebuffersEXT"), gr = (PGen)plat_getproc("glGenRenderbuffersEXT");
  PFBind br = (PFBind)plat_getproc("glBindRenderbufferEXT"); PRbStore rs = (PRbStore)plat_getproc("glRenderbufferStorageEXT");
  PFbRb fr = (PFbRb)plat_getproc("glFramebufferRenderbufferEXT"); PCheck ck = (PCheck)plat_getproc("glCheckFramebufferStatusEXT");
  pFBind = (PFBind)plat_getproc("glBindFramebufferEXT");
  if (!gf || !gr || !br || !rs || !fr || !ck || !pFBind || !plat_getproc("glBlitFramebufferEXT")) { fprintf(stderr, "[tl] no framebuffer objects: drawing straight to the window\n"); return; }
  gf(1, &fbo); gr(2, rb);
  { const char *e = getenv("TL_AA"); if (e && *e) fsaa_req = atoi(e); }   /* samples, whatever the game's setting: 0, 2, 4... */
  if (fsaa_req > 1 && plat_getproc("glRenderbufferStorageMultisampleEXT")) {   /* anti-aliasing: draw multisampled, resolve at the end */
    typedef void (*PGI)(uint32_t, int32_t *); int32_t mx = 0; ((PGI)plat_getproc("glGetIntegerv"))(0x8D57, &mx);   /* MAX_SAMPLES */
    fsaa = fsaa_req < mx ? fsaa_req : mx;
    if (fsaa > 1) { gf(1, &fbo_res); gr(1, &rb_res); }
  }
  fb_storage(win_w, win_h);
  pFBind(0x8D40, fbo);
  fr(0x8D40, 0x8CE0, 0x8D41, rb[0]); fr(0x8D40, 0x8D00, 0x8D41, rb[1]); fr(0x8D40, 0x8D20, 0x8D41, rb[1]);
  if (fsaa > 1 && ck(0x8D40) != 0x8CD5) { fsaa = 0; fb_storage(win_w, win_h); }   /* not possible here: do without */
  if (ck(0x8D40) != 0x8CD5) { fprintf(stderr, "[tl] off-screen framebuffer incomplete; drawing straight to the window\n"); pFBind(0x8D40, 0); fbo = 0; return; }
  if (fsaa > 1) {
    pFBind(0x8D40, fbo_res); fr(0x8D40, 0x8CE0, 0x8D41, rb_res);
    int ok = ck(0x8D40) == 0x8CD5; pFBind(0x8D40, fbo);
    if (!ok) { fsaa = 0; fb_storage(win_w, win_h); }
  }
  fprintf(stderr, "[tl] drawing at %dx%d, shown scaled to %dx%d pixels%s\n", win_w, win_h, dw, dh, fsaa > 1 ? " (anti-aliased)" : "");
  if (fsaa > 1) fprintf(stderr, "[tl] anti-aliasing: %d samples\n", fsaa);
}
static void fb_resize(int w, int h) {   /* the game changed resolution: new sizes for our buffers and the window */
  win_w = w; win_h = h; plat_set_game_size(w, h);
  if (!fbo) return;
  typedef void (*PRbStore)(uint32_t, uint32_t, int32_t, int32_t);
  PFBind br = (PFBind)plat_getproc("glBindRenderbufferEXT"); PRbStore rs = (PRbStore)plat_getproc("glRenderbufferStorageEXT");
  fb_storage(w, h);
  fprintf(stderr, "[tl] game resolution is now %dx%d\n", w, h);
}
static int glcheck = -1; static unsigned long glcheck_auto_until; static const char *gl_last, *gl_prev; static int in_list;   /* TL_GLCHECK, or switched on briefly after an error */
/* The picture doesn't cover the whole window when their shapes differ, and what a new frame holds there is
   undefined (some drivers show bright pink): paint it black. The game's own clear state is put back; it is
   remembered here rather than asked for, as asking makes the driver's own thread stop and finish first. */
static float gl_clear_col[4]; static uint8_t gl_col_mask[4] = {1, 1, 1, 1};
static void fb_black_bars(void) {
  typedef void (*PClearC)(float, float, float, float); typedef void (*PMask)(uint8_t, uint8_t, uint8_t, uint8_t); typedef void (*PClear)(uint32_t);
  static PClearC cc; static PMask cm; static PClear cl;
  if (!cl) { cc = (PClearC)plat_getproc("glClearColor"); cm = (PMask)plat_getproc("glColorMask"); cl = (PClear)plat_getproc("glClear"); }
  if (!cc || !cm || !cl) return;
  cm(1, 1, 1, 1); cc(0, 0, 0, 1); cl(0x4000);
  cc(gl_clear_col[0], gl_clear_col[1], gl_clear_col[2], gl_clear_col[3]); cm(gl_col_mask[0], gl_col_mask[1], gl_col_mask[2], gl_col_mask[3]);
}
static void fb_present(void) {
  /* follow the game's resolution: at start-up, and when Settings changes it in place (SizeWindow, which
     also tells Ogre and the game's interface through kEventWindowBoundsChanged) */
  if (tl_game_w > 0 && (tl_game_w != win_w || tl_game_h != win_h)) fb_resize(tl_game_w, tl_game_h);
  if (!fbo) return;
  typedef void (*PBlit)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t);
  static PBlit bl; if (!bl) bl = (PBlit)plat_getproc("glBlitFramebufferEXT");
  typedef void (*PEnDis)(uint32_t); static PEnDis dis; if (!dis) dis = (PEnDis)plat_getproc("glDisable");
  int dw, dh; plat_drawable_size(&dw, &dh);
  dis(0x0C11); fl_known_off(0x0C11);   /* SCISSOR_TEST */
  if (fsaa > 1) { pFBind(0x8CA8, fbo); pFBind(0x8CA9, fbo_res); bl(0, 0, win_w, win_h, 0, 0, win_w, win_h, 0x4000, 0x2600); pFBind(0x8CA8, fbo_res); }
  else pFBind(0x8CA8, fbo);
  pFBind(0x8CA9, 0);
  /* keep the picture's shape: letterbox if the window's shape differs */
  double s = (double)dw / win_w < (double)dh / win_h ? (double)dw / win_w : (double)dh / win_h;
  int ow = (int)(win_w * s), oh = (int)(win_h * s), ox = (dw - ow) / 2, oy = (dh - oh) / 2;
  typedef uint32_t (*PGE)(void); static PGE ge; if (!ge) ge = (PGE)plat_getproc("glGetError");
  if (glcheck < 0) glcheck = getenv("TL_GLCHECK") ? atoi(getenv("TL_GLCHECK")) : 0;
  /* asking for errors makes the driver's own thread stop and finish, so only do it now and then */
  int ask = glcheck || tl_frames < 200 || tl_frames % 600 == 0;
  uint32_t e_game = ask ? ge() : 0;   /* an error left over from the game's own drawing */
  if (ox > 0 || oy > 0) fb_black_bars();
  bl(0, 0, win_w, win_h, ox, oy, ox + ow, oy + oh, 0x4000, 0x2601);
  { uint32_t e_blit = ask ? ge() : 0, e = e_game ? e_game : e_blit; static int nrep;
    if (e && nrep++ < 5) {
      fprintf(stderr, "[tl] GL error 0x%x %s%s\n", e, e_game ? "during the frame's drawing" : "when showing the frame",
              glcheck == 0 && e_game ? "; checking every GL call for the next 3 frames" : "");
      if (!e_game) fprintf(stderr, "[tl]   (copy %dx%d -> %dx%d at %d,%d of %dx%d)\n", win_w, win_h, ow, oh, ox, oy, dw, dh);
      if (glcheck == 0 && e_game) { glcheck = 1; glcheck_auto_until = tl_frames + 3; }   /* find the call that caused it */
    } else if (glcheck_auto_until && tl_frames >= glcheck_auto_until) { glcheck = 0; glcheck_auto_until = 0; } }
  if (getenv("TL_SHOTWIN") && tl_frames == (unsigned long)atol(getenv("TL_SHOTWIN"))) {   /* what the window shows */
    typedef void (*PRP)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void *); PRP rp = (PRP)plat_getproc("glReadPixels");
    pFBind(0x8CA8, 0); unsigned char *px = malloc((size_t)dw * dh * 3); rp(0, 0, dw, dh, 0x1907, 0x1401, px);
    char wp[512]; snprintf(wp, sizeof wp, "%s/tl_window.ppm", getenv("TL_SHOTDIR") ? getenv("TL_SHOTDIR") : "/tmp"); FILE *f = fopen(wp, "wb"); fprintf(f, "P6\n%d %d\n255\n", dw, dh);
    for (int y = dh - 1; y >= 0; y--) fwrite(px + (size_t)y * dw * 3, 1, (size_t)dw * 3, f); fclose(f); free(px);
  }
  pFBind(0x8D40, 0);   /* the window's own framebuffer stays bound until the frame is shown (macOS needs that) */
}
/* pixels can't be read straight from an anti-aliased picture: around a read, use the plain copy of it */
static void fb_read_begin(void) {
  if (fsaa < 2 || fb_cur) return;
  typedef void (*PBlit)(int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t);
  static PBlit bl; if (!bl) bl = (PBlit)plat_getproc("glBlitFramebufferEXT");
  typedef void (*PEn)(uint32_t); typedef uint8_t (*PIs)(uint32_t);
  static PEn en, dis; static PIs is; if (!is) { en = (PEn)plat_getproc("glEnable"); dis = (PEn)plat_getproc("glDisable"); is = (PIs)plat_getproc("glIsEnabled"); }
  int sc = is(0x0C11); if (sc) dis(0x0C11);   /* SCISSOR_TEST would limit the copy */
  pFBind(0x8CA8, fbo); pFBind(0x8CA9, fbo_res); bl(0, 0, win_w, win_h, 0, 0, win_w, win_h, 0x4000, 0x2600);
  if (sc) en(0x0C11);
  pFBind(0x8CA9, fbo); pFBind(0x8CA8, fbo_res);
}
static void fb_read_end(void) { if (fsaa > 1 && !fb_cur) pFBind(0x8D40, fbo); }
static void fb_after_swap(void) { if (fbo) pFBind(0x8D40, fb_cur ? fb_cur : fbo); }
static uint32_t fb_map(uint32_t id) { return (id == 0 && fbo) ? fbo : id; }
static void fb_bound(uint32_t target, uint32_t id) { (void)target; fb_cur = id; }
static void GLCHECK(const char *name) {   /* TL_GLCHECK=1: report OpenGL errors after each call */
  if (glcheck < 0) glcheck = getenv("TL_GLCHECK") ? atoi(getenv("TL_GLCHECK")) : 0;
  if (glcheck == 3) { extern unsigned long tl_frame_count(void); static long tf = -1; if (tf < 0) tf = getenv("TL_GLTRACE_FRAME") ? atol(getenv("TL_GLTRACE_FRAME")) : 100; if ((long)tl_frame_count() == tf) {
      static uint32_t vp, tp, ts, np, ns;
      if (!strcmp(name, "glNormalPointer")) { np = ARG(2); ns = ARG(1); }
      if (!strcmp(name, "glDrawElements") && np) { for (int k = 0; k < 3; k++) { float nn[3]; memcpy(nn, MEM + np + (ns ? ns : 12) * k, 12);
        fprintf(stderr, "[glf]   n%d (%g %g %g) len %g\n", k, nn[0], nn[1], nn[2], sqrt(nn[0]*nn[0]+nn[1]*nn[1]+nn[2]*nn[2])); } }
      if (!strcmp(name, "glVertexPointer")) vp = ARG(3);
      if (!strcmp(name, "glTexCoordPointer")) { tp = ARG(3); ts = ARG(2); }
      if (!strcmp(name, "glDrawArrays") && vp && tp) for (int k = 0; k < 6; k++) { float v[3], t[2]; memcpy(v, MEM + vp + ts * k, 12); memcpy(t, MEM + tp + ts * k, 8);
        fprintf(stderr, "[glf]   v%d (%g %g %g) uv (%g %g) col %08x\n", k, v[0], v[1], v[2], t[0], t[1], rd32(vp + ts * k + 12)); }
      if (strstr(name, "Draw") || strstr(name, "Pointer")) fprintf(stderr, "[glf]   bound array %u element %u\n", bound[T_ARRAY], bound[T_ELEMENT]);
      fprintf(stderr, "[glf] %s %x %x %x %x %x %x %x %x\n", name, ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6), ARG(7));
      if (strstr(name, "fv") && ARG(2) > 0x1000 && ARG(2) < 0xF0000000u && (!strncmp(name, "glLight", 7) || !strncmp(name, "glMaterial", 10) || !strncmp(name, "glFog", 5) || !strncmp(name, "glTexEnv", 8))) { float q[4]; memcpy(q, MEM + ARG(2), 16); fprintf(stderr, "[glf]   v: %g %g %g %g\n", q[0], q[1], q[2], q[3]); }
      if (!strcmp(name, "glLightModelfv") || !strcmp(name, "glFogfv")) { float q[4]; memcpy(q, MEM + ARG(1), 16); fprintf(stderr, "[glf]   v: %g %g %g %g\n", q[0], q[1], q[2], q[3]); }
      if (!strcmp(name, "glLoadMatrixf") || !strcmp(name, "glMultMatrixf")) { float m[16]; memcpy(m, MEM + ARG(0), 64); fprintf(stderr, "[glf]   m: %g %g %g %g | %g %g %g %g | %g %g %g %g | %g %g %g %g\n", m[0],m[1],m[2],m[3],m[4],m[5],m[6],m[7],m[8],m[9],m[10],m[11],m[12],m[13],m[14],m[15]); } }
    return; }
  if (glcheck == 2 && (strstr(name, "Tex") || strstr(name, "PixelStore") || strstr(name, "Mipmap"))) {
    static int nt;
    if (!strcmp(name, "glTexSubImage2D") && ARG(8) && ARG(4) >= 16) { uint32_t n = ARG(4) * ARG(5) * (ARG(6) == 0x1907 ? 3 : 4), ff = 0, zz = 0; if (n > 65536) n = 65536;
      for (uint32_t k = 0; k < n; k++) { uint8_t b = MEM[ARG(8) + k]; ff += b == 0xff; zz += b == 0; }
      { static int nd; if (ARG(4) >= 256 && ARG(1) == 0 && nd < 12) { char p[64]; snprintf(p, sizeof p, "/tmp/tex%02d.ppm", nd++); FILE *f = fopen(p, "wb");
          uint32_t w = ARG(4), h = ARG(5), c = ARG(6) == 0x1907 ? 3 : 4; fprintf(f, "P6\n%u %u\n255\n", w, h);
          for (uint32_t k = 0; k < w * h; k++) { const uint8_t *q = MEM + ARG(8) + k * c; uint8_t rgb[3] = {q[0], q[1], q[2]}; if (ARG(6) == 0x80E1) { rgb[0] = q[2]; rgb[2] = q[0]; } fwrite(rgb, 1, 3, f); }
          fclose(f); fprintf(stderr, "[gld] dumped %s (%ux%u fmt %x)\n", p, w, h, ARG(6)); } }
      fprintf(stderr, "[gld] %ux%u fmt %x type %x: %.0f%% ff, %.0f%% zero\n", ARG(4), ARG(5), ARG(6), ARG(7), 100.0 * ff / n, 100.0 * zz / n); }
    if (nt++ < 0) fprintf(stderr, "[glt] %s %x %x %x %x %x %x %x %x %x\n", name, ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6), ARG(7), ARG(8)); }
  if (name[2] == 'B' || name[2] == 'E' || name[2] == 'N') {   /* glGetError is not allowed between glBegin and glEnd */
    if (!strcmp(name, "glBegin")) in_list = 1; else if (!strcmp(name, "glEnd")) in_list = 0;
  }
  gl_prev = gl_last; gl_last = name;
  if (!glcheck) return;
  if (in_list) return;
  typedef uint32_t (*PGetError)(void); static PGetError ge; if (!ge) ge = (PGetError)plat_getproc("glGetError");
  uint32_t e = ge(); static int nrep;
  if (e && nrep++ < 60) fprintf(stderr, "[gl] error 0x%x after %s (args %x %x %x %x %x %x)\n", e, name, ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5));
}
/* Always on: after calls that create or change GL objects (textures, buffers, framebuffers, shaders), ask
   GL whether something went wrong, and say which call it was. Only for calls that are rare: asking is slow, and
   makes the driver's own thread stop and finish (after every texture option it was 20,000 times a frame). */
static void GLLIGHT(const char *name) {
  static int nrep; if (glcheck != 0 || in_list || nrep >= 20) return;
  typedef uint32_t (*PGetError)(void); static PGetError ge; if (!ge) ge = (PGetError)plat_getproc("glGetError");
  uint32_t e = ge();
  if (e) { nrep++; fprintf(stderr, "[gl] error 0x%x at %s (args %x %x %x %x %x %x); the call before it was %s\n", e, name,
                           ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), gl_prev ? gl_prev : "?"); }
}
/* Textures: OpenGL treats a texture whose mipmap chain is unfinished as missing (it draws white).
   The Mac driver this game was written for was forgiving about that; so limit each texture's
   GL_TEXTURE_MAX_LEVEL to the levels actually given, unless the driver generates the mipmaps. */
typedef struct { int32_t maxlevel; uint8_t autogen, faces; } TexInfo;   /* faces: cube-map faces given at level 0 */
static TexInfo *texi; static uint32_t ntexi; static uint32_t tex_units[32][8], tex_unit;
#define tex_cur tex_units[tex_unit]
static void tex_active(uint32_t u) { tex_unit = (u - 0x84C0) & 31; }
static int tex_slot(uint32_t t) { return t == 0x0DE0 ? 0 : t == 0x0DE1 ? 1 : t == 0x806F ? 2 : (t >= 0x8513 && t <= 0x851A) ? 3 : t == 0x84F5 ? 4 : 1; }
static TexInfo *tex_info(uint32_t id) {
  if (id >= ntexi) { uint32_t n = id * 2 + 64; texi = realloc(texi, n * sizeof *texi); for (uint32_t i = ntexi; i < n; i++) { texi[i].maxlevel = -1; texi[i].autogen = 0; texi[i].faces = 0; } ntexi = n; }
  return &texi[id];
}
static void tex_deleted(int32_t n, uint32_t ids) {
  for (int32_t k = 0; k < n; k++) { TexInfo *t = tex_info(rd32(ids + 4 * k)); t->maxlevel = -1; t->autogen = 0; t->faces = 0; }
}
static void tex_bind(uint32_t target, uint32_t id) { tex_cur[tex_slot(target)] = id; }
static void set_max_level(uint32_t target, int32_t v) {
  typedef void (*PTexParameteri)(uint32_t, uint32_t, int32_t); static PTexParameteri tp; if (!tp) tp = (PTexParameteri)gl_need("glTexParameteri");
  if (target >= 0x8515 && target <= 0x851A) target = 0x8513;
  tp(target, 0x813D, v);
}
static void gen_mips(uint32_t target);
static void tex_level_defined(uint32_t target, int32_t level) {
  TexInfo *t = tex_info(tex_cur[tex_slot(target)]);
  if (level > t->maxlevel) t->maxlevel = level;
  int cube = target >= 0x8515 && target <= 0x851A;
  if (cube && level == 0) t->faces |= 1 << (target - 0x8515);
  if (!t->autogen) set_max_level(target, t->maxlevel);
  /* build the mip levels once the image exists; a cube map only once all six faces do (asking earlier is
     GL_INVALID_OPERATION: the "GL error 0x502" when a level with a reflection cube map loaded) */
  else if (level == 0 && (!cube || t->faces == 0x3f)) gen_mips(target);
}
static int tex_complete(uint32_t target, TexInfo *t) { return !(target >= 0x8513 && target <= 0x851A) || t->faces == 0x3f; }
static int32_t tex_param_value(uint32_t target, uint32_t pname, int32_t v) {   /* the game's own MAX_LEVEL: never past what exists */
  if (pname != 0x813D) return v;
  TexInfo *t = tex_info(tex_cur[tex_slot(target)]);
  if (t->autogen || t->maxlevel < 0) return v;
  return v < t->maxlevel ? v : t->maxlevel;
}
static void gen_mips(uint32_t target) {
  typedef void (*PGen)(uint32_t); static PGen g; if (!g) { g = (PGen)plat_getproc("glGenerateMipmapEXT"); if (!g) g = (PGen)plat_getproc("glGenerateMipmap"); }
  if (g) g(target >= 0x8515 && target <= 0x851A ? 0x8513 : target);
}
static void tex_level_updated(uint32_t target, int32_t level) {
  TexInfo *t = tex_info(tex_cur[tex_slot(target)]);
  if (level == 0 && t->autogen && tex_complete(target, t)) gen_mips(target);
}
static void tex_param(uint32_t target, uint32_t pname, int32_t v) {
  if (pname != 0x8191) return;   /* GL_GENERATE_MIPMAP */
  TexInfo *t = tex_info(tex_cur[tex_slot(target)]); t->autogen = v != 0;
  set_max_level(target, t->autogen ? 1000 : (t->maxlevel < 0 ? 0 : t->maxlevel));
  if (t->autogen && t->maxlevel >= 0 && tex_complete(target, t)) gen_mips(target);   /* turned on after the image was given: build the levels now */
}
#include "gl_gen.inc"
#include "gl_filter.inc"
B(glu_Build2DMipmaps) {   /* (target, internalFormat, width, height, format, type, data): upload level 0, let GL make the rest */
  typedef void (*PTexImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *);
  static PTexImage2D ti; if (!ti) ti = (PTexImage2D)gl_need("glTexImage2D");
  TexInfo *t = tex_info(tex_cur[tex_slot(ARG(0))]); t->autogen = 1; set_max_level(ARG(0), 1000);
  ti(ARG(0), 0, (int32_t)ARG(1), (int32_t)ARG(2), (int32_t)ARG(3), 0, ARG(4), ARG(5), gp_unpack(ARG(6)));
  tex_level_defined(ARG(0), 0); RET(0);
}
B(glu_Build1DMipmaps) {   /* (target, internalFormat, width, format, type, data) */
  typedef void (*PTexImage1D)(uint32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *);
  static PTexImage1D ti; if (!ti) ti = (PTexImage1D)gl_need("glTexImage1D");
  TexInfo *t = tex_info(tex_cur[tex_slot(ARG(0))]); t->autogen = 1; set_max_level(ARG(0), 1000);
  ti(ARG(0), 0, (int32_t)ARG(1), (int32_t)ARG(2), 0, ARG(3), ARG(4), gp_unpack(ARG(5)));
  tex_level_defined(ARG(0), 0); RET(0);
}

/* ---- frames --------------------------------------------------------------------------------- */

static void ensure_window(void) {
  if (opened) return;
  if (tl_game_w > 0) { win_w = tl_game_w; win_h = tl_game_h; }
  const char *e = getenv("TL_WINDOW");    /* e.g. 1280x800 */
  if (e) sscanf(e, "%dx%d", &win_w, &win_h);
  if (plat_open(win_w, win_h, 0)) { fprintf(stderr, "[tl] could not open a window with OpenGL\n"); exit(9); }
  opened = 1;
  fb_setup();
}
static void screenshot(const char *path) {
  typedef void (*PReadPixels)(int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void *);
  typedef void (*PPixelStorei)(uint32_t, int32_t);
  PReadPixels rp = (PReadPixels)gl_need("glReadPixels"); PPixelStorei ps = (PPixelStorei)gl_need("glPixelStorei");
  typedef void (*PBind)(uint32_t, uint32_t); PBind bf = (PBind)plat_getproc("glBindFramebufferEXT");
  if (bf) bf(0x8D40, fb_map(0));
  if (pBind) pBind(0x88EB, 0);
  unsigned char *px = malloc((size_t)win_w * win_h * 3); ps(0x0D05, 1);
  uint32_t was = fb_cur; fb_cur = 0; fb_read_begin(); rp(0, 0, win_w, win_h, 0x1907, 0x1401, px); fb_read_end(); fb_cur = was;
  if (pBind && bound[T_PACK]) pBind(0x88EB, bound[T_PACK]);
  FILE *f = fopen(path, "wb");
  if (f) { fprintf(f, "P6\n%d %d\n255\n", win_w, win_h); for (int y = win_h - 1; y >= 0; y--) fwrite(px + (size_t)y * win_w * 3, 1, (size_t)win_w * 3, f); fclose(f); }
  free(px); fprintf(stderr, "[tl] wrote %s\n", path);
}
unsigned long tl_frame_count(void) { return tl_frames; }
B(gl_swap) {
  static unsigned long n; static struct timespec t0; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  if (!n++) t0 = t;
  tl_frames = n;
  { static int nshots = -1; static long shots[32];
    if (nshots < 0) { nshots = 0; const char *e = getenv("TL_SHOT"); while (e && *e && nshots < 32) { shots[nshots++] = atol(e); e = strchr(e, ','); if (e) e++; } }
    for (int i = 0; i < nshots; i++) if (shots[i] == (long)n) { char p[512]; snprintf(p, sizeof p, "%s/tl_frame%lu.ppm", getenv("TL_SHOTDIR") ? getenv("TL_SHOTDIR") : "/tmp", n); screenshot(p); } }
  { static long ex = -2; if (ex == -2) { const char *e = getenv("TL_EXIT_FRAME"); ex = e ? atol(e) : -1; }
    if (ex > 0 && (long)n == ex) { extern void tl_call_stats(void); if (getenv("TL_STATS")) tl_call_stats(); exit(0); } }
  if (n == 1 || n % 300 == 0) { extern void tl_heap_stats(uint32_t *, uint32_t *); uint32_t r, l; tl_heap_stats(&r, &l);
    fprintf(stderr, "[tl] frame %lu (%.1f s, game memory %u MB in use)\n", n, (t.tv_sec - t0.tv_sec) + (t.tv_nsec - t0.tv_nsec) / 1e9, l); }
  if (getenv("TL_TEXSTATS") && (long)n == atol(getenv("TL_TEXSTATS"))) {
    typedef void (*PBindT)(uint32_t, uint32_t); typedef void (*PGetTL)(uint32_t, int32_t, uint32_t, int32_t *); typedef void (*PGetTI)(uint32_t, int32_t, uint32_t, uint32_t, void *);
    typedef void (*PGetTP)(uint32_t, uint32_t, int32_t *); typedef uint8_t (*PIsT)(uint32_t);
    PBindT bt = (PBindT)gl_need("glBindTexture"); PGetTL gl_ = (PGetTL)gl_need("glGetTexLevelParameteriv"); PGetTI gt = (PGetTI)gl_need("glGetTexImage");
    PGetTP gp_ = (PGetTP)gl_need("glGetTexParameteriv"); PIsT ist = (PIsT)gl_need("glIsTexture");
    for (uint32_t id = 1; id < 2000; id++) { if (!ist(id)) continue; int32_t w = 0, h = 0, f = 0, ml = 0, mf = 0, w1 = 0; bt(0x0DE1, id);
      gl_(0x0DE1, 0, 0x1000, &w); gl_(0x0DE1, 0, 0x1001, &h); gl_(0x0DE1, 0, 0x1003, &f); gl_(0x0DE1, 1, 0x1000, &w1); gp_(0x0DE1, 0x813D, &ml); gp_(0x0DE1, 0x2801, &mf);
      if (w <= 0) continue;
      unsigned char *px = malloc((size_t)w * h * 4); gt(0x0DE1, 0, 0x1908, 0x1401, px); size_t a0 = 0, a255 = 0;
      for (size_t k = 0; k < (size_t)w * h; k++) { a0 += px[4 * k + 3] == 0; a255 += px[4 * k + 3] == 255; } free(px);
      fprintf(stderr, "[tex] %u: %dx%d fmt %x maxlevel %d minfilter %x level1w %d alpha0 %.0f%% alpha255 %.0f%%\n", id, w, h, f, ml, mf, w1, 100.0 * a0 / ((double)w * h), 100.0 * a255 / ((double)w * h)); }
  }
  if (n == 100 && getenv("TL_DUMPTEX")) {   /* write the named textures out as PPM files */
    typedef void (*PBindT)(uint32_t, uint32_t); typedef void (*PGetTL)(uint32_t, int32_t, uint32_t, int32_t *); typedef void (*PGetTI)(uint32_t, int32_t, uint32_t, uint32_t, void *);
    PBindT bt = (PBindT)gl_need("glBindTexture"); PGetTL gl_ = (PGetTL)gl_need("glGetTexLevelParameteriv"); PGetTI gt = (PGetTI)gl_need("glGetTexImage");
    const char *e = getenv("TL_DUMPTEX");
    while (e && *e) { uint32_t id = (uint32_t)strtoul(e, NULL, 16); int32_t w = 0, h = 0, f = 0; bt(0x0DE1, id);
      gl_(0x0DE1, 0, 0x1000, &w); gl_(0x0DE1, 0, 0x1001, &h); gl_(0x0DE1, 0, 0x1003, &f);
      fprintf(stderr, "[tl] texture 0x%x: %dx%d internal format 0x%x\n", id, w, h, f);
      if (w > 0 && h > 0) { unsigned char *px = malloc((size_t)w * h * 3); gt(0x0DE1, 0, 0x1907, 0x1401, px);
        char p[64]; snprintf(p, sizeof p, "/tmp/gltex_%x.ppm", id); FILE *o = fopen(p, "wb"); fprintf(o, "P6\n%d %d\n255\n", w, h); fwrite(px, 1, (size_t)w * h * 3, o); fclose(o); free(px); }
      e = strchr(e, ','); if (e) e++; }
  }
  { static long tf = -2; if (tf == -2) { const char *e = getenv("TL_TRACE_FRAME"); tf = e ? atol(e) : -1; }
    if (tf > 0 && (long)n == tf) { extern int tl_trace; tl_trace = 1; } }
  { extern double tl_now(void); extern void tl_perf_frame(double, double, double);
    double t_in = (double)t.tv_sec + t.tv_nsec / 1e9; fb_present(); double t_shown = tl_now();
    plat_swap(); tl_perf_frame(t_in, t_shown, tl_now()); }
  fb_after_swap();
  RET(1);
}

/* ---- CGL / AGL / CoreGraphics displays: one real window and context stand in for all of them --- */
B(gl_nop) { RET(0); }
static uint32_t fake_obj(void) { uint32_t o = g_malloc(64); memset(P(o), 0, 64); return o; }
static uint32_t cur_ctx;
B(cg_One) { RET(1); }
/* fsaa_req: declared with the framebuffer code */
static void pf_attribs(uint32_t a) {   /* CGL/AGL attribute lists: kCGLPFASamples / AGL_SAMPLES_ARB = 56, followed by the count */
  if (!a) return;
  /* attributes that carry a value; the value may be 0, so the list can't simply be read up to the first 0 */
  static const uint8_t valued[] = {7, 8, 11, 12, 13, 14, 55, 56, 70, 84, 128};
  for (int i = 0; i < 64; i++) {
    uint32_t t = rd32(a + 4 * i); if (t == 0) break;
    int has = 0; for (unsigned k = 0; k < sizeof valued; k++) if (t == valued[k]) has = 1;
    if (!has) continue;
    uint32_t v = rd32(a + 4 * i + 4); i++;
    /* In full screen the game asks for 1 sample buffer (55) with 2 samples (56). For a window it puts the 2 in the
       wrong place, asking for "2 sample buffers" and no samples: read that as it was meant. */
    if (t == 56) fsaa_req = (int)v; else if (t == 55 && v > 1) fsaa_req = (int)v;
  }
}
B(cgl_ChoosePixelFormat) { pf_attribs(ARG(0)); wr32(ARG(1), fake_obj()); if (ARG(2)) wr32(ARG(2), 1); RET(0); }
B(cgl_CreateContext) { ensure_window(); wr32(ARG(2), fake_obj()); RET(0); }
B(cgl_SetCurrentContext) { cur_ctx = ARG(0); RET(0); }
B(cgl_GetCurrentContext) { RET(cur_ctx); }
B(cgl_QueryRendererInfo) { wr32(ARG(1), fake_obj()); if (ARG(2)) wr32(ARG(2), 1); RET(0); }
B(cgl_DescribeRenderer) {   /* (info, index, prop, GLint *value) */
  uint32_t p = ARG(2), v = 0;
  if (p == 73 /* kCGLRPAccelerated */ || p == 76 /* kCGLRPCompliant */) v = 1;
  else if (p == 120 /* kCGLRPVideoMemory */ || p == 121 /* kCGLRPTextureMemory */) v = 512u << 20;
  else if (p == 70 /* kCGLRPRendererID */) v = 0x24000;
  else if (p == 77 /* kCGLRPDisplayMask */) v = 1;
  wr32(ARG(3), v); RET(0);
}
B(cgl_SetFullScreen) { ensure_window(); plat_game_mode(1); RET(0); }
B(cgl_SetParameter) {   /* CGLSetParameter(ctx, pname, const GLint *values): only the swap interval (vsync) matters here */
  if (ARG(1) == 222 && ARG(2)) { ensure_window(); plat_set_swap_interval((int)rd32(ARG(2))); }
  RET(0); }
B(cgl_ErrorString) { static uint32_t s; if (!s) { s = g_malloc(16); strcpy(P(s), "CGL error"); } RET(s); }
B(agl_ChoosePixelFormat) { pf_attribs(ARG(2)); RET(fake_obj()); }
B(agl_CreateContext) { ensure_window(); RET(fake_obj()); }
B(agl_True) { RET(1); }
B(agl_SetCurrentContext) { cur_ctx = ARG(0); RET(1); }
B(agl_GetCurrentContext) { RET(cur_ctx); }
B(agl_GetCGLContext) { wr32(ARG(1), fake_obj()); RET(1); }
B(cg_HideCursor) { plat_show_cursor(0); RET(0); }
B(cg_ShowCursor) { plat_show_cursor(1); RET(0); }

static const struct { const char *name; BridgeFn fn; } TG[] = {
  {"_glGetString", gl_GetString}, {"_gluErrorString", glu_ErrorString}, {"_gluOrtho2D", glu_Ortho2D},
  {"_gluBuild2DMipmaps", glu_Build2DMipmaps}, {"_gluBuild1DMipmaps", glu_Build1DMipmaps},
  {"_CGLFlushDrawable", gl_swap}, {"_aglSwapBuffers", gl_swap},
  {"_CGDisplayIDToOpenGLDisplayMask", cg_One}, {"_CGDisplayCapture", gl_nop}, {"_CGReleaseAllDisplays", gl_nop},
  {"_CGAcquireDisplayFadeReservation", gl_nop}, {"_CGReleaseDisplayFadeReservation", gl_nop}, {"_CGDisplayFade", gl_nop},
  {"_CGDisplaySwitchToMode", gl_nop}, {"_CGDisplayHideCursor", cg_HideCursor}, {"_CGDisplayShowCursor", cg_ShowCursor},
  {"_CGLChoosePixelFormat", cgl_ChoosePixelFormat}, {"_CGLCreateContext", cgl_CreateContext},
  {"_CGLSetCurrentContext", cgl_SetCurrentContext}, {"_CGLGetCurrentContext", cgl_GetCurrentContext},
  {"_CGLQueryRendererInfo", cgl_QueryRendererInfo}, {"_CGLDescribeRenderer", cgl_DescribeRenderer},
  {"_CGLErrorString", cgl_ErrorString}, {"_CGLSetFullScreen", cgl_SetFullScreen}, {"_CGLSetParameter", cgl_SetParameter},
  {"_aglChoosePixelFormat", agl_ChoosePixelFormat}, {"_aglCreateContext", agl_CreateContext},
  {"_aglSetCurrentContext", agl_SetCurrentContext}, {"_aglGetCurrentContext", agl_GetCurrentContext},
  {"_aglGetCGLContext", agl_GetCGLContext}, {"_aglSetDrawable", agl_True}, {"_aglEnable", agl_True},
  {"_aglSetInteger", agl_True}, {"_aglCreatePBuffer", agl_True}, {"_aglSetPBuffer", agl_True}, {"_aglDestroyPBuffer", agl_True}, {"_aglDestroyPixelFormat", agl_True},
};
static const struct { const char *name; BridgeFn fn; } TB[] = {   /* buffer objects, under every name they go by */
  {"glGenBuffersARB", gl_GenBuffers}, {"glGenBuffers", gl_GenBuffers}, {"glBindBufferARB", gl_BindBuffer}, {"glBindBuffer", gl_BindBuffer},
  {"glBufferDataARB", gl_BufferData}, {"glBufferData", gl_BufferData}, {"glBufferSubDataARB", gl_BufferSubData},
  {"glBufferSubData", gl_BufferSubData}, {"glGetBufferSubDataARB", gl_GetBufferSubData}, {"glGetBufferSubData", gl_GetBufferSubData},
  {"glMapBufferARB", gl_MapBuffer}, {"glMapBuffer", gl_MapBuffer}, {"glUnmapBufferARB", gl_UnmapBuffer}, {"glUnmapBuffer", gl_UnmapBuffer},
  {"glDeleteBuffersARB", gl_DeleteBuffers}, {"glDeleteBuffers", gl_DeleteBuffers},
};
static BridgeFn find_gl(const char *n) {   /* n without the leading underscore */
  for (size_t i = 0; i < sizeof TFL / sizeof TFL[0]; i++) if (!strcmp(TFL[i].name, n)) return TFL[i].fn;
  for (size_t i = 0; i < sizeof TB / sizeof TB[0]; i++) if (!strcmp(TB[i].name, n)) return TB[i].fn;
  for (size_t i = 0; i < sizeof GLGEN / sizeof GLGEN[0]; i++) if (!strcmp(GLGEN[i].name, n)) return GLGEN[i].fn;
  return NULL;
}
static void gl_unknown(void) {   /* an OpenGL function the driver has but the bridge doesn't translate yet */
  extern const char *tl_cb_current; static const char *seen[256]; static int nseen;
  for (int i = 0; i < nseen; i++) if (seen[i] == tl_cb_current) { RET(0); return; }
  if (nseen < 256) seen[nseen++] = tl_cb_current;
  fprintf(stderr, "[tl] GL: %s is not translated yet; ignored\n", tl_cb_current ? tl_cb_current : "?");
  RET(0);
}
BridgeFn bridge_lookup_gl(const char *name) {
  for (size_t i = 0; i < sizeof TG / sizeof TG[0]; i++) if (!strcmp(TG[i].name, name)) return TG[i].fn;
  if (name[0] == '_') { BridgeFn f = find_gl(name + 1); if (f) return f; }
  if (!strncmp(name, "_gl", 3) || !strncmp(name, "_agl", 4) || !strncmp(name, "_CGL", 4)) return gl_unknown;
  return NULL;
}
uint32_t tl_gl_proc_address(const char *name) {   /* name without the leading underscore */
  BridgeFn f = find_gl(name);
  if (!f) { char u[256]; snprintf(u, sizeof u, "_%s", name); f = bridge_lookup_gl(u); }
  return tl_cb_addr(f ? f : gl_unknown, name);
}

/* dyld's old symbol API, used by GLEW to find GL entry points (see gl_null.c) */
static uint32_t gl_image;
B(ns_AddImage) { if (!gl_image) { gl_image = g_malloc(8); wr32(gl_image, 0x474c494d); } RET(strstr(P(ARG(0)), "OpenGL") ? gl_image : 0); }
static int have_gl(const char *n) { return find_gl(n) != NULL || (!getenv("TL_GL_STRICT") && plat_getproc(n) != NULL); }   /* GLEW sees what the driver offers */
B(ns_LookupSymbolInImage) { const char *n = P(ARG(1)); RET(ARG(0) == gl_image && n[0] == '_' && have_gl(n + 1) ? tl_gl_proc_address(n + 1) : 0); }
B(ns_AddressOfSymbol) { RET(ARG(0)); }
B(ns_IsSymbolNameDefined) { const char *n = P(ARG(0)); RET(n[0] == '_' && have_gl(n + 1)); }
B(ns_LookupAndBindSymbol) { const char *n = P(ARG(0)); RET(n[0] == '_' && have_gl(n + 1) ? tl_gl_proc_address(n + 1) : 0); }
static const struct { const char *name; BridgeFn fn; } TN[] = {
  {"_NSAddImage", ns_AddImage}, {"_NSLookupSymbolInImage", ns_LookupSymbolInImage}, {"_NSAddressOfSymbol", ns_AddressOfSymbol},
  {"_NSIsSymbolNameDefined", ns_IsSymbolNameDefined}, {"_NSLookupAndBindSymbol", ns_LookupAndBindSymbol},
};
BridgeFn bridge_lookup_ns(const char *name) {
  for (size_t i = 0; i < sizeof TN / sizeof TN[0]; i++) if (!strcmp(TN[i].name, name)) return TN[i].fn;
  return NULL;
}

int tl_window_open(void) { return opened; }
