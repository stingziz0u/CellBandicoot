/*
 * CellBandicoot: the Options' "QoL changes" (patch 41), all off by default.
 *
 *  - Gems after death: the boxes broken stay broken and counted after a
 *    death (see "boxes" below for what the game does).
 *  - Boxes through checkpoints: the boxes broken stay broken after a death
 *    (the count as the game's: the gem lost).
 *  - Better buffer jump: jump pressed in the air a moment before landing
 *    jumps on landing (the game keeps some of those itself).
 *  - Better coyote time: jump a moment after walking off a ledge (the game
 *    allows a frame or two now and then).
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
#include "pc/gfx/tex.h"
#include "ps3_game.h"
#include "ext/ext.h"

extern gl_context context;

/* the box counter in the game's digits (gool.c, c1_play.c) */
void *C1_HudDigitsFont(void);
int  C1_FontGlyph(void *font, int c, texinfo *info, int *width);

void C1P_DrawGlyph(float x0, float y0, float x1, float y1, int texid, const fvec *uv, int r, int g, int b);
void C1P_DrawSlash(float cx, float cy, float h, int done);

c1_qol_t c1_qol;
extern uint32_t spawns[GOOL_SPAWN_COUNT];                     /* the Options' (C1_ApplyOptions) */

extern gool_object *crash;
extern uint32_t frames_elapsed;
extern ns_struct ns;
extern entry *cur_zone;

#define PSX_X 0x40                   /* the game's jump (rebinding maps to it) */
#define PSX_R1 0x08
#define PSX_L1 0x04

/* ------------------------------------------------------------------ */
/* the flying test (USRDIR/flyingtest.txt, read by main.c; FLYTEST=1 in the
 * hosttest): as ROTT's, to go through every level fast. R1 up, L1 down,
 * neither: the height kept (the fall taken away each update); walking
 * and spinning as ever; the floor still holds him (pushed up: the new
 * height). No deaths: the events that hurt or kill him are turned away
 * (gool.c's GoolSendEvent, C1_FlyBlocks). */
int c1_fly;
static int32_t s_fly_y;
static uint32_t s_fly_f;
static lid_t s_fly_lid = (lid_t)-1;
static int s_fly_armed;      /* R1 or L1 pressed since the level's start or a restart */

/* patch 58: not in the title's level (the map), the level's end (the boxes
   left fall on Crash: their event was turned away, one stayed over his head
   and he stood idle) or the intro */
static int fly_lid_ok(void)
{
    lid_t l;
    if (!ns.ldat) return 0;
    l = ns.ldat->lid;
    return l != LID_TITLE && l != LID_LEVELEND && l != LID_INTRO;
}

#ifdef C1_HOSTTEST
#define FLY_ON() (c1_fly || getenv("FLYTEST"))
#else
#define FLY_ON() (c1_fly)
#endif

int C1_FlyBlocks(uint32_t event)
{
    if (!FLY_ON() || game_state != GAME_STATE_PLAYING || !fly_lid_ok()) return 0;
    switch (event) {
    case 0x300:  /* hit */
    case 0x700:  /* hit (Papu Papu, Cortex Power) */
    case 0x900:  /* fell */
    case 0x1800: /* squashed */
    case 0x1900: /* squashed */
    case 0x1E00: /* exploded */
    case 0x1F00: /* burnt */
    case 0x2100: /* drowned */
    case 0x2300: /* shocked */
    case 0x2500: /* a boulder */
#ifdef C1_HOSTTEST
        if (getenv("QOLTEST") || getenv("FLYDBG")) printf("FLY blocked %x f %u\n", event, frames_elapsed);
#endif
        return 1;
    }
    return 0;
}

static void C1_FlyPad(pad *pd)
{
    int32_t step, y = crash->trans.y;
    int up = (pd->held & PSX_R1) != 0, down = (pd->held & PSX_L1) != 0;

    if (!FLY_ON() || !fly_lid_ok()) return;
#ifdef C1_HOSTTEST
    if (getenv("FLYSIM")) {   /* up for 2 s, then kept 6 s, down for 1 s, kept again */
        uint32_t f = frames_elapsed % 600;
        up = f >= 60 && f < 120; down = f >= 300 && f < 330;
    }
    if (getenv("FLYHIT") && frames_elapsed % 100 == 50) {   /* hurt him: still alive? */
        static uint32_t lf; static const uint32_t ev[4] = { 0x300, 0x900, 0x2100, 0x1E00 };
        if (lf != frames_elapsed) { lf = frames_elapsed;
            GoolSendEvent(0, crash, ev[(frames_elapsed / 100) & 3], 0, 0);
            printf("FLYHIT f %u st %d\n", frames_elapsed, (int)crash->state); }
    }
#endif
    /* a new level, a restart (put back somewhere else): on his own until R1
       or L1 (patch 58: the levels that start with Crash coming down, as
       Jungle Rollers, held him in the air: the start never ended, no
       control); a long pause: from where he is */
    if (ns.ldat->lid != s_fly_lid || y - s_fly_y > 0x100000 || s_fly_y - y > 0x100000) {
        s_fly_lid = ns.ldat->lid;
        s_fly_armed = 0;
    }
    if (!s_fly_armed || frames_elapsed - s_fly_f > 4) s_fly_y = y;
    s_fly_f = frames_elapsed;
    if (up || down) s_fly_armed = 1;
    if (!s_fly_armed) return;
    if (y > s_fly_y) s_fly_y = y;          /* the floor, a jump: higher */
    /* 6 units a second (a jump's height in about half a second) */
    step = (int32_t)(0x3000 * (ext_config.fps_mode ? context.ticks_per_frame / 34.0 : 1.0));
    if (up) s_fly_y += step;
    if (down) s_fly_y -= step;
    crash->trans.y = s_fly_y;
    if (crash->velocity.y < 0 || up || down) crash->velocity.y = 0;
#ifdef C1_HOSTTEST
    if (getenv("FLYDBG") && frames_elapsed % 10 == 0)
        printf("FLY f %u y %d keep %d ground %d st %d up %d down %d\n", frames_elapsed, y, s_fly_y, (int)(crash->status_a & 1), (int)crash->state, up, down);
#endif
}

/* ------------------------------------------------------------------ */
/* boxes                                                               */
/*
 * What the game does (hosttest QOLTEST, a real checkpoint): box_count is
 * 0x100 a box. Every death (LevelRestart, LevelInitMisc(0)) sets it to 0
 * and LevelUpdate clears every spawn's broken bit (2): all the boxes come
 * back, those broken before the checkpoint too; the open checkpoint box
 * (spawn bit 8) counts itself again on its respawn. Behind the checkpoint
 * the camera seldom lets Crash go back: the gem is lost. (first_spawn,
 * box_count = the state's - 0x100, is the way back from a bonus round:
 * the 0x100 is the checkpoint box counting itself again.)
 *
 * Here: the level's boxes from its zones (box_walk); after a death the
 * broken ones broken again (Boxes through checkpoints and Gems after
 * death) and, for the gem, the count set to the boxes broken each frame.
 */

static uint8_t s_box_sub[GOOL_SPAWN_COUNT];   /* entity id: a box's subtype + 1, 0 none */
static int s_box_ready = 0;                   /* s_box_sub filled for this level's load */
static int s_box_total = -1;
static int s_force = 0;                       /* the count is ours (a death, Gems after death) */

/* a zone's entry without making it the game's: the whole NSF is in memory
   (ns.c, PC build), each page as read until the game first looks into it
   (NSLookup translates it: offsets to pointers). A page not translated yet
   is read as it is. Patch 44 used NSLookup: every zone of the level
   translated at the start, and the 16:9 fill, which draws the zones the
   game has in memory, drew the whole level (patch 45's log: 21 zones, the
   fill 15 ms). */
static uint8_t *zone_item(eid_t eid, int idx, int *count)
{
    nsd_pte *pte;
    entry *e = 0;
    int i;

    if (!ns.pte_buckets || !ns.page_map) return 0;
    pte = ns.pte_buckets[(eid >> 15) & 0xFF];
    for (i = 0; pte->eid != eid; pte++)
        if (pte - ns.page_table >= (int)ns.nsd->page_table_size || ++i > 4096) return 0;
    if (!(pte->pgid & 1)) {
        e = pte->entry;                                   /* the game's already */
        if (count) *count = e->item_count;
        return idx < e->item_count ? e->items[idx] : 0;
    }
    {
        page_struct *ps = ns.page_map[pte->pgid >> 1];
        page *pg;
        if (!ps || ISERRORCODE((int)(intptr_t)ps) || ISSUCCESSCODE((int)(intptr_t)ps) || ps->state != 3) return 0;
        pg = ps->page;
        if (!pg || pg->magic != MAGIC_PAGE || pg->type != 0) return 0;
        for (i = 0; i < (int)pg->entry_count; i++) {
            entry *c = (entry *)((uint8_t *)pg + pg->entry_offsets[i]);
            if (c->eid == eid) { e = c; break; }
        }
        if (!e) return 0;
        if (count) *count = e->item_count;
        return idx < e->item_count ? (uint8_t *)e + e->item_offsets[idx] : 0;
    }
}

/* every zone of the level: a walk over the neighbor lists from the current
   zone (zone_item: nothing translated). The boxes once per entity id; hist
   (hosttest) gets the subtypes. */
static int box_walk(int *hist, int *zones)
{
    static eid_t seen[256];
    int ns_ = 0, head = 0, n = 0, i, j;

    if (!cur_zone) return -1;
    memset(s_box_sub, 0, sizeof(s_box_sub));
    seen[ns_++] = cur_zone->eid;
    while (head < ns_) {
        eid_t zeid = seen[head++];
        zone_header *h = (zone_header*)zone_item(zeid, 0, 0);
        int items = 0;
        if (!h) continue;
        zone_item(zeid, 0, &items);
        for (j = 0; j < (int)h->entity_count; j++) {
            int k = (int)(h->paths_idx + h->path_count) + j;
            zone_entity *e = k < items ? (zone_entity*)zone_item(zeid, k, 0) : 0;
            if (!e) continue;
            if (e->type != 0x22 || e->id <= 0 || e->id >= GOOL_SPAWN_COUNT || s_box_sub[e->id]) continue;
            s_box_sub[e->id] = e->subtype + 1;
            if (hist) hist[e->subtype & 31]++;
            if (!C1_BOX_UNCOUNTED(e->subtype)) n++;
        }
        for (j = 0; j < (int)h->neighbor_count && j < 8; j++) {
            entry_ref r;
            eid_t nb;
            r.value = h->neighbors[j];          /* an eid, or (the game looked it up) its pte */
            nb = r.is_eid ? r.eid : (r.pte ? r.pte->eid : 0);
            if (!nb) continue;
            for (i = 0; i < ns_ && seen[i] != nb; i++) ;
            if (i == ns_ && ns_ < 256) seen[ns_++] = nb;
        }
    }
    if (zones) *zones = ns_;
    return n;
}

static int box_ready(void)
{
    if (!s_box_ready) {
        if (!ns.nsd || !cur_zone) return 0;
        s_box_total = box_walk(0, 0);
        s_box_ready = 1;
    }
    return 1;
}

/* main.c's CoreObjectsCreate (LevelInitMisc(1)): a level loaded */
void C1_QolLevelStart(void)
{
    s_box_ready = 0;
    s_box_total = -1;
    s_force = 0;
}

int C1_QolBoxTotal(void)
{
    return box_ready() ? s_box_total : -1;
}

/* the boxes the gem counts that are broken now: their spawn bit 2, an
   open checkpoint its bit 8 */
static int box_broken(void)
{
    int i, n = 0;
    for (i = 1; i < GOOL_SPAWN_COUNT; i++) {
        int sub = s_box_sub[i] - 1;
        if (sub < 0 || C1_BOX_UNCOUNTED(sub)) continue;
        if ((spawns[i] & 2) || (sub == 4 && (spawns[i] & 8))) n++;
    }
    return n;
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

/* level.c's LevelRestart after a death (not the way back from a bonus
   round): before, the spawns as they were when Crash died */
void C1_QolAfterDeath(const uint32_t *before)
{
    int i;
    if (!(c1_qol.boxes_stay || c1_qol.gem_deaths) || !box_ready()) return;
    for (i = 1; i < GOOL_SPAWN_COUNT; i++)
        if (s_box_sub[i] && (before[i] & 2))
            spawns[i] |= 2;                     /* not spawned again */
    if (c1_qol.gem_deaths) {
        s_force = 1;
        box_count = box_broken() << 8;
    }
}

/* each frame after the objects: the count the gem sees, after a death */
static void box_tick(void)
{
    if (s_force && c1_qol.gem_deaths && box_ready()) box_count = box_broken() << 8;
}

/* ------------------------------------------------------------------ */
/* jumps                                                               */

static uint32_t s_buf_stamp, s_air_stamp;
static int s_assist, s_assist_coyote;     /* the jump given again (frames) */
static int s_buf, s_was_ground, s_walked_off, s_coyote_used;

/* pad.c's PadUpdate, pad 0 after the frame's buttons (not in a demo) */
#ifdef C1_HOSTTEST
/* QOL="gbrjcn": the options (gem, boxes, ring, jump buffer, coyote,
   counter); QOLTEST: what they do, on stdout */
static gool_object *s_test_target;
static uint32_t s_test_spin_at;
extern void LevelSaveState(gool_object*, level_state*, int);
static void qol_test_frame(void)
{
    static int applied, last_count = -999;
    const char *q = getenv("QOL");
    if (!applied && q) {
        applied = 1;
        c1_qol.gem_deaths = strchr(q, 'g') != 0;  c1_qol.boxes_stay = strchr(q, 'b') != 0;
        c1_qol.shadow_iat = strchr(q, 'r') != 0;  c1_qol.buffer_jump = strchr(q, 'j') != 0;
        c1_qol.coyote = strchr(q, 'c') != 0;      c1_qol.box_counter = strchr(q, 'n') != 0;
        if (strchr(q, 'o')) c1_qol.ring_colour = 3;
    }
    if (!getenv("QOLTEST")) return;
    /* RESOLVEALL=1: every zone of the level translated (NSLookup) at the
       start, as patch 44's box walk did: the fill then has the whole level
       (to test WorldOut, soft.c) */
    if (getenv("RESOLVEALL") && cur_zone) {
        static int done;
        static eid_t q[256];
        int n = 0, hd = 0, j, i;
        if (!done) {
            done = 1;
            q[n++] = cur_zone->eid;
            while (hd < n) {
                entry_ref ref; entry *z; zone_header *h;
                ref.value = 0; ref.eid = q[hd++];
                z = NSLookup(&ref);
                if (!z || ISERRORCODE((int)(intptr_t)z)) continue;
                h = (zone_header*)z->items[0];
                for (j = 0; j < (int)h->neighbor_count && j < 8; j++) {
                    entry_ref r; eid_t nb;
                    r.value = h->neighbors[j];
                    nb = r.is_eid ? r.eid : (r.pte ? r.pte->eid : 0);
                    for (i = 0; i < n && q[i] != nb; i++) ;
                    if (nb && i == n && n < 256) q[n++] = nb;
                }
            }
        }
    }
    /* FRUITTP=f: from frame f, every 50 frames Crash put on a wumpa (type 3)
       not taken yet, the one farthest from the middle of the screen
       (GoolProject): the 16:9 sides are past the PSX's screen */
    if (getenv("FRUITTP") && crash && game_state == GAME_STATE_PLAYING
        && frames_elapsed >= (uint32_t)atoi(getenv("FRUITTP")) && frames_elapsed % 50 == 0) {
        extern gool_object *objects; extern gool_handle free_objects;
        extern int GoolProject(vec*, vec*);
        gool_object *best = 0; int bx = -1, i;
        for (i = 0; i < 96; i++) {
            gool_object *o = &objects[i]; gool_header *gh; vec s;
            if (o->parent == (gool_object*)&free_objects || !o->global) continue;
            gh = (gool_header*)o->global->items[0];
            if (getenv("FRUITLIST")) { extern char *NSEIDToString(eid_t); printf("FL obj %d type %d sub %d cat %x status_b %x name %s\n", i, (int)gh->type, (int)o->subtype, (unsigned)gh->category, (unsigned)o->status_b, NSEIDToString(o->global->eid)); }
            if ((int)gh->type != (getenv("FRUITTYPE") ? atoi(getenv("FRUITTYPE")) : 34) || (o->status_b & GOOL_FLAG_2D) || (o->status_b & GOOL_FLAG_INVISIBLE)) continue;
            if (getenv("FRUITSUB") && (int)o->subtype != atoi(getenv("FRUITSUB"))) continue;
            if (getenv("FRUITNEAR")) {   /* the nearest to Crash instead */
                int d = abs(o->trans.x - crash->trans.x) + abs(o->trans.y - crash->trans.y) + abs(o->trans.z - crash->trans.z);
                if (d > 0x8000 && (bx < 0 || d < bx)) { bx = d; best = o; }
                continue;
            }
            GoolProject(&o->trans, &s);
            if (s.z <= 0) continue;
            if (abs(s.x >> 8) > bx && abs(s.x >> 8) < (getenv("FRUITMAX") ? atoi(getenv("FRUITMAX")) : 400)) { bx = abs(s.x >> 8); best = o; }
        }
        if (best) {
            printf("FT f %u crash on wumpa obj %d sub %d, screen x %d\n", frames_elapsed, (int)(best - objects), (int)best->subtype, bx);
            crash->trans = best->trans;
            if (getenv("FRUITTPY")) crash->trans.y += (int)strtol(getenv("FRUITTPY"), 0, 0);
            crash->velocity.x = crash->velocity.y = crash->velocity.z = 0;
        }
    }
    /* OBJLOG=1: objects as they come and go (type, subtype, state, flags) */
    if (getenv("OBJLOG")) {
        extern gool_object *objects; extern gool_handle free_objects; extern char *NSEIDToString(eid_t);
        static void *was[96]; static int wst[96];
        int i;
        for (i = 0; i < 96; i++) {
            gool_object *o = &objects[i]; gool_header *gh;
            void *now = (o->parent == (gool_object*)&free_objects || !o->global) ? 0 : (void*)o->global;
            if (now != was[i]) {
                if (now) { gh = (gool_header*)o->global->items[0];
                    printf("OL f %u + obj %d %s type %d sub %d st %d sb %x trans %d %d %d anim %d\n", frames_elapsed, i, NSEIDToString(o->global->eid), (int)gh->type, (int)o->subtype, (int)o->state, (unsigned)o->status_b, o->trans.x, o->trans.y, o->trans.z, o->anim_seq ? (int)o->anim_seq->type : -1); }
                else printf("OL f %u - obj %d\n", frames_elapsed, i);
                was[i] = now; wst[i] = now ? (int)o->state : -1;
            }
            else if (now && wst[i] != (int)o->state) {
                printf("OL f %u = obj %d st %d sb %x trans %d %d %d scale %d anim %d\n", frames_elapsed, i, (int)o->state, (unsigned)o->status_b, o->trans.x, o->trans.y, o->trans.z, o->scale.x, o->anim_seq ? (int)o->anim_seq->type : -1);
                wst[i] = (int)o->state;
            }
        }
    }
    /* POSLOG=1: every live object's position once per 30 Hz frame (acceleration scan) */
    if (getenv("POSLOG")) {
        extern gool_object *objects; extern gool_handle free_objects;
        static uint32_t lastf = 0xffffffff; int i;
        if (frames_elapsed != lastf) { lastf = frames_elapsed;
            for (i = 0; i < 96; i++) { gool_object *o = &objects[i];
                if (o->parent == (gool_object*)&free_objects || !o->global) continue;
                printf("PL %u %d %d %d %d %d %d\n", frames_elapsed, i, (int)((gool_header*)o->global->items[0])->type, (int)o->subtype, o->trans.x, o->trans.y, o->trans.z); } }
    }
    /* ENTLIST=type (ENTALL=1: every entity): the level's entities of that GOOL type, by subtype (once) */
    if (getenv("ENTLIST") && cur_zone) {
        extern char *NSEIDToString(eid_t);
        static int done;
        if (!done) {
            static eid_t q[256];
            int n = 0, hd = 0, j, i, want = atoi(getenv("ENTLIST")), hist[256];
            done = 1;
            memset(hist, 0, sizeof(hist));
            q[n++] = cur_zone->eid;
            while (hd < n) {
                eid_t zeid = q[hd++];
                zone_header *h = (zone_header*)zone_item(zeid, 0, 0);
                int items = 0;
                if (!h) continue;
                zone_item(zeid, 0, &items);
                for (j = 0; j < (int)h->entity_count; j++) {
                    int k = (int)(h->paths_idx + h->path_count) + j;
                    zone_entity *e = k < items ? (zone_entity*)zone_item(zeid, k, 0) : 0;
                    if (e && e->type == want) hist[e->subtype]++;
                    if (e && getenv("ENTALL")) {
                        zone_rect *r = (zone_rect*)zone_item(zeid, 1, 0);
                        if (r) printf("EA zone %s ent id %d type %d sub %d at %d %d %d\n", NSEIDToString(zeid), (int)e->id, (int)e->type, (int)e->subtype,
                            (e->path_points[0].x << 2) + r->x, (e->path_points[0].y << 2) + r->y, (e->path_points[0].z << 2) + r->z);
                    }
                }
                for (j = 0; j < (int)h->neighbor_count && j < 8; j++) {
                    entry_ref r; eid_t nb;
                    r.value = h->neighbors[j];
                    nb = r.is_eid ? r.eid : (r.pte ? r.pte->eid : 0);
                    for (i = 0; i < n && q[i] != nb; i++) ;
                    if (nb && i == n && n < 256) q[n++] = nb;
                }
            }
            for (i = 0; i < 256; i++) if (hist[i]) printf("ENT lid %02x type %d subtype %d: %d\n", ns.ldat->lid, want, i, hist[i]);
        }
    }
    if (getenv("AUDDBG")) { static int lt = -99; if (lt != title_state) { printf("TS f %u title %d -> %d\n", frames_elapsed, lt, title_state); lt = title_state; } }
    if (getenv("PROGDBG")) { extern int32_t cur_progress; printf("PG f %u ds %d prog %d crash %d %d %d st %d\n", frames_elapsed, 0, (int)cur_progress, crash ? crash->trans.x : 0, crash ? crash->trans.y : 0, crash ? crash->trans.z : 0, crash ? (int)crash->state : -1); }
    /* CRASHDBG=f: from frame f, Crash's position and speed each frame */
    if (getenv("CRASHDBG") && crash && frames_elapsed >= (uint32_t)atoi(getenv("CRASHDBG")))
        printf("CD f %u st %d trans %d %d %d vel %d %d %d status_a %x b %x c %x state %d zone %08x\n", frames_elapsed, game_state,
               crash->trans.x, crash->trans.y, crash->trans.z, crash->velocity.x, crash->velocity.y, crash->velocity.z,
               crash->status_a, crash->status_b, crash->status_c, crash->state, cur_zone ? (unsigned)cur_zone->eid : 0), fflush(0);
    /* HUDDBG=n: every n frames, the HUD's objects (category 0x200) and the
       2D ones: where they are (the 16:9 shows past the PSX's 4:3) */
    if (getenv("HUDDBG") && frames_elapsed % (uint32_t)atoi(getenv("HUDDBG")) == 0) {
        static uint32_t last[96][3];
        extern gool_object *objects; extern gool_handle free_objects;
        int i;
        for (i = 0; i < 96; i++) {
            gool_object *o = &objects[i]; gool_header *gh;
            if (o->parent == (gool_object*)&free_objects || !o->global) continue;
            gh = (gool_header*)o->global->items[0];
            if (gh->category != 0x200 && !(o->status_b & GOOL_FLAG_2D)) continue;
            if ((o->status_b & GOOL_FLAG_INVISIBLE) && getenv("HUDVIS")) continue;
            if (getenv("HUDVIS") && last[i][0] == (uint32_t)o->trans.x && last[i][1] == (uint32_t)o->trans.y && last[i][2] == o->status_b) continue;
            last[i][0] = o->trans.x; last[i][1] = o->trans.y; last[i][2] = o->status_b;
            printf("HUD f %u obj %d cat %x type %d sub %d status_b %x anim %d trans %d %d %d scale %d%s\n", frames_elapsed, i,
                   gh->category, gh->type, o->subtype, o->status_b, o->anim_seq ? o->anim_seq->type : -1,
                   o->trans.x, o->trans.y, o->trans.z, o->scale.x, (o->status_b & GOOL_FLAG_INVISIBLE) ? " invisible" : "");
            if (getenv("HUDVEC") && gh->type == 3) printf("HV f %u obj %d st %d vel %d %d %d b %d %d %d c %d %d %d sp %d sa %x ss %u\n", frames_elapsed, i, (int)o->state, o->velocity.x, o->velocity.y, o->velocity.z, o->misc_b.x, o->misc_b.y, o->misc_b.z, o->misc_c.x, o->misc_c.y, o->misc_c.z, o->speed, (unsigned)o->status_a, (unsigned)o->state_stamp);
        }
    }
    /* QOLCP=f: a checkpoint at frame f (a made-up one: entity 191);
       QOLKILL=f: Crash falls dead at frame f */
    if (getenv("QOLCP") && crash && game_state == GAME_STATE_PLAYING && frames_elapsed == (uint32_t)atoi(getenv("QOLCP"))) {
        extern level_state savestate;
        checkpoint_id = 191 << 8;
        LevelSaveState(crash, &savestate, 0);
        printf("QT checkpoint f %u saved count %d (%d boxes)\n", frames_elapsed, savestate._box_count, savestate._box_count >> 8);
    }
    if (getenv("QOLKILL") && crash && frames_elapsed == (uint32_t)atoi(getenv("QOLKILL"))) {
        printf("QT kill f %u\n", frames_elapsed);
        GoolSendEvent(0, crash, 0x900, 0, 0);
    }
    /* QOLTP=f: at frame f a restart put Crash over the nearest checkpoint
       box of the level (its zone, a made-up save state); QOLCPBOX then
       finds it spawned */
    if (getenv("QOLTP2") && frames_elapsed == (uint32_t)atoi(getenv("QOLTP2"))) {   /* QOLTP2/QOLTPID2: a second one */
        static char f[16], id[16];
        snprintf(f, sizeof f, "%s", getenv("QOLTP2")); setenv("QOLTP", f, 1);
        if (getenv("QOLTPID2")) { snprintf(id, sizeof id, "%s", getenv("QOLTPID2")); setenv("QOLTPID", id, 1); }
    }
    static uint32_t tp_at = (uint32_t)-1;   /* at 60 fps a game frame is two of these: once */
    if (getenv("QOLTP") && crash && game_state == GAME_STATE_PLAYING && frames_elapsed == (uint32_t)atoi(getenv("QOLTP"))
        && tp_at != frames_elapsed) {
        extern level_state savestate;
        extern void LevelRestart(level_state*);
        static eid_t seen[256];
        int n = 1, head = 0, j, k, done = 0;
        tp_at = frames_elapsed;
        seen[0] = cur_zone->eid;
        while (head < n && !done) {
            entry_ref ref; entry *zone; zone_header *h;
            ref.value = 0; ref.eid = seen[head++];
            zone = NSLookup(&ref);
            if (!zone || ISERRORCODE((int)(intptr_t)zone)) continue;
            h = (zone_header*)zone->items[0];
            for (j = 0; j < (int)h->entity_count && !done && h->path_count > 0; j++) {   /* a zone with a camera path */
                zone_entity *e = (zone_entity*)zone->items[h->paths_idx + h->path_count + j];
                zone_rect *r = (zone_rect*)zone->items[1];
                if (getenv("QOLLIST")) { printf("QL zone %d (%s) entity id %d type %d sub %d at %d %d %d\n", head - 1, NSEIDToString(zone->eid),
                    e->id, e->type, e->subtype, (e->path_points[0].x << 2) + r->x, (e->path_points[0].y << 2) + r->y, (e->path_points[0].z << 2) + r->z); continue; }
                if (getenv("QOLTPID") ? e->id != atoi(getenv("QOLTPID")) :
                    (e->type != (getenv("QOLTYPE") ? atoi(getenv("QOLTYPE")) : 0x22) || e->subtype != (getenv("QOLSUB") ? atoi(getenv("QOLSUB")) : 4) || (spawns[e->id] & 2))) continue;
                level_state st = savestate;
                st.zone = zone->eid; st.path_idx = 0; st.progress = 0; st.flag = 0;
                st.player_trans.x = ((e->path_points[0].x << 2) + r->x) << 8;
                st.player_trans.y = (((e->path_points[0].y << 2) + r->y) << 8) + (getenv("QOLTPY") ? atoi(getenv("QOLTPY")) : 0x60000);
                st.player_trans.z = ((e->path_points[0].z << 2) + r->z) << 8;
                if (getenv("QOLTPX")) st.player_trans.x += atoi(getenv("QOLTPX"));   /* QOLTPX: that far along x */
                for (k = 0; k < GOOL_SPAWN_COUNT; k++) st.spawns[k] = spawns[k];
                st._box_count = box_count;
                printf("QT teleport to checkpoint box id %d in zone %d (box count %d)\n", e->id, head - 1, box_count >> 8);
                if (getenv("QOLKEEP")) {   /* QOLKEEP: in this level, the way back (a bonus round's) kept */
                    level_state keep = savestate;
                    st.lid = ns.ldat->lid;
                    savestate = st;
                    LevelRestart(&savestate);
                    savestate = keep;
                }
                else {
                savestate = st;
                LevelRestart(&savestate);
                }
                done = 1;
            }
            for (j = 0; j < (int)h->neighbor_count && j < 8; j++) {
                eid_t nb = h->neighbors[j];
                for (k = 0; k < n && seen[k] != nb; k++) ;
                if (k == n && n < 256) seen[n++] = nb;
            }
        }
        if (!done) printf("QT no checkpoint box found\n");
    }
    /* QOLCPBOX=f: from frame f, spun: a plain box (before), the checkpoint
       box, another plain box (after); then Crash killed: what the restart
       keeps of each and the count */
    if (getenv("QOLCPBOX") && crash && game_state == GAME_STATE_PLAYING && frames_elapsed >= (uint32_t)atoi(getenv("QOLCPBOX"))) {
        extern gool_object *objects;
        static int st, pre = -1, post = -1, cp = -1;
        static uint32_t t;
        static int lid0 = -1;
        int i;
        if (lid0 < 0 && ns.ldat) lid0 = ns.ldat->lid;
        if (!ns.ldat || (int)ns.ldat->lid != lid0) st = 9;     /* the level left: done */
        box_ready();
        if (st == 0 || st == 1 || st == 2) {
            int want = st == 1 ? 4 : 2;
            if (st != 0 && frames_elapsed - t < 70) goto cp_wait;
            for (i = 0; i < 96; i++) {
                gool_object *o = &objects[i];
                int id;
                id = o->pid_flags >> 8;
                if (id <= 0 || id >= GOOL_SPAWN_COUNT || !(spawns[id] & 1) || (spawns[id] & 2) || id == pre) continue;
                if (s_box_sub[id] - 1 != want || !o->entity || o->entity->id != id) continue;
                crash->trans = o->trans;                    /* beside it */
                crash->trans.x += 0x14000;
                crash->velocity.x = crash->velocity.y = crash->velocity.z = 0;
                s_test_target = o; s_test_spin_at = frames_elapsed + 3;
                printf("QT spin %s box id %d f %u\n", st == 0 ? "pre" : st == 1 ? "checkpoint" : "post", id, frames_elapsed);
                if (st == 0) pre = id; else if (st == 1) cp = id; else post = id;
                st++; t = frames_elapsed;
                break;
            }
            if (i == 96 && st == 0) { printf("QT no plain box\n"); st = 9; }
        }
        else if (st == 3 && frames_elapsed - t > 40) {
            printf("QT before kill: pre %d bits %x, cp %d bits %x, post %d bits %x, count %d, checkpoint_id %d\n",
                   pre, spawns[pre], cp, spawns[cp], post, post >= 0 ? spawns[post] : 0, box_count >> 8, checkpoint_id >> 8);
            GoolSendEvent(0, crash, 0x900, 0, 0);
            st = 4; t = frames_elapsed;
        }
        else if (st == 4 && frames_elapsed - t > 90) {
            printf("QT after respawn: pre %d bits %x, cp %d bits %x, post %d bits %x, count %d (raw %d)\n",
                   pre, spawns[pre], cp, spawns[cp], post, post >= 0 ? spawns[post] : 0, box_count >> 8, box_count);
            st = 9;
        }
    }
cp_wait:
    if (s_test_target && frames_elapsed == s_test_spin_at) { GoolSendEvent(crash, s_test_target, 0x400, 0, 0); s_test_target = 0; }
    /* HUDBREAK=f: from frame f, every 40 frames a box not broken yet spun
       open beside Crash (what it gives shows on the HUD: HUDDBG) */
    if (getenv("HUDBREAK") && crash && game_state == GAME_STATE_PLAYING
        && frames_elapsed >= (uint32_t)atoi(getenv("HUDBREAK")) && frames_elapsed % 40 == 0) {
        extern gool_object *objects;
        static uint8_t tried[GOOL_SPAWN_COUNT];
        int i;
        box_ready();
        for (i = 0; i < 96; i++) {
            gool_object *o = &objects[i];
            int id = o->pid_flags >> 8;
            if (id <= 0 || id >= GOOL_SPAWN_COUNT || !(spawns[id] & 1) || (spawns[id] & 2) || tried[id]) continue;
            if (!s_box_sub[id] || !o->entity || o->entity->id != id) continue;
            if (s_box_sub[id] - 1 == 3 || s_box_sub[id] - 1 == 18) continue;   /* TNT, nitro */
            tried[id] = 1;
            crash->trans = o->trans; crash->trans.x += 0x14000;
            crash->velocity.x = crash->velocity.y = crash->velocity.z = 0;
            s_test_target = o; s_test_spin_at = frames_elapsed + 3;
            printf("HUD spin box id %d sub %d f %u\n", id, s_box_sub[id] - 1, frames_elapsed);
            break;
        }
    }
    /* QOLSHAD=f: at frame f Crash put 0x80000 over a plain box: where his
       shadow ends up (the box's top, or the ground under it) */
    if (getenv("QOLSHAD") && crash && game_state == GAME_STATE_PLAYING) {
        extern gool_object *objects;
        extern gool_object *c1_shadow_obj;
        static gool_object *box; static uint32_t t0; static int n;
        uint32_t f = (uint32_t)atoi(getenv("QOLSHAD"));
        int i;
        if (!box && frames_elapsed >= f && !n) {
            for (i = 0; i < 96; i++) {
                gool_object *o = &objects[i];
                int id = o->pid_flags >> 8;
                if (id <= 0 || id >= GOOL_SPAWN_COUNT || !(spawns[id] & 1) || (spawns[id] & 2)) continue;
                if (!s_box_sub[id] || !o->entity || o->entity->id != id) continue;
                box = o; t0 = frames_elapsed;
                crash->trans = o->trans; crash->trans.y += getenv("QOLSHADY") ? atoi(getenv("QOLSHADY")) : 0x80000;
                crash->velocity.x = crash->velocity.y = crash->velocity.z = 0;
                printf("QT over box id %d sub %d at y %d\n", id, s_box_sub[id] - 1, o->trans.y);
                break;
            }
            n = 1;
        }
        else if (box && frames_elapsed - t0 < 25) {
            gool_bound bb;
            crash->trans.x = box->trans.x; crash->trans.z = box->trans.z;   /* held over it */
            int top;
            GoolObjectGetBound(box, &bb);
            top = bb.p2.y;
            if (getenv("SHADDBG")) printf("QT   box status_b %x parent %p x %d..%d z %d..%d crash x %d z %d\n", box->status_b, (void*)box->parent, bb.p1.x, bb.p2.x, bb.p1.z, bb.p2.z, crash->trans.x, crash->trans.z);
            printf("QT   f %u crash y %d gnd %d | shadow y %d | box top %d | %s\n", frames_elapsed, crash->trans.y,
                   crash->status_a & 1, c1_shadow_obj ? c1_shadow_obj->trans.y : -1, top,
                   c1_shadow_obj && top && abs(c1_shadow_obj->trans.y - top) < 4000 ? "ON THE BOX" : "");
        }
    }
    { static int last_cp = -2, last_lid = -1;
      if (ns.ldat && (int)ns.ldat->lid != last_lid) { last_lid = ns.ldat->lid; printf("QT lid %02x f %u\n", last_lid, frames_elapsed); }
      if (checkpoint_id != last_cp) { printf("QT checkpoint_id %d f %u count %d\n", checkpoint_id == -1 ? -1 : checkpoint_id >> 8, frames_elapsed, box_count >> 8); last_cp = checkpoint_id; } }
    C1_QolFrame(0);
    C1_QolHud();
    if (box_count != last_count) {
        int i, d;
        static uint32_t was[GOOL_SPAWN_COUNT];
        box_ready();
        d = box_broken();
        for (i = 0; i < GOOL_SPAWN_COUNT; i++) {
            if (s_box_sub[i] && (spawns[i] & 2) && !(was[i] & 2)) printf("QT   broke id %d subtype %d\n", i, s_box_sub[i] - 1);
            was[i] = spawns[i];
        }
        printf("QT f %u boxes %d (raw %d) broken %d%s total %d\n", frames_elapsed, box_count >> 8, box_count, d,
               d == box_count >> 8 ? "" : " (differ)", C1_QolBoxTotal());
        last_count = box_count;
    }
}

void C1_QolTestRestart(int phase, int first, int cp, int count, const uint32_t *sp)
{
    if (!getenv("QOLTEST")) return;
    box_ready();
    printf("QT restart %s f %u first %d cp %d count %d (%d boxes) broken %d\n",
           phase ? "after" : "before", frames_elapsed, first, cp, count, count >> 8, box_broken());
}
#endif

void C1_QolPad(void *p)
{
    pad *pd = (pad*)p;
    int ground;

#ifdef C1_HOSTTEST
    if (getenv("COYTEST")) { pd->tapped &= ~PSX_X; pd->held &= ~PSX_X; if (getenv("COYON")) c1_qol.coyote = 1; }
#endif
    if (!crash || game_state != GAME_STATE_PLAYING) { s_buf = 0; return; }
    C1_FlyPad(pd);
    ground = (crash->status_a & 1) != 0;
#ifdef C1_HOSTTEST
    if (getenv("BUFTEST")) {   /* X tapped once while falling close to the ground; jumped on landing? */
        extern gool_object *c1_shadow_obj;
        static int pressed, landed_watch; static uint32_t tp;
        if (getenv("BUFON")) c1_qol.buffer_jump = 1;
        pd->tapped &= ~PSX_X; pd->held &= ~PSX_X;
        if (ground && !pressed && frames_elapsed % 40 == 0) { pd->tapped |= PSX_X; pd->held |= PSX_X; }   /* a jump */
        if (!ground && !s_was_ground && !pressed && !s_walked_off && crash->velocity.y < 0 && c1_shadow_obj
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
    /* the help: the press (and for the coyote time the ground) given again
       for up to 3 frames, until Crash goes up: the GOOL does not always
       take a jump on the very frame he lands */
    if (s_assist > 0) {
        if (crash->velocity.y > 0 || (!ground && !s_assist_coyote)) s_assist = 0;
        else {
            pd->tapped |= PSX_X;
            pd->held |= PSX_X;
            if (s_assist_coyote) crash->status_a |= 1;
            s_assist--;
        }
    }
    /* buffer: a press in the air is kept a few frames (5, about 0.17 s) */
    if (c1_qol.buffer_jump) {
        if (!ground && (pd->tapped & PSX_X)) { s_buf = 1; s_buf_stamp = frames_elapsed; }
        if (s_buf && frames_elapsed - s_buf_stamp > 5) s_buf = 0;
        if (s_buf && ground && !s_was_ground) {      /* landed: the jump */
            pd->tapped |= PSX_X;
            pd->held |= PSX_X;
            s_buf = 0;
            s_assist = 3; s_assist_coyote = 0;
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
        s_buf = 0;                                   /* this press is the coyote's */
        s_assist = 3; s_assist_coyote = 1;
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
                if (c1_qol.coyote && !s_coyote_used) { crash->status_a |= 1; s_coyote_used = 1; s_assist = 3; s_assist_coyote = 1; }
                printf("COY walk-off at %u, pressed (vy %d)\n", s_air_stamp, (int)crash->velocity.y);
            }
            else if (armed && watch > 0) {
                watch--;
                pd->held |= PSX_X;
                if (getenv("COYDBG")) printf("COY   f %u vy %d gnd %d st %x assist %d\n", frames_elapsed, (int)crash->velocity.y, ground, crash->status_a, s_assist);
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
    box_tick();
#ifdef C1_HOSTTEST
    qol_test_frame();
#endif
    if (!c1_qol.shadow_iat || !s || !crash || game_state != GAME_STATE_PLAYING) return;
    if (!paused && c1_shadow_stamp != frames_elapsed) return;     /* none this frame */
    if ((s->status_b & GOOL_FLAG_INVISIBLE) || (crash->status_b & GOOL_FLAG_INVISIBLE)) return;
    { extern int c1_shadow_on_obj, c1_ring_colour;
      c1_ring_colour = c1_qol.ring_colour;
      SwShadowRing(&s->trans, 150, 122, s->size, c1_shadow_on_obj ? 20 : 8, ot, GLGetPrimsTail()); }
}

/* the counter: some seconds after a box breaks or the HUD's button */
#define SHOW_US 3000000ull
static unsigned long long s_show_until;
static int s_last_boxes = -1;
static lid_t s_last_lid = (lid_t)-1;

/* gool.c's GoolSendEvent: an event Crash takes (his state changes) */
void C1_QolCrashEvent(uint32_t event)
{
#ifdef C1_HOSTTEST
    if (getenv("QOLTEST")) printf("QT event %x f %u\n", event, frames_elapsed);
#endif
    switch (event) {
    case 0x300:  /* hit */
    case 0x700:  /* hit (Papu Papu, Cortex Power) */
    case 0x900:  /* fell */
    case 0x1800: /* squashed */
    case 0x1900: /* squashed */
    case 0x1E00: /* exploded */
    case 0x1F00: /* burnt */
    case 0x2100: /* drowned */
    case 0x2300: /* shocked */
    case 0x2500: /* a boulder */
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
    n = box_count > 0 ? box_count >> 8 : 0;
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
    n = box_count > 0 ? box_count >> 8 : 0;
    snprintf(buf, sizeof(buf), "%d/%d", n, total);
#ifdef C1_HOSTTEST
    { static char last[32]; if (getenv("QOLTEST") && strcmp(last, buf)) { printf("QT hud %s\n", buf); strcpy(last, buf); } }
#endif
    /* the game's own digits, the wumpas' and lives' counters' (their font
       has no '/': a slash of the digits' orange, outlined); our font until
       the level has them */
    {
        /* the level's, once found. Patch 71 (issue 2: back to the XMB after
           Tawna's bonus round): kept for this load of the level, not for its
           lid; back from a bonus round the level is loaded again and the
           font of before was somewhere else now (the box counter read it) */
        extern int c1_level_loads;
        static void *s_df; static int s_df_load = -1;
        void *font = C1_HudDigitsFont();
        if (font) { s_df = font; s_df_load = c1_level_loads; }
        else if (s_df_load == c1_level_loads) font = s_df;
        const float H = 17.0f;                   /* frame pixels high */
        float adv[32], total_w = 0, cx;
        int i, len = (int)strlen(buf), ok = font != 0;
#ifdef C1_HOSTTEST
        if (getenv("FONTDBG")) { static void *lf = (void*)1; if (lf != font) { printf("QT hud font %p\n", font); lf = font; } }
#endif
        texinfo info;
        int gw;
        for (i = 0; ok && i < len; i++) {
            if (buf[i] == '/') { adv[i] = H * 0.55f; }
            else if (C1_FontGlyph(font, buf[i], &info, &gw) && gw > 0) { adv[i] = H * gw / 400.0f; }
            else ok = 0;
            if (ok) total_w += adv[i];
        }
#ifdef C1_HOSTTEST
        if (getenv("FONTDBG")) { static int lo = -1; { texinfo t2; int w2 = -1, has = font ? C1_FontGlyph(font, 0x30, &t2, &w2) : -2; if (lo != ok * 100 + has) { printf("QT hud digits ok %d has %d w %d\n", ok, has, w2); lo = ok * 100 + has; } } }
#endif
        if (ok) {
            cx = 256.0f - total_w / 2;
            for (i = 0; i < len; i++) {
                if (buf[i] == '/') C1P_DrawSlash(cx + adv[i] * 0.5f, 14.0f + H / 2, H * 0.8f, n >= total);
                else if (C1_FontGlyph(font, buf[i], &info, &gw)) {
                    fvec uv[4];
                    int texid = TextureLoad(&info, &uv);
                    if (texid > 0)   /* square, as GoolTextStringTransform's 400 x 400 */
                        C1P_DrawGlyph(cx, 14.0f, cx + H, 14.0f + H, texid, uv,
                                      n >= total ? 90 : 128, 128, n >= total ? 90 : 128);
                }
                cx += adv[i];
            }
            return;
        }
    }
    w = (int)strlen(buf) * 8;
    x = 256.0f - w * px / 2;
    C1P_DrawTextScaled(x + 1, 17, buf, px, py, 0, 0, 0);          /* its shadow */
    if (n >= total) C1P_DrawTextScaled(x, 16, buf, px, py, 120, 255, 120);
    else C1P_DrawTextScaled(x, 16, buf, px, py, 255, 200, 40);
}
