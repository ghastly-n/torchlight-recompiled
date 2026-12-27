/* The small platform layer under the bridge: one window with an OpenGL context, and input.
   plat_mac.m (Cocoa), plat_x11.c (Linux test build) and plat_null.c (headless) implement it. */
#pragma once
#include <stdint.h>

enum { EV_MOUSE_DOWN = 1, EV_MOUSE_UP = 2, EV_MOUSE_MOVED = 5, EV_MOUSE_DRAGGED = 6, EV_MOUSE_WHEEL = 10,
       EV_KEY_DOWN = 101, EV_KEY_REPEAT = 102, EV_KEY_UP = 103, EV_MODIFIERS = 104, EV_QUIT = 200, EV_APP_ACTIVE = 201, EV_APP_INACTIVE = 202 };

typedef struct TLEvent {
  int kind;
  int button;            /* 1 left, 2 right, 3 middle */
  int clicks;
  float x, y;            /* game coordinates: 0..width, 0..height, origin top-left */
  float dx, dy;          /* mouse movement since the last event */
  int wheel;             /* wheel steps, positive = away from the user */
  uint32_t keycode;      /* Mac virtual key code (kVK_*) */
  uint32_t chr;          /* character typed, if any (Unicode) */
  uint32_t mods;         /* Carbon modifier bits: cmd 0x100, shift 0x200, caps 0x400, option 0x800, control 0x1000 */
} TLEvent;

int plat_open(int width, int height, int fullscreen);   /* create the window and GL context; 0 on success */
void plat_swap(void);                                   /* present the frame and collect pending input */
void *plat_getproc(const char *name);                   /* OpenGL entry point, or NULL */
int plat_next_event(TLEvent *ev);                       /* 1 if an event was returned */
void plat_keymap(uint8_t keymap[16]);                   /* keys held down, as Carbon's GetKeys KeyMap */
void plat_mouse(float *x, float *y);                    /* pointer position in game coordinates */
uint32_t plat_buttons(void);                            /* bit 0 left, bit 1 right, bit 2 middle */
uint32_t plat_modifiers(void);
void plat_show_cursor(int show);
void plat_set_cursor(const char *png_path);              /* use this PNG (hot spot top-left) as the pointer */
void plat_drawable_size(int *w, int *h);
void plat_set_game_size(int w, int h);
void plat_set_fullscreen(int on);
void plat_game_mode(int fullscreen);   /* the game starts in a window or full screen, as its own setting says */
void plat_screen_pixels(int *w, int *h);                 /* main screen size in device pixels */
void plat_set_title(const char *utf8);                  /* window title */
void plat_set_clipboard(const char *utf8);              /* copy text to the system clipboard */
double plat_refresh_period(void);                        /* seconds between display refreshes, 0 if unknown */
void plat_set_swap_interval(int n);                      /* vsync: 1 = wait for the display, 0 = don't */                        /* the game switched between full screen and a window */
/* audio: 44.1 kHz stereo float, pushed from the game thread, played by the platform */
int plat_audio_open(int rate);                           /* 0 on success */
int plat_audio_queued(void);                             /* frames waiting to be played */
void plat_audio_write(const float *stereo, int frames);
void plat_audio_close(void);                   /* the game's resolution changed */                  /* the window's real pixel size (Retina: 2x) */
