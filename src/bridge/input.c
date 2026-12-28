/* Bridge: Carbon events and input polling, on top of the platform layer (plat.h).
   The game installs one Carbon event handler (application, mouse, keyboard and command events), pulls
   events with ReceiveNextEvent, dispatches them with SendEventToEventTarget, and reads them with
   GetEventClass/GetEventKind/GetEventParameter. It also polls GetKeys and GetGlobalMouse.
   TL_INPUT="frame:action;..." injects scripted input for testing (actions: move:x,y  click:x,y
   rclick:x,y  key:code  hold:code  wheel:n). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imports.h"
#include "rt_bridge.h"
#include "plat.h"
#define B(name) static void name(void)
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);

#define FOUR(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
enum { kEventClassWindow = FOUR('w','i','n','d'), kEventClassMouse = FOUR('m','o','u','s'), kEventClassKeyboard = FOUR('k','e','y','b'), kEventClassApplication = FOUR('a','p','p','l'),
       kEventClassCommand = FOUR('c','m','d','s') };
enum { eventLoopTimedOutErr = -9875, eventNotHandledErr = -9874, eventParameterNotFoundErr = -9870 };

/* ---- handlers ------------------------------------------------------------------------------- */
typedef struct { uint32_t handler, user, n, specs[64][2]; } Handler;
static Handler handlers[16]; static int nhandlers;
B(b_InstallEventHandler) {   /* (target, handlerUPP, numTypes, const EventTypeSpec *list, userData, EventHandlerRef *out) */
  if (nhandlers < 16) {
    Handler *h = &handlers[nhandlers++]; h->handler = ARG(1); h->user = ARG(4); h->n = ARG(2) < 64 ? ARG(2) : 64;
    for (uint32_t k = 0; k < h->n; k++) { h->specs[k][0] = rd32(ARG(3) + 8 * k); h->specs[k][1] = rd32(ARG(3) + 8 * k + 4);
      if (getenv("TL_EVLOG")) fprintf(stderr, "[ev] handler 0x%x wants %c%c%c%c/%u\n", h->handler, h->specs[k][0] >> 24, (h->specs[k][0] >> 16) & 255, (h->specs[k][0] >> 8) & 255, h->specs[k][0] & 255, h->specs[k][1]); }
  }
  if (ARG(5)) wr32(ARG(5), 0x45564831 + nhandlers);
  RET(0);
}

/* ---- events: a small record in game memory, the details kept here ------------------------------ */
#define EV_MAGIC 0x54454556u
typedef struct { uint32_t cls, kind; TLEvent e; uint32_t win; int16_t cur[4], prev[4]; } Ev;   /* rects: top, left, bottom, right */
static Ev evs[256]; static int evn;
static uint32_t ev_new(uint32_t cls, uint32_t kind, const TLEvent *e) {
  int slot = evn++ & 255; evs[slot].cls = cls; evs[slot].kind = kind; evs[slot].e = *e;
  uint32_t o = g_malloc(12); wr32(o, EV_MAGIC); wr32(o + 4, (uint32_t)slot); wr32(o + 8, 0);
  return o;
}
static Ev *ev_get(uint32_t o) { return (o && rd32(o) == EV_MAGIC) ? &evs[rd32(o + 4) & 255] : NULL; }

/* scripted input (testing) */
static struct { long frame; char act[16]; float a, b; } script[512]; static int nscript = -1, sidx;
extern unsigned long tl_frame_count(void);
static float sx, sy; static uint32_t buttons_script; static int script_used;
static int held_key = -1;    /* hold:code keeps a key down, hold:-1 lets go */
static int script_event(TLEvent *e) {
  if (nscript < 0) {
    nscript = 0; const char *s = getenv("TL_INPUT");
    while (s && *s && nscript < 512) {
      long f; char act[16]; float a = 0, b = 0; int k = 0;
      if (sscanf(s, "%ld:%15[a-z]:%f,%f%n", &f, act, &a, &b, &k) >= 3 || sscanf(s, "%ld:%15[a-z]:%f%n", &f, act, &a, &k) >= 3) {
        script[nscript].frame = f; strcpy(script[nscript].act, act); script[nscript].a = a; script[nscript].b = b; nscript++;
      }
      s = strchr(s, ';'); if (s) s++;
    }
  }
  static int phase, cphase;   /* a click is a down event, then an up event on a later pull */
  while (sidx < nscript && script[sidx].frame <= (long)tl_frame_count()) {
    script_used = 1;
    memset(e, 0, sizeof *e);
    const char *a = script[sidx].act;
    if (!strcmp(a, "inactive") || !strcmp(a, "active")) { memset(e, 0, sizeof *e); e->kind = a[0] == 'i' ? EV_APP_INACTIVE : EV_APP_ACTIVE; sidx++; return 1; }
    if (!strcmp(a, "hold")) { held_key = (int)script[sidx].a; sidx++; continue; }
    if (!strcmp(a, "move")) { sx = script[sidx].a; sy = script[sidx].b; e->kind = EV_MOUSE_MOVED; e->x = sx; e->y = sy; sidx++; return 1; }
    if (!strcmp(a, "click") || !strcmp(a, "rclick")) {
      e->dx = script[sidx].a - sx; e->dy = script[sidx].b - sy;
      sx = script[sidx].a; sy = script[sidx].b; e->x = sx; e->y = sy; e->button = a[0] == 'r' ? 2 : 1; e->clicks = 1;
      /* like a hand on a mouse: move there, press two frames later, release two frames after that */
      long now = (long)tl_frame_count(), f0 = script[sidx].frame;
      if (cphase == 0) { e->kind = EV_MOUSE_MOVED; e->button = 0; cphase = 1; return 1; }
      if (cphase == 1) { if (now < f0 + 2) return 0; e->kind = EV_MOUSE_DOWN; cphase = 2; buttons_script = 1; return 1; }
      if (now < f0 + 4) return 0;
      e->kind = EV_MOUSE_UP; sidx++; cphase = 0; buttons_script = 0; return 1;
    }
    if (!strcmp(a, "char")) {   /* a typed character: key down + up carrying the character */
      static const char *qwerty = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\0lj'k;\\,/nm.";
      uint32_t c = (uint32_t)script[sidx].a, lc = c | 0x20; const char *p = (lc >= 'a' && lc <= 'z') ? memchr(qwerty, (int)lc, 50) : NULL;
      e->chr = c; e->keycode = p ? (uint32_t)(p - qwerty) : (c == 13 ? 36 : 49); if (c >= 'A' && c <= 'Z') e->mods = 0x200;
      e->kind = phase ? EV_KEY_UP : EV_KEY_DOWN; if (phase) sidx++; phase = !phase; return 1;
    }
    if (!strcmp(a, "key")) { e->keycode = (uint32_t)script[sidx].a; e->kind = phase ? EV_KEY_UP : EV_KEY_DOWN; if (phase) sidx++; phase = !phase; return 1; }
    if (!strcmp(a, "wheel")) { e->kind = EV_MOUSE_WHEEL; e->wheel = (int)script[sidx].a; e->x = sx; e->y = sy; sidx++; return 1; }
    sidx++;
  }
  return 0;
}

B(b_ReceiveNextEvent) {   /* (numTypes, list, double timeout, Boolean pull, EventRef *out) */
  TLEvent e;
  for (;;) {
    if (!script_event(&e) && !plat_next_event(&e)) { RET((uint32_t)eventLoopTimedOutErr); return; }
    uint32_t cls, kind;
    if (e.kind == EV_QUIT) { cls = kEventClassApplication; kind = 3; /* kEventAppQuit */ cls = kEventClassCommand; kind = 1; }
    else if (e.kind == EV_APP_ACTIVE || e.kind == EV_APP_INACTIVE) { cls = kEventClassApplication; kind = e.kind == EV_APP_ACTIVE ? 1 : 2; }   /* kEventAppActivated / Deactivated */
    else if (e.kind < 100) { cls = kEventClassMouse; kind = (uint32_t)e.kind; }
    else if (e.kind == EV_MODIFIERS) { cls = kEventClassKeyboard; kind = 4; }
    else { cls = kEventClassKeyboard; kind = e.kind == EV_KEY_UP ? 3 : e.kind == EV_KEY_REPEAT ? 2 : 1; }
    if (e.kind == EV_QUIT) e.keycode = FOUR('q','u','i','t');
    if (ARG(5)) wr32(ARG(5), ev_new(cls, kind, &e));
    RET(0); return;
  }
}
B(b_SendEventToEventTarget) {   /* (event, target) */
  Ev *ev = ev_get(ARG(0)); uint32_t r = (uint32_t)eventNotHandledErr;
  if (ev) for (int i = 0; i < nhandlers; i++) for (uint32_t k = 0; k < handlers[i].n; k++)
    if (handlers[i].specs[k][0] == ev->cls && handlers[i].specs[k][1] == ev->kind) {
      uint32_t a[3] = {0, ARG(0), handlers[i].user};
      r = bridge_call_game(handlers[i].handler, 3, a);
      if (r != (uint32_t)eventNotHandledErr) { RET(r); return; }
      break;
    }
  RET(r);
}
/* SizeWindow in Carbon tells the window's handlers right away (kEventWindowBoundsChanged): Ogre's window
   then resizes its render target and the game re-lays out its interface for the new resolution */
void tl_window_bounds_changed(uint32_t win, const int16_t prev[4], const int16_t cur[4]) {
  TLEvent e; memset(&e, 0, sizeof e);
  uint32_t o = ev_new(kEventClassWindow, 27, &e); Ev *ev = ev_get(o);
  ev->win = win; memcpy(ev->cur, cur, 8); memcpy(ev->prev, prev, 8);
  for (int i = 0; i < nhandlers; i++) for (uint32_t k = 0; k < handlers[i].n; k++)
    if (handlers[i].specs[k][0] == kEventClassWindow && handlers[i].specs[k][1] == 27) {
      uint32_t a[3] = {0, o, handlers[i].user}; bridge_call_game(handlers[i].handler, 3, a); break;
    }
  wr32(o, 0); g_free(o);
}
B(b_ReleaseEvent) { if (ev_get(ARG(0))) { wr32(ARG(0), 0); g_free(ARG(0)); } }
B(b_GetEventClass) { Ev *ev = ev_get(ARG(0)); RET(ev ? ev->cls : 0); }
B(b_GetEventKind) { Ev *ev = ev_get(ARG(0)); RET(ev ? ev->kind : 0); }
static void put_param(uint32_t outType, uint32_t typ, uint32_t outSize, uint32_t data, const void *v, uint32_t n, uint32_t cap) {
  if (outType) wr32(outType, typ);
  if (outSize) wr32(outSize, n);
  if (data) memcpy(P(data), v, n < cap ? n : cap);
}
B(b_GetEventParameter) {   /* (event, name, desiredType, *actualType, bufferSize, *actualSize, *data) */
  Ev *ev = ev_get(ARG(0)); uint32_t name = ARG(1), want = ARG(2), cap = ARG(4);
  if (!ev) { RET((uint32_t)eventParameterNotFoundErr); return; }
  TLEvent *e = &ev->e;
  switch (name) {
    case FOUR('m','l','o','c'): case FOUR('w','m','o','u'):
      if (want == FOUR('Q','D','p','t')) { int16_t pt[2] = {(int16_t)e->y, (int16_t)e->x}; put_param(ARG(3), want, ARG(5), ARG(6), pt, 4, cap); }
      else { float pt[2] = {e->x, e->y}; put_param(ARG(3), FOUR('h','i','p','t'), ARG(5), ARG(6), pt, 8, cap); }
      break;
    case FOUR('m','d','t','a'):
      if (want == FOUR('Q','D','p','t')) { int16_t pt[2] = {(int16_t)e->dy, (int16_t)e->dx}; put_param(ARG(3), want, ARG(5), ARG(6), pt, 4, cap); }
      else { float pt[2] = {e->dx, e->dy}; put_param(ARG(3), FOUR('h','i','p','t'), ARG(5), ARG(6), pt, 8, cap); }
      break;
    case FOUR('k','m','o','d'): put_param(ARG(3), FOUR('m','a','g','n'), ARG(5), ARG(6), &e->mods, 4, cap); break;
    case FOUR('m','w','d','l'): { int32_t w = e->wheel; put_param(ARG(3), FOUR('l','o','n','g'), ARG(5), ARG(6), &w, 4, cap); break; }
    case FOUR('m','w','a','x'): { uint16_t ax = 1; put_param(ARG(3), FOUR('m','w','a','x'), ARG(5), ARG(6), &ax, 2, cap); break; }
    case FOUR('m','b','t','n'): { uint16_t b = (uint16_t)e->button; put_param(ARG(3), FOUR('m','b','t','n'), ARG(5), ARG(6), &b, 2, cap); break; }
    case FOUR('c','c','n','t'): { uint32_t c = e->clicks ? (uint32_t)e->clicks : 1; put_param(ARG(3), FOUR('m','a','g','n'), ARG(5), ARG(6), &c, 4, cap); break; }
    case FOUR('k','c','o','d'): put_param(ARG(3), FOUR('m','a','g','n'), ARG(5), ARG(6), &e->keycode, 4, cap); break;
    case FOUR('k','c','h','r'): {   /* the game hands this byte straight to its text boxes as a character code, so give
                                       Latin-1 (é, ü, ñ, ß ... type correctly); characters beyond it can't fit in a byte */
      char c = e->chr < 256 ? (char)e->chr : '?'; put_param(ARG(3), FOUR('T','E','X','T'), ARG(5), ARG(6), &c, 1, cap); break; }
    case FOUR('k','u','n','i'): { uint16_t c = (uint16_t)e->chr; put_param(ARG(3), FOUR('u','t','x','t'), ARG(5), ARG(6), &c, e->chr ? 2 : 0, cap); break; }
    case FOUR('c','r','c','t'): case FOUR('p','r','c','t'): case FOUR('o','r','c','t'): {   /* window bounds: current / previous / original */
      if (ev->cls != kEventClassWindow) { RET((uint32_t)eventParameterNotFoundErr); return; }
      const int16_t *r = name == FOUR('c','r','c','t') ? ev->cur : ev->prev;
      if (want == FOUR('h','i','r','c')) { float f[4] = {r[1], r[0], (float)(r[3] - r[1]), (float)(r[2] - r[0])}; put_param(ARG(3), want, ARG(5), ARG(6), f, 16, cap); }
      else put_param(ARG(3), FOUR('q','d','r','t'), ARG(5), ARG(6), r, 8, cap);
      break; }
    case FOUR('w','a','t','t'): { uint32_t a = 1u << 2; put_param(ARG(3), FOUR('m','a','g','n'), ARG(5), ARG(6), &a, 4, cap); break; }   /* kWindowBoundsChangeSizeChanged */
    case FOUR('-','-','-','-'):   /* direct object: for commands the HICommand {attributes, commandID, ...} */
      if (ev->cls == kEventClassWindow) { put_param(ARG(3), FOUR('w','i','n','d'), ARG(5), ARG(6), &ev->win, 4, cap); break; }
      if (ev->cls == kEventClassCommand) { uint32_t cmd[4] = {0, e->keycode, 0, 0}; put_param(ARG(3), want, ARG(5), ARG(6), cmd, 16, cap); break; }
      RET((uint32_t)eventParameterNotFoundErr); return;
    default: RET((uint32_t)eventParameterNotFoundErr); return;
  }
  RET(0);
}

/* ---- polling ----------------------------------------------------------------------------------- */
B(b_GetKeys) { uint8_t km[16]; plat_keymap(km); if (held_key >= 0 && held_key < 128) km[held_key >> 3] |= 1 << (held_key & 7); memcpy(P(ARG(0)), km, 16); }
B(b_GetGlobalMouse) { float x, y; plat_mouse(&x, &y); if (script_used) { x = sx; y = sy; }
  int16_t pt[2] = {(int16_t)y, (int16_t)x}; memcpy(P(ARG(0)), pt, 4); }
B(b_GetCurrentButtonState) { RET(plat_buttons() | buttons_script); }
B(b_GetCurrentKeyModifiers) { RET(plat_modifiers() | (held_key == 56 ? 0x200 : 0)); }
B(b_CGCursorIsVisible) { RET(1); }

static const struct { const char *name; BridgeFn fn; } TI[] = {
  {"_InstallEventHandler", b_InstallEventHandler}, {"_ReceiveNextEvent", b_ReceiveNextEvent},
  {"_SendEventToEventTarget", b_SendEventToEventTarget}, {"_ReleaseEvent", b_ReleaseEvent},
  {"_GetEventClass", b_GetEventClass}, {"_GetEventKind", b_GetEventKind}, {"_GetEventParameter", b_GetEventParameter},
  {"_GetKeys", b_GetKeys}, {"_GetGlobalMouse", b_GetGlobalMouse}, {"_GetCurrentButtonState", b_GetCurrentButtonState},
  {"_GetCurrentKeyModifiers", b_GetCurrentKeyModifiers}, {"_GetCurrentEventKeyModifiers", b_GetCurrentKeyModifiers},
  {"_CGCursorIsVisible", b_CGCursorIsVisible},
};
BridgeFn bridge_lookup_input(const char *name) {
  for (size_t i = 0; i < sizeof TI / sizeof TI[0]; i++) if (!strcmp(TI[i].name, name)) return TI[i].fn;
  return NULL;
}
