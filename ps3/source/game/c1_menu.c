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

#include "ps3_game.h"
#include "ps3_draw.h"

extern title_struct *title;
extern int paused;
extern ns_struct ns;

void C1P_DrawOT(void);
void C1P_DrawRect(int x, int y, int w, int h, int r, int g, int b);
void C1P_DrawShade(int x, int y, int w, int h, int r, int g, int b, int a);
void C1P_DrawTextScaled(float x, float y, const char *str, float px, float py, int r, int g, int b);
void C1P_DrawText(int x, int y, const char *str, int r, int g, int b);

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

static c1_options s_opt = { 10, 10, 0, 0, 0, 0, 1, 0 };
static int s_inited = 0;

static const struct { const char *name; int *v; } s_cfg[] = {
    { "music", &s_opt.music },       { "sfx", &s_opt.sfx },
    { "mono", &s_opt.mono_sound },   { "filter", &s_opt.filter },
    { "wide", &s_opt.wide },         { "show_fps", &s_opt.show_fps },
    { "stick", &s_opt.stick },       { "jump_circle", &s_opt.jump_circle },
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
    if (!f) return;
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
}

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
}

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
    s.sv_saved_level_count = saved_level_count;
    s.sv_item_pool1 = item_pool1;             s.sv_item_pool2 = item_pool2;
    s.sv_saved_item_pool1 = saved_item_pool1; s.sv_saved_item_pool2 = saved_item_pool2;
    s.sv_gem_count = gem_count;               s.sv_key_count = key_count;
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
    if (!f) return -1;
    k = fwrite(b, 1, sizeof(b), f) == sizeof(b);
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
    gem_count = s->sv_gem_count;                key_count = s->sv_key_count;
    percent_complete = s->sv_percent_complete;
    life_count = s->sv_life_count;              init_life_count = s->sv_init_life_count;
    cur_map_level = s->sv_cur_map_level;
    map_level_links = s->sv_map_level_links;    map_key_links = s->sv_map_key_links;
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

#define FONT_PX 1.0f        /* a font pixel: 1 frame pixel wide (1.9 on screen) */
#define FONT_PY 0.75f       /* and 0.75 high (2.25 on screen): 8 x 12 per letter */
#define LINE_H  14

static void text(int x, int y, const char *s, int r, int g, int b)
{
    C1P_DrawTextScaled((float)x, (float)y, s, FONT_PX, FONT_PY, r, g, b);
}

static void text_center(int y, const char *s, int r, int g, int b)
{
    text(256 - (int)strlen(s) * 4, y, s, r, g, b);
}

/* the frozen game frame, dimmed, with a panel */
static void backdrop(int first)
{
    if (!first) C1P_DrawOT();
    C1P_DrawShade(0, 12, 512, 216, 0, 0, 0, 150);
    C1P_DrawShade(40, 22, 432, 196, 24, 12, 4, 170);
}

static void bars_and_show(void)
{
    C1P_DrawRect(0, 0, 512, 12, 0, 0, 0);
    C1P_DrawRect(0, 228, 512, 12, 0, 0, 0);
    PS3_Rsx_EndFrame();
}

/* ------------------------------------------------------------------ */
/* the modal loop                                                      */

typedef struct {
    const char *label;
    int *value;          /* NULL: an action */
    int min, max;
    const char *const *names;   /* NULL: a 0..max bar */
    int action;
} item_t;

enum { ACT_NONE, ACT_BACK, ACT_DISPLAY, ACT_AUDIO, ACT_CONTROLS, ACT_SAVE, ACT_LOAD };

static const char *const k_offon[] = { "Off", "On" };
static const char *const k_aspect[] = { "4:3", "16:9 (stretched)" };
static const char *const k_sound[] = { "Stereo", "Mono" };
static const char *const k_jump[] = { "Cross", "Circle" };

static unsigned s_prev;           /* buttons last frame */
static int s_quit;

/* one frame of a modal menu: pad edges (and the console's housekeeping) */
static unsigned menu_frame(void)
{
    unsigned b, edge;

    if (C1_FrameHook(0, 0)) s_quit = 1;
    b = C1_PadRead();
    edge = b & ~s_prev;
    s_prev = b;
    return edge;
}

static int run_items(const char *title_text, item_t *items, int n, int *first)
{
    int cur = 0, i, y;
    char line[96];

    for (;;) {
        unsigned e;
        backdrop(*first);
        *first = 0;
        text_center(30, title_text, 255, 200, 40);
        for (i = 0, y = 56; i < n; i++, y += LINE_H) {
            int sel = i == cur;
            int r = sel ? 255 : 220, g = sel ? 230 : 200, b = sel ? 80 : 170;
            if (items[i].value) {
                if (items[i].names)
                    snprintf(line, sizeof(line), "%-22s %s", items[i].label, items[i].names[*items[i].value]);
                else {
                    char bar[16];
                    int k;
                    for (k = 0; k < 10; k++) bar[k] = k < *items[i].value ? '#' : '-';
                    bar[10] = 0;
                    snprintf(line, sizeof(line), "%-22s [%s] %d", items[i].label, bar, *items[i].value);
                }
            }
            else
                snprintf(line, sizeof(line), "%s", items[i].label);
            if (sel) text(60, y, ">", 255, 230, 80);
            text(72, y, line, r, g, b);
        }
        text_center(200, "X: choose   O: back   Left/Right: change", 170, 150, 120);
        bars_and_show();

        e = menu_frame();
        if (s_quit) return ACT_BACK;
        if (e & B_UP)   cur = (cur + n - 1) % n;
        if (e & B_DOWN) cur = (cur + 1) % n;
        if (items[cur].value && (e & (B_LEFT | B_RIGHT | B_CROSS))) {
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

/* the 15 slots: saving (1) or loading (0); the slot chosen, or -1 */
static int run_slots(int saving, int *first)
{
    int cur = 0, i, y, confirm = -1;
    char line[96], when[32];

    slots_scan();
    for (;;) {
        unsigned e;
        backdrop(*first);
        *first = 0;
        text_center(26, saving ? "SAVE GAME" : "LOAD GAME", 255, 200, 40);
        for (i = 0, y = 40; i < SLOTS; i++, y += 11) {
            int sel = i == cur;
            if (s_slots[i].used) {
                fmt_time(s_slots[i].s.time, when, sizeof(when));
                snprintf(line, sizeof(line), "%02d  %3u%%  gems %-2u keys %u  %s", i + 1,
                         (unsigned)s_slots[i].s.sv_percent_complete, (unsigned)s_slots[i].s.sv_gem_count,
                         (unsigned)s_slots[i].s.sv_key_count, when);
            }
            else
                snprintf(line, sizeof(line), "%02d  - empty -", i + 1);
            if (sel) text(52, y, ">", 255, 230, 80);
            text(64, y, line, sel ? 255 : 220, sel ? 230 : 200, sel ? 80 : (s_slots[i].used ? 170 : 120));
        }
        if (confirm >= 0)
            text_center(208, "Overwrite this slot?  X: yes   O: no", 255, 120, 80);
        else
            text_center(208, saving ? "X: save here   O: back" : "X: load   O: back", 170, 150, 120);
        bars_and_show();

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
        text_center(110, msg, 255, 230, 80);
        bars_and_show();
        menu_frame();
    }
}

/* Options; in_game adds Save game. Returns 1 if a slot was loaded. */
static int run_options(int in_game, int *first)
{
    item_t top[6];
    int n = 0, act;

    top[n++] = (item_t){ "Display / Performance", NULL, 0, 0, NULL, ACT_DISPLAY };
    top[n++] = (item_t){ "Audio", NULL, 0, 0, NULL, ACT_AUDIO };
    top[n++] = (item_t){ "Controls", NULL, 0, 0, NULL, ACT_CONTROLS };
    if (in_game) top[n++] = (item_t){ "Save game", NULL, 0, 0, NULL, ACT_SAVE };
    else         top[n++] = (item_t){ "Load game", NULL, 0, 0, NULL, ACT_LOAD };
    top[n++] = (item_t){ "Back", NULL, 0, 0, NULL, ACT_BACK };

    for (;;) {
        act = run_items("OPTIONS", top, n, first);
        if (s_quit || act == ACT_BACK) break;
        if (act == ACT_DISPLAY) {
            item_t it[] = {
                { "Smooth textures", &s_opt.filter, 0, 1, k_offon, 0 },
                { "Screen", &s_opt.wide, 0, 1, k_aspect, 0 },
                { "Show frame rate", &s_opt.show_fps, 0, 1, k_offon, 0 },
                { "Back", NULL, 0, 0, NULL, ACT_BACK },
            };
            run_items("DISPLAY / PERFORMANCE", it, 4, first);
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
            item_t it[] = {
                { "Left stick moves Crash", &s_opt.stick, 0, 1, k_offon, 0 },
                { "Jump button", &s_opt.jump_circle, 0, 1, k_jump, 0 },
                { "Back", NULL, 0, 0, NULL, ACT_BACK },
            };
            run_items("CONTROLS", it, 3, first);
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

enum { PEND_NONE, PEND_OPTIONS, PEND_LOAD };
static int s_pending = PEND_NONE;
static unsigned s_game_prev;
static unsigned long long s_fps_t0;
static int s_fps_frames, s_fps;

static void modal_begin(void)
{
    s_prev = C1_PadRead();          /* the button that opened it is not a press */
    s_quit = 0;
}

static void modal_end(void)
{
    C1P_DrawOT();                   /* the frame GLUpdate goes on to show */
    s_game_prev = C1_PadRead();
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
        if (title_state == 6 && title->next_state != 6) {
            title_state = 14;
            s_pending = PEND_OPTIONS;
        }
        else if (title_state == 14 && title->next_state != 14 && globals.dword_80061890 == 4   /* LOAD GAME (PASSWORD: 3) */ && !s_pending)
            s_pending = PEND_LOAD;
        c1_menu_hide_text = s_pending != PEND_NONE && title->state == 14;
        if (s_pending && title->state == 14 && title->transition_state == 3) {
            int loaded;
            modal_begin();
            if (s_pending == PEND_LOAD) {
                int slot = run_slots(0, &first);
                loaded = slot >= 0;
                if (loaded) slot_apply(slot);
            }
            else
                loaded = run_options(0, &first);
            s_pending = PEND_NONE;
            title_state = loaded ? 15 : 5;        /* the island map, or the main menu */
            modal_end();
        }
    }
    else {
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

#ifdef C1_HOSTTEST
/* hosttest MAPTEST: a slot written with some progress, read back and
 * loaded from the main menu, as the console's LOAD GAME does */
void C1_MenuTestLoad(void)
{
    levels_unlocked = 8; level_count = 8; saved_level_count = 8;
    gem_count = 2; key_count = 1; percent_complete = 25; cur_map_level = 6;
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
