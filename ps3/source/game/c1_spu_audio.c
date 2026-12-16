/* CellBandicoot: the music voices' samples (c1_spu_audio.h): on an SPU, or
 * on the PPU (c1_sound.c) when there is none. tsf_voice_render's sample
 * loop (TSF_STEREO_INTERLEAVED), the same operations in the same order. */
#include "c1_spu_audio.h"

#ifdef __SPU__
/* a window of the font's samples in the SPU's memory */
#define WIN 2048
static float win_buf[WIN + 8] __attribute__((aligned(128)));
static const float *win;          /* sample i is win[i - win0] */
static uint32_t win0, win_n, win_ea, win_total;

static inline float sample(uint32_t i)
{
  if (i < win0 || i >= win0 + win_n) {
    uint32_t a = i > 64 ? (i - 64) & ~3u : 0;  /* a little before: the loops jump back */
    uint32_t n = win_total - a < WIN ? win_total - a : WIN;
    win = (const float *)C1A_SpuFetch(win_buf, win_ea + a * 4, n * 4);
    win0 = a; win_n = n;
  }
  return win[i - win0];
}
#define IN(i) sample(i)
#else
#define IN(i) input[i]
#endif
#include <stdint.h>
#include "c1_gauss.h"
int c1a_interp = 1;               /* 1: the PSX's Gaussian; 0: TinySoundFont's linear */

static void mix_voice(c1_avoice_t *v, float *out, const float *input)
{
  double pos = v->pos, end = v->end_dbl, loopend = v->loopend_dbl;
  unsigned int loop_start = v->loop_start, loop_end = v->loop_end;
  int looping = v->looping, k;
  unsigned int last = (unsigned int)end;   /* the sample's last (end_dbl: its end) */
  float *o = out;

#ifndef __SPU__
  input = (const float *)(uintptr_t)v->ea_samples;   /* the font's (main memory) */
#endif
  (void)input;
  for (k = 0; k < v->nseg; k++) {
    c1_aseg_t *s = &v->seg[k];
    int n = s->n;
    float gl = s->gain_l, gr = s->gain_r;
    double ratio = s->ratio;
    while (n-- && pos < end) {
      unsigned int p = (unsigned int)pos, np = (p >= loop_end && looping ? loop_start : p + 1);
      float alpha = (float)(pos - p), val;
      if (c1a_interp) {   /* the PSX's: 4 samples, a Gaussian (c1_gauss.h) */
        unsigned int pp = p ? p - 1 : p, nn = (np >= loop_end && looping ? loop_start : np + 1);
        const float *w = c1_gauss[(int)(alpha * 256.0f) & 255];
        if (!looping) { if (np > last) np = last; if (nn > last) nn = last; }
        val = IN(pp) * w[0] + IN(p) * w[1] + IN(np) * w[2] + IN(nn) * w[3];
      }
      else val = (IN(p) * (1.0f - alpha) + IN(np) * alpha);
      if (s->lp_active) {
        double In = val;
        double Out = In * s->a0 + v->z1;
        v->z1 = In * s->a1 + v->z2 - s->b1 * Out;
        v->z2 = In * s->a0 - s->b2 * Out;
        val = (float)Out;
      }
      *o++ += val * gl;
      *o++ += val * gr;
      pos += ratio;
      if (pos >= loopend && looping) pos -= (loop_end - loop_start + 1.0);
    }
    if (pos >= end) break;          /* tsf_voice_render kills it after this block */
  }
  v->pos = pos;
}

void C1A_Mix(c1_avoice_t *v, int n, int frames, float *out, const float *samples)
{
  int i;

  for (i = 0; i < C1A_PARTS * frames * 2; i++) out[i] = 0;
  for (i = 0; i < n; i++, v++) {
#ifdef __SPU__
    win_ea = v->ea_samples; win_total = v->nsamples; win_n = 0; win0 = 0;
#endif
    mix_voice(v, out + v->part * frames * 2, samples);
  }
}

#ifdef __SPU__
/* the job: the voices come in batches into buf (they go back with pos and
 * the filter's state), the mix into out, then to main memory */
#include "c1_vtx.h"
void C1A_SpuRun(const c1_ajob_t *j, void *buf, void *out)
{
  extern void C1A_SpuPut(const void *ls, uint32_t ea, uint32_t size);
  float *mix = (float *)out;
  uint32_t i, k, c, f = j->frames;

  for (i = 0; i < C1A_PARTS * f * 2; i++) mix[i] = 0;
  for (k = 0; k < j->nvoices; k += c) {
    c1_avoice_t *v;
    c = j->nvoices - k > 64 ? 64 : j->nvoices - k;
    v = (c1_avoice_t *)C1A_SpuFetch(buf, j->ea_voices + k * sizeof(c1_avoice_t), c * sizeof(c1_avoice_t));
    for (i = 0; i < c; i++) {
      win_ea = v[i].ea_samples; win_total = v[i].nsamples; win_n = 0; win0 = 0;
      mix_voice(&v[i], mix + v[i].part * f * 2, 0);
    }
    C1A_SpuPut(v, j->ea_voices + k * sizeof(c1_avoice_t), c * sizeof(c1_avoice_t));
  }
  C1A_SpuPut(mix, j->ea_out, C1A_PARTS * f * 2 * sizeof(float));
}
#endif
