/* host_main.c -- the platform side of the host test (Linux).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Runs game/c1_glue.c exactly as the console's test mode does, so that the
 * console's autotest_result.txt can be compared line for line:
 *
 *   c1_<arch> <datadir> list [autotest.txt]      the runs, one per line
 *   c1_<arch> <datadir> run <i> [autotest.txt]   run number i (from 0)
 *   c1_<arch> <datadir> lid <lid> <frames> <input>
 *
 * VERBOSE=1 adds one "F ..." line per frame, DUMP=<frame> prints every
 * polygon and object of that frame. The game runs on a stack below 2 GB
 * (shim.c), like on the console.
 */

#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

#include "ps3_game.h"
#include "ps3_draw.h"

static const char *s_datadir = "./";

const char *C1_DataDir(void) { return s_datadir; }
int C1_FrameHook(int frame, int frames) { (void)frame; (void)frames; return 0; }

/* Only the test mode runs on the host: the play mode's services are empty. */
unsigned long long C1_TimeUs(void) { return 0; }
#include <time.h>
unsigned long long C1_HostWallUs(void)   /* FRAMETIME (c1_glue.c) */
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000;
}
void C1_SleepUs(unsigned us) { (void)us; }
void C1_Rumble(int small_on, int big, int ms) { if (getenv("QOLTEST")) printf("QT rumble small %d big %d %d ms\n", small_on, big, ms); }
/* MENUKEYS="n:hex,...": C1_PadRead's n-th call (and the next) answers hex
 * (the menus' buttons; c1_menu.c's B_ bits) */
unsigned C1_PadRead(void)
{
    static unsigned n = 0;
    const char *p = getenv("MENUKEYS");
    unsigned r = 0;
    n++;
    while (p && *p) {
        unsigned at = (unsigned)strtoul(p, (char **)&p, 10), v = 0;
        if (*p == ':') v = (unsigned)strtoul(p + 1, (char **)&p, 16);
        if (n >= at && n < at + 2) r |= v;
        if (*p == ',') p++; else break;
    }
    return r;
}
unsigned C1_PadReadGame(void) { return 0; }
/* C1FLAGS="unlocked.txt testlevels.txt" */
int C1_FlagFile(const char *name) { const char *f = getenv("C1FLAGS"); return f && strstr(f, name); }
int c1_host_exit;
void C1_RequestExit(void) { c1_host_exit = 1; }
const char *C1_UsrDir(void) { return getenv("C1USRDIR") ? getenv("C1USRDIR") : "/tmp"; }
void C1_AudioNote(int voice, unsigned pitch, int len, int loop) { (void)voice; (void)pitch; (void)len; (void)loop; }
const char *C1_Notice(void) { return NULL; }
void C1_AudioLock(void) { }
void C1_AudioUnlock(void) { }
int  PS3_Rsx_Init(void) { return 0; }
void PS3_Rsx_Shutdown(void) { }
void C1R_Begin(void); void PS3_Rsx_BeginFrame(void) { C1R_Begin(); }
void PS3_Rsx_EndFrame(void) { }
void PS3_Rsx_SetFrameRate(int fps) { (void)fps; }
void PS3_Rsx_SetDisplay(int filter, int wide, int res) { (void)filter; (void)wide; (void)res; }
void PS3_Rsx_SetOverscan(int percent) { (void)percent; }
void C1_ApplyOptions(const c1_options *o) { (void)o; }
const char *C1_SaveDir(void) { return "/tmp/c1saves"; }
unsigned long long C1_LocalTime(void) { return (unsigned long long)time(NULL); }
int C1_LogOn(void) { return getenv("VERBOSE") != 0; }
void C1_TraceWrite(int ch, int tag, int a, int b, int c, unsigned frame)
{ static int on = -1; if (on < 0) on = getenv("TRACE") != 0; if (on) printf("TR%d %u %c %d %d %d\n", ch, frame, tag, a, b, c); }
void C1_TraceRt(int on, unsigned frame) { (void)on; (void)frame; }
void C1_Log(const char *fmt, ...) { va_list ap; if (!getenv("VERBOSE")) return; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); }
int  PS3_Rsx_TexCreate(int w, int h, const uint32_t *pix) { (void)w; (void)h; (void)pix; return 0; }
void PS3_Rsx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix, int sync)
{ (void)id; (void)x; (void)y; (void)w; (void)h; (void)pix; (void)sync; }
void PS3_Rsx_TexDelete(int id) { (void)id; }
void C1R_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade);
void PS3_Rsx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade)
{ C1R_Draw(v, n, tex, blend, shade); }
void C1R_SetTransforms(const float *xf, int count);
void PS3_Rsx_SetTransforms(const float *xf, int count) { C1R_SetTransforms(xf, count); }
int PS3_Rsx_Filtering(void) { return 0; }
void *PS3_Rsx_CallBegin(void (*fn)(void *), unsigned size) { (void)fn; (void)size; return 0; }
void PS3_Rsx_CallEnd(void) { }
void PS3_Rsx_WaitFrames(int maxpending) { (void)maxpending; }
int PS3_Rsx_ThreadOn(void) { return 0; }
unsigned long long PS3_Rsx_RenderUs(void) { return 0; }
void PS3_Rsx_Stats(unsigned long long *a, unsigned long long *b, unsigned long long *c, unsigned long long *d)
{ *a = *b = *c = *d = 0; }
/* no SPUs here: soft.c works the jobs out itself (pc/gfx/c1_vtx.c) */
#include "../../src/pc/gfx/c1_vtx.h"
/* SPUSIM=1: the SPUs as the console has them, taking the jobs and doing
   them late (at the Wait): the paths for SPU jobs (the PPU's share, the
   deferred objects) run here too. A Wait on a slot not taken aborts. */
static int spusim = -1;
#define SIM_MAX 4096
static c1_vslot_t *sim_q[SIM_MAX];
static int sim_n = 0;
static int sim_on(void) { if (spusim < 0) spusim = getenv("SPUSIM") && atoi(getenv("SPUSIM")); return spusim; }
int PS3_Spu_Submit(c1_vslot_t *s)
{
    static unsigned seq = 0;
    if (!sim_on() || sim_n >= SIM_MAX) return 0;
    s->j.seq = ++seq;
    sim_q[sim_n++] = s;
    return 1;
}
int PS3_Spu_Prepare(c1_vslot_t *s) { return PS3_Spu_Submit(s); }
void PS3_Spu_Kick(c1_vslot_t *slots, int n) { (void)slots; (void)n; }
/* the PPU taking a job no SPU started: here every other one */
int PS3_Spu_TrySteal(c1_vslot_t *s)
{
    int i;
    if (!sim_on() || !(s->j.seq & 1)) return 0;
    for (i = 0; i < sim_n && sim_q[i] != s; i++);
    if (i == sim_n) return 0;
    sim_q[i] = sim_q[--sim_n];
    return 1;
}
void PS3_Spu_Wait(c1_vslot_t *s)
{
    int i;
    if (!sim_on()) return;
    for (i = 0; i < sim_n && sim_q[i] != s; i++);
    if (i == sim_n) { fprintf(stderr, "SPUSIM: wait on a slot not taken (kind %d)\n", s->j.kind); abort(); }
    C1V_Run(&s->j, (const void *)(uintptr_t)s->j.ea_in,
            s->j.has_next ? (const void *)(uintptr_t)s->j.ea_next : 0, (void *)(uintptr_t)s->j.ea_out);
    sim_q[i] = sim_q[--sim_n];
}
int PS3_Spu_Enabled(void) { return sim_on(); }
unsigned long long c1_spu_wait_us = 0;
void PS3_Rsx_TexDims(int id, int *w, int *h) { (void)id; *w = *h = 0; }
void C1R_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade);
void PS3_Rsx_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade)
{ C1R_Draw3(v, n, tex, blend, shade); }
void C1R_Depth(int mode); void PS3_Rsx_Depth(int m) { C1R_Depth(m); }
void C1R_FillBand(float zoom, int marks, int band); void PS3_Rsx_FillBand(float z, int m, int b) { C1R_FillBand(z, m, b); }
void PS3_Video_RequestShot(const char *path) { (void)path; }
double PS3_Video_VblankUs(void) { return 0.0; }   /* the 60 fps clock on the vblanks: the console's only */
void PS3_Rsx_Image(int w, int h, const uint32_t *pix, int x, int y)
{ (void)w; (void)h; (void)pix; (void)x; (void)y; }

static void report(const char *line) { puts(line); }

static int run_one(const c1_run_t *r)
{
    char d[64];
    const char *v = getenv("VERBOSE");

    printf("RUN %s\n", C1_RunDesc(r, d, sizeof(d)));
    fflush(stdout);
    C1_RunHeadless(r, report, 100, v && atoi(v));
    fflush(stdout);
    return 0;
}

int host_main(int argc, char **argv)
{
    static char dir[512];
    static c1_run_t runs[256];
    char err[160], d[64];
    int n, i;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <datadir> list [autotest.txt] | run <i> [autotest.txt] | lid <lid> <frames> <input>\n", argv[0]);
        return 2;
    }
    snprintf(dir, sizeof(dir), "%s%s", argv[1], argv[1][strlen(argv[1]) - 1] == '/' ? "" : "/");
    s_datadir = dir;

    if (!strcmp(argv[2], "lid") && argc >= 6) {
        c1_run_t r;
        r.lid = (int)strtol(argv[3], NULL, 16);
        r.frames = atoi(argv[4]);
        r.demo = !strcmp(argv[5], "demo");
        r.input = !strcmp(argv[5], "walk") ? -1 : !strncmp(argv[5], "tap", 3) ? atoi(argv[5] + 3) : 0;
        return run_one(&r);
    }

    n = C1_TestList(s_datadir, argc > 4 ? argv[4] : (argc > 3 && !strcmp(argv[2], "list") ? argv[3] : NULL),
                    runs, 256, err, sizeof(err));
    if (n < 0) { fprintf(stderr, "%s\n", err); return 1; }

    if (!strcmp(argv[2], "unit")) { extern int C1_UnitTests(void); return C1_UnitTests() ? 1 : 0; }
    if (!strcmp(argv[2], "list")) {
        for (i = 0; i < n; i++) printf("%d %s\n", i, C1_RunDesc(&runs[i], d, sizeof(d)));
        return 0;
    }
    if (!strcmp(argv[2], "run") && argc >= 4) {
        i = atoi(argv[3]);
        if (i < 0 || i >= n) { fprintf(stderr, "run %d: the list has %d\n", i, n); return 1; }
        return run_one(&runs[i]);
    }
    fprintf(stderr, "unknown command %s\n", argv[2]);
    return 2;
}
