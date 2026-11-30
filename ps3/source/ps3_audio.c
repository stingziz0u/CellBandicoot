/* ps3_audio.c -- the audio port and its thread.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * From CrispyCell's opl_ps3.c, which runs on hardware:
 *   - the full ritual (3.6): audioInit, audioPortOpen, audioGetPortConfig,
 *     the notify event queue, audioPortStart (without it: silence);
 *   - 2 channels, 8 blocks of 256 frames at 48 kHz, float32 interleaved
 *     -1..1 (3.7);
 *   - the thread tops the ring up to 4 blocks ahead of the one the hardware
 *     is playing (readIndex): a late wake-up fills more blocks instead of
 *     the writer falling behind for good;
 *   - priority 500, ahead of the game thread's 1000;
 *   - shutdown: the thread is joined BEFORE anything is destroyed (a mutex
 *     destroyed under a live audio thread reboots the console, 3.8).
 *
 * The samples come from the game (game/c1_sound.c, C1_AudioMix), under the
 * lock the game thread also takes.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ppu-types.h>
#include <audio/audio.h>
#include <sys/event_queue.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/systime.h>

#include <unistd.h>

#include "ps3_log.h"
#include "ps3_audio.h"
#include "game/ps3_game.h"

#define LEAD_BLOCKS 4

/* Upstream averages its 24 voices (sum / 24): the mix peaks near -24 dBFS.
 * C1_AudioMixFloat raises it (C1_OUTPUT_GAIN, soft clipped); the log shows
 * the peak every 10 s. The volumes: PS3_Audio_SetVolume (Options). */

static u32 s_port;
static audioPortConfig s_config;
static sys_event_queue_t s_queue;
static u64 s_queue_key;
static sys_ppu_thread_t s_thread;
static volatile int s_running = 0;
static int s_lock_ok = 0;
static sys_mutex_t s_lock;
static volatile unsigned long long s_blocks = 0;
static float s_peak = 0;
static volatile float s_music_vol = 1.0f, s_sfx_vol = 1.0f;
/* the recording (USRDIR/audiodump.txt, R3; main.c): what the console plays,
 * as int16, kept in memory by the audio thread and written when it stops */
#define REC_SECONDS 120
typedef struct { u32 frame; u16 voice; u16 pitch; s32 len, loop; } rec_note_t;
#define REC_NOTES 8192
static int16_t *s_rec = NULL;
static volatile int s_rec_on = 0, s_rec_full = 0;
static volatile u32 s_rec_frames = 0;
static u32 s_rec_cap = 0;
static rec_note_t *s_notes = NULL;
static volatile int s_nnotes = 0;
static unsigned s_laps = 0;                   /* the hardware caught up: audio lost */
static unsigned long long s_mix_max_us = 0;   /* slowest block to mix */

void PS3_Audio_SetVolume(float music, float sfx)
{
    s_music_vol = music;
    s_sfx_vol = sfx;
}

/* the game thread and the audio thread (game/ps3_game.h) */
void C1_AudioLock(void)   { if (s_lock_ok) sysMutexLock(s_lock, 0); }
void C1_AudioUnlock(void) { if (s_lock_ok) sysMutexUnlock(s_lock); }

static void fill_block(float *dst, int frames)
{
    float peak;
    unsigned long long t0 = sysGetSystemTime(), dt;

    C1_AudioLock();
    peak = C1_AudioMixFloat(dst, frames, s_music_vol, s_sfx_vol);
    C1_AudioUnlock();
    dt = sysGetSystemTime() - t0;
    if (dt > s_mix_max_us) s_mix_max_us = dt;
    if (s_rec_on) {
        u32 at = s_rec_frames, i;
        if (at + (u32)frames > s_rec_cap) { s_rec_on = 0; s_rec_full = 1; }
        else {
            for (i = 0; i < (u32)frames * 2; i++) {
                float x = dst[i] * 32767.0f;
                s_rec[at * 2 + i] = (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : x);
            }
            s_rec_frames = at + (u32)frames;
        }
    }
    if (peak > s_peak) s_peak = peak;
    s_blocks++;
    if ((s_blocks % 1875) == 0) {              /* every 10 s */
        /* a block lasts 5333 us; 4 queued: a mix past ~20 ms loses audio */
        ps3_logf("[audio] %llu blocks, peak %d%% of full scale (gain x%d), slowest mix %llu us, %u dropouts",
                 s_blocks, (int)(s_peak * 100.0f + 0.5f), (int)C1_OUTPUT_GAIN, s_mix_max_us, s_laps);
        s_peak = 0;
        s_mix_max_us = 0;
    }
}

static void audio_thread(void *arg)
{
    const int num_blocks = (int)s_config.numBlocks;
    const int ch = (int)s_config.channelCount;
    volatile u64 *read_index = (volatile u64 *)(uintptr_t)s_config.readIndex;
    float *data = (float *)(uintptr_t)s_config.audioDataStart;
    int next_fill = 0;

    (void)arg;
    while (s_running) {
        sys_event_t event;
        int playing, queued;

        /* timeout or not, top the ring up: a missed notification must not
         * cost a block */
        sysEventQueueReceive(s_queue, &event, 20 * 1000);
        playing = (int)(*read_index % (u64)num_blocks);
        queued = (next_fill - playing - 1 + num_blocks) % num_blocks;
        if (next_fill == playing || queued > LEAD_BLOCKS) {
            next_fill = (playing + 1) % num_blocks;   /* the hardware lapped us */
            queued = 0;
            if (s_blocks > 0) s_laps++;
        }
        while (queued < LEAD_BLOCKS) {
            fill_block(data + next_fill * AUDIO_BLOCK_SAMPLES * ch, AUDIO_BLOCK_SAMPLES);
            next_fill = (next_fill + 1) % num_blocks;
            queued++;
        }
    }
    sysThreadExit(0);
}

int PS3_Audio_Init(void)
{
    audioPortParam params;
    sys_mutex_attr_t attr;
    s32 ret;

    memset(&attr, 0, sizeof(attr));
    attr.attr_protocol  = SYS_MUTEX_PROTOCOL_PRIO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    attr.attr_pshared   = SYS_MUTEX_ATTR_NOT_PSHARED;
    attr.attr_adaptive  = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
    strcpy(attr.name, "c1snd");
    s_lock_ok = sysMutexCreate(&s_lock, &attr) == 0;
    if (!s_lock_ok) { ps3_log("[audio] *** sysMutexCreate failed ***"); return -1; }

    if ((ret = audioInit()) != 0) {
        ps3_logf("[audio] *** audioInit failed (%d) ***", (int)ret);
        return -1;
    }
    memset(&params, 0, sizeof(params));
    params.numChannels = AUDIO_PORT_2CH;
    params.numBlocks   = AUDIO_BLOCK_8;
    params.attrib      = 0;
    params.level       = 1;
    if ((ret = audioPortOpen(&params, &s_port)) != 0) {
        ps3_logf("[audio] *** audioPortOpen failed (%d) ***", (int)ret);
        audioQuit();
        return -1;
    }
    if ((ret = audioGetPortConfig(s_port, &s_config)) != 0 ||
        (ret = audioCreateNotifyEventQueue(&s_queue, &s_queue_key)) != 0) {
        ps3_logf("[audio] *** audioGetPortConfig/CreateNotifyEventQueue failed (%d) ***", (int)ret);
        audioPortClose(s_port);
        audioQuit();
        return -1;
    }
    if ((ret = audioSetNotifyEventQueue(s_queue_key)) != 0) {
        ps3_logf("[audio] *** audioSetNotifyEventQueue failed (%d) ***", (int)ret);
        sysEventQueueDestroy(s_queue, 0);
        audioPortClose(s_port);
        audioQuit();
        return -1;
    }
    sysEventQueueDrain(s_queue);
    if ((ret = audioPortStart(s_port)) != 0) {
        ps3_logf("[audio] *** audioPortStart failed (%d) ***", (int)ret);
        audioRemoveNotifyEventQueue(s_queue_key);
        sysEventQueueDestroy(s_queue, 0);
        audioPortClose(s_port);
        audioQuit();
        return -1;
    }
    s_running = 1;
    ret = sysThreadCreate(&s_thread, audio_thread, NULL, 500, 128 * 1024,
                          THREAD_JOINABLE, "c1audio");
    if (ret != 0) {
        ps3_logf("[audio] *** sysThreadCreate failed (%d) ***", (int)ret);
        s_running = 0;
        audioPortStop(s_port);
        audioRemoveNotifyEventQueue(s_queue_key);
        sysEventQueueDestroy(s_queue, 0);
        audioPortClose(s_port);
        audioQuit();
        return -1;
    }
    ps3_logf("[audio] port open: %d Hz, %d channels, %d blocks of %d",
             C1_AUDIO_RATE, (int)s_config.channelCount, (int)s_config.numBlocks, AUDIO_BLOCK_SAMPLES);
    return 0;
}

void PS3_Audio_Shutdown(void)
{
    u64 code;

    if (!s_running) return;
    s_running = 0;
    sysThreadJoin(s_thread, &code);           /* first: nothing it uses goes before */
    audioPortStop(s_port);
    audioRemoveNotifyEventQueue(s_queue_key);
    sysEventQueueDestroy(s_queue, 0);
    audioPortClose(s_port);
    audioQuit();
    /* the mutex stays: destroying it buys nothing at exit (3.8) */
    ps3_log("[audio] shutdown");
}

/* ---- the recording ---- */

/* the game's sound code: an effect's key on (game/ps3_game.h) */
void C1_AudioNote(int voice, unsigned pitch, int len, int loop)
{
    int n = s_nnotes;

    if (!s_rec_on || !s_notes || n >= REC_NOTES) return;
    s_notes[n].frame = s_rec_frames;
    s_notes[n].voice = (u16)voice;
    s_notes[n].pitch = (u16)pitch;
    s_notes[n].len = len;
    s_notes[n].loop = loop;
    s_nnotes = n + 1;
}

int PS3_Audio_RecStart(void)
{
    u32 secs;

    if (s_rec_on || !s_running) return -1;
    if (!s_notes) s_notes = (rec_note_t *)malloc(sizeof(rec_note_t) * REC_NOTES);
    for (secs = REC_SECONDS; secs >= 30 && !s_rec; secs /= 2) {
        s_rec = (int16_t *)malloc((size_t)secs * C1_AUDIO_RATE * 2 * sizeof(int16_t));
        if (s_rec) s_rec_cap = secs * C1_AUDIO_RATE;
    }
    if (!s_rec || !s_notes) {
        ps3_log("[audio] *** recording: no memory ***");
        return -1;
    }
    s_nnotes = 0;
    s_rec_frames = 0;
    s_rec_full = 0;
    s_rec_on = 1;
    ps3_logf("[audio] recording started (up to %u s)", (unsigned)(s_rec_cap / C1_AUDIO_RATE));
    return 0;
}

int PS3_Audio_Recording(void) { return s_rec_on; }
int PS3_Audio_RecFull(void)   { return s_rec_full; }
unsigned PS3_Audio_RecSeconds(void) { return s_rec_frames / C1_AUDIO_RATE; }

static void put32(FILE *f, u32 v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); fputc((v >> 16) & 0xFF, f); fputc(v >> 24, f); }
static void put16(FILE *f, u32 v) { fputc(v & 0xFF, f); fputc((v >> 8) & 0xFF, f); }

/* Stops and writes USRDIR/audiodump_NNN.wav (48 kHz stereo 16-bit) and
 * audiodump_NNN.txt (each effect's key on). 0 = written. */
int PS3_Audio_RecStop(void)
{
    char wav[128], txt[128];
    FILE *f;
    u32 frames, i;
    int n, k;

    if (!s_rec) return -1;
    s_rec_on = 0;
    s_rec_full = 0;
    usleep(30 * 1000);                 /* the audio thread leaves fill_block */
    frames = s_rec_frames;
    for (n = 1; n < 1000; n++) {
        snprintf(wav, sizeof(wav), PS3_USRDIR "/audiodump_%03d.wav", n);
        if (!ps3_file_exists(wav)) break;
    }
    snprintf(txt, sizeof(txt), PS3_USRDIR "/audiodump_%03d.txt", n);
    f = fopen(wav, "wb");
    if (!f) { ps3_logf("[audio] *** recording: cannot write %s ***", wav); return -1; }
    fwrite("RIFF", 1, 4, f); put32(f, 36 + frames * 4); fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16); put16(f, 1); put16(f, 2); put32(f, C1_AUDIO_RATE); put32(f, C1_AUDIO_RATE * 4);
    put16(f, 4); put16(f, 16); fwrite("data", 1, 4, f); put32(f, frames * 4);
    for (i = 0; i < frames * 2; i++) {          /* little-endian */
        u16 v = (u16)s_rec[i];
        s_rec[i] = (int16_t)((v >> 8) | (v << 8));
    }
    fwrite(s_rec, 4, frames, f);
    fclose(f);
    f = fopen(txt, "w");
    if (f) {
        fprintf(f, "# CellBandicoot audio record %03d: %u frames at %d Hz (%.1f s), gain x%d\n",
                n, (unsigned)frames, C1_AUDIO_RATE, frames / (double)C1_AUDIO_RATE, (int)C1_OUTPUT_GAIN);
        fprintf(f, "# key on of each effect: time_ms voice pitch rate_hz len_samples play_ms loop_idx\n");
        for (k = 0; k < s_nnotes; k++) {
            double rate = s_notes[k].pitch * 44100.0 / 4096.0;
            fprintf(f, "%.1f %d 0x%04x %.0f %d %.1f %d\n", s_notes[k].frame * 1000.0 / C1_AUDIO_RATE,
                    s_notes[k].voice, s_notes[k].pitch, rate, (int)s_notes[k].len,
                    rate > 0 ? s_notes[k].len * 1000.0 / rate : 0.0, (int)s_notes[k].loop);
        }
        fclose(f);
    }
    ps3_logf("[audio] recording %03d written: %.1f s, %d effects (%s)", n,
             frames / (double)C1_AUDIO_RATE, s_nnotes, wav);
    free(s_rec);
    s_rec = NULL;
    s_rec_cap = 0;
    return 0;
}
