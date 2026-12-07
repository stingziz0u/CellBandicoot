/* CellBandicoot: the frame's vertex work (c1_vtx.h). The same expressions
 * as pc/gfx/soft.c's (SwRotTrans, SwRotTransPers, SwInterpSvtxLocal and
 * Normal, the svtx light, SwInterpCvtxLocal and Color), to the bit.
 *
 * The perspective: soft.c's ((offs<<16) + r*(proj<<16)/z) >> 16 is
 * offs + floor(r*proj / z) for every z from 1 to 0xFFFF (what it does when
 * the vertex is not culled): one 32-bit division, not a 64-bit one (and on
 * the SPU, which has no division, a float's quotient made exact). */
#include "c1_vtx.h"

_Static_assert(sizeof(c1_vjob_t) <= 256, "c1_vjob_t: 256 bytes on the SPU");
_Static_assert(sizeof(c1_wv_t) == 8, "c1_wv_t");
_Static_assert(sizeof(c1_ov_t) == 32, "c1_ov_t");

/* the game's vertex formats (formats/wgeo.h, svtx.h, cvtx.h) */
#ifdef __SPU__
typedef struct {              /* big-endian, as the PS3's */
  uint8_t r, g, b, z8;
  int16_t x:13; uint16_t z2:2; uint16_t fx:1;
  int16_t y:13; int16_t z3:3;
} v_wgeo;
#else
#include "formats/wgeo.h"
typedef wgeo_vertex v_wgeo;
#endif

typedef struct { uint8_t x, y, z; int8_t nx, ny, nz; } v_svtx;
typedef struct { uint8_t x, y, z; uint8_t r, g, b; } v_cvtx;

#define LIMIT(v,lo,hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

static inline int32_t floor_div(int32_t c, int32_t z)   /* z >= 1 */
{
  int32_t q;
#ifdef __SPU__
  float f = (float)c / (float)z;
  /* the estimate within int32 (2^31 does not fit: c = 0x7FFFFFFF, z = 1),
     and q + 1 in 64 bits: with q at 0x7FFFFFFF it wrapped and the loop
     went on for seconds (patch 26: "no answer in 100 ms") */
  if (f > 2147483520.0f) { f = 2147483520.0f; }
  if (f < -2147483648.0f) { f = -2147483648.0f; }
  q = (int32_t)f;
  /* the estimate is within a few units; past 64 steps (it never should be)
     the exact division, slow on the SPU but bounded. The remainder in 32
     bits (patch 49; before, two 64-bit products a step, which the SPU has
     to build out of 16-bit ones): rtp asks only for quotients under 65536,
     so the true remainder is small and its 32-bit wrap is exact (hosttest:
     180 million divisions against the exact one, the same) */
  {
    int k = 0;
    int32_t r = (int32_t)((uint32_t)c - (uint32_t)q * (uint32_t)z);
    while (r < 0 && k < 64) { q--; r += z; k++; }
    while (r >= z && k < 64) { q++; r -= z; k++; }
    if (k >= 64) {
      int64_t qq = (int64_t)c / z;
      if ((int64_t)c % z != 0 && c < 0) { qq--; }
      q = (int32_t)qq;
    }
  }
#else
  q = c / z;
  if ((c % z) != 0 && c < 0) { q--; }
#endif
  return q;
}

/* SwRotTransPers: out sx, sy, z; returns 0 when culled */
static inline int rtp(const c1_vjob_t *j, int32_t x, int32_t y, int32_t z,
  int32_t *sx, int32_t *sy, int32_t *sz) {
  const int16_t *m = j->m;
  int32_t rx, ry, rz;

  rx=(int64_t)((int64_t)(j->t[0]<<12)+(m[0]*x)+(m[1]*y)+(m[2]*z))>>12;
  ry=(int64_t)((int64_t)(j->t[1]<<12)+(m[3]*x)+(m[4]*y)+(m[5]*z))>>12;
  rz=(int64_t)((int64_t)(j->t[2]<<12)+(m[6]*x)+(m[7]*y)+(m[8]*z))>>12;
  if (rx > 0x7FFF || rx < -0x8000 || ry > 0x7FFF || ry < -0x8000
   || rz > 0xFFFF || rz < 0)
    return 0;
  if (rz == 0) { rz = 1; }
  if (j->proj <= 0xFFFF) {
    int32_t cx = rx*(int32_t)j->proj, cy = ry*(int32_t)j->proj;
    /* a quotient of 65536 or more is off the screen (culled below, the same
       0 either way): not worked out. On the SPU its estimate could be far
       off for such quotients (a vertex just in front of the camera): the
       correction loops ran for seconds ("no answer in 100 ms") */
    if ((int64_t)cx >= (int64_t)rz * 0x10000 || (int64_t)cx < -(int64_t)rz * 0x10000
     || (int64_t)cy >= (int64_t)rz * 0x10000 || (int64_t)cy < -(int64_t)rz * 0x10000)
      return 0;
    *sx = j->ox + floor_div(cx, rz);
    *sy = j->oy + floor_div(cy, rz);
  }
  else {                      /* (never: the game's projection is small) */
    *sx = ((int64_t)(j->ox<<16)+(((int64_t)rx*(j->proj<<16))/rz))>>16;
    *sy = ((int64_t)(j->oy<<16)+(((int64_t)ry*(j->proj<<16))/rz))>>16;
  }
  *sz = rz;
  if (*sx < -0x400 || *sx > 0x3FF || *sy < -0x400 || *sy > 0x3FF)
    return 0;
  return 1;
}

/* a vertex the PSX culls: why (C1V_WIDE, C1V_BEHIND; soft.c draws its
   polygons with the GPU renderer), and for a wide one where it falls
   (clamped) and its outcodes */
static void classify_bad(const c1_vjob_t *j, int32_t x, int32_t y, int32_t z, c1_wv_t *o)
{
  const int16_t *m = j->m;
  int64_t rx, ry, rz, cx, cy, sx, sy;
  int f;

  rx=((int64_t)j->t[0]*4096+(int64_t)m[0]*x+(int64_t)m[1]*y+(int64_t)m[2]*z)>>12;
  ry=((int64_t)j->t[1]*4096+(int64_t)m[3]*x+(int64_t)m[4]*y+(int64_t)m[5]*z)>>12;
  rz=((int64_t)j->t[2]*4096+(int64_t)m[6]*x+(int64_t)m[7]*y+(int64_t)m[8]*z)>>12;
  if (rz > 0xFFFF) { return; }                 /* past the PSX's far: culled */
  if (rz < C1V_NEAR_W) { o->z = 1; o->flags = C1V_BAD|C1V_BEHIND; return; }
  cx = rx*(int64_t)j->proj; cy = ry*(int64_t)j->proj;
  /* off by +-1024 or more: only the side matters (no division) */
  sx = cx >= rz*0x400 ? 0x7FFF : cx <= -rz*0x400 ? -0x7FFF : j->ox + cx/rz;
  sy = cy >= rz*0x400 ? 0x7FFF : cy <= -rz*0x400 ? -0x7FFF : j->oy + cy/rz;
  if (sx > 0x7FFF) { sx = 0x7FFF; } if (sx < -0x7FFF) { sx = -0x7FFF; }
  if (sy > 0x7FFF) { sy = 0x7FFF; } if (sy < -0x7FFF) { sy = -0x7FFF; }
  f = C1V_BAD|C1V_WIDE;
  if (sx < -j->hw) { f |= C1V_OC_L; }
  if (sx >  j->hw) { f |= C1V_OC_R; }
  if (sy < -j->hh) { f |= C1V_OC_T; }
  if (sy >  j->hh) { f |= C1V_OC_B; }
  o->sx = (int16_t)sx; o->sy = (int16_t)sy; o->z = (uint16_t)rz; o->flags = (uint8_t)f;
}

static void run_world(const c1_vjob_t *j, const v_wgeo *v, c1_wv_t *o)
{
  int32_t x, y, z, sx, sy, sz;
  uint32_t i;
  int f;

  for (i=0;i<j->n;i++,v++,o++) {
    x = (int16_t)(v->x*8);
    y = (int16_t)(v->y*8);
    z = (int16_t)((v->z8+(v->z2<<8)+(v->z3<<10))*8);
    if (!rtp(j, x, y, z, &sx, &sy, &sz)) {
      o->sx = o->sy = 0; o->z = 0; o->flags = C1V_BAD; o->pad = 0;
      classify_bad(j, x, y, z, o);
      continue;
    }
    f = 0;
    if (sx < -j->hw) { f |= C1V_OC_L; }
    if (sx >  j->hw) { f |= C1V_OC_R; }
    if (sy < -j->hh) { f |= C1V_OC_T; }
    if (sy >  j->hh) { f |= C1V_OC_B; }
    if (sx > -256+C1V_FILL_EDGE && sx < 256-C1V_FILL_EDGE
     && sy > -120+C1V_FILL_EDGE && sy < 120-C1V_FILL_EDGE) { f |= C1V_OC_IN; }
    o->sx = sx; o->sy = sy; o->z = sz; o->flags = f; o->pad = 0;
  }
}

/* SwInterpSvtxLocal / SwInterpCvtxLocal (the same) */
static inline void interp3(const c1_vjob_t *j, int32_t a0, int32_t a1, int32_t a2,
  int32_t b0, int32_t b1, int32_t b2, int32_t *u) {
  double t = j->interp;
  int32_t ax = ((j->fx-128)+a0)*4, ay = ((j->fy-128)+a1)*4, az = ((j->fz-128)+a2)*4;

  if (!j->has_next || (t == 0.0 && !j->is_last)) {
    u[0] = ax; u[1] = ay; u[2] = az;
  }
  else {
    int32_t bx = ((j->nfx-128)+b0)*4, by = ((j->nfy-128)+b1)*4, bz = ((j->nfz-128)+b2)*4;
    if (j->is_last) {
      u[0] = ax+((t+1)*(bx-ax));
      u[1] = ay+((t+1)*(by-ay));
      u[2] = az+((t+1)*(bz-az));
    }
    else {
      u[0] = ((1-t)*ax)+(t*bx);
      u[1] = ((1-t)*ay)+(t*by);
      u[2] = ((1-t)*az)+(t*bz);
    }
  }
}

static void run_object(const c1_vjob_t *j, const uint8_t *in, const uint8_t *next, c1_ov_t *o)
{
  int32_t u[3], n[3], ldir[3], c16[3], sx, sy, sz;
  double t = j->interp;
  uint32_t i;
  int k, nx;

  nx = j->has_next && !(t == 0.0 && !j->is_last);
  for (i=0;i<j->n;i++,o++) {
    const uint8_t *a = in + i*6, *b = next ? next + i*6 : a;
    interp3(j, a[0], a[1], a[2], b[0], b[1], b[2], u);
    o->u[0] = u[0]; o->u[1] = u[1]; o->u[2] = u[2]; o->pad3 = 0;
    o->pad = 0; o->pad2 = 0;
    if (rtp(j, u[0], u[1], u[2], &sx, &sy, &sz)) {
      o->sx = sx; o->sy = sy; o->z = sz; o->flags = 0;
    }
    else {
      o->sx = o->sy = 0; o->z = 0; o->flags = C1V_BAD;
    }
    if (j->kind == C1V_SVTX) {
      const v_svtx *va = (const v_svtx*)a, *vb = (const v_svtx*)b;
      /* SwInterpSvtxNormal */
      if (!nx) {
        n[0]=(int32_t)va->nx*256; n[1]=(int32_t)va->ny*256; n[2]=(int32_t)va->nz*256;
      }
      else if (j->is_last) {
        n[0]=((int32_t)va->nx*256)+((t+1)*(((int32_t)vb->nx*256)-((int32_t)va->nx*256)));
        n[1]=((int32_t)va->ny*256)+((t+1)*(((int32_t)vb->ny*256)-((int32_t)va->ny*256)));
        n[2]=((int32_t)va->nz*256)+((t+1)*(((int32_t)vb->nz*256)-((int32_t)va->nz*256)));
      }
      else {
        n[0]=(1-t)*((int32_t)va->nx*256)+(t)*((int32_t)vb->nx*256);
        n[1]=(1-t)*((int32_t)va->ny*256)+(t)*((int32_t)vb->ny*256);
        n[2]=(1-t)*((int32_t)va->nz*256)+(t)*((int32_t)vb->nz*256);
      }
      for (k=0;k<3;k++) {
        ldir[k]=(((int64_t)j->lm[k*3+0]*n[0])+((int64_t)j->lm[k*3+1]*n[1])+((int64_t)j->lm[k*3+2]*n[2]))>>12;
        ldir[k]=LIMIT(ldir[k],0,0x7FFF);
      }
      for (k=0;k<3;k++) {
        c16[k]=((int64_t)((int64_t)(j->bc[k]<<12))
              +(j->cm[k*3+0]*ldir[0])+(j->cm[k*3+1]*ldir[1])+(j->cm[k*3+2]*ldir[2]))>>12;
        c16[k]=LIMIT(c16[k],-0x8000,0x7FFF);
        o->c[k] = c16[k];
      }
    }
    else {
      const v_cvtx *va = (const v_cvtx*)a, *vb = (const v_cvtx*)b;
      uint8_t c[3];
      /* SwInterpCvtxColor (it has no next vertex without a next frame) */
      if (!j->has_next || (t == 0.0 && !j->is_last)) {
        c[0]=va->r; c[1]=va->g; c[2]=va->b;
      }
      else if (j->is_last) {
        c[0]=va->r+(t+1)*(vb->r-va->r);
        c[1]=va->g+(t+1)*(vb->g-va->g);
        c[2]=va->b+(t+1)*(vb->b-va->b);
      }
      else {
        c[0]=(1-t)*va->r+t*vb->r;
        c[1]=(1-t)*va->g+t*vb->g;
        c[2]=(1-t)*va->b+t*vb->b;
      }
      o->c[0] = c[0]; o->c[1] = c[1]; o->c[2] = c[2];
    }
  }
}

void C1V_Run(const c1_vjob_t *j, const void *in, const void *next, void *out)
{
  if (j->kind == C1V_WORLD)
    run_world(j, (const v_wgeo*)in, (c1_wv_t*)out);
  else
    run_object(j, (const uint8_t*)in, j->has_next ? (const uint8_t*)next : 0, (c1_ov_t*)out);
}
