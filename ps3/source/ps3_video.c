/* ps3_video.c -- RSX/GCM: init, framebuffers, surface y flip.
 *
 * Patron tomado de IoQuake3-PS3 (code/sys/ps3_glimp.c), que es codigo probado
 * en hardware. Todavia NO hay shaders ni geometria: esta etapa solo valida que
 * el RSX arranca, que el surface queda bien configurado y que el flip corre.
 *
 * Trampas ya contempladas (ver resumen de traspaso):
 *  - Init idempotente: rsxInit dos veces filtra el contexto anterior.
 *  - Shutdown: gcmSetFlipHandler(NULL) PRIMERO, despues rsxFree.
 *  - Compilar este archivo a -O1 -fno-inline (ver Makefile): los syscall stubs
 *    de PSL1GHT son simbolos de indireccion de datos, no funciones normales, y
 *    el inlining agresivo rompe su resolucion en link.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <malloc.h>

#include <ppu-types.h>
#include <rsx/rsx.h>
#include <rsx/gcm_sys.h>
#include <sysutil/video.h>
#include <sys/systime.h>

#include "ps3_video.h"
#include "ps3_log.h"
#include "ps3_font.h"

/* Triple buffer: con 3 buffers siempre hay uno libre para la CPU. */
#define RSX_FB_COUNT    3
#define RSX_FB_ALIGN    64
#define RSX_CB_SIZE     (1 * 1024 * 1024)    /* command buffer */
#define RSX_HOST_SIZE   (32 * 1024 * 1024)   /* IO buffer */

static gcmContextData *s_ctx = NULL;
static int   s_ready = 0;               /* guard de idempotencia */

static u32   s_width  = 1280;
static u32   s_height = 720;
static u32   s_pitch  = 0;

static u32  *s_color_buffer[RSX_FB_COUNT];
static u32   s_color_offset[RSX_FB_COUNT];
static u32  *s_depth_buffer = NULL;
static u32   s_depth_offset = 0;

static int   s_cur_fb = 0;
static int   s_cur_rt = -1;

static volatile u32 s_flip_queued    = 0;
static volatile u32 s_flip_completed = 0;

/* vblanks since the video came up: the frame pacing counts them */
static volatile u32 s_vblank_count = 0;
static u32 s_flip_target = 0;
static int s_frame_rate = 30;

/* the vblanks' period, measured (59.94 Hz: 16683 us; 50 on a 50 Hz
 * output), as EDuke32-PS3's: the 60 fps game clock steps by it (c1_glue.c) */
static u64 s_vb_ref_us = 0;
static u32 s_vb_ref_count = 0;
static volatile u32 s_vb_period_x256 = 0;   /* microseconds * 256; 0 until measured */

static void vblank_handler(const u32 head)
{
    u64 now = sysGetSystemTime();

    (void)head;
    s_vblank_count++;
    if (!s_vb_ref_us) {
        s_vb_ref_us = now;
        s_vb_ref_count = s_vblank_count;
    }
    else if (s_vblank_count - s_vb_ref_count >= 30)
        s_vb_period_x256 = (u32)(((now - s_vb_ref_us) << 8) / (s_vblank_count - s_vb_ref_count));
}

/* the vblanks' period in microseconds, 0 while not measured yet */
double PS3_Video_VblankUs(void)
{
    return (double)s_vb_period_x256 / 256.0;
}

static void flip_handler(const u32 head)
{
    (void)head;
    s_flip_completed++;
}

static void set_render_target(int index)
{
    gcmSurface sf;
    int i;

    if (index == s_cur_rt) return;
    s_cur_rt = index;

    memset(&sf, 0, sizeof(sf));

    sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
    sf.colorTarget      = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0]   = s_color_offset[index];
    sf.colorPitch[0]    = s_pitch;

    for (i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorOffset[i]   = s_color_offset[index];
        sf.colorPitch[i]    = 64;
    }

    sf.depthFormat   = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset   = s_depth_offset;
    sf.depthPitch    = s_width * 4;

    sf.type      = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;

    sf.width  = s_width;
    sf.height = s_height;
    sf.x = 0;
    sf.y = 0;

    rsxSetSurface(s_ctx, &sf);
}

static int alloc_framebuffers(void)
{
    u32 color_size, depth_size;
    int i;

    s_pitch    = s_width * 4;                  /* ARGB8888 */
    color_size = s_pitch * s_height;
    depth_size = s_width * s_height * 4;       /* Z24S8 */

    for (i = 0; i < RSX_FB_COUNT; i++) {
        s_color_buffer[i] = (u32 *)rsxMemalign(RSX_FB_ALIGN, color_size);
        if (!s_color_buffer[i]) {
            ps3_logf("[video] FATAL rsxMemalign fallo en color buffer %d (%u bytes)",
                     i, (unsigned)color_size);
            return -1;
        }
        rsxAddressToOffset(s_color_buffer[i], &s_color_offset[i]);
        gcmSetDisplayBuffer(i, s_color_offset[i], s_pitch, s_width, s_height);
    }

    s_depth_buffer = (u32 *)rsxMemalign(RSX_FB_ALIGN, depth_size);
    if (!s_depth_buffer) {
        ps3_log("[video] FATAL rsxMemalign fallo en depth buffer");
        return -1;
    }
    rsxAddressToOffset(s_depth_buffer, &s_depth_offset);

    ps3_logf("[video] framebuffers ok: %ux%u pitch=%u color=%u KB depth=%u KB",
             (unsigned)s_width, (unsigned)s_height, (unsigned)s_pitch,
             (unsigned)(color_size / 1024), (unsigned)(depth_size / 1024));
    return 0;
}

/* the IO area past the command buffer (and 3 MB more, room for what
 * rsxInit keeps there): main memory the RSX reads (ps3_rsx.c's vertices) */
static void *s_host = NULL;
#define RSX_HOST_FREE  (RSX_CB_SIZE + 3 * 1024 * 1024)
void PS3_Video_HostArea(void **base, u32 *size)
{
    *base = s_host ? (u8 *)s_host + RSX_HOST_FREE : NULL;
    *size = s_host ? RSX_HOST_SIZE - RSX_HOST_FREE : 0;
}

int PS3_Video_Init(void)
{
    void *host_addr;
    s32   ret;
    s32   vid_res    = VIDEO_RESOLUTION_720;
    u8    vid_aspect = VIDEO_ASPECT_16_9;
    videoResolution res;
    videoConfiguration vconfig;

    /* Idempotencia: rsxInit dos veces filtra el contexto anterior. */
    if (s_ready) {
        ps3_log("[video] PS3_Video_Init: ya inicializado, early-return");
        return 0;
    }

    ps3_log("[video] PS3_Video_Init: entrando");

    host_addr = memalign(1024 * 1024, RSX_HOST_SIZE);
    if (!host_addr) {
        ps3_log("[video] FATAL memalign fallo para el IO buffer de 32MB");
        return -1;
    }
    ps3_logf("[video] host_addr=%p cb=0x%x io=0x%x",
             host_addr, RSX_CB_SIZE, RSX_HOST_SIZE);

    s_host = host_addr;
    ret = rsxInit(&s_ctx, RSX_CB_SIZE, RSX_HOST_SIZE, host_addr);
    ps3_logf("[video] rsxInit ret=%d ctx=%p", (int)ret, (void *)s_ctx);
    if (ret != 0 || !s_ctx) {
        ps3_log("[video] FATAL rsxInit fallo");
        return -1;
    }

    /* 720p si la TV lo soporta; si no, el modo por defecto del televisor. */
    if (!videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720,
                                        VIDEO_ASPECT_16_9, 0)) {
        videoState state;
        videoGetState(0, 0, &state);
        vid_res    = state.displayMode.resolution;
        vid_aspect = state.displayMode.aspect;
        ps3_log("[video] 720p no disponible, usando el modo por defecto de la TV");
    }

    videoGetResolution(vid_res, &res);
    s_width  = res.width;
    s_height = res.height;
    ps3_logf("[video] resolucion: %ux%u", (unsigned)s_width, (unsigned)s_height);

    memset(&vconfig, 0, sizeof(vconfig));
    vconfig.resolution = vid_res;
    vconfig.format     = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch      = s_width * 4;
    vconfig.aspect     = vid_aspect;
    videoConfigure(0, &vconfig, NULL, 0);
    ps3_log("[video] videoConfigure ok");

    if (alloc_framebuffers() < 0) return -1;

    s_cur_fb         = 0;
    s_cur_rt         = -1;
    s_flip_queued    = 0;
    s_flip_completed = 0;

    gcmSetFlipHandler(flip_handler);
    gcmSetVBlankHandler(vblank_handler);
    /* flips at the retrace only: without it (the system's own mode) a flip
       went out while the screen was being sent, the frame torn: seen on
       video, never in a screenshot (the buffer whole), worst in the
       side-scrolling levels' tree trunks (patch 50's videos) */
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    set_render_target(s_cur_fb);

    s_ready = 1;
    ps3_log("[video] PS3_Video_Init: OK");
    return 0;
}

void PS3_Video_Shutdown(void)
{
    int i;

    if (!s_ready) return;
    ps3_log("[video] shutdown");

    /* Every queued flip shown before the handler goes (at most ~0.5 s). */
    {
        int waited = 0;
        while (s_flip_completed != s_flip_queued && ++waited < 5000) usleep(100);
        if (s_flip_completed != s_flip_queued)
            ps3_log("[video] WARNING: flips still pending at shutdown");
    }

    /* ORDEN OBLIGATORIO: primero desenganchar los handlers (si quedan
     * registrados apuntando a un proceso muerto, cuelgan la consola). */
    gcmSetVBlankHandler(NULL);
    gcmSetFlipHandler(NULL);

    rsxFinish(s_ctx, 1);

    for (i = 0; i < RSX_FB_COUNT; i++) {
        if (s_color_buffer[i]) {
            rsxFree(s_color_buffer[i]);
            s_color_buffer[i] = NULL;
        }
    }
    if (s_depth_buffer) {
        rsxFree(s_depth_buffer);
        s_depth_buffer = NULL;
    }

    s_cur_rt = -1;
    s_ready  = 0;
}

/* Bloquea solo si los dos buffers no mostrados estan en vuelo. */
static unsigned long long s_flipwait_us = 0;   /* [perf]: the render thread waiting for the screen */

unsigned long long PS3_Video_FlipWaitUs(void)
{
    unsigned long long t = s_flipwait_us;
    s_flipwait_us = 0;
    return t;
}

static void wait_flips(void)
{
    int waited = 0;
    u64 t0 = sysGetSystemTime();
    while ((int)(s_flip_queued - s_flip_completed) > RSX_FB_COUNT - 2) {
        usleep(100);
        if (++waited > 20000) {
            ps3_log("[video] WARNING: flip fence timeout, force-sync");
            s_flip_completed = s_flip_queued;
            break;
        }
    }
    s_flipwait_us += sysGetSystemTime() - t0;
}

void PS3_Video_BeginFrame(void)
{
    if (!s_ready) return;
    wait_flips();
    set_render_target(s_cur_fb);
}

void PS3_Video_Clear(u32 color)
{
    if (!s_ready) return;

    /* El scissor puede venir en un estado indefinido: fijarlo a pantalla completa. */
    rsxSetScissor(s_ctx, 0, 0, s_width, s_height);

    rsxSetColorMask(s_ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G |
                           GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
    rsxSetClearColor(s_ctx, color);
    rsxSetClearDepthStencil(s_ctx, 0xffffff00);
    rsxClearSurface(s_ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B |
                           GCM_CLEAR_A | GCM_CLEAR_S | GCM_CLEAR_Z);
}

/* Drawing into another colour surface in RSX memory (the game's picture at
 * a lower resolution, ps3_rsx.c), then back to this frame's framebuffer. */
void PS3_Video_UseSurface(u32 offset, u32 pitch, u32 w, u32 h)
{
    gcmSurface sf;
    int i;

    if (!s_ready) return;
    memset(&sf, 0, sizeof(sf));
    sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
    sf.colorTarget      = GCM_SURFACE_TARGET_0;
    sf.colorLocation[0] = GCM_LOCATION_RSX;
    sf.colorOffset[0]   = offset;
    sf.colorPitch[0]    = pitch;
    for (i = 1; i < 4; i++) {
        sf.colorLocation[i] = GCM_LOCATION_RSX;
        sf.colorOffset[i]   = offset;
        sf.colorPitch[i]    = 64;
    }
    sf.depthFormat   = GCM_SURFACE_ZETA_Z24S8;
    sf.depthLocation = GCM_LOCATION_RSX;
    sf.depthOffset   = s_depth_offset;       /* the screen's: at least as big */
    sf.depthPitch    = s_width * 4;
    sf.type      = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width  = w;
    sf.height = h;
    sf.x = 0;
    sf.y = 0;
    rsxSetSurface(s_ctx, &sf);
    s_cur_rt = -2;                           /* the framebuffer is set again after this */
}

void PS3_Video_UseScreen(void)
{
    if (!s_ready) return;
    set_render_target(s_cur_fb);
}

void PS3_Video_SetFrameRate(int fps)
{
    s_frame_rate = fps >= 60 ? 60 : 30;
}

/* 30 fps: every frame stays 2 vblanks on screen (re3-PS3 4.40, 3.152). The
 * RSX starts on the frame first (flush), then the CPU waits for the vblank
 * BEFORE the target one; a late frame goes out at the next vblank. 60 fps:
 * the vsync flip alone. */
static void pace_flip(void)
{
    u32 now, target;
    int w;

    if (s_frame_rate >= 60) return;
    rsxFlushBuffer(s_ctx);
    now = s_vblank_count;
    target = s_flip_target + 2;
    if ((int)(target - now) < 1) target = now + 1;
    for (w = 0; (int)(s_vblank_count - (target - 1)) < 0 && w < 250; w++)
        usleep(200);
    s_flip_target = target;
}

/* Select+R1 with logs.txt (c1_glue.c's [dump]): the frame as shown, a
 * 24-bit BMP at the screen's size, written after this frame's drawing is
 * finished (the render thread's own context). */
static char s_shot_path[256];
static volatile int s_shot_pending = 0;

void PS3_Video_RequestShot(const char *path)
{
    if (s_shot_pending) return;
    snprintf(s_shot_path, sizeof(s_shot_path), "%s", path);
    __asm__ volatile ("sync" ::: "memory");
    s_shot_pending = 1;
}

static void save_shot(int fb)
{
    static unsigned char row[1280 * 3 + 4];
    unsigned char hdr[54];
    u32 w = s_width, h = s_height, x, y, stride = (w * 3 + 3) & ~3u, size = 54 + stride * h;
    const u32 *src = s_color_buffer[fb];
    FILE *f;

    if (!src || w > 1280) return;
    f = fopen(s_shot_path, "wb");
    if (!f) { ps3_logf("[dump] %s: not written", s_shot_path); return; }
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = size; hdr[3] = size >> 8; hdr[4] = size >> 16; hdr[5] = size >> 24;
    hdr[10] = 54; hdr[14] = 40;
    hdr[18] = w; hdr[19] = w >> 8; hdr[22] = h; hdr[23] = h >> 8;
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    memset(row, 0, sizeof(row));
    for (y = 0; y < h; y++) {                       /* bottom-up */
        const u32 *s = src + (h - 1 - y) * (s_pitch / 4);
        for (x = 0; x < w; x++) {
            u32 c = s[x];
            row[x * 3 + 0] = (unsigned char)c;          /* B */
            row[x * 3 + 1] = (unsigned char)(c >> 8);   /* G */
            row[x * 3 + 2] = (unsigned char)(c >> 16);  /* R */
        }
        fwrite(row, 1, stride, f);
    }
    fclose(f);
    ps3_logf("[dump] screenshot: %s (%ux%u)", s_shot_path, w, h);
}

void PS3_Video_EndFrame(void)
{
    int fb;

    if (!s_ready) return;

    pace_flip();
    gcmSetWaitFlip(s_ctx);
    gcmSetFlip(s_ctx, s_cur_fb);
    rsxFlushBuffer(s_ctx);

    s_flip_queued++;
    fb = s_cur_fb;
    s_cur_fb = (s_cur_fb + 1) % RSX_FB_COUNT;
    if (s_shot_pending) {
        rsxFinish(s_ctx, 3);                 /* this frame drawn */
        save_shot(fb);
        s_shot_pending = 0;
    }
}

/* Shows the last finished frame again. The XMB is drawn over the game at the
 * game's flips: without one per retrace it ran at the rate of the frames. */
void PS3_Video_Reflip(void)
{
    if (!s_ready || s_flip_queued == 0) return;
    wait_flips();
    gcmSetWaitFlip(s_ctx);
    gcmSetFlip(s_ctx, (s_cur_fb + RSX_FB_COUNT - 1) % RSX_FB_COUNT);
    rsxFlushBuffer(s_ctx);
    s_flip_queued++;
}

u32 PS3_Video_Width(void)  { return s_width;  }
u32 PS3_Video_Height(void) { return s_height; }
gcmContextData *PS3_Video_Context(void) { return s_ctx; }
int PS3_Video_FrameIndex(void) { return s_cur_fb; }

/* Captura del ultimo frame presentado, para las transiciones del motor
 * (melt/fade): 320x240 en RGB565, filas de 512 (la textura FB del port de
 * Dreamcast). Solo el area de juego 4:3; muestreo por punto. */
void PS3_Video_Capture565(unsigned short *dst)
{
    u32 vw, vh, vx, vy, x, y;
    const u32 *src;
    static int logged = 0;

    if (!s_ready || !dst) return;
    rsxFinish(s_ctx, 2);                 /* que el RSX termine de dibujar */

    vh = s_height;
    vw = (s_height * 4) / 3;
    if (vw > s_width) { vw = s_width; vh = (s_width * 3) / 4; }
    vx = (s_width - vw) / 2;
    vy = (s_height - vh) / 2;

    src = s_color_buffer[(s_cur_fb + RSX_FB_COUNT - 1) % RSX_FB_COUNT];
    for (y = 0; y < 240; y++) {
        const u32 *row = src + (vy + (y * vh) / 240) * (s_pitch / 4);
        for (x = 0; x < 320; x++) {
            u32 c = row[vx + (x * vw) / 320];
            dst[y * 512 + x] = (unsigned short)(((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f));
        }
    }
    if (!logged) { ps3_logf("[video] captura de framebuffer para transicion (%ux%u en %u,%u)", vw, vh, vx, vy); logged = 1; }
}

/* ------------------------------------------------------------------ */
/* Pantalla de texto dibujada por CPU, directo en el framebuffer.        */
/*                                                                      */
/* Sirve antes de que arranque el motor (no hay fuentes ni texturas del */
/* juego todavia): la conversion de la ROM en el primer arranque, y los */
/* errores de datos faltantes. Fuente 8x16 escalada x2 (ps3_font.h).    */
/* ------------------------------------------------------------------ */
#define TXT_SCALE 2

static void txt_rect(u32 *fb, int x, int y, int w, int h, u32 c)
{
    int i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)s_width)  w = (int)s_width - x;
    if (y + h > (int)s_height) h = (int)s_height - y;
    for (j = 0; j < h; j++) {
        u32 *row = fb + (y + j) * (s_pitch / 4) + x;
        for (i = 0; i < w; i++) row[i] = c;
    }
}

static void txt_string(u32 *fb, int x, int y, const char *str, u32 c)
{
    for (; *str; str++, x += 8 * TXT_SCALE) {
        unsigned ch = (unsigned char)*str;
        int gy, gx;
        if (ch < 32 || ch > 126) ch = '?';
        for (gy = 0; gy < 16; gy++) {
            unsigned bits = ps3_font8x16[ch - 32][gy];
            if (!bits) continue;
            for (gx = 0; gx < 8; gx++)
                if (bits & (0x80u >> gx))
                    txt_rect(fb, x + gx * TXT_SCALE, y + gy * TXT_SCALE, TXT_SCALE, TXT_SCALE, c);
        }
    }
}

void PS3_Video_TextScreen(const char *title, const char *const *lines, int nlines, int percent)
{
    u32 *fb;
    int i, y, bw, bx;

    if (!s_ready) return;
    wait_flips();
    rsxFinish(s_ctx, 3);                 /* que el RSX no toque el buffer */

    fb = s_color_buffer[s_cur_fb];
    txt_rect(fb, 0, 0, (int)s_width, (int)s_height, 0xff000000);

    y = (int)s_height / 5;
    if (title) {
        int tw = (int)strlen(title) * 8 * TXT_SCALE;
        txt_string(fb, ((int)s_width - tw) / 2, y, title, 0xffd02020);
        y += 16 * TXT_SCALE * 2;
    }
    for (i = 0; i < nlines; i++) {
        if (lines[i])
            txt_string(fb, (int)s_width / 8, y, lines[i], 0xffe0e0e0);
        y += 16 * TXT_SCALE + 8;
    }

    if (percent >= 0) {
        if (percent > 100) percent = 100;
        bw = (int)s_width * 3 / 4;
        bx = ((int)s_width - bw) / 2;
        y += 24;
        txt_rect(fb, bx - 4, y - 4, bw + 8, 40, 0xff606060);
        txt_rect(fb, bx, y, bw, 32, 0xff101010);
        txt_rect(fb, bx, y, bw * percent / 100, 32, 0xffc03020);
    }

    __asm__ volatile("sync" ::: "memory");
    gcmSetWaitFlip(s_ctx);
    gcmSetFlip(s_ctx, s_cur_fb);
    rsxFlushBuffer(s_ctx);
    s_flip_queued++;
    s_cur_fb = (s_cur_fb + 1) % RSX_FB_COUNT;
}
