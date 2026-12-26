/* Bridge: headless Carbon / CoreGraphics / process layer. Windows are records (bounds + properties),
   the event loop reports "no events", the display is 1280x800x32, and alerts are printed to stderr so
   the game's own error messages are visible. This is enough to drive start-up logic without a screen;
   the real windowing (AppKit + OpenGL) replaces it when running on the Mac. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imports.h"
#include "rt_bridge.h"
#define B(name) static void name(void)

static const char *cfs(uint32_t o) { return o ? P(rd32(o + 8)) : "(null)"; }   /* CFString text */
enum { W_MAX = 64 };
static struct { uint32_t ref; int16_t t, l, b, r; uint32_t pc[32], tag[32], val[32]; int np; } win[W_MAX];
static int nwin;

B(b_CreateNibReference) { if (tl_trace) fprintf(stderr, "[tl]    nib \"%s\"\n", cfs(ARG(0))); wr32(ARG(1), 0x4e494221); RET(0); }
B(b_SetMenuBarFromNib) { RET(0); }
B(b_NSApplicationLoad) { RET(1); }
B(b_GetCurrentProcess) { wr32(ARG(0), 0); wr32(ARG(0) + 4, 2); RET(0); }
B(b_SameProcess) { MEM[ARG(2)] = rd32(ARG(0) + 4) == rd32(ARG(1) + 4); RET(0); }
B(b_Zero) { RET(0); }
B(b_One) { RET(1); }
B(b_Arg0) { RET(ARG(0)); }
/* the screen in real pixels (on a Retina Mac, twice its size in points): the game won't offer
   resolutions larger than the screen, so this lets it draw at the panel's full sharpness */
static void screen_px(int *w, int *h) { extern void plat_screen_pixels(int *, int *); plat_screen_pixels(w, h); if (*w < 800 || *h < 600) { *w = 1280; *h = 800; } }
B(b_CGDisplayPixelsWide) { int w, h; screen_px(&w, &h); RET((uint32_t)w); }
B(b_CGDisplayPixelsHigh) { int w, h; screen_px(&w, &h); RET((uint32_t)h); }
B(b_CGDisplayBitsPerPixel) { RET(32); }
B(b_CGDisplayBounds) {   /* CGRect returned through a hidden pointer */
  int w, h; screen_px(&w, &h); float r[4] = {0, 0, (float)w, (float)h}; memcpy(P(ARG(0)), r, 16); RET(ARG(0)); set_ESP(ESP() + 4); }
static uint32_t fake_target;
B(b_Target) { RET(fake_target); }
B(b_InstallEventHandler) {
  if (getenv("TL_EVLOG")) { fprintf(stderr, "[ev] handler 0x%x target 0x%x user 0x%x:", ARG(1), ARG(0), ARG(4));
    for (uint32_t k = 0; k < ARG(2); k++) { uint32_t c = rd32(ARG(3) + 8 * k); fprintf(stderr, " %c%c%c%c/%u", c >> 24, c >> 16, c >> 8, c, rd32(ARG(3) + 8 * k + 4)); }
    fprintf(stderr, "\n"); }
  if (ARG(5)) wr32(ARG(5), 0x45564831); RET(0); }
B(b_ReceiveNextEvent) { RET((uint32_t)-9875); }           /* eventLoopTimedOutErr: nothing pending */
B(b_GetKeys) { memset(P(ARG(0)), 0, 16); }
B(b_GetGlobalMouse) { wr32(ARG(0), 0); }
B(b_CreateNewWindow) {   /* (WindowClass, attributes, const Rect *bounds, WindowRef *out) */
  if (nwin >= W_MAX) { RET((uint32_t)-108); return; }
  uint32_t ref = g_malloc(64), r = ARG(2); memset(P(ref), 0, 64);
  int16_t v[4]; memcpy(v, P(r), 8);
  win[nwin].ref = ref; win[nwin].t = v[0]; win[nwin].l = v[1]; win[nwin].b = v[2]; win[nwin].r = v[3]; nwin++;
  fprintf(stderr, "[tl] game created a window: %d x %d (class %u)\n", v[3] - v[1], v[2] - v[0], ARG(0));
  { extern int tl_game_w, tl_game_h; if (v[3] - v[1] >= 320 && v[2] - v[0] >= 200) { tl_game_w = v[3] - v[1]; tl_game_h = v[2] - v[0]; } }
  { extern int tl_window_open(void); extern void plat_set_fullscreen(int); if (ARG(0) == 6 && tl_window_open()) plat_set_fullscreen(0); }
  wr32(ARG(3), ref); RET(0);
}
static int wfind(uint32_t ref) { for (int i = 0; i < nwin; i++) if (win[i].ref == ref) return i; return -1; }
B(b_GetWindowBounds) { int i = wfind(ARG(0)); int16_t v[4] = {0, 0, 600, 800};
  if (i >= 0) { v[0] = win[i].t; v[1] = win[i].l; v[2] = win[i].b; v[3] = win[i].r; } memcpy(P(ARG(2)), v, 8); RET(0); }
B(b_SizeWindow) {   /* (window, short width, short height, Boolean update): the game changed its resolution */
  int i = wfind(ARG(0)); int w = (int16_t)ARG(1), h = (int16_t)ARG(2);
  int16_t prev[4] = {0, 0, 0, 0}, cur[4];
  if (i >= 0) { prev[0] = win[i].t; prev[1] = win[i].l; prev[2] = win[i].b; prev[3] = win[i].r;
                win[i].r = (int16_t)(win[i].l + w); win[i].b = (int16_t)(win[i].t + h); }
  { extern int tl_game_w, tl_game_h; if (w >= 320 && h >= 200) { tl_game_w = w; tl_game_h = h; } }
  fprintf(stderr, "[tl] game resized its window: %d x %d\n", w, h);
  cur[0] = prev[0]; cur[1] = prev[1]; cur[2] = (int16_t)(prev[0] + h); cur[3] = (int16_t)(prev[1] + w);
  { extern void tl_window_bounds_changed(uint32_t, const int16_t *, const int16_t *); tl_window_bounds_changed(ARG(0), prev, cur); }
}
B(b_IsValidWindowPtr) { RET(wfind(ARG(0)) >= 0); }
B(b_FrontNonFloatingWindow) { RET(nwin ? win[nwin - 1].ref : 0); }
B(b_SetWindowProperty) {   /* (window, creator, tag, size, const void *buffer) */
  int i = wfind(ARG(0)); if (i < 0 || win[i].np >= 32) { RET((uint32_t)-5600); return; }
  int k = win[i].np++; win[i].pc[k] = ARG(1); win[i].tag[k] = ARG(2); win[i].val[k] = ARG(3) >= 4 ? rd32(ARG(4)) : 0; RET(0); }
B(b_GetWindowProperty) {   /* (window, creator, tag, size, UInt32 *actual, void *buffer) */
  int i = wfind(ARG(0));
  if (i >= 0) for (int k = 0; k < win[i].np; k++) if (win[i].pc[k] == ARG(1) && win[i].tag[k] == ARG(2)) {
    if (ARG(4)) wr32(ARG(4), 4); if (ARG(5) && ARG(3) >= 4) wr32(ARG(5), win[i].val[k]); RET(0); return; }
  RET((uint32_t)-5604);
}
B(b_CreateStandardAlert) {   /* (type, CFString error, CFString explanation, param, DialogRef *out) */
  fprintf(stderr, "\n[tl] *** GAME ALERT: %s\n[tl]     %s\n", cfs(ARG(1)), ARG(2) ? cfs(ARG(2)) : "");
  if (ARG(4)) wr32(ARG(4), 0x414c5254); RET(0); }
B(b_StandardAlert) {   /* (type, ConstStr255Param error, explanation, param, SInt16 *itemHit): Pascal strings */
  char a[256] = "", b[256] = ""; if (ARG(1)) { memcpy(a, P(ARG(1) + 1), MEM[ARG(1)]); a[MEM[ARG(1)]] = 0; }
  if (ARG(2)) { memcpy(b, P(ARG(2) + 1), MEM[ARG(2)]); b[MEM[ARG(2)]] = 0; }
  fprintf(stderr, "\n[tl] *** GAME ALERT: %s\n[tl]     %s\n", a, b);
  if (ARG(4)) { int16_t one = 1; memcpy(P(ARG(4)), &one, 2); } RET(0); }
B(b_RunStandardAlert) { if (ARG(2)) { int16_t one = 1; memcpy(P(ARG(2)), &one, 2); } RET(0); }
B(b_objc_msgSend) {
  const char *sel = ARG(1) ? P(ARG(1)) : "?";
  if (tl_trace) fprintf(stderr, "[tl]    objc_msgSend(0x%x, \"%s\") -> nil (headless)\n", ARG(0), sel);
  RET(0); }
B(b_objc_msgSend_stret) { RET(ARG(0)); set_ESP(ESP() + 4); }


/* ---- the rest of what Ogre's window code and the game call (window title, views, clipboard) ---- */
B(b_SetWindowTitleWithCFString) { extern void plat_set_title(const char *); plat_set_title(cfs(ARG(1))); RET(0); }
B(b_HIViewGetRoot) { RET(ARG(0) ? ARG(0) + 0x100 : 0); }                       /* a view handle derived from the window */
B(b_HIViewFindByID) { if (ARG(3)) wr32(ARG(3), ARG(0) ? ARG(0) + 0x200 : 0x56494557); RET(0); }   /* (root, HIViewID{sig,id} by value, HIViewRef *out) */
B(b_HIViewGetWindow) { uint32_t v = ARG(0); RET(v >= 0x200 ? v - 0x200 : (nwin ? win[nwin - 1].ref : 0)); }
static void game_size(int *w, int *h) { extern int tl_game_w, tl_game_h; *w = tl_game_w > 0 ? tl_game_w : 800; *h = tl_game_h > 0 ? tl_game_h : 600; }
B(b_HIViewGetBounds) { int w, h; game_size(&w, &h); float r[4] = {0, 0, (float)w, (float)h}; if (ARG(1)) memcpy(P(ARG(1)), r, 16); RET(0); }
B(b_GetControlBounds) { int w, h; game_size(&w, &h); int16_t v[4] = {0, 0, (int16_t)h, (int16_t)w}; if (ARG(1)) memcpy(P(ARG(1)), v, 8); RET(ARG(1)); }
B(b_HIViewConvertRect) { RET(0); }                                               /* one window, one view: same coordinates */
B(b_GetWindowPort) { RET(ARG(0) ? ARG(0) + 0x300 : 0); }
B(b_MoveWindow) { int i = wfind(ARG(0)); if (i >= 0) { int16_t w = win[i].r - win[i].l, h = win[i].b - win[i].t;
  win[i].l = (int16_t)ARG(1); win[i].t = (int16_t)ARG(2); win[i].r = win[i].l + w; win[i].b = win[i].t + h; } }
/* clipboard: UTILITIES::SetClipBoardText puts UTF-16 text on the general pasteboard */
B(b_NotFound) { RET((uint32_t)-43); }   /* fnfErr: Mac system fonts / QuickTime images are not offered */
B(b_PasteboardCreate) { if (ARG(1)) wr32(ARG(1), 0x50425244); RET(0); }
B(b_PasteboardPutItemFlavor) {   /* (pasteboard, itemID, CFString flavorType, CFData data, flags) */
  uint32_t d = ARG(3); if (!d) { RET(0); return; }
  uint32_t n = rd32(d + 4) / 2; const uint8_t *u = (const uint8_t *)P(d + 12);
  char *o = malloc(n * 3 + 1), *q = o;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t c = u[2 * i] | (u[2 * i + 1] << 8);
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) { uint32_t c2 = u[2 * i + 2] | (u[2 * i + 3] << 8); c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i++; }
    if (c < 0x80) *q++ = (char)c; else if (c < 0x800) { *q++ = (char)(0xC0 | c >> 6); *q++ = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { *q++ = (char)(0xE0 | c >> 12); *q++ = (char)(0x80 | ((c >> 6) & 63)); *q++ = (char)(0x80 | (c & 63)); }
    else { *q++ = (char)(0xF0 | c >> 18); *q++ = (char)(0x80 | ((c >> 12) & 63)); *q++ = (char)(0x80 | ((c >> 6) & 63)); *q++ = (char)(0x80 | (c & 63)); }
  }
  *q = 0; { extern void plat_set_clipboard(const char *); plat_set_clipboard(o); } free(o); RET(0);
}

static const struct { const char *name; BridgeFn fn; } TC[] = {
  {"_SetWindowTitleWithCFString", b_SetWindowTitleWithCFString}, {"_HIViewGetRoot", b_HIViewGetRoot}, {"_HIViewFindByID", b_HIViewFindByID},
  {"_HIViewGetWindow", b_HIViewGetWindow}, {"_HIViewGetBounds", b_HIViewGetBounds}, {"_GetControlBounds", b_GetControlBounds},
  {"_HIViewConvertRect", b_HIViewConvertRect}, {"_GetWindowPort", b_GetWindowPort}, {"_MoveWindow", b_MoveWindow},
  {"_ShowWindow", b_Zero}, {"_SetThemeWindowBackground", b_Zero}, {"_InstallStandardEventHandler", b_Zero}, {"_RemoveEventHandler", b_Zero},
  {"_GetGraphicsImporterForFile", b_NotFound}, {"_GraphicsImportGetAsPicture", b_NotFound}, {"_ATSFontFindFromName", b_Zero},
  {"_ATSFontGetFileSpecification", b_NotFound}, {"_FSGetForkCBInfo", b_NotFound}, {"_FSpMakeFSRef", b_NotFound}, {"_GetResInfo", b_Zero},
  {"_GetControlOwner", b_HIViewGetWindow}, {"_PasteboardCreate", b_PasteboardCreate}, {"_PasteboardPutItemFlavor", b_PasteboardPutItemFlavor},
  {"_CreateNibReference", b_CreateNibReference}, {"_SetMenuBarFromNib", b_SetMenuBarFromNib}, {"_DrawMenuBar", b_Zero},
  {"_NSApplicationLoad", b_NSApplicationLoad}, {"_GetCurrentProcess", b_GetCurrentProcess}, {"_GetFrontProcess", b_GetCurrentProcess},
  {"_SameProcess", b_SameProcess}, {"_SetFrontProcess", b_Zero}, {"_TransformProcessType", b_Zero},
  {"_CGMainDisplayID", b_One}, {"_CGDisplayPixelsWide", b_CGDisplayPixelsWide}, {"_CGDisplayPixelsHigh", b_CGDisplayPixelsHigh},
  {"_CGDisplayBitsPerPixel", b_CGDisplayBitsPerPixel}, {"_CGDisplayBounds", b_CGDisplayBounds}, {"_CGCursorIsVisible", b_One},
  {"_CGDisplayHideCursor", b_Zero}, {"_CGDisplayShowCursor", b_Zero},
  {"_GetApplicationEventTarget", b_Target}, {"_GetEventDispatcherTarget", b_Target}, {"_GetWindowEventTarget", b_Target},
  {"_NewEventHandlerUPP", b_Arg0}, {"_InstallEventHandler", b_InstallEventHandler}, {"_ReceiveNextEvent", b_ReceiveNextEvent},
  {"_SendEventToEventTarget", b_Zero}, {"_ReleaseEvent", b_Zero}, {"_GetKeys", b_GetKeys}, {"_GetCurrentButtonState", b_Zero},
  {"_GetGlobalMouse", b_GetGlobalMouse}, {"_CreateNewWindow", b_CreateNewWindow}, {"_GetWindowBounds", b_GetWindowBounds}, {"_SizeWindow", b_SizeWindow},
  {"_IsValidWindowPtr", b_IsValidWindowPtr}, {"_FrontNonFloatingWindow", b_FrontNonFloatingWindow},
  {"_SetWindowProperty", b_SetWindowProperty}, {"_GetWindowProperty", b_GetWindowProperty},
  {"_HideWindow", b_Zero}, {"_SelectWindow", b_Zero}, {"_DisposeWindow", b_Zero}, {"_RepositionWindow", b_Zero},
  {"_CollapseWindow", b_Zero}, {"_GetWindowRegion", b_Zero}, {"_CreateMouseTrackingRegion", b_Zero}, {"_SetThemeCursor", b_Zero},
  {"_SetWindowPic", b_Zero}, {"_NewRgn", b_One}, {"_PtInRect", b_Zero},
  {"_CreateStandardAlert", b_CreateStandardAlert}, {"_StandardAlert", b_StandardAlert}, {"_RunStandardAlert", b_RunStandardAlert},
  {"_QuitAppModalLoopForWindow", b_Zero}, {"_GetControlValue", b_Zero}, {"_SetControlValue", b_Zero},
  {"_objc_msgSend", b_objc_msgSend}, {"_objc_msgSendSuper", b_objc_msgSend}, {"_objc_msgSend_stret", b_objc_msgSend_stret},
};
BridgeFn bridge_lookup_carbon(const char *name) {
  for (size_t i = 0; i < sizeof TC / sizeof TC[0]; i++) if (!strcmp(TC[i].name, name)) return TC[i].fn;
  return NULL;
}
void bridge_init_carbon(void) { fake_target = g_malloc(16); }
