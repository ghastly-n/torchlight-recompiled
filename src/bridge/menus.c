/* The bag, the shop, the chest and the like are laid out again after every change: each item's picture is taken off and
   put back. Whenever one is, the menu library (CEGUI) looks through everything on the screen for what is under the mouse
   now. While a panel is laid out nobody can see it: look once, when it's done. TL_ORIGMENUS=1: as the original. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "rt_bridge.h"
#include "menus.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
static int original(void) { static int o = -1; if (o < 0) o = getenv("TL_ORIGMENUS") != NULL; return o; }
static int busy; static uint32_t owed;
void orig_f_2103be3e(void);
void f_2103be3e(void) {   /* bool CEGUI::System::updateWindowContainingMouse(): true if it's another window than before */
  if (!busy) { orig_f_2103be3e(); return; }
  owed = ARG(0); RET(0); set_ESP(ESP() + 4);
}
void menu_begin(void) { if (!original()) busy++; }
void menu_end(void) {
  if (original() || --busy > 0) return;
  busy = 0; if (!owed) return;
  uint8_t r[8]; memcpy(r, CPU, 8); uint32_t s = owed; owed = 0; bridge_call_game(0x2103be3e, 1, &s); memcpy(CPU, r, 8);
}

/* the panels: updateLayout() and setOpen(bool). CInventoryMenu::updateLayout() is in wardrobe.c */
void orig_f_a067dc(void); void orig_f_a2070c(void); void orig_f_a34c94(void); void orig_f_a3bf86(void); void orig_f_a5be42(void);
void orig_f_a2853e(void); void orig_f_a320dc(void);
void f_a067dc(void) { menu_begin(); orig_f_a067dc(); menu_end(); }     /* CCombineMenu::updateLayout */
void f_a2070c(void) { menu_begin(); orig_f_a2070c(); menu_end(); }     /* CEnchantMenu::updateLayout */
void f_a34c94(void) { menu_begin(); orig_f_a34c94(); menu_end(); }     /* CMerchantMenu::updateLayout */
void f_a3bf86(void) { menu_begin(); orig_f_a3bf86(); menu_end(); }     /* CPetMenu::updateLayout */
void f_a5be42(void) { menu_begin(); orig_f_a5be42(); menu_end(); }     /* CStashMenu::updateLayout */
void f_a2853e(void) { menu_begin(); orig_f_a2853e(); menu_end(); }     /* CInventoryMenu::setOpen */
void f_a320dc(void) { menu_begin(); orig_f_a320dc(); menu_end(); }     /* CMerchantMenu::setOpen */
