/* c1_synth.c -- TinySoundFont and TinyMidiLoader, compiled on their own.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Built WITHOUT -I src (Makefile, hosttest/build.sh): the game has its own
 * src/math.h, which then shadows <math.h> and defines sqrt as the game's
 * integer msqrt. tsf.h took its "old math.h" fallback, sqrtf became
 * (float)msqrt, sqrtf(0.5) = 0, and every voice's pan factors were 0: the
 * music played, silent (patch 7).
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifndef NAN
#error "<math.h> is not the C library's: build c1_synth.c without -I src"
#endif

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"

/* ------------------------------------------------------------------ */
/* CellBandicoot: tsf_render_short with the voices' samples elsewhere (an
 * SPU: c1_spu_audio.h). tsf_voice_render's per-block part here, for every
 * voice playing (the same operations, in the same order), each block as a
 * segment; then C1A_Mix (an SPU or here) does the samples; then the voices
 * end as tsf_voice_render would. */
#include "c1_spu_audio.h"

typedef struct {
	struct tsf_voice *v;
	int kill_env;                 /* its amplitude envelope ended (kill after) */
	int lp_write;                 /* v->lowpass = the last block's (with z1, z2) */
	struct tsf_voice_lowpass lp;
} c1_vctl_t;

static void c1_prepare_voice(tsf* f, struct tsf_voice* v, int numSamples, c1_avoice_t *r, c1_vctl_t *c)
{
	struct tsf_region* region = v->region;
	TSF_BOOL updateModEnv = (region->modEnvToPitch || region->modEnvToFilterFc);
	TSF_BOOL updateModLFO = (v->modlfo.delta && (region->modLfoToPitch || region->modLfoToFilterFc || region->modLfoToVolume));
	TSF_BOOL updateVibLFO = (v->viblfo.delta && (region->vibLfoToPitch));
	TSF_BOOL isLooping    = (v->loopStart < v->loopEnd);
	unsigned int tmpLoopStart = v->loopStart, tmpLoopEnd = v->loopEnd;
	double tmpSampleEndDbl = (double)region->end, tmpLoopEndDbl = (double)tmpLoopEnd + 1.0;
	struct tsf_voice_lowpass tmpLowpass = v->lowpass;
	TSF_BOOL dynamicLowpass = (region->modLfoToFilterFc || region->modEnvToFilterFc);
	float tmpSampleRate = f->outSampleRate, tmpInitialFilterFc, tmpModLfoToFilterFc, tmpModEnvToFilterFc;
	TSF_BOOL dynamicPitchRatio = (region->modLfoToPitch || region->modEnvToPitch || region->vibLfoToPitch);
	double pitchRatio;
	float tmpModLfoToPitch, tmpVibLfoToPitch, tmpModEnvToPitch;
	TSF_BOOL dynamicGain = (region->modLfoToVolume != 0);
	float noteGain = 0, tmpModLfoToVolume;

	if (dynamicLowpass) tmpInitialFilterFc = (float)region->initialFilterFc, tmpModLfoToFilterFc = (float)region->modLfoToFilterFc, tmpModEnvToFilterFc = (float)region->modEnvToFilterFc;
	else tmpInitialFilterFc = 0, tmpModLfoToFilterFc = 0, tmpModEnvToFilterFc = 0;

	if (dynamicPitchRatio) pitchRatio = 0, tmpModLfoToPitch = (float)region->modLfoToPitch, tmpVibLfoToPitch = (float)region->vibLfoToPitch, tmpModEnvToPitch = (float)region->modEnvToPitch;
	else pitchRatio = tsf_timecents2Secsd(v->pitchInputTimecents) * v->pitchOutputFactor, tmpModLfoToPitch = 0, tmpVibLfoToPitch = 0, tmpModEnvToPitch = 0;

	if (dynamicGain) tmpModLfoToVolume = (float)region->modLfoToVolume * 0.1f;
	else noteGain = tsf_decibelsToGain(v->noteGainDB), tmpModLfoToVolume = 0;

	r->ea_samples = (uint32_t)(uintptr_t)f->fontSamples;
	r->loop_start = tmpLoopStart; r->loop_end = tmpLoopEnd;
	r->looping = isLooping;
	r->nseg = 0;
	r->pos = v->sourceSamplePosition;
	r->end_dbl = tmpSampleEndDbl; r->loopend_dbl = tmpLoopEndDbl;
	r->z1 = tmpLowpass.z1; r->z2 = tmpLowpass.z2;
	c->v = v; c->kill_env = 0;

	while (numSamples)
	{
		float gainMono;
		c1_aseg_t *s = &r->seg[r->nseg++];
		int blockSamples = (numSamples > TSF_RENDER_EFFECTSAMPLEBLOCK ? TSF_RENDER_EFFECTSAMPLEBLOCK : numSamples);
		numSamples -= blockSamples;

		if (dynamicLowpass)
		{
			float fres = tmpInitialFilterFc + v->modlfo.level * tmpModLfoToFilterFc + v->modenv.level * tmpModEnvToFilterFc;
			float lowpassFc = (fres <= 13500 ? tsf_cents2Hertz(fres) / tmpSampleRate : 1.0f);
			tmpLowpass.active = (lowpassFc < 0.499f);
			if (tmpLowpass.active) tsf_voice_lowpass_setup(&tmpLowpass, lowpassFc);
		}

		if (dynamicPitchRatio)
			pitchRatio = tsf_timecents2Secsd(v->pitchInputTimecents + (v->modlfo.level * tmpModLfoToPitch + v->viblfo.level * tmpVibLfoToPitch + v->modenv.level * tmpModEnvToPitch)) * v->pitchOutputFactor;

		if (dynamicGain)
			noteGain = tsf_decibelsToGain(v->noteGainDB + (v->modlfo.level * tmpModLfoToVolume));

		gainMono = noteGain * v->ampenv.level;

		tsf_voice_envelope_process(&v->ampenv, blockSamples, tmpSampleRate);
		if (updateModEnv) tsf_voice_envelope_process(&v->modenv, blockSamples, tmpSampleRate);
		if (updateModLFO) tsf_voice_lfo_process(&v->modlfo, blockSamples);
		if (updateVibLFO) tsf_voice_lfo_process(&v->viblfo, blockSamples);

		s->n = blockSamples;
		s->gain_l = gainMono * v->panFactorLeft;
		s->gain_r = gainMono * v->panFactorRight;
		s->ratio = pitchRatio;
		s->lp_active = tmpLowpass.active;
		s->a0 = tmpLowpass.a0; s->a1 = tmpLowpass.a1; s->b1 = tmpLowpass.b1; s->b2 = tmpLowpass.b2;

		if (v->ampenv.segment == TSF_SEGMENT_DONE) { c->kill_env = 1; break; }
	}
	c->lp = tmpLowpass;
	c->lp_write = (tmpLowpass.active || dynamicLowpass);
}

static void c1_finish_voice(c1_avoice_t *r, c1_vctl_t *c)
{
	struct tsf_voice *v = c->v;

	if (c->kill_env || r->pos >= r->end_dbl) { tsf_voice_kill(v); return; }
	v->sourceSamplePosition = r->pos;
	if (c->lp_write) { v->lowpass = c->lp; v->lowpass.z1 = r->z1; v->lowpass.z2 = r->z2; }
}

/* the mix of the 256 frames as floats: an SPU (spu returns 1) or here */
typedef int (*c1_amix_fn)(c1_avoice_t *v, int n, int frames, float *out);

/* tsf_render_short(f[p], out[p], samples, 0) for the parts (sequences) at
 * once; f[p] may be 0 (out[p] zeroed) */
void tsf_c1_render_parts(tsf **f, short **out, int parts, int samples, c1_amix_fn spu)
{
	static c1_avoice_t rec[C1A_VOICES] __attribute__((aligned(128)));
	static c1_vctl_t ctl[C1A_VOICES];
	static float mix[C1A_PARTS * C1A_FRAMES * 2] __attribute__((aligned(128)));
	int done = 0, p, i, n, chunk;

	while (samples > 0)
	{
		chunk = samples > C1A_FRAMES ? C1A_FRAMES : samples;
		n = 0;
		for (p = 0; p < parts && p < C1A_PARTS; p++)
		{
			struct tsf_voice *v, *vEnd;
			if (!f[p]) continue;
			for (v = f[p]->voices, vEnd = v + f[p]->voiceNum; v != vEnd && n < C1A_VOICES; v++)
				if (v->playingPreset != -1)
				{
					rec[n].part = p;
					rec[n].nsamples = f[p]->fontSampleCount;
					c1_prepare_voice(f[p], v, chunk, &rec[n], &ctl[n]);
					n++;
				}
		}
		if (!spu || !spu(rec, n, chunk, mix))
			C1A_Mix(rec, n, chunk, mix, 0);
		for (i = 0; i < n; i++) c1_finish_voice(&rec[i], &ctl[i]);
		for (p = 0; p < parts; p++)
		{
			short *b = out[p] + done * 2;
			float *m = mix + p * chunk * 2;
			for (i = 0; i < chunk * 2; i++)
			{
				float v = m[i];
				b[i] = (v < -1.00004566f ? (short)-32768 : (v > 1.00001514f ? (short)32767 : (short)(v * 32767.5f)));
			}
		}
		samples -= chunk;
		done += chunk;
	}
}
