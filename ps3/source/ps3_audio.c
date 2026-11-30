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

#include "ps3_log.h"
#include "ps3_audio.h"
#include "game/ps3_game.h"

#define LEAD_BLOCKS 4

/* Upstream averages its 24 voices (sum / 24): the mix peaks near -30 dBFS.
 * The console's output is raised by this much, with clipping; the log
 * shows the peak every 10 s to tune it (an Options volume later). */
#define OUTPUT_GAIN 4

static u32 s_port;
static audioPortConfig s_config;
static sys_event_queue_t s_queue;
static u64 s_queue_key;
static sys_ppu_thread_t s_thread;
static volatile int s_running = 0;
static int s_lock_ok = 0;
static sys_mutex_t s_lock;
static int16_t s_mix[AUDIO_BLOCK_SAMPLES * 2];
static volatile unsigned long long s_blocks = 0;
static int s_peak = 0;

/* the game thread and the audio thread (game/ps3_game.h) */
void C1_AudioLock(void)   { if (s_lock_ok) sysMutexLock(s_lock, 0); }
void C1_AudioUnlock(void) { if (s_lock_ok) sysMutexUnlock(s_lock); }

static void fill_block(float *dst, int frames)
{
    int i;

    C1_AudioLock();
    C1_AudioMix(s_mix, frames, 1);
    C1_AudioUnlock();
    for (i = 0; i < frames * 2; i++) {
        int v = s_mix[i] * OUTPUT_GAIN;
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        dst[i] = (float)v * (1.0f / 32768.0f);
        if (v < 0) v = -v;
        if (v > s_peak) s_peak = v;
    }
    s_blocks++;
    if ((s_blocks % 1875) == 0) {              /* every 10 s */
        ps3_logf("[audio] %llu blocks, peak %d of 32767 (gain x%d)", s_blocks, s_peak, OUTPUT_GAIN);
        s_peak = 0;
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
