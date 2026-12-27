/* Platform layer for macOS (Apple Silicon or Intel): a Cocoa window with a legacy OpenGL 2.1 context,
   and keyboard/mouse input. The game runs on the main thread; events are collected each frame. */
#import <Cocoa/Cocoa.h>
#import <OpenGL/gl.h>
#include <dlfcn.h>
#include <unistd.h>
#include "plat.h"

static NSWindow *win; static NSOpenGLContext *ctx; static NSView *view;
static int W, H;
static uint8_t keys[16]; static float mx, my; static uint32_t buttons, mods;
static TLEvent q[1024]; static int qh, qt;
static double wheel_acc;
static void push(const TLEvent *e) { int n = (qt + 1) & 1023; if (n != qh) { q[qt] = *e; qt = n; } }
static void push_quit(void) { TLEvent e; memset(&e, 0, sizeof e); e.kind = EV_QUIT; push(&e); }

@interface TLView : NSView @end
@implementation TLView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)e { return YES; }
- (void)keyDown:(NSEvent *)e { }   /* handled in the pump; this stops the system beep */
- (void)resetCursorRects { extern NSCursor *tl_cursor; if (tl_cursor) [self addCursorRect:[self bounds] cursor:tl_cursor]; }
@end
NSCursor *tl_cursor;

@interface TLDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate> @end
@implementation TLDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a { push_quit(); return NSTerminateCancel; }
- (BOOL)windowShouldClose:(NSWindow *)w { push_quit(); return NO; }
- (void)windowDidResize:(NSNotification *)n { [ctx update]; }
/* switching to another app and back: the game hears about it as it did on the original (and pauses as it chooses) */
- (void)applicationDidBecomeActive:(NSNotification *)n { TLEvent e; memset(&e, 0, sizeof e); e.kind = EV_APP_ACTIVE; push(&e); }
- (void)applicationDidResignActive:(NSNotification *)n { TLEvent e; memset(&e, 0, sizeof e); e.kind = EV_APP_INACTIVE; push(&e); }
@end
static TLDelegate *delegate;

static void make_menu(void) {
  NSMenu *bar = [[NSMenu alloc] init];
  NSMenuItem *appItem = [[NSMenuItem alloc] init];
  [bar addItem:appItem];
  NSMenu *appMenu = [[NSMenu alloc] init];
  [appMenu addItemWithTitle:@"Hide Torchlight" action:@selector(hide:) keyEquivalent:@"h"];
  NSMenuItem *others = [appMenu addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
  [others setKeyEquivalentModifierMask:NSEventModifierFlagOption | NSEventModifierFlagCommand];
  [appMenu addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"Quit Torchlight" action:@selector(terminate:) keyEquivalent:@"q"];
  [appItem setSubmenu:appMenu];
  NSMenuItem *winItem = [[NSMenuItem alloc] init];
  [bar addItem:winItem];
  NSMenu *winMenu = [[NSMenu alloc] initWithTitle:@"Window"];
  [winMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
  NSMenuItem *fsItem = [winMenu addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"];
  [fsItem setKeyEquivalentModifierMask:NSEventModifierFlagControl | NSEventModifierFlagCommand];
  [winItem setSubmenu:winMenu];
  [NSApp setWindowsMenu:winMenu];
  [NSApp setMainMenu:bar];
}

int plat_open(int w, int h, int fs) {
  (void)fs; W = w; H = h;
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    delegate = [[TLDelegate alloc] init];
    [NSApp setDelegate:delegate];
    make_menu();
    [NSApp finishLaunching];
    /* open the window as large as comfortably fits the screen, keeping the game's shape */
    NSRect vis = [[NSScreen mainScreen] visibleFrame];
    double s = fmin((vis.size.width * 0.92) / w, (vis.size.height * 0.92) / h); if (s < 0.2) s = 0.2;   /* a Retina-sized resolution can be larger than the screen in points */
    NSRect r = NSMakeRect(0, 0, floor(w * s), floor(h * s));
    win = [[NSWindow alloc] initWithContentRect:r
                                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                        backing:NSBackingStoreBuffered defer:NO];
    [win setTitle:@"Torchlight"];
    [win setContentAspectRatio:NSMakeSize(w, h)];
    [win setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
    [win setDelegate:delegate];
    [win setAcceptsMouseMovedEvents:YES];
    view = [[TLView alloc] initWithFrame:r];
    [view setWantsBestResolutionOpenGLSurface:YES];   /* full Retina pixels: the game's frame is scaled up to fill them */
    [win setContentView:view];
    [win center];
    [win makeKeyAndOrderFront:nil];
    [win makeFirstResponder:view];
    [NSApp activateIgnoringOtherApps:YES];
    NSOpenGLPixelFormatAttribute attrs[] = {
      NSOpenGLPFAOpenGLProfile, NSOpenGLProfileVersionLegacy, NSOpenGLPFADoubleBuffer, NSOpenGLPFAAccelerated,
      NSOpenGLPFAColorSize, 24, NSOpenGLPFAAlphaSize, 8, NSOpenGLPFADepthSize, 24, NSOpenGLPFAStencilSize, 8, 0 };
    NSOpenGLPixelFormat *pf = [[NSOpenGLPixelFormat alloc] initWithAttributes:attrs];
    if (!pf) { fprintf(stderr, "[mac] no OpenGL pixel format\n"); return 1; }
    ctx = [[NSOpenGLContext alloc] initWithFormat:pf shareContext:nil];
    if (!ctx) { fprintf(stderr, "[mac] no OpenGL context\n"); return 1; }
    GLint one = 1; [ctx setValues:&one forParameter:NSOpenGLContextParameterSwapInterval];
    [ctx setView:view];
    [ctx makeCurrentContext];
    /* let the window appear before the game starts loading */
    for (int i = 0; i < 20; i++) {
      NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES];
      if (!e) break;
      [NSApp sendEvent:e];
    }
    [ctx update];
  }
  return 0;
}

void *plat_getproc(const char *name) {
  static void *gl; if (!gl) gl = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_NOW | RTLD_GLOBAL);
  void *f = gl ? dlsym(gl, name) : NULL;
  if (!f) f = dlsym(RTLD_DEFAULT, name);
  return f;
}

static uint32_t carbon_mods(NSEventModifierFlags f) {
  uint32_t m = 0;
  if (f & NSEventModifierFlagCommand) m |= 0x100;
  if (f & NSEventModifierFlagShift) m |= 0x200;
  if (f & NSEventModifierFlagCapsLock) m |= 0x400;
  if (f & NSEventModifierFlagOption) m |= 0x800;
  if (f & NSEventModifierFlagControl) m |= 0x1000;
  return m;
}
static void to_game(NSEvent *e, float *x, float *y) {   /* same letterboxing as the picture (gl_real.c fb_present) */
  NSPoint p = [view convertPoint:[e locationInWindow] fromView:nil];
  NSRect b = [view bounds];
  double s = fmin(b.size.width / W, b.size.height / H); if (s <= 0) s = 1;
  double ox = (b.size.width - W * s) / 2, oy = (b.size.height - H * s) / 2;
  float gx = (float)((p.x - ox) / s);
  float gy = (float)(H - (p.y - oy) / s);
  if (gx < 0) gx = 0; if (gy < 0) gy = 0; if (gx > W - 1) gx = W - 1; if (gy > H - 1) gy = H - 1;
  *x = gx; *y = gy;
}
static void set_key(uint32_t k, int down) {
  if (k >= 128) return;
  if (down) keys[k >> 3] |= (uint8_t)(1u << (k & 7)); else keys[k >> 3] &= (uint8_t)~(1u << (k & 7));
}

/* full screen, as the original captured the display: keep the pointer on the game's screen
   (with several monitors it could otherwise wander off onto another one mid-fight) */
static void confine_pointer(void) {
  if (!win || !([win styleMask] & NSWindowStyleMaskFullScreen) || ![NSApp isActive] || [[NSScreen screens] count] < 2) return;
  NSRect f = [[win screen] frame]; NSPoint p = [NSEvent mouseLocation];
  if (NSPointInRect(p, f)) return;
  double x = fmin(fmax(p.x, f.origin.x + 1), f.origin.x + f.size.width - 2);
  double y = fmin(fmax(p.y, f.origin.y + 1), f.origin.y + f.size.height - 2);
  double top = [[[NSScreen screens] objectAtIndex:0] frame].size.height;   /* Quartz counts down from the top of the main screen */
  CGWarpMouseCursorPosition(CGPointMake(x, top - y));
  CGAssociateMouseAndMouseCursorPosition(true);
}
static void pump(void) {
  confine_pointer();
  @autoreleasepool {
    for (;;) {
      NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate distantPast] inMode:NSDefaultRunLoopMode dequeue:YES];
      if (!ev) break;
      TLEvent e; memset(&e, 0, sizeof e);
      NSEventType t = [ev type];
      int inside = [ev window] == win;
      switch (t) {
        case NSEventTypeMouseMoved: case NSEventTypeLeftMouseDragged: case NSEventTypeRightMouseDragged: case NSEventTypeOtherMouseDragged:
          if (!inside) break;
          to_game(ev, &e.x, &e.y); e.dx = (float)[ev deltaX]; e.dy = (float)[ev deltaY]; mx = e.x; my = e.y;
          e.kind = t == NSEventTypeMouseMoved ? EV_MOUSE_MOVED : EV_MOUSE_DRAGGED; e.mods = mods; push(&e); break;
        case NSEventTypeLeftMouseDown: case NSEventTypeRightMouseDown: case NSEventTypeOtherMouseDown:
        case NSEventTypeLeftMouseUp: case NSEventTypeRightMouseUp: case NSEventTypeOtherMouseUp: {
          if (!inside) break;
          int down = t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown || t == NSEventTypeOtherMouseDown;
          int b = (t == NSEventTypeLeftMouseDown || t == NSEventTypeLeftMouseUp) ? 1 : (t == NSEventTypeRightMouseDown || t == NSEventTypeRightMouseUp) ? 2 : 3;
          static int left_is = 1;                 /* control-click = right click; let go of as what it was pressed as */
          if (b == 1) { if (down) left_is = (mods & 0x1000) ? 2 : 1; b = left_is; }
          to_game(ev, &e.x, &e.y); mx = e.x; my = e.y;
          e.button = b; e.clicks = (int)[ev clickCount]; e.mods = mods;
          if (down) buttons |= 1u << (b - 1); else buttons &= ~(1u << (b - 1));
          e.kind = down ? EV_MOUSE_DOWN : EV_MOUSE_UP; push(&e); break;
        }
        case NSEventTypeScrollWheel: {
          if (!inside) break;
          double d = [ev scrollingDeltaY]; if ([ev hasPreciseScrollingDeltas]) d /= 10.0;
          wheel_acc += d; int steps = (int)wheel_acc; wheel_acc -= steps;
          if (steps) { to_game(ev, &e.x, &e.y); e.kind = EV_MOUSE_WHEEL; e.wheel = steps; e.mods = mods; push(&e); }
          break;
        }
        case NSEventTypeKeyDown: case NSEventTypeKeyUp: {
          if ([ev modifierFlags] & NSEventModifierFlagCommand) { [NSApp sendEvent:ev]; continue; }   /* menu shortcuts (Cmd-Q) */
          NSString *s = [ev characters];
          e.keycode = [ev keyCode]; e.chr = [s length] ? [s characterAtIndex:0] : 0; e.mods = mods;
          if (e.chr == 0x7f) e.chr = 8;        /* delete key sends backspace */
          if (e.chr >= 0xF700) e.chr = 0;      /* function keys have no character */
          set_key(e.keycode, t == NSEventTypeKeyDown);
          e.kind = t == NSEventTypeKeyUp ? EV_KEY_UP : [ev isARepeat] ? EV_KEY_REPEAT : EV_KEY_DOWN;
          push(&e); continue;   /* not passed on: no beeps */
        }
        case NSEventTypeFlagsChanged: {
          mods = carbon_mods([ev modifierFlags]);
          uint32_t k = [ev keyCode];
          int held = 0;
          switch (k) { case 56: case 60: held = (mods & 0x200) != 0; break; case 59: case 62: held = (mods & 0x1000) != 0; break;
                       case 58: case 61: held = (mods & 0x800) != 0; break; case 55: case 54: held = (mods & 0x100) != 0; break;
                       case 57: held = (mods & 0x400) != 0; break; }
          set_key(k, held);
          e.kind = EV_MODIFIERS; e.mods = mods; e.keycode = k; push(&e); break;
        }
        default: break;
      }
      [NSApp sendEvent:ev];
    }
    [NSApp updateWindows];
  }
}

void plat_swap(void) {
  [ctx flushBuffer]; pump();
  /* minimised or completely hidden: nothing to show, so don't burn the battery drawing flat out
     (macOS doesn't make flushBuffer wait for a hidden window). The game keeps running at ~20 updates a
     second, enough for its music and sounds. */
  if (win && ([win isMiniaturized] || !([win occlusionState] & NSWindowOcclusionStateVisible))) usleep(50000);
}
int plat_next_event(TLEvent *ev) { if (qh == qt) pump(); if (qh == qt) return 0; *ev = q[qh]; qh = (qh + 1) & 1023; return 1; }
void plat_keymap(uint8_t km[16]) { memcpy(km, keys, 16); }
void plat_mouse(float *x, float *y) { *x = mx; *y = my; }
uint32_t plat_buttons(void) { return buttons; }
uint32_t plat_modifiers(void) { return mods; }
void plat_show_cursor(int show) {
  static int hidden;
  if (!show && !hidden) { [NSCursor hide]; hidden = 1; }
  else if (show && hidden) { [NSCursor unhide]; hidden = 0; }
}
/* the game's own pointer images (PNG files); hot spot at the top-left corner, as the game asked */
void plat_set_cursor(const char *png_path) {
  static char cur_path[1024]; static struct { char path[1024]; NSCursor *c; } cache[16]; static int ncache;
  if (!strcmp(cur_path, png_path)) return;
  @autoreleasepool {
    NSCursor *c = nil;
    for (int i = 0; i < ncache; i++) if (!strcmp(cache[i].path, png_path)) c = cache[i].c;
    if (!c) {
      NSImage *img = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:png_path]];
      if (!img) { static int warned; if (!warned++) fprintf(stderr, "[tl] cursor image missing: %s\n", png_path); return; }
      c = [[NSCursor alloc] initWithImage:img hotSpot:NSMakePoint(0, 0)];
      if (ncache < 16) { snprintf(cache[ncache].path, sizeof cache[0].path, "%s", png_path); cache[ncache++].c = c; }
    }
    snprintf(cur_path, sizeof cur_path, "%s", png_path);
    tl_cursor = c;
    [win invalidateCursorRectsForView:view];
    [c set];
  }
}
void plat_screen_pixels(int *w, int *h) {
  @autoreleasepool { NSScreen *s = win && [win screen] ? [win screen] : [NSScreen mainScreen];
    NSRect f = [s frame]; CGFloat k = [s backingScaleFactor];
    *w = (int)(f.size.width * k + 0.5); *h = (int)(f.size.height * k + 0.5); }
}
void plat_set_title(const char *s) {
  @autoreleasepool { NSString *t = [NSString stringWithUTF8String:s]; if (t && win) [win setTitle:t]; }
}
void plat_set_clipboard(const char *s) {
  @autoreleasepool { NSString *t = [NSString stringWithUTF8String:s]; if (!t) return;
    NSPasteboard *pb = [NSPasteboard generalPasteboard]; [pb clearContents]; [pb setString:t forType:NSPasteboardTypeString]; }
}
double plat_refresh_period(void) { return 0; }   /* not known here: frames are timed precisely, but not evened out */
void plat_set_swap_interval(int n) {
  GLint v = n; [ctx setValues:&v forParameter:NSOpenGLContextParameterSwapInterval];
  fprintf(stderr, "[tl] vsync %s\n", n ? "on" : "off");
}
void plat_drawable_size(int *w, int *h) {
  NSRect b = [view convertRectToBacking:[view bounds]];
  *w = (int)b.size.width; *h = (int)b.size.height;
}
void plat_set_game_size(int w, int h) {
  W = w; H = h;
  @autoreleasepool {
    NSRect vis = [[NSScreen mainScreen] visibleFrame];
    if (([win styleMask] & NSWindowStyleMaskFullScreen) == 0) {
      double s = fmin((vis.size.width * 0.92) / w, (vis.size.height * 0.92) / h); if (s < 0.2) s = 0.2;   /* a Retina-sized resolution can be larger than the screen in points */
      [win setContentAspectRatio:NSMakeSize(w, h)];
      [win setContentSize:NSMakeSize(floor(w * s), floor(h * s))];
      [win center];
    }
    [ctx update];
  }
}

/* ---- audio: the default output device, fed from a ring buffer the game thread fills ---- */
#include <AudioToolbox/AudioToolbox.h>
#include "audio_ring.h"
static AudioComponentInstance aunit;
static OSStatus render_cb(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts, UInt32 bus, UInt32 frames, AudioBufferList *io) {
  (void)ref; (void)flags; (void)ts; (void)bus;
  ring_read((float *)io->mBuffers[0].mData, (int)frames);   /* interleaved stereo float */
  return noErr;
}
int plat_audio_open(int rate) {
  AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
  AudioComponent c = AudioComponentFindNext(NULL, &d);
  if (!c || AudioComponentInstanceNew(c, &aunit)) return 1;
  AudioStreamBasicDescription f; memset(&f, 0, sizeof f);
  f.mSampleRate = rate; f.mFormatID = kAudioFormatLinearPCM; f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  f.mChannelsPerFrame = 2; f.mBitsPerChannel = 32; f.mFramesPerPacket = 1; f.mBytesPerFrame = 8; f.mBytesPerPacket = 8;
  if (AudioUnitSetProperty(aunit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f)) return 1;
  AURenderCallbackStruct cb = {render_cb, NULL};
  if (AudioUnitSetProperty(aunit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb)) return 1;
  if (AudioUnitInitialize(aunit) || AudioOutputUnitStart(aunit)) return 1;
  return 0;
}
int plat_audio_queued(void) { return ring_queued(); }
void plat_audio_write(const float *s, int n) { ring_write(s, n); }
void plat_audio_close(void) { if (aunit) { AudioOutputUnitStop(aunit); AudioComponentInstanceDispose(aunit); aunit = NULL; } }
void plat_set_fullscreen(int on) {
  if (!win) return;
  int is = ([win styleMask] & NSWindowStyleMaskFullScreen) != 0;
  if (on != is) [win toggleFullScreen:nil];
}
void plat_game_mode(int fs) { plat_set_fullscreen(fs); }
