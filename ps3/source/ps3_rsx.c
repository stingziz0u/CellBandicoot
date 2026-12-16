/* ps3_rsx.c -- the drawing backend of game/ps3_draw.h on the RSX.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Adapted from ssb64-ps3's backend, which runs on hardware (and that one from
 * Doom64-PS3's): the same vertex ring, texture setup and state handling, with
 * the shaders and states of upstream c1's OpenGL renderer.
 *
 * SCREEN: the game draws the PSX's 512x240 picture, shown at 4:3: 960x720 in
 * the middle of the 720p output, black bars at the sides. Positions are
 * worked out here in clip space; there is no depth buffer, the triangles
 * come back to front. Options:
 *   16:9  the whole width, the view wider rather than stretched: x in clip
 *         space is x / 341.33 instead of x / 256, the game's own projection
 *         (and so its field of view) shows more at the sides.
 *   240p, 480p  the picture drawn into a smaller surface, then scaled onto
 *         the screen (smooth or sharp with the Smooth textures option):
 *         240p is the PSX's own 512x240 (683x240 at 16:9), 480p 640x480
 *         (853x480). 720p: drawn straight.
 *
 * GPU RENDERER (Options: Renderer GPU, the default): the game's polygons come
 * as the models and the worlds have them, with their transforms (the PSX's
 * GTE work: rotation, translation, perspective), and the vertex program
 * shaders/c1_vp3.vcg does it; each vertex brings its transform's rows. The
 * order is still the ordering table's (the PSX's), no depth buffer. PSX:
 * the CPU transforms (pc/gfx/soft.c), as the PSX did, and the vertices
 * arrive in screen space (shaders/c1_vp.vcg).
 *
 * VERTICES: a ring in RSX memory split in 3 segments, one per framebuffer.
 * PS3_Video_BeginFrame waits until at most one flip is in flight, so when a
 * segment is reused the RSX has finished the frame that read it. Each block
 * starts aligned to 16 (otherwise the RSX vertex fetch hangs the console).
 *
 * TEXTURES: linear A8R8G8B8 in RSX memory, clamped, nearest (the PSX look).
 * tex.c keeps one shared 2048x4096 atlas and rewrites parts of it as the
 * game needs them; the CPU writes the converted pixels straight into it and
 * the texture cache is invalidated before the next draw.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <sys/thread.h>
#include <lv2/thread.h>
#include <sys/mutex.h>
#include <sys/cond.h>
#include <sys/systime.h>

#include "game/ps3_draw.h"
#include "ps3_video.h"
#include "ps3_log.h"
#include "ps3_shader_data.h"

#define RING_SEGMENTS   3
#define RING_SEG_SIZE   (6 * 1024 * 1024)
#define MAX_TEX         64
#define IMG_W           512
#define IMG_H           256
#define IMG_COPIES      3
#define TEX_REMAP_IDENTITY  0x00AAE4       /* same as IoQuake3-PS3 and ssb64-ps3 */

/* What the RSX reads per vertex (32 bytes):
 *   0 pos f32 x4 (clip space)   16 uv f32 x2   24 colour u8 x4   28 par u8 x4 */
typedef struct {
    float   x, y, z, w;
    float   u, v;
    uint8_t col[4];
    uint8_t par[4];
} rvert_t;

/* The GPU renderer's (80 bytes): 0 pos f32 x4 (the model's)  16 uv  24 colour
 * 28 par  32 the transform's rows f32 x12, in clip space */
typedef struct {
    float   x, y, z, w;
    float   u, v;
    uint8_t col[4];
    uint8_t par[4];
    float   r[12];
} rvert3_t;

typedef struct {
    void       *data;
    u32         offset;
    u16         w, h;
    u32         pitch;
    int         used;
    gcmTexture  gt;
} rtex_t;

static int      s_ready = 0;
static int      s_in_frame = 0;

static uint8_t *s_ring = NULL;
static u32      s_ring_off = 0;
static u32      s_seg = 0, s_head = 0;
static int      s_warned_full = 0;

static rsxVertexProgram   *s_vp = NULL;
static void               *s_vp_ucode = NULL;
static rsxVertexProgram   *s_vp3 = NULL;      /* the GPU renderer's */
static void               *s_vp3_ucode = NULL;
static int                 s_prog = -1;        /* loaded: 0 s_vp, 1 s_vp3 */
static u32                 s_ring_loc = GCM_LOCATION_RSX;   /* where the ring is */
static float               s_xf[C1_XF_MAX][C1_XF_FLOATS];   /* in clip space */
static int                 s_xf_n = 0;
static rsxFragmentProgram *s_fp = NULL;
static void               *s_fp_ucode = NULL;
static u32                 s_fp_off = 0;

static rtex_t   s_tex[MAX_TEX + 1];          /* [0] = white, ids 1..MAX_TEX */
static rtex_t   s_img[IMG_COPIES];
static u32      s_tex_bytes = 0;
static int      s_tex_dirty = 0;
/* patch 72: the frames that start with the texture caches invalidated again
 * after a write. A texture new in its place is written without waiting for
 * the RSX (patch 63), while a frame in flight may still read its
 * neighbours: the cache reads memory in blocks wider than a texel, and the
 * wumpa's frames lie side by side in the atlas. A block read just before
 * the write could stay in the cache with the texels that were there before
 * (another level's), drawn for as long as the cache kept it (patch 71's
 * video: strips 8 texels wide over the wumpas, for seconds). */
static int      s_tex_recent = 0;
#define TEX_RECENT_FRAMES 3

/* both texture caches, as nouveau does on this GPU (2, then 1): GCM calls
 * them the vertex programs' and the fragment programs' */
static void tex_invalidate(gcmContextData *ctx)
{
    __asm__ volatile("sync" ::: "memory");
    rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_VERTEX_TEXTURE);
    rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
}

/* What the RSX currently has. */
static int      s_cur_valid = 0;
static rtex_t  *s_cur_tex = NULL;
static int      s_cur_blend = -1;

/* The 4:3 game area on the output. */
static u32      s_vx, s_vy, s_vw, s_vh;

static u32      s_frames = 0, s_draws = 0, s_verts = 0;

/* ------------------------------------------------------------------ */

static int s_depth = C1_DEPTH_OFF;    /* PS3_Rsx_Depth's */
static int s_filter = 0, s_wide = 0, s_res = 2;    /* Options */
static float s_xscale = 1.0f / 256.0f;  /* the game's x to clip space */
static int s_overscan = 0;               /* Options: TV overscan, % */

/* the smaller picture (240p, 480p): drawn here, then scaled to the screen */
static rtex_t s_rt;
static int    s_off = 0;                /* this frame goes through s_rt */
static u32    s_rw, s_rh;               /* its size this frame */

static void rx_SetDisplay(int filter, int wide, int res)
{
    s_filter = filter;
    s_wide = wide;
    s_res = res;
    s_cur_valid = 0;                    /* the sampler again on the next draw */
}

/* The game's area on the screen (s_vx..), and s_xscale: at 4:3 the 512
 * wide frame fills it; at 16:9 the same 4:3 part of the view keeps its size
 * and the rest of the width shows more of the view. */
static void set_area(u32 W, u32 H)
{
    u32 w43;

    s_vh = H;
    w43 = (H * 4) / 3;
    if (w43 > W) { w43 = W; s_vh = (W * 3) / 4; }
    s_vw = w43;
    if (s_wide) {
        s_vw = (s_vh * 16) / 9;
        if (s_vw > W) s_vw = W;
    }
    s_xscale = (float)w43 / ((float)s_vw * 256.0f);
    if (s_overscan > 0) {               /* the same picture, smaller */
        s_vw = (s_vw * (u32)(100 - s_overscan) + 50) / 100;
        s_vh = (s_vh * (u32)(100 - s_overscan) + 50) / 100;
    }
    s_vx = (W - s_vw) / 2;
    s_vy = (H - s_vh) / 2;
}

static void rx_SetOverscan(int percent)
{
    s_overscan = percent < 0 ? 0 : percent > 10 ? 10 : percent;
}

/* the size of the smaller picture for the area set_area chose, or 0: none */
static int pick_offscreen(void)
{
    static const u32 lines[3] = { 240, 480, 720 };
    u32 h = lines[s_res < 0 ? 0 : s_res > 2 ? 2 : s_res];

    if (!s_rt.used || h >= s_vh) return 0;
    s_rh = h;
    s_rw = (s_vw * h + s_vh / 2) / s_vh;
    if (h == 240) s_rw = (s_rw * 8 + 2) / 5;     /* 320 -> the PSX's 512 */
    if (s_rw > s_rt.w) s_rw = s_rt.w;
    return 1;
}

/* The game's pixel value (a<<24 | b<<16 | g<<8 | r) to the RSX's 0xAARRGGBB. */
static inline u32 to_argb(u32 v)
{
    return (v & 0xFF00FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu);
}

static int tex_alloc(rtex_t *t, int w, int h)
{
    t->pitch = (u32)w * 4;
    t->data = rsxMemalign(128, t->pitch * (u32)h);
    if (!t->data) {
        ps3_logf("[rsx] *** rsxMemalign failed for a %dx%d texture (%u KB in use) ***",
                 w, h, (unsigned)(s_tex_bytes / 1024));
        return -1;
    }
    memset(t->data, 0, t->pitch * (u32)h);
    rsxAddressToOffset(t->data, &t->offset);
    t->w = (u16)w;
    t->h = (u16)h;
    t->used = 1;
    memset(&t->gt, 0, sizeof(t->gt));
    t->gt.format    = GCM_TEXTURE_FORMAT_A8R8G8B8 | GCM_TEXTURE_FORMAT_LIN;
    t->gt.mipmap    = 1;
    t->gt.dimension = GCM_TEXTURE_DIMS_2D;
    t->gt.cubemap   = GCM_FALSE;
    t->gt.remap     = TEX_REMAP_IDENTITY;
    t->gt.width     = (u16)w;
    t->gt.height    = (u16)h;
    t->gt.depth     = 1;
    t->gt.location  = GCM_LOCATION_RSX;
    t->gt.pitch     = t->pitch;
    t->gt.offset    = t->offset;
    s_tex_bytes += t->pitch * (u32)h;
    return 0;
}

/* The RSX's progress: a backend label, written once everything before it
 * in the commands is drawn. The textures are written by the CPU straight
 * into the RSX's memory; the RSX draws the frame before while this thread
 * makes the next one: a texture written then (a page loaded as a level
 * scrolls: the atlas's place of the page it replaces) changed under the
 * frame being drawn, its polygons with the new texels in rows. Before the
 * first texture write after anything was drawn: the RSX done with it all. */
#define TEX_LABEL 200
static u32 s_lbl_seq = 0;
int c1_rsx_sync = 0;                /* logs.txt, Select+Down: each frame drawn whole before the next starts */
static int s_tex_idle = 0;          /* nothing drawn since the RSX was seen idle */
unsigned long long c1_rsx_texwait_us = 0;
static unsigned s_tex_syncs = 0, s_tex_nosync = 0;   /* [rsx]: texture writes that waited, that did not */

static void rsx_idle(void)
{
    gcmContextData *ctx = PS3_Video_Context();
    volatile u32 *lbl = (volatile u32 *)gcmGetLabelAddress(TEX_LABEL);
    u64 t0 = sysGetSystemTime();
    int w = 0;

    if (!ctx || !lbl) return;
    s_lbl_seq++;
    rsxSetWriteBackendLabel(ctx, TEX_LABEL, s_lbl_seq);
    rsxFlushBuffer(ctx);
    while (*lbl != s_lbl_seq && ++w < 20000) usleep(10);
    if (w >= 20000) ps3_log("[rsx] WARNING: the RSX did not reach the texture label in time");
    c1_rsx_texwait_us += sysGetSystemTime() - t0;
}

/* sync (patch 63): only when texels a frame in flight may read change (a
 * texture page's slot just replaced: tex.c's c1_tex_sync); a texture new
 * in its place, or the title's images (IMG_COPIES), need no wait */
static void tex_write(rtex_t *t, int x, int y, int w, int h, const uint32_t *pix, int sync)
{
    int i, j;

    if (!pix || x < 0 || y < 0 || x + w > t->w || y + h > t->h) return;
    if (sync && !s_tex_idle) { rsx_idle(); s_tex_idle = 1; s_tex_syncs++; }
    else if (!sync) s_tex_nosync++;
    for (j = 0; j < h; j++) {
        u32 *dst = (u32 *)((uint8_t *)t->data + (u32)(y + j) * t->pitch) + x;
        const uint32_t *src = pix + (u32)j * (u32)w;
        for (i = 0; i < w; i++) dst[i] = to_argb(src[i]);
    }
    s_tex_dirty = 1;
    s_tex_recent = TEX_RECENT_FRAMES;
}

/* ------------------------------------------------------------------ */

static int load_shaders(void)
{
    void *ucode;
    u32 size;

    s_vp = (rsxVertexProgram *)shader_vp_data;
    rsxVertexProgramGetUCode(s_vp, &s_vp_ucode, &size);
    ps3_logf("[rsx] vertex program: %u bytes of ucode", (unsigned)size);
    if (!s_vp_ucode) {
        ps3_log("[rsx] *** the vertex program did not load ***");
        return -1;
    }
    s_vp3 = (rsxVertexProgram *)shader_vp3_data;
    rsxVertexProgramGetUCode(s_vp3, &s_vp3_ucode, &size);
    ps3_logf("[rsx] GPU renderer's vertex program: %u bytes of ucode", (unsigned)size);
    if (!s_vp3_ucode) {
        ps3_log("[rsx] *** the GPU renderer's vertex program did not load ***");
        return -1;
    }

    /* The fragment program's ucode has to be in RSX memory. */
    s_fp = (rsxFragmentProgram *)shader_fp_data;
    rsxFragmentProgramGetUCode(s_fp, &ucode, &size);
    s_fp_ucode = rsxMemalign(64, size);
    if (!s_fp_ucode) {
        ps3_log("[rsx] *** rsxMemalign failed for the fragment program ***");
        return -1;
    }
    memcpy(s_fp_ucode, ucode, size);
    rsxAddressToOffset(s_fp_ucode, &s_fp_off);
    ps3_logf("[rsx] fragment program: %u bytes at offset 0x%08x", (unsigned)size, (unsigned)s_fp_off);
    return 0;
}

int PS3_Rsx_Init(void)
{
    static uint32_t white[16 * 16];
    int i;

    if (s_ready) return 0;
    if (!PS3_Video_Context()) {
        ps3_log("[rsx] *** no video context ***");
        return -1;
    }
    if (load_shaders() < 0) return -1;

    /* in main memory (the RSX's IO area): the PPU writes it through its
     * cache. In RSX memory every vertex the PPU wrote went out over the bus
     * uncached: about 4 ms a frame at 16:9 (patch 21's log), most of the
     * draw time. RSX memory if the IO area has no room. */
    {
        void *io = NULL;
        u32 io_size = 0;
        PS3_Video_HostArea(&io, &io_size);
        if (io && io_size >= RING_SEGMENTS * RING_SEG_SIZE &&
            rsxAddressToOffset(io, &s_ring_off) == 0) {
            s_ring = (uint8_t *)io;
            s_ring_loc = GCM_LOCATION_CELL;
        }
    }
    if (!s_ring) {
        s_ring = (uint8_t *)rsxMemalign(128, RING_SEGMENTS * RING_SEG_SIZE);
        if (!s_ring) {
            ps3_log("[rsx] *** rsxMemalign failed for the vertex ring ***");
            return -1;
        }
        rsxAddressToOffset(s_ring, &s_ring_off);
        s_ring_loc = GCM_LOCATION_RSX;
    }

    /* bound when a draw has no texture (the shader ignores it then) */
    for (i = 0; i < 16 * 16; i++) white[i] = 0xFFFFFFFFu;
    if (tex_alloc(&s_tex[0], 16, 16) < 0) return -1;
    tex_write(&s_tex[0], 0, 0, 16, 16, white, 1);

    for (i = 0; i < IMG_COPIES; i++)
        if (tex_alloc(&s_img[i], IMG_W, IMG_H) < 0) return -1;

    /* the surface of the smaller pictures, as big as the screen: without
     * it (no memory) every resolution draws straight to the screen */
    if (tex_alloc(&s_rt, (int)PS3_Video_Width(), (int)PS3_Video_Height()) < 0) {
        ps3_log("[rsx] no surface for 240p/480p: always drawn at the screen's resolution");
        s_rt.used = 0;
    }

    set_area(PS3_Video_Width(), PS3_Video_Height());
    ps3_logf("[rsx] game area %ux%u at (%u,%u) of %ux%u; vertex ring %d x %u KB in %s memory",
             (unsigned)s_vw, (unsigned)s_vh, (unsigned)s_vx, (unsigned)s_vy,
             (unsigned)PS3_Video_Width(), (unsigned)PS3_Video_Height(),
             RING_SEGMENTS, (unsigned)(RING_SEG_SIZE / 1024),
             s_ring_loc == GCM_LOCATION_CELL ? "main" : "RSX");
    s_ready = 1;
    ps3_log("[rsx] backend ready");
    return 0;
}

void PS3_Rsx_Shutdown(void)
{
    int i;

    if (!s_ready) return;
    s_ready = 0;
    s_in_frame = 0;
    /* The RSX is already stopped (PS3_Video_Shutdown does rsxFinish). */
    for (i = 0; i <= MAX_TEX; i++)
        if (s_tex[i].used) { rsxFree(s_tex[i].data); s_tex[i].used = 0; }
    for (i = 0; i < IMG_COPIES; i++)
        if (s_img[i].used) { rsxFree(s_img[i].data); s_img[i].used = 0; }
    if (s_rt.used) { rsxFree(s_rt.data); s_rt.used = 0; }
    if (s_ring) { rsxFree(s_ring); s_ring = NULL; }
    if (s_fp_ucode) { rsxFree(s_fp_ucode); s_fp_ucode = NULL; }
}

/* ------------------------------------------------------------------ */

static void rx_SetFrameRate(int fps)
{
    PS3_Video_SetFrameRate(fps);
}

static void clear_black(gcmContextData *ctx, u32 w, u32 h)
{
    rsxSetScissor(ctx, 0, 0, w, h);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G |
                         GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetDepthWriteEnable(ctx, GCM_TRUE);
    rsxSetStencilMask(ctx, 0xff);          /* every bit of the marks cleared */
    rsxSetClearColor(ctx, 0xff000000u);
    rsxSetClearDepthStencil(ctx, 0xffffff00u);
    rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B |
                         GCM_CLEAR_A | GCM_CLEAR_S | GCM_CLEAR_Z);
}

static void set_viewport(gcmContextData *ctx, u32 x, u32 y, u32 w, u32 h, u32 sw, u32 sh)
{
    float scale[4], offset[4];

    scale[0]  = w * 0.5f;   scale[1]  = h * -0.5f;  scale[2]  = 0.5f; scale[3]  = 0.0f;
    offset[0] = x + w * 0.5f;
    offset[1] = y + h * 0.5f;
    offset[2] = 0.5f;
    offset[3] = 0.0f;
    rsxSetViewport(ctx, (u16)x, (u16)y, (u16)w, (u16)h, 0.0f, 1.0f, scale, offset);
    rsxSetViewportClip(ctx, 0, sw, sh);
    rsxSetScissor(ctx, (u16)x, (u16)y, (u16)w, (u16)h);
}

/* 0: the screen-space vertex program (rvert_t), 1: the GPU renderer's
 * (rvert3_t, the transform's rows in TEXCOORD1..3, attributes 9..11) */
static void use_program(gcmContextData *ctx, int p)
{
    int i;
    if (p == s_prog) return;
    if (p) rsxLoadVertexProgram(ctx, s_vp3, s_vp3_ucode);
    else {
        rsxLoadVertexProgram(ctx, s_vp, s_vp_ucode);
        for (i = 0; i < 3; i++)                 /* not read: not fetched */
            rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0 + 1 + i, 0, 0, 0, 0,
                                     GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    }
    s_prog = p;
}

static void rx_BeginFrame(void)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 W = PS3_Video_Width(), H = PS3_Video_Height();

    if (!s_ready || !ctx || s_in_frame) return;

    PS3_Video_BeginFrame();
    s_in_frame = 1;
    s_tex_idle = 0;                       /* the frames before may still be drawing */
    if (s_tex_recent > 0) { s_tex_recent--; s_tex_dirty = 1; }   /* patch 72 */
    { static int lbl_init = 0;            /* the label from a known value */
      if (!lbl_init) { volatile u32 *l = (volatile u32 *)gcmGetLabelAddress(TEX_LABEL); if (l) *l = 0; lbl_init = 1; } }
    s_seg  = (u32)PS3_Video_FrameIndex() % RING_SEGMENTS;
    s_head = 0;

    set_area(W, H);
    s_off = pick_offscreen();
    if (s_off) PS3_Video_UseSurface(s_rt.offset, s_rt.pitch, s_rw, s_rh);
    clear_black(ctx, s_off ? s_rw : W, s_off ? s_rh : H);

    /* Clip space (x right, y up) onto the game area; nothing outside it. */
    if (s_off) set_viewport(ctx, 0, 0, s_rw, s_rh, s_rw, s_rh);
    else       set_viewport(ctx, s_vx, s_vy, s_vw, s_vh, W, H);

    /* The PSX: no depth, no culling here (the game culls), painter's order. */
    rsxSetDepthTestEnable(ctx, GCM_FALSE);
    rsxSetDepthWriteEnable(ctx, GCM_FALSE);
    rsxSetZMinMaxControl(ctx, GCM_TRUE, GCM_FALSE, GCM_FALSE);   /* the default */
    rsxSetStencilTestEnable(ctx, GCM_FALSE);
    rsxSetCullFaceEnable(ctx, GCM_FALSE);
    rsxSetAlphaTestEnable(ctx, GCM_FALSE);
    rsxSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
    s_depth = C1_DEPTH_OFF;

    s_prog = -1;
    use_program(ctx, 0);
    rsxLoadFragmentProgramLocation(ctx, s_fp, s_fp_off, GCM_LOCATION_RSX);
    s_cur_valid = 0;
    s_xf_n = 0;

    s_frames++;
    if ((s_frames % 600) == 1)
    {
        ps3_logf("[rsx] frame %u: last frame %u draws, %u vertices; %u KB of textures; waiting for the RSX before texture writes %.2f ms a frame (%u waits, %u writes without)",
                 (unsigned)s_frames, (unsigned)s_draws, (unsigned)s_verts,
                 (unsigned)(s_tex_bytes / 1024), (double)c1_rsx_texwait_us / 1000.0 / 600.0,
                 s_tex_syncs, s_tex_nosync);
        c1_rsx_texwait_us = 0;
        s_tex_syncs = s_tex_nosync = 0;
    }
    s_draws = 0;
    s_verts = 0;
}

static void present_offscreen(void);

/* The 16:9 depth test (c1_play.c's ot_draw, the RSX's owner): the PSX's
 * order for everything as before, writing its depth; then the fill (the
 * sides' polygons the 4:3 list leaves out) tested against it. Texels of
 * alpha 0 (the PSX's transparent ones, invisible anyway) write no depth. */
void PS3_Rsx_Depth(int mode)
{
    gcmContextData *ctx = PS3_Video_Context();

    int zt, zw;

    if (!s_ready || !ctx || mode == s_depth) return;
    if (!s_in_frame) rx_BeginFrame();
    s_depth = mode;
    zt = mode & C1_DEPTH_ZT;
    zw = mode & C1_DEPTH_ZW;
    mode &= ~(C1_DEPTH_ZT | C1_DEPTH_ZW);
    if (mode == C1_DEPTH_OFF) {
        rsxSetDepthTestEnable(ctx, GCM_FALSE);
        rsxSetDepthWriteEnable(ctx, GCM_FALSE);
        rsxSetAlphaTestEnable(ctx, GCM_FALSE);
        rsxSetStencilTestEnable(ctx, GCM_FALSE);
    }
    else if (mode == C1_DEPTH_DECAL) {      /* after the list: where its surface is, not over nearer things */
        rsxSetDepthTestEnable(ctx, GCM_TRUE);
        rsxSetDepthFunc(ctx, GCM_LEQUAL);
        rsxSetDepthWriteEnable(ctx, GCM_FALSE);
        rsxSetAlphaFunc(ctx, GCM_GREATER, 0);
        rsxSetAlphaTestEnable(ctx, GCM_TRUE);
        rsxSetStencilTestEnable(ctx, GCM_FALSE);
    }
    else {
        rsxSetDepthTestEnable(ctx, GCM_TRUE);
        int mark = mode == C1_DEPTH_MARK || mode == C1_DEPTH_MARK_SKY || mode == C1_DEPTH_MARK_FX;
        rsxSetDepthFunc(ctx, zt ? GCM_LEQUAL : mode == C1_DEPTH_WRITE || mode == C1_DEPTH_WRITE_NEAR || mark ? GCM_ALWAYS : GCM_LESS);
        rsxSetDepthWriteEnable(ctx, zw || !(mode == C1_DEPTH_TEST_NOWRITE || mark) ? GCM_TRUE : GCM_FALSE);
        rsxSetAlphaFunc(ctx, GCM_GREATER, 0);
        rsxSetAlphaTestEnable(ctx, GCM_TRUE);
        /* the list's opaque polygons mark the stencil; the fill shows
           where there is no mark (PS3_Rsx_FillBand) */
        rsxSetStencilTestEnable(ctx, GCM_TRUE);
        rsxSetTwoSidedStencilTestEnable(ctx, GCM_FALSE);
        rsxSetStencilMask(ctx, 0xff);
        if (mode == C1_DEPTH_WRITE || mode == C1_DEPTH_WRITE_NEAR || mode == C1_DEPTH_MARK) {
            /* patch 60: the opaque ones (their depth written) bit 4, the
               see-through ones bit 1: at the sides only the opaque ones'
               are cleared (PS3_Rsx_FillBand), there the depth decides
               against them; behind a see-through one (leaves, plants: no
               depth of theirs) the fill still does not draw */
            /* patch 61: the opaque ones 0x14: 4 (cleared at the sides and
               the 4:3 edges' band, PS3_Rsx_FillBand) and 0x10 (kept: the
               fill's see-through ones not over them there) */
            rsxSetStencilFunc(ctx, GCM_ALWAYS, mode == C1_DEPTH_MARK ? 0x01 : 0x14, 0xff);
            rsxSetStencilOp(ctx, GCM_KEEP, GCM_KEEP, GCM_REPLACE);
        }
        else if (mode == C1_DEPTH_MARK_FX) {     /* patch 61: bit 8 only, over what is there */
            rsxSetStencilFunc(ctx, GCM_ALWAYS, 0x08, 0xff);
            rsxSetStencilMask(ctx, 0x08);
            rsxSetStencilOp(ctx, GCM_KEEP, GCM_KEEP, GCM_REPLACE);
        }
        else if (mode == C1_DEPTH_MARK_SKY) {    /* bit 2 only: a list's mark over it stays */
            rsxSetStencilFunc(ctx, GCM_ALWAYS, 2, 0xff);
            rsxSetStencilMask(ctx, 0x02);
            rsxSetStencilOp(ctx, GCM_KEEP, GCM_KEEP, GCM_REPLACE);
        }
        else {
            /* the fill: no mark (0x10 apart for its opaque ones: where the
               list's opaque mark was cleared, the depth decides) */
            rsxSetStencilFunc(ctx, GCM_EQUAL, 0, mode == C1_DEPTH_TEST ? 0x0f : 0x1f);
            rsxSetStencilOp(ctx, GCM_KEEP, GCM_KEEP, GCM_KEEP);
        }
    }
}

/* The fill inside the PSX's own 4:3 picture only where the list drew
 * nothing opaque (the sky, holes): there the list leaves out on purpose what
 * would stand between the camera and Crash (leaves, walls); drawn by depth
 * they showed in front, flickering as the list changed (patch 32's video
 * 24). The list's opaque polygons marked the stencil (PS3_Rsx_Depth); here
 * the marks at the sides are cleared: there the depth alone decides. */
void PS3_Rsx_FillBand(float zoom, int marks, int band)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 vx = s_off ? 0 : s_vx, vw = s_off ? s_rw : s_vw;
    u32 sw = s_off ? s_rw : PS3_Video_Width(), sh = s_off ? s_rh : PS3_Video_Height();
    /* patch 61: the 4:3 view less its edges' band (band PSX pixels each
       side): in 4:3 the band alone, in 16:9 the sides and the band */
    float half = (256.0f - (float)band) * zoom * s_xscale;   /* clip space */
    int a, b;

    if (!s_ready || !ctx) return;
    if (!s_in_frame) rx_BeginFrame();
    if (half >= 1.0f) return;                        /* nothing outside it */
    if (half < 0.0f) half = 0.0f;
    a = (int)((1.0f - half) * 0.5f * (float)vw);     /* the left side's end */
    b = (int)((1.0f + half) * 0.5f * (float)vw + 0.999f);   /* the right side's start */
    rsxSetStencilMask(ctx, (u32)marks);       /* only these bits cleared */
    rsxSetClearDepthStencil(ctx, 0xffffff00u);
    if (a > 0) {
        rsxSetScissor(ctx, 0, 0, vx + a, sh);
        rsxClearSurface(ctx, GCM_CLEAR_S);
    }
    if (b < (int)vw) {
        rsxSetScissor(ctx, vx + b, 0, sw - (vx + b), sh);
        rsxClearSurface(ctx, GCM_CLEAR_S);
    }
    /* patch 63: back to the game area's (set_viewport), not the whole
       screen: the fill's passes after this went unclipped outside it (the
       4:3 bars, the overscan's border) */
    if (s_off) rsxSetScissor(ctx, 0, 0, (u16)s_rw, (u16)s_rh);
    else       rsxSetScissor(ctx, (u16)s_vx, (u16)s_vy, (u16)s_vw, (u16)s_vh);
    rsxSetStencilMask(ctx, 0xff);
}

static void rx_EndFrame(void)
{
    if (!s_ready) return;
    if (!s_in_frame) rx_BeginFrame();     /* a frame with nothing drawn: black */
    if (s_off) present_offscreen();
    s_in_frame = 0;
    if (c1_rsx_sync) rsx_idle();          /* the test: the RSX done before the flip */
    PS3_Video_EndFrame();
}

/* ------------------------------------------------------------------ */

static void apply_state(gcmContextData *ctx, rtex_t *tex, int blend)
{
    if (!s_cur_valid || blend != s_cur_blend) {
        switch (blend) {
        case C1_BLEND_NONE:
            rsxSetBlendEnable(ctx, GCM_FALSE);
            break;
        case C1_BLEND_ADD:
            rsxSetBlendEnable(ctx, GCM_TRUE);
            rsxSetBlendEquation(ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
            rsxSetBlendFunc(ctx, GCM_ONE, GCM_ONE, GCM_ONE, GCM_ONE);
            break;
        case C1_BLEND_SUB:                     /* dst - src, as the PSX's mode 2 */
            /* patch 65: it was dst * (1 - src) - src (c1's gl.c): a shade
               took what was under it nearly to black, more the brighter it
               was (the bonus round's drum under the planks; lit or black
               as the list put the shade over it or under it while moving) */
            rsxSetBlendEnable(ctx, GCM_TRUE);
            rsxSetBlendEquation(ctx, GCM_FUNC_REVERSE_SUBTRACT, GCM_FUNC_REVERSE_SUBTRACT);
            rsxSetBlendFunc(ctx, GCM_ONE, GCM_ONE, GCM_ONE, GCM_ONE);
            break;
        default:                               /* C1_BLEND_ALPHA */
            rsxSetBlendEnable(ctx, GCM_TRUE);
            rsxSetBlendEquation(ctx, GCM_FUNC_ADD, GCM_FUNC_ADD);
            rsxSetBlendFunc(ctx, GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA,
                            GCM_SRC_ALPHA, GCM_ONE_MINUS_SRC_ALPHA);
            break;
        }
    }
    if (!s_cur_valid || tex != s_cur_tex || s_tex_dirty) {
        if (s_tex_dirty) {
            tex_invalidate(ctx);
            s_tex_dirty = 0;
        }
        rsxLoadTexture(ctx, 0, &tex->gt);
        rsxTextureControl(ctx, 0, GCM_TRUE, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
        rsxTextureFilter(ctx, 0, 0, s_filter ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST,
                         s_filter ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST,
                         GCM_TEXTURE_CONVOLUTION_QUINCUNX);
        rsxTextureWrapMode(ctx, 0, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE,
                           GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                           GCM_TEXTURE_ZFUNC_NEVER, 0);
    }
    s_cur_tex = tex;
    s_cur_blend = blend;
    s_cur_valid = 1;
}

/* Patch 63: the ring's cache lines that a batch fills whole are zeroed in
 * the cache (dcbz, 128 bytes on the Cell's PPU) instead of read from memory
 * first: the ring (18 MB, each segment written once every three frames) is
 * never in the cache, and every vertex written cost a line read from main
 * memory before the write (the render thread's vertices, 80 bytes each with
 * the GPU renderer). Only lines wholly inside [p, p + bytes): the partial
 * ones at the ends may hold the batch before's (still for the RSX to read). */
static inline void ring_claim(uint8_t *p, u32 bytes)
{
    uintptr_t a = ((uintptr_t)p + 127) & ~(uintptr_t)127;
    uintptr_t e = ((uintptr_t)p + bytes) & ~(uintptr_t)127;

    if (s_ring_loc != GCM_LOCATION_CELL) return;     /* RSX memory: not cached */
    for (; a < e; a += 128)
        __asm__ volatile ("dcbz 0,%0" : : "r"(a) : "memory");
}

static void draw_verts(const c1_dvert_t *v, int n, rtex_t *tex, int blend, int shade)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 bytes, off;
    rvert_t *o;
    uint8_t p0 = shade == C1_SHADE_COLOR ? 0 : 255;
    uint8_t p1 = shade == C1_SHADE_TEX2X ? 255 : 0;
    int i;

    if (!s_ready || !ctx || n < 3) return;
    if (!s_in_frame) rx_BeginFrame();
    s_tex_idle = 0;

    bytes = (u32)n * (u32)sizeof(rvert_t);
    if (s_head + bytes > RING_SEG_SIZE) {
        /* What the RSX has not read yet is not overwritten: the batch is dropped. */
        if (!s_warned_full) {
            ps3_logf("[rsx] *** vertex segment full (%u + %u > %u): triangles dropped ***",
                     (unsigned)s_head, (unsigned)bytes, (unsigned)RING_SEG_SIZE);
            s_warned_full = 1;
        }
        return;
    }
    o = (rvert_t *)(s_ring + s_seg * RING_SEG_SIZE + s_head);
    off = s_ring_off + s_seg * RING_SEG_SIZE + s_head;
    ring_claim((uint8_t *)o, bytes);
    for (i = 0; i < n; i++, o++) {
        o->x = v[i].x * s_xscale;
        o->y = v[i].y * (-1.0f / 120.0f);      /* the PSX's y goes down */
        o->z = s_depth ? v[i].z : 0.0f;
        o->w = 1.0f;
        o->u = v[i].u;
        o->v = v[i].v;
        o->col[0] = v[i].r; o->col[1] = v[i].g; o->col[2] = v[i].b; o->col[3] = v[i].a;
        o->par[0] = p0; o->par[1] = p1; o->par[2] = 0; o->par[3] = 0;
    }
    s_head = (s_head + bytes + 15u) & ~15u;

    apply_state(ctx, tex, blend);
    use_program(ctx, 0);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_POS, 0, off + 0,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0, 0, off + 16,
                             sizeof(rvert_t), 2, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, off + 24,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR1, 0, off + 28,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, (u32)n);

    s_draws++;
    s_verts += (u32)n;
    if (s_frames == 1 && s_draws == 1)
        ps3_logf("[rsx] first draw: %d vertices", n);
}

static void rx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade)
{
    rtex_t *t = &s_tex[0];

    if (shade != C1_SHADE_COLOR && tex > 0 && tex <= MAX_TEX && s_tex[tex].used)
        t = &s_tex[tex];
    else
        shade = C1_SHADE_COLOR;
    draw_verts(v, n, t, blend, shade);
}

/* the GPU renderer: the transforms of the frame, the game's (the model to
 * the PSX screen) put in clip space as draw_verts does with the screen */
int PS3_Rsx_Filtering(void) { return s_filter; }

void PS3_Rsx_TexDims(int id, int *w, int *h)
{
    *w = *h = 0;
    if (id > 0 && id <= MAX_TEX && s_tex[id].used) { *w = s_tex[id].w; *h = s_tex[id].h; }
}

static void rx_SetTransforms(const float *xf, int count)
{
    int i, k;

    if (!s_ready) return;
    if (!s_in_frame) rx_BeginFrame();      /* s_xscale is this frame's */
    if (count > C1_XF_MAX) count = C1_XF_MAX;
    for (i = 0; i < count; i++, xf += C1_XF_FLOATS)
        for (k = 0; k < 4; k++) {
            s_xf[i][k]     = xf[k] * s_xscale;
            s_xf[i][4 + k] = xf[4 + k] * (-1.0f / 120.0f);   /* the PSX's y goes down */
            s_xf[i][8 + k] = xf[8 + k];
        }
    s_xf_n = count;
}

static void draw_verts3(const c1_gvert_t *v, int n, rtex_t *tex, int blend, int shade)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 bytes, off;
    rvert3_t *o;
    uint8_t p0 = shade == C1_SHADE_COLOR ? 0 : 255;
    uint8_t p1 = shade == C1_SHADE_TEX2X ? 255 : 0;
    int dm = s_depth & ~(C1_DEPTH_ZT | C1_DEPTH_ZW);
    /* patch 66: the marks tested or written by depth (C1_DEPTH_ZT, ZW) with their own */
    uint8_t p2 = dm == C1_DEPTH_OFF || ((dm == C1_DEPTH_MARK || dm == C1_DEPTH_MARK_SKY || dm == C1_DEPTH_MARK_FX) && !(s_depth & (C1_DEPTH_ZT | C1_DEPTH_ZW))) ? 0
               : s_depth == C1_DEPTH_WRITE_NEAR ? 128 : 255;   /* c1_vp3's z */
    uint8_t p3 = s_depth == C1_DEPTH_TEST || s_depth == C1_DEPTH_TEST_NOWRITE ? 255 : 0;  /* the fill's 2% */
    int i, m;

    if (!s_ready || !ctx || n < 3) return;
    if (!s_in_frame) rx_BeginFrame();
    s_tex_idle = 0;

    bytes = (u32)n * (u32)sizeof(rvert3_t);
    if (s_head + bytes > RING_SEG_SIZE) {
        if (!s_warned_full) {
            ps3_logf("[rsx] *** vertex segment full (%u + %u > %u): triangles dropped ***",
                     (unsigned)s_head, (unsigned)bytes, (unsigned)RING_SEG_SIZE);
            s_warned_full = 1;
        }
        return;
    }
    o = (rvert3_t *)(s_ring + s_seg * RING_SEG_SIZE + s_head);
    off = s_ring_off + s_seg * RING_SEG_SIZE + s_head;
    ring_claim((uint8_t *)o, bytes);
    for (i = 0; i < n; i++, o++) {
        m = v[i].m;
        if (m < 0 || m >= s_xf_n) m = 0;
        o->x = v[i].x;
        o->y = v[i].y;
        o->z = v[i].z;
        o->w = 1.0f;
        o->u = v[i].u;
        o->v = v[i].v;
        o->col[0] = v[i].r; o->col[1] = v[i].g; o->col[2] = v[i].b; o->col[3] = v[i].a;
        o->par[0] = p0; o->par[1] = p1; o->par[2] = p2; o->par[3] = p3;
        if (m < 2 && p2 == 255 && v[i].z > 0.0f) {
            /* a primitive the game put on the screen itself (a sprite, the
               QoL ring, a world polygon done the PSX's way) where its depth
               counts: the screen's rows have w 1, so c1_vp3's depth was
               1 - 32 and the RSX clipped it all (the bonus token, the ring
               never seen). Homogeneous at its own depth (the PSX's z, as
               the worlds' w): the same place on the screen, its depth
               right; 0.4% nearer in the decal pass, as soft.c's */
            float zz = v[i].z * (s_depth == C1_DEPTH_DECAL ? 0.996f : 1.0f);
            int k;
            for (k = 0; k < 8; k++) o->r[k] = s_xf[m][k] * zz;
            o->r[8] = o->r[9] = o->r[10] = 0.0f;
            o->r[11] = zz;
        }
        else memcpy(o->r, s_xf[m], sizeof(o->r));
    }
    s_head = (s_head + bytes + 15u) & ~15u;

    apply_state(ctx, tex, blend);
    use_program(ctx, 1);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_POS, 0, off + 0,
                             sizeof(rvert3_t), 4, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0, 0, off + 16,
                             sizeof(rvert3_t), 2, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, off + 24,
                             sizeof(rvert3_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR1, 0, off + 28,
                             sizeof(rvert3_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    for (i = 0; i < 3; i++)
        rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0 + 1 + i, 0, off + 32 + 16 * i,
                                 sizeof(rvert3_t), 4, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, (u32)n);

    s_draws++;
    s_verts += (u32)n;
}

static void rx_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade)
{
    rtex_t *t = &s_tex[0];

    if (shade != C1_SHADE_COLOR && tex > 0 && tex <= MAX_TEX && s_tex[tex].used)
        t = &s_tex[tex];
    else
        shade = C1_SHADE_COLOR;
    draw_verts3(v, n, t, blend, shade);
}

static void rx_Image(int w, int h, const uint32_t *pix, int x, int y)
{
    rtex_t *t;
    c1_dvert_t v[6];
    float x0 = (float)x, y0 = (float)y, x1 = x0 + w, y1 = y0 + h;
    float u1 = (float)w / IMG_W, v1 = (float)h / IMG_H;
    int i;

    if (!s_ready || w <= 0 || h <= 0 || w > IMG_W || h > IMG_H) return;
    if (!s_in_frame) rx_BeginFrame();            /* s_frames is this frame's */
    t = &s_img[s_frames % IMG_COPIES];           /* not one the RSX may still read */
    tex_write(t, 0, 0, w, h, pix, 0);   /* not a copy the RSX may still read */
    for (i = 0; i < 6; i++) { v[i].r = v[i].g = v[i].b = v[i].a = 255; }
    v[0].x = x0; v[0].y = y0; v[0].u = 0;  v[0].v = 0;
    v[1].x = x1; v[1].y = y0; v[1].u = u1; v[1].v = 0;
    v[2].x = x1; v[2].y = y1; v[2].u = u1; v[2].v = v1;
    v[3] = v[2];
    v[4].x = x0; v[4].y = y1; v[4].u = 0;  v[4].v = v1;
    v[5] = v[0];
    draw_verts(v, 6, t, C1_BLEND_NONE, C1_SHADE_TEX1X);
}

/* The smaller picture (240p, 480p) onto the screen's game area, scaled:
 * sharp, or smooth with the Smooth textures option. */
static void present_offscreen(void)
{
    static const float px[6] = { -1.0f, 1.0f, 1.0f, 1.0f, -1.0f, -1.0f };
    static const float py[6] = {  1.0f, 1.0f, -1.0f, -1.0f, -1.0f, 1.0f };
    gcmContextData *ctx = PS3_Video_Context();
    u32 W = PS3_Video_Width(), H = PS3_Video_Height();
    u32 bytes = 6 * (u32)sizeof(rvert_t), off;
    rvert_t *o;
    int i;

    s_off = 0;
    PS3_Video_UseScreen();
    clear_black(ctx, W, H);
    set_viewport(ctx, s_vx, s_vy, s_vw, s_vh, W, H);
    s_cur_valid = 0;
    if (s_head + bytes > RING_SEG_SIZE) return;

    o = (rvert_t *)(s_ring + s_seg * RING_SEG_SIZE + s_head);
    off = s_ring_off + s_seg * RING_SEG_SIZE + s_head;
    for (i = 0; i < 6; i++, o++) {
        o->x = px[i];
        o->y = py[i];
        o->z = 0.0f;
        o->w = 1.0f;
        o->u = (px[i] + 1.0f) * 0.5f;
        o->v = (1.0f - py[i]) * 0.5f;      /* the surface's first row is the top */
        o->col[0] = o->col[1] = o->col[2] = o->col[3] = 255;
        o->par[0] = 255; o->par[1] = 0; o->par[2] = 0; o->par[3] = 0;   /* C1_SHADE_TEX1X */
    }
    s_head = (s_head + bytes + 15u) & ~15u;

    s_rt.gt.width  = (u16)s_rw;            /* uv 0..1 over the part drawn */
    s_rt.gt.height = (u16)s_rh;
    tex_invalidate(ctx);
    rsxSetBlendEnable(ctx, GCM_FALSE);
    rsxLoadTexture(ctx, 0, &s_rt.gt);
    rsxTextureControl(ctx, 0, GCM_TRUE, 0, 0, GCM_TEXTURE_MAX_ANISO_1);
    rsxTextureFilter(ctx, 0, 0, s_filter ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST,
                     s_filter ? GCM_TEXTURE_LINEAR : GCM_TEXTURE_NEAREST,
                     GCM_TEXTURE_CONVOLUTION_QUINCUNX);
    rsxTextureWrapMode(ctx, 0, GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_CLAMP_TO_EDGE,
                       GCM_TEXTURE_CLAMP_TO_EDGE, GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
                       GCM_TEXTURE_ZFUNC_NEVER, 0);
    use_program(ctx, 0);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_POS, 0, off + 0,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0, 0, off + 16,
                             sizeof(rvert_t), 2, GCM_VERTEX_DATA_TYPE_F32, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, off + 24,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR1, 0, off + 28,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, s_ring_loc);
    rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, 6);
    s_cur_valid = 0;
}

/* ------------------------------------------------------------------ */

static void rt_drain(void);

int PS3_Rsx_TexCreate(int w, int h, const uint32_t *pix)
{
    int id;

    rt_drain();                         /* the render thread idle: the table is ours */
    if (!s_ready || w <= 0 || h <= 0 || w > 4096 || h > 4096) return 0;
    for (id = 1; id <= MAX_TEX; id++)
        if (!s_tex[id].used) break;
    if (id > MAX_TEX) {
        ps3_log("[rsx] *** no free texture slot ***");
        return 0;
    }
    if (tex_alloc(&s_tex[id], w, h) < 0) return 0;
    if (pix) tex_write(&s_tex[id], 0, 0, w, h, pix, 1);
    ps3_logf("[rsx] texture %d: %dx%d (%u KB of textures)", id, w, h, (unsigned)(s_tex_bytes / 1024));
    return id;
}

static void rx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix, int sync)
{
    if (id <= 0 || id > MAX_TEX || !s_tex[id].used) return;
    tex_write(&s_tex[id], x, y, w, h, pix, sync);
}

void PS3_Rsx_TexDelete(int id)
{
    rtex_t *t;

    if (id <= 0 || id > MAX_TEX || !s_tex[id].used) return;
    rt_drain();
    t = &s_tex[id];
    /* Only at level changes (tex.c), between frames: the RSX is told to
     * finish first rather than keep a free list. */
    rsxFinish(PS3_Video_Context(), 1);
    rsxFree(t->data);
    s_tex_bytes -= t->pitch * t->h;
    t->used = 0;
    if (s_cur_tex == t) s_cur_valid = 0;
}

/* ------------------------------------------------------------------ */
/* THE RENDER THREAD (patch 23): the PPU's second hardware thread draws the
 * frame while the game works out the next one. Every PS3_Rsx_ call of the
 * game's thread goes into a queue (with a copy of its vertices, pixels...)
 * and this thread does them in order: the RSX's commands come from it only.
 * The game's ordering table goes as the list of its primitives (c1_play.c),
 * and the vertices are made here. The game is at most one frame ahead
 * (PS3_Rsx_EndFrame waits), and its primitives' memory is used again only
 * once this thread is done with it (PS3_Rsx_WaitFrames, c1_glue.c).
 * Off (nothread.txt in USRDIR, Select + R3 with logs.txt): as before. */

enum { Q_SKIP = 1, Q_BEGIN, Q_END, Q_DRAW, Q_DRAW3, Q_XFORMS, Q_IMAGE, Q_DISPLAY,
       Q_OVERSCAN, Q_RATE, Q_TEXSUB, Q_CALL };

typedef struct { u32 type, size, a, b; } qh_t;      /* 16 bytes, then the payload */
typedef struct { int tex, blend, shade, n; } qdraw_t;
typedef struct { int w, h, x, y; } qimg_t;
typedef struct { void (*fn)(void *); u32 pad; } qcall_t;

#define Q_BYTES (16 * 1024 * 1024)
static u8 *s_q = NULL;
static volatile u32 s_qw = 0, s_qr = 0;           /* bytes written, read (wrap at 2^32) */
static volatile u32 s_fin = 0, s_fout = 0;        /* frames queued, done */
static sys_mutex_t s_qm;
static sys_cond_t s_qdata, s_qspace;
static sys_ppu_thread_t s_rt_thr = 0;
static volatile int s_rt_on = 0, s_rt_quit = 0;
static u32 s_qpos, s_qsize;                       /* the entry being written */
static unsigned long long s_rt_us = 0;            /* this thread's work, for [perf] */
static unsigned long long s_gamewait_us = 0;   /* [perf] */
extern unsigned long long C1_TimeUs(void);

static int on_rt(void)
{
    sys_ppu_thread_t id;

    if (!s_rt_on) return 1;
    sysThreadGetId(&id);
    return id == s_rt_thr;
}

static void *q_begin(u32 type, u32 payload)
{
    u32 size = (u32)((sizeof(qh_t) + payload + 15) & ~15u), pos, room;

    sysMutexLock(s_qm, 0);
    for (;;) {
        pos = s_qw % Q_BYTES;
        room = Q_BYTES - pos;
        if (Q_BYTES - (s_qw - s_qr) >= (size > room ? room + size : size)) break;
        sysCondWait(s_qspace, 0);
    }
    if (size > room) {                            /* a skip to the start */
        qh_t *h = (qh_t *)(s_q + pos);
        h->type = Q_SKIP; h->size = room;
        __asm__ volatile ("lwsync" ::: "memory");
        s_qw += room;
        pos = 0;
    }
    sysMutexUnlock(s_qm);
    s_qpos = pos; s_qsize = size;
    ((qh_t *)(s_q + pos))->type = type;
    return s_q + pos + sizeof(qh_t);
}

static void q_end(void)
{
    ((qh_t *)(s_q + s_qpos))->size = s_qsize;
    __asm__ volatile ("lwsync" ::: "memory");
    sysMutexLock(s_qm, 0);
    s_qw += s_qsize;
    sysCondSignal(s_qdata);
    sysMutexUnlock(s_qm);
}

static void rt_do(qh_t *h)
{
    u8 *p = (u8 *)(h + 1);

    switch (h->type) {
    case Q_BEGIN:   rx_BeginFrame(); break;
    case Q_END:     rx_EndFrame(); break;
    case Q_DRAW:  { qdraw_t *d = (qdraw_t *)p; rx_Draw((const c1_dvert_t *)(d + 1), d->n, d->tex, d->blend, d->shade); break; }
    case Q_DRAW3: { qdraw_t *d = (qdraw_t *)p; rx_Draw3((const c1_gvert_t *)(d + 1), d->n, d->tex, d->blend, d->shade); break; }
    case Q_XFORMS:  rx_SetTransforms((const float *)p, (int)h->a); break;
    case Q_IMAGE: { qimg_t *m = (qimg_t *)p; rx_Image(m->w, m->h, (const uint32_t *)(m + 1), m->x, m->y); break; }
    case Q_DISPLAY: { int *v = (int *)p; rx_SetDisplay(v[0], v[1], v[2]); break; }
    case Q_OVERSCAN: rx_SetOverscan((int)h->a); break;
    case Q_RATE:    rx_SetFrameRate((int)h->a); break;
    case Q_TEXSUB: { int *v = (int *)p; rx_TexSub(v[0], v[1], v[2], v[3], v[4], (const uint32_t *)(v + 8), v[5]); break; }
    case Q_CALL:  { qcall_t *c = (qcall_t *)p; c->fn(c + 1); break; }
    default: break;
    }
}

/* the crash trace (logs.txt): the render thread's commands, but the draws,
   from the title's level on (c1_glue.c, C1_TraceRt) */
static volatile int s_tr_on;
static volatile unsigned s_tr_frame;
void C1_TraceRt(int on, unsigned frame) { s_tr_frame = frame; s_tr_on = on; }

static void rt_main(void *arg)
{
    qh_t *h;
    unsigned long long t0;

    (void)arg;
    sysThreadGetId((sys_ppu_thread_t *)&s_rt_thr);
    for (;;) {
        sysMutexLock(s_qm, 0);
        while (s_qr == s_qw && !s_rt_quit) sysCondWait(s_qdata, 0);
        if (s_qr == s_qw && s_rt_quit) { sysMutexUnlock(s_qm); break; }
        sysMutexUnlock(s_qm);
        __asm__ volatile ("lwsync" ::: "memory");
        h = (qh_t *)(s_q + s_qr % Q_BYTES);
        t0 = C1_TimeUs();
        if (s_tr_on && h->type != Q_DRAW && h->type != Q_DRAW3)
            ps3_trace(1, 'q', (int)h->type, (int)h->size, (int)(s_qr % Q_BYTES), s_tr_frame);
        if (h->type != Q_SKIP) rt_do(h);
        s_rt_us += C1_TimeUs() - t0;
        sysMutexLock(s_qm, 0);
        s_qr += h->size;
        if (h->type == Q_END) s_fout++;
        sysCondSignal(s_qspace);
        sysMutexUnlock(s_qm);
    }
    sysThreadExit(0);
}

int PS3_Rsx_StartThread(void)
{
    sys_mutex_attr_t ma;
    sys_cond_attr_t ca;
    sys_ppu_thread_t id;

    if (s_rt_on || !s_ready) return 0;
    if (!s_q) s_q = (u8 *)memalign(128, Q_BYTES);
    if (!s_q) { ps3_log("[rsx] *** no memory for the render thread's queue ***"); return -1; }
    memset(&ma, 0, sizeof(ma));
    ma.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    ma.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    ma.attr_pshared = SYS_MUTEX_ATTR_NOT_PSHARED;
    ma.attr_adaptive = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
    strcpy(ma.name, "c1rq");
    if (sysMutexCreate(&s_qm, &ma) != 0) return -1;
    memset(&ca, 0, sizeof(ca));
    ca.attr_pshared = SYS_COND_ATTR_PSHARED;
    strcpy(ca.name, "c1rd");
    if (sysCondCreate(&s_qdata, s_qm, &ca) != 0) return -1;
    strcpy(ca.name, "c1rs");
    if (sysCondCreate(&s_qspace, s_qm, &ca) != 0) return -1;
    s_qw = s_qr = 0; s_fin = s_fout = 0; s_rt_quit = 0;
    if (sysThreadCreate(&id, rt_main, NULL, 1000, 256 * 1024, THREAD_JOINABLE, "c1render") != 0) {
        ps3_log("[rsx] *** the render thread did not start ***");
        return -1;
    }
    s_rt_thr = id;
    __asm__ volatile ("sync" ::: "memory");
    s_rt_on = 1;
    ps3_log("[rsx] render thread on: the frame is drawn while the game works out the next");
    return 0;
}

static void rt_drain(void)
{
    if (!s_rt_on || on_rt()) return;
    sysMutexLock(s_qm, 0);
    while (s_qr != s_qw) sysCondWait(s_qspace, 0);
    sysMutexUnlock(s_qm);
    __asm__ volatile ("lwsync" ::: "memory");
}

void PS3_Rsx_StopThread(void)
{
    u64 ret;

    if (!s_rt_on) return;
    rt_drain();
    sysMutexLock(s_qm, 0);
    s_rt_quit = 1;
    sysCondSignal(s_qdata);
    sysMutexUnlock(s_qm);
    sysThreadJoin(s_rt_thr, &ret);
    s_rt_on = 0;
    sysCondDestroy(s_qdata);
    sysCondDestroy(s_qspace);
    sysMutexDestroy(s_qm);
    ps3_log("[rsx] render thread off");
}

int PS3_Rsx_ThreadOn(void) { return s_rt_on; }

/* the game's thread: at most maxpending frames still to draw */
void PS3_Rsx_WaitFrames(int maxpending)
{
    unsigned long long t0;

    if (!s_rt_on || on_rt()) return;
    t0 = C1_TimeUs();
    sysMutexLock(s_qm, 0);
    while ((int)(s_fin - s_fout) > maxpending) sysCondWait(s_qspace, 0);
    sysMutexUnlock(s_qm);
    s_gamewait_us += C1_TimeUs() - t0;
    __asm__ volatile ("lwsync" ::: "memory");
}

unsigned long long PS3_Rsx_RenderUs(void)
{
    unsigned long long t = s_rt_us;
    s_rt_us = 0;
    return t;
}

/* [perf], since the last call: the render thread's work without its waits
 * for a free framebuffer; those waits; (gpu: 0); the game thread
 * waiting for the render thread */
void PS3_Rsx_Stats(unsigned long long *work, unsigned long long *flipwait,
                   unsigned long long *gpu, unsigned long long *gamewait)
{
    unsigned long long rt = PS3_Rsx_RenderUs(), fw = PS3_Video_FlipWaitUs();
    *work = rt > fw ? rt - fw : 0;
    if (!s_rt_on) *work = 0;
    *flipwait = fw;
    *gpu = 0;   /* RSX timestamps (patch 24) hung the RSX: not measured */
    *gamewait = s_gamewait_us; s_gamewait_us = 0;
}

/* ---- the calls: here, or into the queue ---- */

void PS3_Rsx_BeginFrame(void)
{
    if (on_rt()) { rx_BeginFrame(); return; }
    q_begin(Q_BEGIN, 0); q_end();
}

void PS3_Rsx_EndFrame(void)
{
    if (on_rt()) { rx_EndFrame(); return; }
    q_begin(Q_END, 0); q_end();
    s_fin++;
    PS3_Rsx_WaitFrames(1);              /* at most this frame and the one being drawn */
}

void PS3_Rsx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade)
{
    qdraw_t *d;

    if (on_rt()) { rx_Draw(v, n, tex, blend, shade); return; }
    if (n <= 0) return;
    d = (qdraw_t *)q_begin(Q_DRAW, sizeof(qdraw_t) + (u32)n * sizeof(c1_dvert_t));
    d->tex = tex; d->blend = blend; d->shade = shade; d->n = n;
    memcpy(d + 1, v, (size_t)n * sizeof(c1_dvert_t));
    q_end();
}

void PS3_Rsx_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade)
{
    qdraw_t *d;

    if (on_rt()) { rx_Draw3(v, n, tex, blend, shade); return; }
    if (n <= 0) return;
    d = (qdraw_t *)q_begin(Q_DRAW3, sizeof(qdraw_t) + (u32)n * sizeof(c1_gvert_t));
    d->tex = tex; d->blend = blend; d->shade = shade; d->n = n;
    memcpy(d + 1, v, (size_t)n * sizeof(c1_gvert_t));
    q_end();
}

void PS3_Rsx_SetTransforms(const float *xf, int count)
{
    void *p;

    if (on_rt()) { rx_SetTransforms(xf, count); return; }
    if (count > C1_XF_MAX) count = C1_XF_MAX;
    p = q_begin(Q_XFORMS, (u32)count * C1_XF_FLOATS * sizeof(float));
    ((qh_t *)(s_q + s_qpos))->a = (u32)count;
    memcpy(p, xf, (size_t)count * C1_XF_FLOATS * sizeof(float));
    q_end();
}

void PS3_Rsx_Image(int w, int h, const uint32_t *pix, int x, int y)
{
    qimg_t *m;

    if (on_rt()) { rx_Image(w, h, pix, x, y); return; }
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024) return;
    m = (qimg_t *)q_begin(Q_IMAGE, sizeof(qimg_t) + (u32)(w * h) * 4);
    m->w = w; m->h = h; m->x = x; m->y = y;
    memcpy(m + 1, pix, (size_t)w * h * 4);
    q_end();
}

void PS3_Rsx_SetDisplay(int filter, int wide, int res)
{
    int *v;

    if (on_rt()) { rx_SetDisplay(filter, wide, res); return; }
    v = (int *)q_begin(Q_DISPLAY, 16);
    v[0] = filter; v[1] = wide; v[2] = res;
    q_end();
}

void PS3_Rsx_SetOverscan(int percent)
{
    if (on_rt()) { rx_SetOverscan(percent); return; }
    q_begin(Q_OVERSCAN, 0);
    ((qh_t *)(s_q + s_qpos))->a = (u32)percent;
    q_end();
}

void PS3_Rsx_SetFrameRate(int fps)
{
    if (on_rt()) { rx_SetFrameRate(fps); return; }
    q_begin(Q_RATE, 0);
    ((qh_t *)(s_q + s_qpos))->a = (u32)fps;
    q_end();
}

void PS3_Rsx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix, int sync)
{
    int *v;

    if (on_rt()) { rx_TexSub(id, x, y, w, h, pix, sync); return; }
    if (w <= 0 || h <= 0) return;
    v = (int *)q_begin(Q_TEXSUB, 32 + (u32)(w * h) * 4);
    v[0] = id; v[1] = x; v[2] = y; v[3] = w; v[4] = h; v[5] = sync;
    memcpy(v + 8, pix, (size_t)w * h * 4);
    q_end();
}

/* fn(arg) on the render thread, in order (arg: size bytes, copied) */
void *PS3_Rsx_CallBegin(void (*fn)(void *), u32 size)
{
    qcall_t *c;

    if (on_rt()) return NULL;           /* (the caller does it itself) */
    c = (qcall_t *)q_begin(Q_CALL, sizeof(qcall_t) + size);
    c->fn = fn;
    return c + 1;
}

void PS3_Rsx_CallEnd(void) { q_end(); }
