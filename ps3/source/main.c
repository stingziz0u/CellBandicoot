/* main.c -- CellBandicoot: platform start-up.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * The game with picture, sound and pad, straight at 720p at 30 fps. With USRDIR/logs.txt and USRDIR/autotest.txt the game runs
 * headless instead and checks itself against the PC (ps3_test.c). Without
 * the game data a screen says what to copy.
 *
 * Every link that has broken before without any error leaves a line in the
 * log (only with logs.txt), in order:
 *   [0] the binary reaches main()        -> if not, -lrt -llv2 are missing
 *   [1] game thread
 *   [2] sysutil callback registered      -> without it, quitting from the PS
 *                                           button restarts the console
 *   [3] USRDIR and streams/
 *   [4] pad
 *   [5] video (in test mode ps3_test.c brings it up for its screens)
 *   [6] the game data
 *   [7] memory probe
 *   [8] the game, test mode, or the screen asking for the data
 *   [9] clean shutdown
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>

#include <ppu-types.h>
#include <ppu-lv2.h>
#include <sys/thread.h>
#include <sys/process.h>
#include <sys/memory.h>
#include <sysutil/sysutil.h>
#include <sys/systime.h>

#include "ps3_log.h"
#include "ps3_spu.h"
#include "ps3_video.h"
#include "ps3_pad.h"
#include "ps3_test.h"
#include "ps3_audio.h"
#include "game/ps3_game.h"
#include "game/ps3_draw.h"

#include <lv2/systime.h>

/* The loader reads this ELF section to size the primary thread's stack. */
SYS_PROCESS_PARAM(1001, 0x100000);

#define TITLE "CellBandicoot"

static volatile int s_exit_requested = 0;

int PS3_ExitRequested(void) { return s_exit_requested; }

/* ---- what the game side asks of the platform (game/ps3_game.h) ---- */
const char *C1_DataDir(void) { return PS3_USRDIR "/"; }

static int s_playing = 0;

/* ---- the audio recording: USRDIR/audiodump.txt turns it on, R3 starts and
 * stops it (as in ssb64-ps3); the notice shows in the top black bar ---- */
static int s_rec_enabled = 0;
static char s_notice[64];
static int s_notice_frames = 0;         /* > 0: the notice still shows */

static void notice(const char *text, int frames)
{
    snprintf(s_notice, sizeof(s_notice), "%s", text);
    s_notice_frames = frames;
}

const char *C1_Notice(void)
{
    if (PS3_Audio_Recording()) {        /* for as long as it records */
        unsigned t = PS3_Audio_RecSeconds();
        snprintf(s_notice, sizeof(s_notice), "Audio recording  %u:%02u", t / 60, t % 60);
        return s_notice;
    }
    return s_notice_frames > 0 ? s_notice : NULL;
}

/* Select held (player 1): with L3 / R3 the SPU and render thread toggles */
static int select_held(void)
{
    u16 b = 0;
    int lx, ly, rx, ry;

    if (PS3_Pad_Player(0, &b, &lx, &ly, &rx, &ry) < 0) return 0;
    return (b & PAD_SELECT) != 0;
}

static void recording_frame(void)
{
    if (s_notice_frames > 0) s_notice_frames--;
    if (!s_rec_enabled) return;
    if (PS3_Audio_RecFull() && !PS3_Audio_Recording()) {          /* the buffer filled up */
        notice(PS3_Audio_RecStop() == 0 ? "Finished this audio record (full)" : "Audio record: cannot write", 120);
        return;
    }
    if (!PS3_Pad_Pressed(PAD_R3) || select_held()) return;   /* Select + R3: the render thread */
    if (PS3_Audio_Recording())
        notice(PS3_Audio_RecStop() == 0 ? "Finished this audio record" : "Audio record: cannot write", 120);
    else if (PS3_Audio_RecStart() < 0)
        notice("Audio record: no memory", 120);
}

/* L3, only with logs.txt (a test toggle, as in the other ports): the GPU
 * renderer or the PSX's (the CPU), to compare them (the [perf] lines of the
 * log say which one); the Options' Renderer shows it too */
static void renderer_frame(void)
{
    if (!ps3_log_enabled()) return;
    /* Select + L3: the SPUs (their work on the PPU, to compare); Select +
     * R3: the render thread (the frame drawn by the game's thread) */
    if (select_held() && PS3_Pad_Pressed(PAD_L3)) {
        PS3_Spu_Enable(!PS3_Spu_Enabled());
        notice(PS3_Spu_Enabled() ? "SPUs: on" : "SPUs: off (PPU)", 120);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_R3)) {
        if (PS3_Rsx_ThreadOn()) PS3_Rsx_StopThread();
        else PS3_Rsx_StartThread();
        notice(PS3_Rsx_ThreadOn() ? "Render thread: on" : "Render thread: off", 120);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_UP)) {           /* the 60 fps models' in-between frames */
        extern int c1_interp_mode;
        static const char *names[3] = { "Models at 60: toward the next frame (patch 52)",
                                        "Models at 60: off (the PSX's frames)",
                                        "Models at 60: between the frames shown" };
        c1_interp_mode = (c1_interp_mode + 1) % 3;
        notice(names[c1_interp_mode], 150);
        ps3_logf("[test] %s", names[c1_interp_mode]);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_DOWN)) {         /* the RSX's frame done before the next */
        extern int c1_rsx_sync;
        c1_rsx_sync = !c1_rsx_sync;
        notice(c1_rsx_sync ? "RSX: each frame finished before the next" : "RSX: overlapped (normal)", 150);
        ps3_logf("[test] RSX sync %s", c1_rsx_sync ? "on" : "off");
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_LEFT)) {         /* patch 66: the world's shades by depth */
        extern int c1_truez;
        c1_truez = !c1_truez;
        notice(c1_truez ? "Shades: by depth (patch 66)" : "Shades: the PSX's order (original)", 150);
        ps3_logf("[test] shades by depth: %s", c1_truez ? "on" : "off");
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_TRIANGLE)) {     /* the 16:9 sides' fill */
        extern int c1_fill_mode;
        static const char *names[6] = { "Fill: as set", "Fill: off", "Fill: zone only",
                                        "Fill: + neighbours", "Fill: + their neighbours",
                                        "Fill TEST: everything, no 4:3 band" };
        c1_fill_mode = (c1_fill_mode + 1) % 6;
        notice(names[c1_fill_mode], 120);
        ps3_logf("[fill] %s", names[c1_fill_mode]);
        return;
    }
    /* the 16:9 fill's diagnostics (c1_glue.c's DiagFrame): Select + L1 the
     * view, R1 the frame into the log, L2 the fill inside the 4:3 view,
     * R2 its depth test */
    if (select_held() && PS3_Pad_Pressed(PAD_L1)) {
        extern int c1_diag_view;
        static const char *names[3] = { "Diag: off", "Diag: tint (G zone B nb R nb2, pink near, cyan wall)",
                                        "Diag: fill only (tinted)" };
        c1_diag_view = (c1_diag_view + 1) % 3;
        notice(names[c1_diag_view], 180);
        ps3_logf("[diag] %s", names[c1_diag_view]);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_R1)) {
        extern int c1_diag_dump;
        c1_diag_dump = 1;
        notice("Diag: frame written to the log", 120);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_L2)) {   /* the zone's fill: all at the sides, all inside too, the lists' margin */
        extern int c1_fill_lists, c1_fill_inband, c1_fill_inmargin;
        static int st = 0;
        static const int lists[5] = { 0, 0, 0, 8, 16 };
        char t[72];
        st = (st + 1) % 5;
        c1_fill_lists = lists[st];
        c1_fill_inband = st == 2;
        c1_fill_inmargin = st == 0 ? 4 : 0;
        if (c1_fill_lists) snprintf(t, sizeof(t), "Fill: the lists of %d points each way", c1_fill_lists);
        else if (c1_fill_inband) snprintf(t, sizeof(t), "Fill: everything, inside the 4:3 too (patch 39-48)");
        else if (c1_fill_inmargin) snprintf(t, sizeof(t), "Fill: the sides, inside the lists of 4 points (patch 50)");
        else snprintf(t, sizeof(t), "Fill: everything at the sides only (patch 49)");
        notice(t, 150);
        ps3_logf("[diag] %s", t);
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_CIRCLE)) {
        extern int c1_relax_cull;
        c1_relax_cull = !c1_relax_cull;
        notice(c1_relax_cull ? "Near ground: drawn (GPU clips)" : "Near ground: culled (PSX)", 120);
        ps3_logf("[diag] PSX cull relaxed: %s", c1_relax_cull ? "on" : "off");
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_SQUARE)) {
        extern int c1_fill_over;
        c1_fill_over = !c1_fill_over;
        notice(c1_fill_over ? "Fill: over the list at the sides (patch 39)" : "Fill: only where the list drew nothing", 150);
        ps3_logf("[diag] fill over the list at the sides: %s", c1_fill_over ? "on" : "off");
        return;
    }
    if (select_held() && PS3_Pad_Pressed(PAD_R2)) {
        extern int c1_diag_nodepth;
        c1_diag_nodepth = !c1_diag_nodepth;
        notice(c1_diag_nodepth ? "Fill depth test: off (patch 31)" : "Fill depth test: on", 120);
        ps3_logf("[diag] fill depth test: %s", c1_diag_nodepth ? "off" : "on");
        return;
    }
    if (!PS3_Pad_Pressed(PAD_L3)) return;
    if (C1_MenuToggleRenderer()) {
        notice("Renderer: GPU", 120);
        ps3_log("[L3] renderer: GPU");
    }
    else {
        notice("Renderer: PSX (CPU)", 120);
        ps3_log("[L3] renderer: PSX (CPU)");
    }
}

static void rumble_frame(void);

int C1_FrameHook(int frame, int frames)
{
    sysUtilCheckCallback();          /* without pumping the queue the event never arrives */
    if (s_playing) { PS3_Pad_Frame(); recording_frame(); renderer_frame(); rumble_frame(); }
    else PS3_Test_Progress(frame, frames);
    return s_exit_requested;
}

unsigned long long C1_TimeUs(void) { return sysGetSystemTime(); }
/* the game asks to leave (testlevels.txt done): as quitting from the XMB */
void C1_RequestExit(void) { s_exit_requested = 1; }
void C1_SleepUs(unsigned us) { usleep(us); }

/* The DualShock's buttons are the PSX's, bit for bit; the left stick works
 * as the d-pad (the game knows nothing of analog). Patch 41: the game's
 * actions on the buttons the Options give them (C1_PadReadGame); the menus
 * keep the buttons as they are (C1_PadRead). */
static int s_opt_stick = 1, s_opt_inv_x = 0, s_opt_inv_y = 0, s_opt_thr = 64, s_opt_vibration = 1;
static int s_bind[C1_ACT_COUNT] = { C1_BTN_CROSS, C1_BTN_SQUARE, C1_BTN_CIRCLE, C1_BTN_TRIANGLE, C1_BTN_START };
static const u16 k_btn[C1_BTN_COUNT] = { 0, PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE,
                                         PAD_L1, PAD_R1, PAD_L2, PAD_R2, PAD_START };
/* what the game reads for each action: jump, spin (square), spin (circle), HUD, pause */
static const u16 k_act[C1_ACT_COUNT] = { PAD_CROSS, PAD_SQUARE, PAD_CIRCLE, PAD_TRIANGLE, PAD_START };

void C1_ApplyOptions(const c1_options *o)
{
    int i;
    PS3_Audio_SetVolume(o->music / 10.0f, o->sfx / 10.0f);
    PS3_Rsx_SetDisplay(o->filter, o->wide, o->res);
    PS3_Rsx_SetOverscan(o->overscan);
    PS3_Rsx_SetFrameRate(o->fps60 ? 60 : 30);
    s_opt_stick = o->stick;
    s_opt_inv_x = o->stick_inv_x;
    s_opt_inv_y = o->stick_inv_y;
    PS3_Pad_SetDeadzone(o->stick_dz * 8);
    s_opt_thr = 120 - o->stick_sens * 11;          /* 5: 65 of 127, as before */
    for (i = 0; i < C1_ACT_COUNT; i++)
        s_bind[i] = o->bind[i] >= 0 && o->bind[i] < C1_BTN_COUNT ? o->bind[i] : 0;
    s_opt_vibration = o->vibration;
    if (!s_opt_vibration) C1_Rumble(0, 0, 0);
}

const char *C1_SaveDir(void) { return PS3_USRDIR "/saves"; }
const char *C1_UsrDir(void) { return PS3_USRDIR; }

/* a debug/test switch: USRDIR/<name>, only with USRDIR/logs.txt */
int C1_FlagFile(const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), PS3_USRDIR "/%s", name);
    return ps3_log_enabled() && ps3_file_exists(path);
}

int C1_LogOn(void) { return ps3_log_enabled(); }

void C1_TraceWrite(int ch, int tag, int a, int b, int c, unsigned frame) { ps3_trace(ch, tag, a, b, c, frame); }

void C1_Log(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ps3_log(buf);
}

/* the saves' date: the clock plus the console's time zone and summer time */
unsigned long long C1_LocalTime(void)
{
    u64 sec = 0, nsec = 0;
    s32 tz = 0, dst = 0;

    sysGetCurrentTime(&sec, &nsec);
    sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_TIMEZONE, &tz);
    sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME, &dst);
    return sec + (long long)tz * 60 + (dst ? 3600 : 0);
}

/* the menus' */
unsigned C1_PadRead(void)
{
    unsigned b = PS3_Pad_Buttons();
    int lx = PS3_Pad_LeftX(), ly = PS3_Pad_LeftY();

    if (lx < -64) b |= PAD_LEFT;
    if (lx >  64) b |= PAD_RIGHT;
    if (ly < -64) b |= PAD_UP;
    if (ly >  64) b |= PAD_DOWN;
    return b;
}

/* the game's (SwPadRead): the actions where the Options put them; the
 * d-pad, select and the shoulders nobody took as they are */
unsigned C1_PadReadGame(void)
{
    unsigned raw = PS3_Pad_Buttons(), b, taken = 0;
    int i;

    for (i = 0; i < C1_ACT_COUNT; i++) taken |= k_btn[s_bind[i]];
    b = raw & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_SELECT | PAD_L3 | PAD_R3
               | PAD_L1 | PAD_R1 | PAD_L2 | PAD_R2) & ~taken;
    for (i = 0; i < C1_ACT_COUNT; i++)
        if (s_bind[i] && (raw & k_btn[s_bind[i]])) b |= k_act[i];
    if (s_opt_stick) {
        int lx = PS3_Pad_LeftX(), ly = PS3_Pad_LeftY();
        if (s_opt_inv_x) lx = -lx;
        if (s_opt_inv_y) ly = -ly;
        if (lx < -s_opt_thr) b |= PAD_LEFT;
        if (lx >  s_opt_thr) b |= PAD_RIGHT;
        if (ly < -s_opt_thr) b |= PAD_UP;
        if (ly >  s_opt_thr) b |= PAD_DOWN;
    }
    return b;
}

/* the motors for a while (C1_FrameHook stops them); the Options' Vibration */
static unsigned long long s_rumble_until;
void C1_Rumble(int small_on, int big, int ms)
{
    if (!s_opt_vibration || (!small_on && !big) || ms <= 0) {
        s_rumble_until = 0;
        PS3_Pad_Rumble(0, 0);
        return;
    }
    s_rumble_until = sysGetSystemTime() + (unsigned long long)ms * 1000ull;
    PS3_Pad_Rumble(small_on, big);
}
static void rumble_frame(void)
{
    if (s_rumble_until && sysGetSystemTime() >= s_rumble_until) {
        s_rumble_until = 0;
        PS3_Pad_Rumble(0, 0);
    }
}

/* ---- the game, on its own stack below 2 GB (it keeps addresses in 32 bits) ---- */
#define GAME_STACK (8 * 1024 * 1024)

static void game_on_stack(void *arg)
{
    (void)arg;
    C1_RunGame();
}

static void play(void)
{
    void *stack;

    if (PS3_Rsx_Init() < 0) {
        ps3_log("[8] FATAL: the RSX backend did not start");
        return;
    }
    PS3_Rsx_SetFrameRate(30);
    /* patch 23: the SPUs (vertices, music) and the render thread; files in
     * USRDIR turn them off: nospu.txt, nothread.txt */
    PS3_Spu_Init();
    if (!ps3_file_exists(PS3_USRDIR "/nothread.txt")) PS3_Rsx_StartThread();
    else ps3_log("[8] nothread.txt: no render thread");
    if (PS3_Audio_Init() < 0)
        ps3_log("[8] WARNING: no sound");
    s_rec_enabled = ps3_file_exists(PS3_USRDIR "/audiodump.txt");
    if (s_rec_enabled) ps3_log("[8] audiodump.txt: R3 records the sound");
    c1_fly = ps3_file_exists(PS3_USRDIR "/flyingtest.txt");
    if (c1_fly) ps3_log("[8] flyingtest.txt: flying (R1 up, L1 down), no deaths");
    stack = malloc(GAME_STACK);
    if (!stack) { ps3_log("[8] FATAL: no memory for the game stack"); return; }
    ps3_logf("[8] game stack %p, starting the game", stack);
    s_playing = 1;
    ps3_call_on_stack(game_on_stack, NULL, (char *)stack + GAME_STACK);
    s_playing = 0;
    ps3_log("[8] the game returned");
    if (PS3_Audio_Recording() || PS3_Audio_RecFull()) PS3_Audio_RecStop();   /* quit while recording */
    PS3_Audio_Shutdown();
    PS3_Rsx_StopThread();
    PS3_Spu_Shutdown();
}

static void sysutil_callback(u64 status, u64 param, void *userdata)
{
    (void)param;
    (void)userdata;
    if (status == SYSUTIL_EXIT_GAME) {
        ps3_log("[sysutil] SYSUTIL_EXIT_GAME -> quitting");
        s_exit_requested = 1;
    }
}

static void list_dir(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    int count = 0;

    if (!d) { ps3_logf("[fs] %s -> cannot open", path); return; }
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (count < 64) ps3_logf("[fs]     %s", e->d_name);
        count++;
    }
    closedir(d);
    ps3_logf("[fs] %s -> %d entries", path, count);
}

/* The game keeps its data structures with 32-bit pointers: everything it
 * can point at must live below 4 GB (and its stack below 2 GB). */
struct lv2_meminfo { u32 total; u32 avail; };

static void probe_memory(void)
{
    static int in_data = 1;
    static int in_bss;
    int on_stack = 0;
    void *small = malloc(64);
    void *big = malloc(16 * 1024 * 1024);
    struct lv2_meminfo info = { 0, 0 };

    ps3_logf("[mem] sizeof: void* %u, long %u, int %u", (unsigned)sizeof(void *),
             (unsigned)sizeof(long), (unsigned)sizeof(int));
    ps3_logf("[mem] code %p .data %p .bss %p stack %p", (void *)probe_memory,
             (void *)&in_data, (void *)&in_bss, (void *)&on_stack);
    ps3_logf("[mem] malloc(64) %p, malloc(16 MB) %p", small, big);
    lv2syscall1(352, (u64)(unsigned long)&info);
    ps3_logf("[mem] lv2 user memory: %u KB free of %u KB", info.avail / 1024, info.total / 1024);
    free(big);
    free(small);
}

static void status_screen(int levels, int title)
{
    static char l_found[96];
    const char *lines[10];
    int n = 0, armed = 0;

    snprintf(l_found, sizeof(l_found), "Levels found: %d%s", levels,
             title ? " (title screen included)." : ", but not the title screen (S0000019).");
    lines[n++] = "No Crash Bandicoot (USA) data found.";
    lines[n++] = l_found;
    lines[n++] = "Copy every S00000NN.NSD and S00000NN.NSF of your disc";
    lines[n++] = "(from all of its S0..S3 folders) to";
    lines[n++] = PS3_USRDIR "/streams";
    lines[n++] = "";
    lines[n++] = "START: quit.";

    while (!s_exit_requested) {
        u16 b;
        PS3_Video_TextScreen(TITLE, lines, n, -1);
        sysUtilCheckCallback();
        PS3_Pad_Frame();
        b = PS3_Pad_Buttons();
        if (!b) armed = 1;                     /* a button may come held from the XMB */
        else if (armed && (b & PAD_START)) { ps3_log("[8] START -> quitting"); break; }
        usleep(30000);
    }
}

static void game_thread(void *arg)
{
    int levels, title, test;

    (void)arg;
    ps3_log("[1] game thread started");

    ps3_log("[2] registering the sysutil callback");
    sysUtilRegisterCallback(0, sysutil_callback, NULL);

    ps3_log("[3] filesystem");
    list_dir(PS3_USRDIR);
    list_dir(PS3_USRDIR "/streams");

    ps3_log("[4] pad");
    if (PS3_Pad_Init() < 0)
        ps3_log("[4] WARNING: ioPadInit failed, going on without a pad");

    test = PS3_Test_Requested();
    if (test)
        ps3_log("[5] video: brought up by the test");
    else {
        ps3_log("[5] video");
        if (PS3_Video_Init() < 0) {
            ps3_log("[5] FATAL: could not start the RSX");
            goto done;
        }
        ps3_logf("[5] video %ux%u", (unsigned)PS3_Video_Width(), (unsigned)PS3_Video_Height());
    }

    ps3_log("[6] game data");
    levels = C1_CountLevels(PS3_USRDIR "/", &title);
    ps3_logf("[6] %d levels (NSD+NSF pairs) in streams/, title screen: %s", levels, title ? "yes" : "NO");

    ps3_log("[7] memory probe");
    probe_memory();

    if (title && test) {
        ps3_log("[8] test mode (logs.txt + autotest.txt)");
        PS3_Test_Step();
    }
    else if (title) {
        ps3_log("[8] game");
        play();
    }
    else {
        ps3_log("[8] no game data: status screen");
        if (PS3_Video_Init() < 0) {          /* test mode without data: not up yet */
            ps3_log("[8] FATAL: could not start the RSX");
            goto done;
        }
        status_screen(levels, title);
    }

done:
    ps3_log("[9] shutdown");
    PS3_Video_Shutdown();
    PS3_Rsx_Shutdown();
    PS3_Pad_Shutdown();
    sysUtilUnregisterCallback(0);
    ps3_log("[9] shutdown complete");
    ps3_log_shutdown();
    sysThreadExit(0);
}

int main(int argc, char **argv)
{
    sys_ppu_thread_t tid;
    u64 exit_code;

    (void)argc;
    (void)argv;

    ps3_log_init();
    ps3_logf("[0] main() reached -- %s", PS3_APPID);

    /* the default thread has a small stack: the work goes in a thread of its own */
    if (sysThreadCreate(&tid, game_thread, NULL, 1000, 1024 * 1024,
                        THREAD_JOINABLE, "c1main") != 0) {
        ps3_log("[0] FATAL: sysThreadCreate failed");
        ps3_log_shutdown();
        return 1;
    }
    sysThreadJoin(tid, &exit_code);
    return 0;
}
