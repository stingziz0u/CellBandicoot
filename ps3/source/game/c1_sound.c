/* c1_sound.c -- the game's sound: upstream's pc/sound/audio.c and midi.c
 * without SDL and FluidSynth.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * VOICES (audio.c): 24 voices of the PSX SPU, each a decoded ADPCM sample
 * played at a pitch (0x1000 = the SPU's 44100 Hz) with a left and a right
 * volume. Same arithmetic as upstream; only the output rate is 48000 Hz (the
 * PS3's), so the step through each sample is scaled by 44100 / 48000. Voice
 * 0 is the music: its samples come from SwMidiProcess.
 *
 * MUSIC (midi.c): upstream turns the level's VAB bank into a SoundFont and
 * its SEQ sequences into MIDI files (pc/sound/util.c) and plays them with
 * FluidSynth. Here: TinySoundFont (tsf.h, big-endian fix from ROTT-PS3 /
 * CrispyCell) and TinyMidiLoader (tml.h), the same two synthesizers (one per
 * sequence), the same loop/stop/pause/replay and fades.
 *
 * Who calls what: the game thread calls the Sw* functions; the platform's
 * audio thread calls C1_AudioMix. Both sides take C1_AudioLock; the slow
 * part of SwSepOpen (building the SoundFont) runs outside it.
 *
 * Compiled with the game's headers.
 */

#include <math.h>

#include "common.h"
#include "pc/time.h"
#include "pc/sound/audio.h"
#include "pc/sound/midi.h"
#include "pc/sound/util.h"
#include "pc/sound/formats/psx.h"

#include "tsf.h"                       /* the implementations: c1_synth.c */
#include "c1_spu_audio.h"
#include "tml.h"

#include "ps3_game.h"

#define SVOICE_VOL_BASE   0x3FFF
#define SVOICE_PITCH_BASE 0x1000
#define MIX_MAX           2048         /* frames per C1_AudioMix call */
#define MIDI_VOLUME       0.2f         /* FluidSynth's default synth.gain */

extern uint8_t *vabs[16];

/* ------------------------------------------------------------------ */
/* voices (audio.c)                                                    */

typedef struct {
    int len;
    int loop_idx;              /* negative index relative to the sample end */
    int16_t data[];
} sample_t;

typedef struct {
    int done;
    double t;
    double amp[2];
    double freq;
    sample_t *sample;
} sampler_t;

typedef struct {
    int on;
    int16_t vol[2];
    int pitch;
    sampler_t sampler;
    svoice_callback_t callback;
    float gain;
} svoice_t;

static double m_amp = 1.0;
static svoice_t svoices[24];
static int s_audio_up;

/* the SPU plays at 44100 Hz; the output is C1_AUDIO_RATE */
static double step_of(int pitch)
{
    return ((double)pitch / SVOICE_PITCH_BASE) * (44100.0 / (double)C1_AUDIO_RATE);
}

static void SampleNext(sampler_t *sampler, int len, int16_t *data)
{
    sample_t *sample = sampler->sample;
    double t;
    int16_t *p, s;
    int i, idx;

    if (!sample) {
        memset(data, 0, len * 2 * sizeof(int16_t));
        return;
    }
    p = data;
    for (i = 0; i < len; i++) {
        idx = (int)sampler->t;
        t = sampler->t - (double)idx;
        if (sample->loop_idx && idx >= sample->len) {
            sampler->t += (double)sample->loop_idx;   /* back to the loop start */
            idx = (int)sampler->t;
        }
        if (idx == sample->len - 1) { --idx; t += 1.0; }
        else if (idx >= sample->len) {
            sampler->done = 1;
            break;
        }
        s = sample->data[idx];
        s += t * (sample->data[idx + 1] - s);
        *(p++) = (int16_t)((double)s * sampler->amp[0] * m_amp);
        *(p++) = (int16_t)((double)s * sampler->amp[1] * m_amp);
        sampler->t += sampler->freq;
    }
    for (; i < len; i++) { *(p++) = 0; *(p++) = 0; }
}

/* Sums the voices of len frames (len <= MIX_MAX): the sound effects into
 * sfx, the music voice into music (NULL: left out; the test hashes the rest
 * exactly, the synthesizer's floating point may differ in the last bit
 * between libms). Called with C1_AudioLock held. */
static void mix_voices(int32_t *sfx, int32_t *music, int len)
{
    static int16_t buf16[MIX_MAX * 2];
    svoice_t *v;
    int32_t *dst;
    int i, j;

    memset(sfx, 0, len * 2 * sizeof(int32_t));
    if (music) memset(music, 0, len * 2 * sizeof(int32_t));
    for (i = 0; s_audio_up && i < 24; i++) {
        v = &svoices[i];
        if (!v->on) continue;
        if (!v->callback) {
            SampleNext(&v->sampler, len, buf16);
            if (v->sampler.done) v->on = 0;
            dst = sfx;
        }
        else {
            float amp[2], freq;
            if (!music) continue;
            amp[0] = (float)((double)v->vol[0] / SVOICE_VOL_BASE);
            amp[1] = (float)((double)v->vol[1] / SVOICE_VOL_BASE);
            freq = (float)((double)v->pitch / SVOICE_PITCH_BASE);
            v->callback(i, amp, freq, len, buf16);
            dst = music;
        }
        for (j = 0; j < len * 2; j++)
            dst[j] += (int32_t)(buf16[j] * v->gain);
    }
}

/* The game's audio as upstream mixes it: frames of stereo int16 at
 * C1_AUDIO_RATE, the voices' sum / 24 (what the test hashes). */
void C1_AudioMix(int16_t *out, int frames, int with_music)
{
    static int32_t sfx[MIX_MAX * 2], music[MIX_MAX * 2];
    int j, len;

    while (frames > 0) {
        len = frames > MIX_MAX ? MIX_MAX : frames;
        mix_voices(sfx, with_music ? music : NULL, len);
        for (j = 0; j < len * 2; j++)
            out[j] = (int16_t)((sfx[j] + (with_music ? music[j] : 0)) / 24);
        out += len * 2;
        frames -= len;
    }
}

/* Above the knee the peaks bend smoothly towards full scale instead of
 * clipping (a sound effect on top of the music). */
static float soft_clip(float x)
{
    const float knee = 0.75f;
    float a = x < 0 ? -x : x, t;

    if (a <= knee) return x;
    /* t / (1 + t): no libm here (src/math.h shadows <math.h>, c1_synth.c) */
    t = (a - knee) / (1.0f - knee);
    a = knee + (1.0f - knee) * (t / (1.0f + t));
    return x < 0 ? -a : a;
}

/* The console's output: float32 stereo -1..1. Upstream's sum / 24 peaks
 * near -24 dBFS; C1_OUTPUT_GAIN brings it up, music_gain and sfx_gain
 * (0..1, Options) scale each part. Returns the block's peak, 0..1+. */
float C1_AudioMixFloat(float *out, int frames, float music_gain, float sfx_gain)
{
    static int32_t sfx[MIX_MAX * 2], music[MIX_MAX * 2];
    const float base = C1_OUTPUT_GAIN / (24.0f * 32768.0f);
    const float gs = base * sfx_gain, gm = base * music_gain;
    float peak = 0, x, a;
    int j, len;

    while (frames > 0) {
        len = frames > MIX_MAX ? MIX_MAX : frames;
        mix_voices(sfx, music, len);
        for (j = 0; j < len * 2; j++) {
            x = (float)sfx[j] * gs + (float)music[j] * gm;
            a = x < 0 ? -x : x;
            if (a > peak) peak = a;
            out[j] = soft_clip(x);
        }
        out += len * 2;
        frames -= len;
    }
    return peak;
}

static const svoice_t def_svoice = {
    .vol = { SVOICE_VOL_BASE, SVOICE_VOL_BASE },
    .pitch = SVOICE_PITCH_BASE,
    .sampler = { .amp = { 1.0, 1.0 } },
    .gain = 1.0f
};

void SwAudioInit(void)
{
    int i;

    C1_AudioLock();
    m_amp = 1.0;
    for (i = 0; i < 24; i++) svoices[i] = def_svoice;
    s_audio_up = 1;
    C1_AudioUnlock();
}

void SwAudioKill(void)
{
    int i;

    C1_AudioLock();
    s_audio_up = 0;
    for (i = 0; i < 24; i++) {
        if (svoices[i].sampler.sample) free(svoices[i].sampler.sample);
        svoices[i].sampler.sample = NULL;
        svoices[i].on = 0;
    }
    C1_AudioUnlock();
}

void SwSetMVol(uint32_t vol)
{
    C1_AudioLock();
    m_amp = (double)vol / 0x7F;
    C1_AudioUnlock();
}

static uint8_t pcm_buf[0x80000];

void SwLoadSample(int voice_idx, uint8_t *data, size_t size)
{
    sample_t *sample, *old;
    int loop_offs;

    size -= 32;
    size = ADPCMToPCM16(data, size, pcm_buf, &loop_offs);
    sample = (sample_t *)malloc(sizeof(sample_t) + size + sizeof(int16_t));
    if (!sample) return;
    sample->len = (int)(size / sizeof(int16_t));
    sample->loop_idx = 0;
    if (loop_offs != -1)
        sample->loop_idx = loop_offs / (int)sizeof(int16_t) - sample->len;
    memcpy(sample->data, pcm_buf, size);
    sample->data[sample->len] = sample->data[0];   /* for interpolating loops */
    C1_TestHash16(0x5A4D0000u | (uint32_t)voice_idx, sample->data, sample->len + 1);

    C1_AudioLock();
    old = svoices[voice_idx].sampler.sample;
    svoices[voice_idx].sampler.sample = sample;
    svoices[voice_idx].on = 0;            /* a new sound: the old one stops */
    svoices[voice_idx].sampler.t = 0;
    svoices[voice_idx].sampler.done = 0;
    C1_AudioUnlock();
    if (old) free(old);
}

void SwUnloadSample(int voice_idx)
{
    sample_t *old;

    C1_AudioLock();
    old = svoices[voice_idx].sampler.sample;
    svoices[voice_idx].sampler.sample = NULL;
    C1_AudioUnlock();
    if (old) free(old);
}

void SwNoteOn(int voice_idx)
{
    svoice_t *v = &svoices[voice_idx];

    /* Key on restarts the sound, as the SPU does (upstream: only if the voice
     * was off; a stolen voice played its new sample from where the old one
     * was, cut short or garbled). */
    C1_AudioLock();
    v->on = 1;
    v->sampler.done = 0;
    v->sampler.t = 0;
    v->sampler.amp[0] = (double)v->vol[0] / SVOICE_VOL_BASE;
    v->sampler.amp[1] = (double)v->vol[1] / SVOICE_VOL_BASE;
    v->sampler.freq = step_of(v->pitch);
    C1_AudioUnlock();
    C1_AudioNote(voice_idx, (unsigned)v->pitch, v->sampler.sample ? v->sampler.sample->len : 0,
                 v->sampler.sample ? v->sampler.sample->loop_idx : 0);
}

void SwNoteOff(int voice_idx)
{
    C1_AudioLock();
    svoices[voice_idx].on = 0;
    C1_AudioUnlock();
}

void SwVoiceSetVolume(int voice_idx, uint32_t voll, uint32_t volr)
{
    svoice_t *v = &svoices[voice_idx];

    C1_AudioLock();
    v->vol[0] = limit(voll, 0, 0x3FFF);
    v->vol[1] = limit(volr, 0, 0x3FFF);
    v->sampler.amp[0] = (double)v->vol[0] / SVOICE_VOL_BASE;
    v->sampler.amp[1] = (double)v->vol[1] / SVOICE_VOL_BASE;
    C1_AudioUnlock();
}

void SwVoiceSetPitch(int voice_idx, uint32_t pitch)
{
    svoice_t *v = &svoices[voice_idx];

    C1_AudioLock();
    v->pitch = pitch;
    v->sampler.freq = step_of(v->pitch);
    C1_AudioUnlock();
}

void SwGetAllKeysStatus(uint8_t *status)
{
    int i;

    C1_AudioLock();
    for (i = 0; i < 24; i++) status[i] = svoices[i].on;
    C1_AudioUnlock();
}

void SwVoiceSetCallback(int voice_idx, svoice_callback_t callback)
{
    C1_AudioLock();
    svoices[voice_idx].on = 1;
    svoices[voice_idx].callback = callback;
    C1_AudioUnlock();
}

void SwVoiceSetGain(int voice_idx, float gain)
{
    C1_AudioLock();
    svoices[voice_idx].gain = gain;
    C1_AudioUnlock();
}

/* ------------------------------------------------------------------ */
/* music (midi.c)                                                      */
/* [music] in the log (logs.txt), hosttest MIDILOG=1: what midi.c asked of
   each sequence */
#ifdef C1_HOSTTEST
#define SLOG(...) do { if (getenv("MIDILOG")) { printf("SEP " __VA_ARGS__); printf("\n"); } } while (0)
#else
#define SLOG(...) C1_Log("[music] " __VA_ARGS__)
#endif

typedef struct {
    tsf *synth;
    tml_message *song, *next;  /* the sequence, and the next event to play */
    double ms;                 /* position in the sequence */
    int playing;
    int loops;                 /* plays left; -1 forever (fluid_player_set_loop) */
    float vol[2];
    int fading;
    int fade_start, fade_len;
    float fade_vol[2];
    float fade_rate;
} midi_context_t;

static midi_context_t midi_contexts[2];

static void context_reset(midi_context_t *c)
{
    memset(c, 0, sizeof(*c));
    c->vol[0] = c->vol[1] = 1.0f;
}

void SwMidiInit(void)
{
    C1_AudioLock();
    context_reset(&midi_contexts[0]);
    context_reset(&midi_contexts[1]);
    C1_AudioUnlock();
}

static void close_contexts(void)
{
    tsf *synth[2];
    tml_message *song[2];
    int i;

    C1_AudioLock();
    for (i = 0; i < 2; i++) {
        synth[i] = midi_contexts[i].synth;
        song[i] = midi_contexts[i].song;
        context_reset(&midi_contexts[i]);
    }
    C1_AudioUnlock();
    for (i = 0; i < 2; i++) {
        if (song[i]) tml_free(song[i]);
        if (synth[i]) tsf_close(synth[i]);   /* the copy first would not matter: tsf_copy refcounts */
    }
}

void SwMidiKill(void)
{
    close_contexts();
}

/* A synthesizer that never allocates while playing (the audio thread): the
 * voices and the 16 channels are made now (CrispyCell, 3.85). */
static void synth_setup(tsf *f)
{
    int ch;

    tsf_set_output(f, TSF_STEREO_INTERLEAVED, C1_AUDIO_RATE, 0.0f);
    tsf_set_volume(f, MIDI_VOLUME);
    tsf_set_max_voices(f, 64);
    for (ch = 15; ch >= 0; ch--)
        tsf_channel_set_presetnumber(f, ch, 0, 0);
}

int16_t SwSepOpen(uint8_t *sep, int vab_id, int count)
{
    midi_context_t made[2];
    PThd *pthd;
    uint8_t *sf2, *midi_data, *seq, *mid;
    size_t sf2_size, seq_size, mid_size;
    tsf *base;
    int i;

    close_contexts();
    if (count > 2) count = 2;
    if (vab_id < 0 || vab_id >= 16 || !vabs[vab_id]) return 0;

    /* the bank as a SoundFont (zeroed: VabToSf2 leaves padding unwritten) */
    sf2 = (uint8_t *)calloc(1, 0x400000);
    if (!sf2) return 0;
#ifdef C1_HOSTTEST
    { extern int c1a_interp; if (getenv("GAUSS")) c1a_interp = atoi(getenv("GAUSS")); }   /* GAUSS=0: the linear interpolation */
    /* VABDUMP=1: the bank's tones (center, shift, keys, wave); VABWAVES=<dir>:
       its waves as 16-bit PCM at 44100, vag_<n>.raw (the music's tuning,
       measured: shift raises the note) */
    if (getenv("VABDUMP")) {
        uint8_t *vb = vabs[vab_id];
        uint16_t ps = *(uint16_t *)(vb + 0x12), ts = *(uint16_t *)(vb + 0x14), vs = *(uint16_t *)(vb + 0x16);
        uint8_t *atrs = vb + 0x20, *tone = vb + 0x20 + 128 * 16;
        int pi, pc = 0, ti;
        printf("VAB %d ps %u ts %u vs %u mvol %u\n", vab_id, ps, ts, vs, vb[0x18]);
        for (pi = 0; pi < 128; pi++) {
            int tones = atrs[pi * 16];
            if (!tones) continue;
            for (ti = 0; ti < tones; ti++) {
                uint8_t *t = tone + (pc * 16 + ti) * 32;
                printf("VAB prog %3d tone %d vol %3u pan %3u center %3u shift %3u min %3u max %3u pb %u/%u vag %d adsr %04x %04x parent %d mode %u\n",
                       pi, ti, t[2], t[3], t[4], t[5], t[6], t[7], t[12], t[13], *(int16_t *)(t + 22), *(uint16_t *)(t + 16), *(uint16_t *)(t + 18), *(int16_t *)(t + 20), t[1]);
            }
            pc++;
        }
        if (getenv("VABWAVES")) {
            uint16_t *ws = (uint16_t *)(tone + ps * 16 * 32 + 2);
            uint8_t *body = (uint8_t *)(ws + 255), *pcm = malloc(0x200000);
            int w; uint32_t off = 0;
            for (w = 0; w < vs; w++) {
                char fn[256]; FILE *fo; int loop = -1;
                size_t n = ADPCMToPCM16(body + off, (size_t)ws[w] << 3, pcm, &loop);
                snprintf(fn, sizeof(fn), "%s/vag_%d.raw", getenv("VABWAVES"), w + 1);
                fo = fopen(fn, "wb"); if (fo) { fwrite(pcm, 1, n, fo); fclose(fo); }
                printf("VAG %d bytes %u loop %d\n", w + 1, (unsigned)n, loop);
                off += (uint32_t)ws[w] << 3;
            }
            free(pcm);
        }
    }
#endif
    sf2_size = VabToSf2(vabs[vab_id], sf2);
    C1_TestHash(0x5F200000u, sf2, sf2_size);
    base = tsf_load_memory(sf2, (int)sf2_size);
    free(sf2);
    if (!base) return 0;

    midi_data = (uint8_t *)calloc(1, 0x100000);
    if (!midi_data) { tsf_close(base); return 0; }
    pthd = (PThd *)sep;
    seq = pthd->data;
    for (i = 0; i < count; i++) {
        context_reset(&made[i]);
        mid = midi_data;
        mid_size = SeqToMid(seq, mid, &seq_size);
        C1_TestHash(0x31D00000u | (uint32_t)i, mid, mid_size);
        made[i].song = tml_load_memory(mid, (int)mid_size);
#ifdef C1_HOSTTEST
        if (getenv("VABDUMP")) {   /* each channel: its notes' velocities and keys, its programs and controls (VABKEYS: each key's count) */
            tml_message *mm; int ch;
            for (ch = 0; ch < 16; ch++) {
                int n = 0, vmin = 128, vmax = -1, kmin = 128, kmax = -1, last = -1; char cc[512] = "";
                for (mm = made[i].song; mm; mm = mm->next) {
                    if (mm->channel != ch) continue;
                    if (mm->type == TML_NOTE_ON && mm->velocity) { n++; if (mm->velocity < vmin) vmin = mm->velocity; if (mm->velocity > vmax) vmax = mm->velocity;
                        if (mm->key < kmin) kmin = mm->key; if (mm->key > kmax) kmax = mm->key; }
                    else if ((mm->type == TML_CONTROL_CHANGE || mm->type == TML_PROGRAM_CHANGE) && strlen(cc) < 400) {
                        int v = mm->type == TML_PROGRAM_CHANGE ? 1000 + mm->program : mm->control * 1000 + mm->control_value;
                        if (v != last) { snprintf(cc + strlen(cc), sizeof(cc) - strlen(cc), mm->type == TML_PROGRAM_CHANGE ? " prog%d" : " cc%d=%d",
                                                  mm->type == TML_PROGRAM_CHANGE ? mm->program : mm->control, mm->control_value); last = v; }
                    }
                }
                if (n || cc[0]) printf("SEQ %d ch %2d: %4d notes vel %d-%d keys %d-%d:%s\n", i, ch, n, vmin, vmax, kmin, kmax, cc);
                if (n && getenv("VABKEYS")) { int k, cnt[128] = {0};
                    for (mm = made[i].song; mm; mm = mm->next) if (mm->channel == ch && mm->type == TML_NOTE_ON && mm->velocity) cnt[mm->key & 127]++;
                    printf("SEQ %d ch %2d keys:", i, ch); for (k = 0; k < 128; k++) if (cnt[k]) printf(" %d:%d", k, cnt[k]); printf("\n"); }
            }
        }
#endif
        seq += seq_size;
        made[i].synth = i == 0 ? base : tsf_copy(base);
        if (made[i].synth) synth_setup(made[i].synth);
    }
    free(midi_data);

    C1_AudioLock();
    for (i = 0; i < count; i++) midi_contexts[i] = made[i];
    C1_AudioUnlock();
    return 0;
}

void SwSepClose(int san)
{
    (void)san;
    close_contexts();
}

void SwSepSetVol(int san, int seq_num, uint32_t voll, uint32_t volr)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];
    if (c->vol[0] != (float)((double)voll / 0x7F))   /* (the title sets it every frame) */
        SLOG("sequence %d: volume %u %u (was %.2f)", seq_num, (unsigned)voll, (unsigned)volr, c->vol[0]);

    (void)san;
    C1_AudioLock();
    c->vol[0] = (float)((double)voll / 0x7F);
    c->vol[1] = (float)((double)volr / 0x7F);
    C1_AudioUnlock();
}

void SwSepPlay(int san, int seq_num, int mode, int loops)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];
    SLOG("sequence %d: play (playing %d, at %d ms)", seq_num, c->playing, (int)c->ms);

    (void)san;
    C1_AudioLock();
    /* SsSepPlay(access, seq, play_mode, l_count): play_mode 1 = SSPLAY_PLAY
     * (0 = SSPLAY_PAUSE, ready but paused); l_count 0 = SSPLAY_INFINITY */
    c->loops = loops == 0 ? -1 : loops;
    c->next = c->song;           /* seek 0 */
    c->ms = 0;
    c->playing = c->song != NULL && mode == 1;
    C1_AudioUnlock();
}

void SwSepStop(int san, int seq_num)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];
    SLOG("sequence %d: stop (playing %d, at %d ms)", seq_num, c->playing, (int)c->ms);

    (void)san;
    C1_AudioLock();
    c->playing = 0;
    c->next = c->song;
    c->ms = 0;
    if (c->synth) tsf_note_off_all(c->synth);
    C1_AudioUnlock();
}

void SwSepPause(int san, int seq_num)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];
    SLOG("sequence %d: pause (playing %d, at %d ms)", seq_num, c->playing, (int)c->ms);

    (void)san;
    C1_AudioLock();
    c->playing = 0;
    if (c->synth) tsf_note_off_all(c->synth);
    C1_AudioUnlock();
}

void SwSepReplay(int san, int seq_num)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];
    SLOG("sequence %d: replay (playing %d, at %d ms)", seq_num, c->playing, (int)c->ms);

    (void)san;
    C1_AudioLock();
    c->playing = c->song != NULL;
    C1_AudioUnlock();
}

static void set_fade(int seq_num, uint32_t vol, int ticks, int down)
{
    midi_context_t *c = &midi_contexts[seq_num & 1];

    if (ticks <= 0) ticks = 1;
    C1_AudioLock();
    c->fade_start = GetTicksElapsed() / 34;
    c->fade_len = ticks;
    c->fade_vol[0] = c->vol[0];
    c->fade_vol[1] = c->vol[1];
    c->fade_rate = (float)(((double)vol / 0x7F) / (double)ticks) * (down ? -1.0f : 1.0f);
    c->fading = 1;
    C1_AudioUnlock();
}

void SwSepSetCrescendo(int san, int seq_num, uint32_t vol, int ticks)
{
    (void)san;
    set_fade(seq_num, vol, ticks, 0);
}

void SwSepSetDecrescendo(int san, int seq_num, uint32_t vol, int ticks)
{
    (void)san;
    set_fade(seq_num, vol, ticks, 1);
}

/* Plays the events of the next len frames (then they are rendered). */
static void player_events(midi_context_t *c, int len)
{
    tsf *f = c->synth;
    double end;
    tml_message *m;

    if (!f) return;
    if (c->playing) {
        end = c->ms + (double)len * 1000.0 / C1_AUDIO_RATE;
        for (;;) {
            m = c->next;
            if (!m) {                           /* end of the sequence */
                if (c->loops == -1 || --c->loops > 0) {
                    c->next = c->song;
                    end -= c->ms;
                    c->ms = 0;
                    if (!c->next) break;
                    continue;
                }
                c->playing = 0;
                break;
            }
            if ((double)m->time > end) break;
            switch (m->type) {
            case TML_PROGRAM_CHANGE: tsf_channel_set_presetnumber(f, m->channel, m->program, 0); break;
            case TML_NOTE_ON: {
#ifdef C1_HOSTTEST
                static int solo = -2;   /* SOLOCH=n: only channel n's notes */
                if (solo == -2) solo = getenv("SOLOCH") ? atoi(getenv("SOLOCH")) : -1;
                if (solo >= 0 && m->channel != solo) break;
#endif
                tsf_channel_note_on(f, m->channel, m->key, m->velocity / 127.0f); break;
            }
            case TML_NOTE_OFF:       tsf_channel_note_off(f, m->channel, m->key); break;
            case TML_PITCH_BEND:     tsf_channel_set_pitchwheel(f, m->channel, m->pitch_bend); break;
            case TML_CONTROL_CHANGE: tsf_channel_midi_control(f, m->channel, m->control, m->control_value); break;
            default: break;
            }
            c->next = m->next;
        }
        c->ms = end;
    }
}

/* The sequences' voices: TinySoundFont as it is (tsf_render_short), or with
 * the samples' work on an SPU (c1_synth.c, c1_spu_audio.h; patch 23): the
 * PPU keeps only the per-block part. C1_AudioSpu: the SPU's mix, or 0. */
void tsf_c1_render_parts(tsf **f, short **out, int parts, int samples,
                         int (*spu)(c1_avoice_t *v, int n, int frames, float *out));
int c1_audio_split = 1;                      /* hosttest: C1A_SPLIT=0 the old way */
int (*c1_audio_spu)(c1_avoice_t *v, int n, int frames, float *out) = 0;   /* ps3_spu.c */

static void render_parts(int len, int16_t *out0, int16_t *out1)
{
    tsf *f[2];
    short *o[2];
    int i;

    for (i = 0; i < 2; i++) f[i] = midi_contexts[i].synth;
    o[0] = out0; o[1] = out1;
#ifdef C1_HOSTTEST
    { static int e = -1; if (e < 0) { e = !getenv("C1A_SPLIT") || atoi(getenv("C1A_SPLIT")); c1_audio_split = e; } }
#endif
    if (c1_audio_split) {
        for (i = 0; i < 2; i++) if (!f[i]) memset(o[i], 0, len * 2 * sizeof(int16_t));
        tsf_c1_render_parts(f, o, 2, len, c1_audio_spu);
        return;
    }
    for (i = 0; i < 2; i++) {
        if (f[i]) tsf_render_short(f[i], o[i], len, 0);
        else memset(o[i], 0, len * 2 * sizeof(int16_t));
    }
}

/* The music voice's callback (voice 0); runs inside C1_AudioMix. */
void SwMidiProcess(int ch, float amp[2], float freq, int len, int16_t *data)
{
    static int16_t buf16[2][MIX_MAX * 2];
    static int32_t buf32[MIX_MAX * 2];
    midi_context_t *c;
    int i, j;

    (void)ch; (void)amp; (void)freq;
    memset(buf32, 0, len * 2 * sizeof(int32_t));
    for (i = 0; i < 2; i++) {
        c = &midi_contexts[i];
        if (c->fading) {
            int ticks = GetTicksElapsed() / 34 - c->fade_start;
            if (ticks >= c->fade_len) { ticks = c->fade_len; c->fading = 0; }
            c->vol[0] = c->fade_vol[0] + (float)ticks * c->fade_rate;
            c->vol[1] = c->fade_vol[1] + (float)ticks * c->fade_rate;
            if (c->vol[0] < 0) c->vol[0] = 0;     /* not past silence, inverted */
            if (c->vol[1] < 0) c->vol[1] = 0;
        }
        player_events(c, len);
    }
    render_parts(len, buf16[0], buf16[1]);
    for (i = 0; i < 2; i++) {
        c = &midi_contexts[i];
        for (j = 0; j < len; j++) {
            buf32[j * 2]     += (int32_t)(buf16[i][j * 2]     * c->vol[0]);
            buf32[j * 2 + 1] += (int32_t)(buf16[i][j * 2 + 1] * c->vol[1]);
        }
    }
    for (j = 0; j < len * 2; j++) data[j] = (int16_t)(buf32[j] / 2);
}
