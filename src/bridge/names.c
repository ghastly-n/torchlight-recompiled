/* When something drops, the game goes through every item that could, asking each for some ten properties by name, and
   for each question compares that name with the names of all the item's properties, looking every one of those up in a
   table first. The first drop of a kind took a twentieth of a second and more. But the table holds each name only once,
   with a number, and the properties hold those numbers: look up the number of the wanted name, and compare numbers. */
#include <stdio.h>
#include <string.h>
#include "rt_bridge.h"

/* std::wstring: a pointer to the characters, with their count 12 bytes before them */
static int wcmp_(uint32_t a, uint32_t b) {
  uint32_t n = rd32(a - 12), m = rd32(b - 12), k = n < m ? n : m;
  for (uint32_t i = 0; i < k; i++) { int32_t x = (int32_t)rd32(a + 4 * i), y = (int32_t)rd32(b + 4 * i); if (x != y) return x < y ? -1 : 1; }
  return n < m ? -1 : n > m;
}
/* TRepository<std::wstring>: a map from number to name at 4 (its size at 0x18), one from name to number at 0x1c (the root
   at 0x24, its size at 0x30), and at 0x4c the name of what has no number. Nodes: left 8, right 0xc, name 0x10, number 0x14. */
static uint32_t number_of(uint32_t rep, uint32_t name) {
  for (uint32_t n = rd32(rep + 0x24); n;) { int c = wcmp_(name, rd32(n + 0x10)); if (!c) return rd32(n + 0x14); n = rd32(n + (c < 0 ? 8 : 0xc)); }
  return 0xffffffff;
}
/* the last names asked for: the same few come again for every item. A table that has had a name added or removed since
   counts as another one (it numbers names from the counter at 0, never twice) */
static uint32_t remembered(uint32_t rep, uint32_t name) {
  enum { LEN = 38 }; static struct { uint32_t rep, next, size, len, id, text[LEN]; } mem[64];
  uint32_t n = rd32(name - 12), h = rep; if (n > LEN) return number_of(rep, name);
  for (uint32_t i = 0; i < n; i++) h = (h ^ rd32(name + 4 * i)) * 16777619u;
  h ^= h >> 15; uint32_t next = rd32(rep), size = rd32(rep + 0x30);
  uint32_t k = h & 63;
  if (mem[k].rep == rep && mem[k].next == next && mem[k].size == size && mem[k].len == n && !memcmp(mem[k].text, MEM + name, 4 * n)) return mem[k].id;
  mem[k].rep = rep; mem[k].next = next; mem[k].size = size; mem[k].len = n; memcpy(mem[k].text, MEM + name, 4 * n); return mem[k].id = number_of(rep, name);
}
static uint32_t find(uint32_t group, uint32_t name) {
  uint32_t v = rd32(group + 0x10), n = rd32(group + 0x14), rep = 0, want = 0, unnamed = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t e = rd32(v + 4 * i), r = rd32(e + 0x18), id = rd32(e + 0x14);     /* a property: its name's number, and the table */
    if (!r) { if (!wcmp_(rd32(0x1302814), name)) return e; continue; }
    if (r != rep) { rep = r; want = remembered(r, name); unnamed = !wcmp_(rd32(r + 0x4c), name); }
    if (id == want && id != 0xffffffff) return e;
    if (unnamed && (id == 0xffffffff || !rd32(r + 0x18))) return e;
  }
  return 0;
}
void f_60b2a0(void) {     /* CDataValue *CDataGroup::GetDataValueByName(const std::wstring &) */
  uint32_t r = find(ARG(0), rd32(ARG(1)));
#ifdef TL_NAMES_ORIG      /* a test build; src/weak/TorchlightMac/TorchlightMac_00600000.h then also needs, for f_60b2a0 and f_60bf9e: void f_X(void); void f_X_original(void) __attribute__((alias("f_X"))); */
  void f_60b2a0_original(void); static unsigned long n, bad, none; uint32_t o; f_60b2a0_original(); memcpy(&o, CPU, 4); n++; none += !o;
  if (o != r && bad++ < 20) fprintf(stderr, "[names] %x, original %x\n", r, o);
  if (n % 500000 == 0) fprintf(stderr, "[names] %lu lookups compared, %lu different, %lu found nothing\n", n, bad, none);
#else
  RET(r); set_ESP(ESP() + 4);
#endif
}
/* the text with a number, also asked for each property that is read. Nodes of that map: number 0x10, text 0x14 */
void f_60bf9e(void) {     /* std::wstring *TRepository<std::wstring>::getItem(unsigned) */
  uint32_t rep = ARG(0), id = ARG(1), r = rep + 0x4c;
  if (id != 0xffffffff && rd32(rep + 0x18))
    for (uint32_t n = rd32(rep + 0xc); n;) { uint32_t k = rd32(n + 0x10); if (k == id) { r = n + 0x14; break; } n = rd32(n + (id < k ? 8 : 0xc)); }
#ifdef TL_NAMES_ORIG
  void f_60bf9e_original(void); static unsigned long n, bad; uint32_t o; f_60bf9e_original(); memcpy(&o, CPU, 4); n++;
  if (o != r && bad++ < 20) fprintf(stderr, "[names] text %x, original %x\n", r, o);
  if (n % 1000000 == 0) fprintf(stderr, "[names] %lu texts compared, %lu different\n", n, bad);
#else
  RET(r); set_ESP(ESP() + 4);
#endif
}
