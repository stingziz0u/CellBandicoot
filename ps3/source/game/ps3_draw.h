/* ps3_draw.h -- what the game draws, handed to the RSX backend.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Plain C: the game side (game/c1_play.c) builds these from the ordering
 * table and the platform side (source/ps3_rsx.c) draws them. The host test
 * has empty versions (hosttest/host_main.c).
 *
 * Coordinates are the PSX screen of the game: x -256..256 (right), y
 * -120..120 (DOWN), as the game computes them. The backend puts that 4:3
 * picture on the output.
 */

#ifndef PS3_DRAW_H
#define PS3_DRAW_H

#include <stdint.h>

typedef struct {
    float   x, y;            /* PSX screen */
    float   u, v;            /* 0..1 over the texture */
    uint8_t r, g, b, a;
    float   z;               /* clip space (w 1), with PS3_Rsx_Depth on: C1_DEPTH_K */
} c1_dvert_t;

/* The GPU renderer's vertices (Options: Renderer GPU): as the game's models
 * and worlds have them, transformed by the RSX (shaders/c1_vp3.vcg). m is
 * the transform: a row of the table given to PS3_Rsx_SetTransforms. */
typedef struct {
    float   x, y, z;         /* the model's (or, with a screen transform, the PSX screen's) */
    int     m;               /* the transform */
    float   u, v;
    uint8_t r, g, b, a;
} c1_gvert_t;

/* A transform: 12 floats, 3 rows, the model to the PSX screen (x right,
 * y DOWN, -256..256 and -120..120 at 4:3), homogeneous: screen x = r0 . (v, 1)
 * / r2 . (v, 1), y = r1 . (v, 1) / r2 . (v, 1). */
#define C1_XF_FLOATS 12
#define C1_XF_MAX    1024    /* in one frame */

/* How a triangle is put on the picture (upstream gl.c's GL states). */
enum {
    C1_BLEND_NONE = 0,       /* opaque */
    C1_BLEND_ALPHA,          /* src*a + dst*(1-a): PSX modes 0 and 3 */
    C1_BLEND_ADD,            /* src + dst: mode 1 */
    C1_BLEND_SUB             /* dst - src: mode 2 */
};

/* How the texel and the colour are combined. */
enum {
    C1_SHADE_COLOR = 0,      /* no texture: the colour */
    C1_SHADE_TEX2X,          /* texel * colour * 2 (PSX: colour 128 = 1.0) */
    C1_SHADE_TEX1X           /* texel * colour (the title images) */
};

/* 0 = ok. After the video is up. */
int  PS3_Rsx_Init(void);
void PS3_Rsx_Shutdown(void);

/* One frame. BeginFrame clears to black; it is safe to call it again in the
 * same frame (it does nothing). EndFrame shows it, paced to the frame rate. */
void PS3_Rsx_BeginFrame(void);
void PS3_Rsx_EndFrame(void);
void PS3_Rsx_SetFrameRate(int fps);          /* 30 or 60 */
/* Options: smooth textures; 16:9 (the view wider, x in clip space / 341.33
 * instead of / 256); the picture drawn at 240, 480 or 720 lines (C1_RES_*)
 * and scaled to the screen */
void PS3_Rsx_SetDisplay(int filter, int wide, int res);
/* Options: TV overscan, the picture smaller by 0..10 %, in the middle */
void PS3_Rsx_SetOverscan(int percent);

/* Textures. Pixels are the game's: one uint32 per pixel, value
 * (a << 24) | (b << 16) | (g << 8) | r. Ids start at 1; 0 = failed. */
int  PS3_Rsx_TexCreate(int w, int h, const uint32_t *pix);   /* pix may be NULL */
/* sync: wait for the RSX to finish the frames before (texels they may read
   change: a texture page's slot just replaced, tex.c's c1_tex_sync) */
void PS3_Rsx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix, int sync);
void PS3_Rsx_TexDelete(int id);

/* n vertices (a multiple of 3), loose triangles, one texture/blend/shade.
 * tex 0 = none. */
void PS3_Rsx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade);

/* The GPU renderer: the frame's transforms (count of them, C1_XF_FLOATS
 * each), then triangles of c1_gvert_t that use them, as PS3_Rsx_Draw. */
void PS3_Rsx_SetTransforms(const float *xf, int count);
int  PS3_Rsx_Filtering(void);                        /* Smooth textures on */
void PS3_Rsx_TexDims(int id, int *w, int *h);        /* 0 0: no such texture */
void PS3_Rsx_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade);

/* An image drawn as it is (the title screens): w x h pixels at (x, y) of
 * the PSX screen, opaque. */
void PS3_Rsx_Image(int w, int h, const uint32_t *pix, int x, int y);

/* The render thread (ps3_rsx.c, patch 23): the PS3_Rsx_ calls above go to a
 * queue that it draws while the game works out the next frame. */
int  PS3_Rsx_StartThread(void);
void PS3_Rsx_StopThread(void);
int  PS3_Rsx_ThreadOn(void);
void PS3_Rsx_WaitFrames(int maxpending);   /* at most maxpending frames left to draw */
unsigned long long PS3_Rsx_RenderUs(void);
/* The 16:9 depth test (c1_play.c's ot_draw only: the RSX's owner then).
 * The depth is 1 - 1/(the PSX's z), 0 for the screen's (the HUD). */
enum { C1_DEPTH_OFF, C1_DEPTH_WRITE, C1_DEPTH_TEST, C1_DEPTH_TEST_NOWRITE,
       C1_DEPTH_WRITE_NEAR,     /* the HUD's: written at the nearest */
       C1_DEPTH_MARK,           /* no depth, only the stencil's mark (the list's see-through ones) */
       C1_DEPTH_MARK_SKY,       /* the sky's mark (2): cleared at the sides, kept in the 4:3 */
       C1_DEPTH_DECAL,          /* Crash's shadow and ring: on what is drawn, behind what is nearer */
       C1_DEPTH_MARK_FX };      /* patch 61: the list's adding and subtracting ones (glows, shades): their own mark (8) */
/* patch 66: or'd into WRITE, MARK or MARK_FX: tested against the depth
 * (LEQUAL) instead of always passing (c1_truez: the list by its depths) */
#define C1_DEPTH_ZT 0x100
/* patch 66: or'd into MARK: its depth written too (where its texels show:
 * the alpha test), still in the PSX's order (c1_truez: the leaves before
 * the world's shades, drawn after the list by depth) */
#define C1_DEPTH_ZW 0x200
/* c1_dvert_t.z with the depth test: 1 - 2K/z (the PSX's z, clip space: the
 * depth 1 - K/z), -1 the nearest; c1_vp3.vcg's the same */
#define C1_DEPTH_K 16.0f
void PS3_Rsx_Depth(int mode);
/* before the 16:9 fill: inside the 4:3 view (narrowed by zoom) it shows
 * only where the list drew nothing opaque */
void PS3_Rsx_FillBand(float zoom, int marks, int band);   /* marks: the stencil bits cleared; band: PSX pixels in from the 4:3 edges too */
void PS3_Rsx_Stats(unsigned long long *work, unsigned long long *flipwait,
                   unsigned long long *gpu, unsigned long long *gamewait);   /* [perf] */  /* the render thread's work since the last call */
/* fn(arg) on the render thread, in order: arg is the returned buffer (size
 * bytes, filled, then PS3_Rsx_CallEnd). NULL: no thread, call fn yourself. */
void *PS3_Rsx_CallBegin(void (*fn)(void *), unsigned size);
void PS3_Rsx_CallEnd(void);

#endif /* PS3_DRAW_H */
