/* The first time a kind of monster appears, some twenty files with its animations are read, and that stopped the game for
   a tenth of a second. The engine (Ogre) unpacks a model from the archive in one go, but reads an animation straight from
   the archive, two or four bytes at a time: do for animations what Ogre::Mesh::prepareImpl() does for models.
   TL_ORIGANIMS=1: as the original. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rt_bridge.h"
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);
void orig_f_20155934(void);
void f_20155934(void) {   /* DataStreamPtr Ogre::ResourceGroupManager::openResource(name, group, searchGroups, resource) */
  static int o = -1; if (o < 0) o = getenv("TL_ORIGANIMS") != NULL;
  uint32_t from = rd32(ESP()), out = ARG(0), name = ARG(2);
  orig_f_20155934();
  if (o || from != 0x201a8f09 /* called from Ogre::Skeleton::loadImpl */ || !rd32(out + 4)) return;
  static uint32_t tmp; if (!tmp) tmp = g_malloc(16);
  uint8_t r[8]; memcpy(r, CPU, 8);
  uint32_t mem, alloc[4] = {0x1c, 0, 0, 0}; bridge_call_game(0x2023805a /* Ogre's allocBytes */, 4, alloc); memcpy(&mem, CPU, 4);
  uint32_t make[4] = {mem, name, out, 1}; bridge_call_game(0x20065aba /* MemoryDataStream(name, stream, freeOnClose) */, 4, make);
  uint32_t ptr[3] = {tmp, mem, 0}; bridge_call_game(0x20083e70 /* DataStreamPtr(MemoryDataStream *) */, 3, ptr);
  uint32_t set[2] = {out, tmp}; bridge_call_game(0x200e7d6c /* out = tmp */, 2, set);
  bridge_call_game(0x2009430c /* ~DataStreamPtr */, 1, &tmp);
  memcpy(CPU, r, 8);
}
