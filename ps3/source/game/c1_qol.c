/*
 * CellBandicoot: the Options' "QoL changes" (patch 41), all off by default.
 *
 *  - Gem even if you die: the restart from a checkpoint takes one box off
 *    the count (LevelRestart's box_count -= 0x100: the original's "no
 *    deaths" rule, the count can then never reach the level's); skipped.
 *  - Boxes stay broken through checkpoints: the boxes broken after the
 *    checkpoint keep their spawn state and stay counted on the restart.
 *  - Buffer jump: jump pressed in the air a moment before landing jumps on
 *    landing.
 *  - Coyote time: jump a moment after walking off a ledge.
 *  - Box counter: broken / the level's boxes, top middle (c1_glue.c).
 *  - It's About Time style shadow: a dark ring around Crash's shadow
 *    (soft.c's SwShadowRing). The shadow itself on boxes and platforms
 *    (level.c, always): not an option.
 *  - Vibration (Controls): Crash hurt or killed, a box broken.
 *
 * The game's side (src/) calls the C1_Qol* hooks under CFLAGS_EXTENSIONS.
 */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "common.h"
#include "globals.h"
#include "gool.h"
#include "ns.h"
#include "pad.h"
#include "level.h"
#include "formats/zdat.h"
#include "pc/gfx/gl.h"
#include "pc/gfx/soft.h"
#include "ps3_game.h"

c1_qol_t c1_qol;                     /* the Options' (C1_ApplyOptions) */

extern gool_object *crash;
extern uint32_t frames_elapsed;
extern ns_struct ns;
extern entry *cur_zone;

#define PSX_X 0x40                   /* the game's jump (rebinding maps to it) */

/* ------------------------------------------------------------------ */
/* boxes                                                               */

static uint8_t s_box_id[GOOL_SPAWN_COUNT];   /* entity ids that are boxes */
static lid_t s_box_lid = (lid_t)-1;
static int s_box_total = -1;

static void box_level(void)
{
    if (!ns.ldat || ns.ldat->lid == s_box_lid) return;
    s_box_lid = ns.ldat->lid;
    memset(s_box_id, 0, sizeof(s_box_id));
    s_box_total = -1;
}

/* gool.c's GoolObjectSpawn: an entity of type 0x22 (a box) */
void C1_QolBoxSpawned(int id)
{
    box_level();
    if (id >= 0 && id < GOOL_SPAWN_COUNT) s_box_id[id] = 1;
}

/* every zone of the level: a walk over the neighbor lists from the current
   zone (all of the NSF is in memory: NSLookup does no IO). The boxes are
   counted once per entity id. hist (hosttest) gets the subtypes. */
static int box_walk(int *hist, int *zones)
{
    static eid_t seen[256];
    static uint8_t ids[GOOL_SPAWN_COUNT];
    int ns_ = 0, head = 0, n = 0, i, j;

    if (!cur_zone) return -1;
    memset(ids, 0, sizeof(ids));
    seen[ns_++] = cur_zone->eid;
    while (head < ns_) {
        entry_ref ref;
        entry *zone;
        zone_header *h;
        ref.value = 0;
        ref.eid = seen[head++];
        zone = NSLookup(&ref);
        if (!zone || ISERRORCODE((int)(intptr_t)zone)) continue;
        h = (zone_header*)zone->items[0];
        for (j = 0; j < (int)h->entity_count; j++) {
            zone_entity *e = (zone_entity*)zone->items[h->paths_idx + h->path_count + j];
            if (e->type != 0x22 || e->id <= 0 || e->id >= GOOL_SPAWN_COUNT || ids[e->id]) continue;
            ids[e->id] = 1;
            if (hist) hist[e->subtype & 31]++;
            if (!C1_BOX_UNCOUNTED(e->subtype)) n++;
        }
        for (j = 0; j < (int)h->neighbor_count && j < 8; j++) {
            eid_t nb = h->neighbors[j];
            for (i = 0; i < ns_ && seen[i] != nb; i++) ;
            if (i == ns_ && ns_ < 256) seen[ns_++] = nb;
        }
    }
    if (zones) *zones = ns_;
    return n;
}

int C1_QolBoxTotal(void)
{
    box_level();
    if (s_box_total >= 0) return s_box_total;
    if (!ns.nsd || !cur_zone) return -1;
    s_box_total = box_walk(0, 0);
    return s_box_total;
}
#ifdef C1_HOSTTEST
void C1_QolBoxHist(void)
{
    int i, hist[32] = {0}, zones = 0, n = box_walk(hist, &zones);
    printf("BOXES lid %02x zones %d counted %d:", ns.ldat ? (int)ns.ldat->lid : -1, zones, n);
    for (i = 0; i < 32; i++) if (hist[i]) printf(" %d:%d", i, hist[i]);
    printf("\n");
}
#endif

/* level.c's LevelRestart, first_spawn: the spawns from the checkpoint's
 * state are back; with the option the boxes broken since keep theirs */
void C1_QolRestoreSpawns(uint32_t *spawns, const uint32_t *before, int count)
{
    int i;
    if (!c1_qol.boxes_stay) return;
    for (i = 0; i < count && i < GOOL_SPAWN_COUNT; i++)
        if (s_box_id[i] && (before[i] & 2)) spawns[i] = before[i] & ~1u;
}

/* level.c: the box count after the restart. saved: the checkpoint's;
 * now: before the death; checkpoint: a checkpoint was reached */
int C1_QolRestoreBoxCount(int saved, int now, int checkpoint)
{
    int n = c1_qol.boxes_stay ? now : saved;
    if (checkpoint && !c1_qol.gem_deaths) n -= 0x100;   /* the original's rule */
    return n;
}

/* ------------------------------------------------------------------ */
/* jumps                                                               */

static uint32_t s_buf_stamp, s_air_stamp;
static int s_buf, s_was_ground, s_walked_off, s_coyote_used;

/* pad.c's PadUpdate, pad 0 after the frame's buttons (not in a demo) */
void C1_QolPad(void *p)
{
    pad *pd = (pad*)p;
    int ground;

#ifdef C1_HOSTTEST
    if (getenv("COYTEST")) { pd->tapped &= ~PSX_X; pd->held &= ~PSX_X; if (getenv("COYON")) c1_qol.coyote = 1; }
#endif
    if (!crash || game_state != GAME_STATE_PLAYING) { s_buf = 0; return; }
    ground = (crash->status_a & 1) != 0;
#ifdef C1_HOSTTEST
    if (getenv("BUFTEST")) {   /* X tapped once while falling close to the ground; jumped on landing? */
        extern gool_object *c1_shadow_obj;
        static int pressed, landed_watch; static uint32_t tp;
        if (getenv("BUFON")) c1_qol.buffer_jump = 1;
        pd->tapped &= ~PSX_X; pd->held &= ~PSX_X;
        if (!ground && !pressed && crash->velocity.y < 0 && c1_shadow_obj
            && crash->trans.y - c1_shadow_obj->trans.y < 30000 && crash->trans.y - c1_shadow_obj->trans.y > 3000) {
            pd->tapped |= PSX_X; pd->held |= PSX_X; pressed = 1; tp = frames_elapsed;
        }
        if (pressed && ground && !s_was_ground) { landed_watch = 4; printf("BUF landed %u after press\n", frames_elapsed - tp); }
        if (landed_watch > 0) {
            landed_watch--;
            if (crash->velocity.y > 0) { printf("BUF jumped\n"); landed_watch = 0; pressed = 0; }
            else if (!landed_watch) pressed = 0;
        }
        if (pressed && frames_elapsed - tp > 40) pressed = 0;
    }
#endif
    /* buffer: a press in the air is kept a few frames (5, about 0.17 s) */
    if (c1_qol.buffer_jump) {
        if (!ground && (pd->tapped & PSX_X)) { s_buf = 1; s_buf_stamp = frames_elapsed; }
        if (s_buf && frames_elapsed - s_buf_stamp > 5) s_buf = 0;
        if (s_buf && ground && !s_was_ground) {      /* landed: the jump */
            pd->tapped |= PSX_X;
            pd->held |= PSX_X;
            s_buf = 0;
        }
    }
    else s_buf = 0;
    /* coyote: off a ledge without jumping, a press within 5 frames jumps */
    if (s_was_ground && !ground) {
        s_air_stamp = frames_elapsed;
        s_walked_off = crash->velocity.y <= 0;       /* not a jump's take-off */
        s_coyote_used = 0;
    }
    if (ground) s_walked_off = 0;
    if (c1_qol.coyote && s_walked_off && !s_coyote_used && !ground
        && frames_elapsed - s_air_stamp <= 5 && (pd->tapped & PSX_X)) {
        crash->status_a |= 1;                        /* on the ground this frame: */
        s_coyote_used = 1;                           /* the GOOL jumps (hosttest COYTEST) */
    }
#ifdef C1_HOSTTEST
    {   /* COYTEST: X pressed 2 frames after each walk-off; did he jump? */
        static int armed, watch; static uint32_t t0;
        if (getenv("COYTEST")) {
            int dly = atoi(getenv("COYTEST"));
            if (getenv("COYON")) c1_qol.coyote = 1;
            if (s_walked_off && !armed && frames_elapsed - s_air_stamp == (uint32_t)dly) {
                armed = 1; watch = 6; t0 = frames_elapsed;
                pd->tapped |= PSX_X; pd->held |= PSX_X;
                if (c1_qol.coyote && !s_coyote_used) { crash->status_a |= 1; s_coyote_used = 1; }
                printf("COY walk-off at %u, pressed (vy %d)\n", s_air_stamp, (int)crash->velocity.y);
            }
            else if (armed && watch > 0) {
                watch--;
                pd->held |= PSX_X;
                if (crash->velocity.y > 0) { printf("COY jumped after %u frames\n", frames_elapsed - t0); watch = 0; }
                if (!watch) armed = 0;
            }
        }
    }
#endif
    s_was_ground = ground;
}

/* ------------------------------------------------------------------ */
/* each frame: the shadow's ring, the box counter, the vibration       */

extern gool_object *c1_shadow_obj;   /* gool.c: placed this frame at c1_shadow_stamp */
extern uint32_t c1_shadow_stamp;
extern int paused;

/* main.c, after the objects (their polygons are in the table) */
void C1_QolDraw(void *ot)
{
    gool_object *s = c1_shadow_obj;
    if (!c1_qol.shadow_iat || !s || !crash || game_state != GAME_STATE_PLAYING) return;
    if (!paused && c1_shadow_stamp != frames_elapsed) return;     /* none this frame */
    if ((s->status_b & GOOL_FLAG_INVISIBLE) || (crash->status_b & GOOL_FLAG_INVISIBLE)) return;
    SwShadowRing(&s->trans, 150, 122, s->size, ot, GLGetPrimsTail());
}

/* the counter: some seconds after a box breaks or the HUD's button */
#define SHOW_US 3000000ull
static unsigned long long s_show_until;
static int s_last_boxes = -1;
static lid_t s_last_lid = (lid_t)-1;

/* gool.c's GoolSendEvent: an event for Crash */
void C1_QolCrashEvent(uint32_t event)
{
    switch (event) {
    case 0x300:  /* hit */
    case 0x900:  /* fell */
    case 0x1900: /* squashed */
    case 0x1E00: /* exploded */
    case 0x1F00: /* burnt */
    case 0x2100: /* drowned */
        C1_Rumble(0, 230, 350);
        break;
    }
}

/* c1_glue.c, each play frame before the overlay; hud: the game's HUD
   button held (the PSX's triangle after the rebinding) */
void C1_QolFrame(int hud)
{
    unsigned long long now = C1_TimeUs();
    int n;

    if (!crash || !ns.ldat || game_state != GAME_STATE_PLAYING) { s_last_boxes = -1; return; }
    n = box_count & 0xFF;
    if (ns.ldat->lid != s_last_lid) { s_last_lid = ns.ldat->lid; s_last_boxes = n; s_show_until = 0; }
    if (s_last_boxes >= 0 && n > s_last_boxes) {
        s_show_until = now + SHOW_US;
        C1_Rumble(1, 0, 70);
    }
    s_last_boxes = n;
    if (hud) s_show_until = now + SHOW_US;
}

void C1_QolHud(void)
{
    char buf[32];
    int total, n, w;
    float px = 1.6f, py = 1.1f, x;

    if (!c1_qol.box_counter || !crash || !ns.ldat || game_state != GAME_STATE_PLAYING || paused) return;
    if (C1_TimeUs() > s_show_until) return;
    total = C1_QolBoxTotal();
    if (total <= 0) return;                      /* a boss, the map */
    n = box_count & 0xFF;
    snprintf(buf, sizeof(buf), "BOXES %d/%d", n, total);
    w = (int)strlen(buf) * 8;
    x = 256.0f - w * px / 2;
    C1P_DrawTextScaled(x + 1, 17, buf, px, py, 0, 0, 0);          /* its shadow */
    if (n >= total) C1P_DrawTextScaled(x, 16, buf, px, py, 120, 255, 120);
    else C1P_DrawTextScaled(x, 16, buf, px, py, 255, 200, 40);
}
