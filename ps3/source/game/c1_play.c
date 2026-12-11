/* c1_play.c -- what upstream's pc/gfx/gl.c draws, without OpenGL.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * The game builds its frame as the PSX did: polygons already transformed to
 * the screen (pc/gfx/soft.c), linked into an ordering table of 2048 buckets,
 * far to near. This file walks that table in order and hands the triangles to
 * the RSX backend (ps3_draw.h) in batches of the same texture and blend,
 * keeping the order: there is no depth buffer, the PSX drew back to front.
 *
 * The GL states of gl.c, one by one:
 *   texture      GL_COMBINE MODULATE with RGB_SCALE 2   -> C1_SHADE_TEX2X
 *   no texture   the vertex colour                       -> C1_SHADE_COLOR
 *   flags & 3    0,3 SRC_ALPHA/ONE_MINUS_SRC_ALPHA       -> C1_BLEND_ALPHA
 *                1   ONE/ONE                             -> C1_BLEND_ADD
 *                2   REVERSE_SUBTRACT ONE/ONE_MINUS_SRC_COLOR -> C1_BLEND_SUB
 *                    (on the RSX ONE/ONE since patch 65: the PSX's dst - src)
 *   colours      GL_UNSIGNED_INT, the byte in the top 8 bits; alpha 1
 *   quads        two triangles, vertices 0 1 3 and 3 2 0
 *   rectangles   the sky/ground fill, the fade and the 12-line black bars
 *                (opaque, or alpha for the fade)
 *   images       title screens, RGB_SCALE 1, opaque
 *
 * The GPU renderer (Options: Renderer GPU, soft.c's c1_gpu): the polygons
 * soft.c marks PRIM_FLAG_GPU have the model's or the world's vertices and
 * the index of their transform in c1_xf (bit 16 of flags); they go to the
 * RSX as c1_gvert_t (PS3_Rsx_Draw3), which transforms them. The others
 * (sprites, fragments, text) are in screen space as before, drawn the same
 * way with the screen's transforms 0 (as it is) and 1 (the 16:9 narrower
 * view). The order is the table's either way.
 *
 * Compiled with the game's headers.
 */

#include <string.h>

#include "common.h"
#include "ns.h"
#include "gfx.h"
#include "formats/zdat.h"
#include "pc/gfx/gl.h"
#include "pc/gfx/pcgfx.h"
#include "pc/gfx/c1_diag.h"
#include "pc/time.h"
#include "globals.h"

#include "ps3_draw.h"
#include "../ps3_font.h"

extern gl_context context;
extern entry *cur_zone;
extern rgb8 sky_color;

#define BATCH_MAX 8190       /* vertices, a multiple of 3 */

static c1_dvert_t s_batch[BATCH_MAX];
static uint8_t    s_batch_z[BATCH_MAX];      /* 1: narrowed (not the HUD's) */
static c1_gvert_t s_gbatch[BATCH_MAX];       /* the GPU renderer's */
static int s_n, s_tex = -1, s_blend = -1, s_shade = -1, s_3d = 0;

#define PRIM_FLAG_GPU 0x8000                 /* soft.c */
extern float c1_xf[C1_XF_MAX][C1_XF_FLOATS];
extern float c1_xf_kz[C1_XF_MAX];            /* the narrowing in it; 0 the HUD's */
extern int c1_xf_n;

/* The ordering table's batches of the last frame, kept: GLUpdate empties
 * the table after drawing it, and a menu over the frame draws it again
 * (C1P_DrawFrozen). The load screen's stone background is world geometry. */
#define REC_VERTS   60000
#define REC_BATCHES 4096
typedef struct { int first, n, tex, blend, shade; } rec_batch_t;
static c1_dvert_t  s_rec_v[REC_VERTS];
static c1_gvert_t  s_rec_g[REC_VERTS];       /* or these, with s_rec_xf */
static uint8_t     s_rec_z[REC_VERTS];       /* s_batch_z's */
static float       s_rec_zoom = 1.0f;        /* c1_ot_zoom then */
static float       s_rec_kz[C1_XF_MAX];
static rec_batch_t s_rec_b[REC_BATCHES];
static int s_rec_nv = 0, s_rec_nb = 0, s_rec_on = 0, s_rec_3d = 0;
static float s_rec_xf[C1_XF_MAX][C1_XF_FLOATS];
static int s_rec_xf_n = 0;

/* the 16:9 depth test (ot_draw): the batch's mode (-1: none, as before),
 * the next primitive's, and whether its vertices carry their depth */
static int s_dmode = -1, s_dmode_next = -1, s_dz = 0, s_dfill = 0, s_ddecal = 0;
#ifdef C1_HOSTTEST
static int s_markfx = 1;                     /* OLDFX: patch 60's marks */
#else
#define s_markfx 1
#endif

unsigned c1_rt_draws[2], c1_rt_verts[2];   /* the last frame's draws and vertices: the list, the fill ([perf]) */
static int s_pass_fill = 0;

static void flush(void)
{
    if (s_n) {
        c1_rt_draws[s_pass_fill]++; c1_rt_verts[s_pass_fill] += (unsigned)s_n;
        if (s_dmode >= 0) PS3_Rsx_Depth(s_dmode);
        if (s_3d) PS3_Rsx_Draw3(s_gbatch, s_n, s_tex, s_blend, s_shade);
        else      PS3_Rsx_Draw(s_batch, s_n, s_tex, s_blend, s_shade);
        if (s_rec_on && s_rec_nb < REC_BATCHES && s_rec_nv + s_n <= REC_VERTS) {
            rec_batch_t *b = &s_rec_b[s_rec_nb++];
            b->first = s_rec_nv; b->n = s_n; b->tex = s_tex; b->blend = s_blend; b->shade = s_shade;
            if (s_3d) memcpy(&s_rec_g[s_rec_nv], s_gbatch, (size_t)s_n * sizeof(c1_gvert_t));
            else {
                memcpy(&s_rec_v[s_rec_nv], s_batch, (size_t)s_n * sizeof(c1_dvert_t));
                memcpy(&s_rec_z[s_rec_nv], s_batch_z, (size_t)s_n);
            }
            s_rec_nv += s_n;
        }
    }
    s_n = 0;
}

static void use(int tex, int blend, int shade)
{
    if (tex != s_tex || blend != s_blend || shade != s_shade || s_n + 6 > BATCH_MAX
     || s_dmode_next != s_dmode) {   /* a quad: 6 */
        flush();
        s_tex = tex;
        s_blend = blend;
        s_shade = shade;
        s_dmode = s_dmode_next;
    }
}

/* 16:9 view narrowed (Options, c1_glue.c): the ordering table's polygons
 * scaled about the middle of the frame (the field of view narrower, less
 * past the 4:3 the levels were made for); the HUD's stay (gool.c marks the
 * primitives the HUD objects add: C1P_KeepBegin/End). */
float c1_ot_zoom = 1.0f;
int c1_keep_on = 0;                  /* between KeepBegin and KeepEnd (soft.c) */
float c1_keep_zoom = 1.0f;
/* patch 66: the world's shades and glows after the list by depth (1, the
 * default; Select+Left with logs.txt: 0, the PSX's order); the whole list
 * by depth (2: hosttest only, TRUEZ=2: black holes, the game's own black
 * backings in front) */
int c1_truez = 1;
int c1_depth_on = 0;                 /* the 16:9 depth test (c1_glue.c sets it) */
/* the fill's diagnostics, with logs.txt (main.c's Select combos): the view
   (0 as it is, 1 the fill's polygons tinted by where they come from, 2 the
   same without the list's world), the depth test off (the fill in the PSX's
   order, as patch 31), the frame's log asked for */
int c1_diag_view = 0, c1_diag_nodepth = 0, c1_diag_dump = 0;
int c1_fill_over = 0;              /* Select+Square: the fill over the list at the sides (patch 39) */           /* the range's narrowing: 1 the HUD's (soft.c) */
#define KEEP_MAX 64
static uint32_t s_keep_lo[KEEP_MAX], s_keep_hi[KEEP_MAX];
static float s_keep_z[KEEP_MAX];
static int s_keep_m[KEEP_MAX];       /* its screen transform (GPU renderer) */
static int s_keep_n = 0;
static int s_kept = 0;            /* zoom_of's: the HUD's (not narrowed) */
static int s_kept_m = 0;          /* zoom_of's: the kept range's screen transform */

void SwDeferFlush(void);          /* soft.c: the models waiting, into the table first */

/* z: the range's narrowing, 1 (the HUD) or between c1_ot_zoom and 1 (what
 * flies to the HUD: C1P_FlyZoom) */
void C1P_KeepBeginZ(float z)
{
    extern float c1_xf[][C1_XF_FLOATS], c1_xf_kz[];
    extern int c1_xf_n;

    SwDeferFlush();
    c1_keep_on = 1;
    c1_keep_zoom = z;
    if (s_keep_n < KEEP_MAX) {
        s_keep_lo[s_keep_n] = (uint32_t)(uintptr_t)context.prims_tail;
        s_keep_z[s_keep_n] = z;
        s_keep_m[s_keep_n] = 0;
        if (z != 1.0f && c1_xf_n < C1_XF_MAX) {          /* its own screen transform */
            float *r = c1_xf[c1_xf_n];
            memset(r, 0, C1_XF_FLOATS * sizeof(float));
            r[0] = r[5] = z; r[11] = 1.0f;
            c1_xf_kz[c1_xf_n] = 0.0f;
            s_keep_m[s_keep_n] = c1_xf_n++;
        }
    }
}

void C1P_KeepBegin(void) { C1P_KeepBeginZ(1.0f); }

/* The pickups flying to the HUD (a wumpa, a life: 2D objects, not the HUD's
 * category): they start where they were in the narrowed view and end on the
 * HUD, which is not narrowed. Their narrowing goes from c1_ot_zoom to 1 in
 * 8 of the PSX's frames from when they became 2D. */
#define FLY_MAX 32
static struct { const void *obj; ticks_t t0; unsigned seen; } s_fly[FLY_MAX];
static unsigned s_fly_frame = 1;

float C1P_FlyZoom(const void *obj)
{
    ticks_t now = GetTicksElapsed();
    float k;
    int i, freei = -1, oldest = 0;

    if (c1_ot_zoom == 1.0f) return 1.0f;
    for (i = 0; i < FLY_MAX; i++) {
        if (s_fly[i].obj == obj && s_fly[i].seen + 1 >= s_fly_frame) break;
        if (freei < 0 && s_fly[i].seen + 1 < s_fly_frame) freei = i;
        if (s_fly[i].seen < s_fly[oldest].seen) oldest = i;
    }
    if (i == FLY_MAX) {                       /* new: it just became 2D */
        i = freei >= 0 ? freei : oldest;
        s_fly[i].obj = obj;
        s_fly[i].t0 = now;
    }
    s_fly[i].seen = s_fly_frame;
    k = (float)(now - s_fly[i].t0) / (8.0f * 34.0f);
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;
    return c1_ot_zoom + (1.0f - c1_ot_zoom) * k;
}

void C1P_KeepEnd(void)
{
    SwDeferFlush();
    c1_keep_on = 0;
    if (s_keep_n < KEEP_MAX) {
        s_keep_hi[s_keep_n] = (uint32_t)(uintptr_t)context.prims_tail;
        if (s_keep_hi[s_keep_n] > s_keep_lo[s_keep_n]) s_keep_n++;
    }
}

/* the frame being drawn (C1P_DrawOT's job: on the render thread when there
 * is one, so not the game's arrays, which already hold the next frame's) */
typedef struct {
    int n;                                   /* primitives */
    int keep_n;
    uint32_t keep_lo[KEEP_MAX], keep_hi[KEEP_MAX];
    float keep_z[KEEP_MAX];
    int keep_m[KEEP_MAX];
    float zoom;                              /* c1_ot_zoom */
    int xf_n;                                /* c1_xf_n */
    int depth;                               /* c1_depth_on: the 16:9 depth test */
    int diag;                                /* c1_diag_view */
    int all;                                 /* c1_fill_noband: the fill everywhere (the test) */
    int over;                                /* c1_fill_over: over the list at the sides by depth */
    int testff;                              /* c1_fill_testff: the test, every mark cleared */
    int band;                                /* c1_fill_band: the 4:3 edges' band, PSX pixels (patch 61) */
    int trace;                               /* c1_trace_on: the crash trace (logs.txt) */
    unsigned frame;                          /* the game's frame (the trace's) */
    /* then: uint32_t prims[n]; float xf[xf_n][C1_XF_FLOATS]; float kz[xf_n] */
} ot_job_t;
static const ot_job_t *s_job;
void C1_TraceWrite(int ch, int tag, int a, int b, int c, unsigned frame);   /* main.c */
static uintptr_t s_keep_min, s_keep_max;     /* the job's keep ranges' span (ot_draw) */

static float zoom_of(const void *prim)
{
    uintptr_t a = (uintptr_t)prim;
    int i;

    if (a < s_keep_min || a >= s_keep_max) { s_kept = 0; return s_job->zoom; }   /* most: none */
    s_kept = 1;
    for (i = 0; i < s_job->keep_n; i++)
        if (a >= s_job->keep_lo[i] && a < s_job->keep_hi[i]) {
            s_kept_m = s_job->keep_m[i];
            return s_job->keep_z[i];
        }
    s_kept = 0;
    return s_job->zoom;
}

static float s_z = 1.0f;          /* this primitive's */

/* Smooth textures: a polygon's texture is a piece of the atlas, and the
 * filter reads half a texel past its edges: the next piece, or nothing
 * (black). The texture coordinates are kept half a texel inside the piece
 * the polygon's span (the black lines on the sand). */
static int s_inset = 0, s_inset_tex = -1;
static float s_hu, s_hv;
static fvec s_uv[4];

static const fvec *inset(const fvec *uv, int n, int tex)
{
    float u0, u1, v0, v1, cu, cv;
    int i;

    if (!s_inset || tex <= 0) return uv;
    if (tex != s_inset_tex) {
        int w = 0, h = 0;
        PS3_Rsx_TexDims(tex, &w, &h);
        s_hu = w > 0 ? 0.5f / (float)w : 0.0f;
        s_hv = h > 0 ? 0.5f / (float)h : 0.0f;
        s_inset_tex = tex;
    }
    u0 = u1 = uv[0].x; v0 = v1 = uv[0].y;
    for (i = 1; i < n; i++) {
        if (uv[i].x < u0) u0 = uv[i].x;
        if (uv[i].x > u1) u1 = uv[i].x;
        if (uv[i].y < v0) v0 = uv[i].y;
        if (uv[i].y > v1) v1 = uv[i].y;
    }
    cu = (u0 + u1) * 0.5f; cv = (v0 + v1) * 0.5f;
    u0 += s_hu; u1 -= s_hu; v0 += s_hv; v1 -= s_hv;
    if (u0 > u1) u0 = u1 = cu;
    if (v0 > v1) v0 = v1 = cv;
    for (i = 0; i < n; i++) {
        s_uv[i].x = uv[i].x < u0 ? u0 : (uv[i].x > u1 ? u1 : uv[i].x);
        s_uv[i].y = uv[i].y < v0 ? v0 : (uv[i].y > v1 ? v1 : uv[i].y);
    }
    return s_uv;
}

static void vert(const vec *v, const rgba *c, const fvec *uv)
{
    c1_dvert_t *o = &s_batch[s_n];

    s_batch_z[s_n++] = !s_kept;
    o->x = (float)v->x * s_z;
    o->y = (float)v->y * s_z;
    o->u = uv->x;
    o->v = uv->y;
    o->r = (uint8_t)(c->r >> 24);
    o->g = (uint8_t)(c->g >> 24);
    o->b = (uint8_t)(c->b >> 24);
    o->a = 255;
    o->z = s_dz && v->z > 0 ? 1.0f - 2.0f * C1_DEPTH_K / ((float)v->z * (s_dfill ? 1.02f : s_ddecal ? 0.996f : 1.0f)) : -0.98f;   /* as c1_vp3.vcg's */
    if (o->z < -0.98f) o->z = -0.98f;        /* inside the near plane (the RSX clips at -1) */
}

/* the GPU renderer's: a vertex of the model (transform m) or of the screen */
static void gvert(const vec *v, const rgba *c, const fvec *uv, int m)
{
    c1_gvert_t *o = &s_gbatch[s_n++];

    o->x = (float)v->x;
    o->y = (float)v->y;
    o->z = (float)v->z;
    o->m = m;
    o->u = uv->x;
    o->v = uv->y;
    o->r = (uint8_t)(c->r >> 24);
    o->g = (uint8_t)(c->g >> 24);
    o->b = (uint8_t)(c->b >> 24);
    o->a = 255;
}

static int xf_of(int flags)
{
    int m = (flags & PRIM_FLAG_GPU) ? ((unsigned)flags >> 16) & 0x7FFF : -1;
    if (m >= 0 && m < s_job->xf_n) return m;
    if (s_kept) return s_kept_m;             /* the HUD's, or what flies to it */
    return s_z == 1.0f ? 0 : 1;              /* screen space */
}

static int blend_of(int flags)
{
    switch (flags & 3) {
    case 1:  return C1_BLEND_ADD;
    case 2:  return C1_BLEND_SUB;
    default: return C1_BLEND_ALPHA;
    }
}

/* GLDraw: the ordering table, in order. Here (the game's thread) its
 * primitives become a list, with what drawing them needs; the render thread
 * (ps3_rsx.c) makes their vertices (ot_draw). Without it, ot_draw at once. */
#define OT_MAX 65536
static uint32_t s_lin[OT_MAX];

/* the passes of ot_draw with the 16:9 depth test (patch 63: worked out once
 * a frame, s_order): 0 the list in the PSX's order (writing its depth), 1
 * Crash's shadow and the QoL ring (PRIM_FLAG_DECAL), then the fill (the
 * PSX's sky of the fill stays in pass 0): 2 its opaque textured polygons,
 * 3 its opaque untextured ones, 4 its see-through ones */
static uint8_t  s_kpass[OT_MAX];
static uint16_t s_order[OT_MAX];
static int s_pfrom[5], s_pto[5];

static int prim_pass(const prim_struct *prim)
{
    int pf = prim->type == 1 ? ((const poly3i *)prim)->flags : prim->type >= 2 ? ((const poly4i *)prim)->flags : 0;
    /* the fill's sky stays in the PSX's order (behind, soft.c) */
    if ((pf & PRIM_FLAG_FILL) && !(pf & PRIM_FLAG_SKY)) {
        int txd = prim->type == 1 ? ((const poly3i *)prim)->texid > 0
                : prim->type == 2 ? ((const poly4i *)prim)->texid > 0 : 0;
        return (pf & 3) == 3 ? (txd ? 2 : 3) : 4;
    }
    /* patch 66 (c1_truez): the world's shades and glows (adding,
       subtracting) after the list, tested by its depth, as Crash's shadow:
       in the PSX's order a shade's slot against what it darkens went with
       the camera (the bonus round's drum lit or dark by turns, the
       original's own) */
    if (c1_truez && (pf & PRIM_FLAG_WORLD) && !(pf & (PRIM_FLAG_HIGHLIGHT | PRIM_FLAG_SCREEN))
        && ((pf & 3) == 1 || (pf & 3) == 2) && (!s_3d || (pf & PRIM_FLAG_GPU)))
        return 1;
    return (pf & PRIM_FLAG_DECAL) ? 1 : 0;
}

static void ot_draw(void *arg)
{
    static const int quad[6] = { 0, 1, 3, 3, 2, 0 };
    const ot_job_t *j = (const ot_job_t *)arg;
    const uint32_t *list = (const uint32_t *)(j + 1);
    const float *xf = (const float *)(list + ((j->n + 3) & ~3));
    const float *kz = xf + j->xf_n * C1_XF_FLOATS;
    int k, i, pass;

    s_job = j;
#ifdef C1_HOSTTEST
    s_markfx = !getenv("OLDFX");
    if (getenv("TRUEZ")) c1_truez = atoi(getenv("TRUEZ"));
#endif
    s_keep_min = ~(uintptr_t)0; s_keep_max = 0;
    for (k = 0; k < j->keep_n; k++) {
        if (j->keep_lo[k] < s_keep_min) s_keep_min = j->keep_lo[k];
        if (j->keep_hi[k] > s_keep_max) s_keep_max = j->keep_hi[k];
    }
    s_dmode = s_dmode_next = -1;
    s_dz = 0;
    s_n = 0;
    s_tex = s_blend = s_shade = -1;
    s_rec_on = 1;
    s_rec_nv = s_rec_nb = 0;
    /* the GPU renderer's transforms: the screen's (made by C1P_DrawOT), then soft.c's */
    s_3d = j->xf_n > 2;
    s_rec_3d = s_3d;
    if (s_3d) {
        PS3_Rsx_SetTransforms(xf, j->xf_n);
        s_rec_xf_n = j->xf_n;
        memcpy(s_rec_xf, xf, (size_t)j->xf_n * sizeof(s_rec_xf[0]));
        memcpy(s_rec_kz, kz, (size_t)j->xf_n * sizeof(float));
    }
    s_rec_zoom = j->zoom;
    s_inset = PS3_Rsx_Filtering();
    s_inset_tex = -1;
    /* 16:9 (j->depth): first everything but the fill in the PSX's order,
       each opaque 3D polygon writing its depth (always passing: the order
       stays the PSX's), the HUD's at the nearest; then the fill (the sides'
       polygons the 4:3 list leaves out) tested against it: shown only where
       nothing nearer is; inside the 4:3 view only where the list drew
       nothing opaque (PS3_Rsx_FillBand: there the list leaves out on
       purpose what stands between the camera and Crash). Before, the fill
       had a slot in the PSX's order, which lags behind the depths: it
       covered nearer walls or went behind farther ones (pop-in at the
       sides). */
    c1_rt_draws[0] = c1_rt_draws[1] = c1_rt_verts[0] = c1_rt_verts[1] = 0;
    s_pass_fill = 0;
    /* the fill in three passes (patch 48): its opaque textured polygons, its
       opaque untextured ones, then the see-through ones in the PSX's order.
       Depth-tested and only where the list drew nothing, the opaque ones
       need no order between them, and in the PSX's order they changed the
       texture, blend or shading every few polygons: a draw each (patch 47's
       log: 877 draws a frame, the render thread 14 ms). */
    /* pass 1 (patch 50): Crash's shadow and the QoL ring (PRIM_FLAG_DECAL)
       after the list, tested against its depth: on the box's top they lie
       on, behind what is nearer. In the PSX's order a box's nearer polygons
       came after them and covered them, depending on where Crash stood. */
    if (j->trace) C1_TraceWrite(1, 'B', j->n, j->depth, j->xf_n, j->frame);
    /* patch 63: with the depth test each primitive's pass worked out once,
       the primitives in the passes' order (s_order: each pass's in the
       table's order); before, the five passes went through the whole table
       each (every primitive's header read five times, scattered in memory) */
    if (j->depth) {
        int cnt[5] = { 0, 0, 0, 0, 0 }, at[5], p;
        for (k = 0; k < j->n; k++) {
            const prim_struct *prim = (const prim_struct *)(uintptr_t)list[k];
            p = prim_pass(prim);
            s_kpass[k] = (uint8_t)p;
            cnt[p]++;
        }
        at[0] = 0;
        for (p = 1; p < 5; p++) at[p] = at[p - 1] + cnt[p - 1];
        for (p = 0; p < 5; p++) { s_pfrom[p] = at[p]; s_pto[p] = at[p] + cnt[p]; }
        for (k = 0; k < j->n; k++) s_order[at[s_kpass[k]]++] = (uint16_t)k;
    }
    else { s_pfrom[0] = 0; s_pto[0] = j->n; }
    for (pass = 0; pass < (j->depth ? 5 : 1); pass++) {
    if (j->trace) C1_TraceWrite(1, 'p', pass, 0, 0, j->frame);
    if (pass == 1) flush();
    if (pass == 2) {               /* the fill: in the 4:3 view only over the sky */
        flush();
        s_pass_fill = 1;
        /* the marks cleared: everywhere for the test (mode 6), at the sides
           for Select+Square (patch 39's way: there the depth alone decides);
           by default kept everywhere */
        /* the test (fill mode 5): every mark, everywhere. Patch 60 did it
           for the opaque ones in 16:9's default too: inside the 4:3 view
           the fill then stood in front of the list's own picture by depth
           (patch 60's video 37: a plant over the planks, the drum under
           them lit otherwise, planks coming and going); patch 61: only at
           the sides and in the 4:3 edges' band (j->band) */
        if (j->all) PS3_Rsx_FillBand(0.0f, j->testff ? 0xff : 0x0e, 0);
        /* patch 60: at the sides the opaque list's marks (4) cleared too,
           with the sky's (2): there the depth decides between the list and
           the fill. Kept, a far wall of the list's that reached past the
           4:3 edge stood in front of a nearer tree of the fill's (the side-on
           levels and bonus rounds in 16:9: blocks of the wall through the
           trunks, coming and going as the list changed; patch 58's videos;
           the test mode, every mark cleared, had them right). The
           see-through ones' (1) stay: plants. Patch 61: the adding and
           subtracting ones' (8) too (the shade under the bonus rounds'
           planks kept the drum out at the sides: the sky under it); and
           the same in the band at the 4:3 view's own edges (4:3 too: the
           list's edge there is the PSX's, the same blocks) */
        else PS3_Rsx_FillBand(j->zoom, j->over ? 0xff : 0x0e, j->band);
    }
    int ko;
    for (ko = s_pfrom[pass]; ko < s_pto[pass]; ko++) {
        k = j->depth ? s_order[ko] : ko;
        prim_struct *prim = (prim_struct *)(uintptr_t)list[k];
        if (j->trace && !(k & 127)) C1_TraceWrite(1, 'k', k, (int)list[k], prim->type, j->frame);
        int pf = prim->type == 1 ? ((poly3i *)prim)->flags : prim->type >= 2 ? ((poly4i *)prim)->flags : 0;
        const rgba *col = 0;                 /* the diagnostics' tint, or the prim's colours */
        if (j->diag && (pf & PRIM_FLAG_WORLD)) {
            static rgba tc[4];
            int org = (pf & PRIM_FLAG_ORG_MASK) >> PRIM_FLAG_ORG_SHIFT, t, r = -1, g = 0, b = 0;
            if (j->diag == 2 && org == 0) continue;            /* the list's world hidden */
            if (org && (pf & PRIM_FLAG_FRONT)) { r = 40; g = 240; b = 240; }  /* a wall in front of Crash */
            else if (org && (pf & PRIM_FLAG_NEAR)) { r = 255; g = 40; b = 255; }   /* near the camera */
            else if (org && (pf & PRIM_FLAG_SKY)) { r = 255; g = 230; b = 40; }
            else if (org == 1) { r = 60; g = 230; b = 60; }    /* the zone's */
            else if (org == 2) { r = 70; g = 130; b = 255; }   /* a neighbour's */
            else if (org == 3) { r = 255; g = 60; b = 60; }    /* the neighbours' neighbours' */
            if (r >= 0) {
                for (t = 0; t < 4; t++) {
                    tc[t].r = (uint32_t)r << 24; tc[t].g = (uint32_t)g << 24;
                    tc[t].b = (uint32_t)b << 24; tc[t].a = 0xFFu << 24;
                }
                col = tc;
            }
        }
        s_z = zoom_of(prim);
        if (j->depth) {
            int opaque = (pf & 3) == 3, flat = s_kept || (pf & PRIM_FLAG_SCREEN);
            /* patch 40: everything the list draws but its sky marks the
               stencil (see-through ones too: leaves, water, the HUD), and
               the fill shows only where there is no mark: it never covers
               what the PSX's own picture has (with the fill off all was
               right: patch 39's report); only its holes and the sky */
            if (pass >= 2) s_dmode_next = opaque ? C1_DEPTH_TEST : C1_DEPTH_TEST_NOWRITE;
            else if (pass == 1) s_dmode_next = C1_DEPTH_DECAL;
            else if (flat) s_dmode_next = opaque ? C1_DEPTH_WRITE_NEAR : C1_DEPTH_MARK;   /* the HUD: depth 0 */
            else if (pf & (PRIM_FLAG_SKY | PRIM_FLAG_BACKDROP))
                s_dmode_next = C1_DEPTH_MARK_SKY;   /* the sky: the fill over it at the sides only */
            /* patch 61: the adding and subtracting ones (glows, shades) their
               own mark: at the sides they keep no fill out (the blending
               ones, leaves and plants, do) */
            else if (!opaque && ((pf & 3) == 1 || (pf & 3) == 2) && !(pf & PRIM_FLAG_HIGHLIGHT) && s_markfx)
                s_dmode_next = C1_DEPTH_MARK_FX;
            else if (!opaque || (pf & PRIM_FLAG_HIGHLIGHT))
                s_dmode_next = C1_DEPTH_MARK;  /* as c1's gl.c: no depth written; marked */
            /* the GPU renderer: an opaque primitive the game put on the
               screen itself (a sprite: the bonus tokens, the "?" items)
               comes with w 1 (c1_vp3.vcg): its depth would be 1 - 32,
               clipped, nothing drawn (patch 49's report: the bonus item
               invisible). Marked, as the see-through ones */
            else if (s_3d && !(pf & PRIM_FLAG_GPU))
                s_dmode_next = C1_DEPTH_MARK;
            else s_dmode_next = C1_DEPTH_WRITE;
            /* patch 66 (c1_truez): the list's 3D polygons tested by their
               depth too, not only in the PSX's order: the game's own
               ordering slips (a polygon's slot in the table is its nearest
               corner's, or the running minimum's) went with the camera:
               the bonus round's drum lit or dark under its shade, planks
               and leaves over one another by turns, as on the PSX */
            if (c1_truez >= 2 && pass == 0 && !flat && (!s_3d || (pf & PRIM_FLAG_GPU))
                && (s_dmode_next == C1_DEPTH_WRITE || s_dmode_next == C1_DEPTH_MARK))
                s_dmode_next |= C1_DEPTH_ZT;
            /* the world's see-through ones (leaves, plants) their depth too:
               the shades after the list not over them */
            if (c1_truez && pass == 0 && s_dmode_next == C1_DEPTH_MARK && (pf & PRIM_FLAG_WORLD)
                && !(pf & PRIM_FLAG_HIGHLIGHT) && (!s_3d || (pf & PRIM_FLAG_GPU)))
                s_dmode_next |= C1_DEPTH_ZW;
            s_dz = !flat;
            s_dfill = pass >= 2;                /* 2% farther: the list wins on its surface */
            s_ddecal = pass == 1;               /* 0.4% nearer: on the surface it lies on */
        }
        if (prim->type == 1) {
            poly3i *p = (poly3i *)prim;
            int tex = p->texid > 0 ? p->texid : 0;
            use(tex, blend_of(p->flags), tex ? C1_SHADE_TEX2X : C1_SHADE_COLOR);
            const fvec *uv = inset(p->uvs, 3, tex);
            const rgba *c3 = col ? col : p->colors;
            if (s_3d) {
                int m = xf_of(p->flags);
                for (i = 0; i < 3; i++) gvert(&p->verts[i], &c3[i], &uv[i], m);
            }
            else
                for (i = 0; i < 3; i++) vert(&p->verts[i], &c3[i], &uv[i]);
        }
        else if (prim->type >= 2) {
            poly4i *p = (poly4i *)prim;
            int tex = (prim->type == 2 && p->texid > 0) ? p->texid : 0;   /* type 3: no texture */
            use(tex, blend_of(p->flags), tex ? C1_SHADE_TEX2X : C1_SHADE_COLOR);
            const fvec *uv = inset(p->uvs, 4, tex);
            const rgba *c4 = col ? col : p->colors;
            if (s_3d) {
                int m = xf_of(p->flags);
                for (i = 0; i < 6; i++) gvert(&p->verts[quad[i]], &c4[quad[i]], &uv[quad[i]], m);
            }
            else
                for (i = 0; i < 6; i++) vert(&p->verts[quad[i]], &c4[quad[i]], &uv[quad[i]]);
        }
    }
    }
    flush();
    if (j->trace) C1_TraceWrite(1, 'b', j->n, 0, 0, j->frame);
    s_pass_fill = 0;
    if (j->depth) PS3_Rsx_Depth(C1_DEPTH_OFF);
    s_dmode = s_dmode_next = -1;
    s_dz = 0; s_dfill = 0; s_ddecal = 0;
    s_rec_on = 0;
    s_z = 1.0f;
    s_kept = 0;
    s_3d = 0;
}

void C1P_DrawOT(void)
{
    static ot_job_t local[1 + (OT_MAX * 4 + C1_XF_MAX * (C1_XF_FLOATS + 1) * 4) / sizeof(ot_job_t) + 1];
    prim_struct *prim = (prim_struct *)context.ot;
    ot_job_t *j;
    uint32_t *list;
    float *xf;
    int n = 0, guard = 0, xn = c1_xf_n;
    unsigned size;

    while (prim && guard++ < 400000) {
        if (prim->type && n < OT_MAX) s_lin[n++] = (uint32_t)(uintptr_t)prim;
        /* links are 32 bits: everything lives below 4 GB */
        prim = (prim_struct *)(uintptr_t)((uint32_t)prim->next & ~3u);
    }
    if (xn > 2) {                            /* the screen's two transforms */
        float *r0 = c1_xf[0], *r1 = c1_xf[1];
        memset(r0, 0, 2 * C1_XF_FLOATS * sizeof(float));
        r0[0] = r0[5] = r0[11] = 1.0f;                      /* x, y, w 1 */
        r1[0] = r1[5] = c1_ot_zoom; r1[11] = 1.0f;          /* narrowed */
        c1_xf_kz[0] = 0.0f;
        c1_xf_kz[1] = c1_ot_zoom;
    }
    else xn = 0;
    size = sizeof(ot_job_t) + ((n + 3) & ~3) * 4 + xn * (C1_XF_FLOATS + 1) * 4;
    j = (ot_job_t *)PS3_Rsx_CallBegin(ot_draw, size);
    if (!j) j = local;
    j->n = n;
    j->keep_n = s_keep_n;
    memcpy(j->keep_lo, s_keep_lo, sizeof(j->keep_lo));
    memcpy(j->keep_hi, s_keep_hi, sizeof(j->keep_hi));
    memcpy(j->keep_z, s_keep_z, sizeof(j->keep_z));
    memcpy(j->keep_m, s_keep_m, sizeof(j->keep_m));
    j->zoom = c1_ot_zoom;
    j->xf_n = xn;
    j->depth = c1_depth_on;
    j->diag = c1_diag_view;
    { extern int c1_fill_noband, c1_fill_over, c1_fill_testff; j->all = c1_fill_noband; j->over = c1_fill_over; j->testff = c1_fill_testff; }
    { extern int c1_fill_band; j->band = c1_fill_band; }
    { extern int c1_trace_on; j->trace = c1_trace_on; j->frame = s_fly_frame; }
    list = (uint32_t *)(j + 1);
    memcpy(list, s_lin, (size_t)n * 4);
    xf = (float *)(list + ((n + 3) & ~3));
    memcpy(xf, c1_xf, (size_t)xn * C1_XF_FLOATS * sizeof(float));
    memcpy(xf + xn * C1_XF_FLOATS, c1_xf_kz, (size_t)xn * sizeof(float));
    if (j == local) ot_draw(j);
    else PS3_Rsx_CallEnd();
    s_keep_n = 0;
    s_fly_frame++;
}

/* GLDrawRect: x, y in the 512x240 frame (0,0 top left). */
static void fill_rect(int x, int y, int w, int h, int r, int g, int b, int a, int blend)
{
    c1_dvert_t v[6];
    float x0 = (float)(x - 256), y0 = (float)(y - 120), x1 = x0 + w, y1 = y0 + h;
    int i;

    /* the whole width of the frame (the sky and ground, the fade, the black
     * bars): at 16:9 the whole width of the screen, -341..341 */
    if (x <= 0 && x + w >= 512) { x0 = -384.0f; x1 = 384.0f; }
    for (i = 0; i < 6; i++) {
        v[i].u = v[i].v = 0.0f;
        v[i].r = (uint8_t)r; v[i].g = (uint8_t)g; v[i].b = (uint8_t)b; v[i].a = (uint8_t)a;
    }
    v[0].x = x0; v[0].y = y0;   v[1].x = x1; v[1].y = y0;   v[2].x = x1; v[2].y = y1;
    v[3].x = x1; v[3].y = y1;   v[4].x = x0; v[4].y = y1;   v[5].x = x0; v[5].y = y0;
    PS3_Rsx_Draw(v, 6, 0, blend, C1_SHADE_COLOR);
}

void C1P_DrawRect(int x, int y, int w, int h, int r, int g, int b)
{
    fill_rect(x, y, w, h, r, g, b, 255, C1_BLEND_NONE);
}

/* GLDrawOverlay: the fade, black with an alpha from a table. */
void C1P_DrawOverlay(int brightness)
{
    static const int adj[16] = { 12, 25, 38, 51, 64, 77, 91, 105,
                                 120, 135, 151, 167, 185, 203, 225, 255 };
    if (!brightness) return;
    /* 255 (title.c, while the next screen loads) is black: from the table it
     * was 225/255, the previous screen showing through during the load */
    if (brightness >= 255) { fill_rect(0, 0, 512, 240, 0, 0, 0, 255, C1_BLEND_NONE); return; }
    brightness = limit(brightness >> 4, 1, 16) - 1;
    fill_rect(0, 0, 512, 240, 0, 0, 0, adj[brightness], C1_BLEND_ALPHA);
}

/* GLClear: black, then the sky and ground colours of the zone. */
void C1P_Clear(void)
{
    zone_header *header;
    rgb8 fill;
    int fh;

    PS3_Rsx_BeginFrame();
    if (cur_display_flags & 0x80000) return;
    if (!cur_zone) return;
    header = (zone_header *)cur_zone->items[0];
    fh = (int)header->sky_color_fill_height;
    if (cur_display_flags & 0x2000) {
        fill = sky_color;
        C1P_DrawRect(0, 12, 512, fh, fill.r, fill.g, fill.b);              /* top colour */
        fill = header->ground_color;
        C1P_DrawRect(0, 12 + fh, 512, 216 - fh, fill.r, fill.g, fill.b);   /* bottom colour */
    }
    else
        C1P_DrawRect(0, 12, 512, 216, 0, 0, 0);
}

/* GLDrawImage: centred when loc is NULL. */
/* The images of this frame (the title's backgrounds) are kept, so that a
 * menu over the frame can draw it again (C1P_DrawFrozen): the game does not
 * run while it is up, and its images are not in the ordering table. */
#define KEEP_IMAGES 4
typedef struct { int w, h, x, y; const uint32_t *pix; } kept_img_t;
static kept_img_t s_img_now[KEEP_IMAGES], s_img_last[KEEP_IMAGES];
static int s_img_now_n = 0, s_img_last_n = 0;

void C1P_DrawImage(dim2 *dim, uint8_t *buf, pnt2 *loc)
{
    int x = loc ? loc->x : -(int)dim->w / 2;
    int y = loc ? loc->y : -(int)dim->h / 2;

    PS3_Rsx_Image(dim->w, dim->h, (const uint32_t *)buf, x, y);
    if (s_img_now_n < KEEP_IMAGES) {
        kept_img_t *k = &s_img_now[s_img_now_n++];
        k->w = dim->w; k->h = dim->h; k->x = x; k->y = y; k->pix = (const uint32_t *)buf;
    }
}

/* GLUpdate, once the frame's images and ordering table are drawn */
void C1P_FrameDrawn(void)
{
    memcpy(s_img_last, s_img_now, sizeof(s_img_now));
    s_img_last_n = s_img_now_n;
    s_img_now_n = 0;
}

/* the last frame again: its images, then its ordering table. With the
 * narrowing of now (the Options over a paused level show its changes;
 * 16:9 / 4:3, the resolution and the filter are applied when drawn) */
static void frozen_draw(void *arg)
{
    static float xf[C1_XF_MAX][C1_XF_FLOATS];
    static c1_dvert_t v[BATCH_MAX];
    float zoom = *(float *)arg;
    int i, j, k;

    if (s_rec_3d) {
        memcpy(xf, s_rec_xf, (size_t)s_rec_xf_n * sizeof(xf[0]));
        for (i = 0; i < s_rec_xf_n; i++)
            if (s_rec_kz[i] > 0.0f && s_rec_kz[i] != zoom)
                for (k = 0; k < 8; k++) xf[i][k] *= zoom / s_rec_kz[i];   /* rows 0, 1 */
        PS3_Rsx_SetTransforms(&xf[0][0], s_rec_xf_n);
    }
    for (i = 0; i < s_rec_nb; i++) {
        rec_batch_t *b = &s_rec_b[i];
        if (s_rec_3d)
            PS3_Rsx_Draw3(&s_rec_g[b->first], b->n, b->tex, b->blend, b->shade);
        else if (s_rec_zoom == zoom || b->n > BATCH_MAX)
            PS3_Rsx_Draw(&s_rec_v[b->first], b->n, b->tex, b->blend, b->shade);
        else {
            float f = zoom / s_rec_zoom;
            memcpy(v, &s_rec_v[b->first], (size_t)b->n * sizeof(c1_dvert_t));
            for (j = 0; j < b->n; j++)
                if (s_rec_z[b->first + j]) { v[j].x *= f; v[j].y *= f; }
            PS3_Rsx_Draw(v, b->n, b->tex, b->blend, b->shade);
        }
    }
}

void C1P_DrawFrozen(void)
{
    float *z;
    int i;

    for (i = 0; i < s_img_last_n; i++)
        PS3_Rsx_Image(s_img_last[i].w, s_img_last[i].h, s_img_last[i].pix, s_img_last[i].x, s_img_last[i].y);
    z = (float *)PS3_Rsx_CallBegin(frozen_draw, 16);
    if (!z) { float now = c1_ot_zoom; frozen_draw(&now); return; }
    *z = c1_ot_zoom;
    PS3_Rsx_CallEnd();
}

/* A line of text in the 8x16 font: each font pixel px x py frame pixels (the
 * 512x240 frame is 960x720 on screen, 1.875 x 3), at x, y of the frame; one
 * rectangle per run of lit pixels. The notices and CellBandicoot's menus. */
void C1P_DrawTextScaled(float x, float y, const char *str, float px, float py, int r, int g, int b)
{
    static c1_dvert_t v[6 * 4096];
    int n = 0, c, gy, gx, run;

    for (c = 0; str[c] && n + 6 * 8 * 16 <= 6 * 4096; c++) {
        unsigned char ch = (unsigned char)str[c];
        if (ch < 32 || ch > 126) ch = '?';
        for (gy = 0; gy < 16; gy++) {
            unsigned bits = ps3_font8x16[ch - 32][gy];
            for (gx = 0; gx < 8; gx = run) {
                float x0, y0, x1, y1;
                int k;
                run = gx + 1;
                if (!(bits & (0x80u >> gx))) continue;
                while (run < 8 && (bits & (0x80u >> run))) run++;
                x0 = (x - 256.0f) + (c * 8 + gx) * px;  x1 = (x - 256.0f) + (c * 8 + run) * px;
                y0 = (y - 120.0f) + gy * py;            y1 = y0 + py;
                for (k = 0; k < 6; k++) {
                    v[n + k].u = v[n + k].v = 0.0f;
                    v[n + k].r = (uint8_t)r; v[n + k].g = (uint8_t)g; v[n + k].b = (uint8_t)b; v[n + k].a = 255;
                }
                v[n].x = x0; v[n].y = y0;   v[n+1].x = x1; v[n+1].y = y0;   v[n+2].x = x1; v[n+2].y = y1;
                v[n+3].x = x1; v[n+3].y = y1; v[n+4].x = x0; v[n+4].y = y1; v[n+5].x = x0; v[n+5].y = y0;
                n += 6;
            }
        }
    }
    if (n) PS3_Rsx_Draw(v, n, 0, C1_BLEND_NONE, C1_SHADE_COLOR);
}

void C1P_DrawText(int x, int y, const char *str, int r, int g, int b)
{
    C1P_DrawTextScaled((float)x, (float)y, str, 2.0f / 1.875f, 2.0f / 3.0f, r, g, b);
}

/* A translucent rectangle (the menus' panels). */
void C1P_DrawShade(int x, int y, int w, int h, int r, int g, int b, int a)
{
    fill_rect(x, y, w, h, r, g, b, a, C1_BLEND_ALPHA);
}

/* A character of the game's own font (c1_menu.c): its texture from
 * TextureLoad, the quad x0,y0 - x1,y1 of the frame (y down: uv 0,1 at the
 * top, 2,3 at the bottom, as GfxTransformFontChar's quads come out), the
 * colour 128 = as the font is. */
/* A slash for the box counter (c1_qol.c: the game's digits have none): a
 * slanted bar h frame pixels high about cx, cy, dark outlined, the
 * digits' orange (green when done). */
static void slash_quad(float cx, float cy, float h, float t, int r, int g, int b)
{
    c1_dvert_t v[6];
    float s = h * 0.28f, x[4], y[4];
    const int corner[6] = { 0, 1, 3, 3, 2, 0 };
    int i;

    /* bottom-left to top-right: 0, 1 at the top, 2, 3 at the bottom */
    x[0] = cx + s - t; y[0] = cy - h / 2;  x[1] = cx + s + t; y[1] = cy - h / 2;
    x[2] = cx - s - t; y[2] = cy + h / 2;  x[3] = cx - s + t; y[3] = cy + h / 2;
    for (i = 0; i < 6; i++) {
        int c = corner[i];
        v[i].x = x[c] - 256.0f; v[i].y = y[c] - 120.0f;
        v[i].u = v[i].v = 0.0f;
        v[i].r = (uint8_t)r; v[i].g = (uint8_t)g; v[i].b = (uint8_t)b; v[i].a = 255;
    }
    PS3_Rsx_Draw(v, 6, 0, C1_BLEND_NONE, C1_SHADE_COLOR);
}

void C1P_DrawSlash(float cx, float cy, float h, int done)
{
    slash_quad(cx, cy, h + 2.0f, 2.6f, 40, 16, 0);
    if (done) slash_quad(cx, cy, h, 1.4f, 120, 230, 90);
    else      slash_quad(cx, cy, h, 1.4f, 255, 150, 20);
}

void C1P_DrawGlyph(float x0, float y0, float x1, float y1, int texid, const fvec *uv, int r, int g, int b)
{
    c1_dvert_t v[6];
    const int corner[6] = { 0, 1, 3, 3, 2, 0 };
    float xs[4], ys[4];
    int i;

    xs[0] = x0; ys[0] = y0;  xs[1] = x1; ys[1] = y0;
    xs[2] = x0; ys[2] = y1;  xs[3] = x1; ys[3] = y1;
    for (i = 0; i < 6; i++) {
        int c = corner[i];
        v[i].x = xs[c] - 256.0f; v[i].y = ys[c] - 120.0f;
        v[i].u = uv[c].x;        v[i].v = uv[c].y;
        v[i].r = (uint8_t)r; v[i].g = (uint8_t)g; v[i].b = (uint8_t)b; v[i].a = 255;
    }
    PS3_Rsx_Draw(v, 6, texid > 0 ? texid : 0, C1_BLEND_ALPHA, C1_SHADE_TEX2X);
}
