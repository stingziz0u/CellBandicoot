/* unit.c -- host_main's "unit": the Options' menu (c1_menu.c's self test),
 * testlevels.txt's sequence and keys (c1_testlv.c), on the host.
 * Run: C1FLAGS="testlevels.txt unlocked.txt" C1USRDIR=<dir> c1_x86 <data> unit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"
#include "globals.h"
#include "gool.h"
#include "ps3_game.h"

extern uint32_t frames_elapsed;
extern int paused;
extern int c1_host_exit;
extern int C1_MenuSelfTest(void);
extern lid_t C1_TestLevelsHook(lid_t cur, lid_t want);

static int fails;
#define CHECK(c, what) do { if (c) printf("UNIT ok   %s\n", what); \
                            else { printf("UNIT FAIL %s\n", what); fails++; } } while (0)

static lid_t pad(uint32_t raw, lid_t cur)
{
    C1_TestLevelsPad(0, raw, 0);          /* pressed */
    C1_TestLevelsPad(0, 0, 0);            /* let go */
    return C1_TestLevelsHook(cur, (lid_t)-1);
}

static int state_says(const char *want)
{
    char path[256], line[64] = "";
    FILE *f;
    snprintf(path, sizeof(path), "%s/testlevels_state.txt", C1_UsrDir());
    f = fopen(path, "r");
    if (!f) return want == NULL;
    if (!fgets(line, sizeof(line), f)) line[0] = 0;
    fclose(f);
    return want && !strncmp(line, want, strlen(want));
}

static void testlevels(void)
{
    lid_t l;
    int i;
    uint32_t b;

    extern int use_cd;
    use_cd = 0;                           /* as the game sets it before its loop */
    game_state = GAME_STATE_PLAYING;
    paused = 0;
    frames_elapsed = 1000;
    l = C1_TestLevelsHook(LID_TITLE, (lid_t)-1);
    CHECK(l == 0x09, "boot: N. Sanity Beach first");
    CHECK(state_says("running 0"), "state file: running 0");
    life_count = 2 << 8;
    l = C1_TestLevelsHook(0x09, (lid_t)-1);
    CHECK(l == (lid_t)-1 && life_count == 99 << 8, "playing: no change, 99 lives");
    frames_elapsed += 10 * 30 + 2;
    l = C1_TestLevelsHook(0x09, (lid_t)-1);
    CHECK(l == 0x0C, "10 s later: Jungle Rollers");
    l = pad(0x0100 | 0x2000, 0x0C);
    CHECK(l == 0x12, "select+right: The Great Gate");
    l = pad(0x0100 | 0x8000, 0x12);
    CHECK(l == 0x0C, "select+left: back to Jungle Rollers");
    l = pad(0x0100 | 0x4000, 0x0C);
    CHECK(l == 0x0C && state_says("running 1"), "select+down: Jungle Rollers again");
    b = C1_TestLevelsPad(0x0040, 0x0100 | 0x0040, 0);
    C1_TestLevelsPad(0, 0, 0);
    CHECK(b == 0, "select held: nothing reaches the game");
    l = C1_TestLevelsHook(0x0C, 0x24);
    CHECK(l == 0x24, "a bonus round from the level: the game's");
    l = C1_TestLevelsHook(0x24, (lid_t)-2);
    CHECK(l == (lid_t)-2, "and its way back: the game's");
    l = C1_TestLevelsHook(0x0C, LID_TITLE);
    CHECK(l == 0x12, "the level over (the map): The Great Gate");
    /* autoplay */
    b = C1_TestLevelsPad(0x0080, 0x0080, 100);
    CHECK(b == 0x0080, "the player's input as it is");
    frames_elapsed += 4 * 30;
    b = C1_TestLevelsPad(0, 0, 100);
    CHECK(b == 0, "untouched 4 s: nothing");
    frames_elapsed += 2 * 30;
    b = C1_TestLevelsPad(0, 0, 0);
    CHECK(b & 0x1000, "untouched 6 s: the walk (up)");
    paused = 1;
    b = C1_TestLevelsPad(0, 0, 0);
    CHECK(b == 0, "paused: no walk");
    paused = 0;
    /* to the bonus rounds, loaded by the test: their end goes on */
    for (i = 0; i < 40 && l != 0x24; i++) l = pad(0x0100 | 0x2000, l);
    CHECK(l == 0x24, "select+right up to Bonus: Tawna 1");
    l = C1_TestLevelsHook(0x24, (lid_t)-2);
    CHECK(l == 0x33, "a bonus loaded by the test: its end goes to the next (Tawna 2)");
    /* the end: the XMB */
    for (i = 0; i < 20 && !c1_host_exit; i++) l = pad(0x0100 | 0x2000, l);
    CHECK(c1_host_exit && l == (lid_t)-1 && state_says(NULL), "after the last one: the XMB, the state file gone");
}

int C1_UnitTests(void)
{
    fails = 0;
    fails += C1_MenuSelfTest();
    if (C1_FlagFile("testlevels.txt")) testlevels();
    printf("UNIT %s (%d failed)\n", fails ? "FAILED" : "PASSED", fails);
    return fails;
}
