#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct VorbisDec VorbisDec;
VorbisDec *vorbis_open(const uint8_t *data, size_t len);   /* data must stay alive while decoding */
int vorbis_channels(VorbisDec *v);
int vorbis_rate(VorbisDec *v);
long long vorbis_length(VorbisDec *v);                     /* frames, from the last page (may be 0) */
int vorbis_read(VorbisDec *v, float *out, int max_frames);  /* interleaved; returns frames, 0 at the end */
void vorbis_rewind(VorbisDec *v);
void vorbis_close(VorbisDec *v);
