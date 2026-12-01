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
} c1_dvert_t;

/* How a triangle is put on the picture (upstream gl.c's GL states). */
enum {
    C1_BLEND_NONE = 0,       /* opaque */
    C1_BLEND_ALPHA,          /* src*a + dst*(1-a): PSX modes 0 and 3 */
    C1_BLEND_ADD,            /* src + dst: mode 1 */
    C1_BLEND_SUB             /* dst*(1-src) - src: mode 2 */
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
void PS3_Rsx_TexSub(int id, int x, int y, int w, int h, const uint32_t *pix);
void PS3_Rsx_TexDelete(int id);

/* n vertices (a multiple of 3), loose triangles, one texture/blend/shade.
 * tex 0 = none. */
void PS3_Rsx_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade);

/* An image drawn as it is (the title screens): w x h pixels at (x, y) of
 * the PSX screen, opaque. */
void PS3_Rsx_Image(int w, int h, const uint32_t *pix, int x, int y);

#endif /* PS3_DRAW_H */
