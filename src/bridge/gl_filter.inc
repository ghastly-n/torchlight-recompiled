/* The game sets the same OpenGL state over and over: thousands of texture-unit switches and texture options a
   frame, nearly all to what they already are. These versions remember the state and pass on only changes.
   Which texture unit is current is passed on only when another call is about to depend on it (GLSYNC).
   TL_NOFILTER=1 passes everything on; TL_CHECKFILTER=1 asks OpenGL, for each call left out, whether the
   remembered value is right. */
enum { UNK = 0x7fffffff, NENV = 16 };
static int32_t fl_env[32][NENV]; static int8_t fl_ucap[32][8], fl_cap[0x10000], fl_ccap[0x10000], fl_cuc[32];
static uint32_t fl_gen[32][4], fl_mm, fl_poly[2]; static int32_t (*fl_tp)[6]; static uint32_t fl_ntp;
static int fl_on = -1, fl_check, fl_list; static unsigned long fl_skipped, fl_bad, fl_checked; static float fl_maxaniso = -1;
static void fl_rect_unknown(void);
static void fl_forget(void) {
  for (int i = 0; i < 32; i++) for (int k = 0; k < NENV; k++) fl_env[i][k] = UNK;
  memset(fl_ucap, -1, sizeof fl_ucap); memset(fl_cap, -1, sizeof fl_cap); memset(fl_ccap, -1, sizeof fl_ccap); memset(fl_cuc, -1, sizeof fl_cuc);
  memset(fl_gen, 0, sizeof fl_gen); fl_rect_unknown(); fl_mm = fl_poly[0] = fl_poly[1] = 0;
}
static void fl_known_off(uint32_t cap) { fl_cap[cap] = 0; }   /* the bridge itself switched it off */
static void fl_report(void) { if (fl_check) fprintf(stderr, "[filter] %lu calls left out, %lu checked with OpenGL, %lu wrong\n", fl_skipped, fl_checked, fl_bad); }
static int fl_init(void) { fl_on = getenv("TL_NOFILTER") == NULL; fl_check = getenv("TL_CHECKFILTER") != NULL; fl_forget(); atexit(fl_report); return fl_on; }
static inline int fl_use(void) { return __builtin_expect(fl_on < 0, 0) ? fl_init() : fl_on && !fl_list; }
static void fl_verify(const char *what, uint32_t a, double mine, double theirs) {
  fl_checked++; if (fabs(mine - theirs) > 1e-4 && fl_bad++ < 30) fprintf(stderr, "[filter] %s 0x%x on unit %u: remembered %g, OpenGL says %g\n", what, a, tex_unit, mine, theirs); }
#define GLF(ret, name, args) static ret (*p_) args; if (!p_) p_ = (ret (*) args)gl_need(name)
static int env_slot(uint32_t p) {
  switch (p) { case 0x2200: return 0; case 0x8571: return 1; case 0x8572: return 2; case 0x8573: return 3; case 0x0D1C: return 4;
    case 0x8580: case 0x8581: case 0x8582: return 5 + (int)(p - 0x8580); case 0x8588: case 0x8589: case 0x858A: return 8 + (int)(p - 0x8588);
    case 0x8590: case 0x8591: case 0x8592: return 11 + (int)(p - 0x8590); case 0x8598: return 14; case 0x8599: return 15; }
  return -1;
}
static int tcap_slot(uint32_t c) { switch (c) { case 0x0DE0: return 0; case 0x0DE1: return 1; case 0x806F: return 2; case 0x8513: return 3; case 0x0C60: case 0x0C61: case 0x0C62: case 0x0C63: return 4 + (int)(c - 0x0C60); } return -1; }

static void f_ActiveTexture(void) {
  uint32_t u = ARG(0) - 0x84C0; if (!fl_use() || u >= 32) { g_glActiveTextureARB(); want_unit = real_unit = tex_unit; return; }
  want_unit = tex_unit = u;
}
static void f_ClientActiveTexture(void) {
  uint32_t u = ARG(0) - 0x84C0; if (!fl_use() || u >= 32) { g_glClientActiveTextureARB(); want_cunit = real_cunit = u & 31; return; }
  want_cunit = u;
}
static void f_TexEnvi(void) {
  int k; if (!fl_use() || ARG(0) != 0x2300 || (k = env_slot(ARG(1))) < 0) { g_glTexEnvi(); return; }
  int32_t v = (int32_t)ARG(2), *s = &fl_env[tex_unit][k];
  if (*s == v) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(void, "glGetTexEnviv", (uint32_t, uint32_t, int32_t *)); int32_t g = -1; p_(0x2300, ARG(1), &g); fl_verify("texture option", ARG(1), v, g); } return; }
  *s = v; g_glTexEnvi();
}
static void f_TexEnvf(void) {   /* the scales are given as floats: 1, 2 or 4 */
  int k = ARG(0) == 0x2300 ? env_slot(ARG(1)) : -1; float v = ARGF(2);
  if (!fl_use() || k < 0) { g_glTexEnvf(); return; }
  int32_t *s = &fl_env[tex_unit][k]; if (v == (float)(int32_t)v && *s == (int32_t)v) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(void, "glGetTexEnvfv", (uint32_t, uint32_t, float *)); float g = -1; p_(0x2300, ARG(1), &g); fl_verify("texture scale", ARG(1), v, g); } return; }
  *s = v == (float)(int32_t)v ? (int32_t)v : UNK; g_glTexEnvf();
}
static void f_TexEnvfv(void) { int k = ARG(0) == 0x2300 ? env_slot(ARG(1)) : -1; if (k >= 0 && fl_on > 0) fl_env[tex_unit][k] = UNK; g_glTexEnvfv(); }
static void enable(int on) {
  uint32_t c = ARG(0); int t = tcap_slot(c); int8_t *s = t >= 0 ? &fl_ucap[tex_unit][t] : &fl_cap[c & 0xffff];
  if (fl_use() && c < 0x10000) {
    if (*s == on) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(uint8_t, "glIsEnabled", (uint32_t)); fl_verify("switch", c, on, p_(c) != 0); } return; }
    *s = (int8_t)on;
  }
  if (on) g_glEnable(); else g_glDisable();
}
static void f_Enable(void) { enable(1); }
static void f_Disable(void) { enable(0); }
static void f_IsEnabled(void) {
  uint32_t c = ARG(0); int t = tcap_slot(c); int8_t s = !fl_use() || c >= 0x10000 ? -1 : t >= 0 ? fl_ucap[tex_unit][t] : fl_cap[c];
  if (s >= 0 && !fl_check) { RET((uint32_t)s); return; } g_glIsEnabled(); }
static void client(int on) {
  uint32_t c = ARG(0); int8_t *s = c == 0x8078 ? &fl_cuc[want_cunit] : &fl_ccap[c & 0xffff];
  if (fl_use() && c < 0x10000) {
    if (*s == on) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(uint8_t, "glIsEnabled", (uint32_t)); fl_verify("array switch", c, on, p_(c) != 0); } return; }
    *s = (int8_t)on;
  }
  if (on) g_glEnableClientState(); else g_glDisableClientState();
}
static void f_EnableClientState(void) { client(1); }
static void f_DisableClientState(void) { client(0); }
static void f_TexGeni(void) {
  uint32_t k = ARG(0) - 0x2000; if (!fl_use() || k > 3 || ARG(1) != 0x2500) { g_glTexGeni(); return; }
  uint32_t *s = &fl_gen[tex_unit][k];
  if (*s == ARG(2)) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(void, "glGetTexGeniv", (uint32_t, uint32_t, int32_t *)); int32_t g = -1; p_(ARG(0), 0x2500, &g); fl_verify("texture coordinates", ARG(0), *s, g); } return; }
  *s = ARG(2); g_glTexGeni();
}
static void f_TexGenfv(void) { uint32_t k = ARG(0) - 0x2000; if (k <= 3 && ARG(1) == 0x2500) fl_gen[tex_unit][k] = 0; g_glTexGenfv(); }
static int32_t *tp_of(uint32_t target) {   /* remembered settings of the texture bound here: 5 options and the anisotropy */
  uint32_t id = tex_cur[tex_slot(target)]; if (!id || id > 1000000) return NULL;
  if (id >= fl_ntp) { uint32_t n = id * 2 + 256; fl_tp = realloc(fl_tp, n * sizeof *fl_tp); for (uint32_t i = fl_ntp; i < n; i++) for (int k = 0; k < 6; k++) fl_tp[i][k] = UNK; fl_ntp = n; }
  return fl_tp[id];
}
static int par_slot(uint32_t p) { return p >= 0x2800 && p <= 0x2803 ? (int)(p - 0x2800) : p == 0x8072 ? 4 : -1; }
static void f_TexParameteri(void) {
  int k = par_slot(ARG(1)); int32_t *t;
  if (ARG(1) == 0x84FE && (t = tp_of(ARG(0)))) t[5] = UNK;
  if (!fl_use() || k < 0 || !(t = tp_of(ARG(0)))) { g_glTexParameteri(); return; }
  int32_t v = (int32_t)ARG(2);
  if (t[k] == v) { fl_skipped++; if (fl_check) { GLSYNC(); GLF(void, "glGetTexParameteriv", (uint32_t, uint32_t, int32_t *)); int32_t g = -1; p_(ARG(0), ARG(1), &g); fl_verify("texture setting", ARG(1), v, g); } return; }
  t[k] = v; g_glTexParameteri();
}
static void f_TexParameterf(void) {
  int k = ARG(1) == 0x84FE ? 5 : par_slot(ARG(1)); int32_t *t = tp_of(ARG(0)); if (k >= 0 && t) { t[k] = UNK; if (k == 5) { float f = ARGF(2); memcpy(&t[5], &f, 4); } }
  g_glTexParameterf();
}
static void f_GetTexParameterfv(void) {
  int32_t *t; if (ARG(1) == 0x84FE && fl_use() && (t = tp_of(ARG(0)))) {
    if (t[5] == UNK || fl_check) { int32_t old = t[5]; g_glGetTexParameterfv(); memcpy(&t[5], P(ARG(2)), 4); if (old != UNK) { float a, b; memcpy(&a, &old, 4); memcpy(&b, &t[5], 4); fl_verify("anisotropy", 0x84FE, a, b); } }
    else memcpy(P(ARG(2)), &t[5], 4);
    return; }
  g_glGetTexParameterfv();
}
static void f_GetFloatv(void) {
  if (ARG(0) != 0x84FF) { g_glGetFloatv(); return; }     /* the largest anisotropy the driver allows: never changes */
  if (fl_maxaniso < 0) { g_glGetFloatv(); memcpy(&fl_maxaniso, P(ARG(1)), 4); } else memcpy(P(ARG(1)), &fl_maxaniso, 4);
}
static void f_MatrixMode(void) {
  if (fl_use()) { if (fl_mm == ARG(0)) { fl_skipped++; if (fl_check) { GLF(void, "glGetIntegerv", (uint32_t, int32_t *)); int32_t g = 0; p_(0x0BA0, &g); fl_verify("matrix mode", 0x0BA0, fl_mm, g); } return; } fl_mm = ARG(0); }
  g_glMatrixMode();
}
static void f_PolygonMode(void) {
  uint32_t a = ARG(0), m = ARG(1);
  if (fl_use()) { if ((a == 0x0405 || fl_poly[0] == m) && (a == 0x0404 || fl_poly[1] == m)) { fl_skipped++; return; } if (a != 0x0405) fl_poly[0] = m; if (a != 0x0404) fl_poly[1] = m; }
  g_glPolygonMode();
}
static int32_t fl_rect[2][4]; static int fl_rectok[2];   /* viewport and scissor rectangle, asked for several times a frame */
static void fl_rect_unknown(void) { fl_rectok[0] = fl_rectok[1] = 0; }
static void set_rect(int k) { for (int i = 0; i < 4; i++) fl_rect[k][i] = (int32_t)ARG(i); fl_rectok[k] = !fl_list; }
static void f_Viewport(void) { set_rect(0); g_glViewport(); }
static void f_Scissor(void) { set_rect(1); g_glScissor(); }
static void f_GetIntegerv(void) {
  int k = ARG(0) == 0x0BA2 ? 0 : ARG(0) == 0x0C10 ? 1 : -1;
  if (k < 0 || !fl_use() || !fl_rectok[k]) { g_glGetIntegerv(); if (k >= 0) { memcpy(fl_rect[k], P(ARG(1)), 16); fl_rectok[k] = 1; } return; }
  if (fl_check) { g_glGetIntegerv(); for (int i = 0; i < 4; i++) fl_verify("rectangle", ARG(0), fl_rect[k][i], (int32_t)rd32(ARG(1) + 4 * i)); return; }
  memcpy(P(ARG(1)), fl_rect[k], 16);
}
static void f_DeleteTextures(void) {
  for (int32_t i = 0; i < (int32_t)ARG(0); i++) { uint32_t id = rd32(ARG(1) + 4 * i); if (!id) continue;
    if (id < fl_ntp) for (int k = 0; k < 6; k++) fl_tp[id][k] = UNK;
    for (int u = 0; u < 32; u++) for (int s = 0; s < 8; s++) if (tex_units[u][s] == id) tex_units[u][s] = 0; }
  g_glDeleteTextures();
}
static void f_PopAttrib(void) { g_glPopAttrib(); if (fl_on > 0) fl_forget(); }
static void f_PopClientAttrib(void) { g_glPopClientAttrib(); if (fl_on > 0) fl_forget(); }
static void f_CallList(void) { g_glCallList(); if (fl_on > 0) fl_forget(); }
static void f_NewList(void) { g_glNewList(); fl_list = 1; }
static void f_EndList(void) { g_glEndList(); fl_list = 0; if (fl_on > 0) fl_forget(); }
static const struct { const char *name; BridgeFn fn; } TFL[] = {
  {"glActiveTexture", f_ActiveTexture}, {"glActiveTextureARB", f_ActiveTexture}, {"glClientActiveTexture", f_ClientActiveTexture}, {"glClientActiveTextureARB", f_ClientActiveTexture},
  {"glTexEnvi", f_TexEnvi}, {"glTexEnvf", f_TexEnvf}, {"glTexEnvfv", f_TexEnvfv}, {"glEnable", f_Enable}, {"glDisable", f_Disable}, {"glIsEnabled", f_IsEnabled},
  {"glEnableClientState", f_EnableClientState}, {"glDisableClientState", f_DisableClientState}, {"glTexGeni", f_TexGeni}, {"glTexGenfv", f_TexGenfv},
  {"glTexParameteri", f_TexParameteri}, {"glTexParameterf", f_TexParameterf}, {"glGetTexParameterfv", f_GetTexParameterfv}, {"glGetFloatv", f_GetFloatv}, {"glGetIntegerv", f_GetIntegerv}, {"glViewport", f_Viewport}, {"glScissor", f_Scissor},
  {"glMatrixMode", f_MatrixMode}, {"glPolygonMode", f_PolygonMode}, {"glDeleteTextures", f_DeleteTextures},
  {"glPopAttrib", f_PopAttrib}, {"glPopClientAttrib", f_PopClientAttrib}, {"glCallList", f_CallList}, {"glNewList", f_NewList}, {"glEndList", f_EndList},
};
