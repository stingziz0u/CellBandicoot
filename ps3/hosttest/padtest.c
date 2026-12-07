/* padtest.c -- see padtest.sh */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
typedef uint16_t u16; typedef uint64_t u64; typedef int32_t s32;
#define PAD_SELECT 0x0100
#define PAD_L3 0x0200
#define PAD_R3 0x0400
#define PAD_START 0x0800
#define PAD_UP 0x1000
#define PAD_RIGHT 0x2000
#define PAD_DOWN 0x4000
#define PAD_LEFT 0x8000
#define PAD_L2 0x0001
#define PAD_R2 0x0002
#define PAD_L1 0x0004
#define PAD_R1 0x0008
#define PAD_TRIANGLE 0x0010
#define PAD_CIRCLE 0x0020
#define PAD_CROSS 0x0040
#define PAD_SQUARE 0x0080
#define PS3_USRDIR "/tmp"
#include "ps3_game.h"

static unsigned s_buttons; static int s_lx, s_ly, s_dz = -1, s_small = -1, s_big = -1;
static unsigned long long s_now;
unsigned PS3_Pad_Buttons(void) { return s_buttons; }
int PS3_Pad_LeftX(void) { return s_lx; }
int PS3_Pad_LeftY(void) { return s_ly; }
void PS3_Pad_SetDeadzone(int dz) { s_dz = dz; }
void PS3_Pad_Rumble(int small, int big) { s_small = small; s_big = big; }
void PS3_Audio_SetVolume(float a, float b) { (void)a; (void)b; }
void PS3_Rsx_SetDisplay(int a, int b, int c) { (void)a; (void)b; (void)c; }
void PS3_Rsx_SetOverscan(int a) { (void)a; }
void PS3_Rsx_SetFrameRate(int a) { (void)a; }
unsigned long long sysGetSystemTime(void) { return s_now; }
int ps3_log_enabled(void) { return 1; }
int ps3_file_exists(const char *p) { (void)p; return 0; }
void ps3_log(const char *s) { (void)s; }
void ps3_trace(int ch, int tag, int a, int b, int c, unsigned frame) { (void)ch; (void)tag; (void)a; (void)b; (void)c; (void)frame; }
#define SYSUTIL_SYSTEMPARAM_ID_TIMEZONE 0
#define SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME 1
void sysGetCurrentTime(u64 *s, u64 *n) { *s = 0; *n = 0; }
void sysUtilGetSystemParamInt(int id, s32 *v) { (void)id; *v = 0; }

#include "pad_block.inc"

static int fails;
#define CHECK(c, what) do { if (c) printf("UNIT ok   pad: %s\n", what); \
                            else { printf("UNIT FAIL pad: %s\n", what); fails++; } } while (0)

static c1_options defaults(void)
{
    c1_options o;
    memset(&o, 0, sizeof(o));
    o.stick = 1;
    o.bind[C1_ACT_JUMP] = C1_BTN_CROSS; o.bind[C1_ACT_SPIN] = C1_BTN_SQUARE;
    o.bind[C1_ACT_SPIN2] = C1_BTN_CIRCLE; o.bind[C1_ACT_HUD] = C1_BTN_TRIANGLE;
    o.bind[C1_ACT_PAUSE] = C1_BTN_START;
    o.stick_dz = 3; o.stick_sens = 5; o.vibration = 1;
    return o;
}

int main(void)
{
    c1_options o = defaults();
    unsigned all[] = { PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE, PAD_START, PAD_SELECT,
                       PAD_L1, PAD_R1, PAD_L2, PAD_R2, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT };
    int i, same = 1;

    C1_ApplyOptions(&o);
    for (i = 0; i < (int)(sizeof(all) / sizeof(all[0])); i++) {
        s_buttons = all[i];
        if (C1_PadReadGame() != all[i]) same = 0;
    }
    s_buttons = 0;
    CHECK(same, "the defaults: every button as the PSX's");
    CHECK(s_dz == 24, "deadzone 3: 24 of 128");

    o.bind[C1_ACT_JUMP] = C1_BTN_CIRCLE; o.bind[C1_ACT_SPIN2] = C1_BTN_CROSS;
    C1_ApplyOptions(&o);
    s_buttons = PAD_CIRCLE; CHECK(C1_PadReadGame() == PAD_CROSS, "jump on circle: circle is the game's cross");
    s_buttons = PAD_CROSS;  CHECK(C1_PadReadGame() == PAD_CIRCLE, "and cross its circle (a spin)");
    CHECK(C1_PadRead() == PAD_CROSS, "the menus keep the buttons");

    o = defaults();
    o.bind[C1_ACT_JUMP] = C1_BTN_R1; o.bind[C1_ACT_SPIN2] = C1_BTN_NONE; o.bind[C1_ACT_PAUSE] = C1_BTN_L2;
    C1_ApplyOptions(&o);
    s_buttons = PAD_R1;     CHECK(C1_PadReadGame() == PAD_CROSS, "jump on R1");
    s_buttons = PAD_CROSS;  CHECK(C1_PadReadGame() == 0, "cross free: nothing");
    s_buttons = PAD_CIRCLE; CHECK(C1_PadReadGame() == 0, "2nd spin none: circle nothing");
    s_buttons = PAD_L2;     CHECK(C1_PadReadGame() == PAD_START, "pause on L2");
    s_buttons = PAD_START;  CHECK(C1_PadReadGame() == 0, "start free: nothing");
    s_buttons = PAD_L1;     CHECK(C1_PadReadGame() == PAD_L1, "a shoulder nobody took: as it is");
    s_buttons = PAD_R1 | PAD_SQUARE | PAD_UP;
    CHECK(C1_PadReadGame() == (PAD_CROSS | PAD_SQUARE | PAD_UP), "several at once");
    s_buttons = 0;

    o = defaults(); C1_ApplyOptions(&o);
    s_lx = 70;  CHECK(C1_PadReadGame() == PAD_RIGHT, "stick right past 65 (sensitivity 5)");
    s_lx = 60;  CHECK(C1_PadReadGame() == 0, "stick right short of it: nothing");
    s_lx = 0; s_ly = -100; CHECK(C1_PadReadGame() == PAD_UP, "stick up");
    o.stick_inv_x = 1; o.stick_inv_y = 1; C1_ApplyOptions(&o);
    CHECK(C1_PadReadGame() == PAD_DOWN, "Y inverted: up is down");
    s_ly = 0; s_lx = -100; CHECK(C1_PadReadGame() == PAD_RIGHT, "X inverted: left is right");
    CHECK(C1_PadRead() == PAD_LEFT, "the menus: not inverted");
    o = defaults(); o.stick_sens = 10; C1_ApplyOptions(&o);
    s_lx = 15; CHECK(C1_PadReadGame() == PAD_RIGHT, "sensitivity 10: a small push (15) moves");
    o.stick_sens = 1; C1_ApplyOptions(&o);
    s_lx = 105; CHECK(C1_PadReadGame() == 0, "sensitivity 1: 105 not yet");
    s_lx = 115; CHECK(C1_PadReadGame() == PAD_RIGHT, "sensitivity 1: 115 moves");
    o = defaults(); o.stick = 0; C1_ApplyOptions(&o);
    CHECK(C1_PadReadGame() == 0, "stick off: the game gets nothing from it");
    CHECK(C1_PadRead() == PAD_RIGHT, "stick off: the menus still use it");
    o.stick_dz = 10; C1_ApplyOptions(&o); CHECK(s_dz == 80, "deadzone 10: 80");
    s_lx = 0;

    o = defaults(); C1_ApplyOptions(&o);
    s_now = 1000000;
    C1_Rumble(0, 230, 350);
    CHECK(s_big == 230 && s_small == 0, "vibration on: the motor runs");
    s_now += 300000; rumble_frame(); CHECK(s_big == 230, "300 ms: still");
    s_now += 100000; rumble_frame(); CHECK(s_big == 0 && s_small == 0, "past 350 ms: stopped");
    o.vibration = 0; C1_ApplyOptions(&o);
    C1_Rumble(1, 255, 500);
    CHECK(s_big == 0 && s_small == 0, "vibration off: nothing");
    o.vibration = 1; C1_ApplyOptions(&o);
    C1_Rumble(0, 200, 1000);
    o.vibration = 0; C1_ApplyOptions(&o);
    CHECK(s_big == 0, "turned off while running: stops at once");

    printf("UNIT pad %s (%d failed)\n", fails ? "FAILED" : "PASSED", fails);
    return fails != 0;
}
