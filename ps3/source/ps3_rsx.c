/* ps3_rsx.c -- the drawing backend of game/ps3_draw.h on the RSX.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Adapted from ssb64-ps3's backend, which runs on hardware (and that one from
 * Doom64-PS3's): the same vertex ring, texture setup and state handling, with
 * the shaders and states of upstream c1's OpenGL renderer.
 *
 * SCREEN: the game draws the PSX's 512x240 picture, shown at 4:3. It is put
 * straight on the 720p output (no smaller internal picture): 960x720 in the
 * middle, black bars at the sides. Positions are worked out here in clip
 * space; there is no depth buffer, the triangles come back to front.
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
#define RING_SEG_SIZE   (2 * 1024 * 1024)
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

static int s_filter = 0, s_wide = 0;     /* Options: smooth textures, 16:9 */

void PS3_Rsx_SetDisplay(int filter, int wide)
{
    s_filter = filter;
    s_wide = wide;
    s_cur_valid = 0;                    /* the sampler again on the next draw */
}

static void set_area(u32 W, u32 H)
{
    s_vh = H;
    s_vw = s_wide ? W : (H * 4) / 3;
    if (s_vw > W) { s_vw = W; s_vh = (W * 3) / 4; }
    s_vx = (W - s_vw) / 2;
    s_vy = (H - s_vh) / 2;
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

    s_ring = (uint8_t *)rsxMemalign(128, RING_SEGMENTS * RING_SEG_SIZE);
    if (!s_ring) {
        ps3_log("[rsx] *** rsxMemalign failed for the vertex ring ***");
        return -1;
    }
    rsxAddressToOffset(s_ring, &s_ring_off);

    /* bound when a draw has no texture (the shader ignores it then) */
    for (i = 0; i < 16 * 16; i++) white[i] = 0xFFFFFFFFu;
    if (tex_alloc(&s_tex[0], 16, 16) < 0) return -1;
    tex_write(&s_tex[0], 0, 0, 16, 16, white);

    for (i = 0; i < IMG_COPIES; i++)
        if (tex_alloc(&s_img[i], IMG_W, IMG_H) < 0) return -1;

    set_area(PS3_Video_Width(), PS3_Video_Height());
    ps3_logf("[rsx] game area %ux%u at (%u,%u) of %ux%u; vertex ring %d x %u KB",
             (unsigned)s_vw, (unsigned)s_vh, (unsigned)s_vx, (unsigned)s_vy,
             (unsigned)PS3_Video_Width(), (unsigned)PS3_Video_Height(),
             RING_SEGMENTS, (unsigned)(RING_SEG_SIZE / 1024));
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
    if (s_ring) { rsxFree(s_ring); s_ring = NULL; }
    if (s_fp_ucode) { rsxFree(s_fp_ucode); s_fp_ucode = NULL; }
}

/* ------------------------------------------------------------------ */

void PS3_Rsx_SetFrameRate(int fps)
{
    PS3_Video_SetFrameRate(fps);
}

void PS3_Rsx_BeginFrame(void)
{
    gcmContextData *ctx = PS3_Video_Context();
    u32 W = PS3_Video_Width(), H = PS3_Video_Height();
    float scale[4], offset[4];

    if (!s_ready || !ctx || s_in_frame) return;

    PS3_Video_BeginFrame();
    s_in_frame = 1;
    s_seg  = (u32)PS3_Video_FrameIndex() % RING_SEGMENTS;
    s_head = 0;

    /* Whole screen to black (the side bars too). */
    rsxSetScissor(ctx, 0, 0, W, H);
    rsxSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G |
                         GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetDepthWriteEnable(ctx, GCM_TRUE);
    rsxSetClearColor(ctx, 0xff000000u);
    rsxSetClearDepthStencil(ctx, 0xffffff00u);
    rsxClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B |
                         GCM_CLEAR_A | GCM_CLEAR_S | GCM_CLEAR_Z);

    /* Clip space (x right, y up) onto the 4:3 game area; nothing outside it. */
    set_area(W, H);
    scale[0]  = s_vw * 0.5f;   scale[1]  = s_vh * -0.5f;  scale[2]  = 0.5f; scale[3]  = 0.0f;
    offset[0] = s_vx + s_vw * 0.5f;
    offset[1] = s_vy + s_vh * 0.5f;
    offset[2] = 0.5f;
    offset[3] = 0.0f;
    rsxSetViewport(ctx, (u16)s_vx, (u16)s_vy, (u16)s_vw, (u16)s_vh, 0.0f, 1.0f, scale, offset);
    rsxSetViewportClip(ctx, 0, W, H);
    rsxSetScissor(ctx, (u16)s_vx, (u16)s_vy, (u16)s_vw, (u16)s_vh);

    /* The PSX: no depth, no culling here (the game culls), painter's order. */
    rsxSetDepthTestEnable(ctx, GCM_FALSE);
    rsxSetDepthWriteEnable(ctx, GCM_FALSE);
    rsxSetCullFaceEnable(ctx, GCM_FALSE);
    rsxSetAlphaTestEnable(ctx, GCM_FALSE);
    rsxSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);

    rsxLoadVertexProgram(ctx, s_vp, s_vp_ucode);
    rsxLoadFragmentProgramLocation(ctx, s_fp, s_fp_off, GCM_LOCATION_RSX);
    s_cur_valid = 0;

    s_frames++;
    if ((s_frames % 600) == 1)
        ps3_logf("[rsx] frame %u: last frame %u draws, %u vertices; %u KB of textures",
                 (unsigned)s_frames, (unsigned)s_draws, (unsigned)s_verts,
                 (unsigned)(s_tex_bytes / 1024));
    s_draws = 0;
    s_verts = 0;
}

void PS3_Rsx_EndFrame(void)
{
    if (!s_ready) return;
    if (!s_in_frame) PS3_Rsx_BeginFrame();     /* a frame with nothing drawn: black */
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
        o->x = v[i].x * (1.0f / 256.0f);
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
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_POS, 0, off + 0,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_TEX0, 0, off + 16,
                             sizeof(rvert_t), 2, GCM_VERTEX_DATA_TYPE_F32, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, off + 24,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, GCM_LOCATION_RSX);
    rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR1, 0, off + 28,
                             sizeof(rvert_t), 4, GCM_VERTEX_DATA_TYPE_U8, GCM_LOCATION_RSX);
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
