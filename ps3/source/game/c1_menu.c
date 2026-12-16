/* c1_menu.c -- CellBandicoot's own menus: Options and the 15 save slots.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * The decompilation has no memory card (CardControl is a stub), so saving did
 * nothing. In its place:
 *
 *   - the title's LOAD GAME (title_state 14 with mode 4) still fades to the
 *     game's load/password screen, and over it this file's list of 15 slots;
 *     a slot goes to the island map with its progress;
 *   - the title's OPTIONS (title_state 6) goes to that same screen with this
 *     file's Options: Display/Performance, Audio, Controls;
 *   - in a level or on the map, R1 while paused opens Options, with
 *     "Save game" (the progress: levels, gems, keys, lives) into a slot.
 *
 * The menus are modal: while one is open the game's frame stays as it was
 * (drawn again each frame, dimmed); the game itself does not run. The game's
 * own texts on that screen are hidden while it serves as a backdrop.
 *
 * Slots: USRDIR/saves/slotNN.sav (big-endian words). Options:
 * USRDIR/options.cfg (name=value lines).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>

#include "common.h"
#include "ns.h"
#include "title.h"
#include "level.h"
#include "globals.h"
#include "pc/gfx/tex.h"
#include "pc/pad.h"

#include "ps3_game.h"
#include "ps3_draw.h"

extern title_struct *title;
extern int paused;
extern ns_struct ns;

void C1P_DrawOT(void);
void C1P_DrawFrozen(void);
void C1P_DrawRect(int x, int y, int w, int h, int r, int g, int b);
void C1P_DrawShade(int x, int y, int w, int h, int r, int g, int b, int a);
void C1P_DrawTextScaled(float x, float y, const char *str, float px, float py, int r, int g, int b);
void C1P_DrawText(int x, int y, const char *str, int r, int g, int b);
void C1P_DrawGlyph(float x0, float y0, float x1, float y1, int texid, const fvec *uv, int r, int g, int b);
int C1_FontGlyph(void *font, int c, texinfo *info, int *width);

/* gool.c: the game's text objects are not drawn while this is set */
int c1_menu_hide_text = 0;

/* pad bits (C1_PadRead, the PS3's in the PSX order) */
#define B_LEFT   0x8000
#define B_DOWN   0x4000
#define B_RIGHT  0x2000
#define B_UP     0x1000
#define B_START  0x0800
#define B_SELECT 0x0100
#define B_SQUARE 0x0080
#define B_CROSS  0x0040
#define B_CIRCLE 0x0020
#define B_TRI    0x0010
#define B_R1     0x0008

/* ------------------------------------------------------------------ */
/* options                                                             */

/* 16:9 narrower view 7 (patch 36): the level's sides past it the original
 * never modelled (the camera did not see them); 0 the whole 16:9 for whoever
 * wants it */
#define C1_WIDE_FOV_DEFAULT 7
static c1_options s_opt = { 10, 10, 0, 0, 0, 0, 1, 0, 0, C1_RES_720, 0, C1_WIDE_FOV_DEFAULT, 0,
    { C1_BTN_CROSS, C1_BTN_SQUARE, C1_BTN_CIRCLE, C1_BTN_TRIANGLE, C1_BTN_START }, 0, 0, 3, 5, 1 };
static int s_inited = 0;
static int s_fov7 = 0;               /* options.cfg already has patch 36's default */
static int s_binds = 0;              /* options.cfg has patch 41's buttons */

/* Controls: Restore defaults */
static void controls_defaults(void)
{
    s_opt.stick = 1;
    s_opt.bind[C1_ACT_JUMP] = C1_BTN_CROSS;     s_opt.bind[C1_ACT_SPIN] = C1_BTN_SQUARE;
    s_opt.bind[C1_ACT_SPIN2] = C1_BTN_CIRCLE;   s_opt.bind[C1_ACT_HUD] = C1_BTN_TRIANGLE;
    s_opt.bind[C1_ACT_PAUSE] = C1_BTN_START;
    s_opt.stick_inv_x = s_opt.stick_inv_y = 0;
    s_opt.stick_dz = 3;
    s_opt.stick_sens = 5;
    s_opt.vibration = 1;
}

static const struct { const char *name; int *v; } s_cfg[] = {
    { "music", &s_opt.music },       { "sfx", &s_opt.sfx },
    { "mono", &s_opt.mono_sound },   { "filter", &s_opt.filter },
    { "wide", &s_opt.wide },         { "show_fps", &s_opt.show_fps },
    { "stick", &s_opt.stick },       { "jump_circle", &s_opt.jump_circle },
    { "fps60", &s_opt.fps60 },       { "resolution", &s_opt.res },
    { "overscan", &s_opt.overscan }, { "wide_fov", &s_opt.wide_fov },
    { "psx_renderer", &s_opt.psx_renderer }, { "fov7", &s_fov7 },
    { "bind_jump", &s_opt.bind[C1_ACT_JUMP] },   { "bind_spin", &s_opt.bind[C1_ACT_SPIN] },
    { "bind_spin2", &s_opt.bind[C1_ACT_SPIN2] }, { "bind_hud", &s_opt.bind[C1_ACT_HUD] },
    { "bind_pause", &s_opt.bind[C1_ACT_PAUSE] }, { "binds", &s_binds },
    { "stick_invert_x", &s_opt.stick_inv_x },    { "stick_invert_y", &s_opt.stick_inv_y },
    { "stick_deadzone", &s_opt.stick_dz },       { "stick_sensitivity", &s_opt.stick_sens },
    { "vibration", &s_opt.vibration },
    { "qol_gem_deaths", &c1_qol.gem_deaths },    { "qol_boxes_stay", &c1_qol.boxes_stay },
    { "qol_shadow_ring", &c1_qol.shadow_iat },   { "qol_buffer_jump", &c1_qol.buffer_jump },
    { "qol_coyote", &c1_qol.coyote },            { "qol_box_counter", &c1_qol.box_counter },
    { "qol_ring_colour", &c1_qol.ring_colour },
};
#define NCFG (int)(sizeof(s_cfg) / sizeof(s_cfg[0]))

static void cfg_path(char *buf, size_t n)
{
    snprintf(buf, n, "%s/../options.cfg", C1_SaveDir());
}

static void options_load(void)
{
    char path[256], line[128];
    FILE *f;
    int i, v;

    cfg_path(path, sizeof(path));
    f = fopen(path, "r");
    if (!f) { s_fov7 = 1; s_binds = 1; return; }   /* the defaults already */
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        v = atoi(eq + 1);
        for (i = 0; i < NCFG; i++)
            if (!strcmp(line, s_cfg[i].name)) *s_cfg[i].v = v;
    }
    fclose(f);
    if (s_opt.music < 0 || s_opt.music > 10) s_opt.music = 10;
    if (s_opt.sfx < 0 || s_opt.sfx > 10) s_opt.sfx = 10;
    if (s_opt.res < C1_RES_240 || s_opt.res > C1_RES_720) s_opt.res = C1_RES_720;
    if (s_opt.overscan < 0 || s_opt.overscan > 10) s_opt.overscan = 0;
    if (s_opt.wide_fov < 0 || s_opt.wide_fov > 10) s_opt.wide_fov = C1_WIDE_FOV_DEFAULT;
    /* an options.cfg from before patch 36: the new default once (written
       with the next save); then it is the player's */
    if (!s_fov7) { s_opt.wide_fov = C1_WIDE_FOV_DEFAULT; s_fov7 = 1; }
    s_opt.fps60 = s_opt.fps60 != 0;
    s_opt.psx_renderer = s_opt.psx_renderer != 0;
    s_opt.wide = s_opt.wide != 0;
    /* patch 41: the buttons. An older options.cfg: its jump button (cross
       or circle) into them once */
    if (!s_binds) {
        if (s_opt.jump_circle) {
            s_opt.bind[C1_ACT_JUMP] = C1_BTN_CIRCLE;
            s_opt.bind[C1_ACT_SPIN2] = C1_BTN_CROSS;
        }
        s_binds = 1;
    }
    s_opt.jump_circle = 0;
    { int i, j, bad = 0;
      for (i = 0; i < C1_ACT_COUNT; i++) {
          int lo = i == C1_ACT_SPIN2 ? C1_BTN_NONE : C1_BTN_CROSS;
          if (s_opt.bind[i] < lo || s_opt.bind[i] >= C1_BTN_COUNT) bad = 1;
          for (j = 0; j < i; j++) if (s_opt.bind[i] && s_opt.bind[i] == s_opt.bind[j]) bad = 1;
      }
      if (bad) controls_defaults(); }
    s_opt.stick = s_opt.stick != 0;
    s_opt.stick_inv_x = s_opt.stick_inv_x != 0;
    s_opt.stick_inv_y = s_opt.stick_inv_y != 0;
    if (s_opt.stick_dz < 0 || s_opt.stick_dz > 10) s_opt.stick_dz = 3;
    if (s_opt.stick_sens < 1 || s_opt.stick_sens > 10) s_opt.stick_sens = 5;
    s_opt.vibration = s_opt.vibration != 0;
    c1_qol.gem_deaths = c1_qol.gem_deaths != 0;   c1_qol.boxes_stay = c1_qol.boxes_stay != 0;
    c1_qol.shadow_iat = c1_qol.shadow_iat != 0;   c1_qol.buffer_jump = c1_qol.buffer_jump != 0;
    c1_qol.coyote = c1_qol.coyote != 0;           c1_qol.box_counter = c1_qol.box_counter != 0;
    if (c1_qol.ring_colour < 0 || c1_qol.ring_colour > 8) c1_qol.ring_colour = 0;
}

int C1_MenuFps60(void) { return s_opt.fps60; }
int C1_MenuWide(void) { return s_opt.wide; }
int C1_MenuWideFov(void) { return s_opt.wide_fov; }
int C1_MenuGpu(void) { return !s_opt.psx_renderer; }
/* L3 with logs.txt (main.c): to compare the two; kept as the Options' until
   they are saved */
int C1_MenuToggleRenderer(void) { s_opt.psx_renderer = !s_opt.psx_renderer; return C1_MenuGpu(); }

static void options_save(void)
{
    char path[256];
    FILE *f;
    int i;

    cfg_path(path, sizeof(path));
    f = fopen(path, "w");
    if (!f) return;
    for (i = 0; i < NCFG; i++) fprintf(f, "%s=%d\n", s_cfg[i].name, *s_cfg[i].v);
    fclose(f);
}

void C1_MenuInit(void)
{
    options_load();
    C1_ApplyOptions(&s_opt);
    s_inited = 1;
}

/* ------------------------------------------------------------------ */
/* save slots                                                          */

#define SLOTS 15
#define SAVE_MAGIC 0x43315356u      /* "C1SV" */
#define SAVE_VERSION 1

typedef struct {
    uint32_t magic, version, time;
    uint32_t sv_levels_unlocked, sv_level_count, sv_saved_level_count;
    uint32_t sv_item_pool1, sv_item_pool2, sv_saved_item_pool1, sv_saved_item_pool2;
    uint32_t sv_gem_count, sv_key_count, sv_percent_complete;
    uint32_t sv_life_count, sv_init_life_count, sv_cur_map_level;
    uint32_t sv_map_level_links, sv_map_key_links;
} save_t;
#define SAVE_WORDS (int)(sizeof(save_t) / 4)

typedef struct { int used; save_t s; } slot_t;
static slot_t s_slots[SLOTS];

static void slot_path(int i, char *buf, size_t n)
{
    snprintf(buf, n, "%s/slot%02d.sav", C1_SaveDir(), i + 1);
}

static void slots_scan(void)
{
    char path[256];
    unsigned char b[sizeof(save_t)];
    uint32_t *w;
    FILE *f;
    int i, k;

    for (i = 0; i < SLOTS; i++) {
        s_slots[i].used = 0;
        slot_path(i, path, sizeof(path));
        f = fopen(path, "rb");
        if (!f) continue;
        if (fread(b, 1, sizeof(b), f) == sizeof(b)) {
            w = (uint32_t *)&s_slots[i].s;
            for (k = 0; k < SAVE_WORDS; k++)
                w[k] = ((uint32_t)b[k*4] << 24) | ((uint32_t)b[k*4+1] << 16) | ((uint32_t)b[k*4+2] << 8) | b[k*4+3];
            s_slots[i].used = s_slots[i].s.magic == SAVE_MAGIC && s_slots[i].s.version == SAVE_VERSION;
        }
        fclose(f);
    }
    { int n = 0; for (i = 0; i < SLOTS; i++) n += s_slots[i].used; C1_Log("[menu] %s: %d of %d slots used", C1_SaveDir(), n, SLOTS); }
}

/* the gems and keys as the game's SAVE POINT counts them (hosttest, each
 * bit alone: GLOBTEST): item_pool1 24 gems, item_pool2 2 gems and the 2
 * keys. gem_count and key_count are the SAVE POINT's: in a level (Save
 * game in the pause menu) they were 0 or old (GitHub issue 2) */
#define GEMS_POOL1 0x2fbdf7beu
#define GEMS_POOL2 0x00040100u
#define KEYS_POOL2 0x00100400u
static int bits(uint32_t v) { int n = 0; while (v) { v &= v - 1; n++; } return n; }
static int pool_gems(void) { return bits(item_pool1 & GEMS_POOL1) + bits(item_pool2 & GEMS_POOL2); }
static int pool_keys(void) { return bits(item_pool2 & KEYS_POOL2); }

static int slot_write(int i)
{
    char path[256];
    unsigned char b[sizeof(save_t)];
    save_t s;
    uint32_t *w = (uint32_t *)&s;
    FILE *f;
    int k;

    memset(&s, 0, sizeof(s));
    s.magic = SAVE_MAGIC;           s.version = SAVE_VERSION;
    s.time = (uint32_t)C1_LocalTime();
    s.sv_levels_unlocked = levels_unlocked;   s.sv_level_count = level_count;
    /* the game over's way back (saved_*) as a SAVE POINT leaves it: the
       progress as it is now (saved in a level, a game over after loading
       took back the gems since the last SAVE POINT) */
    s.sv_saved_level_count = level_count > saved_level_count && level_count < 64 ? level_count : saved_level_count;
    s.sv_item_pool1 = item_pool1;             s.sv_item_pool2 = item_pool2;
    s.sv_saved_item_pool1 = saved_item_pool1 | item_pool1;
    s.sv_saved_item_pool2 = saved_item_pool2 | item_pool2;
    s.sv_gem_count = (uint32_t)pool_gems();   s.sv_key_count = (uint32_t)pool_keys();
    s.sv_percent_complete = percent_complete;
    s.sv_life_count = life_count;             s.sv_init_life_count = init_life_count;
    s.sv_cur_map_level = cur_map_level;
    s.sv_map_level_links = map_level_links;   s.sv_map_key_links = map_key_links;
    for (k = 0; k < SAVE_WORDS; k++) {
        b[k*4] = (unsigned char)(w[k] >> 24); b[k*4+1] = (unsigned char)(w[k] >> 16);
        b[k*4+2] = (unsigned char)(w[k] >> 8); b[k*4+3] = (unsigned char)w[k];
    }
    mkdir(C1_SaveDir(), 0777);
    slot_path(i, path, sizeof(path));
    f = fopen(path, "wb");
    if (!f) { C1_Log("[menu] *** cannot write %s ***", path); return -1; }
    k = fwrite(b, 1, sizeof(b), f) == sizeof(b);
    C1_Log("[menu] slot %02d saved: %s (%s)", i + 1, k ? "ok" : "short write", path);
    fclose(f);
    slots_scan();
    return k ? 0 : -1;
}

/* the progress of a slot, then the island map (as a password does) */
static void slot_apply(int i)
{
    save_t *s = &s_slots[i].s;

    LevelResetGlobals(1);
    levels_unlocked = s->sv_levels_unlocked;    level_count = s->sv_level_count;
    saved_level_count = s->sv_saved_level_count;
    item_pool1 = s->sv_item_pool1;              item_pool2 = s->sv_item_pool2;
    saved_item_pool1 = s->sv_saved_item_pool1;  saved_item_pool2 = s->sv_saved_item_pool2;
    gem_count = pool_gems();                    key_count = pool_keys();
    percent_complete = s->sv_percent_complete;
    life_count = s->sv_life_count;              init_life_count = s->sv_init_life_count;
    cur_map_level = s->sv_cur_map_level;
    map_level_links = s->sv_map_level_links;    map_key_links = s->sv_map_key_links;
    C1_UnlockLevels();                          /* unlocked.txt */
}

/* seconds since 1970 (local) to "YYYY-MM-DD HH:MM" */
static void fmt_time(uint32_t t, char *buf, size_t n)
{
    long days = (long)(t / 86400), y, m, d, doe, yoe, doy, mp, era;
    unsigned sec = t % 86400;

    days += 719468;
    era = days / 146097;
    doe = days - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(buf, n, "%04ld-%02ld-%02ld %02u:%02u", y, m, d, sec / 3600, (sec / 60) % 60);
}

/* ------------------------------------------------------------------ */
/* drawing                                                             */

#define FONT_PX 1.0f        /* our 8x16 font (no game font yet): 8 x 12 per letter */
#define FONT_PY 0.75f
#define LINE_H  14
#define GLYPH_H 11.0f       /* the game's font: letters 11 frame pixels high */

/* The game's own fonts, as its text objects draw them (gool.c): the one with
 * the narrowest letters, from the screen the menu is over. Its data belongs
 * to that screen, so a new screen starts over. */
static void *s_font = NULL;
static int s_font_w = 0, s_font_key = -1;

static int screen_key(void)
{
    return (int)ns.ldat->lid * 64 + (title ? title->state : 0);
}

void C1_MenuSeeFont(void *font)
{
    texinfo info;
    int w, key = screen_key();

    if (key != s_font_key) { s_font = NULL; s_font_w = 0; s_font_key = key; }
#ifdef C1_HOSTTEST
    if (getenv("FONTDBG")) { static void *seen[16]; int k, c, ww; texinfo ti;
        for (k = 0; k < 16 && seen[k] && seen[k] != font; k++) ;
        if (k < 16 && !seen[k]) { seen[k] = font; printf("FONT %p n %d:", font, ((unsigned char*)font)[2]);
            for (c = 0x20; c < 0x20 + 63; c++) if (C1_FontGlyph(font, c, &ti, &ww)) printf(" %c%d", c, ww); printf("\n"); } }
#endif
    if (((unsigned char *)font)[2] < 'Z' - 0x20 + 1) return;    /* no letters: a counter's digits */
    if (!C1_FontGlyph(font, 'A', &info, &w) || w <= 0) return;
    if (!s_font || w < s_font_w) { s_font = font; s_font_w = w; }
}

static int game_font(void)
{
    if (s_font_key != screen_key()) s_font = NULL;
    return s_font != NULL;
}

/* the width of a line, in frame pixels */
static float text_width(const char *s)
{
    float x = 0;
    if (!game_font()) return (float)strlen(s) * 8.0f * FONT_PX;
    for (; *s; s++) {
        texinfo info;
        int w, c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s;
        C1_FontGlyph(s_font, c, &info, &w);
        x += w > 0 ? GLYPH_H * w / (float)s_font_w : GLYPH_H * 0.6f;
    }
    return x;
}

enum { ST_TITLE, ST_SEL, ST_NORM, ST_DIM, ST_HINT, ST_WARN };
/* the game's font: its letters are white, the vertex colour tints them
 * (128 = as they are): the title screens' gold and orange; ours: the
 * colours themselves */
static const unsigned char k_game_col[][3] = { {128,108,24}, {128,128,72}, {128,72,12}, {72,44,14}, {104,92,70}, {128,40,24} };
static const unsigned char k_own_col[][3]  = { {255,200,40}, {255,230,80}, {220,200,170}, {220,200,120}, {170,150,120}, {255,120,80} };

/* the first frame of each menu screen: what it draws, in the log (with
 * logs.txt), to compare with the screen */
static int s_diag = 0;

static void text(int x, int y, const char *s, int st)
{
    float cx = (float)x;
    int r = k_game_col[st][0], g = k_game_col[st][1], b = k_game_col[st][2];
    const char *s0 = s;
    int n_drawn = 0, n_chars = 0, last_tex = -1;

    if (!game_font()) {
        C1P_DrawTextScaled((float)x, (float)y, s, FONT_PX, FONT_PY, k_own_col[st][0], k_own_col[st][1], k_own_col[st][2]);
        return;
    }
    for (; *s; s++) {
        texinfo info;
        fvec uv[4];
        int w, texid, c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s;
        float adv;
        int has = C1_FontGlyph(s_font, c, &info, &w);
        adv = w > 0 ? GLYPH_H * w / (float)s_font_w : GLYPH_H * 0.6f;
        n_chars++;
        if (has) {
            texid = TextureLoad(&info, &uv);
            last_tex = texid;
            if (texid > 0) {
                C1P_DrawGlyph(cx, (float)y, cx + GLYPH_H, (float)y + GLYPH_H, texid, uv, r, g, b);
                n_drawn++;
            }
        }
        cx += adv;
    }
    if (s_diag)
        C1_Log("[menu] text \"%s\" at %d,%d to %d: %d of %d letters drawn, texid %d, colour %d,%d,%d",
               s0, x, y, (int)cx, n_drawn, n_chars, last_tex, r, g, b);
}

static void text_center(int y, const char *s, int st)
{
    text(256 - (int)(text_width(s) / 2), y, s, st);
}

/* the panel over the screen: a light dark box, the screen's background
 * (the load screen's blue stone) seen through it */
static void panel(void)
{
    C1P_DrawShade(40, 22, 432, 196, 8, 6, 20, 110);
}

/* set by C1_MenuUnderlay: this frame has the panel already */
static int s_underlay_drawn = 0;

/* the frozen game frame (its images too: the title's backgrounds), dimmed,
 * with the panel. The first frame is the game's own, drawn already. */
static void backdrop(int first)
{
    if (!first) C1P_DrawFrozen();
    if (!(first && s_underlay_drawn)) panel();
}

static void bars_and_show(void)
{
    C1P_DrawRect(0, 0, 512, 12, 0, 0, 0);
    C1P_DrawRect(0, 228, 512, 12, 0, 0, 0);
    TexturesUpdate();               /* letters not used before (digits): GLUpdate does it, not run now */
    PS3_Rsx_EndFrame();
    s_diag = 0;
}

/* ------------------------------------------------------------------ */
/* the modal loop                                                      */

typedef struct {
    const char *label;
    int *value;          /* NULL: an action */
    int min, max;
    const char *const *names;   /* NULL: a 0..max bar */
    int action;
    const char *help;    /* two lines (a \n between) under the list, the cursor on it */
} item_t;

enum { ACT_NONE, ACT_BACK, ACT_DISPLAY, ACT_AUDIO, ACT_CONTROLS, ACT_SAVE, ACT_LOAD,
       ACT_QOL, ACT_REBIND, ACT_STICK, ACT_RESTORE };

static const char *const k_offon[] = { "Off", "On" };
static const char *const k_ring[] = { "Dark", "White", "Yellow", "Orange", "Red", "Green", "Cyan", "Blue", "Purple" };
static const char *const k_aspect[] = { "4:3", "16:9" };
static const char *const k_fps[] = { "30", "60" };
static const char *const k_renderer[] = { "GPU", "PSX (CPU)" };
static const char *const k_res[] = { "240p", "480p", "720p" };
static const char *const k_overscan[] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10" };
static const char *const k_sound[] = { "Stereo", "Mono" };
static const char *const k_btn[C1_BTN_COUNT] = { "None", "Cross", "Circle", "Square", "Triangle",
                                                 "L1", "R1", "L2", "R2", "Start" };
static const unsigned k_btn_bit[C1_BTN_COUNT] = { 0, 0x0040, 0x0020, 0x0080, 0x0010,
                                                  0x0004, 0x0008, 0x0001, 0x0002, 0x0800 };
static const char *const k_act_name[C1_ACT_COUNT] = { "JUMP", "SPIN", "SPIN", "SHOW HUD", "PAUSE" };
static int s_val_x = 300;          /* the values' column (QoL: its long names) */
static int s_no_help = 0;          /* a warning in the help's place */

static unsigned s_prev;           /* buttons last frame */
static int s_quit;

/* one frame of a modal menu: pad edges (and the console's housekeeping) */
/* patch 57: a direction held repeats (after 300 ms, every 80 ms), as the
   XMB's lists; the menus' frames timed for the log (logs.txt) */
static unsigned long long s_rep_t0, s_mf_t, s_mf_sum, s_mf_max;
static unsigned s_mf_n;

static void menu_timing_log(const char *what)
{
    if (s_mf_n) C1_Log("[menu] %s: %u frames, %.1f ms a frame (slowest %.1f)", what, s_mf_n,
                       (double)s_mf_sum / s_mf_n / 1000.0, (double)s_mf_max / 1000.0);
    s_mf_n = 0; s_mf_sum = s_mf_max = 0; s_mf_t = 0;
}

static unsigned menu_frame(void)
{
    unsigned b, edge, dirs;
    unsigned long long now;

    if (C1_FrameHook(0, 0)) s_quit = 1;
    now = C1_TimeUs();
    if (s_mf_t) {
        unsigned long long d = now - s_mf_t;
        s_mf_n++; s_mf_sum += d; if (d > s_mf_max) s_mf_max = d;
    }
    s_mf_t = now;
    b = C1_PadRead();
    edge = b & ~s_prev;
    dirs = b & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
    if (edge & dirs) s_rep_t0 = now + 300000;          /* the first repeat */
    else if (dirs && dirs == (s_prev & dirs) && now >= s_rep_t0) {
        edge |= dirs;
        s_rep_t0 = now + 80000;
    }
    s_prev = b;
    return edge;
}

static int s_last_cur = 0;        /* where the cursor was as a menu closed */

static void draw_items(const char *title_text, const item_t *items, int n, int cur)
{
    int i, y;
    char line[96];

    text_center(30, title_text, ST_TITLE);
    for (i = 0, y = 56; i < n; i++, y += LINE_H) {
        int sel = i == cur;
        line[0] = 0;
        if (items[i].value) {
            if (items[i].names)
                snprintf(line, sizeof(line), "%s", items[i].names[*items[i].value]);
            else
                snprintf(line, sizeof(line), "%d / 10", *items[i].value);
        }
        if (sel) text(60, y, ">", ST_SEL);
        text(72, y, items[i].label, sel ? ST_SEL : ST_NORM);
        if (line[0]) text(s_val_x, y, line, sel ? ST_SEL : ST_NORM);
    }
    if (items[cur].help && !s_no_help) {
        char l1[64];
        const char *nl = strchr(items[cur].help, '\n');
        if (nl) {
            snprintf(l1, sizeof(l1), "%.*s", (int)(nl - items[cur].help), items[cur].help);
            text_center(180, l1, ST_HINT);
            text_center(190, nl + 1, ST_HINT);
        }
        else text_center(185, items[cur].help, ST_HINT);
    }
    text_center(204, "X CHOOSE  O BACK  LEFT/RIGHT CHANGE", ST_HINT);
}

/* the Rebind screen: each button for one action. Taking one in use swaps
   it with that action (the second spin may have none: then the other
   action takes the next free one) */
static int s_bind_msg;
static char s_bind_msg_text[48];

static int is_bind(const int *v) { return v >= s_opt.bind && v < s_opt.bind + C1_ACT_COUNT; }

static int bind_set(int a, int b)
{
    int j, old = s_opt.bind[a];
    if (b == old) return 1;
    if (b == C1_BTN_NONE && a != C1_ACT_SPIN2) return 0;
    for (j = 0; j < C1_ACT_COUNT; j++)
        if (j != a && b != C1_BTN_NONE && s_opt.bind[j] == b) {
            if (old == C1_BTN_NONE && j != C1_ACT_SPIN2) return 0;   /* it would be left without */
            s_opt.bind[j] = old;
        }
    s_opt.bind[a] = b;
    return 1;
}

static void bind_cycle(int a, int dir)
{
    int b = s_opt.bind[a], k;
    for (k = 0; k < C1_BTN_COUNT; k++) {
        b = (b + dir + C1_BTN_COUNT) % C1_BTN_COUNT;
        if (bind_set(a, b)) return;
    }
}

static void draw_items(const char *title_text, const item_t *items, int n, int cur);

/* X on an action: the next button pressed (5 seconds, then nothing) */
static void bind_capture(const char *title_text, const item_t *items, int n, int cur, int a, int *first)
{
    int t, b;
    unsigned e;
    char line[48];

    snprintf(line, sizeof(line), "PRESS THE BUTTON FOR %s", k_act_name[a]);
    for (t = 0; t < 300 && !s_quit; t++) {
        backdrop(*first);
        *first = 0;
        draw_items(title_text, items, n, cur);
        C1P_DrawShade(90, 172, 332, 28, 0, 0, 0, 200);
        text_center(176, line, ST_SEL);
        text_center(188, "(WAIT TO CANCEL)", ST_HINT);
        bars_and_show();
        e = menu_frame();
        for (b = C1_BTN_CROSS; b < C1_BTN_COUNT; b++)
            if (e & k_btn_bit[b]) {
                if (!bind_set(a, b)) {
                    snprintf(s_bind_msg_text, sizeof(s_bind_msg_text), "%s IS IN USE", k_btn[b]);
                    s_bind_msg = 90;
                }
                return;
            }
    }
}

static int run_items(const char *title_text, item_t *items, int n, int *first)
{
    int cur = 0;

    s_diag = 1;
    C1_Log("[menu] %s", title_text);
    for (;;) {
        unsigned e;
        backdrop(*first);
        *first = 0;
        /* the original was made for a 4:3 picture under 240 lines: past
           it whole parts of the levels were never modelled */
        s_no_help = items[cur].value == &s_opt.wide_fov && s_opt.wide_fov < C1_WIDE_FOV_DEFAULT;
        draw_items(title_text, items, n, cur);
        if (s_no_help) {
            text_center(180, "BELOW 7 THE SIDES SHOW HOLES:", ST_WARN);
            text_center(190, "THE LEVELS WERE NEVER MODELLED THERE", ST_WARN);
        }
        s_no_help = 0;
        if (s_bind_msg > 0) { text_center(166, s_bind_msg_text, ST_WARN); s_bind_msg--; }
        bars_and_show();
        s_last_cur = cur;

        e = menu_frame();
        if (s_quit) return ACT_BACK;
        if (e & B_UP)   cur = (cur + n - 1) % n;
        if (e & B_DOWN) cur = (cur + 1) % n;
        if (is_bind(items[cur].value) && (e & (B_LEFT | B_RIGHT | B_CROSS))) {
            int a = (int)(items[cur].value - s_opt.bind);
            if (e & B_CROSS) bind_capture(title_text, items, n, cur, a, first);
            else bind_cycle(a, (e & B_LEFT) ? -1 : 1);
            C1_ApplyOptions(&s_opt);
        }
        else if (items[cur].value && (e & (B_LEFT | B_RIGHT | B_CROSS))) {
            int v = *items[cur].value + ((e & B_LEFT) ? -1 : 1);
            if (v > items[cur].max) v = (e & B_CROSS) ? items[cur].min : items[cur].max;
            if (v < items[cur].min) v = items[cur].min;
            *items[cur].value = v;
            C1_ApplyOptions(&s_opt);
        }
        else if (!items[cur].value && (e & (B_CROSS | B_START)))
            return items[cur].action;
        if (e & (B_CIRCLE | B_TRI)) return ACT_BACK;
    }
}

static void draw_slots(int saving, int cur, int confirm)
{
    int i, y;
    char line[96], when[32];

    text_center(26, saving ? "SAVE GAME" : "LOAD GAME", ST_TITLE);
    for (i = 0, y = 40; i < SLOTS; i++, y += 11) {
        char num[8];
        int sel = i == cur;
        int st = sel ? ST_SEL : (s_slots[i].used ? ST_NORM : ST_DIM);
        snprintf(num, sizeof(num), "%02d", i + 1);
        if (sel) text(52, y, ">", ST_SEL);
        text(64, y, num, st);
        if (s_slots[i].used) {
            fmt_time(s_slots[i].s.time, when, sizeof(when));
            snprintf(line, sizeof(line), "%u%%", (unsigned)s_slots[i].s.sv_percent_complete);
            text(96, y, line, st);
            snprintf(line, sizeof(line), "GEMS %u  KEYS %u", (unsigned)s_slots[i].s.sv_gem_count, (unsigned)s_slots[i].s.sv_key_count);
            text(150, y, line, st);
            text(300, y, when, st);
        }
        else
            text(96, y, "EMPTY", st);
    }
    if (confirm >= 0)
        text_center(210, "OVERWRITE THIS SLOT?  X YES  O NO", ST_WARN);
    else
        text_center(210, saving ? "X SAVE HERE  O BACK" : "X LOAD  O BACK", ST_HINT);
}

/* the 15 slots: saving (1) or loading (0); the slot chosen, or -1 */
static int run_slots(int saving, int *first)
{
    int cur = 0, confirm = -1;

    slots_scan();
    s_diag = 1;
    C1_Log("[menu] %s", saving ? "SAVE GAME" : "LOAD GAME");
    for (;;) {
        unsigned e;
        backdrop(*first);
        *first = 0;
        draw_slots(saving, cur, confirm);
        bars_and_show();
        s_last_cur = cur;

        e = menu_frame();
        if (s_quit) return -1;
        if (confirm >= 0) {
            if (e & B_CROSS) return confirm;
            if (e & (B_CIRCLE | B_TRI)) confirm = -1;
            continue;
        }
        if (e & B_UP)   cur = (cur + SLOTS - 1) % SLOTS;
        if (e & B_DOWN) cur = (cur + 1) % SLOTS;
        if (e & (B_CROSS | B_START)) {
            if (saving) {
                if (s_slots[cur].used) confirm = cur;
                else return cur;
            }
            else if (s_slots[cur].used) return cur;
        }
        if (e & (B_CIRCLE | B_TRI)) return -1;
    }
}

static void message(const char *msg, int *first)
{
    int t;
    for (t = 0; t < 45 && !s_quit; t++) {
        backdrop(*first);
        *first = 0;
        text_center(110, msg, ST_SEL);
        bars_and_show();
        menu_frame();
    }
}

/* Options; in_game adds Save game. Returns 1 if a slot was loaded. */
static int options_top(item_t *top, int in_game)
{
    int n = 0;
    top[n++] = (item_t){ "Display / Performance", NULL, 0, 0, NULL, ACT_DISPLAY };
    top[n++] = (item_t){ "Audio", NULL, 0, 0, NULL, ACT_AUDIO };
    top[n++] = (item_t){ "Controls", NULL, 0, 0, NULL, ACT_CONTROLS };
    top[n++] = (item_t){ "QoL changes", NULL, 0, 0, NULL, ACT_QOL, "OPTIONAL MODERN CONVENIENCES\nALL OFF BY DEFAULT" };
    if (in_game) top[n++] = (item_t){ "Save game", NULL, 0, 0, NULL, ACT_SAVE };
    /* the title: LOAD GAME is on the main menu */
    top[n++] = (item_t){ "Back", NULL, 0, 0, NULL, ACT_BACK };
    return n;
}

static int run_options(int in_game, int *first)
{
    item_t top[8];
    int n = options_top(top, in_game), act;

    for (;;) {
        act = run_items("OPTIONS", top, n, first);
        if (s_quit || act == ACT_BACK) break;
        if (act == ACT_DISPLAY) {
            item_t it[] = {
                { "Frame rate", &s_opt.fps60, 0, 1, k_fps, 0 },
                { "Resolution", &s_opt.res, C1_RES_240, C1_RES_720, k_res, 0 },
                { "Screen", &s_opt.wide, 0, 1, k_aspect, 0,
                  "16:9 IS EXPERIMENTAL: HARMLESS GRAPHICAL\nGLITCHES MAY SHOW, MOSTLY AT THE SIDES" },
                { "16:9 narrower view", &s_opt.wide_fov, 0, 10, k_overscan, 0,
                  "16:9 ONLY: HOW CLOSE TO 4:3'S VIEW. 7 (DEFAULT)\nHIDES WHAT THE LEVELS NEVER MODELLED" },
                { "TV overscan", &s_opt.overscan, 0, 10, k_overscan, 0 },
                { "Smooth textures", &s_opt.filter, 0, 1, k_offon, 0 },
                { "Show frame rate", &s_opt.show_fps, 0, 1, k_offon, 0 },
                { "Renderer", &s_opt.psx_renderer, 0, 1, k_renderer, 0 },
                { "Back", NULL, 0, 0, NULL, ACT_BACK },
            };
            run_items("DISPLAY / PERFORMANCE", it, 9, first);
        }
        else if (act == ACT_AUDIO) {
            item_t it[] = {
                { "Music volume", &s_opt.music, 0, 10, NULL, 0 },
                { "Effects volume", &s_opt.sfx, 0, 10, NULL, 0 },
                { "Sound", &s_opt.mono_sound, 0, 1, k_sound, 0 },
                { "Back", NULL, 0, 0, NULL, ACT_BACK },
            };
            run_items("AUDIO", it, 4, first);
        }
        else if (act == ACT_CONTROLS) {
            for (;;) {
                item_t it[] = {
                    { "Rebind buttons", NULL, 0, 0, NULL, ACT_REBIND },
                    { "Stick settings", NULL, 0, 0, NULL, ACT_STICK },
                    { "Vibration", &s_opt.vibration, 0, 1, k_offon, 0 },
                    { "Restore defaults", NULL, 0, 0, NULL, ACT_RESTORE, "THE BUTTONS, THE STICK AND\nTHE VIBRATION AS THEY CAME" },
                    { "Back", NULL, 0, 0, NULL, ACT_BACK },
                };
                int c = run_items("CONTROLS", it, 5, first);
                if (s_quit || c == ACT_BACK) break;
                if (c == ACT_REBIND) {
                    const char *h = "X: PRESS THE NEW BUTTON  LEFT/RIGHT: CHOOSE\nA BUTTON IN USE SWAPS WITH THAT ACTION";
                    item_t rb[] = {
                        { "Jump", &s_opt.bind[C1_ACT_JUMP], 1, C1_BTN_COUNT - 1, k_btn, 0, h },
                        { "Spin", &s_opt.bind[C1_ACT_SPIN], 1, C1_BTN_COUNT - 1, k_btn, 0, h },
                        { "Spin 2nd button", &s_opt.bind[C1_ACT_SPIN2], 0, C1_BTN_COUNT - 1, k_btn, 0, h },
                        { "Show HUD", &s_opt.bind[C1_ACT_HUD], 1, C1_BTN_COUNT - 1, k_btn, 0, h },
                        { "Pause", &s_opt.bind[C1_ACT_PAUSE], 1, C1_BTN_COUNT - 1, k_btn, 0, h },
                        { "Back", NULL, 0, 0, NULL, ACT_BACK },
                    };
                    run_items("REBIND BUTTONS", rb, 6, first);
                }
                else if (c == ACT_STICK) {
                    item_t st[] = {
                        { "Left stick moves Crash", &s_opt.stick, 0, 1, k_offon, 0,
                          "ON: THE LEFT STICK MOVES CRASH AS THE D-PAD\nDOES. OFF: ONLY THE D-PAD" },
                        { "Invert X axis", &s_opt.stick_inv_x, 0, 1, k_offon, 0 },
                        { "Invert Y axis", &s_opt.stick_inv_y, 0, 1, k_offon, 0 },
                        { "Deadzone", &s_opt.stick_dz, 0, 10, k_overscan, 0, "HOW FAR THE STICK MOVES BEFORE\nIT COUNTS AT ALL (3 DEFAULT)" },
                        { "Sensitivity", &s_opt.stick_sens, 1, 10, k_overscan, 0, "HIGHER: A SMALLER PUSH MOVES CRASH\n(5 DEFAULT)" },
                        { "Back", NULL, 0, 0, NULL, ACT_BACK },
                    };
                    s_val_x = 410;
                    run_items("STICK SETTINGS", st, 6, first);
                    s_val_x = 300;
                }
                else if (c == ACT_RESTORE) {
                    controls_defaults();
                    C1_ApplyOptions(&s_opt);
                    message("Controls restored", first);
                }
            }
        }
        else if (act == ACT_QOL) {
            item_t it[] = {
                { "Gems after death", &c1_qol.gem_deaths, 0, 1, k_offon, 0,
                  "AFTER DYING THE BROKEN BOXES STAY BROKEN\nAND COUNTED: THE GEM IS STILL THERE" },
                { "Boxes through checkpoints", &c1_qol.boxes_stay, 0, 1, k_offon, 0,
                  "AFTER DYING THE BROKEN BOXES STAY BROKEN\n(ALONE THE GEM IS LOST, AS IN THE GAME)" },
                { "It's About Time style shadow", &c1_qol.shadow_iat, 0, 1, k_offon, 0,
                  "A MARKED RING AROUND CRASH'S SHADOW\nTO JUDGE THE LANDINGS" },
                { "Ring colour", &c1_qol.ring_colour, 0, 8, k_ring, 0,
                  "THE COLOUR OF THE RING AROUND CRASH'S SHADOW\n(DARK: AS A SHADOW)" },
                { "Better buffer jump", &c1_qol.buffer_jump, 0, 1, k_offon, 0,
                  "THE ORIGINAL SOMETIMES KEEPS A JUMP PRESSED\nJUST BEFORE LANDING: THIS ALWAYS DOES" },
                { "Better coyote time", &c1_qol.coyote, 0, 1, k_offon, 0,
                  "THE ORIGINAL SOMETIMES LETS YOU JUMP JUST\nAFTER A LEDGE: THIS ALWAYS, A FEW FRAMES" },
                { "Box counter", &c1_qol.box_counter, 0, 1, k_offon, 0,
                  "BOXES BROKEN / THE LEVEL'S, TOP MIDDLE: AFTER\nA BOX BREAKS AND WITH THE HUD BUTTON" },
                { "Back", NULL, 0, 0, NULL, ACT_BACK },
            };
            s_val_x = 410;
            run_items("QOL CHANGES", it, 8, first);
            s_val_x = 300;
        }
        else if (act == ACT_SAVE) {
            int slot = run_slots(1, first);
            if (slot >= 0) message(slot_write(slot) == 0 ? "Game saved" : "Could not save the game", first);
        }
        else if (act == ACT_LOAD) {
            int slot = run_slots(0, first);
            if (slot >= 0) { slot_apply(slot); options_save(); return 1; }
        }
    }
    options_save();
    return 0;
}

/* ------------------------------------------------------------------ */
/* the hooks: each play-mode frame, before it is shown                 */

enum { PEND_NONE, PEND_OPTIONS, PEND_LOAD, PEND_SAVE };
static int s_pending = PEND_NONE;
static int s_leaving = PEND_NONE;   /* closed; its panel until the screen goes */

static int at_title_screen14(void)
{
    return title && ns.ldat && ns.ldat->lid == LID_TITLE && title->state == 14;
}

/* a title menu as it stands, without the pad: on the screen's fade in
 * (the cursor at the top) and fade out (where it was) */
static void draw_static(int kind, int cur)
{
    panel();
    if (kind == PEND_LOAD || kind == PEND_SAVE)
        draw_slots(kind == PEND_SAVE, cur, -1);
    else {
        item_t top[8];
        int n = options_top(top, 0);
        draw_items("OPTIONS", top, n, cur < n ? cur : 0);
    }
}

void C1_MenuUnderlay(void)
{
    s_underlay_drawn = 0;
    if (!s_inited) return;
    if (!at_title_screen14()) { s_leaving = PEND_NONE; return; }
    if (s_pending != PEND_NONE)
        draw_static(s_pending, 0);
    else if (s_leaving)
        draw_static(s_leaving, s_last_cur);
    else
        return;
    s_underlay_drawn = 1;
}
static int s_load_done = 0;          /* this visit to the screen is handled */
static unsigned s_game_prev;
static unsigned long long s_fps_t0;
static int s_fps_frames, s_fps;

/* title.c, as TitleUpdate takes a request of the GOOL menu (title_state):
 * OPTIONS (6) goes to the load/password screen instead, with CellBandicoot's
 * Options over it. Here, before the request is taken: by C1_MenuFrame the
 * old Options screen was already on its way. */
int C1_TitleRequest(int req, int cur)
{
    if (req == 6 && cur != 6) {
        s_pending = PEND_OPTIONS;
        globals.dword_80061890 = 4;      /* the screen as LOAD GAME sets it up */
        C1_Log("[menu] OPTIONS: CellBandicoot's Options instead of the game's");
        return 14;
    }
    return req;
}

static void modal_begin(void)
{
    s_mf_t = 0; s_mf_n = 0; s_mf_sum = s_mf_max = 0;
    s_prev = C1_PadRead();          /* the button that opened it is not a press */
    s_quit = 0;
}

static void modal_end(void)
{
    menu_timing_log("closed");
    C1P_DrawFrozen();               /* the frame GLUpdate goes on to show */
    C1P_DrawRect(0, 0, 512, 12, 0, 0, 0);
    C1P_DrawRect(0, 228, 512, 12, 0, 0, 0);
    s_game_prev = C1_PadRead();
    s_fps_t0 = 0;                   /* the menu's time is not the game's frame rate */
    s_fps_frames = 0;
}

void C1_MenuFrame(void)
{
    unsigned b;
    int at_title = title && ns.ldat && ns.ldat->lid == LID_TITLE;
    int first = 1;

    if (!s_inited) C1_MenuInit();
    if (mono != s_opt.mono_sound) mono = s_opt.mono_sound;

    /* the title: OPTIONS and LOAD GAME go to the load/password screen */
    if (at_title) {
        /* LOAD GAME: the load/password screen in mode 4 (PASSWORD: 3); the
         * mode is set by then, not always at the request */
        if (title->state != 14) { s_load_done = 0; s_leaving = PEND_NONE; }
        else if (!s_pending && !s_load_done && globals.dword_80061890 == 4) {
            s_pending = PEND_LOAD;
            slots_scan();                       /* for its panel on the fade in */
        }
        /* the SAVE POINT's (title state 13, after a bonus round
           or a gem) MEMORY CARD: the same screen in mode 2, the game's
           memory card list. The decompilation has no card (CardControl):
           the game found none and went back to the island, nothing saved.
           This file's slots instead, then back to the SAVE POINT */
        else if (!s_pending && !s_load_done && globals.dword_80061890 == 2) {
            s_pending = PEND_SAVE;
            slots_scan();
            C1_Log("[menu] SAVE POINT: MEMORY CARD -> CellBandicoot's save slots");
        }
        c1_menu_hide_text = (s_pending != PEND_NONE || s_leaving != PEND_NONE) && title->state == 14;
        if (s_pending && title->state == 14 && title->transition_state == 3) {
            int loaded = 0, kind = s_pending;
            modal_begin();
            if (s_pending == PEND_SAVE) {
                int slot = run_slots(1, &first);
                int ok = slot >= 0 && slot_write(slot) == 0;
                if (slot >= 0) message(ok ? "Game saved" : "Could not save the game", &first);
                s_pending = PEND_NONE;
                s_load_done = 1;
                C1_Log("[menu] save slots closed: %s; back to the SAVE POINT", slot < 0 ? "nothing saved" : ok ? "saved" : "write failed");
                title_state = 13;                 /* the SAVE POINT: X continues to the island */
                globals.dword_80061890 = 1;       /* its own view (2 is the card's list again) */
            }
            else if (s_pending == PEND_LOAD) {
                int slot = run_slots(0, &first);
                loaded = slot >= 0;
                if (loaded) slot_apply(slot);
            }
            else if (s_pending == PEND_OPTIONS)
                loaded = run_options(0, &first);
            if (kind != PEND_SAVE) {
                s_pending = PEND_NONE;
                s_load_done = 1;
                C1_Log("[menu] title menu closed: %s", loaded ? "slot loaded, to the map" : "back to the main menu");
                title_state = loaded ? 15 : 5;    /* the island map, or the main menu */
            }
            s_leaving = kind;
            modal_end();
            draw_static(s_leaving, s_last_cur);   /* this frame too: then the underlay */
        }
    }
    else {
        /* patch 70 (issue 2: saving at Tawna's SAVE POINT): a bonus round's
           SAVE POINT is the round's own screen, not the title's (mode 9 on
           the way in, 1 its view; then mode 2 its MEMORY CARD list, of a
           card the decompilation does not have). There: this file's slots
           at once, then back to its view with the game's own TRIANGLE
           (PASSWORD on the list), where X continues to the level */
        static int s_lvl_mode = 0;
        int m = (int)globals.dword_80061890;
        extern int c1_trace_frames;
        if (m == 9 && s_lvl_mode != 9 && C1_LogOn() && C1_FlagFile("trace.txt"))
            c1_trace_frames = 60 * 60;    /* trace.txt: the crash trace from the SAVE POINT on, a minute */
        if (m == 2 && (s_lvl_mode == 9 || s_lvl_mode == 1) && ns.ldat) {
            int slot, ok;
            C1_Log("[menu] SAVE POINT (lid %02x): MEMORY CARD -> CellBandicoot's save slots", (unsigned)ns.ldat->lid);
            slots_scan();
            modal_begin();
            slot = run_slots(1, &first);
            ok = slot >= 0 && slot_write(slot) == 0;
            if (slot >= 0) message(ok ? "Game saved" : "Could not save the game", &first);
            C1_Log("[menu] save slots closed: %s; back to the SAVE POINT", slot < 0 ? "nothing saved" : ok ? "saved" : "write failed");
            modal_end();
            C1_PadInject(PAD_TRIANGLE, 2);   /* the list's PASSWORD: the SAVE POINT's view */
        }
        s_lvl_mode = m;
        s_pending = PEND_NONE;
        c1_menu_hide_text = 0;
        /* a level or the map, paused: R1 */
        b = C1_PadRead();
        if (paused && (b & B_R1) && !(s_game_prev & B_R1)) {
            modal_begin();
            run_options(1, &first);
            modal_end();
        }
        s_game_prev = C1_PadRead();
    }

    if (s_opt.show_fps) {
        char buf[16];
        unsigned long long now = C1_TimeUs();
        s_fps_frames++;
        if (!s_fps_t0) s_fps_t0 = now;
        if (now - s_fps_t0 >= 1000000ULL) {
            s_fps = (int)((s_fps_frames * 1000000ULL + (now - s_fps_t0) / 2) / (now - s_fps_t0));
            s_fps_frames = 0;
            s_fps_t0 = now;
        }
        snprintf(buf, sizeof(buf), "%d fps", s_fps);
        C1P_DrawText(512 - 8 - (int)strlen(buf) * 9, 1, buf, 255, 230, 64);
    }
}

/* gool.c: the game's memory card routine (GOOL's op 15); the
 * decompilation has none */
int C1_CardControl(int op, int part_idx)
{
    /* the SAVE POINT's MEMORY CARD goes to the save slots (C1_MenuFrame);
       a call that still gets here: logged, the stub's answer */
    C1_Log("[card] op %d part %d (title state %d, mode %u, card flags %x, parts %d)", op, part_idx,
           title ? (int)title->state : -1, (unsigned)globals.dword_80061890,
           (unsigned)card_flags_ro, (int)card_part_count_ro);
    return 1;
}

#ifdef C1_HOSTTEST
/* hosttest TITLETEST=frame:state:mode: the title's state as the GOOL sets it */
void C1_MenuTitleTest(int frame)
{
    const char *t = getenv("TITLETEST");
    int f, st, md = -1;
    if (!t || sscanf(t, "%d:%d:%d", &f, &st, &md) < 2 || frame != f) return;
    title_state = st;
    if (md >= 0) globals.dword_80061890 = (uint32_t)md;
    printf("TITLETEST state %d mode %d\n", st, md);
}

/* hosttest GLOBTEST=frame:pool1:pool2[:levels[:190c]] sets the progress words
 * (GLOBHOLD=n: n frames more, GLOBSAVED=s1:s2 the saved_ ones); GLOBLOG=1:
 * them every 100 frames */
void C1_MenuGlobTest(int frame)
{
    const char *t = getenv("GLOBTEST");
    unsigned f, p1, p2, lv = 0, w = 0;
    int n = t ? sscanf(t, "%u:%x:%x:%u:%x", &f, &p1, &p2, &lv, &w) : 0;
    if (n >= 3 && (unsigned)frame >= f && (unsigned)frame <= f + (getenv("GLOBHOLD") ? (unsigned)atoi(getenv("GLOBHOLD")) : 0)) {
        item_pool1 = p1; item_pool2 = p2;
        if (lv) { level_count = (int)lv; levels_unlocked = (int)lv; }
        if (n >= 5) dword_8006190C = w;
        { const char *sv = getenv("GLOBSAVED"); unsigned s1, s2;
          if (sv && sscanf(sv, "%x:%x", &s1, &s2) == 2) { saved_item_pool1 = s1; saved_item_pool2 = s2; } }
    }
    { static int lastm = -1; if (getenv("MODELOG")   /* MODELOG=1: the menus' mode (globals) as it changes */ && (int)globals.dword_80061890 != lastm) {
        lastm = (int)globals.dword_80061890; printf("MODE f %d -> %d (lid %x)\n", frame, lastm, ns.ldat ? ns.ldat->lid : -1); } }
    if (getenv("GLOBLOG") && frame % 100 == 0)
        printf("GLOB f %d 190c %08x pool %08x %08x saved %08x %08x gems %d keys %d pct %u levels %d/%d saved %d map %d links %08x %08x\n",
               frame, (unsigned)dword_8006190C, (unsigned)item_pool1, (unsigned)item_pool2, (unsigned)saved_item_pool1, (unsigned)saved_item_pool2,
               gem_count, key_count, (unsigned)percent_complete, level_count, levels_unlocked, saved_level_count,
               cur_map_level, (unsigned)map_level_links, (unsigned)map_key_links);
}

/* hosttest MAPTEST: a slot written with some progress, read back and
 * loaded from the main menu, as the console's LOAD GAME does */
void C1_MenuTestLoad(void)
{
    levels_unlocked = 8; level_count = 8; saved_level_count = 8;
    item_pool1 = 0x6; item_pool2 = 0x400; percent_complete = 25; cur_map_level = 6;   /* 2 gems, 1 key */
    slot_write(0);
    levels_unlocked = 1; gem_count = 0; key_count = 0; percent_complete = 0;
    slots_scan();
    printf("MAPTEST slot used %d levels %u gems %u pct %u\n", s_slots[0].used,
           (unsigned)s_slots[0].s.sv_levels_unlocked, (unsigned)s_slots[0].s.sv_gem_count,
           (unsigned)s_slots[0].s.sv_percent_complete);
    slot_apply(0);
    title_state = 15;
}
#endif

#ifdef C1_HOSTTEST
/* hosttest HIDEOBJ=1: the load screen as under a title menu */
void C1_MenuHostHide(void)
{
    c1_menu_hide_text = getenv("HIDEOBJ") && title && ns.ldat && ns.ldat->lid == LID_TITLE && title->state == 14;
}

/* hosttest MENUPROBE: what the console's menus would find on this frame */
void C1_MenuProbe(void)
{
    texinfo info;
    fvec uv[4];
    int w = 0, has = 0, texid = -1;
    if (game_font()) { has = C1_FontGlyph(s_font, 'A', &info, &w); if (has) texid = TextureLoad(&info, &uv); }
    printf("MENUPROBE state %d mode %u font %p A: has %d w %d texid %d uv %.3f,%.3f-%.3f,%.3f load-screen %d\n",
           title ? title->state : -1, (unsigned)globals.dword_80061890, s_font, has, w, texid,
           has ? uv[0].x : 0, has ? uv[0].y : 0, has ? uv[3].x : 0, has ? uv[3].y : 0,
           title && title->state == 14 && globals.dword_80061890 == 4);
}
#endif

#ifdef C1_HOSTTEST
/* host_main's "unit": the Controls' bindings, options.cfg (its old forms
   too) and the unlocked map on a loaded slot */
#define MCHECK(c, what) do { if (c) printf("UNIT ok   menu: %s\n", what); \
                             else { printf("UNIT FAIL menu: %s\n", what); fails++; } } while (0)
static int binds_valid(void)
{
    int i, j;
    for (i = 0; i < C1_ACT_COUNT; i++) {
        if (s_opt.bind[i] < 0 || s_opt.bind[i] >= C1_BTN_COUNT) return 0;
        if (i != C1_ACT_SPIN2 && s_opt.bind[i] == C1_BTN_NONE) return 0;
        for (j = 0; j < i; j++) if (s_opt.bind[i] && s_opt.bind[i] == s_opt.bind[j]) return 0;
    }
    return 1;
}

int C1_MenuSelfTest(void)
{
    int fails = 0, i, ok;
    char path[256];
    FILE *f;
    c1_options keep;

    controls_defaults();
    MCHECK(s_opt.bind[C1_ACT_JUMP] == C1_BTN_CROSS && s_opt.bind[C1_ACT_SPIN] == C1_BTN_SQUARE
           && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_CIRCLE && s_opt.bind[C1_ACT_HUD] == C1_BTN_TRIANGLE
           && s_opt.bind[C1_ACT_PAUSE] == C1_BTN_START && s_opt.vibration == 1 && s_opt.stick == 1
           && s_opt.stick_dz == 3 && s_opt.stick_sens == 5, "defaults");
    MCHECK(bind_set(C1_ACT_JUMP, C1_BTN_CIRCLE) && s_opt.bind[C1_ACT_JUMP] == C1_BTN_CIRCLE
           && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_CROSS, "jump on circle swaps with the 2nd spin");
    MCHECK(bind_set(C1_ACT_HUD, C1_BTN_L1) && s_opt.bind[C1_ACT_HUD] == C1_BTN_L1, "HUD on a free button (L1)");
    MCHECK(!bind_set(C1_ACT_JUMP, C1_BTN_NONE) && s_opt.bind[C1_ACT_JUMP] == C1_BTN_CIRCLE, "jump can't be none");
    MCHECK(bind_set(C1_ACT_SPIN2, C1_BTN_NONE) && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_NONE, "2nd spin can be none");
    MCHECK(!bind_set(C1_ACT_SPIN2, C1_BTN_SQUARE) && s_opt.bind[C1_ACT_SPIN] == C1_BTN_SQUARE
           && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_NONE, "a none can't take a required action's button");
    bind_cycle(C1_ACT_SPIN2, 1);
    MCHECK(s_opt.bind[C1_ACT_SPIN2] != C1_BTN_NONE && binds_valid(), "2nd spin cycles to a free button");
    ok = 1;
    srand(41);
    for (i = 0; i < 5000; i++) {
        int a = rand() % C1_ACT_COUNT;
        if (rand() & 1) bind_cycle(a, (rand() & 1) ? 1 : -1);
        else bind_set(a, rand() % C1_BTN_COUNT);
        if (!binds_valid()) { ok = 0; break; }
    }
    MCHECK(ok, "5000 random changes: never two actions on a button, never a required one on none");

    /* options.cfg: written and read back */
    keep = s_opt;
    s_opt.stick_inv_x = 1; s_opt.stick_inv_y = 1; s_opt.stick_dz = 7; s_opt.stick_sens = 9;
    s_opt.vibration = 0; s_opt.stick = 0;
    c1_qol.gem_deaths = 1; c1_qol.boxes_stay = 0; c1_qol.shadow_iat = 1;
    c1_qol.buffer_jump = 0; c1_qol.coyote = 1; c1_qol.box_counter = 1;
    keep = s_opt;
    options_save();
    controls_defaults();
    memset(&c1_qol, 0, sizeof(c1_qol));
    options_load();
    MCHECK(!memcmp(s_opt.bind, keep.bind, sizeof(keep.bind)) && s_opt.stick_inv_x == 1 && s_opt.stick_inv_y == 1
           && s_opt.stick_dz == 7 && s_opt.stick_sens == 9 && s_opt.vibration == 0 && s_opt.stick == 0,
           "the controls saved and read back");
    MCHECK(c1_qol.gem_deaths == 1 && c1_qol.boxes_stay == 0 && c1_qol.shadow_iat == 1 && c1_qol.buffer_jump == 0
           && c1_qol.coyote == 1 && c1_qol.box_counter == 1, "the QoL options saved and read back");

    /* an options.cfg from before patch 41: jump on circle once into the buttons */
    cfg_path(path, sizeof(path));
    f = fopen(path, "w");
    if (f) { fprintf(f, "music=7\nstick=1\njump_circle=1\nfov7=1\n"); fclose(f); }
    controls_defaults(); s_binds = 0; s_opt.jump_circle = 0;
    options_load();
    MCHECK(s_opt.bind[C1_ACT_JUMP] == C1_BTN_CIRCLE && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_CROSS
           && s_opt.jump_circle == 0 && s_binds == 1 && s_opt.music == 7 && binds_valid(), "patch 40's jump_circle=1 carried over");
    f = fopen(path, "w");
    if (f) { fprintf(f, "stick=1\njump_circle=0\nfov7=1\n"); fclose(f); }
    controls_defaults(); s_binds = 0;
    options_load();
    MCHECK(s_opt.bind[C1_ACT_JUMP] == C1_BTN_CROSS && s_opt.bind[C1_ACT_SPIN2] == C1_BTN_CIRCLE, "patch 40's jump on cross: the defaults");
    /* broken values: the defaults */
    f = fopen(path, "w");
    if (f) { fprintf(f, "binds=1\nbind_jump=3\nbind_spin=3\nbind_spin2=0\nbind_hud=4\nbind_pause=9\nstick_deadzone=50\nstick_sensitivity=0\nvibration=5\nqol_coyote=7\n"); fclose(f); }
    options_load();
    MCHECK(binds_valid() && s_opt.bind[C1_ACT_JUMP] == C1_BTN_CROSS && s_opt.stick_dz == 3 && s_opt.stick_sens == 5
           && s_opt.vibration == 1 && c1_qol.coyote == 1, "a broken options.cfg: the defaults (and 0/1 for the switches)");
    f = fopen(path, "w");
    if (f) { fprintf(f, "binds=1\nbind_jump=12\n"); fclose(f); }
    options_load();
    MCHECK(binds_valid() && s_opt.bind[C1_ACT_JUMP] == C1_BTN_CROSS, "a button out of range: the defaults");
    remove(path);
    controls_defaults();
    memset(&c1_qol, 0, sizeof(c1_qol));

    /* a slot with 5 levels open, loaded: unlocked.txt opens them all */
    memset(&s_slots[0], 0, sizeof(s_slots[0]));
    s_slots[0].used = 1;
    s_slots[0].s.sv_levels_unlocked = 5;
    slot_apply(0);
    MCHECK(levels_unlocked == (C1_Unlocked() ? 0x20 : 5), C1_Unlocked() ? "unlocked.txt: a 5-level slot loads with 0x20"
                                                                     : "no unlocked.txt: the slot's 5 levels");
    LevelResetGlobals(1);
    MCHECK(levels_unlocked == (C1_Unlocked() ? 0x20 : 1), C1_Unlocked() ? "unlocked.txt: a new game has 0x20"
                                                                     : "no unlocked.txt: a new game has 1");

    /* issue 2: gems in a level (item_pool1/2, gem_count still 0) saved,
       read back and loaded; the game over's copy has them too */
    {
        char sp[256];
        int slot = SLOTS - 1, had;
        slot_path(slot, sp, sizeof(sp));
        slots_scan();
        had = s_slots[slot].used;
        if (!had) {
            LevelResetGlobals(1);
            item_pool1 = 0x6; item_pool2 = 0x100 | 0x400; gem_count = 0; key_count = 0;
            saved_item_pool1 = 0x2;
            slot_write(slot);
            LevelResetGlobals(1);
            slots_scan();
            MCHECK(s_slots[slot].used && s_slots[slot].s.sv_gem_count == 3 && s_slots[slot].s.sv_key_count == 1,
                   "a save in a level: 3 gems and a key from the pools (gem_count 0)");
            slot_apply(slot);
            MCHECK(item_pool1 == 0x6 && item_pool2 == 0x500 && saved_item_pool1 == 0x6 && saved_item_pool2 == 0x500
                   && gem_count == 3 && key_count == 1, "loaded: the gems, the key, and the game over's copy of them");
            remove(sp);
            LevelResetGlobals(1);
        }
    }
    return fails;
}
#endif
