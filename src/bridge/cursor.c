/* The game's own mouse cursors (icons/*.png in the game's Resources). These replace four small game
   functions that built and showed Cocoa cursors through Objective-C calls the bridge doesn't run:
   GetCursorFromEnum, SetCocoaCursor, HideCocoaCursor and ShowCocoaCursor. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rt_bridge.h"
#include "plat.h"
static void ret_(uint32_t v) { RET(v); set_ESP(ESP() + 4); }
static const char *cfstr(uint32_t a) { return (const char *)P(rd32(a + 8)); }   /* constant CFString: isa, flags, chars, length */
#define TOKEN 0xC0C50000u
void f_4ece04(void) {   /* GetCursorFromEnum(state) -> cursor */
  uint32_t s = ARG(0);
  ret_(TOKEN | (s & 0xffff));
}
void f_88854e(void) {   /* SetCocoaCursor(cursor) */
  uint32_t c = ARG(0);
  if ((c & 0xffff0000u) == TOKEN) {
    uint32_t s = c & 0xffff;
    uint32_t name = s == 1 ? 0x1089c84 : s == 2 ? 0x1089c94 : (s == 3 || s == 4) ? 0x1089ca4 : 0x1089cb4;
    char path[1024]; const char *root = getenv("TL_ROOT");
    snprintf(path, sizeof path, "%s/%s/%s.%s", root ? root : ".", cfstr(0x1089cc4), cfstr(name), cfstr(0x1089cd4));
    plat_set_cursor(path);
  }
  ret_(0);
}
void f_88856a(void) { plat_show_cursor(0); ret_(0); }   /* HideCocoaCursor */
void f_888598(void) { plat_show_cursor(1); ret_(0); }   /* ShowCocoaCursor */
