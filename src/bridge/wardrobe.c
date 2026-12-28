/* Changing a piece of armour made the game stop for some 80 thousandths of a second. Each change builds the character's
   model again out of the models of all its pieces, and three things made that take much longer than it needs:
     - afterwards the pieces' models were unloaded, only to be read and worked out again at the next change (scenery
       that happened to be out of sight went with them): they stay now
     - swapping one piece for another built the model twice, first without either of them: once is enough
     - the inventory was laid out again after every step of a click, up to four times: once at the end will do
   TL_ORIGWARDROBE=1 does it all as the original. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "rt_bridge.h"
#include "menus.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
void orig_f_2015f93e(void); void orig_f_376054(void); void orig_f_376732(void); void orig_f_99eebe(void);
void orig_f_9a3ada(void); void orig_f_9e7274(void); void orig_f_a29ae4(void);
static int original(void) { static int o = -1; if (o < 0) o = getenv("TL_ORIGWARDROBE") != NULL; return o; }

/* After a level is loaded, the models, materials and pictures nobody uses are unloaded. The pieces a character wears count
   among those, as only the model made out of them is in use, and had to be read again at the first change of armour in the
   new level. Leave them alone: all of them together are less than 20 MB. */
static void spare_wardrobe(uint32_t manager, int by) {   /* the table of resources: buckets from 0x20 to 0x24; next 0, name 4, use count 0x10 */
  for (uint32_t b = rd32(manager + 0x20), e = rd32(manager + 0x24); b < e; b += 4)
    for (uint32_t n = rd32(b); n; n = rd32(n))
      if (!strncasecmp((char *)MEM + rd32(n + 4), "media/wardrobe/", 15)) { uint32_t c = rd32(n + 0x10); if (c) wr32(c, rd32(c) + by); }
}
void f_2015f93e(void) {   /* void Ogre::ResourceManager::unloadUnreferencedResources(bool reloadableOnly) */
  if (original()) { orig_f_2015f93e(); return; }
  if (rd32(ESP()) == 0x9a1d93 /* called at the end of CWardrobe::update */) { set_ESP(ESP() + 4); return; }
  uint32_t m = ARG(0); spare_wardrobe(m, 1); orig_f_2015f93e(); spare_wardrobe(m, -1);
}

/* ---- the model: once for a swap ------------------------------------------------------------------------ */
static int swapping;                         /* taking off a piece that is being replaced */
static uint32_t owed_to, owed_inv, owner;    /* a rebuild left out so far: the wardrobe, the inventory, the character */
static void settle(void) {                   /* no other rebuild came: do it after all */
  if (!owed_to) return;
  uint32_t a[2] = {owed_to, owed_inv}, c = owner; owed_to = 0; bridge_call_game(0x99eebe, 2, a); bridge_call_game(0x961e4a /* CCharacter::getBones */, 1, &c);
}
void f_99eebe(void) {     /* void CWardrobe::update(CInventory *) */
  if (swapping && rd32(ESP()) == 0x9632aa /* from CCharacter::equipmentUnequipped, whose frame has the character */) {
    uint32_t ebp; memcpy(&ebp, CPU + 0x14, 4); owed_to = ARG(0); owed_inv = ARG(1); owner = rd32(ebp + 8); set_ESP(ESP() + 4); return; }
  if (owed_to == ARG(0)) owed_to = 0;
  orig_f_99eebe();
}

/* ---- the inventory: once for a click -------------------------------------------------------------------- */
static int held; static uint32_t menus[4]; static int nmenus;
void f_a29ae4(void) {     /* void CInventoryMenu::updateLayout() */
  uint32_t m = ARG(0);
  if (held) {
    int k = 0; while (k < nmenus && menus[k] != m) k++;
    if (k < 4) { if (k == nmenus) menus[nmenus++] = m; set_ESP(ESP() + 4); return; }
  }
  menu_begin(); orig_f_a29ae4(); menu_end();
}
static void release(void) {
  if (--held > 0) return;
  held = 0; int n = nmenus; nmenus = 0; menu_begin(); for (int i = 0; i < n; i++) bridge_call_game(0xa29ae4, 1, &menus[i]); menu_end();
}

void f_376054(void) {     /* bool CInventory::removeEquipment(CEquipment *) */
  uint32_t from = rd32(ESP());
  if (original()) { orig_f_376054(); return; }
  /* a right click on a piece in the bag: this one comes off, the new one goes on, this one goes into the bag. The last
     step (f_376732 below) always follows. Or a click with a new piece on the one that's worn. */
  int right = from == 0x9f0f27, drop = from == 0x9e87f6 || from == 0x9e880e || from == 0x9e8840;
  if (right) held++;
  swapping = right || (drop && held); orig_f_376054(); swapping = 0;
}
void f_9a3ada(void) {     /* bool CInventory::equipEquipmentIntoFirstFreeLocation(CEquipment *) */
  int right = rd32(ESP()) == 0x9f0f3c; orig_f_9a3ada();
  if (right && owed_to) { uint8_t r[8]; memcpy(r, CPU, 8); settle(); memcpy(CPU, r, 8); }
}
void f_376732(void) {     /* CInventory::pickupEquipment(CEquipment *, bool) */
  int right = rd32(ESP()) == 0x9f0f8a && held; orig_f_376732();
  if (right) { uint8_t r[8]; memcpy(r, CPU, 8); release(); memcpy(CPU, r, 8); }
}
void f_9e7274(void) {     /* CGameUI::menuItemClick(CCharacter *, CSubMenu *, int, bool) */
  if (original()) { orig_f_9e7274(); return; }
  held++; orig_f_9e7274(); uint8_t r[8]; memcpy(r, CPU, 8); settle(); release(); memcpy(CPU, r, 8);
}
