/* Picking up, putting on or taking off an item made the game stop for a twentieth of a second: it works out all 145
   bonuses for all 8 kinds of damage again, and for each asks every item in 12 places, looking through the whole
   inventory for each place. Nearly all of the answers are 0, which can be seen from the totals every item keeps. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "rt_bridge.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);

/* The inventory's list at 0x1c (first, count): entries with the item at 8 and its place at 0xc. The first with a place counts. */
static uint32_t in_slot(uint32_t inv, uint32_t slot) {
  uint32_t v = rd32(inv + 0x1c), n = rd32(inv + 0x20);
  for (uint32_t i = 0; i < n; i++) { uint32_t e = rd32(v + 4 * i); if (e && rd32(e + 0xc) == slot) return rd32(e + 8); }
  return 0;
}
void f_374f76(void) {     /* CEquipment *CInventory::getEquipmentInSlot(unsigned) */
  RET(in_slot(ARG(0), ARG(1))); set_ESP(ESP() + 4);
}
/* a unit's bonuses are kept by its CEffectManager, which has the total of each type at 0x50 */
static int nothing(uint32_t manager, uint32_t type) { float t; memcpy(&t, MEM + manager + 0x50 + 4 * type, 4); return t == 0; }
static int unit_nothing(uint32_t unit, uint32_t type) {
  if (rd32(rd32(unit) + 0x124) != 0x947e8a) return 0;      /* not the usual CBaseUnit::getEffectValue: ask it */
  uint32_t m = rd32(unit + 0x15c); return !m || nothing(m, type);
}
static int all_nothing(uint32_t inv, uint32_t type) {
  if (!nothing(rd32(inv + 0x10), type)) return 0;
  uint32_t v = rd32(inv + 0x1c), n = rd32(inv + 0x20), seen = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t e = rd32(v + 4 * i), slot, it; if (!e || (slot = rd32(e + 0xc)) > 11 || (seen >> slot & 1)) continue;
    seen |= 1u << slot; if (!(it = rd32(e + 8))) continue;
    if (!unit_nothing(it, type)) return 0;
    uint32_t s = rd32(it + 0x2cc), k = rd32(it + 0x2d0); for (uint32_t j = 0; j < k; j++) if (!unit_nothing(rd32(s + 4 * j), type)) return 0;   /* what's set into it */
  }
  return 1;
}
/* what one unit adds: rounded up, as the game does */
static float adds(uint32_t unit, uint32_t type, uint32_t damage) {
  uint32_t a[5] = {unit, 0, type, 0, damage}; double d; bridge_call_game(rd32(rd32(unit) + 0x124), 5, a); memcpy(&d, CPU + 0x1100, 8); return ceilf((float)d);
}
static float bonus(uint32_t inv, uint32_t type, uint32_t damage) {
  float sum = 0; double d;
  for (uint32_t slot = 0; slot < 12; slot++) {
    uint32_t it = in_slot(inv, slot); if (!it) continue;
    sum += adds(it, type, damage);
    for (uint32_t j = 0; j < rd32(it + 0x2d0); j++) sum += adds(rd32(rd32(it + 0x2cc) + 4 * j), type, damage);
  }
  uint32_t a[4] = {rd32(inv + 0x10), 0, type, damage}; bridge_call_game(0x291234, 4, a); memcpy(&d, CPU + 0x1100, 8);
  return ceilf((float)d) + sum;
}
void f_375666(void) {     /* float CInventory::calculateEffectValue(EEFFECT_TYPE, EDAMAGE_TYPES) */
  uint32_t inv = ARG(0), type = ARG(1), damage = ARG(2); int none = all_nothing(inv, type); float v = none ? 0 : bonus(inv, type, damage);
#ifdef TL_GEAR_ORIG       /* a test build; src/weak/TorchlightMac/TorchlightMac_00370000.h then also needs: void f_375666(void); void f_375666_original(void) __attribute__((alias("f_375666"))); */
  void f_375666_original(void); double o; f_375666_original(); memcpy(&o, CPU + 0x1100, 8); static unsigned long n, bad, some; n++; some += o != 0;
  if ((float)o != v && bad++ < 20) fprintf(stderr, "[gear] bonus %u damage %u: %g, original %g\n", type, damage, v, o);
  if (n % 1160 == 0) fprintf(stderr, "[gear] %lu bonuses compared, %lu different, %lu not zero\n", n, bad, some);
#else
  RETF(v); set_ESP(ESP() + 4);
#endif
}
