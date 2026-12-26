/* A single-producer, single-consumer ring of stereo float frames (game thread writes, audio thread reads). */
#pragma once
#include <stdatomic.h>
#include <string.h>
#define RING_FRAMES 32768
static float ring[RING_FRAMES * 2];
static _Atomic long ring_w, ring_r;   /* total frames written / read */
static int ring_queued(void) { return (int)(atomic_load(&ring_w) - atomic_load(&ring_r)); }
static void ring_write(const float *s, int n) {
  long w = atomic_load(&ring_w);
  int space = RING_FRAMES - ring_queued(); if (n > space) n = space;
  for (int i = 0; i < n; i++) { long k = (w + i) % RING_FRAMES; ring[2 * k] = s[2 * i]; ring[2 * k + 1] = s[2 * i + 1]; }
  atomic_store(&ring_w, w + n);
}
static void ring_read(float *d, int n) {   /* pads with silence when empty */
  long r = atomic_load(&ring_r); int have = (int)(atomic_load(&ring_w) - r); int k = n < have ? n : have;
  for (int i = 0; i < k; i++) { long q = (r + i) % RING_FRAMES; d[2 * i] = ring[2 * q]; d[2 * i + 1] = ring[2 * q + 1]; }
  if (k < n) memset(d + 2 * k, 0, sizeof(float) * 2 * (size_t)(n - k));
  atomic_store(&ring_r, r + k);
}
