#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
/* Loads the game's 32-bit image, binds imports like dyld, runs static initializers, then the entry point. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#ifdef __linux__
#include <sys/resource.h>
#include <unistd.h>
#endif
#include "entry.h"
#include "imports.h"
#include "rt_bridge.h"
void rt_call(uint32_t t); void tl_bind(void);
static void call_game(uint32_t fn) {        /* host -> game call with a fake return address */
  uint32_t sp = ESP() - 4; wr32(sp, 0xfeedface); set_ESP(sp);
  rt_call(fn);
}
char **tl_argv; char tl_self[4096];
int main(int argc, char **argv) {
#ifdef __linux__
  /* the recompiled code nests deeply on the host stack: give it 64 MB, as the Mac build gets from its
     linker flags. The main thread's stack size is fixed when the program starts, so start again. */
  { struct rlimit r; const rlim_t want = 64ul << 20;
    if (!getenv("TL_STACK_SET") && !getrlimit(RLIMIT_STACK, &r) && r.rlim_cur != RLIM_INFINITY && r.rlim_cur < want) {
      r.rlim_cur = (r.rlim_max == RLIM_INFINITY || r.rlim_max >= want) ? want : r.rlim_max;
      setenv("TL_STACK_SET", "1", 1);
      if (!setrlimit(RLIMIT_STACK, &r)) execv("/proc/self/exe", argv);
    } }
#endif
  /* remember how we were started, with absolute paths: the game changes directory, and restarts itself
     (through LSOpenApplication) to apply display settings */
  if (!realpath(argv[0], tl_self)) snprintf(tl_self, sizeof tl_self, "%s", argv[0]);
  static char img_abs[4096], *args[3]; args[0] = tl_self; args[1] = argc > 1 ? argv[1] : "image.bin"; args[2] = NULL;
  if (realpath(args[1], img_abs)) args[1] = img_abs;
  tl_argv = args;
#ifdef TL_MEM_BASE
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
  void *mem = mmap(MEM, 1ULL << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
  if (mem != (void *)MEM) { fprintf(stderr, "[tl] could not reserve the game's memory at %p (got %p)\n", (void *)MEM, mem); return 1; }
#else
  MEM = mmap(NULL, 1ULL << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
#endif
  FILE *f = fopen(argc > 1 ? argv[1] : "image.bin", "rb"); uint32_t a, s;
  if (!f) { perror("image"); return 1; }
  while (fread(&a, 4, 1, f) == 1 && fread(&s, 4, 1, f) == 1) fread(MEM + a, 1, s, f);
  fclose(f);
  tl_trace = getenv("TL_TRACE") != NULL;
  tl_bind();
  uint32_t sp = 0xbff00000u, prog = 0xbff10000u;
  strcpy((char *)MEM + prog, "TorchlightMac");
  uint32_t init[] = {1, prog, 0, 0};
  memcpy(MEM + sp, init, sizeof init);
  set_ESP(sp - 64);
  fprintf(stderr, "[tl] running %zu static initializers\n", tl_ninitfuncs);
  for (size_t i = 0; i < tl_ninitfuncs; i++) {
    if (tl_trace) fprintf(stderr, "[tl] initializer %zu/%zu at 0x%x\n", i + 1, tl_ninitfuncs, tl_initfuncs[i]);
    call_game(tl_initfuncs[i]);
  }
  fprintf(stderr, "[tl] initializers done; entering game at 0x%x\n", GAME_ENTRY);
  set_ESP(sp);
  rt_call(GAME_ENTRY);
  fprintf(stderr, "[tl] returned from entry\n");
  tl_report();
  return 0;
}
