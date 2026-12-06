/* c1_testlv.c -- the levels' test and the unlocked map (logs.txt only).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * USRDIR/logs.txt and USRDIR/unlocked.txt: the island map with every level
 * open (levels_unlocked 0x20, the GameShark level select's value), on a new
 * game, a game over and a loaded slot. Saving keeps it in the slot.
 *
 * USRDIR/logs.txt and USRDIR/testlevels.txt: from boot, every level in the
 * game's order, then the bonus rounds, the intro and the endings, each for
 * a while (60 s; a number in testlevels.txt changes it, 0: no time limit),
 * with 99 lives. The player plays; untouched for 5 s Crash walks forward,
 * jumps and spins by himself. Select+Right: next, Select+Left: previous,
 * Select+Down: this one again. The game leaving a level (its end, a game
 * over) goes on to the next one; a bonus round entered from a level and
 * its return are the game's own. Each start and end goes to the log;
 * USRDIR/testlevels_state.txt keeps the one running, so after a crash the
 * next boot logs it as CRASHED and goes on with the next one. After the
 * last one the state file is removed and the game goes back to the XMB.
 */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "common.h"
#include "globals.h"
#include "gool.h"
#include "ns.h"
#include "level.h"
#include "ps3_game.h"
#include "ps3_draw.h"

extern int paused;
extern ns_struct ns;
void C1P_DrawText(int x, int y, const char *str, int r, int g, int b);   /* c1_play.c */

typedef struct { uint8_t lid; const char *name; } test_level_t;

static const test_level_t k_levels[] = {
    { 0x09, "N. Sanity Beach" },   { 0x0C, "Jungle Rollers" },   { 0x12, "The Great Gate" },
    { 0x0E, "Boulders" },          { 0x0F, "Upstream" },         { 0x0A, "Papu Papu" },
    { 0x15, "Rolling Stones" },    { 0x11, "Hog Wild" },         { 0x1A, "Native Fortress" },
    { 0x18, "Up the Creek" },      { 0x17, "Ripper Roo" },       { 0x20, "The Lost City" },
    { 0x1C, "Temple Ruins" },      { 0x14, "Road to Nowhere" },  { 0x13, "Boulder Dash" },
    { 0x1E, "Whole Hog" },         { 0x23, "Sunset Vista" },     { 0x21, "Koala Kong" },
    { 0x06, "Heavy Machinery" },   { 0x03, "Cortex Power" },     { 0x05, "Generator Room" },
    { 0x07, "Toxic Waste" },       { 0x08, "Pinstripe" },        { 0x16, "The High Road" },
    { 0x2E, "Slippery Climb" },    { 0x28, "Lights Out" },       { 0x2A, "Fumbling in the Dark" },
    { 0x1D, "Jaws of Darkness" },  { 0x37, "Castle Machinery" }, { 0x1B, "Dr. N. Brio" },
    { 0x29, "The Lab" },           { 0x2C, "The Great Hall" },   { 0x1F, "Dr. Neo Cortex" },
    { 0x22, "Stormy Ascent" },
    { 0x24, "Bonus: Tawna 1" },    { 0x33, "Bonus: Tawna 2" },   { 0x25, "Bonus: Brio" },
    { 0x34, "Bonus: Cortex" },     { 0x26, "Bonus (0x26)" },
    { 0x38, "Intro" },             { 0x2D, "Level end (0x2D)" }, { 0x39, "Ending" },
};
#define N_LEVELS (int)(sizeof(k_levels) / sizeof(k_levels[0]))

#define IDLE_US   5000000ull       /* untouched this long: autoplay */
#define SHOW_US   5000000ull       /* the level's name on screen */

static int s_on = -1, s_unlock = -1;
static int s_idx = -1;             /* in k_levels; -1: not started */
static int s_seconds = 60;
static int s_direct;               /* this level was loaded by the test (not by the game) */
static int s_want = -2;            /* a level asked for: next / previous / again (-2 none) */
static unsigned long long s_start_us, s_last_input_us;
static uint32_t s_prev_pad;
static char s_state_path[256];

/* the clock (hosttest has none: the game's frames there, 30 a second) */
static unsigned long long tl_now(void)
{
#ifdef C1_HOSTTEST
    extern uint32_t frames_elapsed;
    return (unsigned long long)frames_elapsed * 33333ull;
#else
    return C1_TimeUs();
#endif
}

static int test_on(void)
{
    if (s_on < 0) {
        FILE *f;
        char path[256];
        s_on = C1_FlagFile("testlevels.txt");
        if (s_on) {
            snprintf(path, sizeof(path), "%s/testlevels.txt", C1_UsrDir());
            f = fopen(path, "r");
            if (f) { int n; if (fscanf(f, "%d", &n) == 1 && n >= 0) s_seconds = n; fclose(f); }
            snprintf(s_state_path, sizeof(s_state_path), "%s/testlevels_state.txt", C1_UsrDir());
            C1_Log("[testlevels] on: %d levels, %d s each (0: no limit)", N_LEVELS, s_seconds);
        }
    }
    return s_on;
}

int C1_Unlocked(void)
{
    if (s_unlock < 0) {
        s_unlock = C1_FlagFile("unlocked.txt");
        if (s_unlock) C1_Log("[unlocked] every level open on the map");
    }
    return s_unlock;
}

/* level.c's LevelResetGlobals (a new game, a game over), the slots, and
   each frame on the title's level */
void C1_UnlockLevels(void)
{
    if (C1_Unlocked() && levels_unlocked < 0x20) levels_unlocked = 0x20;
}

static int level_exists(int lid)
{
    FILE *f = C1_Fopen(NSGetFilename(0, lid), "rb");   /* the data's own names */
    long n = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n > 0;
}

static void state_write(int i)
{
    FILE *f = fopen(s_state_path, "w");
    if (f) { fprintf(f, "running %d\n", i); fclose(f); }
}

/* the first one to run: after the one that was running when the console left */
static int state_resume(void)
{
    FILE *f = fopen(s_state_path, "r");
    int i = -1;
    if (!f) return 0;
    if (fscanf(f, "running %d", &i) != 1) i = -1;
    fclose(f);
    if (i >= 0 && i < N_LEVELS) {
        C1_Log("[testlevels] %d/%d lid %02x %s: CRASHED (it was running when the console left)",
               i + 1, N_LEVELS, k_levels[i].lid, k_levels[i].name);
        return i + 1;
    }
    return 0;
}

static void level_end(const char *why)
{
    if (s_idx < 0 || s_idx >= N_LEVELS) return;
    C1_Log("[testlevels] %d/%d lid %02x %s: end after %d s (%s)", s_idx + 1, N_LEVELS,
           k_levels[s_idx].lid, k_levels[s_idx].name, (int)((tl_now() - s_start_us) / 1000000ull), why);
}

/* the level at i or the next one there is; none left: the XMB */
static lid_t level_go(int i, int dir)
{
    for (; i >= 0 && i < N_LEVELS; i += dir) {
        if (level_exists(k_levels[i].lid)) break;
        C1_Log("[testlevels] %d/%d lid %02x %s: not in the data, skipped", i + 1, N_LEVELS,
               k_levels[i].lid, k_levels[i].name);
    }
    if (i < 0) i = 0;
    if (i >= N_LEVELS) {
        s_idx = N_LEVELS;
        remove(s_state_path);
        C1_Log("[testlevels] finished: back to the XMB");
        C1_RequestExit();
        return (lid_t)-1;
    }
    s_idx = i;
    s_direct = 1;
    s_start_us = s_last_input_us = tl_now();
    state_write(i);
    C1_Log("[testlevels] %d/%d lid %02x %s: start", i + 1, N_LEVELS, k_levels[i].lid, k_levels[i].name);
    return (lid_t)k_levels[i].lid;
}

/* main.c's CoreLoop each frame, before it changes level: which one now */
lid_t C1_TestLevelsHook(lid_t cur, lid_t want)
{
    if (!test_on() || s_idx >= N_LEVELS) return want;
    if (s_idx < 0) return level_go(state_resume(), 1);          /* from the boot */
    if (life_count < (50 << 8)) life_count = 99 << 8;           /* lives to spare */
    if (s_want != -2) {
        int d = s_want;
        s_want = -2;
        level_end(d > 0 ? "skipped" : d < 0 ? "back" : "again");
        return level_go(s_idx + d, d < 0 ? -1 : 1);
    }
    if (want == (lid_t)-1) {
        if (s_seconds > 0 && !paused && tl_now() - s_start_us > (unsigned long long)s_seconds * 1000000ull) {
            level_end("time");
            return level_go(s_idx + 1, 1);
        }
        return want;
    }
    /* the game leaves the level: a bonus round from a level and its way
       back are the game's; anything else (the map, a game over, a return
       from a bonus the test loaded) is the next one */
    if (want != LID_TITLE && !(want == (lid_t)-2 && s_direct && cur == k_levels[s_idx].lid)) {
        if (want != (lid_t)-2) s_direct = 0;
        else s_direct = 1;
        C1_Log("[testlevels] the game goes from lid %02x to %d", (int)cur, (int)want);
        return want;
    }
    level_end(want == LID_TITLE ? "the game left it" : "bonus over");
    return level_go(s_idx + 1, 1);
}

/* c1_glue.c's SwPadRead: the pad as the game gets it; untouched a while,
   the walk (forward, now and then aside, a jump, a spin) */
uint32_t C1_TestLevelsPad(uint32_t b, uint32_t raw, int frame)
{
    unsigned long long now;
    uint32_t edge;

    if (!test_on() || s_idx < 0 || s_idx >= N_LEVELS) return b;
    now = tl_now();
    edge = raw & ~s_prev_pad;
    s_prev_pad = raw;
    if (raw & 0x0100) {                                      /* select + */
        if (edge & 0x2000) s_want = 1;                       /* right */
        else if (edge & 0x8000) s_want = -1;                 /* left */
        else if (edge & 0x4000) s_want = 0;                  /* down */
        return 0;
    }
    if (raw) { s_last_input_us = now; return b; }
    if (now - s_last_input_us < IDLE_US || paused || game_state != GAME_STATE_PLAYING) return b;
    b = 0x1000;                                              /* up */
    if (frame % 200 > 150) b |= (frame / 200) & 1 ? 0x2000 : 0x8000;
    if (frame % 45 < 3) b |= 0x0040;                         /* cross */
    if (frame % 70 < 3) b |= 0x0080;                         /* square */
    return b;
}

/* the overlay: the level's name a while, the last seconds */
void C1_TestLevelsFrame(void)
{
    char buf[96];
    unsigned long long now;

    if (!ns.ldat) return;
    if (ns.ldat->lid == LID_TITLE) C1_UnlockLevels();
    if (!test_on() || s_idx < 0 || s_idx >= N_LEVELS) return;
    now = tl_now();
    if (now - s_start_us < SHOW_US) {
        snprintf(buf, sizeof(buf), "TEST %d/%d %s", s_idx + 1, N_LEVELS, k_levels[s_idx].name);
        C1P_DrawText(4, 216, buf, 255, 230, 64);
        C1P_DrawText(4, 226, "SELECT+RIGHT NEXT  +LEFT BACK  +DOWN AGAIN", 200, 200, 200);
    }
    else if (s_seconds > 0) {
        int left = s_seconds - (int)((now - s_start_us) / 1000000ull);
        if (left <= 5 && left >= 0) {
            snprintf(buf, sizeof(buf), "NEXT LEVEL IN %d", left);
            C1P_DrawText(4, 226, buf, 255, 230, 64);
        }
    }
}
