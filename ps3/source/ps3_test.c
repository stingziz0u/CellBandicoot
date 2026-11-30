/* ps3_test.c -- stage 1 test mode.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Only with USRDIR/logs.txt AND USRDIR/autotest.txt. The game runs with no
 * picture and no sound, a fixed 34 ticks per frame and scripted input, and
 * every 100 frames writes a checkpoint (a hash of everything it would have
 * drawn and of every object) to USRDIR/autotest_result.txt. The PC build of
 * the same code (ps3/hosttest) writes the same lines: any difference is a
 * console bug, and the checkpoint says within which 100 frames it starts.
 *
 * One run per process, like on the PC: after each run the game starts again
 * from zero through USRDIR/RELOAD.SELF (EBOOT.BIN is NPDRM and
 * sysProcessExitSpawn2 cannot start it). USRDIR/autotest_state.txt says
 * where the test is:
 *     next <i>      run i goes now
 *     running <i>   run i was going when the console left: it is written
 *                   down as CRASH and the test goes on with the next one
 * Without the state file the test starts from the first run. When the list
 * is finished the state file is removed; quitting with the PS button also
 * ends the test (the next start begins again).
 *
 * A progress screen shows the run, a bar for the whole test and the time
 * left; it is redrawn every PROGRESS_EVERY frames of a run. The test start
 * is kept in the state file (sysGetSystemTime counts from power-on, so it
 * goes on across the spawns). Before each spawn every flip is waited for
 * and the RSX taken down. Each run also writes an "M" line (free memory,
 * time) so a leak across spawns would show; the comparison ignores it.
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/sysutil.h>
#include <lv2/systime.h>
#include <ppu-lv2.h>

#include "ps3_log.h"
#include "ps3_video.h"
#include "ps3_pad.h"
#include "ps3_test.h"
#include "game/ps3_game.h"

#ifndef PS3_PATCHLEVEL
#define PS3_PATCHLEVEL 0
#endif

#define TITLE        "CellBandicoot - test"
#define LIST_FILE    PS3_USRDIR "/autotest.txt"
#define STATE_FILE   PS3_USRDIR "/autotest_state.txt"
#define RESULT_FILE  PS3_USRDIR "/autotest_result.txt"
#define RELOAD_SELF  PS3_USRDIR "/RELOAD.SELF"
#define MAX_RUNS     256
#define GAME_STACK   (8 * 1024 * 1024)
#define CHECK_EVERY  100
#define PROGRESS_EVERY 50

static c1_run_t s_runs[MAX_RUNS];
static FILE *s_res;

int PS3_Test_Requested(void)
{
    return ps3_log_enabled() && ps3_file_exists(LIST_FILE);
}

/* ---- state file: "<next|running> <run> <test start, us since power-on>" ---- */
static u64 s_start_us;

static int read_state(int *running)
{
    char word[16] = "";
    unsigned long long start = 0;
    int i = -1;
    FILE *f = fopen(STATE_FILE, "r");

    *running = 0;
    if (!f) return -1;
    if (fscanf(f, "%15s %d %llu", word, &i, &start) < 2) i = -1;
    fclose(f);
    *running = !strcmp(word, "running");
    s_start_us = start;
    return i;
}

static void write_state(const char *word, int i)
{
    FILE *f = fopen(STATE_FILE, "w");
    if (!f) { ps3_logf("[test] cannot write %s", STATE_FILE); return; }
    fprintf(f, "%s %d %llu\n", word, i, (unsigned long long)s_start_us);
    fclose(f);
}

/* ---- results file: one line at a time, flushed (a crash keeps them) ---- */
static void result(const char *line)
{
    if (s_res) { fputs(line, s_res); fputc('\n', s_res); fflush(s_res); }
    ps3_log(line);
}

static void resultf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void resultf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    result(buf);
}

/* ---- screens: the only time the RSX is brought up in test mode ---- */
static void screen_until_start(const char *const *lines, int n)
{
    int armed = 0;

    if (PS3_Video_Init() < 0) {
        ps3_log("[test] no video for the screen: quitting");
        return;
    }

    while (!PS3_ExitRequested()) {
        u16 b;
        PS3_Video_TextScreen(TITLE, lines, n, -1);
        sysUtilCheckCallback();
        PS3_Pad_Frame();
        b = PS3_Pad_Buttons();
        if (!b) armed = 1;                       /* a button may come held from the XMB */
        else if (armed && (b & PAD_START)) break;
        usleep(30000);
    }
}

/* ---- progress screen ---- */
static int s_run_i = -1, s_run_n;
static char s_desc[64];

void PS3_Test_Progress(int frame, int frames)
{
    static char l1[96], l2[96], l3[96];
    const char *lines[7];
    double done;
    u64 now;
    int pct;

    if (s_run_i < 0 || (frame % PROGRESS_EVERY) != 0 || frames <= 0) return;
    done = ((double)s_run_i + (double)frame / frames) / s_run_n;   /* 0..1 of the test */
    pct = (int)(done * 100.0);
    now = sysGetSystemTime();

    snprintf(l1, sizeof(l1), "Run %d of %d: %s", s_run_i + 1, s_run_n, s_desc);
    snprintf(l2, sizeof(l2), "Test: %d %%, frame %d of %d of this run", pct, frame, frames);
    if (s_start_us && now > s_start_us && done > 0.02) {
        double left = (double)(now - s_start_us) / 1000000.0 * (1.0 - done) / done;
        snprintf(l3, sizeof(l3), "About %d min %02d s left", (int)left / 60, (int)left % 60);
    }
    else
        snprintf(l3, sizeof(l3), "Working out the time left...");
    lines[0] = l1;
    lines[1] = l2;
    lines[2] = l3;
    lines[3] = "";
    lines[4] = "The game starts again by itself between runs.";
    lines[5] = "Results go to USRDIR/autotest_result.txt.";
    PS3_Video_TextScreen(TITLE, lines, 6, pct);
}

/* ---- the run, on the game's stack ---- */
static c1_run_t s_cur;
static int s_frames_run;

static void run_on_game_stack(void *arg)
{
    (void)arg;
    s_frames_run = C1_RunHeadless(&s_cur, result, CHECK_EVERY, 0);
}

void PS3_Test_Step(void)
{
    static char l1[96], err[160];
    const char *lines[6];
    char desc[64];
    int n, i, running;
    void *stack;
    u64 t0;

    n = C1_TestList(PS3_USRDIR "/", LIST_FILE, s_runs, MAX_RUNS, err, sizeof(err));
    if (n < 0) {
        ps3_logf("[test] %s", err);
        lines[0] = "The test list could not be made:";
        lines[1] = err;
        lines[2] = "";
        lines[3] = "START: quit.";
        screen_until_start(lines, 4);
        return;
    }

    i = read_state(&running);
    if (i < 0) {                                       /* a new test */
        i = 0;
        s_start_us = sysGetSystemTime();
        s_res = fopen(RESULT_FILE, "w");
        if (s_res) fprintf(s_res, "# CellBandicoot autotest -- patch %d -- %d runs\n", PS3_PATCHLEVEL, n);
        ps3_logf("[test] new test, %d runs", n);
    }
    else {
        s_res = fopen(RESULT_FILE, "a");
        if (running) {
            resultf("CRASH run %d (the console left the test during this run)", i);
            i++;
        }
    }
    if (!s_res) ps3_logf("[test] cannot open %s: results only in the log", RESULT_FILE);

    if (i >= n) {                                      /* finished */
        result("DONE");
        if (s_res) { fclose(s_res); s_res = NULL; }
        remove(STATE_FILE);
        ps3_logf("[test] finished: %d runs", n);
        snprintf(l1, sizeof(l1), "Test finished: %d runs.", n);
        lines[0] = l1;
        lines[1] = "Send USRDIR/autotest_result.txt.";
        lines[2] = "Delete autotest.txt to leave test mode.";
        lines[3] = "";
        lines[4] = "START: quit.";
        screen_until_start(lines, 5);
        return;
    }

    s_cur = s_runs[i];
    C1_RunDesc(&s_cur, desc, sizeof(desc));

    if (PS3_Video_Init() < 0)
        ps3_log("[test] no video: the run goes on without the progress screen");
    else {
        s_run_i = i;
        s_run_n = n;
        snprintf(s_desc, sizeof(s_desc), "%s", desc);
        PS3_Test_Progress(0, s_cur.frames);
    }

    /* below 2 GB, like the host test: the game keeps addresses in 32 bits */
    stack = malloc(GAME_STACK);
    if (!stack) { ps3_log("[test] FATAL: no memory for the game stack"); return; }
    ps3_logf("[test] run %d/%d: %s, game stack %p", i + 1, n, desc, stack);

    write_state("running", i);
    resultf("RUN %s", desc);
    t0 = sysGetSystemTime();
    ps3_call_on_stack(run_on_game_stack, NULL, (char *)stack + GAME_STACK);
    s_run_i = -1;
    {
        struct { u32 total; u32 avail; } mem = { 0, 0 };
        double secs = (double)(sysGetSystemTime() - t0) / 1000000.0;
        lv2syscall1(352, (u64)(unsigned long)&mem);
        ps3_logf("[test] run %d: %d frames in %.1f s", i + 1, s_frames_run, secs);
        resultf("M run %d free %u KB of %u KB, %.1f s", i, mem.avail / 1024, mem.total / 1024, secs);
    }

    if (PS3_ExitRequested()) {
        resultf("ABORTED at run %d (Quit Game)", i);
        if (s_res) { fclose(s_res); s_res = NULL; }
        remove(STATE_FILE);
        return;
    }
    write_state("next", i + 1);
    if (s_res) { fclose(s_res); s_res = NULL; }

    if (!ps3_file_exists(RELOAD_SELF)) {
        ps3_log("[test] RELOAD.SELF missing: start the game again to go on");
        lines[0] = "RELOAD.SELF is missing from USRDIR (reinstall the PKG).";
        lines[1] = "Start the game again to go on with the next run.";
        lines[2] = "";
        lines[3] = "START: quit.";
        screen_until_start(lines, 4);
        return;
    }
    ps3_log("[test] next run in a fresh process (RELOAD.SELF)");
    PS3_Video_Shutdown();                /* waits for every flip first */
    PS3_Pad_Shutdown();
    sysUtilUnregisterCallback(0);
    ps3_log_shutdown();
    usleep(100000);
    sysProcessExitSpawn2(RELOAD_SELF, NULL, NULL, NULL, 0, 1001, SYS_PROCESS_SPAWN_STACK_SIZE_1M);
    /* only reached if the spawn failed: the next start goes on from here */
    exit(0);
}
