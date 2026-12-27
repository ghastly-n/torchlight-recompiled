/* Platform layer for Linux (arm64 or x86-64): an SDL2 window with a legacy (compatibility) OpenGL
   context, keyboard and mouse input, and sound. SDL2 is loaded when the game starts, so building
   needs no SDL headers; running needs the SDL2 library (Debian/Ubuntu: libsdl2-2.0-0, Fedora: SDL2 or
   sdl2-compat, Arch: sdl2 or sdl2-compat). Mirrors plat_mac.m: the game runs on the main thread and
   events are collected each frame. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <dlfcn.h>
#include <unistd.h>
#include <zlib.h>
#include "../plat.h"
#include "../audio_ring.h"

/* ---- the parts of the SDL2 ABI used here (stable across SDL 2.0.x and sdl2-compat) ---------- */
typedef struct SDL_Window SDL_Window;
typedef struct { uint32_t format; int w, h, refresh_rate; void *driverdata; } SDL_DisplayMode;
typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size;
                 void (*callback)(void *, uint8_t *, int); void *userdata; } SDL_AudioSpec;
typedef union { uint32_t type; uint8_t pad[56]; } SDL_Event;
enum { INIT_AUDIO = 0x10, INIT_VIDEO = 0x20, INIT_EVENTS = 0x4000 };
enum { GL_RED = 0, GL_GREEN = 1, GL_BLUE = 2, GL_ALPHA = 3, GL_DOUBLEBUFFER = 5, GL_DEPTH = 6, GL_STENCIL = 7,
       GL_MAJOR = 17, GL_MINOR = 18, GL_PROFILE = 21 };
enum { WIN_FULLSCREEN = 0x1, WIN_OPENGL = 0x2, WIN_HIDDEN = 0x8, WIN_RESIZABLE = 0x20, WIN_MINIMIZED = 0x40, WIN_INPUT_FOCUS = 0x200, WIN_MOUSE_FOCUS = 0x400,
       WIN_FULLSCREEN_DESKTOP = 0x1001, WIN_HIGHDPI = 0x2000 };
enum { EV_SDL_QUIT = 0x100, EV_SDL_WINDOW = 0x200, EV_SDL_KEYDOWN = 0x300, EV_SDL_KEYUP = 0x301, EV_SDL_TEXT = 0x303,
       EV_SDL_MOTION = 0x400, EV_SDL_BDOWN = 0x401, EV_SDL_BUP = 0x402, EV_SDL_WHEEL = 0x403 };
enum { WE_SHOWN = 1, WE_HIDDEN = 2, WE_FOCUS_GAINED = 12, WE_FOCUS_LOST = 13, WE_CLOSE = 14 };
#define POS_CENTERED 0x2FFF0000

#define SDL_FUNCS(X) \
  X(int, SDL_Init, (uint32_t)) X(const char *, SDL_GetError, (void)) X(int, SDL_SetHint, (const char *, const char *)) \
  X(int, SDL_GL_SetAttribute, (int, int)) X(SDL_Window *, SDL_CreateWindow, (const char *, int, int, int, int, uint32_t)) \
  X(void *, SDL_GL_CreateContext, (SDL_Window *)) X(int, SDL_GL_MakeCurrent, (SDL_Window *, void *)) \
  X(void, SDL_GL_SwapWindow, (SDL_Window *)) X(void *, SDL_GL_GetProcAddress, (const char *)) \
  X(int, SDL_GL_SetSwapInterval, (int)) X(void, SDL_GL_GetDrawableSize, (SDL_Window *, int *, int *)) \
  X(int, SDL_PollEvent, (SDL_Event *)) X(void, SDL_StartTextInput, (void)) \
  X(void, SDL_GetWindowSize, (SDL_Window *, int *, int *)) X(void, SDL_SetWindowSize, (SDL_Window *, int, int)) \
  X(void, SDL_SetWindowPosition, (SDL_Window *, int, int)) X(uint32_t, SDL_GetWindowFlags, (SDL_Window *)) \
  X(int, SDL_SetWindowFullscreen, (SDL_Window *, uint32_t)) X(void, SDL_SetWindowTitle, (SDL_Window *, const char *)) \
  X(void, SDL_SetWindowGrab, (SDL_Window *, int)) X(int, SDL_GetWindowDisplayIndex, (SDL_Window *)) \
  X(int, SDL_GetNumVideoDisplays, (void)) X(int, SDL_GetDesktopDisplayMode, (int, SDL_DisplayMode *)) \
  X(int, SDL_GetDisplayUsableBounds, (int, SDL_Rect *)) X(int, SDL_SetClipboardText, (const char *)) \
  X(int, SDL_ShowCursor, (int)) X(void *, SDL_CreateRGBSurfaceFrom, (void *, int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t)) \
  X(void, SDL_FreeSurface, (void *)) X(void *, SDL_CreateColorCursor, (void *, int, int)) X(void, SDL_SetCursor, (void *)) \
  X(uint32_t, SDL_OpenAudioDevice, (const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int)) \
  X(void, SDL_PauseAudioDevice, (uint32_t, int)) X(void, SDL_CloseAudioDevice, (uint32_t))
#define DECL(r, n, a) static r (*p_##n) a;
SDL_FUNCS(DECL)

static int load_sdl(void) {
  static int done = -1;
  if (done >= 0) return done;
  const char *names[] = {getenv("TL_SDL2"), "libSDL2-2.0.so.0", "libSDL2-2.0.so", "libSDL2.so", NULL};
  void *lib = NULL;
  for (int i = 0; i < 4 && !lib; i++) if (names[i]) lib = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL);
  if (!lib) {
    fprintf(stderr, "[tl] SDL2 is missing. Install it: Debian/Ubuntu: sudo apt install libsdl2-2.0-0   Fedora: sudo dnf install SDL2   Arch: sudo pacman -S sdl2\n");
    return done = 0;
  }
#define LOAD(r, n, a) p_##n = (r (*) a)dlsym(lib, #n); if (!p_##n) { fprintf(stderr, "[tl] SDL2 has no %s\n", #n); return done = 0; }
  SDL_FUNCS(LOAD)
  return done = 1;
}

static SDL_Window *win; static void *ctx;
static int W, H;                         /* the game's size */
static uint8_t keys[16]; static float mx, my; static uint32_t buttons, mods;
static TLEvent q[1024]; static int qh, qt;
static int sdl_log = -1;
static int self_paced; static double refresh;   /* see plat_swap() */
static int vsync_off;                    /* measuring speed (TL_BENCH): frames as fast as they come */

static void push(const TLEvent *e) {
  if (sdl_log > 0 && e->kind != EV_MOUSE_MOVED && e->kind != EV_MOUSE_DRAGGED)
    fprintf(stderr, "[sdl]   -> game event %d at %.0f,%.0f button %d key %u char %u mods 0x%x\n", e->kind, e->x, e->y, e->button, e->keycode, e->chr, e->mods);
  int n = (qt + 1) & 1023; if (n != qh) { q[qt] = *e; qt = n; } }

/* window size that comfortably fits the screen, keeping the game's shape (as on the Mac) */
static void fit(int w, int h, int *ow, int *oh) {
  SDL_Rect r = {0, 0, 1280, 800};
  int d = win ? p_SDL_GetWindowDisplayIndex(win) : 0; if (d < 0) d = 0;
  if (p_SDL_GetDisplayUsableBounds(d, &r) != 0) { SDL_DisplayMode m; if (!p_SDL_GetDesktopDisplayMode(d, &m)) { r.w = m.w; r.h = m.h; } }
  double s = fmin(r.w * 0.92 / w, r.h * 0.92 / h); if (s > 1 && getenv("TL_NO_UPSCALE")) s = 1; if (s < 0.2) s = 0.2;
  *ow = (int)floor(w * s); *oh = (int)floor(h * s);
}

/* An error report from the X server ends a program by default, even when it's about something harmless, such as a
   window that changed size at the wrong moment. Say what it was and carry on. */
typedef struct { int type; void *display; unsigned long id, serial; unsigned char error, request, minor; } XErr;
static int on_xerror(void *d, XErr *e) {
  static int n; (void)d;
  if (n++ < 20) fprintf(stderr, "[tl] X error %d on request %d.%d for 0x%lx (number %lu); carrying on\n", e->error, e->request, e->minor, e->id, e->serial);
  return 0;
}
static void keep_going(void) {
  void *x = dlopen("libX11.so.6", RTLD_NOW | RTLD_NOLOAD); void *(*set)(int (*)(void *, XErr *)) = x ? (void *(*)(int (*)(void *, XErr *)))dlsym(x, "XSetErrorHandler") : NULL;
  if (set) set(on_xerror);
}
int plat_open(int w, int h, int fs) {
  (void)fs; W = w; H = h;
  if (!load_sdl()) return 1;
  p_SDL_SetHint("SDL_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR", "0");
  p_SDL_SetHint("SDL_MOUSE_FOCUS_CLICKTHROUGH", "1");
  if (p_SDL_Init(INIT_VIDEO | INIT_EVENTS) != 0) { fprintf(stderr, "[tl] SDL video: %s\n", p_SDL_GetError()); return 1; }
  /* the game needs the old fixed-function and ARB-program OpenGL: ask for a compatibility context */
  p_SDL_GL_SetAttribute(GL_PROFILE, 2);
  p_SDL_GL_SetAttribute(GL_MAJOR, 2); p_SDL_GL_SetAttribute(GL_MINOR, 1);
  p_SDL_GL_SetAttribute(GL_RED, 8); p_SDL_GL_SetAttribute(GL_GREEN, 8); p_SDL_GL_SetAttribute(GL_BLUE, 8); p_SDL_GL_SetAttribute(GL_ALPHA, 8);
  p_SDL_GL_SetAttribute(GL_DEPTH, 24); p_SDL_GL_SetAttribute(GL_STENCIL, 8); p_SDL_GL_SetAttribute(GL_DOUBLEBUFFER, 1);
  int ww = w, wh = h; fit(w, h, &ww, &wh);
  win = p_SDL_CreateWindow("Torchlight", POS_CENTERED, POS_CENTERED, ww, wh, WIN_OPENGL | WIN_RESIZABLE | WIN_HIGHDPI);
  if (!win) { fprintf(stderr, "[tl] SDL window: %s\n", p_SDL_GetError()); return 1; }
  ctx = p_SDL_GL_CreateContext(win);
  if (!ctx) { fprintf(stderr, "[tl] OpenGL context: %s\n", p_SDL_GetError()); return 1; }
  p_SDL_GL_MakeCurrent(win, ctx);
  keep_going();
  vsync_off = getenv("TL_BENCH") && !getenv("TL_BENCHPACED");
  { const char *p = getenv("TL_PACE"); self_paced = !vsync_off && !(p && !strcmp(p, "vsync")); }
  p_SDL_GL_SetSwapInterval(!vsync_off && !self_paced);
  p_SDL_StartTextInput();
  { const char *(*drv)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "SDL_GetCurrentVideoDriver");
    int ww2, wh2, dw, dh; p_SDL_GetWindowSize(win, &ww2, &wh2); p_SDL_GL_GetDrawableSize(win, &dw, &dh);
    fprintf(stderr, "[tl] SDL video driver %s, window %dx%d, drawable %dx%d\n", drv ? drv() : "?", ww2, wh2, dw, dh); }
  return 0;
}

void *plat_getproc(const char *name) {
  static void *gl; void *f = NULL;
  if (!gl) gl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
  if (gl) f = dlsym(gl, name);              /* core 1.x entry points straight from libGL */
  if (!f && p_SDL_GL_GetProcAddress) f = p_SDL_GL_GetProcAddress(name);
  return f;
}

/* ---- input ------------------------------------------------------------------------------- */
/* SDL scancodes (USB HID usage ids) -> Mac virtual key codes (kVK_*): both name physical keys */
static uint32_t mac_key(int sc) {
  static const uint8_t T[232] = {
    [4] = 0, [5] = 11, [6] = 8, [7] = 2, [8] = 14, [9] = 3, [10] = 5, [11] = 4, [12] = 34, [13] = 38, [14] = 40, [15] = 37,
    [16] = 46, [17] = 45, [18] = 31, [19] = 35, [20] = 12, [21] = 15, [22] = 1, [23] = 17, [24] = 32, [25] = 9, [26] = 13,
    [27] = 7, [28] = 16, [29] = 6, [30] = 18, [31] = 19, [32] = 20, [33] = 21, [34] = 23, [35] = 22, [36] = 26, [37] = 28,
    [38] = 25, [39] = 29, [40] = 36, [41] = 53, [42] = 51, [43] = 48, [44] = 49, [45] = 27, [46] = 24, [47] = 33, [48] = 30,
    [49] = 42, [50] = 42, [51] = 41, [52] = 39, [53] = 50, [54] = 43, [55] = 47, [56] = 44, [57] = 57,
    [58] = 122, [59] = 120, [60] = 99, [61] = 118, [62] = 96, [63] = 97, [64] = 98, [65] = 100, [66] = 101, [67] = 109,
    [68] = 103, [69] = 111, [70] = 105, [71] = 107, [72] = 113, [73] = 114, [74] = 115, [75] = 116, [76] = 117, [77] = 119,
    [78] = 121, [79] = 124, [80] = 123, [81] = 125, [82] = 126, [83] = 71, [84] = 75, [85] = 67, [86] = 78, [87] = 69,
    [88] = 76, [89] = 83, [90] = 84, [91] = 85, [92] = 86, [93] = 87, [94] = 88, [95] = 89, [96] = 91, [97] = 92, [98] = 82,
    [99] = 65, [100] = 10, [103] = 81,
    [224] = 59, [225] = 56, [226] = 58, [227] = 55, [228] = 62, [229] = 60, [230] = 61, [231] = 54,
  };
  if (sc == 4) return 0;                    /* 'A' is kVK 0 */
  if (sc > 0 && sc < 232 && T[sc]) return T[sc];
  return 0x7f;
}
static uint32_t carbon_mods(uint16_t m) {   /* SDL KMOD_* -> Carbon: Super = Command, Alt = Option */
  uint32_t r = 0;
  if (m & 0x0c00) r |= 0x100;  if (m & 0x0003) r |= 0x200;  if (m & 0x2000) r |= 0x400;
  if (m & 0x0300) r |= 0x800;  if (m & 0x00c0) r |= 0x1000;
  return r;
}
static void set_key(uint32_t k, int down) {
  if (k >= 128) return;
  if (down) keys[k >> 3] |= (uint8_t)(1u << (k & 7)); else keys[k >> 3] &= (uint8_t)~(1u << (k & 7));
}
static void to_game(int x, int y, float *gx, float *gy) {   /* same letterboxing as the picture (gl_real.c fb_present) */
  int ww, wh; p_SDL_GetWindowSize(win, &ww, &wh);
  double s = fmin((double)ww / W, (double)wh / H); if (s <= 0) s = 1;
  double ox = (ww - W * s) / 2, oy = (wh - H * s) / 2;
  float fx = (float)((x - ox) / s), fy = (float)((y - oy) / s);
  if (fx < 0) fx = 0; if (fy < 0) fy = 0; if (fx > W - 1) fx = (float)(W - 1); if (fy > H - 1) fy = (float)(H - 1);
  *gx = fx; *gy = fy;
}
static uint32_t utf8_first(const char *s) {     /* the first character, if the game (Latin-1) can take it */
  const unsigned char *u = (const unsigned char *)s; uint32_t c;
  if (u[0] < 0x80) c = u[0];
  else if ((u[0] & 0xe0) == 0xc0 && u[1]) c = ((u[0] & 0x1fu) << 6) | (u[1] & 0x3fu);
  else return 0;
  return c;
}
static int pending;  static TLEvent pend;      /* a key press waiting for the text it types */
static void flush_pending(void) { if (pending) { push(&pend); pending = 0; } }
static void alt_enter(void);
static int is_fullscreen(void) { return win && (p_SDL_GetWindowFlags(win) & WIN_FULLSCREEN); }

static void pump(void) {
  SDL_Event ev;
  if (sdl_log < 0) sdl_log = getenv("TL_SDLLOG") != NULL;
  while (p_SDL_PollEvent(&ev)) {
    const uint8_t *b = ev.pad;
    TLEvent e; memset(&e, 0, sizeof e);
    if (sdl_log) {                               /* TL_SDLLOG=1: every SDL event, decoded, to the log */
      int32_t i20, i24, i16; memcpy(&i16, b + 16, 4); memcpy(&i20, b + 20, 4); memcpy(&i24, b + 24, 4);
      switch (ev.type) {
        case EV_SDL_KEYDOWN: case EV_SDL_KEYUP: { uint16_t km; memcpy(&km, b + 24, 2);
          fprintf(stderr, "[sdl] key %s scancode %d sym 0x%x mod 0x%x repeat %d -> mac key %u\n", ev.type == EV_SDL_KEYDOWN ? "down" : "up", i16, i20, km, b[13], mac_key(i16)); break; }
        case EV_SDL_TEXT: fprintf(stderr, "[sdl] text \"%.32s\"\n", (const char *)b + 12); break;
        case EV_SDL_BDOWN: case EV_SDL_BUP: fprintf(stderr, "[sdl] button %d %s at %d,%d clicks %d\n", b[16], ev.type == EV_SDL_BDOWN ? "down" : "up", i20, i24, b[18]); break;
        case EV_SDL_MOTION: { static int n; if (n++ % 30 == 0) fprintf(stderr, "[sdl] motion to %d,%d (every 30th shown)\n", i20, i24); break; }
        case EV_SDL_WHEEL: fprintf(stderr, "[sdl] wheel y %d direction %d\n", i20, i24); break;
        case EV_SDL_WINDOW: fprintf(stderr, "[sdl] window event %d (%d, %d)\n", b[12], i16, i20); break;
        default: fprintf(stderr, "[sdl] event 0x%x\n", ev.type);
      }
    }
    if (ev.type != EV_SDL_TEXT) flush_pending();
    switch (ev.type) {
      case EV_SDL_QUIT: e.kind = EV_QUIT; push(&e); break;
      case EV_SDL_WINDOW:
        switch (b[12]) {
          case WE_CLOSE: e.kind = EV_QUIT; push(&e); break;
          case WE_FOCUS_GAINED: e.kind = EV_APP_ACTIVE; push(&e); break;
          case WE_FOCUS_LOST: e.kind = EV_APP_INACTIVE; push(&e);
            memset(keys, 0, sizeof keys); buttons = 0; break;   /* keys released while away never report */
        }
        break;
      case EV_SDL_MOTION: {
        int x, y, rx, ry; memcpy(&x, b + 20, 4); memcpy(&y, b + 24, 4); memcpy(&rx, b + 28, 4); memcpy(&ry, b + 32, 4);
        to_game(x, y, &e.x, &e.y); e.dx = (float)rx; e.dy = (float)ry; mx = e.x; my = e.y;
        e.kind = buttons ? EV_MOUSE_DRAGGED : EV_MOUSE_MOVED; e.mods = mods; push(&e); break;
      }
      case EV_SDL_BDOWN: case EV_SDL_BUP: {
        int x, y, down = ev.type == EV_SDL_BDOWN; memcpy(&x, b + 20, 4); memcpy(&y, b + 24, 4);
        int sb = b[16], bt = sb == 1 ? 1 : sb == 3 ? 2 : 3;
        static int left_is = 1;                                   /* control-click = right click, as on the Mac; let go of as */
        if (bt == 1) { if (down) left_is = (mods & 0x1000) ? 2 : 1; bt = left_is; }   /* what it was pressed as, whatever Ctrl does meanwhile */
        to_game(x, y, &e.x, &e.y); mx = e.x; my = e.y;
        e.button = bt; e.clicks = b[18] ? b[18] : 1; e.mods = mods;
        if (down) buttons |= 1u << (bt - 1); else buttons &= ~(1u << (bt - 1));
        e.kind = down ? EV_MOUSE_DOWN : EV_MOUSE_UP; push(&e); break;
      }
      case EV_SDL_WHEEL: {
        int y, dir; memcpy(&y, b + 20, 4); memcpy(&dir, b + 24, 4); if (dir == 1) y = -y;
        if (y) { e.x = mx; e.y = my; e.kind = EV_MOUSE_WHEEL; e.wheel = y; e.mods = mods; push(&e); }
        break;
      }
      case EV_SDL_KEYDOWN: case EV_SDL_KEYUP: {
        int sc, sym; uint16_t km; int down = ev.type == EV_SDL_KEYDOWN, rep = b[13];
        memcpy(&sc, b + 16, 4); memcpy(&sym, b + 20, 4); memcpy(&km, b + 24, 2);
        uint32_t k = mac_key(sc);
        uint32_t nm = carbon_mods(km);
        if ((sc >= 224 && sc <= 231) || sc == 57) {                /* modifier keys: as Mac "flags changed" */
          /* the modifier state in the event is from before the key; work it out from the key itself */
          uint32_t bit = (k == 56 || k == 60) ? 0x200 : (k == 59 || k == 62) ? 0x1000 : (k == 58 || k == 61) ? 0x800 : (k == 55 || k == 54) ? 0x100 : 0x400;
          if (k == 57) { if (down) mods ^= 0x400; } else if (down) mods = nm | bit; else mods = nm & ~bit;
          set_key(k, k == 57 ? (mods & 0x400) != 0 : down);
          e.kind = EV_MODIFIERS; e.mods = mods; e.keycode = k; push(&e); break;
        }
        mods = (nm & ~0x400u) | (mods & 0x400u);
        if (down && sc == 40 && (mods & 0x800)) { if (!rep) alt_enter(); break; }   /* Alt-Enter */
        if (down && sc == 20 && (mods & 0x1100)) { e.kind = EV_QUIT; push(&e); break; }                     /* Ctrl-Q / Super-Q */
        e.keycode = k; e.mods = mods;
        set_key(k, down);
        e.kind = !down ? EV_KEY_UP : rep ? EV_KEY_REPEAT : EV_KEY_DOWN;
        if (!down) { push(&e); break; }
        switch (sc) {                              /* keys whose character the Mac reported directly */
          case 40: case 88: e.chr = 13; break;     /* Return, keypad Enter */
          case 43: e.chr = 9; break;               /* Tab */
          case 42: e.chr = 8; break;               /* Backspace (the Mac's delete key sends backspace) */
          case 41: e.chr = 27; break;              /* Escape */
          case 76: e.chr = 0x7f; break;            /* forward delete */
          default:
            if (sym >= 0x40000000 || (mods & 0x1100)) break;   /* no text: function keys, Ctrl/Super chords */
            pend = e; pending = 1; continue;       /* the character comes in the text event that follows */
        }
        push(&e); break;
      }
      case EV_SDL_TEXT: {
        uint32_t c = utf8_first((const char *)b + 12);
        if (pending) { pend.chr = c; flush_pending(); }
        else if (c) {                               /* composed text (dead keys, input methods): a press and release */
          e.kind = EV_KEY_DOWN; e.keycode = 0x7f; e.chr = c; e.mods = mods; push(&e);
          e.kind = EV_KEY_UP; push(&e);
        }
        break;
      }
      default: break;
    }
  }
  flush_pending();
}

/* Pacing: when the game may start on its next frame. TL_PACE chooses:
   timer    (the default) by the clock, at the display's nominal rate. Frames are handed over as soon as they're ready.
   vsync    wait inside the swap. Under a desktop's compositor a frame that was ready in time was often held back
            for a whole extra refresh, so the game ran at 30 instead of 60.
   Don't be tempted by glXWaitForMscOML, to start frames at the display's own refresh: on an M1 with Mesa 27 under
   Xwayland it never returned, and the game froze on its first frame. */
double tl_swap_s, tl_pause_s; int tl_hidden;    /* for the log of slow frames, perf.c */
static double secs(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void pace_timer(double held) {     /* held: how long the swap took */
  static double due; struct timespec t; double now = secs();
  due += refresh;
  if (now >= due && (held > 0.002 || now > due + refresh)) { due = now; return; }   /* the display held us up, or well behind: start the rhythm again from here */
  if (now >= due) return;                                          /* a little late: catch up */
  t.tv_sec = (time_t)due; t.tv_nsec = (long)((due - (double)t.tv_sec) * 1e9); clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
}
/* Minimised or hidden: nothing to show, so don't draw flat out; the game keeps running at ~20 updates a second, enough for
   its music and sounds. Some desktops call a window hidden that isn't, so never while it has the keyboard or mouse. */
static int out_of_sight(void) {
  uint32_t f = win ? p_SDL_GetWindowFlags(win) : 0;
  int h = (f & (WIN_MINIMIZED | WIN_HIDDEN)) && !(f & (WIN_INPUT_FOCUS | WIN_MOUSE_FOCUS));
  if (h != tl_hidden) { static int k; tl_hidden = h; if (k++ < 40) fprintf(stderr, "[tl] window %s (flags 0x%x)\n", h ? "out of sight: slowing down" : "in sight again", f); }
  return h;
}
void plat_swap(void) {
  double a = secs(); p_SDL_GL_SwapWindow(win); double b = secs(); pump();
  double c = secs(); int hidden = out_of_sight();
  if (self_paced) {
    static int n; if (n++ % 300 == 0) { double p = plat_refresh_period(); refresh = p > 0 ? p : 1 / 60.0; }
    pace_timer(b - a);
  }
  if (hidden) usleep(50000);
  tl_swap_s = b - a; tl_pause_s = secs() - c;
}
int plat_next_event(TLEvent *ev) { if (qh == qt) pump(); if (qh == qt) return 0; *ev = q[qh]; qh = (qh + 1) & 1023; return 1; }
void plat_keymap(uint8_t km[16]) { memcpy(km, keys, 16); }
void plat_mouse(float *x, float *y) { *x = mx; *y = my; }
uint32_t plat_buttons(void) { return buttons; }
uint32_t plat_modifiers(void) { return mods; }
void plat_show_cursor(int show) { if (p_SDL_ShowCursor) p_SDL_ShowCursor(show ? 1 : 0); }

/* ---- the game's own pointer images (8-bit PNGs; hot spot at the top-left) ------------------- */
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint8_t *png_rgba(const char *path, int *ow, int *oh) {
  FILE *f = fopen(path, "rb"); if (!f) return NULL;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  uint8_t *d = malloc((size_t)n); if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return NULL; }
  fclose(f);
  uint8_t *rgba = NULL, *z = NULL, pal[256][4]; size_t zn = 0; int w = 0, h = 0, ct = -1, bd = 0, il = 0;
  memset(pal, 255, sizeof pal);
  if (n < 8 || memcmp(d, "\x89PNG\r\n\x1a\n", 8)) goto out;
  for (long p = 8; p + 12 <= n;) {
    uint32_t len = be32(d + p); const uint8_t *t = d + p + 4, *c = d + p + 8;
    if (p + 12 + (long)len > n) break;
    if (!memcmp(t, "IHDR", 4)) { w = (int)be32(c); h = (int)be32(c + 4); bd = c[8]; ct = c[9]; il = c[12]; }
    else if (!memcmp(t, "PLTE", 4)) { for (uint32_t i = 0; i < len / 3 && i < 256; i++) { pal[i][0] = c[3 * i]; pal[i][1] = c[3 * i + 1]; pal[i][2] = c[3 * i + 2]; } }
    else if (!memcmp(t, "tRNS", 4) && ct == 3) { for (uint32_t i = 0; i < len && i < 256; i++) pal[i][3] = c[i]; }
    else if (!memcmp(t, "IDAT", 4)) { uint8_t *nz = realloc(z, zn + len); if (!nz) goto out; z = nz; memcpy(z + zn, c, len); zn += len; }
    else if (!memcmp(t, "IEND", 4)) break;
    p += 12 + (long)len;
  }
  int ch = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
  if (bd != 8 || !ch || il || w <= 0 || h <= 0 || w > 512 || h > 512 || !z) goto out;
  size_t stride = (size_t)w * ch; uLongf rn = (uLongf)((stride + 1) * h);
  uint8_t *raw = malloc(rn); if (!raw) goto out;
  if (uncompress(raw, &rn, z, (uLong)zn) != Z_OK || rn != (stride + 1) * h) { free(raw); goto out; }
  for (int y = 0; y < h; y++) {                      /* undo the per-row filters */
    uint8_t *row = raw + y * (stride + 1) + 1, *up = y ? row - (stride + 1) : NULL; int ft = row[-1];
    for (size_t i = 0; i < stride; i++) {
      int a = i >= (size_t)ch ? row[i - ch] : 0, bb = up ? up[i] : 0, cc = (up && i >= (size_t)ch) ? up[i - ch] : 0, v = row[i];
      if (ft == 1) v += a; else if (ft == 2) v += bb; else if (ft == 3) v += (a + bb) / 2;
      else if (ft == 4) { int pp = a + bb - cc, pa = abs(pp - a), pb = abs(pp - bb), pc = abs(pp - cc); v += (pa <= pb && pa <= pc) ? a : pb <= pc ? bb : cc; }
      row[i] = (uint8_t)v;
    }
  }
  rgba = malloc((size_t)w * h * 4);
  if (rgba) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
    const uint8_t *s = raw + y * (stride + 1) + 1 + (size_t)x * ch; uint8_t *o = rgba + ((size_t)y * w + x) * 4;
    switch (ct) {
      case 0: o[0] = o[1] = o[2] = s[0]; o[3] = 255; break;
      case 2: o[0] = s[0]; o[1] = s[1]; o[2] = s[2]; o[3] = 255; break;
      case 3: memcpy(o, pal[s[0]], 4); break;
      case 4: o[0] = o[1] = o[2] = s[0]; o[3] = s[1]; break;
      case 6: memcpy(o, s, 4); break;
    }
  }
  free(raw); *ow = w; *oh = h;
out:
  free(z); free(d);
  return rgba;
}
void plat_set_cursor(const char *png_path) {
  static char cur[1024]; static struct { char path[1024]; void *c; } cache[16]; static int ncache;
  if (!win || !strcmp(cur, png_path)) return;
  void *c = NULL;
  for (int i = 0; i < ncache; i++) if (!strcmp(cache[i].path, png_path)) c = cache[i].c;
  if (!c) {
    int w, h; uint8_t *px = png_rgba(png_path, &w, &h);
    if (!px) { static int warned; if (!warned++) fprintf(stderr, "[tl] cursor image missing or unreadable: %s\n", png_path); return; }
    void *s = p_SDL_CreateRGBSurfaceFrom(px, w, h, 32, w * 4, 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000);  /* RGBA bytes */
    if (s) { c = p_SDL_CreateColorCursor(s, 0, 0); p_SDL_FreeSurface(s); }
    free(px);
    if (!c) return;
    if (ncache < 16) { snprintf(cache[ncache].path, sizeof cache[0].path, "%s", png_path); cache[ncache++].c = c; }
  }
  snprintf(cur, sizeof cur, "%s", png_path);
  p_SDL_SetCursor(c);
}

/* ---- window ------------------------------------------------------------------------------ */
void plat_screen_pixels(int *w, int *h) {
  *w = 1920; *h = 1080;
  if (!load_sdl()) return;
  SDL_DisplayMode m; int d = win ? p_SDL_GetWindowDisplayIndex(win) : 0; if (d < 0) d = 0;
  if (!p_SDL_GetDesktopDisplayMode(d, &m) && m.w > 0) { *w = m.w; *h = m.h; }
}
void plat_set_title(const char *s) { if (win) p_SDL_SetWindowTitle(win, s); }
void plat_set_clipboard(const char *s) { if (win) p_SDL_SetClipboardText(s); }
double plat_refresh_period(void) {
  SDL_DisplayMode m; int d = win ? p_SDL_GetWindowDisplayIndex(win) : 0; if (d < 0) d = 0;
  if (!win || vsync_off || p_SDL_GetDesktopDisplayMode(d, &m) || m.refresh_rate < 24) return 0;
  return 1.0 / m.refresh_rate;
}
void plat_set_swap_interval(int n) {
  if (!win) return;
  if (self_paced || getenv("TL_BENCH")) return;    /* paced here, or measuring: see plat_swap */
  vsync_off = !n;
  if (p_SDL_GL_SetSwapInterval(n) != 0 && n) p_SDL_GL_SetSwapInterval(1);
  fprintf(stderr, "[tl] vsync %s\n", n ? "on" : "off");
}
void plat_drawable_size(int *w, int *h) { p_SDL_GL_GetDrawableSize(win, w, h); }
void plat_set_game_size(int w, int h) {
  W = w; H = h;
  if (!win || is_fullscreen()) return;
  int ww, wh; fit(w, h, &ww, &wh);
  p_SDL_SetWindowSize(win, ww, wh);
  p_SDL_SetWindowPosition(win, POS_CENTERED, POS_CENTERED);
}
void plat_set_fullscreen(int on) {
  if (!win || on == is_fullscreen()) return;
  p_SDL_SetWindowFullscreen(win, on ? WIN_FULLSCREEN_DESKTOP : 0);
  /* full screen with several monitors: keep the pointer on the game's screen, as the original did */
  p_SDL_SetWindowGrab(win, on && p_SDL_GetNumVideoDisplays() > 1);
  if (!on) plat_set_game_size(W, H);
}

/* Alt-Enter is remembered for the next start: a small file holds the game's own setting (0 window, 1 full screen)
   and what Alt-Enter changed it to. Changing the setting itself afterwards makes the file out of date: it is removed. */
static int game_mode;
static const char *mode_file(void) {
  static char p[1024]; const char *d = getenv("TL_APPSUPPORT"); if (!d || !*d) return NULL;
  snprintf(p, sizeof p, "%s/torchlight-recompiled/fullscreen", d); return p;
}
static void alt_enter(void) {
  int on = !is_fullscreen(); plat_set_fullscreen(on);
  const char *p = mode_file(); if (!p) return;
  if (on == game_mode) { remove(p); return; }
  FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d %d\n", game_mode, on); fclose(f); }
}
void plat_game_mode(int fs) {
  int was = -1, on = fs; const char *p = mode_file(); FILE *f = p ? fopen(p, "r") : NULL; game_mode = fs;
  if (f) { int ok = fscanf(f, "%d %d", &was, &on) == 2 && was == fs; fclose(f); if (!ok) { on = fs; remove(p); } }
  plat_set_fullscreen(on != 0);
}

/* ---- sound: the default output device, fed from a ring buffer the game thread fills ---------- */
static uint32_t adev;
static void audio_cb(void *u, uint8_t *out, int bytes) { (void)u; ring_read((float *)out, bytes / 8); }
int plat_audio_open(int rate) {
  if (!load_sdl()) return 1;
  if (p_SDL_Init(INIT_AUDIO) != 0) { fprintf(stderr, "[tl] SDL audio: %s\n", p_SDL_GetError()); return 1; }
  SDL_AudioSpec want, have; memset(&want, 0, sizeof want);
  want.freq = rate; want.format = 0x8120; /* AUDIO_F32LSB */ want.channels = 2; want.samples = 1024; want.callback = audio_cb;
  adev = p_SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);    /* no changes allowed: SDL converts if the device differs */
  if (!adev) { fprintf(stderr, "[tl] no sound device: %s\n", p_SDL_GetError()); return 1; }
  p_SDL_PauseAudioDevice(adev, 0);
  return 0;
}
int plat_audio_queued(void) { return ring_queued(); }
void plat_audio_write(const float *s, int n) { ring_write(s, n); }
void plat_audio_close(void) { if (adev) { p_SDL_CloseAudioDevice(adev); adev = 0; } }
