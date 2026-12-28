/* Bridge: the part of FMOD Ex that Torchlight uses, as a small software mixer.
   Sounds come in through the game's own file callbacks (System::setFileSystem), are decoded (WAV PCM, Ogg
   Vorbis via vorbis.c), mixed to 44.1 kHz stereo on each System::update, and handed to the platform layer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "imports.h"
#include "rt_bridge.h"
#include "plat.h"
#include "vorbis.h"
/* Decoding and mixing run on their own thread (another core). Each System::update starts a job; every other
   call from the game first waits until the job is done, so the two never touch the sounds at the same time.
   TL_THREADS=0 mixes on the game's thread. */
#include <pthread.h>
#include <stdatomic.h>
static _Atomic int job; static int threaded = -1; static pthread_mutex_t jm = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t jc = PTHREAD_COND_INITIALIZER, jd = PTHREAD_COND_INITIALIZER;
static inline void settle(void) {
  if (__builtin_expect(!atomic_load_explicit(&job, memory_order_acquire), 1)) return;
  pthread_mutex_lock(&jm); while (atomic_load(&job)) pthread_cond_wait(&jd, &jm); pthread_mutex_unlock(&jm);
}
#define B(name) static void name##_(void); static void name(void) { settle(); name##_(); } static void name##_(void)
extern uint32_t bridge_call_game(uint32_t fn, int nargs, const uint32_t *args);

enum { OUT_RATE = 44100, MAXCH = 64, MAXSND = 4096, MAXGRP = 64 };
enum { T_SYSTEM = 1, T_SOUND, T_CHANNEL, T_CGROUP, T_SGROUP, T_DSP };
#define MAGIC 0x444f4d46u   /* "FMOD" */

static uint32_t new_handle(int type, int index) {
  uint32_t o = g_malloc(16); wr32(o, MAGIC); wr32(o + 4, (uint32_t)type); wr32(o + 8, (uint32_t)index); wr32(o + 12, 0);
  return o;
}
static int handle_index(uint32_t o, int type) {
  if (!o || rd32(o) != MAGIC || rd32(o + 4) != (uint32_t)type) return -1;
  return (int)rd32(o + 8);
}

typedef struct { int used; float vol; int mute; int maxaud, behavior; uint32_t handle; } Group;
static Group cgroups[MAXGRP], sgroups[MAXGRP];
typedef struct {
  int used; float *pcm; long frames; int ch, rate; int loop; int sgroup;
  uint8_t *file; VorbisDec *vd; int stream;   /* streams decode while playing */
  float *sbuf; long sbuf_frames, sbuf_pos;    /* stream decode buffer */
  uint32_t handle;
} Sound;
static Sound sounds[MAXSND];
typedef struct { int used, playing, paused, mute; int snd; double pos; float vol; int cgroup; unsigned long started; uint32_t handle, gen; } Chan;
static Chan chans[MAXCH];
static unsigned long play_counter;
static uint32_t fs_open, fs_close, fs_read, fs_seek;
static int audio_ok;

/* ---- loading ---- */
static uint8_t *load_via_game(uint32_t name, uint32_t unicode, long *len) {
  uint32_t scratch = g_malloc(16);   /* filesize, handle, userdata */
  memset(P(scratch), 0, 16);
  uint32_t a[5] = {name, unicode, scratch, scratch + 4, scratch + 8};
  if (!fs_open || bridge_call_game(fs_open, 5, a) != 0) { g_free(scratch); return NULL; }
  uint32_t size = rd32(scratch), h = rd32(scratch + 4), ud = rd32(scratch + 8);
  uint8_t *buf = malloc(size ? size : 1); uint32_t chunk = 65536, gbuf = g_malloc(chunk), got = 0;
  while (got < size) {
    uint32_t want = size - got < chunk ? size - got : chunk; wr32(scratch + 12, 0);
    uint32_t r[5] = {h, gbuf, want, scratch + 12, ud};
    uint32_t res = bridge_call_game(fs_read, 5, r); uint32_t n = rd32(scratch + 12);
    if (n > want) n = want;
    memcpy(buf + got, P(gbuf), n); got += n;
    if (n == 0 || (res != 0 && res != 18 /* FMOD_ERR_FILE_EOF */)) break;
  }
  uint32_t c[2] = {h, ud}; bridge_call_game(fs_close, 2, c);
  g_free(gbuf); g_free(scratch);
  *len = (long)got; return buf;
}
static int parse_wav(Sound *s, const uint8_t *d, long n) {
  if (n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return -1;
  int fmt = 0, ch = 0, rate = 0, bits = 0; long p = 12;
  while (p + 8 <= n) {
    uint32_t id = d[p] | d[p + 1] << 8 | d[p + 2] << 16 | (uint32_t)d[p + 3] << 24;
    long sz = (long)(d[p + 4] | d[p + 5] << 8 | d[p + 6] << 16 | (uint32_t)d[p + 7] << 24);
    const uint8_t *c = d + p + 8;
    if (sz < 0 || p + 8 + sz > n) sz = n - p - 8;
    if (id == 0x20746d66 && sz >= 16) { fmt = c[0] | c[1] << 8; ch = c[2] | c[3] << 8; rate = (int)(c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24); bits = c[14] | c[15] << 8; }
    else if (id == 0x61746164 && ch > 0 && ch <= 8 && rate > 0 && (fmt == 1 || fmt == 0xFFFE) && (bits == 8 || bits == 16)) {
      long frames = sz / (ch * (bits / 8));
      s->pcm = malloc(sizeof(float) * (size_t)(frames * ch + 1)); s->frames = frames; s->ch = ch; s->rate = rate;
      for (long i = 0; i < frames * ch; i++) s->pcm[i] = bits == 16 ? (int16_t)(c[2 * i] | c[2 * i + 1] << 8) / 32768.0f : (c[i] - 128) / 128.0f;
      return 0;
    }
    p += 8 + sz + (sz & 1);
  }
  return -1;
}

/* ---- FMOD::System ---- */
B(f_System_Create) { wr32(ARG(0), new_handle(T_SYSTEM, 0)); RET(0); }
B(f_init) {
  audio_ok = plat_audio_open(OUT_RATE) == 0;
  fprintf(stderr, "[tl] FMOD: software mixer, %s\n", audio_ok ? "sound on" : "no audio device (silent)");
  RET(0);
}
B(f_setfs) { fs_open = ARG(1); fs_close = ARG(2); fs_read = ARG(3); fs_seek = ARG(4); RET(0); }
static void create(int stream) {   /* (this, name, mode, exinfo, Sound **out) */
  uint32_t name = ARG(1), mode = ARG(2), ex = ARG(3), out = ARG(4);
  int i; for (i = 0; i < MAXSND && sounds[i].used; i++) ;
  if (i == MAXSND) { RET(25); return; }
  Sound *s = &sounds[i]; memset(s, 0, sizeof *s); s->sgroup = -1;
  long n = 0; uint8_t *d;
  if (mode & 0x800) { n = ex ? (long)rd32(ex + 4) : 0; d = malloc((size_t)(n ? n : 1)); memcpy(d, P(name), (size_t)n); }   /* FMOD_OPENMEMORY */
  else d = load_via_game(name, (mode & 0x1000000) ? 1 : 0, &n);
  if (!d) { RET(23); return; }   /* FMOD_ERR_FILE_NOTFOUND */
  s->loop = (mode & 0x6) != 0;
  if (n >= 4 && !memcmp(d, "OggS", 4)) {
    VorbisDec *v = vorbis_open(d, (size_t)n);
    if (!v) { free(d); RET(25); return; }
    s->ch = vorbis_channels(v); s->rate = vorbis_rate(v);
    if (stream || (mode & 0x80)) { s->stream = 1; s->vd = v; s->file = d; s->frames = vorbis_length(v); }
    else {
      long cap = vorbis_length(v) > 0 && vorbis_length(v) < 1 << 24 ? (long)vorbis_length(v) + 8192 : 1 << 20, got = 0, r;   /* a damaged file can claim any length */
      s->pcm = malloc(sizeof(float) * (size_t)cap * s->ch);
      while ((r = vorbis_read(v, s->pcm + got * s->ch, (int)(cap - got < 4096 ? cap - got : 4096))) > 0) {
        got += r; if (cap - got < 4096) { cap *= 2; s->pcm = realloc(s->pcm, sizeof(float) * (size_t)cap * s->ch); }
      }
      s->frames = got; vorbis_close(v); free(d);
    }
  } else if (parse_wav(s, d, n) == 0) free(d);
  else { free(d); fprintf(stderr, "[tl] FMOD: unsupported sound format\n"); RET(25); return; }
  s->used = 1; s->handle = new_handle(T_SOUND, i);
  if (out) wr32(out, s->handle);
  RET(0);
}
B(f_createSound) { create(0); }
B(f_createStream) { create(1); }
static int group_new(Group *g) { for (int i = 1; i < MAXGRP; i++) if (!g[i].used) { memset(&g[i], 0, sizeof g[i]); g[i].used = 1; g[i].vol = 1; return i; } return -1; }
B(f_createChannelGroup) { int i = group_new(cgroups); if (i < 0) { RET(25); return; } cgroups[i].handle = new_handle(T_CGROUP, i); if (ARG(2)) wr32(ARG(2), cgroups[i].handle); RET(0); }
B(f_createSoundGroup) { int i = group_new(sgroups); if (i < 0) { RET(25); return; } sgroups[i].handle = new_handle(T_SGROUP, i); if (ARG(2)) wr32(ARG(2), sgroups[i].handle); RET(0); }
B(f_getMasterChannelGroup) { if (!cgroups[0].used) { cgroups[0].used = 1; cgroups[0].vol = 1; cgroups[0].handle = new_handle(T_CGROUP, 0); } wr32(ARG(1), cgroups[0].handle); RET(0); }
B(f_getMasterSoundGroup) { if (!sgroups[0].used) { sgroups[0].used = 1; sgroups[0].vol = 1; sgroups[0].handle = new_handle(T_SGROUP, 0); } wr32(ARG(1), sgroups[0].handle); RET(0); }
static void stop_chan(int c) { chans[c].playing = 0; }
B(f_playSound) {   /* (this, channelindex, sound, paused, Channel **out) */
  int si = handle_index(ARG(2), T_SOUND);
  if (si < 0 || !sounds[si].used) { RET(36); return; }   /* FMOD_ERR_INVALID_HANDLE */
  Sound *s = &sounds[si];
  int g = s->sgroup >= 0 ? s->sgroup : 0;
  if (sgroups[g].used && sgroups[g].maxaud > 0) {   /* SoundGroup::setMaxAudible */
    int count = 0, oldest = -1;
    for (int c = 0; c < MAXCH; c++) if (chans[c].playing && sounds[chans[c].snd].sgroup == s->sgroup) {
      count++; if (oldest < 0 || chans[c].started < chans[oldest].started) oldest = c; }
    if (count >= sgroups[g].maxaud) {
      if (sgroups[g].behavior == 2 && oldest >= 0) stop_chan(oldest);   /* steal lowest */
      else if (sgroups[g].behavior == 0) { RET(54); return; }            /* fail: FMOD_ERR_MAXAUDIBLE */
    }
  }
  int c = -1, idx = (int)ARG(1);
  if (idx >= 0 && idx < MAXCH) c = idx;
  else { for (int k = 0; k < MAXCH; k++) if (!chans[k].playing) { c = k; break; }
         if (c < 0) { for (int k = 0; k < MAXCH; k++) if (c < 0 || chans[k].started < chans[c].started) c = k; } }
  Chan *ch = &chans[c];
  if (!ch->handle) ch->handle = new_handle(T_CHANNEL, c);
  ch->used = 1; ch->playing = 1; ch->paused = (ARG(3) & 0xff) != 0; ch->mute = 0; ch->snd = si; ch->pos = 0; ch->vol = 1; ch->cgroup = 0;
  ch->started = ++play_counter; ch->gen++;
  wr32(ch->handle + 12, ch->gen);
  if (s->stream) { vorbis_rewind(s->vd); s->sbuf_frames = s->sbuf_pos = 0; }
  if (ARG(4)) wr32(ARG(4), ch->handle);
  RET(0);
}
B(f_getChannel) { int i = (int)ARG(1); if (i < 0 || i >= MAXCH) { RET(37); return; } if (!chans[i].handle) chans[i].handle = new_handle(T_CHANNEL, i); wr32(ARG(2), chans[i].handle); RET(0); }

/* ---- mixing ---- */
static float stream_frame(Sound *s, long idx, int c) {   /* streams are read forwards only */
  while (idx >= s->sbuf_pos + s->sbuf_frames) {
    if (!s->sbuf) s->sbuf = malloc(sizeof(float) * 4096 * (size_t)s->ch);
    s->sbuf_pos += s->sbuf_frames;
    s->sbuf_frames = vorbis_read(s->vd, s->sbuf, 4096);
    if (s->sbuf_frames <= 0) { s->sbuf_frames = 0; return NAN; }
  }
  if (idx < s->sbuf_pos) return 0;
  return s->sbuf[(idx - s->sbuf_pos) * s->ch + (c < s->ch ? c : 0)];
}
static void mix(float *out, int frames) {
  memset(out, 0, sizeof(float) * 2 * (size_t)frames);
  float master = cgroups[0].used ? (cgroups[0].mute ? 0 : cgroups[0].vol) : 1;
  float smaster = sgroups[0].used ? sgroups[0].vol : 1;
  for (int c = 0; c < MAXCH; c++) {
    Chan *ch = &chans[c];
    if (!ch->playing || ch->paused) continue;
    Sound *s = &sounds[ch->snd];
    if (!s->used) { ch->playing = 0; continue; }
    float g = ch->mute ? 0 : ch->vol * master * smaster;
    if (ch->cgroup > 0) g *= cgroups[ch->cgroup].mute ? 0 : cgroups[ch->cgroup].vol;
    if (s->sgroup > 0) g *= sgroups[s->sgroup].vol;
    double step = (double)s->rate / OUT_RATE;
    for (int i = 0; i < frames; i++) {
      long p = (long)ch->pos; float fr = (float)(ch->pos - p);
      float l, r;
      if (s->stream) {
        float a0 = stream_frame(s, p, 0), a1 = stream_frame(s, p + 1, 0);
        if (isnan(a0)) { if (s->loop && ch->pos >= 1) { vorbis_rewind(s->vd); s->sbuf_pos = s->sbuf_frames = 0; ch->pos = 0; i--; continue; } ch->playing = 0; break; }
        if (isnan(a1)) a1 = a0;
        l = a0 + (a1 - a0) * fr;
        if (s->ch > 1) { float b0 = stream_frame(s, p, 1), b1 = stream_frame(s, p + 1, 1); if (isnan(b0)) b0 = 0; if (isnan(b1)) b1 = b0; r = b0 + (b1 - b0) * fr; } else r = l;
      } else {
        if (p >= s->frames) { if (s->loop && s->frames > 0) { ch->pos -= (double)s->frames; i--; continue; } ch->playing = 0; break; }
        long q = p + 1 < s->frames ? p + 1 : (s->loop ? 0 : p);
        const float *a = s->pcm + p * s->ch, *b = s->pcm + q * s->ch;
        l = a[0] + (b[0] - a[0]) * fr;
        r = s->ch > 1 ? a[1] + (b[1] - a[1]) * fr : l;
      }
      out[2 * i] += l * g; out[2 * i + 1] += r * g;
      ch->pos += step;
    }
  }
  for (int i = 0; i < 2 * frames; i++) { float v = out[i]; out[i] = v > 1 ? 1 : v < -1 ? -1 : v; }
}
static void refill(void) {
  static float buf[2 * 8192];
  int want = OUT_RATE / 10 - plat_audio_queued();   /* keep about 100 ms queued */
  while (want > 0) { int n = want > 8192 ? 8192 : want; mix(buf, n); plat_audio_write(buf, n); want -= n; }
}
static void *mixer(void *u) {
  (void)u;
  for (;;) {
    pthread_mutex_lock(&jm); while (!atomic_load(&job)) pthread_cond_wait(&jc, &jm); pthread_mutex_unlock(&jm);
    refill();
    pthread_mutex_lock(&jm); atomic_store_explicit(&job, 0, memory_order_release); pthread_cond_broadcast(&jd); pthread_mutex_unlock(&jm);
  }
  return NULL;
}
B(f_update) {
  if (audio_ok) {
    if (threaded < 0) { const char *e = getenv("TL_THREADS"); pthread_t t; threaded = !(e && *e == '0') && !pthread_create(&t, NULL, mixer, NULL); if (threaded) pthread_detach(t); }
    if (threaded) { pthread_mutex_lock(&jm); atomic_store(&job, 1); pthread_cond_signal(&jc); pthread_mutex_unlock(&jm); }
    else refill();
  }
  RET(0);
}
B(f_ok) { RET(0); }
B(f_release_system) { plat_audio_close(); RET(0); }

/* ---- FMOD::Sound ---- */
B(f_Sound_getLength) {   /* (this, unsigned *len, unit) */
  int i = handle_index(ARG(0), T_SOUND); uint32_t v = 0;
  if (i >= 0) { Sound *s = &sounds[i]; uint32_t unit = ARG(2);
    if (unit == 1) v = s->rate ? (uint32_t)(s->frames * 1000 / s->rate) : 0; else if (unit == 2) v = (uint32_t)s->frames; else if (unit == 4) v = (uint32_t)(s->frames * s->ch * 2); else v = (uint32_t)s->frames; }
  if (ARG(1)) wr32(ARG(1), v); RET(0);
}
B(f_Sound_release) {
  int i = handle_index(ARG(0), T_SOUND);
  if (i >= 0 && sounds[i].used) {
    for (int c = 0; c < MAXCH; c++) if (chans[c].playing && chans[c].snd == i) chans[c].playing = 0;
    Sound *s = &sounds[i]; free(s->pcm); free(s->sbuf); if (s->vd) vorbis_close(s->vd); free(s->file);
    s->used = 0; wr32(ARG(0), 0); g_free(ARG(0));
  }
  RET(0);
}
B(f_Sound_setSoundGroup) { int i = handle_index(ARG(0), T_SOUND), g = handle_index(ARG(1), T_SGROUP); if (i >= 0) sounds[i].sgroup = g; RET(0); }
B(f_Sound_getSoundGroup) { int i = handle_index(ARG(0), T_SOUND); uint32_t h = 0;
  if (i >= 0) { int g = sounds[i].sgroup; if (g < 0) { if (!sgroups[0].used) { sgroups[0].used = 1; sgroups[0].vol = 1; sgroups[0].handle = new_handle(T_SGROUP, 0); } g = 0; } h = sgroups[g].handle; }
  if (ARG(1)) wr32(ARG(1), h); RET(0); }

/* ---- FMOD::Channel ---- */
static Chan *chan_of(uint32_t h) { int i = handle_index(h, T_CHANNEL); if (i < 0) return NULL; Chan *c = &chans[i]; return rd32(h + 12) == c->gen ? c : NULL; }
static float argf(int i) { uint32_t u = ARG(i); float f; memcpy(&f, &u, 4); return f; }
B(f_Chan_isPlaying) { Chan *c = chan_of(ARG(0)); if (ARG(1)) MEM[ARG(1)] = c && c->playing; RET(c ? 0 : 36); }
B(f_Chan_getIndex) { int i = handle_index(ARG(0), T_CHANNEL); if (ARG(1)) wr32(ARG(1), (uint32_t)(i < 0 ? 0 : i)); RET(0); }
B(f_Chan_stop) { Chan *c = chan_of(ARG(0)); if (c) c->playing = 0; RET(0); }
B(f_Chan_setMute) { Chan *c = chan_of(ARG(0)); if (c) c->mute = (ARG(1) & 0xff) != 0; RET(0); }
B(f_Chan_setPaused) { Chan *c = chan_of(ARG(0)); if (c) c->paused = (ARG(1) & 0xff) != 0; RET(0); }
B(f_Chan_setVolume) { Chan *c = chan_of(ARG(0)); if (c) { float v = argf(1); c->vol = v < 0 ? 0 : v > 1 ? 1 : v; } RET(0); }
B(f_Chan_setChannelGroup) { Chan *c = chan_of(ARG(0)); int g = handle_index(ARG(1), T_CGROUP); if (c && g >= 0) c->cgroup = g; RET(0); }

/* ---- groups ---- */
B(f_CG_setVolume) { int g = handle_index(ARG(0), T_CGROUP); if (g >= 0) cgroups[g].vol = argf(1); RET(0); }
B(f_CG_setMute) { int g = handle_index(ARG(0), T_CGROUP); if (g >= 0) cgroups[g].mute = (ARG(1) & 0xff) != 0; RET(0); }
B(f_CG_release) { int g = handle_index(ARG(0), T_CGROUP); if (g > 0) { cgroups[g].used = 0; for (int c = 0; c < MAXCH; c++) if (chans[c].cgroup == g) chans[c].cgroup = 0; } RET(0); }
B(f_SG_setVolume) { int g = handle_index(ARG(0), T_SGROUP); if (g >= 0) sgroups[g].vol = argf(1); RET(0); }
B(f_SG_setMaxAudible) { int g = handle_index(ARG(0), T_SGROUP); if (g >= 0) sgroups[g].maxaud = (int)ARG(1); RET(0); }
B(f_SG_setBehavior) { int g = handle_index(ARG(0), T_SGROUP); if (g >= 0) sgroups[g].behavior = (int)ARG(1); RET(0); }
B(f_SG_release) { int g = handle_index(ARG(0), T_SGROUP); if (g > 0) sgroups[g].used = 0; RET(0); }
B(f_memstats) { if (ARG(0)) wr32(ARG(0), 0); if (ARG(1)) wr32(ARG(1), 0); RET(0); }

static const struct { const char *name; BridgeFn fn; } TM[] = {
  {"_FMOD_System_Create", f_System_Create}, {"_FMOD_Memory_GetStats", f_memstats},
  {"__ZN4FMOD6System4initEijPv", f_init}, {"__ZN4FMOD6System6updateEv", f_update}, {"__ZN4FMOD6System7releaseEv", f_release_system},
  {"__ZN4FMOD6System13setFileSystemEPF11FMOD_RESULTPKciPjPPvS6_EPFS1_S5_S5_EPFS1_S5_S5_jS4_S5_EPFS1_S5_jS5_Ei", f_setfs},
  {"__ZN4FMOD6System11createSoundEPKcjP22FMOD_CREATESOUNDEXINFOPPNS_5SoundE", f_createSound},
  {"__ZN4FMOD6System12createStreamEPKcjP22FMOD_CREATESOUNDEXINFOPPNS_5SoundE", f_createStream},
  {"__ZN4FMOD6System16createSoundGroupEPKcPPNS_10SoundGroupE", f_createSoundGroup},
  {"__ZN4FMOD6System18createChannelGroupEPKcPPNS_12ChannelGroupE", f_createChannelGroup},
  {"__ZN4FMOD6System19getMasterSoundGroupEPPNS_10SoundGroupE", f_getMasterSoundGroup},
  {"__ZN4FMOD6System21getMasterChannelGroupEPPNS_12ChannelGroupE", f_getMasterChannelGroup},
  {"__ZN4FMOD6System10getChannelEiPPNS_7ChannelE", f_getChannel},
  {"__ZN4FMOD6System9playSoundE17FMOD_CHANNELINDEXPNS_5SoundEbPPNS_7ChannelE", f_playSound},
  {"__ZN4FMOD5Sound9getLengthEPjj", f_Sound_getLength}, {"__ZN4FMOD5Sound7releaseEv", f_Sound_release},
  {"__ZN4FMOD5Sound13getSoundGroupEPPNS_10SoundGroupE", f_Sound_getSoundGroup}, {"__ZN4FMOD5Sound13setSoundGroupEPNS_10SoundGroupE", f_Sound_setSoundGroup},
  {"__ZN4FMOD7Channel9isPlayingEPb", f_Chan_isPlaying}, {"__ZN4FMOD7Channel8getIndexEPi", f_Chan_getIndex},
  {"__ZN4FMOD7Channel4stopEv", f_Chan_stop}, {"__ZN4FMOD7Channel7setMuteEb", f_Chan_setMute}, {"__ZN4FMOD7Channel9setPausedEb", f_Chan_setPaused},
  {"__ZN4FMOD7Channel9setVolumeEf", f_Chan_setVolume}, {"__ZN4FMOD7Channel15setChannelGroupEPNS_12ChannelGroupE", f_Chan_setChannelGroup},
  {"__ZN4FMOD12ChannelGroup9setVolumeEf", f_CG_setVolume}, {"__ZN4FMOD12ChannelGroup7setMuteEb", f_CG_setMute}, {"__ZN4FMOD12ChannelGroup7releaseEv", f_CG_release},
  {"__ZN4FMOD10SoundGroup9setVolumeEf", f_SG_setVolume}, {"__ZN4FMOD10SoundGroup13setMaxAudibleEi", f_SG_setMaxAudible},
  {"__ZN4FMOD10SoundGroup21setMaxAudibleBehaviorE24FMOD_SOUNDGROUP_BEHAVIOR", f_SG_setBehavior}, {"__ZN4FMOD10SoundGroup7releaseEv", f_SG_release},
  {"__ZN4FMOD3DSP7releaseEv", f_ok},
};
BridgeFn bridge_lookup_fmod(const char *name) {
  for (size_t i = 0; i < sizeof TM / sizeof TM[0]; i++) if (!strcmp(TM[i].name, name)) return TM[i].fn;
  return NULL;
}
