/* c1_glue.c -- the game's platform functions for the headless stage.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Replaces src/pc/init.c, time.c, pad.c, gfx/gl.c and sound/ for stage 1:
 * no picture, no sound, a fixed 34 ticks per frame, scripted input. What the
 * game would draw (the primitives in the ordering table, the textures it
 * uploads, the title images) and the state of every object are hashed each
 * frame. The console and the PC (hosttest/) build this same file, so their
 * checkpoints must match line for line.
 *
 * Compiled with the game's headers (src/), never with PSL1GHT's.
 */

#include "common.h"
#include "ns.h"
#include "gool.h"
#include "gfx.h"
#include "formats/zdat.h"
#include "pc/init.h"
#include "pc/time.h"
#include "pc/pad.h"
#include "pc/gfx/gl.h"
#include "pc/gfx/tex.h"
#include "pc/sound/audio.h"
#include "pc/sound/midi.h"
#include "audio.h"
#include "globals.h"

#include "ps3_game.h"

gl_context context;
extern ns_struct ns;
extern int done, paused, use_cd;
extern rgb8 sky_color, next_sky_color;
extern gool_handle handles[8];
extern gool_object *objects;
extern void CoreLoop(lid_t lid);

static ticks_t ticks;
static int frame, max_frames, input_mode, demo_mode, every, verbose;
static c1_report_fn report;
static uint32_t run_hash = 2166136261u;
static int next_tex = 1;
static int dumping;      /* host: DUMP=<frame> prints every polygon and object */

static uint32_t H(uint32_t h, uint32_t v)
{
    int i;
    for (i = 0; i < 4; i++) { h = (h ^ (v & 0xFF)) * 16777619u; v >>= 8; }
    return h;
}
static uint32_t HF(uint32_t h, float f)
{
    union { float f; uint32_t u; } u;
    u.f = f;
    return H(h, u.u);
}

/* ---- textures: hashed by value (endian neutral), never drawn ---- */
static uint32_t tex_hash = 2166136261u;
static int tex_n;

static void HashWords(int id, int x, int y, int w, int h, uint8_t *b)
{
    uint32_t *p = (uint32_t *)b;
    int i;

    tex_n++;
    tex_hash = H(tex_hash, id); tex_hash = H(tex_hash, x); tex_hash = H(tex_hash, y);
    tex_hash = H(tex_hash, w);  tex_hash = H(tex_hash, h);
    if (p && w > 0 && h > 0 && w <= 2048 && h <= 2048)
        for (i = 0; i < w * h; i++) tex_hash = H(tex_hash, p[i]);
}
static int  TexCreate(dim2 d, uint8_t *b) { HashWords(next_tex, 0, 0, d.w, d.h, b); return next_tex++; }
static void TexDelete(int id) { (void)id; }
static void TexSub(int id, rect2 r, uint8_t *b) { HashWords(id, r.x, r.y, r.w, r.h, b); }

/* ---- pc/init.c, pc/time.c ---- */
int init(void)
{
    TexturesInit(TexCreate, TexDelete, TexSub, 16384);
    return SUCCESS;
}
int _kill(void) { return SUCCESS; }

void SetTicksElapsed(ticks_t t) { ticks = t; }
ticks_t GetTicksElapsed(void) { return ticks; }
ticks_t GetTicksMonotonic(void) { return ticks; }

/* ---- pc/gfx/gl.c ---- */
static void ResetPrims(void)
{
    prim_struct *l = (prim_struct *)context.ot;
    int i;

    context.prims_tail = context.prims_head;
    for (i = 0; i < 2048; i++, l++) { l->next = l + 1; l->type = 0; }
    ((prim_struct *)context.ot)[2047].next = 0;
}
int GLSetupPrims(void)
{
    if (!context.prims_head) context.prims_head = calloc(1, GL_PRIMS_CAPACITY);
    ResetPrims();
    return SUCCESS;
}
int GLKill(void) { return SUCCESS; }
void * P32 *GLGetPrimsTail(void) { return &context.prims_tail; }
void GLClear(void) { }
void GLDrawOverlay(int b) { (void)b; }
void GLDrawImage(dim2 *d, uint8_t *b, pnt2 *l) { HashWords(-1, l ? l->x : 0, l ? l->y : 0, d->w, d->h, b); }

static void HashPrims(int *count, uint32_t *hash)
{
    prim_struct *p = (prim_struct *)context.ot;
    uint32_t h = 2166136261u;
    int n = 0, i, j, nv, guard = 0, bk = -1;

    while (p && guard++ < 200000) {
        if (p >= (prim_struct *)context.ot && p < (prim_struct *)context.ot + 2048)
            bk = p - (prim_struct *)context.ot;
        if (p->type) {
            nv = p->type == 1 ? 3 : 4;
            for (i = 0; i < nv; i++) {
                vec *v; rgba *c; fvec *uv; int texid, flags;
                if (nv == 3) { poly3i *q = (poly3i *)p; v = &q->verts[i]; c = &q->colors[i]; uv = &q->uvs[i]; texid = q->texid; flags = q->flags; }
                else         { poly4i *q = (poly4i *)p; v = &q->verts[i]; c = &q->colors[i]; uv = &q->uvs[i]; texid = q->texid; flags = q->flags; }
#ifdef C1_HOSTTEST
                if (dumping)
                    printf("P %d v%d %d %d %d c %u %u %u t %d f %d uv %d %d b %d\n", n, i,
                           v->c[0], v->c[1], v->c[2], (unsigned)c->c[0] >> 24, (unsigned)c->c[1] >> 24,
                           (unsigned)c->c[2] >> 24, texid > 0, flags,
                           texid > 0 ? (int)(uv->x * 100000) : 0, texid > 0 ? (int)(uv->y * 100000) : 0, bk);
#endif
                for (j = 0; j < 3; j++) { h = H(h, v->c[j]); h = H(h, c->c[j]); }
                if (texid > 0) { h = HF(h, uv->x); h = HF(h, uv->y); }
                h = H(h, texid > 0);
                h = H(h, flags);
            }
            n++;
        }
        /* the ordering table links are 32-bit: everything lives below 4 GB */
        p = (prim_struct *)(uintptr_t)((uint32_t)p->next & ~3u);   /* p->next is a 32-bit pointer */
    }
    (void)bk;
    *count = n;
    *hash = h;
}

static void HashObj(gool_object *o, int *n, uint32_t *h, int depth)
{
    gool_object *c;
    int i;

    if (!o || depth > 32) return;
    if (o->handle.type == 1) {
        (*n)++;
        for (i = 0; i < 3; i++) {
            *h = H(*h, o->process.vectors.trans.c[i]);
            *h = H(*h, o->process.vectors.rot.c[i]);
            *h = H(*h, o->process.vectors.scale.c[i]);
        }
        *h = H(*h, o->process.size);
        *h = H(*h, o->process.status_a);
        *h = H(*h, o->process.status_b);
        *h = H(*h, o->process.anim_frame);
#ifdef C1_HOSTTEST
        if (dumping)
            printf("O %d %d %d %d size %d\n", (int)(o - objects), o->process.vectors.trans.c[0],
                   o->process.vectors.trans.c[1], o->process.vectors.trans.c[2], (int)o->process.size);
#endif
    }
    for (c = o->handle.type == 2 ? ((gool_handle *)o)->children : o->process.children; c; c = c->process.sibling)
        HashObj(c, n, h, depth + 1);
}

void GLUpdate(void)
{
    char line[160];
    int np, no = 0, i, lid;
    uint32_t hp, ho = 2166136261u;

    cur_display_flags = next_display_flags;
    sky_color = next_sky_color;
    AudioUpdate();
    ticks += 34;
    context.sync_stamp = ticks;
    context.draw_stamp = ticks;
    context.ticks_per_frame = 34;
    TexturesUpdate();
    if (ns.draw_skip_counter > 0) ns.draw_skip_counter--;
#ifdef C1_HOSTTEST
    { char *e = getenv("DUMP"); dumping = e && atoi(e) == frame; }
#endif
    HashPrims(&np, &hp);
    for (i = 0; i < 8; i++) {
        gool_object *c;
        int g = 0;
        for (c = handles[i].children; c && g++ < 128; c = c->process.sibling) HashObj(c, &no, &ho, 0);
    }
    lid = (int)ns.ldat->lid;
    if (verbose) {
        snprintf(line, sizeof(line), "F %d lid %d prims %d %08x objs %d %08x tex %d %08x pb %d",
                 frame, lid, np, (unsigned)hp, no, (unsigned)ho, tex_n, (unsigned)tex_hash, (int)pbak_state);
        report(line);
    }
    run_hash = H(run_hash, lid);   run_hash = H(run_hash, np); run_hash = H(run_hash, hp);
    run_hash = H(run_hash, no);    run_hash = H(run_hash, ho);
    run_hash = H(run_hash, tex_n); run_hash = H(run_hash, tex_hash);
    run_hash = H(run_hash, pbak_state);
    ResetPrims();
    if (fade_counter) fade_counter = 0;
    ++frame;
    if (frame >= max_frames) {
        snprintf(line, sizeof(line), "E %d lid %d %08x", frame, lid, (unsigned)run_hash);
        report(line);
        done = 1;
    }
    else if (every > 0 && frame % every == 0) {
        snprintf(line, sizeof(line), "C %d lid %d %08x", frame, lid, (unsigned)run_hash);
        report(line);
    }
    if (C1_FrameHook(frame, max_frames)) {
        snprintf(line, sizeof(line), "Q %d lid %d %08x (stopped)", frame, lid, (unsigned)run_hash);
        report(line);
        done = 1;
    }
}

/* ---- pc/pad.c: scripted input ---- */
uint32_t SwPadRead(int idx)
{
    uint32_t b = 0;

    /* pad 1 goes in the high half, as in pc/pad.c (PadUpdate shifts it down) */
    if (idx != 0 || !input_mode || frame <= 60) return 0;
    if (input_mode > 0) return frame % input_mode < 2 ? PAD_CROSS << 16 : 0;
    /* walk forward, strafe now and then, jump and spin */
    b = PAD_UP;
    if (frame % 200 > 150) b |= (frame / 200) & 1 ? PAD_RIGHT : PAD_LEFT;
    if (frame % 45 < 3) b |= PAD_CROSS;
    if (frame % 70 < 3) b |= PAD_SQUARE;
    return b << 16;
}

/* ---- pc/sound: silent for now ---- */
void SwAudioInit(void) { }
void SwAudioKill(void) { }
void SwSetMVol(uint32_t v) { (void)v; }
void SwLoadSample(int i, uint8_t *d, size_t s) { (void)i; (void)d; (void)s; }
void SwUnloadSample(int i) { (void)i; }
void SwNoteOn(int i) { (void)i; }
void SwNoteOff(int i) { (void)i; }
void SwVoiceSetVolume(int i, uint32_t l, uint32_t r) { (void)i; (void)l; (void)r; }
void SwVoiceSetPitch(int i, uint32_t p) { (void)i; (void)p; }
void SwGetAllKeysStatus(uint8_t *s) { memset(s, 0, 24); }
void SwVoiceSetCallback(int i, svoice_callback_t c) { (void)i; (void)c; }
void SwVoiceSetGain(int i, float g) { (void)i; (void)g; }
void SwMidiInit(void) { }
void SwMidiKill(void) { }
int16_t SwSepOpen(uint8_t *s, int v, int c) { (void)s; (void)v; (void)c; return 0; }
void SwSepClose(void) { }
void SwSepSetVol(int a, int b, uint32_t c, uint32_t d) { (void)a; (void)b; (void)c; (void)d; }
void SwSepPlay(int a, int b, int c, int d) { (void)a; (void)b; (void)c; (void)d; }
void SwSepStop(int a, int b) { (void)a; (void)b; }
void SwSepPause(int a, int b) { (void)a; (void)b; }
void SwSepReplay(int a, int b) { (void)a; (void)b; }
void SwSepSetCrescendo(int a, int b, uint32_t c, int d) { (void)a; (void)b; (void)c; (void)d; }
void SwSepSetDecrescendo(int a, int b, uint32_t c, int d) { (void)a; (void)b; (void)c; (void)d; }
void SwMidiProcess(int c, float a[2], float f, int l, int16_t *d) { (void)c; (void)a; (void)f; (void)l; (void)d; }

/* ---- demo runs: enter the level as if coming from the main menu, which
 * makes LdatInit pick a playback demo (linked with --wrap=NSInit) ---- */
void __real_NSInit(ns_struct *nss, uint32_t lid);
void __wrap_NSInit(ns_struct *nss, uint32_t lid)
{
    if (demo_mode) game_state = GAME_STATE_TITLE;
    __real_NSInit(nss, lid);
}

int C1_RunHeadless(const c1_run_t *run, c1_report_fn fn, int every_n, int verbose_on)
{
    report = fn;
    every = every_n;
    verbose = verbose_on;
    max_frames = run->frames > 0 ? run->frames : 1;
    input_mode = run->input;
    demo_mode = run->demo;
    use_cd = 0;
    init();
    CoreLoop((lid_t)run->lid);
    _kill();
    return frame;
}
