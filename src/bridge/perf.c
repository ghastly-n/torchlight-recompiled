/* Where the time goes, and even frame timing.

   Slowdown log: every frame is timed in three parts:
     game     the game's own work, including the OpenGL calls it makes
     show     copying the picture to the window
     wait     waiting for the graphics chip and the display (vsync)
   Frames that miss the display's rhythm by a clear margin are written to the file named in TL_PERFLOG with
   what they were doing (drawing calls, textures and files loaded); a summary follows every minute and at the
   end. TL_SLOWMS sets the limit in milliseconds (default: one and a half refresh periods).

   TL_PROF=N adds a profile from frame N on: 1000 times a second of the main thread's processor time, it notes which function
   is running, and lists the busiest at the end (Linux only).

   Even timing: Ogre measured frames in whole milliseconds, so at a steady 60 a second the game was told
   16, 17, 17, 16... and moved things by uneven steps. tl_frame_seconds is measured precisely and, when frames
   keep to the display's rhythm, follows that rhythm evenly. TL_RAWTIME=1 goes back to the original. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "imports.h"
#include "rt_bridge.h"
#include "plat.h"

double tl_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }
static double cpu_now(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }

/* ---- even frame timing ------------------------------------------------------------------------- */
static double sm_clock, sm_debt; static unsigned long sm_frames;
static double period(void) { static double p; static int left; if (left-- <= 0) { p = plat_refresh_period(); left = 300; } return p; }
static void smooth(double dt) {
  double p = period(), out = dt;
  if (p > 0.002 && dt < 0.25) {
    double n = floor(dt / p + 0.5);
    if (n >= 1 && fabs(dt - n * p) < 0.12 * p) {       /* on the display's rhythm: use it */
      sm_debt += dt - n * p; double c = 0.02 * sm_debt; sm_debt -= c;   /* ease back any drift from real time */
      out = n * p + c;
    }
  }
  sm_clock += out; sm_frames++;
}
/* float Ogre::Root::calculateEventTime(unsigned long now, FrameEventTimeType type), type 0 any, 1 started, 2 queued/ended...
   The original returned (now - the previous now) in whole milliseconds. */
void f_2016a5b8(void) {
  static struct { int seen; double clock, real; unsigned long frames; uint32_t now; } last[8];
  uint32_t now = ARG(1), ty = ARG(2) & 7; static int raw = -1; double r = 0, real = tl_now();
  if (raw < 0) raw = getenv("TL_RAWTIME") != NULL;
  if (last[ty].seen) {
    if (raw) r = (double)(now - last[ty].now) / 1000.0;
    else if (last[ty].frames != sm_frames) r = sm_clock - last[ty].clock;   /* a frame was shown since */
    else if (ty) r = real - last[ty].real;                                   /* not showing frames: plain time */
  }
  last[ty].seen = 1; last[ty].clock = sm_clock; last[ty].real = real; last[ty].frames = sm_frames; last[ty].now = now;
  RETF((float)r); set_ESP(ESP() + 4);
}

/* ---- processor speed ---------------------------------------------------------------------------- */
/* A game that waits for the display looks half idle, so the system slows the processor down or moves the game to a
   slow core, and then frames take two or three times as long. Ask for the fast cores at full speed for the
   thread that runs the game. Needs no special rights; where it isn't supported nothing happens. TL_NOBOOST=1: don't. */
#ifdef __linux__
#include <sched.h>
#include <unistd.h>
#include <sys/syscall.h>
static int cap_of(int c) { char p[96]; int v = -1; snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpu_capacity", c); FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &v) != 1) v = -1; fclose(f); } return v; }
static cpu_set_t fast; static int nfast;
static int cpu_mhz(int c) { char p[96]; int v = 0; snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", c); FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &v) != 1) v = 0; fclose(f); } return v / 1000; }
static void boost(void) {
  int n = (int)sysconf(_SC_NPROCESSORS_CONF), best = 0; if (n > CPU_SETSIZE) n = CPU_SETSIZE;
  for (int c = 0; c < n; c++) { int k = cap_of(c); if (k > best) best = k; }
  CPU_ZERO(&fast); for (int c = 0; c < n; c++) if (best > 0 && cap_of(c) >= best * 9 / 10) { CPU_SET(c, &fast); nfast++; }
  if (getenv("TL_NOBOOST")) return;
  int aff = nfast >= 2 && nfast < n ? sched_setaffinity(0, sizeof fast, &fast) == 0 : -1;
  struct { uint32_t size, policy; uint64_t flags; int32_t nice; uint32_t prio; uint64_t rt, dl, per; uint32_t umin, umax; } a;
  memset(&a, 0, sizeof a); a.size = sizeof a; a.flags = 0x08 | 0x10 | 0x20; a.umin = 1024;   /* keep the rest, set the least speed */
  int up = syscall(SYS_sched_setattr, 0, &a, 0) == 0;
  fprintf(stderr, "[tl] processor: game %s, full speed %s\n", aff == 1 ? "on the fast cores" : aff < 0 ? "on any core (all alike)" : "could not be put on the fast cores", up ? "asked for" : "not available on this system");
}
#else
static void boost(void) {}
#endif

/* ---- slowdown log ------------------------------------------------------------------------------- */
enum { G_DRAW, G_TEX, G_SHADER, G_FILE, G_N };
static FILE *plog; static int on = -1;
static double t_end, c_end, t_first, limit; static unsigned long nframes;
static float ring[7200]; static unsigned nring;      /* the last summary period's frame times */
static double s_game, s_show, s_wait, s_cpu; static unsigned long s_n, s_slow, all_n, all_slow, s_miss; static double s_from; static unsigned long s_little;
static unsigned long cnt_last[G_N];
static double skipped_until;
#ifdef __linux__
extern double tl_swap_s, tl_pause_s; extern int tl_hidden;      /* linux/plat_sdl.c */
#else
static double tl_swap_s, tl_pause_s; static int tl_hidden;
#endif
static double s_swap, s_pause; static unsigned long s_hidden;

static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void summary(double now, const char *what) {
  if (s_n < 30) return;
  unsigned n = nring < 7200 ? nring : 7200; static float v[7200]; memcpy(v, ring, n * sizeof *v); qsort(v, n, sizeof *v, cmpf);
  double sum = 0; for (unsigned i = 0; i < n; i++) sum += v[i];
  unsigned k = n / 100 ? n / 100 : 1; double worst = 0; for (unsigned i = n - k; i < n; i++) worst += v[i]; worst /= k;
  char b[512]; snprintf(b, sizeof b,
    "%s %7.1f s: %.1f fps average, slowest 1%% %.1f fps, median %.2f ms, longest %.0f ms | game %.2f + show %.2f + wait %.2f ms, processor %.2f ms per frame | %lu slow, %lu late of %lu frames, %lu on a slow core | wait = swap %.2f + pause %.2f, %lu while hidden",
    what, now - t_first, n / sum * 1000, 1000 / worst, v[n / 2], v[n - 1], s_game / s_n * 1000, s_show / s_n * 1000, s_wait / s_n * 1000, s_cpu / s_n * 1000, s_slow, s_miss, s_n, s_little,
    s_swap / s_n * 1000, s_pause / s_n * 1000, s_hidden);
  if (plog) { fprintf(plog, "%s\n", b); fflush(plog); }
  if (getenv("TL_BENCH")) fprintf(stderr, "[perf] %s\n", b);
  s_game = s_show = s_wait = s_cpu = s_swap = s_pause = 0; s_hidden = 0; s_n = s_slow = s_miss = s_little = 0; nring = 0; s_from = now;
}
static void prof_start(void); static void prof_report(void); static void prof_frame(unsigned long n); static void prof_keep(double cpu);
/* The files asked for during the current frame, named in the log when TL_PROFSLOW is looking for the cause of hitches */
static char asked[24][96]; static unsigned nasked;
void tl_note_file(const char *path) { static int want = -1; if (want < 0) want = getenv("TL_PROFSLOW") != NULL;
  if (want) { if (nasked < 24) { size_t n = strlen(path); snprintf(asked[nasked], sizeof asked[0], "%s", n > 90 ? path + n - 90 : path); } nasked++; } }
static void at_end(void) { if (on > 0) { summary(tl_now(), "END "); prof_report(); if (plog) { fclose(plog); plog = NULL; } on = 0; } }
static void init(void) {
  const char *p = getenv("TL_PERFLOG");
  on = (p && *p) || getenv("TL_BENCH") || getenv("TL_PROF");
  if (!on) return;
  if (p && *p) {
    FILE *f = fopen(p, "r"); long n = 0; if (f) { fseek(f, 0, SEEK_END); n = ftell(f); fclose(f); }
    if (n > 1000000) { char old[4096]; snprintf(old, sizeof old, "%s.old", p); rename(p, old); }   /* keep it small */
    plog = fopen(p, "a");
  }
  t_first = tl_now(); limit = getenv("TL_SLOWMS") ? atof(getenv("TL_SLOWMS")) / 1000 : 0;
  if (plog) { char d[64]; time_t t = time(NULL); strftime(d, sizeof d, "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(plog, "\n==== started %s, display %.1f Hz ====\n", d, period() > 0 ? 1 / period() : 0.0); fflush(plog); }
  atexit(at_end); prof_start();
}
void tl_perf_frame(double t_in, double t_shown, double t_out) {   /* before showing the frame, after copying it, after the swap */
  if (on < 0) { init(); boost(); }
  if (nframes) smooth(t_out - t_end);
  double c = cpu_now();
  if (on && nframes) {
    extern void tl_perf_counts(unsigned long out[4]);
    unsigned long cn[G_N], d[G_N]; tl_perf_counts(cn); for (int i = 0; i < G_N; i++) { d[i] = cn[i] - cnt_last[i]; cnt_last[i] = cn[i]; }
    double dt = t_out - t_end, game = t_in - t_end, show = t_shown - t_in, wait = t_out - t_shown, cpu = c - c_end, p = period();
    double lim = limit > 0 ? limit : p > 0 ? 1.5 * p : 0.025;
    ring[nring++ % 7200] = (float)(dt * 1000);
#ifdef __linux__
    { int c = sched_getcpu(); if (nfast && c >= 0 && !CPU_ISSET(c, &fast)) s_little++; }
#endif
    s_game += game; s_show += show; s_wait += wait; s_cpu += cpu; s_n++; all_n++; s_swap += tl_swap_s; s_pause += tl_pause_s; s_hidden += tl_hidden != 0;
    if (dt > (p > 0 ? 1.25 * p : 0.021)) s_miss++;
    if (dt > lim) {
      s_slow++; all_slow++;
      static double budget = 20, bt; budget += (t_out - bt) * 5; bt = t_out; if (budget > 20) budget = 20;   /* at most ~5 lines a second */
      if (plog && budget >= 1) { budget -= 1;
        const char *why = tl_hidden ? "window hidden" : d[G_FILE] > 2 ? "loading files" : d[G_TEX] > 3 ? "loading textures" : wait > 3 && dt - wait < (p > 0 ? p : 0.0167) ? "waiting to be shown" : wait > game + show ? "graphics or display" : cpu < 0.6 * game ? "held up outside the game" : "game work";
        int where = -1, mhz = 0;
#ifdef __linux__
        where = sched_getcpu(); mhz = cpu_mhz(where);
#endif
        fprintf(plog, "slow %7.1f s  frame %lu: %5.1f ms = game %.1f + show %.1f + wait %.1f, processor %.1f | %lu draws, %lu textures, %lu shaders, %lu files | core %d at %d MHz | swap %.1f, pause %.1f | %s\n",
                t_out - t_first, nframes, dt * 1000, game * 1000, show * 1000, wait * 1000, cpu * 1000, d[G_DRAW], d[G_TEX], d[G_SHADER], d[G_FILE], where, mhz, tl_swap_s * 1000, tl_pause_s * 1000, why);
        if (dt < 1) for (unsigned i = 0; i < nasked && i < 24; i++) fprintf(plog, "      asked for %s\n", asked[i]); }
    }
    if (t_out - s_from > 60 && s_from > 0) summary(t_out, "MIN ");
  }
  if (!nframes) { s_from = t_out; }
  { static double b0 = -1, b1; if (b0 < 0) { b0 = 0; const char *e = getenv("TL_BENCH"); if (e) sscanf(e, "%lf,%lf", &b0, &b1); }   /* TL_BENCH=from,to in seconds: measure only that, then stop */
    static int st; if (b1 > 0 && !st && t_out - t_first >= b0) { st = 1; s_game = s_show = s_wait = s_cpu = s_swap = s_pause = 0; s_hidden = 0; s_n = s_slow = s_miss = s_little = 0; nring = 0; s_from = t_out + 1e6; }
    if (st == 1 && t_out - t_first >= b1) { fflush(NULL); exit(0); }
    if (b1 > 0 ? st == 1 : 1) prof_frame(nframes); prof_keep(c - c_end); nasked = 0; }
  nframes++; t_end = t_out; c_end = c;
}

/* ---- profile ------------------------------------------------------------------------------------ */
#ifdef __linux__
#include <signal.h>
#include <ucontext.h>
#include <dlfcn.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <elf.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
enum { NPC = 1 << 19 };
static unsigned long prof_from; static uintptr_t *pcs; static volatile uint32_t npc; static timer_t ptimer; static int prof_on;
enum { NSTK = 40 }; static uint32_t *stk;   /* TL_PROFSTACK=file: also the call chains, for working out what the busy functions are called for */
static void on_prof(int s, siginfo_t *si, void *u) {
  (void)s; (void)si; ucontext_t *c = u; uint32_t i = npc; if (i >= NPC) return;
#if defined(__aarch64__)
  pcs[i] = (uintptr_t)c->uc_mcontext.pc;
#elif defined(__x86_64__)
  pcs[i] = (uintptr_t)c->uc_mcontext.gregs[REG_RIP];
#endif
  if (stk) {      /* the game's call chain, from its frame pointers: return addresses, nearest first */
    uint32_t *o = stk + (size_t)i * NSTK, bp, sp, k = 0; memcpy(&bp, CPU + 0x14, 4); memcpy(&sp, CPU + 0x10, 4);
    memcpy(&o[k++], MEM + sp, 4);
    while (k < NSTK && bp > 0x1000 && bp < 0xF0000000u) { uint32_t nx; memcpy(&o[k++], MEM + bp + 4, 4); memcpy(&nx, MEM + bp, 4); if (nx <= bp) break; bp = nx; }
  }
  npc = i + 1;
}
static void prof_go(void) {
  struct itimerspec it; memset(&it, 0, sizeof it); it.it_value.tv_nsec = it.it_interval.tv_nsec = 1000003; timer_settime(ptimer, 0, &it, NULL);
}
static void prof_start(void) {
  if (!getenv("TL_PROF")) return;
  pcs = calloc(NPC, sizeof *pcs); if (!pcs) return;
  struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_prof; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigaction(SIGPROF, &sa, NULL);
  struct sigevent se; memset(&se, 0, sizeof se); se.sigev_notify = 4 /* SIGEV_THREAD_ID */; se.sigev_signo = SIGPROF;
  *(int *)&se._sigev_un = (int)syscall(SYS_gettid);
  if (timer_create(CLOCK_THREAD_CPUTIME_ID, &se, &ptimer)) { perror("[perf] profile"); return; }
  if (getenv("TL_PROFSTACK")) stk = calloc((size_t)NPC * NSTK, 4);
  prof_on = 1; prof_from = (unsigned long)atol(getenv("TL_PROF"));
}
/* TL_PROFSLOW=ms: keep only the samples of frames that took at least so much processor time (level loads aside) */
static void prof_keep(double cpu) {
  static double least = -1; static uint32_t mark; if (least < 0) least = getenv("TL_PROFSLOW") ? atof(getenv("TL_PROFSLOW")) / 1000 : 0;
  if (least > 0 && prof_on == 2) { if (cpu < least || cpu > 1) npc = mark; mark = npc; }
}
static void prof_frame(unsigned long n) { if (prof_on == 1 && n >= prof_from) { prof_on = 2; prof_go(); } }
typedef struct { uintptr_t p; const char *name; } FP;
static int cmpfp(const void *a, const void *b) { uintptr_t x = ((const FP *)a)->p, y = ((const FP *)b)->p; return x < y ? -1 : x > y; }
typedef struct { char name[96]; uint32_t n; } HN;
static int cmphn(const void *a, const void *b) { uint32_t x = ((const HN *)a)->n, y = ((const HN *)b)->n; return x > y ? -1 : x < y; }
static void prof_report(void) {
  if (!prof_on) return; timer_delete(ptimer); prof_on = 0;
  uint32_t n = npc; if (!n) return;
  if (stk) { FILE *o = fopen(getenv("TL_PROFSTACK"), "wb"); if (o) { fwrite(stk, 4 * NSTK, n, o); fclose(o); } }
  /* function names come from the program file's own symbol table */
  FP *f = NULL; size_t nf = 0; int fd = open("/proc/self/exe", O_RDONLY); struct stat st; const char *e;
  if (fd < 0 || fstat(fd, &st) || (e = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0)) == MAP_FAILED) return;
  Dl_info self; memset(&self, 0, sizeof self); dladdr((void *)(uintptr_t)tl_now, &self);
  const Elf64_Ehdr *eh = (const void *)e; const Elf64_Shdr *sh = (const void *)(e + eh->e_shoff); uintptr_t base = eh->e_type == ET_DYN ? (uintptr_t)self.dli_fbase : 0;
  for (int i = 0; i < eh->e_shnum; i++) if (sh[i].sh_type == SHT_SYMTAB) {
    const Elf64_Sym *sy = (const void *)(e + sh[i].sh_offset); size_t ns = sh[i].sh_size / sizeof *sy; const char *str = e + sh[sh[i].sh_link].sh_offset;
    f = malloc((ns + 1) * sizeof *f); for (size_t k = 0; k < ns; k++) if (ELF64_ST_TYPE(sy[k].st_info) == STT_FUNC && sy[k].st_value) { f[nf].p = base + sy[k].st_value; f[nf++].name = str + sy[k].st_name; }
  }
  if (f) qsort(f, nf, sizeof *f, cmpfp);
  HN *h = calloc(8192, sizeof *h); uint32_t nh = 0, game = 0, lib = 0, bridge = 0;
  for (uint32_t i = 0; i < n; i++) {
    char nm[96]; Dl_info di; memset(&di, 0, sizeof di);
    if (dladdr((void *)pcs[i], &di) && di.dli_fbase != self.dli_fbase) { const char *b = strrchr(di.dli_fname, '/'); snprintf(nm, sizeof nm, "%.40s %.50s", b ? b + 1 : di.dli_fname, di.dli_sname ? di.dli_sname : ""); lib++; }
    else if (!di.dli_fbase) { snprintf(nm, sizeof nm, "(system or generated code)"); lib++; }
    else {
      size_t lo = 0, hi = nf; while (lo < hi) { size_t m = (lo + hi) / 2; if (f[m].p <= pcs[i]) lo = m + 1; else hi = m; }
      const char *fn = lo ? f[lo - 1].name : "?";
      int g = fn[0] == 'f' && fn[1] == '_' && fn[2] >= '0' && fn[2] <= 'f' && strspn(fn + 2, "0123456789abcdef") == strlen(fn + 2);
      snprintf(nm, sizeof nm, g ? "game 0x%s" : "port %s", g ? fn + 2 : fn); if (g) game++; else bridge++;
    }
    uint32_t k = 0; while (k < nh && strcmp(h[k].name, nm)) k++;
    if (k == nh) { if (nh == 8192) continue; strcpy(h[nh++].name, nm); }
    h[k].n++;
  }
  qsort(h, nh, sizeof *h, cmphn);
  FILE *o = plog ? plog : stderr;
  fprintf(o, "PROFILE %u samples (about 1 ms each): game code %.1f%%, port %.1f%%, OpenGL driver and system %.1f%%\n", n, 100.0 * game / n, 100.0 * bridge / n, 100.0 * lib / n);
  for (uint32_t k = 0; k < nh && k < 60; k++) fprintf(o, "PROFILE %5.2f%%  %s\n", 100.0 * h[k].n / n, h[k].name);
  free(h); free(f);
}
#else
static void prof_start(void) {} static void prof_report(void) {} static void prof_frame(unsigned long n) { (void)n; } static void prof_keep(double cpu) { (void)cpu; }
#endif
