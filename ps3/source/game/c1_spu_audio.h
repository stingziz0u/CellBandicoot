/* CellBandicoot: the music's voices on an SPU (c1_spu_audio.c, the SPU's
 * part; c1_synth.c, the PPU's).
 *
 * TinySoundFont renders a voice in blocks of 64 samples: per block its
 * envelopes, LFOs, pitch, filter and gain (a few operations), then per
 * sample the interpolation, the low-pass filter and the mix (most of the
 * time). The PPU does the first, for every voice, and writes each block as
 * a segment (c1_aseg_t); an SPU does the second, reading the voice's samples
 * itself, and gives back where each voice got to (pos, the filter's state)
 * and the mix as floats. Then the PPU ends the voices as tsf_voice_render
 * would. The same order of operations as tsf_voice_render.
 */
#ifndef _C1_SPU_AUDIO_H_
#define _C1_SPU_AUDIO_H_

#include <stdint.h>

#define C1A_MIX    16             /* the job's kind (c1_vtx.h has 1..3) */
#define C1A_SEGS   4              /* blocks of 64 per voice: 256 frames */
#define C1A_FRAMES 256            /* tsf_render_short's chunk (512 / 2 channels) */
#define C1A_PARTS  2              /* the two sequences (c1_sound.c) */
#define C1A_VOICES 128            /* per job, both parts */

typedef struct {                  /* 64 bytes: one block of a voice */
  int32_t n;                      /* samples */
  int32_t lp_active;
  float gain_l, gain_r;
  double ratio;                   /* pitchRatio */
  double a0, a1, b1, b2;          /* the low-pass, when active */
} c1_aseg_t;

typedef struct {                  /* 320 bytes */
  uint32_t ea_samples;            /* f->fontSamples */
  uint32_t nsamples;              /* how many (the SPU reads no further) */
  uint32_t loop_start, loop_end;
  int32_t looping;
  int32_t part;                   /* the output it mixes into */
  int32_t nseg;
  int32_t pad;
  double pos;                     /* sourceSamplePosition: in, then out */
  double end_dbl, loopend_dbl;
  double z1, z2;                  /* the low-pass's state: in, then out */
  double pad2;
  c1_aseg_t seg[C1A_SEGS];
} c1_avoice_t;

typedef struct {                  /* in a c1_vslot_t: the same places as c1_vjob_t's */
  uint32_t kind, nvoices;
  uint32_t ea_voices, ea_unused;
  uint32_t ea_out, ea_done;
  uint32_t seq;
  uint32_t frames;                /* per part */
} c1_ajob_t;

/* the mix: voices[n] into out[C1A_PARTS][frames * 2] (zeroed first) */
void C1A_Mix(c1_avoice_t *v, int n, int frames, float *out, const float *samples);

#ifdef __SPU__
void C1A_SpuRun(const c1_ajob_t *j, void *buf, void *out);
void *C1A_SpuFetch(void *ls, uint32_t ea, uint32_t size);
#endif

#endif
