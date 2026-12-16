/* c1_glue.c -- the game's platform functions.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Replaces src/pc/init.c, time.c, pad.c, gfx/gl.c and sound/. Two modes:
 *
 *   play (C1_RunGame)      the real game: real time, the pad, the picture
 *                          through c1_play.c and the RSX backend.
 *   test (C1_RunHeadless)  no picture, a fixed 34 ticks per frame, scripted
 *                          input. What the game would draw (the ordering
 *                          table, the textures, the title images, the sky
 *                          and the fades) and every object are hashed each
 *                          frame. The console and the PC (hosttest/) build
 *                          this same file, so their checkpoints must match
 *                          line for line.
 *
 * GLUpdate is upstream's gl.c GLUpdate for both: the frame timing (30 fps,
 * or 60 with the extensions' fps_mode 1), the playback demos' clock, the
 * fades and the black bars run the same way; only the drawing differs.
 *
 * No sound yet. Compiled with the game's headers (src/), never with PSL1GHT's.
 */

#if defined(C1_HOSTTEST) && defined(__has_include)
#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>   /* PROFFRAME */
#endif
#endif
#ifndef CALLGRIND_TOGGLE_COLLECT
#define CALLGRIND_START_INSTRUMENTATION
#define CALLGRIND_TOGGLE_COLLECT
#endif
#include "common.h"
#include "ns.h"
#include "math.h"
#include "pad.h"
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
#include "pbak.h"
#include "globals.h"
#ifdef CFLAGS_EXTENSIONS
#include "ext/ext.h"
#endif

#include "ps3_game.h"
#include "ps3_draw.h"
#include "pc/gfx/c1_diag.h"

gl_context context;
extern ns_struct ns;
extern int done, paused, use_cd;
extern pad pads[2];
extern rgb8 sky_color, next_sky_color;
extern gool_handle handles[8];
extern gool_object *objects;
extern int draw_count;
extern eid_t insts[8];
extern page_struct texture_pages[16];
extern entry *cur_zone;
extern int32_t cur_progress;              /* the camera's along its path (level.c) */
extern pbak_frame *cur_pbak_frame;
extern void CoreLoop(lid_t lid);

/* c1_play.c */
void C1P_DrawOT(void);
void C1P_FrameDrawn(void);
void C1P_DrawRect(int x, int y, int w, int h, int r, int g, int b);
void C1P_DrawOverlay(int brightness);
void C1P_DrawText(int x, int y, const char *str, int r, int g, int b);
void C1P_Clear(void);
void C1P_DrawImage(dim2 *dim, uint8_t *buf, pnt2 *loc);

static int s_play;       /* 1: the real game, 0: the headless test */
static ticks_t s_tick_base;

static ticks_t ticks;
/* the fill (16:9 sides) for tests, with logs.txt: Select + Triangle (main.c):
   0 as set, 1 off, 2 the zone's own worlds, 3 and its neighbours, 4 and theirs */
int c1_fill_mode = 0;
static int s_stalls = 0;                      /* [perf]: frames that stalled the clock */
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
#ifdef C1_HOSTTEST
void C1R_Tex(int id, int x, int y, int w, int h, const uint32_t *pix, int create);   /* raster.c */
int C1R_On(void); void C1R_Write(int frame);
#endif
static int TexCreate(dim2 d, uint8_t *b)
{
    if (s_play) return PS3_Rsx_TexCreate(d.w, d.h, (const uint32_t *)b);
#ifdef C1_HOSTTEST
    C1R_Tex(next_tex, 0, 0, d.w, d.h, (const uint32_t *)b, 1);
#endif
    HashWords(next_tex, 0, 0, d.w, d.h, b);
    return next_tex++;
}
static void TexDelete(int id)
{
    if (s_play) PS3_Rsx_TexDelete(id);
}
static void TexSub(int id, rect2 r, uint8_t *b)
{
    extern int c1_tex_sync;              /* tex.c (patch 63) */
    static int all = -1;                 /* texsync.txt: every write waits for the RSX, as before patch 63 */
    if (all < 0 && s_play) {
        all = C1_FlagFile("texsync.txt");
        if (all) C1_Log("[rsx] texsync.txt: every texture write waits for the RSX (as before patch 63)");
    }
    if (s_play) PS3_Rsx_TexSub(id, r.x, r.y, r.w, r.h, (const uint32_t *)b, c1_tex_sync || all > 0);
    else HashWords(id, r.x, r.y, r.w, r.h, b);
#ifdef C1_HOSTTEST
    if (!s_play) C1R_Tex(id, r.x, r.y, r.w, r.h, (const uint32_t *)b, 0);
#endif
}

/* ---- pc/init.c, pc/time.c ---- */
/* pc/init.c init(), without SDL: the two joypads (without PadInit the game
 * reads no pad at all), the clock, the textures (GLInit), the random seed
 * and the empty instrument and texture page slots. */
int init(void)
{
    int i;

    PadInit(2);
    SetTicksElapsed(0);
    /* 4096 is the RSX's largest texture and the height of tex.c's shared
     * atlas (2048x4096): both modes take the shared atlas path. */
    TexturesInit(TexCreate, TexDelete, TexSub, s_play ? 4096 : 16384);
    sranda2();
    for (i = 1; i < 4; i++)
        insts[i] = EID_NONE;
    for (i = 0; i < 16; i++)
        texture_pages[i].eid = EID_NONE;
    ns.draw_skip_counter = 0;
    return SUCCESS;
}
int _kill(void) { return SUCCESS; }

/* A tick is 963765 ns (pc/time.c): 34 ticks are one PSX frame at 30 fps. */
#if defined(CFLAGS_EXTENSIONS) && !defined(C1_PSX_EXACT)
static ticks_t RealTicks(void) { return (double)C1_TimeUs() * (1000.0 / 963765.0); }
#else
static ticks_t RealTicks(void) { return (ticks_t)(C1_TimeUs() * 1000ull / 963765ull); }
#endif

void SetTicksElapsed(ticks_t t)
{
    if (s_play) s_tick_base = RealTicks() - t;
    else ticks = t;
}
ticks_t GetTicksElapsed(void) { return s_play ? RealTicks() - s_tick_base : ticks; }
ticks_t GetTicksMonotonic(void) { return s_play ? RealTicks() : ticks; }

/* ---- pc/gfx/gl.c ---- */
/* With the render thread (ps3_rsx.c) the frame just queued is drawn from
 * its primitives while the game makes the next one's: two buffers, and one
 * is used again only once the frame before is drawn. */
static void *s_prims[2];
static int s_prims_cur = 0;

static void ResetPrims(void)
{
    prim_struct *l = (prim_struct *)context.ot;
    int i;

    extern int c1_xf_n;

    if (s_play && PS3_Rsx_ThreadOn()) {
        if (!s_prims[1]) s_prims[1] = calloc(1, GL_PRIMS_CAPACITY);
        PS3_Rsx_WaitFrames(0);                    /* the frame before, done */
        if (s_prims[1] && s_prims[0]) {
            s_prims_cur ^= 1;
            context.prims_head = s_prims[s_prims_cur];
        }
    }
    context.prims_tail = context.prims_head;
    c1_xf_n = 2;                                  /* soft.c's GPU transforms */
    for (i = 0; i < 2048; i++, l++) { l->next = l + 1; l->type = 0; }
    ((prim_struct *)context.ot)[2047].next = 0;
}
int GLSetupPrims(void)
{
    if (!context.prims_head) {
        context.prims_head = s_prims[0] = calloc(1, GL_PRIMS_CAPACITY);
    }
    ResetPrims();
    return SUCCESS;
}
int GLKill(void) { return SUCCESS; }
void * P32 *GLGetPrimsTail(void) { return &context.prims_tail; }

void GLClear(void)
{
    zone_header *header;

    if (s_play) { C1P_Clear(); return; }
    /* test: what the sky and ground fill would use */
    tex_hash = H(tex_hash, 0xC1EA0000u | (cur_display_flags & 0x82000));
    if (!(cur_display_flags & 0x80000) && cur_zone && (cur_display_flags & 0x2000)) {
        header = (zone_header *)cur_zone->items[0];
        tex_hash = H(tex_hash, header->sky_color_fill_height);
        tex_hash = H(tex_hash, sky_color.r | (sky_color.g << 8) | (sky_color.b << 16));
        tex_hash = H(tex_hash, header->ground_color.r | (header->ground_color.g << 8) |
                               (header->ground_color.b << 16));
    }
}

void GLDrawOverlay(int b)
{
    if (s_play) C1P_DrawOverlay(b);
    else if (b) tex_hash = H(tex_hash, 0x0FAD0000u | (uint32_t)b);
}

void GLDrawImage(dim2 *d, uint8_t *b, pnt2 *l)
{
    if (s_play) C1P_DrawImage(d, b, l);
    else HashWords(-1, l ? l->x : 0, l ? l->y : 0, d->w, d->h, b);
}

/* gl.c GLRoundTicks */
static ticks_t RoundTicks(ticks_t t)
{
#ifdef CFLAGS_EXTENSIONS
    if (ext_config.fps_mode) return t;
#endif
    if (t < 0)  return 34;
    if (t < 19) return 17;    /* 1/2 frame */
    if (t < 36) return 34;    /* 1 frame */
    if (t < 53) return 51;    /* 1 1/2 frames */
    return t;
}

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
                if (dumping && i == 0) {
                    extern void *c1_fillprims[]; extern int c1_fillprims_n; int k, fl = 0;
                    for (k = 0; k < c1_fillprims_n; k++)
                        if ((char *)c1_fillprims[k] == (char *)p) { fl = 2; break; }    /* a list polygon */
                        else if ((char *)c1_fillprims[k] == (char *)p + 1) { fl = 1; break; }  /* a fill one */
                    printf("Q %d fill %d\n", n, fl);
                }
                if (dumping)
                    printf("P %d v%d %d %d %d c %u %u %u t %d f %d uv %d %d b %d\n", n, i,
                           v->c[0], v->c[1], v->c[2], (unsigned)c->c[0] >> 24, (unsigned)c->c[1] >> 24,
                           (unsigned)c->c[2] >> 24, texid > 0, flags,
                           texid > 0 ? (int)(uv->x * 100000) : 0, texid > 0 ? (int)(uv->y * 100000) : 0, bk);
#endif
#ifdef C1_HOSTTEST
                /* PRIMSIG=1: all but the vertices and the GPU transform, the
                   same with either renderer (GPU=1 or not) */
                { static int sig = -1;
                  if (sig < 0) sig = getenv("PRIMSIG") && atoi(getenv("PRIMSIG"));
                  if (sig) {
                      for (j = 0; j < 3; j++) h = H(h, c->c[j]);
                      if (texid > 0) { h = HF(h, uv->x); h = HF(h, uv->y); }
                      h = H(h, texid > 0);
                      h = H(h, flags & 0x7FFF);
                      continue;
                  } }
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

#ifdef C1_HOSTTEST
/* CRASHLOG=2: the 2D objects (the HUD, what flies to it) */
static void Obj2D(gool_object *o, int h, int depth)
{
    gool_object *c;
    if (!o || depth > 32) return;
    if (o->handle.type == 1) {
        unsigned cat = ((gool_header *)o->global->items[0])->category;
        if ((o->process.status_b & 0x200200) || cat == 0x200)
            printf("O %d h %d cat %x sb %08x sa %08x t %d %d %d id %d\n", frame, h, cat,
                   (unsigned)o->process.status_b, (unsigned)o->process.status_a,
                   (int)o->process.trans.x, (int)o->process.trans.y, (int)o->process.trans.z,
                   (int)(o - objects));
    }
    for (c = o->handle.type == 2 ? ((gool_handle *)o)->children : o->process.children; c; c = c->process.sibling)
        Obj2D(c, h, depth + 1);
}
#endif

/* ---- sound: c1_sound.c. The test hashes what the sound code is given
 * and makes (exactly: the SoundFont and MIDI built from the disc, the
 * decoded samples, the effects mix); the music synthesizer's output is
 * floating point through libm and is compared apart (hosttest AUDIO_DUMP). */
static uint32_t snd_hash = 2166136261u;

void C1_TestHash(uint32_t tag, const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t i;

    if (s_play) return;
    snd_hash = H(snd_hash, tag);
    snd_hash = H(snd_hash, (uint32_t)bytes);
    for (i = 0; i < bytes; i++) snd_hash = (snd_hash ^ p[i]) * 16777619u;
}

void C1_TestHash16(uint32_t tag, const int16_t *data, size_t count)
{
    size_t i;

    if (s_play) return;
    snd_hash = H(snd_hash, tag);
    snd_hash = H(snd_hash, (uint32_t)count);
    for (i = 0; i < count; i++) snd_hash = H(snd_hash, (uint16_t)data[i]);   /* values: endian neutral */
}

static void TestAudioFrame(void)
{
    static int16_t pcm[C1_AUDIO_RATE / 30 * 2];
    int frames = C1_AUDIO_RATE / 30, i, music = 0;
#ifdef C1_HOSTTEST
    static FILE *dump;
    char *e = getenv("AUDIO_DUMP");
    if (e && !dump) dump = fopen(e, "wb");
    music = dump != NULL;
#endif
    C1_AudioLock();
    C1_AudioMix(pcm, frames, music);
    C1_AudioUnlock();
#ifdef C1_HOSTTEST
    if (dump) fwrite(pcm, 2, frames * 2, dump);   /* native int16 */
#endif
    for (i = 0; i < frames * 2; i++) snd_hash = H(snd_hash, (uint16_t)pcm[i]);
}

/* gl.c GLTickMult, GLWaitTime, GLDrawTick, GLFadeStep: at 30 fps (fps_mode
 * 0, target 30.5) one PSX frame per frame, as without the extensions; at 60
 * (fps_mode 1) half of one, the remainders carried over */
#ifdef CFLAGS_EXTENSIONS
static double TickMult(void) { return 30.5 / ext_config.target_fps; }
static ticks_t WaitTime(void) { return 34.0 * TickMult(); }
static void DrawTick(void)
{
    if ((int)hq.draw_count != draw_count) hq.draw_count = draw_count;
    hq.draw_count += TickMult();
    draw_count = (int)hq.draw_count;
}
/* the fades: at 60 fps half a step per frame, exactly (gl.c's 30.5 / 60
 * overshot 0 and the fade went on back and forth, then stayed black) */
static int FadeStep(void)
{
    int step;
    if (!ext_config.fps_mode) { hq.fade_rem = 0; return fade_step; }
    hq.fade_rem += fade_step * 0.5;
    step = (int)hq.fade_rem;
    hq.fade_rem -= step;
    return step;
}
static int Fps60(void) { return ext_config.fps_mode != 0; }
#else
static ticks_t WaitTime(void) { return 34; }
static void DrawTick(void) { draw_count++; }
static int FadeStep(void) { return fade_step; }
static int Fps60(void) { return 0; }
#endif

/* 60 fps: the Options (play), FPS60=1 (hosttest); not in the demos */
static int s_fps60_test, s_wide_test, s_gpu_test;

/* Patch 63: at 60 fps the game's clock steps on the screen's vblanks, 17
 * ticks a vblank (34 every two, the PSX's 30 fps step), not by the real
 * clock. A tick is a whole number (C1_PSX_EXACT) and a vblank is 17.31 of
 * them: by the real clock each frame was 16, 17, 18 or 19 ticks as the
 * frame happened to start (the sleep, the render thread), so the objects
 * and the camera moved unevenly at a steady 60 (the steps scaled by
 * ticks_per_frame), the models' in-between frames came at uneven points
 * and the 30 Hz objects (C1_Run30: "just crossed a multiple of 34") now
 * and then updated twice in a row or skipped one. Now: 17 a frame shown for
 * one vblank, 34 after a frame the screen missed (two vblanks), the time
 * the frames really took counted in vblanks with what is left over carried
 * (a frame that starts late and one that starts early are one each). The
 * same speed as 30 fps (before, 60 ran 1.8% faster: the real clock). Only
 * with a measured 60 Hz output (ps3_video.c); 50 Hz as before. */
extern double PS3_Video_VblankUs(void);
static unsigned long long s_vb_last = 0;
static double s_vb_owed = 0.0;
static int s_grid = 0;                    /* the last frame's clock was the vblanks' */

static int GridOk(void)
{
    double per = PS3_Video_VblankUs();
    return per > 15500.0 && per < 17800.0;
}

/* the vblanks since the last frame's start (1..4); 0: a stall (more) */
static int VblankSteps(void)
{
    unsigned long long now = C1_TimeUs();
    double per = PS3_Video_VblankUs();
    int n;

    if (!s_vb_last || now < s_vb_last) { s_vb_last = now; s_vb_owed = 0.0; return 1; }
    s_vb_owed += (double)(now - s_vb_last) / per;
    s_vb_last = now;
    n = (int)(s_vb_owed + 0.5);
    if (n > 4) { s_vb_owed = 0.0; return 0; }
    if (n < 1) n = 1;
    s_vb_owed -= n;
    if (s_vb_owed < -0.5) s_vb_owed = -0.5;
    return n;
}

static void FrameRate(void)
{
#ifdef C1_HOSTTEST
    static int init;
    if (!init) {
        char *e = getenv("FPS60"), *w = getenv("WIDE"), *g = getenv("GPU");
        s_fps60_test = e && atoi(e);
        s_wide_test = w && atoi(w);
        s_gpu_test = g && atoi(g);
        init = 1;
    }
#endif
#ifdef CFLAGS_EXTENSIONS
    /* the demos play recorded PSX frames, one per frame: at 30 */
    int want = (s_play ? C1_MenuFps60() : s_fps60_test) && pbak_state == 0;
    ext_config.fps_mode = want ? 1 : 0;
    ext_config.target_fps = want ? 60.0 : 30.5;
#endif
    /* soft.c: the zone's polygons at the edges of the view, which its list
       (the PSX's 4:3, at the path's points) leaves out: at 16:9 and 60 fps */
    {
        extern int c1_world_fill, c1_view_half_w, c1_view_half_h, c1_gpu;
        extern float c1_ot_zoom;
        /* the renderer: GPU (the RSX transforms the vertices) or PSX (soft.c,
           the CPU); the Options, L3 with logs.txt (main.c); GPU=1 (hosttest) */
        c1_gpu = s_play ? C1_MenuGpu() : s_gpu_test;
        int wide = s_play ? C1_MenuWide() : s_wide_test;
        /* 16:9 narrowed: 0 the whole 16:9 view .. 10 as wide as 4:3's (the
           picture 4/3 bigger, its top and bottom past the screen) */
        /* only in the levels: not the title, the map, the menus, the level's
           end screen, the intro and the ending */
        int lvl = ns.ldat && ns.ldat->lid != LID_TITLE && ns.ldat->lid != LID_LEVELEND
                  && ns.ldat->lid != LID_INTRO && ns.ldat->lid != LID_GAMEWIN;
        /* the island map (the title's level, title_state 15): the fill too,
           not the narrowing (patch 30 left it out with the title's logo) */
        int map = ns.ldat && ns.ldat->lid == LID_TITLE && title_state == 15;
#ifdef C1_HOSTTEST
        float z = wide && (lvl || map) ? 1.0f + (float)(s_play ? C1_MenuWideFov() : (getenv("WIDEFOV") ? atoi(getenv("WIDEFOV")) : 0)) / 30.0f : 1.0f;
#else
        /* the map narrowed too since patch 50: the whole 16:9 of it was the
           fill's heaviest (6 to 12 ms a frame, patch 49's log) */
        float z = wide && (lvl || map) ? 1.0f + (float)(s_play ? C1_MenuWideFov() : 0) / 30.0f : 1.0f;
#endif
        { extern int c1_hud_wide; c1_hud_wide = wide && lvl; }   /* gool.c: the counters at the 16:9 sides */
        c1_ot_zoom = z;
        /* the fill only in a level's play (the title, the map, the level's
           end are not: the title's logo was drawn twice) */
        c1_world_fill = (wide || ext_config.fps_mode) && (lvl || map);
        if (c1_fill_mode == 1) c1_world_fill = 0;
        /* the fill depth-tested (c1_play.c's ot_draw): shown only where
           nothing of the PSX's list is nearer */
        {
            extern int c1_depth_on, c1_diag_nodepth;
            c1_depth_on = c1_world_fill && !c1_diag_nodepth;
        }
        /* 16:9: the fill also takes the neighbours' neighbours' worlds that
           are in memory (the wider view sees further into the next areas) */
        {
            extern int c1_fill_depth;
#ifdef C1_HOSTTEST
            static int fd = -1;
            if (fd < 0) fd = getenv("FILLDEPTH") ? atoi(getenv("FILLDEPTH")) : 0;
            c1_fill_depth = fd ? fd : (wide && (lvl || map) ? 2 : 1);
#else
            c1_fill_depth = wide && (lvl || map) ? 2 : 1;
#endif
            if (c1_fill_mode >= 2) c1_fill_depth = c1_fill_mode - 2;
#ifdef C1_HOSTTEST
            { static int fm = -1; if (fm < 0) fm = getenv("FILLMODE") ? atoi(getenv("FILLMODE")) : 0;
              if (fm) c1_fill_mode = fm;
              { extern int c1_diag_view; if (getenv("DIAGVIEW")) c1_diag_view = atoi(getenv("DIAGVIEW")); } }
#endif
            { extern int c1_fill_all, c1_fill_noband, c1_fill_lists, c1_fill_inopq, c1_fill_testff;
              /* patch 39: every zone reachable in memory (patch 38's test),
                 unless Select+L2 asks for the lists' margin; the test (5)
                 also without the 4:3 band */
              c1_fill_all = c1_fill_lists == 0;
              /* patch 60: 16:9's default as the test's (everything, no
                 4:3 band; Ren: the sides right with it), inside the 4:3
                 view the opaque polygons only, the list's see-through
                 marks kept (c1_play.c): the plants */
              /* patch 61: off again (the fill by depth over the list's own
                 picture, inside the 4:3 view: patch 60's video 37); the
                 sides and the 4:3 edges' band instead (c1_fill_band) */
              c1_fill_inopq = 0;
#ifdef C1_HOSTTEST
              if (getenv("INOPQ") && c1_fill_mode == 0 && wide) c1_fill_inopq = 1;
#endif
              c1_fill_noband = c1_fill_mode == 5 || c1_fill_inopq;
              /* patch 61: 4:3 its own rules (Ren: 16:9's changes reached
                 it): the edges' band as at the 16:9 sides, none of the
                 16:9 fill's (all zones, the sides), the sky the PSX culls
                 not drawn (soft.c) */
              { extern int c1_fill_band, c1_fill_43; static int fb = -1;
                if (fb < 0) fb = c1_fill_band;
                c1_fill_band = c1_fill_mode == 0 ? fb : 0;
                c1_fill_43 = !wide;
#ifdef C1_HOSTTEST
                if (getenv("FILLBANDCLR")) c1_fill_band = atoi(getenv("FILLBANDCLR"));
                if (getenv("SKY43")) c1_fill_43 = 0;
#endif
              }
              c1_fill_testff = c1_fill_mode == 5;
              if ((c1_fill_mode == 0 && wide) || c1_fill_mode == 5) c1_fill_depth = 31; }
#ifdef C1_HOSTTEST
            { extern int c1_fill_inmargin; static int im = -1;
              if (im < 0) im = getenv("FILLINMARGIN") ? atoi(getenv("FILLINMARGIN")) : 4;
              c1_fill_inmargin = im; }
            { extern int c1_fill_noworldout; static int nw = -1;
              if (nw < 0) nw = getenv("NOWORLDOUT") ? atoi(getenv("NOWORLDOUT")) : 0;
              c1_fill_noworldout = nw; }
            { extern int c1_fill_inband; static int ib = -1;
              if (ib < 0) ib = getenv("FILLINBAND") ? atoi(getenv("FILLINBAND")) : 0;
              c1_fill_inband = ib; }
#endif
        }
        c1_view_half_w = (int)((wide ? 342 : 256) / z) + 1;
        c1_view_half_h = (int)(120 / z) + 1;
    }
}

/* The 16:9 fill's diagnostics (soft.c counts them in c1_diag; logs.txt):
 * a [zone] line when the zone changes, a [fill] line every 600 frames of
 * fill, the frame's whole state with Select+R1 ([dump]), and with the tint
 * view on (Select+L1) three lines of it on the screen. */
/* soft.c: the player's position (Crash's depth: the fill leaves out the
 * walls in front of him) */
int C1_CrashTrans(vec *out)
{
    extern gool_object *crash;
    if (!crash) return 0;
    *out = crash->trans;
    return 1;
}

static void eid_name(uint32_t eid, char *out, size_t n)
{
    snprintf(out, n, "%s", eid ? NSEIDToString(eid) : "-");
}

static void DiagFrame(void)
{
    extern int c1_diag_view, c1_diag_nodepth, c1_diag_dump, c1_fill_inband, c1_gpu, c1_relax_cull, c1_fill_front, c1_fill_lists, c1_fill_over;
    extern float c1_ot_zoom;
    static uint32_t last_zone = 0;
    static int n = 0, maxfill = 0, maxhits = 0;
    static double s_list, s_fill[4], s_near[4], s_dv, s_db, s_dt, s_df, s_dc, s_nb, s_wo;
    static double s_lc, s_rl[4], s_fr, s_mg;
    const c1_diag_t *d = &c1_diag;
    char zn[16], a[16], b[16], line[96];
    int i, fill = d->drawn[1] + d->drawn[2] + d->drawn[3];

    if (!C1_LogOn()) return;
    if (d->zone && d->zone != last_zone) {           /* a new zone */
        char nbs[160];
        size_t o = 0;
        nbs[0] = 0;
        for (i = 0; i < d->zone_nbs && i < 8; i++) {
            eid_name(d->nbz[i], a, sizeof(a));
            o += (size_t)snprintf(nbs + o, sizeof(nbs) - o, " %s", d->nbz[i] ? a : "(out)");
            if (o >= sizeof(nbs)) break;
        }
        eid_name(d->zone, zn, sizeof(zn));
        C1_Log("[zone] %s (lid %02x): %d worlds, %d neighbours (%d in memory):%s; fill %s, %d of their worlds; %d zones reached in memory, %d links to zones not in memory",
               zn, ns.ldat ? (int)ns.ldat->lid : -1, d->zone_worlds, d->zone_nbs, d->zone_nbs_in, nbs,
               d->on ? "on" : "off", d->nb_n, d->zones_in, d->zones_out);
        last_zone = d->zone;
    }
    if (d->on) {
        n++;
        s_list += d->list;
        for (i = 0; i < 4; i++) { s_fill[i] += d->drawn[i]; s_near[i] += d->nears[i]; }
        s_dv += d->drop_view; s_db += d->drop_back; s_dt += d->drop_tex; s_df += d->drop_fog; s_dc += d->drop_cull;
        s_nb += d->nb_n; s_wo += d->worlds_out;
        s_lc += d->list_cull; s_fr += d->drop_front; s_mg += d->margin;
        for (i = 0; i < 4; i++) s_rl[i] += d->relaxed[i];
        if (fill > maxfill) maxfill = fill;
        maxhits += d->max_hit;
        if (n == 600) {
            C1_Log("[fill] 600 frames, per frame: list %.0f (PSX-culled %.0f, drawn anyway %.0f); fill zone %.0f + neighbours %.0f + theirs %.0f (max %d, cap hit %d)",
                   s_list / n, s_lc / n, s_rl[0] / n, s_fill[1] / n, s_fill[2] / n, s_fill[3] / n, maxfill, maxhits);
            C1_Log("[fill]   fill drawn though PSX-culled %.0f %.0f %.0f; near the camera %.1f %.1f %.1f; dropped: off view %.0f, backs %.0f, texture out %.0f, fog %.0f, culled %.0f, walls in front of Crash %.0f",
                   s_rl[1] / n, s_rl[2] / n, s_rl[3] / n, s_near[1] / n, s_near[2] / n, s_near[3] / n,
                   s_dv / n, s_db / n, s_dt / n, s_df / n, s_dc / n, s_fr / n);
            C1_Log("[fill]   %.1f neighbour worlds (%.1f more left out whole: past the far plane or off the view); zone fill: %s %d (margin %.0f polygons); depth test %s, PSX cull relaxed %s, fill %s",
                   s_nb / n, s_wo / n, c1_fill_lists ? "the lists of points each way:" : "all its geometry", c1_fill_lists, s_mg / n,
                   c1_diag_nodepth ? "off" : "on", c1_relax_cull ? "on" : "off", c1_fill_over ? "over the list at the sides" : "only where the list drew nothing");
            n = 0; maxfill = 0; maxhits = 0;
            s_list = s_dv = s_db = s_dt = s_df = s_dc = s_nb = s_lc = s_fr = s_mg = s_wo = 0;
            for (i = 0; i < 4; i++) s_fill[i] = s_near[i] = s_rl[i] = 0;
        }
    }
    if (c1_diag_dump) {                              /* Select+R1 */
        c1_diag_dump = 0;
        eid_name(d->zone, zn, sizeof(zn));
        C1_Log("[dump] lid %02x zone %s progress %d; camera at %d %d %d, angles %d %d %d; %s renderer, zoom %.3f; fill %s, depth test %s, inside the 4:3 %s",
               ns.ldat ? (int)ns.ldat->lid : -1, zn, (int)cur_progress,
               (int)cam_trans.x, (int)cam_trans.y, (int)cam_trans.z, (int)cam_rot.x, (int)cam_rot.y, (int)cam_rot.z,
               c1_gpu ? "GPU" : "PSX", c1_ot_zoom, d->on ? "on" : "off",
               c1_diag_nodepth ? "off" : "on", c1_fill_inband ? "on" : "off");
        { extern int c1_truez;
        C1_Log("[dump] %d zones reached in memory (%d links to zones not in memory), %d worlds of theirs; fill test (everything) %s; shades by depth %s",
               d->zones_in, d->zones_out, d->nb_n, c1_fill_mode == 5 ? "on" : "off", c1_truez ? "on" : "off (the PSX's order)"); }
        C1_Log("[dump] list %d (drawn %d, near %d, PSX-culled %d, drawn anyway %d); fill zone %d (near %d), neighbours %d (near %d), theirs %d (near %d)%s",
               d->list, d->drawn[0], d->nears[0], d->list_cull, d->relaxed[0], d->drawn[1], d->nears[1],
               d->drawn[2], d->nears[2], d->drawn[3], d->nears[3], d->max_hit ? " CAP HIT" : "");
        C1_Log("[dump] fill drawn though PSX-culled %d %d %d; dropped: off view %d, backs %d, texture out %d, fog %d, culled %d, walls in front of Crash %d; Crash at depth %d; margin %d polygons (%d points each way)",
               d->relaxed[1], d->relaxed[2], d->relaxed[3], d->drop_view, d->drop_back, d->drop_tex,
               d->drop_fog, d->drop_cull, d->drop_front, d->crash_z, d->margin, c1_fill_lists);
        for (i = 0; i < d->nb_n; i++) {
            const c1_diag_nb_t *w = &d->nb[i];
            eid_name(w->eid, a, sizeof(a));
            eid_name(w->zone, b, sizeof(b));
            C1_Log("[dump] world %s of zone %s (%s): at %d %d %d from the camera; %d polygons, %d drawn (%d near), depth %d..%d",
                   a, b, w->depth >= 2 ? "neighbours' neighbour" : "neighbour",
                   (int)w->tx, (int)w->ty, (int)w->tz, w->polys, w->drawn, w->nears, w->zmin, w->zmax);
        }
        /* the 2D objects and the HUD's shown now (a pickup stuck on the
           screen: which one, where), and the picture itself */
        {
            extern gool_object *objects; extern gool_handle free_objects;
            extern const char *C1_UsrDir(void);
            extern void PS3_Video_RequestShot(const char *path);
            static int shot = 0;
            char path[300];
            for (i = 0; i < 96; i++) {
                gool_object *o = &objects[i];
                gool_header *gh;
                if (o->parent == (gool_object *)&free_objects || !o->global) continue;
                gh = (gool_header *)o->global->items[0];
                {   extern char *NSEIDToString(eid_t);
                    C1_Log("[dump] object %d %s: type %d subtype %d category %x state %d%s%s, at %d %d %d (pixels %d %d), status %x %x %x, parent %d",
                       i, NSEIDToString(o->global->eid), (int)gh->type, (int)o->subtype, (unsigned)gh->category, (int)o->state,
                       (o->status_b & GOOL_FLAG_2D) ? ", 2D" : "", (o->status_b & GOOL_FLAG_INVISIBLE) ? ", invisible" : "",
                       (int)o->trans.x, (int)o->trans.y, (int)o->trans.z, (int)(o->trans.x >> 8), (int)(o->trans.y >> 8),
                       (unsigned)o->status_a, (unsigned)o->status_b, (unsigned)o->status_c,
                       o->parent && o->parent >= objects && o->parent < objects + 96 ? (int)(o->parent - objects) : -1);
                    extern uint32_t frames_elapsed;
                    if (gh->type == 3 && (o->status_b & GOOL_FLAG_2D))   /* a pickup flying to the HUD */
                        C1_Log("[dump]   flying to %d %d (pixels %d %d), speed %d %d, for %u frames, anim type %d",
                           (int)o->misc_c.x, (int)o->misc_c.y, (int)(o->misc_c.x >> 8), (int)(o->misc_c.y >> 8),
                           (int)o->velocity.x, (int)o->velocity.y, (unsigned)(frames_elapsed - o->state_stamp),
                           o->anim_seq ? (int)o->anim_seq->type : -1);
                    else if (o->anim_seq && o->anim_seq->type == 2 && !(o->status_b & GOOL_FLAG_2D))
                        C1_Log("[dump]   a sprite"); }
            }
            snprintf(path, sizeof(path), "%s/shot_%03d.bmp", C1_UsrDir(), shot++);
            PS3_Video_RequestShot(path);
        }
    }
    if (c1_diag_view) {                              /* on the screen */
        eid_name(d->zone, zn, sizeof(zn));
        snprintf(line, sizeof(line), "zone %s  nb %d/%d  z %d+%dout  prog %d  %s", zn, d->zone_nbs_in, d->zone_nbs,
                 d->zones_in, d->zones_out, (int)(cur_progress >> 8), c1_diag_view == 2 ? "FILL ONLY" : "TINT");
        C1P_DrawText(4, 14, line, 255, 255, 255);
        snprintf(line, sizeof(line), "list %d lc%d  fill G%d B%d R%d  near %d%s", d->list, d->list_cull, d->drawn[1],
                 d->drawn[2], d->drawn[3], d->nears[1] + d->nears[2] + d->nears[3], d->max_hit ? " CAP" : "");
        C1P_DrawText(4, 25, line, 255, 255, 255);
        snprintf(line, sizeof(line), "drop v%d b%d t%d f%d c%d w%d  relaxed %d", d->drop_view, d->drop_back,
                 d->drop_tex, d->drop_fog, d->drop_cull, d->drop_front,
                 d->relaxed[0] + d->relaxed[1] + d->relaxed[2] + d->relaxed[3]);
        C1P_DrawText(4, 36, line, 255, 255, 255);
        snprintf(line, sizeof(line), "depth %s  lists %d (%d)  cull %s  fill %s  crash %d", c1_diag_nodepth ? "off" : "on",
                 c1_fill_lists, d->margin, c1_relax_cull ? "GPU" : "PSX", c1_fill_over ? "over" : "empty", d->crash_z);
        C1P_DrawText(4, 47, line, 255, 255, 255);
    }
}

/* AudioUpdate counts PSX frames (the music's MIDI events, the volume fades,
 * the delayed voices): at 60 fps once per 34 ticks, not per frame */
static void SoundTick(void)
{
#ifdef CFLAGS_EXTENSIONS
    static double acc = 0;
    if (ext_config.fps_mode) {
        acc += context.ticks_per_frame;           /* the last frame's */
        if (acc > 102) acc = 102;
        while (acc >= 34) { AudioUpdate(); acc -= 34; }
        return;
    }
    acc = 0;
#endif
    AudioUpdate();
}

/* GLUpdate: black held after a fade out, until the next screen fades in */
static int s_fade_hold = 0;
static ticks_t s_fade_hold_t0;

/* [perf] in the log (with logs.txt), every 600 frames: where a frame's time
 * goes. game: from the last frame's end to GLUpdate (the objects, their
 * transforms, the world's, all on the PPU); fill: of that, the 16:9 / 60 fps
 * edge polygons (soft.c); draw: GLUpdate to the frame's end (drawing the
 * ordering table, the RSX commands); flip: PS3_Rsx_EndFrame (waiting for
 * the RSX / the screen); pace: sleeping to hold 30 or 60 fps. In ms. */
unsigned long long c1_fill_us = 0, c1_list_us = 0, c1_obj_us = 0;   /* soft.c */
unsigned long long c1_gool_us = 0;   /* main.c: GoolUpdateObjects (the objects' logic and models) */
unsigned c1_tex_rows = 0;            /* tex.c: texture rows sent to the RSX */

unsigned long long c1_wwait_us = 0, c1_owait_us = 0;               /* soft.c: waiting for the SPUs */
unsigned c1_ojobs_spu = 0, c1_ojobs_ppu = 0, c1_wjobs_spu = 0, c1_wjobs_ppu = 0;   /* soft.c */
extern unsigned long long c1_spu_wait_us;                             /* ps3_spu.c */
typedef struct { unsigned long long game, list, fill, obj, ww, ow, draw, gw, flip, pace, rt, fw, gpu, gool, texrows, live; } perf_t;
static struct { perf_t sum, max; unsigned long long out; unsigned oj_spu, oj_ppu, wj_spu, wj_ppu; int n, slow; } s_perf;

#define PMAX(f) if (fr.f > s_perf.max.f) s_perf.max.f = fr.f
static void PerfFrame(unsigned long long t_in, unsigned long long t_drawn, unsigned long long t_out,
                      unsigned long long pace_us)
{
    perf_t fr;
    unsigned long long period = s_perf.out ? t_out - s_perf.out : 0;
    extern int c1_gpu;
    extern int PS3_Spu_Enabled(void);

    fr.game = s_perf.out ? t_in - s_perf.out : 0;
    if (fr.game > 1000000) { fr.game = 0; period = 0; }   /* a load, a menu */
    fr.draw = t_drawn - t_in;
    fr.flip = t_out - t_drawn;
    fr.list = c1_list_us; c1_list_us = 0;
    fr.fill = c1_fill_us; c1_fill_us = 0;
    fr.obj = c1_obj_us; c1_obj_us = 0;
    fr.gool = c1_gool_us; c1_gool_us = 0;
    fr.texrows = c1_tex_rows; c1_tex_rows = 0;
    {   extern gool_object *objects; extern gool_handle free_objects;
        int i, live = 0;
        for (i = 0; i < 96; i++) if (objects[i].parent != (gool_object *)&free_objects && objects[i].global) live++;
        fr.live = live; }
    fr.ww = c1_wwait_us; c1_wwait_us = 0;
    fr.ow = c1_owait_us; c1_owait_us = 0;
    c1_spu_wait_us = 0;
    fr.pace = pace_us;
    PS3_Rsx_Stats(&fr.rt, &fr.fw, &fr.gpu, &fr.gw);
    s_perf.sum.game += fr.game; s_perf.sum.list += fr.list; s_perf.sum.fill += fr.fill;
    s_perf.sum.obj += fr.obj; s_perf.sum.ww += fr.ww; s_perf.sum.ow += fr.ow;
    s_perf.sum.draw += fr.draw; s_perf.sum.gw += fr.gw; s_perf.sum.flip += fr.flip;
    s_perf.sum.pace += fr.pace; s_perf.sum.rt += fr.rt; s_perf.sum.fw += fr.fw; s_perf.sum.gpu += fr.gpu;
    s_perf.sum.gool += fr.gool; s_perf.sum.texrows += fr.texrows; s_perf.sum.live += fr.live;
    if (fr.gool > s_perf.max.gool) s_perf.max.gool = fr.gool;
    PMAX(game); PMAX(list); PMAX(fill); PMAX(obj); PMAX(ww); PMAX(ow); PMAX(draw); PMAX(gw);
    PMAX(flip); PMAX(rt); PMAX(gpu);
    s_perf.oj_spu += c1_ojobs_spu; s_perf.oj_ppu += c1_ojobs_ppu;
    s_perf.wj_spu += c1_wjobs_spu; s_perf.wj_ppu += c1_wjobs_ppu;
    c1_ojobs_spu = c1_ojobs_ppu = c1_wjobs_spu = c1_wjobs_ppu = 0;
    /* a frame that missed its time (a dip): what it was made of */
    if (period > (ext_config.fps_mode ? 20000ull : 37000ull) && s_perf.slow < 8) {
        s_perf.slow++;
        C1_Log("[perf] slow frame %.1f ms: game %.2f (worlds %.2f, fill %.2f, objects %.2f, waiting SPUs %.2f + %.2f; the objects' logic %.2f, %d objects; %u texture rows), draw %.2f (waiting render thread %.2f), flip %.2f; render thread %.2f",
               period / 1000.0, fr.game / 1000.0, fr.list / 1000.0, fr.fill / 1000.0, fr.obj / 1000.0,
               fr.ww / 1000.0, fr.ow / 1000.0, fr.gool / 1000.0, (int)fr.live, (unsigned)fr.texrows,
               fr.draw / 1000.0, fr.gw / 1000.0, fr.flip / 1000.0, fr.rt / 1000.0);
    }
    s_perf.out = t_out;
    if (++s_perf.n == 600) {
        int n = s_perf.n;
        double k = 1.0 / 1000.0 / n;
        C1_Log("[perf] %s renderer, %d frames at %s, ms per frame (max): game %.2f (%.2f) = worlds %.2f (%.2f) + 16:9/60 fill %.2f (%.2f) + objects %.2f (%.2f) + the rest; draw %.2f (%.2f); flip %.2f (%.2f); pace %.2f",
               c1_gpu ? "GPU" : "PSX", n, ext_config.fps_mode ? "60" : "30",
               s_perf.sum.game * k, s_perf.max.game / 1000.0, s_perf.sum.list * k, s_perf.max.list / 1000.0,
               s_perf.sum.fill * k, s_perf.max.fill / 1000.0, s_perf.sum.obj * k, s_perf.max.obj / 1000.0,
               s_perf.sum.draw * k, s_perf.max.draw / 1000.0, s_perf.sum.flip * k, s_perf.max.flip / 1000.0,
               s_perf.sum.pace * k);
        /* the second PPU thread's work (without waiting for the screen), the
         * game waiting for them; the SPUs' jobs and
         * the game waiting for them (worlds, objects) */
        C1_Log("[perf] render thread %s: work %.2f (%.2f), waiting for the screen %.2f; game waiting for it %.2f (%.2f); SPUs %s: jobs worlds %.1f + %.1f on the PPU, objects %.1f + %.1f on the PPU, waiting %.2f (%.2f) + %.2f (%.2f); %d slow frames",
               PS3_Rsx_ThreadOn() ? "on" : "off", s_perf.sum.rt * k, s_perf.max.rt / 1000.0, s_perf.sum.fw * k,
               s_perf.sum.gw * k, s_perf.max.gw / 1000.0,
               PS3_Spu_Enabled() ? "on" : "off",
               (double)s_perf.wj_spu / n, (double)s_perf.wj_ppu / n, (double)s_perf.oj_spu / n, (double)s_perf.oj_ppu / n,
               s_perf.sum.ww * k, s_perf.max.ww / 1000.0, s_perf.sum.ow * k, s_perf.max.ow / 1000.0, s_perf.slow);
        C1_Log("[perf] the objects' logic and models %.2f (%.2f) ms, %.1f objects, %.1f texture rows a frame",
               s_perf.sum.gool * k, s_perf.max.gool / 1000.0, (double)s_perf.sum.live / n, (double)s_perf.sum.texrows / n);
        { extern unsigned c1_rt_draws[2], c1_rt_verts[2];
          C1_Log("[perf] the last frame drawn: %u draws (%u vertices) for the list and the HUD, %u draws (%u vertices) for the 16:9 fill",
                 c1_rt_draws[0], c1_rt_verts[0], c1_rt_draws[1], c1_rt_verts[1]); }
        if (s_stalls) C1_Log("[perf] %d stalls (> 4 frames): the game's clock held", s_stalls);
        s_stalls = 0;
        memset(&s_perf, 0, sizeof(s_perf));
        s_perf.out = t_out;
    }
}

void SwDeferFlush(void);          /* soft.c */

/* the crash trace (common.h's C1TR; logs.txt): on the title's level; and,
   patch 70, c1_trace_frames frames from a bonus round's SAVE POINT on
   (c1_menu.c) */
int c1_trace_on, c1_trace_frames;
void C1_TraceRec(int tag, int a, int b, int c) { C1_TraceWrite(0, tag, a, b, c, (unsigned)frame); }

#ifdef C1_HOSTTEST
int c1_host_upd;                   /* soft.c's POLYLOG: the frame drawn */
#endif
void GLUpdate(void)
{
#ifdef C1_HOSTTEST
    c1_host_upd++;
#endif
    char line[160];
    int np = 0, no = 0, i, lid, step;
    uint32_t hp = 0, ho = 2166136261u;
    ticks_t te, since;
    unsigned long long t_in = C1_TimeUs(), t_pace = 0;

    SwDeferFlush();                               /* the last models into the table */
    C1TR('g', 1, 0, 0);
#ifdef C1_HOSTTEST
    if (!s_play) c1_trace_on = getenv("TRACE") && ns.ldat && ns.ldat->lid == LID_TITLE;
#endif
    FrameRate();
    cur_display_flags = next_display_flags;
    sky_color = next_sky_color;
    if (!paused && (cur_display_flags & 0x1000))
        DrawTick();
#ifdef C1_HOSTTEST
    { extern void C1_MenuHostHide(void); C1_MenuHostHide(); }
    { extern void C1_MenuProbe(void); char *m = getenv("MENUPROBE"); if (m && frame == atoi(m)) C1_MenuProbe(); }
    { extern void C1_MenuTestLoad(void); char *m = getenv("MAPTEST"); if (m && frame == atoi(m)) C1_MenuTestLoad(); }
    { extern void C1_MenuTitleTest(int); C1_MenuTitleTest(frame); }
    { extern void C1_MenuGlobTest(int); C1_MenuGlobTest(frame); }
    { /* BONUSTEST=f1:f2[:lid]: at f1 the level's state saved and the bonus
         round (lid 24) loaded, as its platform does; at f2 back (LevelRestart) */
      const char *b = getenv("BONUSTEST"); int f1, f2, bl = 0x24;
      if (b && sscanf(b, "%d:%d:%x", &f1, &f2, &bl) >= 2) {
        extern level_state savestate; extern lid_t next_lid; extern gool_object *crash;
        extern void LevelSaveState(gool_object*, level_state*, int); extern void LevelRestart(level_state*);
        if (frame == f1 && crash) { LevelSaveState(crash, &savestate, 0); next_lid = (lid_t)bl; printf("BONUSTEST to %x\n", bl); }
        if (frame == f2) { LevelRestart(&savestate); printf("BONUSTEST back (next_lid %d)\n", (int)next_lid); }
      } }
    if (getenv("MENUTEST")) C1_MenuFrame();       /* the console's menus (MENUKEYS: their buttons) */
#endif
    SoundTick();
    C1TR('g', 2, 0, 0);
    if (!s_play) ticks += WaitTime();             /* test: one frame of the fixed clock */
#ifdef C1_HOSTTEST
    { /* TICKJIT=1: the console's uneven frames (+-15%); HITCH=f:n: n more
         frames' time at frame f (a load's stall) */
        static int tj = -1, hf = -1, hn = 0; static unsigned rs = 12345;
        if (tj < 0) { char *h = getenv("HITCH"); tj = getenv("TICKJIT") && atoi(getenv("TICKJIT"));
                      if (h) sscanf(h, "%d:%d", &hf, &hn); }
        if (tj && !s_play) { rs = rs * 1103515245u + 12345u; ticks += WaitTime() * ((int)((rs >> 16) % 31) - 15) / 100.0; }
        if (frame == hf && !s_play) ticks += WaitTime() * hn;
    }
#endif
    te = GetTicksElapsed();
    context.sync_stamp = te;
    if (pbak_state == 0)
        ticks_cur_frame = te - context.draw_stamp; /* between this sync and the last draw */
    else
        ticks_cur_frame = 17;
    /* no faster than 30 (60) fps: by the real clock since the last frame.
     * By the game's clock (gl.c) a demo stalled: PbakStart sets draw_stamp
     * to the recording's, which can be minutes ahead of the console's
     * clock; the game waited for it (a black screen, the pad dead). */
    if (s_play) {
        static ticks_t pace = 0;
        ticks_t now = RealTicks();
        t_pace = C1_TimeUs();
        if (now - pace > 0 && now - pace < 8 * 34)
            while (RealTicks() - pace < WaitTime())
                C1_SleepUs(500);
        t_pace = C1_TimeUs() - t_pace;
        pace = RealTicks();
        te = GetTicksElapsed();
    }
    if (pbak_state == 2)
        SetTicksElapsed(cur_pbak_frame->ticks_elapsed);
    te = GetTicksElapsed();
    if (s_play && Fps60() && pbak_state == 0 && GridOk()) {
        /* patch 63: 60 fps on the vblanks (VblankSteps); a stall: one frame */
        int n = VblankSteps();
        if (!n) {
            static int logged = 0;
            if (logged < 12) {
                logged++;
                C1_Log("[perf] stall (lid %02x), the game's clock held", ns.ldat ? (unsigned)ns.ldat->lid : 0);
            }
            s_stalls++;
            n = 1;
        }
        since = 17 * n;
        te = context.draw_stamp + since;
        s_grid = 1;
    }
    else {
        if (s_grid) {
            /* off the vblanks (30 fps, a demo, a 50 Hz output): the real clock
               from the game's time, not a stall */
            s_grid = 0;
            s_vb_last = 0;
            SetTicksElapsed(context.draw_stamp + WaitTime());
            te = GetTicksElapsed();
        }
    /* a stall (a level's pages read, a texture upload): the game's clock goes
     * on by one frame, not by the stall. By the real clock the level's
     * intro (Crash waking up on the beach) lost its end: its states count
     * the time from its start and skipped the last animations. */
    if (pbak_state == 0 && te - context.draw_stamp > 4 * WaitTime()) {
        static int logged = 0;
        if (s_play && logged < 12) {
            logged++;
            C1_Log("[perf] stall: %.0f ms (lid %02x), the game's clock held", (double)(te - context.draw_stamp) * 0.963765,
                   ns.ldat ? (unsigned)ns.ldat->lid : 0);
        }
        SetTicksElapsed(context.draw_stamp + WaitTime());
        te = GetTicksElapsed();
        s_stalls++;
    }
    since = te - context.draw_stamp;
    }
    context.draw_stamp = te;
    context.ticks_per_frame = RoundTicks(since);
    C1TR('g', 3, 0, 0);
    TexturesUpdate();
    if (ns.draw_skip_counter > 0) ns.draw_skip_counter--;
    if (s_play) {
        C1TR('R', ns.draw_skip_counter, 0, 0);
        if (ns.draw_skip_counter == 0) C1P_DrawOT();
        C1TR('r', 0, 0, 0);
    }
    else {
#ifdef C1_HOSTTEST
        { char *e = getenv("DUMP"), *ev = getenv("DUMPEVERY");
          dumping = (e && atoi(e) == frame) || (ev && atoi(ev) > 0 && frame % atoi(ev) == 0);
          if (dumping && ev) printf("D %d\n", frame); }
        if (getenv("CAMLOG") && cur_zone) {   /* the [dump]'s camera, each frame */
            char zn[16]; eid_name(cur_zone->eid, zn, sizeof(zn));
            printf("CAM %d %s %d %d %d %d\n", frame, zn, (int)cur_progress,
                   (int)cam_trans.x, (int)cam_trans.y, (int)cam_trans.z); }
        if (getenv("BOXHIST")) { static lid_t bl = (lid_t)-1; extern void C1_QolBoxHist(void);
          if (ns.ldat && cur_zone && ns.ldat->lid != bl) { bl = ns.ldat->lid; C1_QolBoxHist(); } }
        if (C1R_On() && ns.draw_skip_counter == 0) {   /* RASTER: the GPU renderer's picture */
            int rf = getenv("RASTERFROM") ? atoi(getenv("RASTERFROM")) : 0;
            if (frame >= rf && (!getenv("RASTERTO") || frame <= atoi(getenv("RASTERTO")))
                && (!getenv("RASTEREVERY") || frame % atoi(getenv("RASTEREVERY")) == 0)) {
                C1P_Clear(); C1P_DrawOT(); C1R_Write(frame);
            }
        }
#endif
        HashPrims(&np, &hp);
    }
    for (i = 0; i < 8; i++) {
        gool_object *c;
        int g = 0;
        for (c = handles[i].children; c && g++ < 128; c = c->process.sibling) HashObj(c, &no, &ho, 0);
    }
    lid = (int)ns.ldat->lid;
#ifdef C1_HOSTTEST
    { /* FRAMETIME=us: the frames whose game took longer (a stall) */
        static unsigned long long last = 0; static int lim = -1;
        extern unsigned long long C1_HostWallUs(void);
        unsigned long long now = C1_HostWallUs();
        if (lim < 0) lim = getenv("FRAMETIME") ? atoi(getenv("FRAMETIME")) : 0;
        { /* PROFFRAME=n: callgrind collects only frame n's game (valgrind --collect-atstart=no) */
            static int pf = -2;
            if (pf == -2) pf = getenv("PROFFRAME") ? atoi(getenv("PROFFRAME")) : -1;
            if (pf >= 0 && frame == pf - 1) { CALLGRIND_START_INSTRUMENTATION; CALLGRIND_TOGGLE_COLLECT; }
            if (pf >= 0 && frame == pf) CALLGRIND_TOGGLE_COLLECT;
        }
        if (lim && last && now - last > (unsigned long long)lim)
            printf("SLOW %d lid %d %llu us prims %d objs %d\n", frame, (int)ns.ldat->lid, now - last, np, no);
        last = now;
    }
#endif
#ifdef C1_HOSTTEST
    { /* CRASHLOG=1: Crash's animation per frame (the level's intro) */
        static int cl = -1; extern gool_object *crash;
        if (cl < 0) cl = getenv("CRASHLOG") ? atoi(getenv("CRASHLOG")) : 0;
        if (cl == 2) { int i2; for (i2 = 0; i2 < 8; i2++) Obj2D((gool_object *)&handles[i2], i2, 0); }
        if (cl == 1 && crash)
            printf("K %d seq %05x fr %u astamp %u sstamp %u sb %08x tpf %.2f\n", frame,
                   (unsigned)((uintptr_t)crash->anim_seq & 0xFFFFF), (unsigned)crash->anim_frame,
                   (unsigned)crash->anim_stamp, (unsigned)crash->state_stamp, (unsigned)crash->status_b,
                   (double)context.ticks_per_frame);
    }
#endif
    if (verbose) {
        snprintf(line, sizeof(line), "F %d lid %d prims %d %08x objs %d %08x tex %d %08x pb %d",
                 frame, lid, np, (unsigned)hp, no, (unsigned)ho, tex_n, (unsigned)tex_hash, (int)pbak_state);
        report(line);
    }
    run_hash = H(run_hash, lid);   run_hash = H(run_hash, np); run_hash = H(run_hash, hp);
    run_hash = H(run_hash, no);    run_hash = H(run_hash, ho);
    run_hash = H(run_hash, tex_n); run_hash = H(run_hash, tex_hash);
    run_hash = H(run_hash, pbak_state);
    /* test only: in play mode the audio thread mixes (ps3_audio.c). Mixed
     * here too, the effects' samplers advanced twice: a frame's worth of each
     * sound skipped now and then, effects about twice as fast (patch 11) */
    if (!s_play) {
        TestAudioFrame();
        run_hash = H(run_hash, snd_hash);
    }
    ResetPrims();
#ifdef C1_HOSTTEST
    if (getenv("FADELOG") && fade_counter) printf("FADE f %d counter %d step %d\n", frame, fade_counter, fade_step);
#endif
    if (s_play) C1_MenuUnderlay();                /* a title menu coming or going */
    /* patch 41 (logs.txt): the title's screens, to find the logo's yellow
     * seen before its time now and then: each change of screen, fade or
     * display flags, with the frame's polygon count */
    if (s_play && C1_LogOn() && ns.ldat && ns.ldat->lid == LID_TITLE) {
        static int ts = -1, fd = 9999, fl = -1;
        int fdir = fade_counter > 0 ? 1 : fade_counter < 0 ? -1 : 0;
        if (title_state != ts || fdir != fd || (int)(cur_display_flags & 0x200000) != fl) {
            C1_Log("[title] f %d state %d -> %d fade %d (%d) flags %x prims %d hold %d",
                   frame, ts, (int)title_state, fade_counter, fdir, (unsigned)cur_display_flags, np, s_fade_hold);
            ts = title_state; fd = fdir; fl = (int)(cur_display_flags & 0x200000);
        }
    }
#ifdef C1_HOSTTEST
    if (getenv("TRANSLOG")) printf("T f %d lid %d fade %d prims %d skip %d flags %x\n", frame, (int)ns.ldat->lid, fade_counter, np, ns.draw_skip_counter, (unsigned)cur_display_flags);
#endif
    /* A fade out that ends on 0 (display flag 0x200000: the screen is about
     * to change) left the next frames without the black overlay: the old
     * screen came back at full brightness for a few frames (the island map
     * after quitting it, the main menu before Options) until the new screen
     * started its fade in. Black is held until then, at most about a second.
     * On the PSX the load that follows kept the black frame on screen. */
    if (s_play && s_fade_hold && fade_counter == 0 && te - s_fade_hold_t0 < 34 * 30)
        GLDrawOverlay(256);
    else
        s_fade_hold = 0;
    if (fade_counter != 0) {                      /* brightness */
        step = FadeStep();
        if (fade_counter < -2) {
            fade_counter += step;
            if (Fps60() && fade_counter > 0) fade_counter = 0;    /* never past it */
            GLDrawOverlay(fade_counter + 256);
            if (fade_counter == 0 && !(cur_display_flags & 0x200000))
                fade_counter = -2;
            else if (fade_counter == 0) {          /* faded out, the screen changes */
                s_fade_hold = 1;
                s_fade_hold_t0 = te;
            }
        }
        else if (fade_counter < 0) {
            GLDrawOverlay(256);
            fade_counter = -1;
        }
        else {
            fade_counter -= step;
            if (Fps60() && fade_counter < 0) fade_counter = 0;
            GLDrawOverlay(fade_counter);
        }
    }
    if (s_play) {
        /* the draw area of the original is 216 lines: 12 black at each end */
        C1P_DrawRect(0, 0, 512, 12, 0, 0, 0);
        C1P_DrawRect(0, 228, 512, 12, 0, 0, 0);
        { const char *n = C1_Notice(); if (n) C1P_DrawText(4, 1, n, 255, 230, 64); }
        C1TR('q', 0, 0, 0);
        C1_QolFrame((pads[0].held & 0x10) != 0);  /* the QoL options (c1_qol.c): the HUD's button */
        C1_QolHud();                              /* the box counter */
        C1TR('Q', 0, 0, 0);
        C1_TestLevelsFrame();                     /* unlocked.txt, testlevels.txt (c1_testlv.c) */
        DiagFrame();                              /* the fill's diagnostics (logs.txt) */
        C1TR('h', 0, 0, 0);
        C1P_FrameDrawn();
        C1TR('m', 0, 0, 0);
        {
            unsigned long long t_menu = C1_TimeUs(), t_drawn;
            C1_MenuFrame();                       /* Options, saves (c1_menu.c) */
            t_drawn = C1_TimeUs();
            C1TR('Y', 0, 0, 0);
            PS3_Rsx_EndFrame();
            C1TR('y', 0, 0, 0);
            /* patch 58: a menu was open (its frames are its own): not one
               slow frame of the game's of seconds */
            if (t_drawn - t_menu > 100000) {
                unsigned long long a, b, c, d;
                PS3_Rsx_Stats(&a, &b, &c, &d);
                s_perf.out = 0;
            }
            else PerfFrame(t_in + t_pace, t_drawn, C1_TimeUs(), t_pace);
        }
        ++frame;
        if (C1_FrameHook(frame, 0)) done = 1;
        /* the crash trace for the next frame: the title's level */
        { static int tf = -1; if (tf < 0) tf = C1_LogOn() && C1_FlagFile("trace.txt");   /* logs.txt and trace.txt */
          if (c1_trace_frames > 0) c1_trace_frames--;
          c1_trace_on = tf && ns.ldat && (ns.ldat->lid == LID_TITLE || c1_trace_frames > 0); }
        C1_TraceRt(c1_trace_on, (unsigned)frame);
        return;
    }
    ++frame;
    if (frame >= max_frames) {
        snprintf(line, sizeof(line), "E %d lid %d %08x", frame, lid, (unsigned)run_hash);
        report(line);
#ifdef C1_HOSTTEST
        {
            extern int c1_gpucheck;
            extern unsigned c1_gc_verts, c1_gc_far;
            extern double c1_gc_maxerr;
            extern unsigned c1_pc_calls, c1_pc_bad;
            if (c1_pc_calls) printf("P calls %u different %u\n", c1_pc_calls, c1_pc_bad);
            { extern unsigned c1_tex_miss, c1_tex_ok; if (getenv("TEXSTAT")) printf("T fill textured %u, page not in %u\n", c1_tex_ok, c1_tex_miss); }
            if (c1_gpucheck > 0)
                printf("G verts %u off (more than the PSX rounding) %u maxerr %.3f\n", c1_gc_verts, c1_gc_far,
                       c1_gc_maxerr);
        }
#endif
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

/* patch 70: a press the menus give the game (c1_menu.c: the bonus round's
   SAVE POINT back to its view), read by PadUpdate (Crash's update): two
   reads with nothing (the press that opened the menu let go), then the
   buttons from a frame the game's logic runs (IsOrigTick: at 60 fps every
   other one) for four reads; again while the menus' mode (globals) is
   still the one it was given (at 60 fps the card list takes no buttons for
   its first ~20 game frames), up to 120 times. The player's own buttons
   stay out until they are all let go */
static unsigned s_inject;
static int s_inject_state, s_inject_n, s_inject_mute, s_inject_mode, s_inject_tries;
static int orig_tick(void)          /* ext.h's IsOrigTick (gool.c's ticks_per_frame) */
{
    return ext_config.fps_mode == 0 || (uint32_t)(context.draw_stamp / 34.0)
        != (uint32_t)((context.draw_stamp - context.ticks_per_frame) / 34.0);
}
void C1_PadInject(unsigned buttons, int while_mode)
{
    s_inject = buttons; s_inject_mode = while_mode;
    s_inject_state = 1; s_inject_n = 0; s_inject_mute = 1; s_inject_tries = 0;
}
static uint32_t pad_inject(uint32_t b, unsigned player)
{
    int st = s_inject_state;
    if (s_inject_state == 1) {
        b = 0;
        if (++s_inject_n >= 2) s_inject_state = 2;
    }
    else if (s_inject_state == 2) {
        b = 0;
        if (orig_tick()) { b = s_inject; s_inject_state = 3; s_inject_n = 1; }
    }
    else if (s_inject_state == 3) {
        b = s_inject;
        if (++s_inject_n >= 4) {
            s_inject_state = 0;
            if ((int)globals.dword_80061890 == s_inject_mode && ++s_inject_tries < 120) {
                s_inject_state = 1; s_inject_n = 0;
            }
        }
    }
    else if (s_inject_mute) {
        if (!player) s_inject_mute = 0;
        else b = 0;
    }
#ifdef C1_HOSTTEST
    if (getenv("INJLOG") && (st || s_inject_mute)) printf("INJ f %d state %d try %d mute %d b %x orig %d\n", frame, st, s_inject_tries, s_inject_mute, b, orig_tick());
#else
    (void)st;
#endif
    return b;
}

/* ---- pc/pad.c: scripted input ---- */
uint32_t SwPadRead(int idx)
{
    uint32_t b = 0;

    if (s_play)                     /* the Options' buttons; testlevels.txt's keys and walk */
        return idx == 0 ? pad_inject(C1_TestLevelsPad(C1_PadReadGame(), C1_PadRead(), frame), C1_PadRead()) << 16 : 0;

    /* pad 1 goes in the high half, as in pc/pad.c (PadUpdate shifts it down) */
#ifdef C1_HOSTTEST
    /* PADSCRIPT="frame:buttons,...": each press held 2 frames; buttons from
     * X O S T U D L R s(tart) e(select) (menu walks, e.g. the Options) */
    if (idx == 0 && getenv("PADSCRIPT")) {
        const char *p = getenv("PADSCRIPT");
        while (*p) {
            int f = (int)strtol(p, (char **)&p, 10);
            uint32_t m = 0;
            if (*p == ':') p++;
            for (; *p && *p != ','; p++)
                switch (*p) {
                case 'X': m |= PAD_CROSS; break;    case 'O': m |= PAD_CIRCLE; break;
                case 'S': m |= PAD_SQUARE; break;   case 'T': m |= PAD_TRIANGLE; break;
                case 'U': m |= PAD_UP; break;       case 'D': m |= PAD_DOWN; break;
                case 'L': m |= PAD_LEFT; break;     case 'R': m |= PAD_RIGHT; break;
                case 's': m |= PAD_START; break;    case 'e': m |= PAD_SELECT; break;
                }
            if (*p == ',') p++;
            if (frame >= f && frame < f + 2) b |= m;
        }
        return pad_inject(b, b) << 16;
    }
#endif
    if (idx != 0 || !input_mode || frame <= 60) return 0;
    if (input_mode > 0) return frame % input_mode < 2 ? PAD_CROSS << 16 : 0;
    /* walk forward, strafe now and then, jump and spin */
    b = PAD_UP;
    { static int wb = -1; if (wb < 0) wb = getenv("WALKBACK") ? atoi(getenv("WALKBACK")) : 0;
      if (wb && frame > wb) b = PAD_DOWN; }     /* WALKBACK=f: back from frame f */
    if (frame % 200 > 150) b |= (frame / 200) & 1 ? PAD_RIGHT : PAD_LEFT;
    if (frame % 45 < 3) b |= PAD_CROSS;
    if (frame % 70 < 3) b |= PAD_SQUARE;
    return b << 16;
}


/* ---- demo runs: enter the level as if coming from the main menu, which
 * makes LdatInit pick a playback demo (linked with --wrap=NSInit) ---- */
void __real_NSInit(ns_struct *nss, uint32_t lid);
int c1_level_loads;                 /* patch 71: each level loaded (c1_qol.c's caches) */
void __wrap_NSInit(ns_struct *nss, uint32_t lid)
{
    c1_level_loads++;
    if (demo_mode) game_state = GAME_STATE_TITLE;
    __real_NSInit(nss, lid);
}

int C1_RunGame(void)
{
    s_play = 1;
    use_cd = 0;
    init();
    CoreLoop(LID_BOOTLEVEL);
    _kill();
    return frame;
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

/* title.c TitleLoading: the loading image on screen now, for the whole load
 * (the PSX swaps its buffers there too) */
void C1_PresentNow(void)
{
    if (s_play) PS3_Rsx_EndFrame();
}
