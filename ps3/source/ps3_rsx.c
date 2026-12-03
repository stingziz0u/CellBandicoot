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
#include <unistd.h>

#include <ppu-types.h>
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>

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

/* What the RSX currently has. */
static int      s_cur_valid = 0;
static rtex_t  *s_cur_tex = NULL;
static int      s_cur_blend = -1;

/* The 4:3 game area on the output. */
static u32      s_vx, s_vy, s_vw, s_vh;

static u32      s_frames = 0, s_draws = 0, s_verts = 0;

/* ------------------------------------------------------------------ */

static int s_filter = 0, s_wide = 0, s_res = 2;    /* Options */
static float s_xscale = 1.0f / 256.0f;  /* the game's x to clip space */
static int s_overscan = 0;               /* Options: TV overscan, % */

/* the smaller picture (240p, 480p): drawn here, then scaled to the screen */
static rtex_t s_rt;
static int    s_off = 0;                /* this frame goes through s_rt */
static u32    s_rw, s_rh;               /* its size this frame */

void PS3_Rsx_SetDisplay(int filter, int wide, int res)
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

void PS3_Rsx_SetOverscan(int percent)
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

static void tex_write(rtex_t *t, int x, int y, int w, int h, const uint32_t *pix)
{
    int i, j;

    if (!pix || x < 0 || y < 0 || x + w > t->w || y + h > t->h) return;
    for (j = 0; j < h; j++) {
        u32 *dst = (u32 *)((uint8_t *)t->data + (u32)(y + j) * t->pitch) + x;
        const uint32_t *src = pix + (u32)j * (u32)w;
        for (i = 0; i < w; i++) dst[i] = to_argb(src[i]);
    }
    s_tex_dirty = 1;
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
    tex_write(&s_tex[0], 0, 0, 16, 16, white);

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

void PS3_Rsx_SetFrameRate(int fps)
{
    PS3_Video_SetFrameRate(fps);
}

static void clear_black(gcmContextData *ctx, u32 w, u32 h)
{
    rsxSetScissor(ctx, 0, 0, w, h);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G |
                         GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetDepthWriteEnable(ctx, GCM_TRUE);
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

void PS3_Rsx_BeginFrame(void)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 W = PS3_Video_Width(), H = PS3_Video_Height();

    if (!s_ready || !ctx || s_in_frame) return;

    PS3_Video_BeginFrame();
    s_in_frame = 1;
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
    rsxSetCullFaceEnable(ctx, GCM_FALSE);
    rsxSetAlphaTestEnable(ctx, GCM_FALSE);
    rsxSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);

    s_prog = -1;
    use_program(ctx, 0);
    rsxLoadFragmentProgramLocation(ctx, s_fp, s_fp_off, GCM_LOCATION_RSX);
    s_cur_valid = 0;
    s_xf_n = 0;

    s_frames++;
    if ((s_frames % 600) == 1)
        ps3_logf("[rsx] frame %u: last frame %u draws, %u vertices; %u KB of textures",
                 (unsigned)s_frames, (unsigned)s_draws, (unsigned)s_verts,
                 (unsigned)(s_tex_bytes / 1024));
    s_draws = 0;
    s_verts = 0;
}

static void present_offscreen(void);

void PS3_Rsx_EndFrame(void)
{
    if (!s_ready) return;
    if (!s_in_frame) PS3_Rsx_BeginFrame();     /* a frame with nothing drawn: black */
    if (s_off) present_offscreen();
    s_in_frame = 0;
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
        case C1_BLEND_SUB:                     /* dst * (1 - src) - src */
            rsxSetBlendEnable(ctx, GCM_TRUE);
            rsxSetBlendEquation(ctx, GCM_FUNC_REVERSE_SUBTRACT, GCM_FUNC_REVERSE_SUBTRACT);
            rsxSetBlendFunc(ctx, GCM_ONE, GCM_ONE_MINUS_SRC_COLOR, GCM_ONE, GCM_ONE_MINUS_SRC_COLOR);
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
            __asm__ volatile("sync" ::: "memory");
            rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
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

static void draw_verts(const c1_dvert_t *v, int n, rtex_t *tex, int blend, int shade)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 bytes, off;
    rvert_t *o;
    uint8_t p0 = shade == C1_SHADE_COLOR ? 0 : 255;
    uint8_t p1 = shade == C1_SHADE_TEX2X ? 255 : 0;
    int i;

    if (!s_ready || !ctx || n < 3) return;
    if (!s_in_frame) PS3_Rsx_BeginFrame();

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
    for (i = 0; i < n; i++, o++) {
        o->x = v[i].x * s_xscale;
        o->y = v[i].y * (-1.0f / 120.0f);      /* the PSX's y goes down */
        o->z = 0.0f;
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

void PS3_Rsx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade)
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

void PS3_Rsx_SetTransforms(const float *xf, int count)
{
    int i, k;

    if (!s_ready) return;
    if (!s_in_frame) PS3_Rsx_BeginFrame();      /* s_xscale is this frame's */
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
    int i, m;

    if (!s_ready || !ctx || n < 3) return;
    if (!s_in_frame) PS3_Rsx_BeginFrame();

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
        o->par[0] = p0; o->par[1] = p1; o->par[2] = 0; o->par[3] = 0;
        memcpy(o->r, s_xf[m], sizeof(o->r));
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

void PS3_Rsx_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade)
{
    rtex_t *t = &s_tex[0];

    if (shade != C1_SHADE_COLOR && tex > 0 && tex <= MAX_TEX && s_tex[tex].used)
        t = &s_tex[tex];
    else
        shade = C1_SHADE_COLOR;
    draw_verts3(v, n, t, blend, shade);
}

void PS3_Rsx_Image(int w, int h, const uint32_t *pix, int x, int y)
{
    rtex_t *t = &s_img[s_frames % IMG_COPIES];   /* not one the RSX may still read */
    c1_dvert_t v[6];
    float x0 = (float)x, y0 = (float)y, x1 = x0 + w, y1 = y0 + h;
    float u1 = (float)w / IMG_W, v1 = (float)h / IMG_H;
    int i;

    if (!s_ready || w <= 0 || h <= 0 || w > IMG_W || h > IMG_H) return;
    tex_write(t, 0, 0, w, h, pix);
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
    __asm__ volatile("sync" ::: "memory");
    rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_TEXTURE);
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

int PS3_Rsx_TexCreate(int w, int h, const uint32_t *pix)
{
    int id;

    if (!s_ready || w <= 0 || h <= 0 || w > 4096 || h > 4096) return 0;
    for (id = 1; id <= MAX_TEX; id++)
        if (!s_tex[id].used) break;
    if (id > MAX_TEX) {
        ps3_log("[rsx] *** no free texture slot ***");
        return 0;
    }
    if (tex_alloc(&s_tex[id], w, h) < 0) return 0;
    if (pix) tex_write(&s_tex[id], 0, 0, w, h, pix);
    ps3_logf("[rsx] texture %d: %dx%d (%u KB of textures)", id, w, h, (unsigned)(s_tex_bytes / 1024));
    return id;
}

void PS3_Rsx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix)
{
    if (id <= 0 || id > MAX_TEX || !s_tex[id].used) return;
    tex_write(&s_tex[id], x, y, w, h, pix);
}

void PS3_Rsx_TexDelete(int id)
{
    rtex_t *t;

    if (id <= 0 || id > MAX_TEX || !s_tex[id].used) return;
    t = &s_tex[id];
    /* Only at level changes (tex.c), between frames: the RSX is told to
     * finish first rather than keep a free list. */
    rsxFinish(PS3_Video_Context(), 1);
    rsxFree(t->data);
    s_tex_bytes -= t->pitch * t->h;
    t->used = 0;
    if (s_cur_tex == t) s_cur_valid = 0;
}
