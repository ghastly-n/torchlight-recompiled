/* Bridge: Steam (offline stand-in). FMOD Ex is in fmod.c.
   Steam interfaces are fake C++ objects whose vtable slots all route to one handler (steam_slot). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imports.h"
#include "rt_bridge.h"
#include "entry.h"
/* Whether the game runs as the full version or the demo. Steam gives the full version's files only to accounts that
   own it, so regen.py sets this to 1 when every file, the game data included, is that download to the last byte.
   Anything else runs as the demo. */
#ifndef TL_FULL_GAME
#define TL_FULL_GAME 0
#endif
#define B(name) static void name(void)

static uint32_t steam_obj[8];
static const char *steam_names[8] = {"SteamUser", "SteamUserStats", "SteamApps", "SteamUtils", "SteamRemoteStorage", "SteamClient"};
static void steam_method(void) {
  if (tl_trace) {
    const char *who = "?"; for (int i = 0; i < 6; i++) if (steam_obj[i] == ARG(0)) who = steam_names[i];
    fprintf(stderr, "[tl]    %s method called -> 0 (offline)\n", who);
  }
  RET(0);
}
/* each vtable slot gets its own entry so a call knows which method it is */
static void steam_slot(int iface, int slot);
#define S1(n) static void ss_##n(void) { steam_slot(cur_iface_of(ARG(0)), n); }
static int cur_iface_of(uint32_t obj) { for (int i = 0; i < 6; i++) if (steam_obj[i] == obj) return i; return -1; }
#define S10(n) S1(n##0) S1(n##1) S1(n##2) S1(n##3) S1(n##4) S1(n##5) S1(n##6) S1(n##7) S1(n##8) S1(n##9)
S10() S10(1) S10(2) S10(3) S10(4) S10(5)
#define R1(n) ss_##n,
#define R10(n) R1(n##0) R1(n##1) R1(n##2) R1(n##3) R1(n##4) R1(n##5) R1(n##6) R1(n##7) R1(n##8) R1(n##9)
static void (*const SS[60])(void) = { R10() R10(1) R10(2) R10(3) R10(4) R10(5) };
static uint32_t steam_iface(int i) {
  if (!steam_obj[i]) {
    uint32_t vt = g_malloc(4 * 60);
    for (int s = 0; s < 60; s++) { char *nm = malloc(48); snprintf(nm, 48, "%s slot %d", steam_names[i], s); wr32(vt + 4 * s, tl_cb_addr(SS[s], nm)); }
    steam_obj[i] = g_malloc(16); wr32(steam_obj[i], vt);
  }
  return steam_obj[i];
}
/* ISteamRemoteStorage (Steam Cloud), kept as files in <home>/steamcloud */
#include <sys/stat.h>
#include <dirent.h>
/* ISteamRemoteStorage, like Steam with nothing in the cloud: the game keeps its saves where the original
   does (~/Library/Application Support/runic games/torchlight/save); uploads are accepted but not kept */
static void remote_storage(int slot) {
  switch (slot) {
    case 0: RET(1); return;                                                     /* FileWrite: accepted */
    case 6: if (ARG(1)) wr32(ARG(1), 100u << 20); if (ARG(2)) wr32(ARG(2), 100u << 20); RET(1); return;   /* GetQuota */
    default: RET(0); return;                                                    /* sizes, reads, exists, count, names: nothing there */
  }
}
static void steam_slot(int iface, int slot) {
  static int slog = -1, ssub = -1; if (slog < 0) { slog = getenv("TL_STEAMLOG") != NULL; ssub = TL_FULL_GAME && getenv("TL_STEAM_DEMO") == NULL; }
  if (slog) {
    fprintf(stderr, "[steam] %s slot %d args %x %x %x %x", iface >= 0 ? steam_names[iface] : "?", slot, ARG(1), ARG(2), ARG(3), ARG(4));
    if (ARG(1) > 0x1000 && ARG(1) < 0xF0000000u && MEM[ARG(1)] >= 32 && MEM[ARG(1)] < 127) fprintf(stderr, " \"%.60s\"", (char *)P(ARG(1)));
    fprintf(stderr, "\n");
  }
  if (iface == 4) { remote_storage(slot); return; }
  if (iface == 2 && ssub && (slot == 0 || slot == 6)) { RET(1); return; }   /* ISteamApps: BIsSubscribed, BIsSubscribedApp */
  RET(0);
}
B(b_SteamAPI_Init) { fprintf(stderr, "[tl] Steam: running offline (stand-in interfaces)\n"); RET(1); }
B(b_SteamAPI_RestartAppIfNecessary) { RET(0); }
B(b_SteamNop) { RET(0); }
B(b_SteamUser) { RET(steam_iface(0)); }
B(b_SteamUserStats) { RET(steam_iface(1)); }
B(b_SteamApps) { RET(steam_iface(2)); }
B(b_SteamUtils) { RET(steam_iface(3)); }
B(b_SteamRemoteStorage) { RET(steam_iface(4)); }
B(b_SteamClient) { RET(steam_iface(5)); }

static const struct { const char *name; BridgeFn fn; } TF[] = {
  {"_SteamAPI_Init", b_SteamAPI_Init}, {"_SteamAPI_RestartAppIfNecessary", b_SteamAPI_RestartAppIfNecessary},
  {"_SteamAPI_RegisterCallback", b_SteamNop}, {"_SteamAPI_UnregisterCallback", b_SteamNop},
  {"_SteamAPI_RunCallbacks", b_SteamNop}, {"_SteamAPI_Shutdown", b_SteamNop},
  {"_SteamUser", b_SteamUser}, {"_SteamUserStats", b_SteamUserStats}, {"_SteamApps", b_SteamApps},
  {"_SteamUtils", b_SteamUtils}, {"_SteamRemoteStorage", b_SteamRemoteStorage}, {"_SteamClient", b_SteamClient},
};
BridgeFn bridge_lookup_steam_fmod(const char *name) {
  for (size_t i = 0; i < sizeof TF / sizeof TF[0]; i++) if (!strcmp(TF[i].name, name)) return TF[i].fn;
  return NULL;
}
