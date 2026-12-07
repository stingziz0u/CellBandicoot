/* CellBandicoot: the SPUs (patch 23).
 *
 * Five SPU threads run spu/c1_spu.c: four take the frame's vertex jobs (the
 * worlds' and the models', src/pc/gfx/c1_vtx.c), one the music's voices
 * (source/game/c1_spu_audio.c, from the audio thread). A job is 256 bytes in
 * main memory (c1_vslot_t); its address goes in the SPU's mailbox; the SPU
 * writes the job's sequence number into the job's last 16 bytes when its
 * output is in memory.
 *
 * Safety: a job the SPU does not finish in 100 ms is done here and the SPUs
 * are no longer used (logged). With logs.txt the first jobs are done here
 * too and compared byte for byte ([spu] in the log); a difference: the SPUs
 * off. Select + L3 (logs.txt) switches them off and on (main.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>

#include <ppu-types.h>
#include <sys/spu.h>
#include <lv2/spu.h>
#include <sys/thread.h>
#include <sys/systime.h>

#include "ps3_log.h"
#include "ps3_spu.h"
#include "../../src/pc/gfx/c1_vtx.h"
#include "game/c1_spu_audio.h"

extern const u8 _binary_c1_spu_elf_start[], _binary_c1_spu_elf_end[];

#define WORKERS   4                     /* vertex jobs */
#define AUDIO_SPU WORKERS               /* the music's */
#define THREADS   (WORKERS + 1)
#define MAXV      3072                  /* c1_spu.c's buffers */
#define CHECK_JOBS 300                  /* compared with logs.txt */

static int s_up = 0, s_on = 0;
static sys_spu_group_t s_group;
static sys_spu_thread_t s_thr[THREADS];
static sysSpuImage s_image;
static void *s_elf = NULL;
static u32 s_seq = 0, s_rr = 0, s_aseq = 0;
static u32 s_jobs = 0, s_checked = 0;
unsigned long long c1_spu_wait_us = 0;  /* [perf] (c1_glue.c) */
extern unsigned long long C1_TimeUs(void);

static inline void low_prio(void)  { __asm__ volatile ("or 1,1,1"); }   /* the other thread first */
static inline void med_prio(void)  { __asm__ volatile ("or 2,2,2"); }

int PS3_Spu_Init(void)
{
    sysSpuThreadGroupAttribute ga;
    sysSpuThreadAttribute ta;
    sysSpuThreadArgument arg;
    size_t size = (size_t)(_binary_c1_spu_elf_end - _binary_c1_spu_elf_start);
    s32 ret;
    int i;

    if (s_up) return 0;
    if (ps3_file_exists("/dev_hdd0/game/" PS3_APPID "/USRDIR/nospu.txt")) {
        ps3_log("[spu] nospu.txt: the SPUs are not used");
        return -1;
    }
    ret = sysSpuInitialize(6, 0);
    ps3_logf("[spu] sysSpuInitialize ret=%d; program %u bytes", (int)ret, (unsigned)size);
    s_elf = memalign(128, (size + 127) & ~127u);
    if (!s_elf) return -1;
    memcpy(s_elf, _binary_c1_spu_elf_start, size);
    ret = sysSpuImageImport(&s_image, s_elf, 0);
    if (ret) { ps3_logf("[spu] *** sysSpuImageImport ret=%d: no SPUs ***", (int)ret); return -1; }

    sysSpuThreadGroupAttributeInitialize(ga);
    sysSpuThreadGroupAttributeName(ga, "c1spu");
    ret = sysSpuThreadGroupCreate(&s_group, THREADS, 100, &ga);
    if (ret) { ps3_logf("[spu] *** sysSpuThreadGroupCreate ret=%d: no SPUs ***", (int)ret); return -1; }
    for (i = 0; i < THREADS; i++) {
        sysSpuThreadAttributeInitialize(ta);
        sysSpuThreadAttributeName(ta, "c1spuw");
        sysSpuThreadArgumentInitialize(arg);
        arg.arg0 = (u64)i;
        ret = sysSpuThreadInitialize(&s_thr[i], s_group, i, &s_image, &ta, &arg);
        if (ret) { ps3_logf("[spu] *** sysSpuThreadInitialize %d ret=%d: no SPUs ***", i, (int)ret); return -1; }
    }
    ret = sysSpuThreadGroupStart(s_group);
    if (ret) { ps3_logf("[spu] *** sysSpuThreadGroupStart ret=%d: no SPUs ***", (int)ret); return -1; }
    s_up = s_on = 1;
    {   /* the music's voices (c1_sound.c) */
        extern int (*c1_audio_spu)(c1_avoice_t *v, int n, int frames, float *out);
        c1_audio_spu = PS3_Spu_AudioMix;
    }
    ps3_logf("[spu] %d SPU threads: %d for the vertices, 1 for the music", THREADS, WORKERS);
    return 0;
}

void PS3_Spu_Shutdown(void)
{
    u32 cause, status;
    int i;

    if (!s_up) return;
    s_on = 0;
    for (i = 0; i < THREADS; i++) sysSpuThreadWriteMb(s_thr[i], 0);
    sysSpuThreadGroupJoin(s_group, &cause, &status);
    sysSpuThreadGroupDestroy(s_group);
    sysSpuImageClose(&s_image);
    s_up = 0;
}

int PS3_Spu_Enabled(void) { return s_on; }

void PS3_Spu_Enable(int on)
{
    s_on = on && s_up;
    ps3_logf("[spu] %s", s_on ? "on" : "off (the PPU does their work)");
}

static void off(const char *why)
{
    if (s_on) ps3_logf("[spu] *** %s: the SPUs off, the PPU does their work ***", why);
    s_on = 0;
    s_up = s_up;                        /* (kept: their threads may still answer) */
}

int PS3_Spu_Submit(c1_vslot_t *s)
{
    c1_vjob_t *j = &s->j;
    int w;

    if (!s_on || j->n > MAXV || j->n == 0) return 0;
    j->seq = ++s_seq;
    if (!j->seq) j->seq = ++s_seq;
    *C1V_DONE(s) = 0;
    j->ea_done = (u32)(uintptr_t)C1V_DONE(s);
    __asm__ volatile ("sync" ::: "memory");
    *C1V_CLAIM(s) = j->seq;                       /* free to take (c1_spu.c's claim) */
    __asm__ volatile ("sync" ::: "memory");
    w = s_rr++ % WORKERS;
    s->raw[252] = (u8)w;                          /* (the log of a job not answered) */
    if (sysSpuThreadWriteMb(s_thr[w], (u32)(uintptr_t)s) != 0) {
        *C1V_CLAIM(s) = 0;                        /* not sent: no SPU takes it later (a batch's) */
        return 0;
    }
    s_jobs++;
    return 1;
}

/* A batch (patch 49): the frame's world jobs made ready (Prepare) and the
 * slots' place sent once to every SPU (Kick, bit 0 set: spu/c1_spu.c goes
 * through them all, taking what no one has). Before, a job to a mailbox:
 * four deep, the rest of the frame's jobs went to the PPU (patch 48's log:
 * 16 on the SPUs, 26 on the PPU). Two descriptors in turn: an SPU still
 * reading the last frame's finds its slots taken or ready. */
int PS3_Spu_Prepare(c1_vslot_t *s)
{
    c1_vjob_t *j = &s->j;

    *C1V_CLAIM(s) = 0;
    if (!s_on || j->n > MAXV || j->n == 0) return 0;
    j->seq = ++s_seq;
    if (!j->seq) j->seq = ++s_seq;
    *C1V_DONE(s) = 0;
    j->ea_done = (u32)(uintptr_t)C1V_DONE(s);
    s->raw[252] = 0xFF;                           /* (the log: any SPU) */
    __asm__ volatile ("sync" ::: "memory");
    *C1V_CLAIM(s) = j->seq;
    s_jobs++;
    return 1;
}

static u32 s_batch[2][4] __attribute__((aligned(128)));
static int s_batch_i = 0;

void PS3_Spu_Kick(c1_vslot_t *slots, int n)
{
    u32 *b;
    int w;

    if (!s_on || n <= 0) return;
    s_batch_i ^= 1;
    b = s_batch[s_batch_i];
    b[0] = (u32)(uintptr_t)slots; b[1] = (u32)n; b[2] = (u32)sizeof(c1_vslot_t); b[3] = 0;
    __asm__ volatile ("sync" ::: "memory");
    for (w = 0; w < WORKERS; w++)
        sysSpuThreadWriteMb(s_thr[w], (u32)(uintptr_t)b | 1);   /* full: that one helps next time */
}

static int wait_done(c1_vslot_t *s, u32 seq)
{
    volatile u32 *d = C1V_DONE(s);
    unsigned long long t0 = C1_TimeUs(), t;

    while (*d != seq) {
        low_prio();
        t = C1_TimeUs();
        if (t - t0 > 100000) { med_prio(); return 0; }
        if (t - t0 > 200) sysUsleep(20);           /* long: let the other threads have it */
    }
    med_prio();
    __asm__ volatile ("lwsync" ::: "memory");
    c1_spu_wait_us += C1_TimeUs() - t0;
    return 1;
}

/* The PPU takes a job no SPU has started (the claim word still its seq):
 * 1, the caller works it out. Then the SPU that gets its address leaves it.
 * (Patch 28's log: jobs no SPU had taken for 100 ms, the SPUs off.) */
unsigned c1_spu_stolen = 0;

int PS3_Spu_TrySteal(c1_vslot_t *s)
{
    u32 seq = s->j.seq;
    if (!seq) return 0;
    if (!__sync_bool_compare_and_swap(C1V_CLAIM(s), seq, 0)) return 0;
    c1_spu_stolen++;
    return 1;
}

void PS3_Spu_Wait(c1_vslot_t *s)
{
    static u8 check[MAXV * 32] __attribute__((aligned(128)));
    c1_vjob_t *j = &s->j;
    const void *in = (const void *)(uintptr_t)j->ea_in;
    const void *nx = j->has_next ? (const void *)(uintptr_t)j->ea_next : 0;
    void *out = (void *)(uintptr_t)j->ea_out;
    u32 bytes = j->n * (j->kind == C1V_WORLD ? sizeof(c1_wv_t) : sizeof(c1_ov_t));

    if (*C1V_DONE(s) != j->seq && PS3_Spu_TrySteal(s)) {   /* not started: here */
        C1V_Run(j, in, nx, out);
        return;
    }
    if (!wait_done(s, j->seq)) {
        int i;
        /* an SPU took it and did not finish in 100 ms */
        ps3_logf("[spu] job %u (kind %u, %u vertices, in 0x%08x out 0x%08x, worker %u): an SPU took it and did not finish in 100 ms",
                 (unsigned)j->seq, (unsigned)j->kind, (unsigned)j->n, (unsigned)j->ea_in,
                 (unsigned)j->ea_out, (unsigned)(s->raw[252]));
        for (i = 0; i < THREADS; i++) {
            s32 st = 0;
            s32 r = sysSpuThreadGetExitStatus(s_thr[i], &st);
            ps3_logf("[spu] thread %d: %s (status %d)", i, r == 0 ? "exited" : "running or stopped", (int)st);
        }
        off("an SPU did not answer");
        C1V_Run(j, in, nx, out);
        return;
    }
    if (ps3_log_enabled() && s_checked < CHECK_JOBS) {
        s_checked++;
        C1V_Run(j, in, nx, check);
        if (memcmp(check, out, bytes) != 0) {
            u32 k;
            for (k = 0; k < bytes && check[k] == ((u8 *)out)[k]; k++);
            ps3_logf("[spu] job %u (kind %u, %u vertices): the SPU's differs from the PPU's at byte %u",
                     (unsigned)j->seq, (unsigned)j->kind, (unsigned)j->n, (unsigned)k);
            memcpy(out, check, bytes);
            off("the SPU's vertices differ");
        }
        else if (s_checked == CHECK_JOBS)
            ps3_logf("[spu] %d jobs compared with the PPU's: the same", CHECK_JOBS);
    }
}

/* the music's voices (c1_synth.c): 1 when the SPU did them */
int PS3_Spu_AudioMix(c1_avoice_t *v, int n, int frames, float *out)
{
    static c1_vslot_t slot;
    c1_ajob_t *j = (c1_ajob_t *)&slot.j;

    if (!s_on || n <= 0) return 0;
    memset(&slot, 0, sizeof(slot));
    j->kind = C1A_MIX;
    j->nvoices = (u32)n;
    j->ea_voices = (u32)(uintptr_t)v;
    j->ea_out = (u32)(uintptr_t)out;
    j->frames = (u32)frames;
    j->seq = ++s_aseq;
    if (!j->seq) j->seq = ++s_aseq;
    j->ea_done = (u32)(uintptr_t)C1V_DONE(&slot);
    __asm__ volatile ("sync" ::: "memory");
    *C1V_CLAIM(&slot) = j->seq;
    __asm__ volatile ("sync" ::: "memory");
    if (sysSpuThreadWriteMb(s_thr[AUDIO_SPU], (u32)(uintptr_t)&slot) != 0) return 0;
    {
        volatile u32 *d = C1V_DONE(&slot);
        unsigned long long t0 = C1_TimeUs();
        while (*d != j->seq) {
            if (C1_TimeUs() - t0 > 100000) {
                ps3_log("[spu] the music's SPU did not answer in 100 ms");
                off("the music's SPU did not answer");
                return 0;                   /* (the PPU mixes this block) */
            }
            sysUsleep(30);
        }
    }
    __asm__ volatile ("lwsync" ::: "memory");
    return 1;
}
