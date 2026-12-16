/* raster.c -- hosttest RASTER=<dir>: the GPU renderer's draws (c1_play.c)
 * put on a picture as the RSX would (ps3_rsx.c, c1_vp3.vcg, c1_fp.fcg):
 * the transforms, the near plane's clip, depth (the fill 2% farther),
 * the stencil marks and the fill's band, the alpha test, textures
 * (nearest), the blends. RASTERFROM/RASTERTO: the frames written (PPM).
 * WIDE as the hosttest's: 16:9 (the whole width), else 4:3. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "../source/game/ps3_draw.h"

#define RW 854
#define RH 480
static uint32_t s_col[RW * RH];
static float s_z[RW * RH];
static uint8_t s_st[RW * RH];
/* RASTEROVER: where the fill covered the list's own depth (the sides), by
   how much nearer it was (the list's w over the fill's): 1-5%, 5-10%,
   10-20%, 20-50%, more */
static uint8_t s_own[RW * RH], s_ov[RW * RH];
static long s_ovh[5];
static float s_fbias = -1.0f;
static int s_on = -1, s_vx0, s_vw;            /* the game area's columns */
static float s_xs;                             /* the PSX's x to clip space */
static int s_mode = C1_DEPTH_OFF;
static float s_xf[C1_XF_MAX][12];
static int s_xf_n;
long c1r_ties, c1r_blocked;                    /* the fill's nearer fragments kept out by a mark at the sides */                                 /* the fill's fragments losing on an equal depth */
typedef struct { int w, h; uint32_t *p; } rtex;
static rtex s_t[4096];

int C1R_On(void)
{
    if (s_on < 0) {
        s_on = getenv("RASTER") != 0;
        if (getenv("WIDE") && atoi(getenv("WIDE"))) { s_vx0 = 0; s_vw = RW; }
        else { s_vw = RH * 4 / 3; s_vx0 = (RW - s_vw) / 2; }
        s_xs = (float)(RH * 4 / 3) / ((float)s_vw * 256.0f);
    }
    return s_on;
}

void C1R_Tex(int id, int x, int y, int w, int h, const uint32_t *pix, int create)
{
    rtex *t;
    int j;
    if (!C1R_On() || id <= 0 || id >= 4096) return;
    t = &s_t[id];
    if (create) { free(t->p); t->w = w; t->h = h; t->p = calloc((size_t)w * h, 4); x = y = 0; }
    if (!pix) return;
    if (!t->p || x < 0 || y < 0 || x + w > t->w || y + h > t->h) return;
    for (j = 0; j < h; j++) memcpy(t->p + (size_t)(y + j) * t->w + x, pix + (size_t)j * w, (size_t)w * 4);
}

void C1R_Begin(void)
{
    int i;
    if (!C1R_On()) return;
    memset(s_col, 0, sizeof(s_col));
    for (i = 0; i < RW * RH; i++) s_z[i] = 1.0f;
    memset(s_st, 0, sizeof(s_st));
    memset(s_own, 0, sizeof(s_own)); memset(s_ov, 0, sizeof(s_ov));
    s_mode = C1_DEPTH_OFF;
}

void C1R_Write(int frame)
{
    if (getenv("RASTERTEX") && s_t[1].p) {   /* the shared texture's region x,y,w,h */
        int x0, y0, w, h, i, j; FILE *g;
        sscanf(getenv("RASTERTEX"), "%d,%d,%d,%d", &x0, &y0, &w, &h);
        g = fopen("/tmp/rs/tex.ppm", "wb");
        if (g) { fprintf(g, "P6\n%d %d\n255\n", w, h);
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) { uint32_t c = s_t[1].p[(y0 + j) * s_t[1].w + x0 + i];
                unsigned char b[3] = { (unsigned char)c, (unsigned char)(c >> 8), (unsigned char)(c >> 16) }; fwrite(b, 1, 3, g); }
            fclose(g); }
    }
    char p[256];
    FILE *f;
    int i, from = getenv("RASTERFROM") ? atoi(getenv("RASTERFROM")) : 0;
    int to = getenv("RASTERTO") ? atoi(getenv("RASTERTO")) : 1 << 30;
    if (!C1R_On() || frame < from || frame > to) return;
    if (getenv("RASTEREVERY") && frame % atoi(getenv("RASTEREVERY"))) return;
    snprintf(p, sizeof(p), "%s/f%05d.ppm", getenv("RASTER"), frame);
    f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", RW, RH);
    if (getenv("RASTERTIES")) printf("RT %d ties %ld blocked %ld\n", frame, c1r_ties, c1r_blocked);
    if (getenv("RASTEROVER")) {
        char q[256]; FILE *g; int n;
        printf("RO %d over the list: %ld %ld %ld %ld %ld\n", frame, s_ovh[0], s_ovh[1], s_ovh[2], s_ovh[3], s_ovh[4]);
        snprintf(q, sizeof(q), "%s/o%05d.ppm", getenv("RASTER"), frame);
        if ((g = fopen(q, "wb"))) {
            static const unsigned char pal[6][3] = { {0,0,0}, {255,0,0}, {255,160,0}, {255,255,0}, {0,255,0}, {0,160,255} };
            fprintf(g, "P6\n%d %d\n255\n", RW, RH);
            for (n = 0; n < RW * RH; n++) {
                unsigned char b[3]; uint32_t c = s_col[n];
                if (s_ov[n]) { b[0] = pal[s_ov[n]][0]; b[1] = pal[s_ov[n]][1]; b[2] = pal[s_ov[n]][2]; }
                else { b[0] = (unsigned char)((c >> 16) / 3); b[1] = (unsigned char)((c >> 8 & 255) / 3); b[2] = (unsigned char)((c & 255) / 3); }
                fwrite(b, 1, 3, g);
            }
            fclose(g);
        }
    }
    s_ovh[0] = s_ovh[1] = s_ovh[2] = s_ovh[3] = s_ovh[4] = 0;
    c1r_ties = 0; c1r_blocked = 0;
    for (i = 0; i < RW * RH; i++) {
        uint32_t c = s_col[i];
        unsigned char b[3] = { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c };
        fwrite(b, 1, 3, f);
    }
    fclose(f);
}

void C1R_SetTransforms(const float *xf, int count)
{
    int i, k;
    if (!C1R_On()) return;
    if (count > C1_XF_MAX) count = C1_XF_MAX;
    for (i = 0; i < count; i++, xf += 12)
        for (k = 0; k < 4; k++) {
            s_xf[i][k] = xf[k] * s_xs;
            s_xf[i][4 + k] = xf[4 + k] * (-1.0f / 120.0f);
            s_xf[i][8 + k] = xf[8 + k];
        }
    s_xf_n = count;
}

void C1R_Depth(int mode) { if (C1R_On()) s_mode = mode; }

void C1R_FillBand(float zoom, int marks, int band)
{
    float half = (256.0f - (float)band) * zoom * s_xs;
    int a, b, x, y;
    if (!C1R_On() || half >= 1.0f) return;
    if (half < 0.0f) half = 0.0f;
    a = (int)((1.0f - half) * 0.5f * s_vw);
    b = (int)((1.0f + half) * 0.5f * s_vw + 0.999f);
    for (y = 0; y < RH; y++)
        for (x = 0; x < s_vw; x++)
            if (x < a || x >= b) s_st[y * RW + s_vx0 + x] &= (uint8_t)~marks;
}

/* a clip-space vertex */
typedef struct { float x, y, z, w, u, v, r, g, b, a; } cv;

static void raster_tri(const cv *p, int tex, int blend, int shade, int zon, int fillz)
{
    float sx[3], sy[3], sz[3], iw[3];
    int i, x0, x1, y0, y1, x, y;
    float area;
    rtex *t = tex > 0 && tex < 4096 && s_t[tex].p ? &s_t[tex] : 0;
    if (getenv("RASTERDBG") && shade != C1_SHADE_COLOR && !t) { static int n; if (n++ < 5) fprintf(stderr, "RD no tex %d\n", tex); }
    int test = 0, write = 0, func_less = 1, st_mark = -1, st_need0 = 0, alpha_test = 0;

    if (s_mode != C1_DEPTH_OFF) {
        int md = s_mode & ~(C1_DEPTH_ZT | C1_DEPTH_ZW);
        alpha_test = 1;
        if (md == C1_DEPTH_DECAL) { test = 1; write = 0; func_less = 0; }
        else {
            int mark = md == C1_DEPTH_MARK || md == C1_DEPTH_MARK_SKY || md == C1_DEPTH_MARK_FX;
            test = !(md == C1_DEPTH_WRITE || md == C1_DEPTH_WRITE_NEAR || mark);
            write = !(md == C1_DEPTH_TEST_NOWRITE || mark);
            if (md == C1_DEPTH_WRITE || md == C1_DEPTH_WRITE_NEAR) st_mark = getenv("OLDMARKS") ? 1 : 0x14;
            else if (md == C1_DEPTH_MARK) st_mark = 1;
            else if (md == C1_DEPTH_MARK_SKY) st_mark = 2;
            else if (md == C1_DEPTH_MARK_FX) st_mark = 8;
            else st_need0 = md == C1_DEPTH_TEST ? 0x0f : 0x1f;   /* the stencil mask */
            if (s_mode & C1_DEPTH_ZT) { test = 1; func_less = 0; }   /* patch 66: LEQUAL */
            if (s_mode & C1_DEPTH_ZW) write = 1;
        }
    }
    for (i = 0; i < 3; i++) {
        iw[i] = 1.0f / p[i].w;
        sx[i] = (p[i].x * iw[i] * 0.5f + 0.5f) * s_vw + s_vx0;
        sy[i] = (-p[i].y * iw[i] * 0.5f + 0.5f) * RH;
        sz[i] = p[i].z * iw[i];
    }
    area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
    if (fabsf(area) < 1e-6f) return;
    x0 = (int)floorf(fminf(sx[0], fminf(sx[1], sx[2]))); x1 = (int)ceilf(fmaxf(sx[0], fmaxf(sx[1], sx[2])));
    y0 = (int)floorf(fminf(sy[0], fminf(sy[1], sy[2]))); y1 = (int)ceilf(fmaxf(sy[0], fmaxf(sy[1], sy[2])));
    if (x0 < s_vx0) x0 = s_vx0;
    if (x1 > s_vx0 + s_vw) x1 = s_vx0 + s_vw;
    if (y0 < 0) y0 = 0;
    if (y1 > RH) y1 = RH;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            float px = x + 0.5f, py = y + 0.5f, l0, l1, l2, wsum, z, rr, gg, bb, aa, tr = 1, tg = 1, tb = 1, ta = 1;
            int k = y * RW + x;
            l0 = ((sx[1] - px) * (sy[2] - py) - (sy[1] - py) * (sx[2] - px)) / area;
            l1 = ((sx[2] - px) * (sy[0] - py) - (sy[2] - py) * (sx[0] - px)) / area;
            l2 = 1.0f - l0 - l1;
            if (l0 < 0 || l1 < 0 || l2 < 0) continue;
            z = l0 * sz[0] + l1 * sz[1] + l2 * sz[2];
            if (zon && (z < -1.0f || z > 1.0f)) continue;
            if (st_need0 && (s_st[k] & st_need0)) {
                if (zon && z < s_z[k] && (x < s_vx0 + s_vw / 8 || x >= s_vx0 + s_vw * 7 / 8)) c1r_blocked++;
                continue;
            }
            if (test && zon && (func_less ? !(z < s_z[k]) : !(z <= s_z[k]))) {
                if (fillz && fabsf(z - s_z[k]) < 2e-6f * (1.0f - z + 1e-3f)) c1r_ties++;
                continue;
            }
            wsum = l0 * iw[0] + l1 * iw[1] + l2 * iw[2];
#define PI(f) ((l0 * p[0].f * iw[0] + l1 * p[1].f * iw[1] + l2 * p[2].f * iw[2]) / wsum)
            rr = PI(r); gg = PI(g); bb = PI(b); aa = PI(a);
            if (shade != C1_SHADE_COLOR && t) {
                float u = PI(u), v = PI(v);
                int tx = (int)floorf(u * t->w), ty = (int)floorf(v * t->h);
                uint32_t c;
                if (tx < 0) tx = 0; if (tx >= t->w) tx = t->w - 1;
                if (ty < 0) ty = 0; if (ty >= t->h) ty = t->h - 1;
                c = t->p[ty * t->w + tx];   /* the game's: R low, then G, B, A high */
                tr = (c & 255) / 255.0f; tg = ((c >> 8) & 255) / 255.0f; tb = ((c >> 16) & 255) / 255.0f; ta = (c >> 24) / 255.0f;
            }
            {
                float m = shade == C1_SHADE_TEX2X ? 2.0f : 1.0f, orr, og, ob, oa;
                orr = fminf(1, tr * rr * m); og = fminf(1, tg * gg * m); ob = fminf(1, tb * bb * m); oa = ta * aa;
                if (alpha_test && !(oa > 0)) continue;
                if (st_mark >= 0) { if (st_mark == 2 || st_mark == 8) s_st[k] |= (uint8_t)st_mark; else s_st[k] = (uint8_t)st_mark; }
                if (fillz && zon && s_own[k] == 1 && s_z[k] < 1.0f) {
                    float r = (1.0f + s_fbias) * (1.0f - z) / (1.0f - s_z[k]);
                    int bk = r < 1.05f ? 0 : r < 1.10f ? 1 : r < 1.20f ? 2 : r < 1.50f ? 3 : 4;
                    s_ovh[bk]++; s_ov[k] = (uint8_t)(bk + 1);
                }
                if (write && zon) { s_z[k] = z; s_own[k] = fillz ? 2 : 1; }
                {
                    uint32_t d = s_col[k];
                    float dr = ((d >> 16) & 255) / 255.0f, dg = ((d >> 8) & 255) / 255.0f, db = (d & 255) / 255.0f;
                    if (blend == C1_BLEND_ALPHA) { orr = orr * oa + dr * (1 - oa); og = og * oa + dg * (1 - oa); ob = ob * oa + db * (1 - oa); }
                    else if (blend == C1_BLEND_ADD) { orr = fminf(1, orr + dr); og = fminf(1, og + dg); ob = fminf(1, ob + db); }
                    else if (blend == C1_BLEND_SUB) { orr = fmaxf(0, dr - orr); og = fmaxf(0, dg - og); ob = fmaxf(0, db - ob); }
                    s_col[k] = ((uint32_t)(orr * 255) << 16) | ((uint32_t)(og * 255) << 8) | (uint32_t)(ob * 255);
                    { static int px = -2, py; if (px == -2) { px = -1; if (getenv("RASTERPICK")) sscanf(getenv("RASTERPICK"), "%d,%d", &px, &py); }
                      if (x == px && y == py) fprintf(stderr, "PICK tex %d shade %d blend %d mode %d col %.2f %.2f %.2f texel %.2f %.2f %.2f uv %.4f %.4f texsize %d %d\n",
                        tex, shade, blend, s_mode, rr, gg, bb, tr, tg, tb, PI(u), PI(v), t ? t->w : 0, t ? t->h : 0); }
                }
            }
#undef PI
        }
}

/* clip at w >= 16 (c1_vp3's near plane: z = w - 32 >= -w) and draw */
static void clip_draw(cv *v, int tex, int blend, int shade, int zon, int fillz)
{
    cv in[8], out[8];
    int n = 3, m, i;
    const float NEAR = zon ? 16.0f : 1e-4f;
    memcpy(in, v, sizeof(cv) * 3);
    m = 0;
    for (i = 0; i < n; i++) {
        cv *a = &in[i], *b = &in[(i + 1) % n];
        int ain = a->w >= NEAR, bin = b->w >= NEAR;
        if (ain) out[m++] = *a;
        if (ain != bin) {
            float t = (NEAR - a->w) / (b->w - a->w);
            cv c;
            float *pa = &a->x, *pb = &b->x, *pc = &c.x;
            int k;
            for (k = 0; k < 10; k++) pc[k] = pa[k] + (pb[k] - pa[k]) * t;
            out[m++] = c;
        }
    }
    for (i = 1; i + 1 < m; i++) {
        cv t3[3] = { out[0], out[i], out[i + 1] };
        raster_tri(t3, tex, blend, shade, zon, fillz);
    }
}

void C1R_Draw3(const c1_gvert_t *v, int n, int tex, int blend, int shade)
{
    int i, j;
    int dm = s_mode & ~(C1_DEPTH_ZT | C1_DEPTH_ZW);
    int p2 = dm == C1_DEPTH_OFF || ((dm == C1_DEPTH_MARK || dm == C1_DEPTH_MARK_SKY || dm == C1_DEPTH_MARK_FX) && !(s_mode & (C1_DEPTH_ZT | C1_DEPTH_ZW))) ? 0
           : s_mode == C1_DEPTH_WRITE_NEAR ? 128 : 255;
    int p3 = s_mode == C1_DEPTH_TEST || s_mode == C1_DEPTH_TEST_NOWRITE;
    if (!C1R_On()) return;
    for (i = 0; i + 2 < n; i += 3) {
        cv c[3];
        for (j = 0; j < 3; j++) {
            const c1_gvert_t *g = &v[i + j];
            int m = g->m < 0 || g->m >= s_xf_n ? 0 : g->m;
            float r[12], w;
            memcpy(r, s_xf[m], sizeof(r));
            if (m < 2 && p2 == 255 && g->z > 0.0f) {
                float zz = g->z * (s_mode == C1_DEPTH_DECAL ? 0.996f : 1.0f);
                int k;
                for (k = 0; k < 8; k++) r[k] *= zz;
                r[8] = r[9] = r[10] = 0; r[11] = zz;
            }
            c[j].x = r[0] * g->x + r[1] * g->y + r[2] * g->z + r[3];
            c[j].y = r[4] * g->x + r[5] * g->y + r[6] * g->z + r[7];
            w = r[8] * g->x + r[9] * g->y + r[10] * g->z + r[11];
            c[j].w = w;
            if (s_fbias < 0) s_fbias = getenv("FILLBIAS") ? (float)atof(getenv("FILLBIAS")) : 0.02f;
            c[j].z = p2 == 255 ? w - 32.0f / (1.0f + s_fbias * (p3 ? 1 : 0)) : p2 == 128 ? -0.98f * w : 0.0f;
            c[j].u = g->u; c[j].v = g->v;
            c[j].r = g->r / 255.0f; c[j].g = g->g / 255.0f; c[j].b = g->b / 255.0f; c[j].a = g->a / 255.0f;
        }
        clip_draw(c, tex, blend, shade, p2 != 0, p3);
    }
}

void C1R_Draw(const c1_dvert_t *v, int n, int tex, int blend, int shade)
{
    int i, j;
    if (!C1R_On()) return;
    for (i = 0; i + 2 < n; i += 3) {
        cv c[3];
        for (j = 0; j < 3; j++) {
            const c1_dvert_t *d = &v[i + j];
            c[j].x = d->x * s_xs; c[j].y = -d->y / 120.0f; c[j].w = 1.0f;
            c[j].z = s_mode != C1_DEPTH_OFF ? d->z : 0.0f;
            c[j].u = d->u; c[j].v = d->v;
            c[j].r = d->r / 255.0f; c[j].g = d->g / 255.0f; c[j].b = d->b / 255.0f; c[j].a = d->a / 255.0f;
        }
        clip_draw(c, tex, blend, shade, s_mode != C1_DEPTH_OFF, 0);
    }
}

/* TEXCHECK (tex.c): the texture as the RSX would have it */
const uint32_t *C1R_TexP(int id, int *w)
{
    if (!C1R_On() || id <= 0 || id >= 4096 || !s_t[id].p) return 0;
    *w = s_t[id].w;
    return s_t[id].p;
}
