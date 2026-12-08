/*
 * software gfx transformations
 */
#include "soft.h"
#include "pcgfx.h"
#include "c1_diag.h"
#include <stddef.h>
#include "tex.h"
#include "ns_swap.h"
#include "math.h"

#ifdef CFLAGS_EXTENSIONS
#include "ext/ext.h"
#endif

#define gte_divide(a,b) ((a)/(b))

sw_transform_struct params;

extern entry *cur_zone;

static rgb Rgb8To32(rgb8 c) {
  rgb res;
  res.r = c.r*16843009;
  res.g = c.g*16843009;
  res.b = c.b*16843009;
  return res;
}

static rgba Rgb8ToA32(rgb8 c) {
  rgba res;
  res.r = c.r*16843009;
  res.g = c.g*16843009;
  res.b = c.b*16843009;
  res.a = ~0;
  return res;
}

uint32_t SwSqrMagnitude2(int32_t a, int32_t b) {
  return ((int64_t)a*a+b*b) >> 13;
}

uint32_t SwSqrMagnitude3(int32_t a, int32_t b, int32_t c) {
  return ((int64_t)a*a+b*b+c*c) >> 20;
}

int SwRot(vec *in, vec *out, mat16 *m_rot) {
  vec r_vert;
  int res;

#define v in
#define r m_rot->m
  r_vert.x=(int64_t)((int64_t)(r[0][0]*v->x)+(r[0][1]*v->y)+(r[0][2]*v->z))>>12;
  r_vert.y=(int64_t)((int64_t)(r[1][0]*v->x)+(r[1][1]*v->y)+(r[1][2]*v->z))>>12;
  r_vert.z=(int64_t)((int64_t)(r[2][0]*v->x)+(r[2][1]*v->y)+(r[2][2]*v->z))>>12;
#undef v
#undef r
  res = 1;
  if (r_vert.x > 0x7FFF || r_vert.x < -0x8000
   || r_vert.y > 0x7FFF || r_vert.y < -0x8000
   || r_vert.z > 0xFFFF || r_vert.z < 0)
    res = 0;
  *out=r_vert;
  return res;
}

int SwRotTrans(vec *in, vec *out, vec *trans, mat16 *m_rot) {
  vec r_vert;
  int res;

#define v in
#define t trans
#define r m_rot->m
  r_vert.x=(int64_t)((int64_t)(t->x<<12)+(r[0][0]*v->x)+(r[0][1]*v->y)+(r[0][2]*v->z))>>12;
  r_vert.y=(int64_t)((int64_t)(t->y<<12)+(r[1][0]*v->x)+(r[1][1]*v->y)+(r[1][2]*v->z))>>12;
  r_vert.z=(int64_t)((int64_t)(t->z<<12)+(r[2][0]*v->x)+(r[2][1]*v->y)+(r[2][2]*v->z))>>12;
#undef v
#undef t
#undef r
  res = 1;
#ifdef CFLAGS_EXTENSIONS
  if (ext_config.enable_hwpersp) {
    if (r_vert.z <= 0) res = 0; /* only cull if strictly behind camera */
  } 
  else
#endif
  if (r_vert.x > 0x7FFF || r_vert.x < -0x8000
   || r_vert.y > 0x7FFF || r_vert.y < -0x8000
   || r_vert.z > 0xFFFF || r_vert.z < 0)
    res = 0;
  *out=r_vert;
  return res;
}

/* accuracy here depends on whether GTE division is emulated or normal division is used */
int SwRotTransPers(vec *in, vec *out, vec *trans, mat16 *m_rot, vec2 *offs, uint32_t proj) {
  vec r_vert;
  vec s_vert;
  int res;

  res = SwRotTrans(in, &r_vert, trans, m_rot);
  if (r_vert.z == 0) { r_vert.z = 1; }
  s_vert.x = ((int64_t)(offs->x<<16)+(((int64_t)r_vert.x*(proj<<16))/r_vert.z))>>16;
  s_vert.y = ((int64_t)(offs->y<<16)+(((int64_t)r_vert.y*(proj<<16))/r_vert.z))>>16;
  s_vert.z = r_vert.z;
  if (s_vert.x < -0x400 || s_vert.x > 0x3FF
   || s_vert.y < -0x400 || s_vert.y > 0x3FF)
    res = 0;
  *out=s_vert;
  return res;
}

#ifdef C1_HOSTTEST
#include <stdio.h>
#include <stdlib.h>
#endif
/* CellBandicoot: SwRotTransPers with one division in doubles instead of two
   64-bit integer ones (slow on the PPU): the quotient from the double, then
   made exact with its remainder; the same screen x and y, to the bit
   (hosttest: PERSCHECK=1 compares every call). When it returns 0 (the
   vertex is culled) out has the view's vertex: the callers drop it. */
static inline int32_t SwPersAxis(int32_t off, int32_t r, uint32_t proj, int32_t z, double inv) {
  int64_t a, q, m;

  a = (int64_t)r*(proj<<16);
  q = (int64_t)((double)a*inv);
  m = a - q*z;
  if (a >= 0) { if (m < 0) { q--; } else if (m >= z) { q++; } }
  else        { if (m > 0) { q++; } else if (m <= -z) { q--; } }
  return ((int64_t)(off<<16)+q)>>16;
}

#ifdef C1_HOSTTEST
static int c1_perscheck = -1;
unsigned c1_pc_calls, c1_pc_bad;
#endif

static int SwRotTransPersF(vec *in, vec *out, vec *trans, mat16 *m_rot, vec2 *offs, uint32_t proj) {
  vec r_vert, s_vert;
  double inv;

  if (!SwRotTrans(in, &r_vert, trans, m_rot)) { *out = r_vert; return 0; }
  if (r_vert.z == 0) { r_vert.z = 1; }
  inv = 1.0/(double)r_vert.z;
  s_vert.x = SwPersAxis(offs->x, r_vert.x, proj, r_vert.z, inv);
  s_vert.y = SwPersAxis(offs->y, r_vert.y, proj, r_vert.z, inv);
  s_vert.z = r_vert.z;
  *out = s_vert;
#ifdef C1_HOSTTEST
  if (c1_perscheck < 0) { c1_perscheck = getenv("PERSCHECK") && atoi(getenv("PERSCHECK")); }
  if (c1_perscheck) {
    vec o;
    int res = SwRotTransPers(in, &o, trans, m_rot, offs, proj);
    c1_pc_calls++;
    (void)res;
    if (o.x != s_vert.x || o.y != s_vert.y || o.z != s_vert.z) { c1_pc_bad++; }
  }
#endif
  if (s_vert.x < -0x400 || s_vert.x > 0x3FF
   || s_vert.y < -0x400 || s_vert.y > 0x3FF)
    return 0;
  return 1;
}

/* CellBandicoot: the GPU renderer (Options: Renderer GPU, c1_gpu 1). The
   polygons go into the ordering table as before: the same ones (culled the
   PSX's way), in the same order, with the same colours and textures. What
   changes is what the RSX gets: the vertices of the model or the world, not
   the screen's, and the polygon's transform in c1_xf (rows of the model to
   the screen, made by SwGpuXform; prim->flags has PRIM_FLAG_GPU and the
   row's index from bit 16; ps3/source/game/c1_play.c draws them): the RSX
   transforms what is drawn, in floats (no PSX jitter, textures perspective
   correct). The CPU still works out each vertex the PSX's way, for the
   table's order and what is culled (patch 21 drew what the PSX drops, and
   put the worlds in the table by the world's own depth: objects vanished
   behind the ground). Not drawn by the GPU: sprites, fragments, text (a few
   vertices each) and the dark2 worlds' (their shader uses the screen's x and
   y): as before, in screen space. c1_gpu 0: the "PSX" renderer. */
#include "ps3_draw.h"
#include "c1_vtx.h"
void SwDeferFlush(void);             /* the models' polygons waiting (SwTransformSvtx) */
extern unsigned long long C1_TimeUs(void), c1_fill_us, c1_list_us, c1_obj_us;   /* [perf] (c1_glue.c) */
extern unsigned long long c1_wwait_us, c1_owait_us;   /* [perf]: waiting for the SPUs */
extern unsigned c1_ojobs_spu, c1_ojobs_ppu, c1_wjobs_spu, c1_wjobs_ppu;
int c1_gpu = 0;
float c1_xf[C1_XF_MAX][C1_XF_FLOATS];
float c1_xf_kz[C1_XF_MAX];           /* the narrowing in each, 0 the HUD's (c1_play.c) */
int c1_xf_n = 2;                     /* 0 and 1: the screen's (c1_play.c) */
extern float c1_ot_zoom;             /* the 16:9 narrower view (c1_play.c) */
extern int c1_keep_on;               /* a HUD object: not narrowed */
extern float c1_keep_zoom;           /* its narrowing (1, or what flies to the HUD) */
#define PRIM_FLAG_GPU 0x8000
#define PRIM_GPU(m) (PRIM_FLAG_GPU | ((m) << 16))

/* the rows of m_rot, trans and the projection; -1 when the frame has no
   more (that one then goes the PSX's way) */
static int SwGpuXformF(mat16 *m_rot, const float *t, sw_transform_struct *p);
/* Crash's shadow and the QoL ring (gool.c, c1_qol.c): drawn after the list,
   tested against its depth (c1_play.c's decal pass), a little nearer: the
   same picture (the transform scaled as a whole), the depth 0.4% less */
int c1_decal_on = 0;
#define C1_DECAL_S 0.996f
static int SwGpuXform(mat16 *m_rot, vec *trans, sw_transform_struct *p) {
  float t[3];
  t[0] = (float)trans->x; t[1] = (float)trans->y; t[2] = (float)trans->z;
  return SwGpuXformF(m_rot, t, p);
}

/* a world's GPU transform with its translation unrounded: the game rounds
   each world's rotated translation down to a whole unit (GfxLoadWorlds,
   >> 12), so the corners two worlds share met up to a unit apart: at 720p
   thin lines between them showed what is behind (patch 47's video 33,
   the vertical levels). Exact (doubles), the corners meet; the PSX's
   integer one when the camera differs from the one world->trans had. */
static int SwGpuXformWorld(mat16 *m_rot, zone_world *w, sw_transform_struct *p) {
  const wgeo_header *wh = w->header;
  float t[3];
  int r;
  if (!wh || wh->is_backdrop) { return SwGpuXform(m_rot, &w->trans, p); }
  for (r=0;r<3;r++) {
    double d0 = (double)(wh->trans_x - (p->trans.x >> 8));
    double d1 = (double)(wh->trans_y - (p->trans.y >> 8));
    double d2 = (double)(wh->trans_z - (p->trans.z >> 8));
    double e = ((double)m_rot->m[r][0]*d0 + (double)m_rot->m[r][1]*d1 + (double)m_rot->m[r][2]*d2) / 4096.0;
    int32_t ti = r == 0 ? w->trans.x : r == 1 ? w->trans.y : w->trans.z;
    if (e < (double)ti - 2.0 || e > (double)ti + 2.0) { return SwGpuXform(m_rot, &w->trans, p); }
    t[r] = (float)e;
  }
  return SwGpuXformF(m_rot, t, p);
}

static int SwGpuXformF(mat16 *m_rot, const float *trans, sw_transform_struct *p) {
  float *r, z, pr, ox, oy, inv = 1.0f/4096.0f;
  int k;

  if (c1_xf_n >= C1_XF_MAX) { return -1; }
  r = c1_xf[c1_xf_n];
  z = c1_keep_on ? c1_keep_zoom : c1_ot_zoom;
  c1_xf_kz[c1_xf_n] = c1_keep_on ? 0.0f : z;
  pr = (float)p->screen_proj;
  ox = (float)p->screen.x;
  oy = (float)p->screen.y;
  for (k=0;k<3;k++)
    r[8+k] = (float)m_rot->m[2][k]*inv;
  r[11] = trans[2];
  /* screen = offs + proj*view/z: homogeneous, x*z = proj*vx + offs*vz */
  for (k=0;k<3;k++) {
    r[k]   = z*(pr*(float)m_rot->m[0][k]*inv + ox*r[8+k]);
    r[4+k] = z*(pr*(float)m_rot->m[1][k]*inv + oy*r[8+k]);
  }
  r[3] = z*(pr*trans[0] + ox*r[11]);
  r[7] = z*(pr*trans[1] + oy*r[11]);
  if (c1_decal_on) { for (k=0;k<12;k++) { r[k] *= C1_DECAL_S; } }
  return c1_xf_n++;
}

#ifdef C1_HOSTTEST
#define GC_ABS(a) ((a) < 0 ? -(a) : (a))
/* GPUCHECK=1: every GPU vertex also through SwRotTransPers, the shader's
   sums done here in floats, the two compared */
int c1_gpucheck = -1;
unsigned c1_gc_verts, c1_gc_far;
double c1_gc_maxerr;
static void SwGpuCheckVert(int m, vec *u, vec *t, mat16 *m_rot, sw_transform_struct *p) {
  vec s;
  float *r = c1_xf[m], w, x, y, z, e;

  if (!SwRotTransPers(u, &s, t, m_rot, &p->screen, p->screen_proj)) { return; }
  w = r[8]*u->x+r[9]*u->y+r[10]*u->z+r[11];
  x = (r[0]*u->x+r[1]*u->y+r[2]*u->z+r[3])/w;
  y = (r[4]*u->x+r[5]*u->y+r[6]*u->z+r[7])/w;
  z = c1_keep_on ? c1_keep_zoom : c1_ot_zoom;
  x = GC_ABS(x - s.x*z); y = GC_ABS(y - s.y*z);
  e = x > y ? x : y;
  c1_gc_verts++;
  if (e > c1_gc_maxerr) { c1_gc_maxerr = e; }
  /* the PSX's integers: the view's x, y floored (up to 1 unit: proj/z
     pixels), then the division truncated (1 pixel) */
  if (e > 1.5f + 1.5f*(float)p->screen_proj/(float)(s.z > 0 ? s.z : 1)*z) { c1_gc_far++;
    if (getenv("GPUCHECKV") && c1_gc_far < 12) printf("GV e %.2f s %d %d %d u %d %d %d t %d %d %d gpu %.2f %.2f w %.2f\n", e, s.x, s.y, s.z, u->x, u->y, u->z, t->x, t->y, t->z,
      (r[0]*u->x+r[1]*u->y+r[2]*u->z+r[3])/w, (r[4]*u->x+r[5]*u->y+r[6]*u->z+r[7])/w, w); }
}
#define GPUCHECK (c1_gpucheck < 0 ? (c1_gpucheck = getenv("GPUCHECK") && atoi(getenv("GPUCHECK"))) : c1_gpucheck)
#else
#define GPUCHECK 0
#define SwGpuCheckVert(m,u,t,r,p)
#endif

#define SwZeroMat(m) \
m[0][0]=0;m[0][1]=0;m[0][2]=0; \
m[1][0]=0;m[1][1]=0;m[1][2]=0; \
m[2][0]=0;m[2][1]=0;m[2][2]=0;
#define SwDiagMat(m,v) \
m[0][0]=(v)->x;m[0][1]=     0;m[0][2]=     0; \
m[1][0]=     0;m[1][1]=(v)->y;m[1][2]=     0; \
m[2][0]=     0;m[2][1]=     0;m[2][2]=(v)->z;
#define SwCopyMat(d,s) \
d[0][0]=s[0][0];d[0][1]=s[0][1];d[0][2]=s[0][2]; \
d[1][0]=s[1][0];d[1][1]=s[1][1];d[1][2]=s[1][2]; \
d[2][0]=s[2][0];d[2][1]=s[2][1];d[2][2]=s[2][2];
#define SwZeroMatrix(d)   SwZeroMat((d)->m)
#define SwDiagMatrix(d,v) SwDiagMat((d)->m,v)
#define SwCopyMatrix(d,s) SwCopyMat((d)->m,(s)->m)

void SwTransposeMatrix(mat16 *m) {
  mat16_t t;
  SwCopyMat(t, m->m);
  m->m[0][1]=t[1][0];
  m->m[0][2]=t[2][0];
  m->m[1][0]=t[0][1];
  m->m[1][2]=t[2][1];
  m->m[2][0]=t[0][2];
  m->m[2][1]=t[1][2];
}

void SwMulMatrix(mat16 *m_l, mat16 *m_r) {
  mat16_t a,b,t;

  SwCopyMat(a, m_l->m);
  SwCopyMat(b, m_r->m);
  t[0][0]=(a[0][0]*b[0][0]+a[0][1]*b[1][0]+a[0][2]*b[2][0])>>12;
  t[0][1]=(a[0][0]*b[0][1]+a[0][1]*b[1][1]+a[0][2]*b[2][1])>>12;
  t[0][2]=(a[0][0]*b[0][2]+a[0][1]*b[1][2]+a[0][2]*b[2][2])>>12;
  t[1][0]=(a[1][0]*b[0][0]+a[1][1]*b[1][0]+a[1][2]*b[2][0])>>12;
  t[1][1]=(a[1][0]*b[0][1]+a[1][1]*b[1][1]+a[1][2]*b[2][1])>>12;
  t[1][2]=(a[1][0]*b[0][2]+a[1][1]*b[1][2]+a[1][2]*b[2][2])>>12;
  t[2][0]=(a[2][0]*b[0][0]+a[2][1]*b[1][0]+a[2][2]*b[2][0])>>12;
  t[2][1]=(a[2][0]*b[0][1]+a[2][1]*b[1][1]+a[2][2]*b[2][1])>>12;
  t[2][2]=(a[2][0]*b[0][2]+a[2][1]*b[1][2]+a[2][2]*b[2][2])>>12;
  SwCopyMat(m_l->m, t);
}

void SwRotMatrixYXY(mat16 *m_rot, ang *rot) {
  int16_t sx, sy, sz, cx, cy, cz;
  int16_t sxsy, sxsz, sysz, cxsy, cxsz, sxcy, sxcz, sycz, cxcz;
  int16_t sxcysz, cxcysz, sxcycz, cxcycz;

  sx=sin(rot->x);sy=sin(rot->y);sz=sin(rot->z);
  cx=cos(rot->x);cy=cos(rot->y);cz=cos(rot->z);
  sxsy=(sx*sy)>>12;
  sxsz=(sx*sz)>>12;
  sysz=(sy*sz)>>12;
  cxsy=(cx*sy)>>12;
  cxsz=(cx*sz)>>12;
  sxcy=(sx*cy)>>12;
  sxcz=(sx*cz)>>12;
  sycz=(sy*cz)>>12;
  cxcz=(cx*cz)>>12;
  sxcysz=(sxcy*sz)>>12;
  sxcycz=(sxcy*cz)>>12;
  cxcysz=(cxsz*cy)>>12;
  cxcycz=(cxcz*cy)>>12;
  m_rot->m[0][0]=cxcz-sxcysz;
  m_rot->m[0][1]=sysz;
  m_rot->m[0][2]=sxcz+cxcysz;
  m_rot->m[1][0]=sxsy;
  m_rot->m[1][1]=cy;
  m_rot->m[1][2]=-cxsy;
  m_rot->m[2][0]=-cxsz-sxcycz;
  m_rot->m[2][1]=sycz;
  m_rot->m[2][2]=-sxsz+cxcycz;
}

void SwRotMatrixZXY(mat16 *m_rot, ang *rot) {
  int16_t sx, sy, sz, cx, cy, cz;
  int16_t sxsy, sxsz, cxsz, cysz, sxcy, sxcz, cxcy, cxcz, cycz;
  int16_t sxsysz, cxsysz, sxsycz, cxsycz;

  sx=sin(rot->x);sy=sin(rot->y);sz=sin(rot->z);
  cx=cos(rot->x);cy=cos(rot->y);cz=cos(rot->z);
  sxsy=(sx*sy)>>12;
  sxsz=(sx*sz)>>12;
  cxsz=(cx*sz)>>12;
  cysz=(cy*sz)>>12;
  sxcy=(sx*cy)>>12;
  sxcz=(sx*cz)>>12;
  cxcy=(cx*cy)>>12;
  cxcz=(cx*cz)>>12;
  cycz=(cy*cz)>>12;
  sxsysz=(sxsy*sz)>>12;
  cxsysz=(cxsz*sy)>>12;
  sxsycz=(sxsy*cz)>>12;
  cxsycz=(cxcz*sy)>>12;
  m_rot->m[0][0]=cxcz-sxsysz;
  m_rot->m[0][1]=-cysz;
  m_rot->m[0][2]=sxcz+cxsysz;
  m_rot->m[1][0]=cxsz+sxsycz;
  m_rot->m[1][1]=cycz;
  m_rot->m[1][2]=sxsz-cxsycz;
  m_rot->m[2][0]=-sxcy;
  m_rot->m[2][1]=sy;
  m_rot->m[2][2]=cxcy;
}

void SwScaleMatrix(mat16 *m_scale, vec *v) {
  SwDiagMatrix(m_scale, v);
}

void SwCalcObjectMatrices(
  mat16 *m_rot,
  tgeo_header *header,
  gool_vectors *vectors,
  gool_colors *colors,
  sw_transform_struct *params) {
  mat16 m_lrot, m_light, m_color;
  ang lrot;

  SwCalcObjectRotMatrix(m_rot, header, vectors, params);
  if (vectors->scale.x >= 0)
    lrot.x = vectors->rot.x - vectors->rot.z;
  else
    lrot.x = -vectors->rot.x - vectors->rot.z;
  lrot.y = vectors->rot.y;
  lrot.z = vectors->rot.z;
  lrot.x = angle12(-lrot.x);
  lrot.y = angle12(-lrot.y);
  lrot.z = angle12(-lrot.z);
  SwRotMatrixYXY(&m_lrot, &lrot);
  SwCopyMatrix(&m_light, &colors->light_mat);
  if (vectors->scale.x < 0) {
    m_light.m[0][0] = -m_light.m[0][0];
    m_light.m[1][0] = -m_light.m[1][0];
    m_light.m[2][0] = -m_light.m[2][0];
  }
  SwTransposeMatrix(&m_lrot);
  SwMulMatrix(&m_light, &m_lrot);
  SwCopyMatrix(&params->m_light, &m_light);
  SwCopyMatrix(&m_color, &colors->color_mat);
  SwTransposeMatrix(&m_color);
  SwCopyMatrix(&params->m_color, &m_color);
  params->back_color.r = (colors->color.r*colors->intensity.r)>>8;
  params->back_color.g = (colors->color.g*colors->intensity.g)>>8;
  params->back_color.b = (colors->color.b*colors->intensity.b)>>8;
}

void SwCalcObjectRotMatrix(
  mat16 *m_rot,
  tgeo_header *header,
  gool_vectors *vectors,
  sw_transform_struct *params) {
  mat16 m_rot2, m_scale;
  ang rot;
  vec scale;

  rot.x = angle12(vectors->rot.x - vectors->rot.z);
  rot.y = angle12(vectors->rot.y);
  rot.z = angle12(vectors->rot.z);
  scale.x = (int16_t)((vectors->scale.x*header->scale_x)>>12);
  scale.y = (int16_t)((vectors->scale.y*header->scale_y)>>12);
  scale.z = (int16_t)((vectors->scale.z*header->scale_z)>>12);
  SwCopyMatrix(&m_rot2, m_rot);
  SwRotMatrixYXY(&params->m_rot, &rot);
  SwMulMatrix(&m_rot2, &params->m_rot);
  SwCopyMatrix(&params->m_rot, &m_rot2);
  SwDiagMatrix(&m_scale, &scale);
  SwMulMatrix(&params->m_rot, &m_scale);
  params->m_rot.m[1][0] /= 8; params->m_rot.m[1][0] *= -5;
  params->m_rot.m[1][1] /= 8; params->m_rot.m[1][1] *= -5;
  params->m_rot.m[1][2] /= 8; params->m_rot.m[1][2] *= -5;
  params->m_rot.m[2][0] = -params->m_rot.m[2][0];
  params->m_rot.m[2][1] = -params->m_rot.m[2][1];
  params->m_rot.m[2][2] = -params->m_rot.m[2][2];
}

int SwCalcSpriteRotMatrix(
  gool_vectors *obj_vectors,
  gool_vectors *cam_vectors,
  int flag,
  int shrink,
  mat16 *m_rot,
  int32_t depth,
  int32_t max_depth,
  sw_transform_struct *params) {
  mat16 m_scale;
  vec trans, scale;
  ang rot;

  if (flag==0) {
    trans.x = (obj_vectors->trans.x - cam_vectors->trans.x) >> 8;
    trans.y = (obj_vectors->trans.y - cam_vectors->trans.y) >> 8;
    trans.z = (obj_vectors->trans.z - cam_vectors->trans.z) >> 8;
    SwRot(&trans, &params->trans, m_rot);
    //if (trans.z <= depth
    // || min(12000,max_depth?max_depth:12000) < trans.z)
    //  return 0;
    rot.y = ((int32_t)(cam_vectors->rot.y << 21)) >> 21;
    rot.x = ((int32_t)(cam_vectors->rot.x << 21)) >> 21;
    rot.z = ((int32_t)(cam_vectors->rot.z << 20)) >> 20;
    rot.x = obj_vectors->rot.x - limit(rot.x,-170,170);
    rot.y = obj_vectors->rot.y - limit(rot.y,-170,170);
    rot.z = obj_vectors->rot.z - rot.z;
  }
  else {
    trans.x = obj_vectors->trans.x >> 8;
    trans.y = -obj_vectors->trans.y >> 8;
    trans.z = depth;
    params->trans = trans;
    rot = obj_vectors->rot;
  }
  scale.x = obj_vectors->scale.x >> shrink;
  scale.y = obj_vectors->scale.y >> shrink;
  scale.z = obj_vectors->scale.z >> shrink;
  SwRotMatrixZXY(&params->m_rot, &rot);
  SwDiagMatrix(&m_scale, &scale);
  SwMulMatrix(&params->m_rot, &m_scale);
  params->m_rot.m[1][0] /= 8; params->m_rot.m[1][0] *= -5;
  params->m_rot.m[1][1] /= 8; params->m_rot.m[1][1] *= -5;
  params->m_rot.m[1][2] /= 8; params->m_rot.m[1][2] *= -5;
  params->m_rot.m[2][0] = 0; /* limit rotation to xy plane */
  params->m_rot.m[2][1] = 0;
  params->m_rot.m[2][2] = 0;
  return 1;
}

#ifdef CFLAGS_EXTENSIONS

static inline void SwInterpSvtxLocal(
  svtx_frame *frame, 
  svtx_frame *next_frame, 
  svtx_vertex *vert, 
  svtx_vertex *next_vert, 
  double interp, 
  int is_last_frame, 
  vec *u_vert) {
  if (!next_frame || (interp == 0.0 && !is_last_frame)) {
    u_vert->x=((frame->x-128)+vert->x)*4;
    u_vert->y=((frame->y-128)+vert->y)*4;
    u_vert->z=((frame->z-128)+vert->z)*4;
  }
  else if (is_last_frame) {
    u_vert->x=(((frame->x-128)+vert->x)*4)+((interp+1)*
              ((((next_frame->x-128)+next_vert->x)*4)-(((frame->x-128)+vert->x)*4)));
    u_vert->y=(((frame->y-128)+vert->y)*4)+((interp+1)*
              ((((next_frame->y-128)+next_vert->y)*4)-(((frame->y-128)+vert->y)*4)));
    u_vert->z=(((frame->z-128)+vert->z)*4)+((interp+1)*
              ((((next_frame->z-128)+next_vert->z)*4)-(((frame->z-128)+vert->z)*4)));
  }
  else {      
    u_vert->x=((1-interp)*(((frame->x-128)+vert->x)*4)) +
              (interp*(((next_frame->x-128)+next_vert->x)*4));
    u_vert->y=((1-interp)*(((frame->y-128)+vert->y)*4)) +
              (interp*(((next_frame->y-128)+next_vert->y)*4));
    u_vert->z=((1-interp)*(((frame->z-128)+vert->z)*4)) +
              (interp*(((next_frame->z-128)+next_vert->z)*4));
  }
}

static inline void SwInterpSvtxNormal(
  svtx_frame *frame, 
  svtx_frame *next_frame, 
  svtx_vertex *vert, 
  svtx_vertex *next_vert, 
  double interp, 
  int is_last_frame, 
  vec *norm)  {
  if (!next_frame || (interp == 0.0 && !is_last_frame)) {
    norm->x=(int32_t)vert->normal_x*256;
    norm->y=(int32_t)vert->normal_y*256;
    norm->z=(int32_t)vert->normal_z*256;
  }
  else if (is_last_frame) {
    norm->x=((int32_t)vert->normal_x*256)+
          ((interp+1)*(((int32_t)next_vert->normal_x*256)-((int32_t)vert->normal_x*256)));
    norm->y=((int32_t)vert->normal_y*256)+
          ((interp+1)*(((int32_t)next_vert->normal_y*256)-((int32_t)vert->normal_y*256)));
    norm->z=((int32_t)vert->normal_z*256)+
          ((interp+1)*(((int32_t)next_vert->normal_z*256)-((int32_t)vert->normal_z*256)));
  }
  else {
    norm->x=(1-interp)*((int32_t)vert->normal_x*256) +
        (interp)*((int32_t)next_vert->normal_x*256);
    norm->y=(1-interp)*((int32_t)vert->normal_y*256) +
        (interp)*((int32_t)next_vert->normal_y*256);
    norm->z=(1-interp)*((int32_t)vert->normal_z*256) +
        (interp)*((int32_t)next_vert->normal_z*256);
  }
}

static inline void SwInterpCvtxLocal(
  cvtx_frame *frame,
  cvtx_frame *next_frame,
  cvtx_vertex *vert,
  cvtx_vertex *next_vert,
  double interp,
  int is_last_frame,
  vec *u_vert) {
  if (!next_frame || (interp == 0.0 && !is_last_frame)) {
    u_vert->x=((frame->x-128)+vert->x)*4;
    u_vert->y=((frame->y-128)+vert->y)*4;
    u_vert->z=((frame->z-128)+vert->z)*4;
  }
  else if (is_last_frame) {
    u_vert->x=(((frame->x-128)+vert->x)*4)+((interp+1)*
              ((((next_frame->x-128)+next_vert->x)*4)-(((frame->x-128)+vert->x)*4)));
    u_vert->y=(((frame->y-128)+vert->y)*4)+((interp+1)*
              ((((next_frame->y-128)+next_vert->y)*4)-(((frame->y-128)+vert->y)*4)));
    u_vert->z=(((frame->z-128)+vert->z)*4)+((interp+1)*
              ((((next_frame->z-128)+next_vert->z)*4)-(((frame->z-128)+vert->z)*4)));
  }
  else {
    u_vert->x=((1-interp)*(((frame->x-128)+vert->x)*4)) +
              (interp*(((next_frame->x-128)+next_vert->x)*4));
    u_vert->y=((1-interp)*(((frame->y-128)+vert->y)*4)) +
              (interp*(((next_frame->y-128)+next_vert->y)*4));
    u_vert->z=((1-interp)*(((frame->z-128)+vert->z)*4)) +
              (interp*(((next_frame->z-128)+next_vert->z)*4));
  }
}

static inline void SwInterpCvtxColor(
  cvtx_vertex *vert, cvtx_vertex *next_vert,
  double interp, int is_last_frame, rgb8 *color) {
  if (!next_vert || (interp == 0.0 && !is_last_frame)) {
    color->r=vert->r;
    color->g=vert->g;
    color->b=vert->b;
  }
  else if (is_last_frame) {
    color->r=vert->r+(interp+1)*(next_vert->r-vert->r);
    color->g=vert->g+(interp+1)*(next_vert->g-vert->g);
    color->b=vert->b+(interp+1)*(next_vert->b-vert->b);
  }
  else {
    color->r=(1-interp)*vert->r+interp*next_vert->r;
    color->g=(1-interp)*vert->g+interp*next_vert->g;
    color->b=(1-interp)*vert->b+interp*next_vert->b;
  }
}

#endif

/* CellBandicoot: the models (svtx, cvtx) wait, in order, and their vertices
   are worked out meanwhile (pc/gfx/c1_vtx.c: on an SPU while the PPU goes
   on with the next objects, or here). Their polygons go into the ordering
   table when something else is about to (SwDeferFlush: the worlds, the
   fragments, the text, the HUD's markers, the frame's end) or a page of the
   game's data is about to be read over: the same table, in the same order,
   as each one at once (hosttest). Each vertex once (soft.c did 3 per
   polygon, most of them several times). */
typedef struct {
  int kind;                       /* C1V_SVTX, C1V_CVTX */
  void *frame;
  void *ot;
  tgeo_polygon *polys;
  tgeo_header *header;
  int32_t cull_face;
  uint32_t far;
  void * P32 *prims_tail;
  int arg;                        /* svtx: flag; cvtx: shamt */
  sw_transform_struct params;
  c1_ov_t *ov;
  c1_vslot_t *slot;               /* the SPU's, or 0: done */
} sw_defer_t;

#define DEFER_MAX 192
#define OV_POOL (48*1024)
static sw_defer_t defer[DEFER_MAX];
static int defer_n;
static c1_ov_t ov_pool[OV_POOL] __attribute__((aligned(128)));
static int ov_used;
static c1_vslot_t defer_jobs[DEFER_MAX];
int c1_spu_min_verts = 48;        /* smaller models: here (an SPU's start costs more) */

static void SwSvtxPolys(sw_defer_t *d);
static void SwCvtxPolys(sw_defer_t *d);

void SwDeferFlush(void) {
  unsigned long long t0;
  int i;

  if (!defer_n) { return; }
  t0 = C1_TimeUs();
  for (i=0;i<defer_n;i++) {
    sw_defer_t *d = &defer[i];
    C1TR('K', i, d->kind, d->slot != 0);
    if (d->slot) {
      unsigned long long tw = C1_TimeUs();
      PS3_Spu_Wait(d->slot);
      c1_owait_us += C1_TimeUs() - tw;
    }
    if (d->kind == C1V_SVTX) { SwSvtxPolys(d); }
    else { SwCvtxPolys(d); }
  }
  C1TR('k', defer_n, 0, 0);
  defer_n = 0;
  ov_used = 0;
  c1_obj_us += C1_TimeUs() - t0;
}

/* the model's vertex count: past the last one its polygons use */
static int SwModelVerts(tgeo_polygon *polys, tgeo_header *header) {
  static tgeo_header *last_h[64];
  static int last_n[64];
  int i, n, h;

  h = ((uintptr_t)header >> 4) & 63;
  if (last_h[h] == header) { return last_n[h]; }
  n = 0;
  for (i=0;i<(int)header->poly_count;i++) {
    if ((int)polys[i].a_idx > n) { n = polys[i].a_idx; }
    if ((int)polys[i].b_idx > n) { n = polys[i].b_idx; }
    if ((int)polys[i].c_idx > n) { n = polys[i].c_idx; }
  }
  n = header->poly_count ? n/6 + 1 : 0;
  last_h[h] = header; last_n[h] = n;
  return n;
}

static void SwDefer(int kind, void *frame, void *next, void *ot, tgeo_polygon *polys,
  tgeo_header *header, int32_t cull_face, uint32_t far, void * P32 *prims_tail,
  int arg, sw_transform_struct *params) {
  unsigned long long t0;
  sw_defer_t *d;
  c1_vjob_t *j;
  c1_vslot_t *s;
  svtx_frame *f, *nf;
  int n, i;

  t0 = C1_TimeUs();
  n = SwModelVerts(polys, header);
  if (defer_n >= DEFER_MAX || ov_used + ((n+3)&~3) > OV_POOL) { SwDeferFlush(); }
  if (n > OV_POOL) { n = OV_POOL; }    /* (never) */
  d = &defer[defer_n];
  s = &defer_jobs[defer_n];
  defer_n++;
  d->kind = kind; d->frame = frame; d->ot = ot; d->polys = polys; d->header = header;
  d->cull_face = cull_face; d->far = far; d->prims_tail = prims_tail; d->arg = arg;
  d->params = *params;
  d->ov = &ov_pool[ov_used];
  ov_used += (n+3)&~3;                 /* 128 bytes: the SPU writes whole lines */
  j = &s->j;
  memset(j, 0, sizeof(*j));
  f = (svtx_frame*)frame;              /* (cvtx_frame: the same header) */
  nf = (svtx_frame*)next;
  j->kind = kind;
  j->n = n;
  j->ea_in = (uint32_t)(uintptr_t)f->vertices;
  j->ea_next = nf ? (uint32_t)(uintptr_t)nf->vertices : 0;
  j->ea_out = (uint32_t)(uintptr_t)d->ov;
  j->has_next = nf != 0;
  j->fx = f->x; j->fy = f->y; j->fz = f->z;
  if (nf) { j->nfx = nf->x; j->nfy = nf->y; j->nfz = nf->z; }
  j->t[0] = params->trans.x; j->t[1] = params->trans.y; j->t[2] = params->trans.z;
  for (i=0;i<9;i++) {
    j->m[i] = params->m_rot.m[i/3][i%3];
    j->lm[i] = params->m_light.m[i/3][i%3];
    j->cm[i] = params->m_color.m[i/3][i%3];
  }
  j->bc[0] = params->back_color.r; j->bc[1] = params->back_color.g; j->bc[2] = params->back_color.b;
  j->ox = params->screen.x; j->oy = params->screen.y;
  j->proj = params->screen_proj;
#ifdef CFLAGS_EXTENSIONS
  j->interp = hq.interp;
  j->is_last = hq.is_last_frame;
#endif
  d->slot = 0;
  C1TR('J', kind, n, (int)(uintptr_t)f);
  if (n >= c1_spu_min_verts && PS3_Spu_Submit(s)) { d->slot = s; c1_ojobs_spu++; }
  else { C1V_Run(j, f->vertices, nf ? nf->vertices : 0, d->ov); c1_ojobs_ppu++; }
  c1_obj_us += C1_TimeUs() - t0;
}

void SwTransformSvtx(
  svtx_frame *frame,
  void *ot,
  tgeo_polygon *polys,
  tgeo_header *header,
  int32_t cull_face,
  uint32_t far,
  void * P32 *prims_tail,
  rect28 *regions,
  int flag,
  sw_transform_struct *params) {
  svtx_frame *next = 0;

  (void)regions;
#ifdef CFLAGS_EXTENSIONS
  if (ext_config.enable_hwpersp) { return; }   /* (off in this port) */
  next = hq.next_frame;
#endif
  SwDefer(C1V_SVTX, frame, next, ot, polys, header, cull_face, far, prims_tail, flag, params);
}

static void SwSvtxPolys(sw_defer_t *d) {
  svtx_frame *frame = (svtx_frame*)d->frame;
  tgeo_header *header = d->header;
  tgeo_polygon *polys = d->polys;
  sw_transform_struct *params = &d->params;
  int32_t cull_face = d->cull_face;
  uint32_t far = d->far;
  void * P32 *prims_tail = d->prims_tail;
  void *ot = d->ot;
  int flag = d->arg;
  tgeo_polygon *poly;
  tgeo_texinfo *texinfos, info;
  const c1_ov_t *ov, *pv[3];
  vec r_verts[3], m_verts[3];
  fvec uvs[4]; /* only first 3 are used */
  int gm;
  rgb8 color;
  srgb color16;
  poly3i *prim, *next;
  int32_t ndot;
  int32_t z_min, z_max, z_sum;
  int i,ii,texid,z_idx,res;

  (void)frame;
  ov = d->ov;
  texinfos = header->texinfos;
  gm = c1_gpu ? SwGpuXform(&params->m_rot, &params->trans, params) : -1;
  for (i=0;i<(int)header->poly_count;i++) {
    poly=&polys[i];
    if (((tgeo_texinfo*)&((uint32_t*)texinfos)[poly->texinfo_idx])->type == 1)
      NSSwap32(&((uint32_t*)texinfos)[poly->texinfo_idx+1], 2);
    info=*(tgeo_texinfo*)&((uint32_t*)texinfos)[poly->texinfo_idx];
    pv[0]=&ov[poly->a_idx/6];
    pv[1]=&ov[poly->b_idx/6];
    pv[2]=&ov[poly->c_idx/6];
    res = 1;
    for (ii=0;ii<3;ii++) {
      if (pv[ii]->flags & C1V_BAD) { res = 0; break; }
      r_verts[ii].x = pv[ii]->sx; r_verts[ii].y = pv[ii]->sy; r_verts[ii].z = pv[ii]->z;
      m_verts[ii].x = pv[ii]->u[0]; m_verts[ii].y = pv[ii]->u[1]; m_verts[ii].z = pv[ii]->u[2];
      if (gm >= 0 && GPUCHECK) { SwGpuCheckVert(gm, &m_verts[ii], &params->trans, &params->m_rot, params); }
    }
    if (!res) { continue; }
    if (!info.no_cull) {
      ndot = (r_verts[0].x*r_verts[1].y) + (r_verts[1].x*r_verts[2].y)
           + (r_verts[2].x*r_verts[0].y) - (r_verts[0].x*r_verts[2].y)
           - (r_verts[1].x*r_verts[0].y) - (r_verts[2].x*r_verts[1].y);
      if (ndot == 0 || (ndot ^ cull_face) < 0) { continue; }
    }
    prim=(poly3i*)*prims_tail;
    if (poly->is_flat_shaded) {
      color.r=info.r;
      color.g=info.g;
      color.b=info.b;
      prim->colors[0]=Rgb8ToA32(color);
      prim->colors[1]=Rgb8ToA32(color);
      prim->colors[2]=Rgb8ToA32(color);
    }
    else {
      for (ii=0;ii<3;ii++) {
        /* the light's colour16 of the vertex (c1_vtx.c), then the polygon's */
        color16.r=pv[ii]->c[0];
        color16.g=pv[ii]->c[1];
        color16.b=pv[ii]->c[2];
        color16.r=((int16_t)(info.r<<4)*color16.r)>>12;
        color16.g=((int16_t)(info.g<<4)*color16.g)>>12;
        color16.b=((int16_t)(info.b<<4)*color16.b)>>12;
        color16.r=limit(color16.r,-0x8000,0x7FFF);
        color16.g=limit(color16.g,-0x8000,0x7FFF);
        color16.b=limit(color16.b,-0x8000,0x7FFF);
        color.r=limit(color16.r>>4,0,0xFF);
        color.g=limit(color16.g>>4,0,0xFF);
        color.b=limit(color16.b>>4,0,0xFF);
        prim->colors[ii]=Rgb8ToA32(color);
      }
    }
    if (info.type == 1) { /* textured poly? */
      texid = TextureLoad((texinfo*)&info, &uvs);
    }
    else
      texid = -1;
    for (ii=0;ii<3;ii++) {
      prim->verts[ii]=gm >= 0 ? m_verts[ii] : r_verts[ii];
      prim->uvs[ii]=uvs[ii];
    }
    prim->texid = texid;
    prim->flags = info.semi_trans | (c1_decal_on ? PRIM_FLAG_DECAL : 0);
    if (gm >= 0) { prim->flags |= PRIM_GPU(gm); }
    if (flag) {
      z_min=min(min(r_verts[0].z,r_verts[1].z),r_verts[2].z);
      z_max=max(max(r_verts[0].z,r_verts[1].z),r_verts[2].z);
      z_sum=(3*(z_min+z_max))/2;
    }
    else
      z_sum = r_verts[0].z+r_verts[1].z+r_verts[2].z;
    z_idx = far - (z_sum/32);
    z_idx = limit(z_idx, 0, 0x7FF);
    next = ((poly3i * P32 *)ot)[z_idx];
    prim->next = next;
    prim->type = 1;
    ((poly3i * P32 *)ot)[z_idx] = prim;
    *prims_tail+=sizeof(poly3i);
  }
}

void SwTransformCvtx(
  cvtx_frame *frame,
  void *ot,
  tgeo_polygon *polys,
  tgeo_header *header,
  int32_t cull_face,
  uint32_t far,
  void * P32 *prims_tail,
  rect28 *regions,
  int shamt,
  sw_transform_struct *params) {
  cvtx_frame *next = 0;

  (void)regions;
#ifdef CFLAGS_EXTENSIONS
  if (ext_config.enable_hwpersp) { return; }   /* (off in this port) */
  next = hq.next_cvtx_frame;
#endif
  SwDefer(C1V_CVTX, frame, next, ot, polys, header, cull_face, far, prims_tail, shamt, params);
}

static void SwCvtxPolys(sw_defer_t *d) {
  tgeo_header *header = d->header;
  tgeo_polygon *polys = d->polys;
  sw_transform_struct *params = &d->params;
  int32_t cull_face = d->cull_face;
  uint32_t far = d->far;
  void * P32 *prims_tail = d->prims_tail;
  void *ot = d->ot;
  int shamt = d->arg;
  tgeo_polygon *poly;
  tgeo_texinfo *texinfos, info;
  const c1_ov_t *ov, *pv[3];
  vec r_verts[3], m_verts[3];
  fvec uvs[4]; /* only first 3 are used */
  rgb8 u_color, color;
  int gm;
  poly3i *prim, *next;
  int32_t ndot;
  int32_t z_sum;
  int32_t t1, t2, t3;
  int i, ii, texid, z_idx, res;
  int idx_adj;

  ov = d->ov;
  texinfos = header->texinfos;
  gm = c1_gpu ? SwGpuXform(&params->m_rot, &params->trans, params) : -1;
  for (i=0;i<(int)header->poly_count;i++) {
    poly=&polys[i];
    if (((tgeo_texinfo*)&((uint32_t*)texinfos)[poly->texinfo_idx])->type == 1)
      NSSwap32(&((uint32_t*)texinfos)[poly->texinfo_idx+1], 2);
    info=*(tgeo_texinfo*)&((uint32_t*)texinfos)[poly->texinfo_idx];
    pv[0]=&ov[poly->a_idx/6];
    pv[1]=&ov[poly->b_idx/6];
    pv[2]=&ov[poly->c_idx/6];
    res = 1;
    for (ii=0;ii<3;ii++) {
      if (pv[ii]->flags & C1V_BAD) { res = 0; break; }
      r_verts[ii].x = pv[ii]->sx; r_verts[ii].y = pv[ii]->sy; r_verts[ii].z = pv[ii]->z;
      m_verts[ii].x = pv[ii]->u[0]; m_verts[ii].y = pv[ii]->u[1]; m_verts[ii].z = pv[ii]->u[2];
      if (gm >= 0 && GPUCHECK) { SwGpuCheckVert(gm, &m_verts[ii], &params->trans, &params->m_rot, params); }
    }
    if (!res) { continue; }
    idx_adj = 0;
    ndot = (r_verts[0].x*r_verts[1].y) + (r_verts[1].x*r_verts[2].y)
         + (r_verts[2].x*r_verts[0].y) - (r_verts[0].x*r_verts[2].y)
         - (r_verts[1].x*r_verts[0].y) - (r_verts[2].x*r_verts[1].y);
    if (ndot == 0 || (ndot ^ cull_face) < 0) {
      if (!info.no_cull) { continue; }
      idx_adj = 12;
    }
    prim=(poly3i*)*prims_tail;
    t1=info.t1;t2=info.t2;t3=info.t3;
    for (ii=0;ii<3;ii++) {
      u_color.r = pv[ii]->c[0]; u_color.g = pv[ii]->c[1]; u_color.b = pv[ii]->c[2];
      color.r = ((t1>=0 ?
          (127-abs(t1))*0   +     (abs(t1)*(int32_t)u_color.r)
        : (128-abs(t1))*255 + ((abs(t1)-1)*(int32_t)u_color.r))*32)>>(shamt+12);
      color.g = ((t2>=0 ?
          (127-abs(t2))*0   +     (abs(t2)*(int32_t)u_color.g)
        : (128-abs(t2))*255 + ((abs(t2)-1)*(int32_t)u_color.g))*32)>>(shamt+12);
      color.b = ((t3>=0 ?
          (127-abs(t3))*0   +     (abs(t3)*(int32_t)u_color.b)
        : (128-abs(t3))*255 + ((abs(t3)-1)*(int32_t)u_color.b))*32)>>(shamt+12);
      prim->colors[ii]=Rgb8ToA32(color);
    }
    if (info.type == 1) { /* textured poly? */
      texid = TextureLoad((texinfo*)&info, &uvs);
    }
    else
      texid = -1;
    for (ii=0;ii<3;ii++) {
      prim->verts[ii]=gm >= 0 ? m_verts[ii] : r_verts[ii];
      prim->uvs[ii]=uvs[ii];
    }
    prim->texid = texid;
    prim->flags = info.semi_trans | (c1_decal_on ? PRIM_FLAG_DECAL : 0);
    if (gm >= 0) { prim->flags |= PRIM_GPU(gm); }
    z_sum = r_verts[0].z+r_verts[1].z+r_verts[2].z;
    z_idx = far - ((z_sum/32)+idx_adj);
    z_idx = limit(z_idx, 0, 0x7FF);
    next = ((poly3i * P32 *)ot)[z_idx];
    prim->next = next;
    prim->type = 1;
    ((poly3i * P32 *)ot)[z_idx] = prim;
    *prims_tail+=sizeof(poly3i);
  }
}

void SwTransformSprite(
  void *ot,
  texinfo2 *info2,
  eid_t tpag,
  int size,
  uint32_t far,
  void * P32 *prims_tail,
  rect28 *regions,
  sw_transform_struct *params) {
  SwDeferFlush();   /* CellBandicoot: the models waiting go first */
  poly4i *prim, *next;
  texinfo info;
  vec verts[4], r_verts[4]; /* corners */
  fvec uvs[4];
  int32_t z_sum;
  int i, texid, z_idx, res;

  verts[0].x=-size;verts[0].y= size;verts[0].z=0;
  verts[1].x= size;verts[1].y= size;verts[1].z=0;
  verts[2].x=-size;verts[2].y=-size;verts[2].z=0;
  verts[3].x= size;verts[3].y=-size;verts[3].z=0;
  for (i=0;i<4;i++) {
#ifdef CFLAGS_EXTENSIONS
    if (ext_config.enable_hwpersp)
      res = SwRotTrans(&verts[i], &r_verts[i], &params->trans, &params->m_rot);
    else
#endif
    res = SwRotTransPers(&verts[i], &r_verts[i], &params->trans, &params->m_rot,
      &params->screen, params->screen_proj);
  }
  if (!res) { return; } /* return on fail */
  prim=(poly4i*)*prims_tail;
  info.colinfo = info2->colinfo;
  info.rgninfo = info2->rgninfo;
  info.tpage = tpag;
  texid=TextureLoad(&info, &uvs);
  for (i=0;i<4;i++) {
    prim->verts[i]=r_verts[i];
    prim->colors[i]=Rgb8ToA32(info.rgb);
    prim->uvs[i]=uvs[i];
  }
  prim->texid=texid;
  prim->flags=info.semi_trans;
  z_sum=prim->verts[0].z+prim->verts[1].z+prim->verts[2].z;
  z_idx=far-(z_sum/32);
  z_idx=limit(z_idx, 0, 0x7FF);
  next=((poly4i * P32 *)ot)[z_idx];
  prim->next=next;
  prim->type=2;
  ((poly4i * P32 *)ot)[z_idx] = prim;
  *prims_tail+=sizeof(poly4i);
}

extern mat16 ms_rot;
void SwProjectBound(bound *lbound, vec *col, vec *trans, vec *_cam_trans, bound2 *extents) {
  vec vert;
  vec2 *screen;
  vec s_vert;
  bound bound;
  int i, j, k;
  extents->p1.x = 0x7FFFFFFF; /* INT_MAX */
  extents->p1.y = 0x7FFFFFFF; /* INT_MAX */
  extents->p2.x = -0x80000000; /* INT_MIN */
  extents->p2.y = -0x80000000; /* INT_MIN */
  bound.p1.x=lbound->p1.x+trans->x+((col->x-_cam_trans->x)>>8);
  bound.p1.y=lbound->p1.y+trans->y+((col->y-_cam_trans->y)>>8);
  bound.p1.z=lbound->p1.z+trans->z+((col->z-_cam_trans->z)>>8);
  bound.p2.x=lbound->p2.x+trans->x+((col->x-_cam_trans->x)>>8);
  bound.p2.y=lbound->p2.y+trans->y+((col->y-_cam_trans->y)>>8);
  bound.p2.z=lbound->p2.z+trans->z+((col->z-_cam_trans->z)>>8);
  trans=&params.trans;
  screen=&params.screen;
  for (i=0;i<2;i++) {
    for (j=0;j<2;j++) {
      for (k=0;k<2;k++) {
        vert.x=i?bound.p1.x:bound.p2.x;
        vert.y=j?bound.p1.y:bound.p2.y;
        vert.z=k?bound.p1.z:bound.p2.z;
        SwRotTransPers(&vert, &s_vert, trans, &ms_rot, screen, params.screen_proj);
        extents->p1.x=min(extents->p1.x, s_vert.x);
        extents->p1.y=min(extents->p1.y, s_vert.y);
        extents->p2.x=max(extents->p2.x, s_vert.x);
        extents->p2.y=max(extents->p2.y, s_vert.y);
      }
    }
  }
}

/* shaders use this to identify the input vertex */
typedef struct {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    uint32_t :14;
    uint32_t flag:1;
    uint32_t world_idx:3;
    uint32_t poly_idx:12;
    uint32_t vert_idx:2;
#else
  uint32_t vert_idx:2;
  uint32_t poly_idx:12;
  uint32_t world_idx:3;
  uint32_t flag:1;
#endif
} vert_id;

typedef void (*sw_shader_t)(vert_id, vec*, rgb8*, sw_transform_struct*);

static inline wgeo_vertex *SwWorldVertex(vert_id vert_id) {
  zone_header *header;
  zone_world *world;
  wgeo_polygon *poly;
  wgeo_vertex *vert;
  int world_idx, poly_idx, vert_idx;

  world_idx=vert_id.world_idx;
  poly_idx=vert_id.poly_idx;
  vert_idx=vert_id.vert_idx;
  header=(zone_header*)cur_zone->items[0];
  world=&header->worlds[world_idx];
  poly=&world->polygons[poly_idx];
  switch (vert_idx) {
  case 0: vert_idx=poly->a_idx; break;
  case 1: vert_idx=poly->b_idx; break;
  case 2: vert_idx=poly->c_idx; break;
  }
  vert=&world->vertices[vert_idx];
  return vert;
}

/* CellBandicoot: polygons that the zone's sorted list leaves out, at the
   edges of the view. The lists were made for the PSX's 4:3 view at the
   camera path's points: at 16:9 the sides had holes, and at 60 fps (the
   camera between two points) polygons came and went at the edges. Taken
   from the zone's own worlds and from its neighbors' worlds (those already
   in memory: nothing is loaded for them), only where they show at the
   edges, always behind the list's polygons (in the slots before the list's
   farthest, by their own depth). Set by GLUpdate (c1_glue.c) from the
   Options; off: as on the PSX. */
int c1_world_fill = 0;
int c1_view_half_w = 256;            /* 256 at 4:3, 342 at 16:9 (less narrowed) */
int c1_view_half_h = 120;
/* the frame's world vertices, each once (pc/gfx/c1_vtx.c, on the SPUs or
   here): the list's worlds and the fill's (the zone's and its neighbours') */
#define WV_POOL (96*4096)
static c1_wv_t wv_pool[WV_POOL] __attribute__((aligned(128)));
#define WV_JOBS 256
static c1_vslot_t wv_jobs[WV_JOBS];
static int wv_njobs;
static const c1_wv_t *wv_zone[8];    /* params->worlds[i]'s, or 0 */
typedef struct { zone_world w; const c1_wv_t *wv; int depth; uint32_t zone, eid; } fill_nb_t;
c1_diag_t c1_diag;                   /* the fill's counts this frame (c1_diag.h) */
#define FILL_NB_MAX 96
static fill_nb_t fill_nb[FILL_NB_MAX]; /* the neighbours' worlds in memory */
/* how far from the zone the fill looks: 1 its neighbours, 2 theirs too (the
   16:9: what the wider view shows of the next areas; c1_glue.c) */
int c1_fill_depth = 1;
int c1_fill_noworldout = 0;          /* the test: every world's polygons gone through (hosttest NOWORLDOUT) */
#ifdef C1_HOSTTEST
unsigned c1_tex_miss, c1_tex_ok;
void *c1_fillprims[65536]; int c1_fillprims_n;   /* DUMP: which are the fill's */
#endif
/* Where a fill polygon goes in the ordering table. The list's polygons get
   the PSX's slots: each no nearer than the one before, so most end up 4 to
   60 slots behind their depth. fill_lmap: by true depth, the lowest slot
   the list gave a polygon of that depth; fill_fmap (FillMap): from it, for
   any depth, a slot behind all the list's polygons nearer than it. Before (patch 23) a fill polygon
   went behind all the list's: at the 16:9 sides, a polygon the list dropped
   as the camera moved went behind everything and vanished, and came back
   when the list took it again. */
static int fill_map_on, fill_tfar;
static int fill_zmin, fill_zmax;     /* the diagnostics: a world's drawn polygons' depths */
static int16_t fill_lmap[0x800], fill_fmap[0x800];

static void FillMap(int slots) {
  int t, tmin, tmax, m;

  for (tmin=0;tmin<0x800 && fill_lmap[tmin]<0;tmin++);
  for (tmax=0x7FF;tmax>=0 && fill_lmap[tmax]<0;tmax--);
  /* from the nearest down: the lowest slot the list gave a polygon of this
     depth or nearer; a fill polygon goes there, behind every list polygon
     in front of it (the list's slots lag behind their depths: by its own
     depth it covered nearer walls; patch 30) */
  m = 0x7FF;
  for (t=0x7FF;t>=0;t--) {
    if (t > tmax) { fill_fmap[t] = (int16_t)t; continue; }   /* nearer than all the list's */
    if (fill_lmap[t] >= 0 && fill_lmap[t] < m) { m = fill_lmap[t]; }
    if (t < tmin) {          /* farther than all the list's: behind them */
      fill_fmap[t] = (int16_t)(slots > 0 ? (t * slots) / 0x800 : 0);
      continue;
    }
    fill_fmap[t] = (int16_t)(m > 0 ? m - 1 : 0);   /* one slot back: drawn before them */
  }
}
static int fill_nb_n;
#define FILL_EDGE 24                 /* frame pixels: the band at the 4:3 edges */
/* the polygons inside the 4:3 view too (Select+L2, logs.txt). Patch 39 to
   48 drew them (inside the 4:3 only where the list drew nothing): two
   thirds of the fill's polygons, the 16:9's frame drops at 60 fps (patch
   48's report). Off since patch 49: the fill is the sides' again. */
int c1_fill_inband = 0;
/* patch 61: the band at the 4:3 view's edges (PSX pixels) where the list's
   marks are cleared as at the 16:9 sides (c1_play.c): the depth decides
   there between the list and the fill; 0 the fill only where the list drew
   nothing, as before (c1_glue.c: the default fill mode's) */
int c1_fill_band = FILL_EDGE;
/* patch 61: 4:3's own rules (c1_glue.c): no sky of the fill's, and the
   list's sky polygons the PSX culls (a corner far off the screen) not drawn:
   in 4:3 at 60 fps they were blue blocks at the top corners where the PSX
   has none (lid 12's bonus) */
int c1_fill_43 = 0;
extern int c1_fill_noband;           /* the test (fill mode 5): everything, no 4:3 band */
/* patch 60 (16:9's default): inside the 4:3 view too, the opaque polygons
   only (c1_glue.c sets it with c1_fill_noband): the PSX's lists leave out
   at the 4:3 edges trees nearer than the wall they draw (the bonus rounds,
   the side-on levels: blocks of wall through the trunks); the see-through
   ones it leaves out on purpose (leaves before the camera) stay out */
int c1_fill_inopq = 0;
int c1_fill_testff = 0;              /* the test (fill mode 5): every list mark cleared (c1_play.c) */
static int fill_in43;                /* FillDrops: the polygon's three corners inside the 4:3 view */
static int fill_maxsx;               /* FillDrops: its corners' farthest from the middle (PSX x) */
/* inside the 4:3 view only the outer parts (a corner past this, PSX x of
   256 at the 4:3 edge): there the list's edge leaves trees out; in the
   middle all the list's hidden geometry for nothing (lid 11: 1100 -> 4600
   polygons a frame, patch 48's frame drops) */
#define FILL_INOPQ_X 128
/* inside the 4:3 view (patch 50): the zone's polygons in the game's lists of
   the camera's path points around this one (c1_fill_inmargin each way,
   MarginBuild): what the 60 fps camera, between two points, and the edges
   of the view show that this point's list leaves out (patch 49's report:
   glitches at the sides, black blocks in the distance). Not the whole zone
   (patches 39-48: two thirds of the fill's work). */
int c1_fill_inmargin = 4;
static int fill_inok = 0;            /* the polygon is one of them (FillDrops, SwWorldPoly) */
int c1_relax_cull = 1;               /* the GPU draws what the PSX culls near the camera (Select+Circle) */
/* every world of every zone in memory that can be reached from this one,
   all their polygons, depth-tested (no lists' margin, no walls or fog
   rules): patch 38's test showed no holes this way; patch 39 makes it the
   fill (inside the 4:3 the stencil still keeps it to where the list drew
   nothing) */
int c1_fill_all = 1;
int c1_fill_front = 1;               /* walls in front of Crash left out (Select+Square: shown, cyan) */
static int32_t fill_crash_z;         /* Crash's depth this frame (0: none) */
extern int C1_CrashTrans(vec *out);  /* c1_glue.c: the player's position, 0 when none */
/* a vertex in the camera's space, in 64 bits (as SwRotTrans, unclamped) */
/* patch 59 (the "tearing" at the 16:9 sides of the side-on levels, patch
   58's video): the fill's polygons facing away were told by the cross
   product of their corners in whole screen pixels; small ones (a tree's
   bark at the sides, a few pixels) turned back and forth frame by frame
   with the rounding, and dropped: holes coming and going, the sky through
   them (hosttest POLYLOG: every hole at the sides of lid 05, and most
   inside). Within the rounding's reach (a pixel along each edge) the
   facing is the view space's own, exact (SwViewVert). */
static inline int32_t C1_BackTol(int32_t ax, int32_t ay, int32_t bx, int32_t by) {
#ifdef C1_HOSTTEST
  { static int nb = -1; if (nb < 0) nb = getenv("NOBACKFIX") != 0; if (nb) return 0; }
#endif
  return abs(ax) + abs(ay) + abs(bx) + abs(by) + 1;
}
static void SwViewVert(vec *u, vec *t, mat16 *m, double out[3]) {
  int r;
  for (r=0;r<3;r++)
    out[r] = (double)(((int64_t)(r==0?t->x:r==1?t->y:t->z)*4096
      + (int64_t)m->m[r][0]*u->x + (int64_t)m->m[r][1]*u->y + (int64_t)m->m[r][2]*u->z) >> 12);
}
#define FILL_MAX_DRAWN (c1_fill_all ? 24000 : 8000)
static uint16_t fill_mark[8][4096];
static uint16_t fill_gen = 0;
static sw_transform_struct fill_params;

/* an entry already in memory, or 0 (nothing is loaded) */
static entry *SwResident(void *ref_p) {
  entry_ref *ref = (entry_ref*)ref_p;
  nsd_pte *pte;

  pte = ref->is_eid ? NSProbe(ref->eid) : ref->pte;
  if (!pte || ISERRORCODE(pte) || (pte->pgid & 1)) { return 0; }
  return pte->entry;
}

/* one polygon of params->worlds[world_idx] into the ordering table.
   extra == 0: a polygon of the list, in the PSX's way (each one in front
   of the ones before). extra == 1: a fill polygon: only if it shows at the
   edges and its texture is there, in slot 0..slots-1 by its depth.
   gm: the world's GPU transform (SwGpuXform), or -1: the PSX's way.
   wv: the world's vertices worked out (SwWorldJobs), or 0.
   returns 1 if it went into the table. */
static void SwFogShader(vert_id, vec*, rgb8*, sw_transform_struct*);
static void SwDarkShader(vert_id, vec*, rgb8*, sw_transform_struct*);
static int SwWorldPoly(sw_transform_struct *params, int world_idx, int poly_idx,
  void *ot, int32_t far, int anim_counter, void * P32 *prims_tail,
  sw_shader_t pre_shader, sw_shader_t post_shader, int *min_z_idx,
  int extra, int slots, int gm, const c1_wv_t *wv) {
  int z_true;
  zone_world *world;
  vert_id vert_id;
  wgeo_polygon *poly;
  wgeo_vertex *verts, *vert, *poly_verts[3];
  wgeo_texinfo *texinfos, *wgeo_info;
  texinfo info;
  eid_t *tpags, tpag;
  vec u_verts[3], r_verts[3];
  rgb8 colors[3];
  /* only first 3 are used; kept from one polygon to the next, as in the
     loop this came from (an untextured polygon keeps the last uvs) */
  static fvec uvs[4];
  poly3i *prim, *next;
  int32_t z_sum, xmin, xmax, ymin, ymax;
  int texid, z_idx, ii, res, info_idx;
  /* the GPU renderer with the fill on: a polygon the PSX culls for a corner
     past its +-1024 screen or behind the camera is drawn (the RSX clips it):
     the ground near the camera at the 16:9 sides (patch 34's videos 26, 27:
     holes behind Crash, 1500 to 3500 polygons a frame) */
  int relax = gm >= 0 && c1_relax_cull && (extra || fill_map_on)
    && !(c1_fill_43 && params->worlds[world_idx].header->is_backdrop);
  int special = 0, behind = 0, front = 0;

  world = &params->worlds[world_idx];
  verts = world->vertices;
#ifdef C1_HOSTTEST
  { static int pl = -1; if (pl < 0) pl = getenv("POLYLOG") != 0;
    if (pl) { extern int c1_host_upd; printf("PE %d %x %d %d\n", c1_host_upd, (unsigned)(uintptr_t)verts, poly_idx, extra); } }
#endif
  texinfos = world->texinfos;
  tpags = world->header->tpags;
  poly = &world->polygons[poly_idx];
  poly_verts[0] = &verts[poly->a_idx];
  poly_verts[1] = &verts[poly->b_idx];
  poly_verts[2] = &verts[poly->c_idx];
  res = 0;
  for (ii=0;ii<3;ii++) {
    vert = poly_verts[ii];
    u_verts[ii].x = (int16_t)(vert->x*8);
    u_verts[ii].y = (int16_t)(vert->y*8);
    u_verts[ii].z = (int16_t)((vert->z8+(vert->z2<<8)+(vert->z3<<10))*8);
    colors[ii].r = vert->r;
    colors[ii].g = vert->g;
    colors[ii].b = vert->b;
    if (pre_shader) {
      vert_id.world_idx = world_idx;
      vert_id.poly_idx = poly_idx;
      vert_id.vert_idx = ii;
      pre_shader(vert_id, &u_verts[ii], &colors[ii], params);
    }
    if (gm >= 0 && GPUCHECK) { SwGpuCheckVert(gm, &u_verts[ii], &world->trans, &params->m_rot, params); }
    if (wv) {
      const c1_wv_t *w = &wv[poly_verts[ii] - verts];
      res = !(w->flags & C1V_BAD);
      if (!res && relax && (w->flags & (C1V_WIDE|C1V_BEHIND))) {
        res = 1;
        special |= w->flags;
        behind += (w->flags & C1V_BEHIND) != 0;
      }
      r_verts[ii].x = w->sx; r_verts[ii].y = w->sy; r_verts[ii].z = w->z;
    }
    else
#ifdef CFLAGS_EXTENSIONS
    if (ext_config.enable_hwpersp) {
      SwRotTrans(&u_verts[ii], &r_verts[ii], &world->trans, &params->m_rot);
      res = 1;
    }
    else
#endif
    res = SwRotTransPersF(&u_verts[ii], &r_verts[ii], &world->trans, &params->m_rot,
      &params->screen, params->screen_proj);
    if (!res) { break; }
    if (post_shader) {
      vert_id.world_idx = world_idx;
      vert_id.poly_idx = poly_idx;
      vert_id.vert_idx = ii;
      post_shader(vert_id, &r_verts[ii], &colors[ii], params);
    }
  }
  if (!res) { if (!extra) { c1_diag.list_cull++; } return 0; }
  if (behind == 3) { c1_diag.drop_cull++; return 0; }    /* all behind the camera */
  if (special) { c1_diag.relaxed[extra & 3]++; }
  if (extra) {
    xmin = xmax = r_verts[0].x; ymin = ymax = r_verts[0].y;
    for (ii=1;ii<3;ii++) {
      xmin = min(xmin, r_verts[ii].x); xmax = max(xmax, r_verts[ii].x);
      ymin = min(ymin, r_verts[ii].y); ymax = max(ymax, r_verts[ii].y);
    }
    if (!behind && (xmax < -c1_view_half_w || xmin > c1_view_half_w || ymax < -c1_view_half_h || ymin > c1_view_half_h))
      { c1_diag.drop_view++; return 0; }
    /* inside the 4:3 view: kept since patch 33, shown only where the list
       drew nothing opaque (the RSX's stencil, ps3_rsx.c): the holes */
    if (!behind && !c1_fill_inband && !c1_fill_noband && !fill_inok && xmin > -256+FILL_EDGE && xmax < 256-FILL_EDGE
      && ymin > -120+FILL_EDGE && ymax < 120-FILL_EDGE)
      { c1_diag.drop_view++; return 0; }
    /* facing away (or edge-on): the PSX's lists hold the polygons that face
       the camera (99.5% of theirs wind this way, hosttest); the rest of a
       world, drawn among the list's by depth (FillMap), are the backs and
       insides of its walls and leaves: big wrong polygons in front of the
       camera, dark leaves */
    int64_t cr = 0, tol = 0;
    if (!special) {
      cr = (int64_t)(r_verts[1].x-r_verts[0].x)*(r_verts[2].y-r_verts[0].y)
         - (int64_t)(r_verts[1].y-r_verts[0].y)*(r_verts[2].x-r_verts[0].x);
      tol = C1_BackTol(r_verts[1].x-r_verts[0].x, r_verts[1].y-r_verts[0].y,
                       r_verts[2].x-r_verts[0].x, r_verts[2].y-r_verts[0].y);
      if (cr < -tol) { c1_diag.drop_back++; return 0; }
    }
    if (special || cr <= tol) {   /* off the screen, or within the rounding's reach */
      /* a corner off the screen or behind the camera: the facing in the
         view's space (the screen's cross product is this determinant over
         the three depths, all positive when on the screen) */
      double v[3][3], det;
      SwViewVert(&u_verts[0], &world->trans, &params->m_rot, v[0]);
      SwViewVert(&u_verts[1], &world->trans, &params->m_rot, v[1]);
      SwViewVert(&u_verts[2], &world->trans, &params->m_rot, v[2]);
      det = v[0][0]*(v[1][1]*v[2][2]-v[1][2]*v[2][1])
          - v[0][1]*(v[1][0]*v[2][2]-v[1][2]*v[2][0])
          + v[0][2]*(v[1][0]*v[2][1]-v[1][1]*v[2][0]);
      if (det <= 0) { c1_diag.drop_back++; return 0; }
    }
    /* in front of Crash, near the camera, a wall (not the ground): what
       the PSX's list leaves out on purpose so the camera sees Crash; at
       the 16:9 sides it showed as big slabs (patch 34's video 26, green) */
    if (fill_crash_z > 0 && !c1_fill_all) {
      int32_t zm = max(max(r_verts[0].z, r_verts[1].z), r_verts[2].z);
      if (zm < fill_crash_z - (fill_crash_z >> 2)) {
        int64_t ax = u_verts[1].x-u_verts[0].x, ay = u_verts[1].y-u_verts[0].y, az = u_verts[1].z-u_verts[0].z;
        int64_t bx = u_verts[2].x-u_verts[0].x, by = u_verts[2].y-u_verts[0].y, bz = u_verts[2].z-u_verts[0].z;
        double nx = (double)(ay*bz-az*by), ny = (double)(az*bx-ax*bz), nz = (double)(ax*by-ay*bx);
        if (4.0*ny*ny < nx*nx+ny*ny+nz*nz) {          /* steeper than 60 degrees */
          c1_diag.drop_front++;
          if (c1_fill_front) { return 0; }
          front = 1;
        }
      }
    }
  }
  info_idx = poly->tinf_idx;
  tpag = tpags[poly->tpag_idx];
  wgeo_info = (wgeo_texinfo*)(&((uint32_t*)texinfos)[info_idx]);
  info.colinfo = wgeo_info->colinfo; /* convert to generic texinfo */
  if (info.type == 1) {
     NSSwap32(&wgeo_info->rgninfos[0], 1);
     if (poly->anim_mask) {
       info_idx = anim_counter >> poly->anim_period;
       info_idx = (poly->anim_phase+info_idx) & ((poly->anim_mask<<1)|1);
       NSSwap32(&wgeo_info->rgninfos[info_idx], 1);
       info.rgninfo = wgeo_info->rgninfos[info_idx];
     }
     else
       info.rgninfo = wgeo_info->rgninfo;
     info.tpage = tpag;
     texid = TextureLoad(&info, &uvs);
#ifdef C1_HOSTTEST
     { extern unsigned c1_tex_miss, c1_tex_ok; if (extra) { if (texid <= 0) c1_tex_miss++; else c1_tex_ok++; } }
#endif
     if (extra && texid <= 0) { c1_diag.drop_tex++; return 0; } /* its texture page is not in */
  }
  else { texid = -1; }
  if (extra && c1_fill_inopq && fill_in43 && info.semi_trans != 3) { c1_diag.drop_view++; return 0; }
  prim = (poly3i*)*prims_tail;
  for (ii=0;ii<3;ii++) {
    prim->verts[ii] = gm >= 0 ? u_verts[ii] : r_verts[ii];
    prim->colors[ii] = Rgb8ToA32(colors[ii]);
    prim->uvs[ii] = uvs[ii];
  }
  prim->texid = texid;
  prim->flags = info.semi_trans;
  if (gm >= 0) { prim->flags |= PRIM_GPU(gm); }
  /* the 16:9 depth test (c1_play.c): the fill's polygons apart, the sky
     writes no depth */
  if (extra) { prim->flags |= PRIM_FLAG_FILL; }
  if ((extra || fill_map_on) && world->header->is_backdrop) { prim->flags |= PRIM_FLAG_SKY; }
  /* the diagnostics (c1_diag.h): where it comes from, a corner near the
     camera; c1_play.c tints by them (Select+L1, logs.txt) */
  prim->flags |= PRIM_FLAG_WORLD | ((extra & 3) << PRIM_FLAG_ORG_SHIFT);
  if (front) { prim->flags |= PRIM_FLAG_FRONT; }
  if (r_verts[0].z < C1_DIAG_NEAR || r_verts[1].z < C1_DIAG_NEAR || r_verts[2].z < C1_DIAG_NEAR) {
    prim->flags |= PRIM_FLAG_NEAR;
    c1_diag.nears[extra & 3]++;
  }
  c1_diag.drawn[extra & 3]++;
#ifdef CFLAGS_EXTENSIONS
  if (ext_config.enable_hwpersp && world->header->is_backdrop) {
    prim->flags |= PRIM_FLAG_BACKDROP;
    z_sum = 0x10000;
  }
  else
#endif
  /* the view's depth (not the prim's: the GPU's are the world's own) */
  z_sum = r_verts[0].z+r_verts[1].z+r_verts[2].z;
  z_idx = far - (z_sum/32);
  z_idx = limit(z_idx, 0, 0x7FF);
  z_true = z_idx;
  if (extra) {
    /* among the list's polygons of its depth (FillMap); the backdrop (the
       sky around the camera: its depth is its own, near) behind them all,
       as the list draws its own backdrop first */
    if (world->header->is_backdrop)
      z_idx = slots > 0 ? (z_idx * slots) / 0x800 : 0;
    else {
      /* fogged solid (all its corners past the fog's end: patch 30's video
         23, it covered the sky): left out. Not by the list's farthest
         polygon any more (patch 31): it cut the far ground at the sides
         (holes behind Crash, patch 32's video 24) */
      if (!c1_fill_all && (post_shader == SwFogShader || post_shader == SwDarkShader)) {
        int32_t fend = (int32_t)(world->tag & 0xFFFF)
                     + (0x1000 >> (((world->tag >> 16) & 0xFFFF) & 31));
        if (r_verts[0].z >= fend && r_verts[1].z >= fend && r_verts[2].z >= fend) { c1_diag.drop_fog++; return 0; }
      }
      z_idx = fill_fmap[z_idx];
    }
  }
#ifdef CFLAGS_EXTENSIONS
  else if (ext_config.enable_hwpersp) {}
#endif
  else if (z_idx < *min_z_idx)
    *min_z_idx = z_idx;
  else
    z_idx = *min_z_idx;
  if (fill_map_on) {
    if (fill_lmap[z_true] < 0 || z_idx < fill_lmap[z_true]) { fill_lmap[z_true] = (int16_t)z_idx; }
    if (!world->header->is_backdrop && z_true < fill_tfar) { fill_tfar = z_true; }
  }
#ifdef C1_HOSTTEST
  if (c1_fillprims_n < 65536) { c1_fillprims[c1_fillprims_n++] = (char*)prim + (extra ? 1 : 0); }
  { static int pl = -1; if (pl < 0) pl = getenv("POLYLOG") != 0;
    if (pl) { extern uint32_t frames_elapsed; extern int c1_host_upd;
      printf("PY %d %x %d %d %d %d %d\n", c1_host_upd, (unsigned)(uintptr_t)world->vertices, poly_idx, extra != 0,
        wv ? wv[poly->a_idx].sx : 0, wv ? wv[poly->b_idx].sx : 0, wv ? wv[poly->c_idx].sx : 0); } }
#endif
  if (extra) {
    int zz = (r_verts[0].z + r_verts[1].z + r_verts[2].z) / 3;
    if (zz < fill_zmin) { fill_zmin = zz; }
    if (zz > fill_zmax) { fill_zmax = zz; }
  }
  next = ((poly3i * P32 *)ot)[z_idx];
  prim->next = next;
  prim->type = 1;
  ((poly3i * P32 *)ot)[z_idx] = prim;
  *prims_tail += sizeof(poly3i);
  return 1;
}

static void MarginBuild(poly_id_list *cur);
static void SwFillWorlds(poly_id_list*, void*, int32_t, int, void * P32 *,
  sw_transform_struct*, sw_shader_t, sw_shader_t, int, int*);
static void SwDark2Shader(vert_id, vec*, rgb8*, sw_transform_struct*);

/* the GPU transforms of a frame's worlds, made when first used */
static int SwWorldXform(int *wm, sw_transform_struct *params, int world_idx, sw_shader_t post_shader) {
  if (wm[world_idx] == -2)
    wm[world_idx] = c1_gpu && post_shader != SwDark2Shader
      ? SwGpuXformWorld(&params->m_rot, &params->worlds[world_idx], params) : -1;
  return wm[world_idx];
}

/* one world's vertices: jobs of up to 512 (the SPUs share a big world; the
   PPU takes the ones they have not started: SwWorldJobs), into the pool; 0
   when it has no room */
#define WV_CHUNK 512

static const c1_wv_t *SwWorldVerts(zone_world *world, sw_transform_struct *params, int *used) {
  c1_wv_t *out;
  c1_vjob_t *j;
  c1_vslot_t local;
  int n, k, c, i;

  n = (int)world->header->vert_count;
  if (n <= 0 || n > 4096 || *used + ((n+15)&~15) > WV_POOL) { return 0; }
  out = &wv_pool[*used];
  *used += (n+15)&~15;
  for (k=0;k<n;k+=WV_CHUNK) {
    c1_vslot_t *s = wv_njobs < WV_JOBS ? &wv_jobs[wv_njobs++] : &local;
    c = n-k < WV_CHUNK ? n-k : WV_CHUNK;
    j = &s->j;
    memset(j, 0, sizeof(*j));
    j->kind = C1V_WORLD;
    j->n = c;
    j->ea_in = (uint32_t)(uintptr_t)&world->vertices[k];
    j->ea_out = (uint32_t)(uintptr_t)&out[k];
    j->t[0] = world->trans.x; j->t[1] = world->trans.y; j->t[2] = world->trans.z;
    for (i=0;i<9;i++) { j->m[i] = params->m_rot.m[i/3][i%3]; }
    j->ox = params->screen.x; j->oy = params->screen.y;
    j->proj = params->screen_proj;
    j->hw = c1_view_half_w; j->hh = c1_view_half_h;
    if (s == &local || !PS3_Spu_Prepare(s)) {   /* the SPUs take them at the Kick (SwWorldJobs) */
      C1V_Run(j, &world->vertices[k], 0, &out[k]);
      if (s != &local) { s->j.kind = 0; }   /* done here */
      c1_wjobs_ppu++;
    }
    else c1_wjobs_spu++;
  }
  return out;
}

/* The box around a world's vertices, in its own coordinates as the SPUs'
   job reads them (c1_vtx.c's run_world): worked out once per world. */
#define WB_MAX 512
static struct { const wgeo_header *wh; int32_t lo[3], hi[3]; } wb[WB_MAX];
static void WorldBox(zone_world *w, int32_t lo[3], int32_t hi[3]) {
  const wgeo_header *wh = w->header;
  unsigned h = (unsigned)(((uintptr_t)wh >> 4) * 2654435761u) % WB_MAX, i;
  int32_t p[3];
  int k, c;
  for (i=0;i<WB_MAX;i++,h=(h+1)%WB_MAX) {
    if (wb[h].wh == wh) {
      for (c=0;c<3;c++) { lo[c] = wb[h].lo[c]; hi[c] = wb[h].hi[c]; }
      return;
    }
    if (!wb[h].wh) { break; }
  }
  for (c=0;c<3;c++) { lo[c] = 0x7FFFFFFF; hi[c] = -0x7FFFFFFF; }
  for (k=0;k<(int)wh->vert_count;k++) {
    wgeo_vertex *v = &w->vertices[k];
    p[0] = (int16_t)(v->x*8);
    p[1] = (int16_t)(v->y*8);
    p[2] = (int16_t)((v->z8+(v->z2<<8)+(v->z3<<10))*8);
    for (c=0;c<3;c++) { if (p[c] < lo[c]) { lo[c] = p[c]; } if (p[c] > hi[c]) { hi[c] = p[c]; } }
  }
  if (i == WB_MAX || wb[h].wh) {                     /* full: start over */
    memset(wb, 0, sizeof(wb));
    h = (unsigned)(((uintptr_t)wh >> 4) * 2654435761u) % WB_MAX;
  }
  wb[h].wh = wh;
  for (c=0;c<3;c++) { wb[h].lo[c] = lo[c]; wb[h].hi[c] = hi[c]; }
}

/* 1: a neighbour's world of which the fill can draw nothing, so neither
   its vertices (the SPU jobs) nor its polygons are worth the work: every
   corner of its box past the PSX's far plane (then every vertex is, and
   FillDrops drops each polygon as culled), or every corner in front of the
   camera and off the same side of the view (then every vertex is past it
   or off that side: dropped as off view). The view's sides as c1_vtx.c's
   outcodes, 2 pixels wider. Patch 46's log: 20000 culled polygons a frame
   and 50 of the 70 vertex jobs on the PPU, from the far worlds. */
static int WorldOut(zone_world *w, sw_transform_struct *params) {
  int32_t lo[3], hi[3];
  int64_t rx, ry, rz, proj = params->screen_proj;
  int64_t ox = params->screen.x, oy = params->screen.y;
  int64_t hw = c1_view_half_w + 2, hh = c1_view_half_h + 2;
  int far = 1, near = 0, l = 1, r = 1, t = 1, b = 1, in = !c1_fill_inband && !c1_fill_noband, i;
  int64_t iw = 256 - FILL_EDGE - 2, ih = 120 - FILL_EDGE - 2;
  const int16_t *m = &params->m_rot.m[0][0];
  if (!w->header->vert_count || w->header->vert_count > 4096) { return 0; }
  WorldBox(w, lo, hi);
  for (i=0;i<8;i++) {
    int32_t x = i & 1 ? hi[0] : lo[0], y = i & 2 ? hi[1] : lo[1], z = i & 4 ? hi[2] : lo[2];
    rx = ((int64_t)w->trans.x*4096+(int64_t)m[0]*x+(int64_t)m[1]*y+(int64_t)m[2]*z)>>12;
    ry = ((int64_t)w->trans.y*4096+(int64_t)m[3]*x+(int64_t)m[4]*y+(int64_t)m[5]*z)>>12;
    rz = ((int64_t)w->trans.z*4096+(int64_t)m[6]*x+(int64_t)m[7]*y+(int64_t)m[8]*z)>>12;
    if (rz <= 0xFFFF) { far = 0; }
    if (rz < C1V_NEAR_W) { near = 1; }
    if (!(rx*proj + (ox+hw)*rz < 0)) { l = 0; }
    if (!(rx*proj + (ox-hw)*rz > 0)) { r = 0; }
    if (!(ry*proj + (oy+hh)*rz < 0)) { t = 0; }
    if (!(ry*proj + (oy-hh)*rz > 0)) { b = 0; }
    /* inside the 4:3 view, its band left out (c1_fill_inband off) */
    if (!(rx*proj + (ox+iw)*rz > 0 && rx*proj + (ox-iw)*rz < 0
       && ry*proj + (oy+ih)*rz > 0 && ry*proj + (oy-ih)*rz < 0)) { in = 0; }
  }
  return far || (!near && (l || r || t || b || in));
}

/* All the frame's world vertices before any polygon (the list's worlds, and
   for the fill the neighbours' in memory): each once, on the SPUs when
   there are, then the polygons read them. None with a pre-shader (the
   water's ripple moves them per polygon): the PSX's way. */
static void SwWorldJobs(sw_transform_struct *params, sw_shader_t pre_shader, int fill) {
  zone_header *zh, *nzh;
  wgeo_header *wh, *seen[128];
  entry *nzone, *wgeo;
  zone_world *nw;
  vec trans;
  uint32_t tag;
  int i, j, k, n_seen, used, nw_count;

  wv_njobs = 0; fill_nb_n = 0; used = 0;
  for (i=0;i<8;i++) { wv_zone[i] = 0; }
  zh = cur_zone ? (zone_header*)cur_zone->items[0] : 0;
  nw_count = zh ? (int)zh->world_count : 8;
  n_seen = 0;
  tag = 0;
  for (i=0;i<nw_count && i<8;i++) {
    wh = params->worlds[i].header;
    if (!wh) { continue; }
    if (n_seen < 128) { seen[n_seen++] = wh; }
    if (!wh->is_backdrop) { tag = params->worlds[i].tag; }
    wv_zone[i] = pre_shader ? 0 : SwWorldVerts(&params->worlds[i], params, &used);
  }
  if (fill && zh) {
    /* the zones around (breadth first, up to c1_fill_depth steps), their
       worlds that are in memory and not this zone's: the geometry of the
       next areas, seen past the 4:3. Nothing is loaded for it. */
    entry *zq[64];
    int zd[64], qn = 0, qi, d;
    zq[qn] = cur_zone; zd[qn++] = 0;
    c1_diag.zones_out = 0;
    for (qi=0;qi<qn;qi++) {
      nzh = (zone_header*)zq[qi]->items[0];
      d = zd[qi];
      if (qi > 0) {
        for (j=0;j<(int)nzh->world_count && j<8;j++) {
          wgeo = SwResident(&nzh->worlds[j]);
          if (!wgeo) { continue; }
          wh = (wgeo_header*)wgeo->items[0];
          for (i=0;i<n_seen && seen[i]!=wh;i++);
          if (i < n_seen) { continue; }  /* drawn already */
          if (n_seen < 128) { seen[n_seen++] = wh; }
          /* as GfxLoadWorlds places the zone's own worlds */
          if (wh->is_backdrop) { continue; }
          if (fill_nb_n >= FILL_NB_MAX) { continue; }
          nw = &fill_nb[fill_nb_n].w;
          memset(nw, 0, sizeof(*nw));
          trans.x = wh->trans_x - (params->trans.x >> 8);
          trans.y = wh->trans_y - (params->trans.y >> 8);
          trans.z = wh->trans_z - (params->trans.z >> 8);
          /* in 64 bits: the neighbours' neighbours can be far enough for
             32 bits to wrap (polygons thrown across the sky) */
          {
            int64_t tx, ty, tz;
            tx = ((int64_t)params->m_rot.m[0][0]*trans.x+(int64_t)params->m_rot.m[0][1]*trans.y+(int64_t)params->m_rot.m[0][2]*trans.z)>>12;
            ty = ((int64_t)params->m_rot.m[1][0]*trans.x+(int64_t)params->m_rot.m[1][1]*trans.y+(int64_t)params->m_rot.m[1][2]*trans.z)>>12;
            tz = ((int64_t)params->m_rot.m[2][0]*trans.x+(int64_t)params->m_rot.m[2][1]*trans.y+(int64_t)params->m_rot.m[2][2]*trans.z)>>12;
            if (tx < -0x7FFFFF || tx > 0x7FFFFF || ty < -0x7FFFFF || ty > 0x7FFFFF || tz < -0x7FFFFF || tz > 0x7FFFFF)
              { continue; }          /* far beyond anything shown */
            nw->trans.x = (int32_t)tx; nw->trans.y = (int32_t)ty; nw->trans.z = (int32_t)tz;
          }
          nw->header = wh;
          nw->polygons = (wgeo_polygon*)wgeo->items[1];
          nw->vertices = (wgeo_vertex*)wgeo->items[2];
          nw->texinfos = wh->texinfos;
          if (!c1_fill_noworldout && WorldOut(nw, params)) { c1_diag.worlds_out++; continue; }
          nw->tag = tag;
          fill_nb[fill_nb_n].depth = d;
          fill_nb[fill_nb_n].zone = zq[qi]->eid;
          fill_nb[fill_nb_n].eid = wgeo->eid;
          fill_nb[fill_nb_n].wv = pre_shader ? 0 : SwWorldVerts(nw, params, &used);
          fill_nb_n++;
        }
      }
      if (d >= c1_fill_depth) { continue; }
      for (k=0;k<(int)nzh->neighbor_count && k<8;k++) {
        nzone = SwResident(&nzh->neighbors[k]);
        if (!nzone) { c1_diag.zones_out++; continue; }   /* not in memory */
        for (i=0;i<qn && zq[i]!=nzone;i++);
        if (i < qn || qn >= 64) { continue; }
        zq[qn] = nzone; zd[qn++] = d+1;
      }
    }
    c1_diag.zones_in = qn - 1;
  }
  PS3_Spu_Kick(wv_jobs, wv_njobs);
  /* the PPU helps: from the last job back, the ones no SPU has started yet
     (PS3_Spu_TrySteal); then it waits for the SPUs' */
  for (i=wv_njobs-1;i>=0;i--) {
    c1_vjob_t *jj = &wv_jobs[i].j;
    if (!jj->kind || !PS3_Spu_TrySteal(&wv_jobs[i])) { continue; }
    C1V_Run(jj, (const void*)(uintptr_t)jj->ea_in, 0, (void*)(uintptr_t)jj->ea_out);
    jj->kind = 0;
    c1_wjobs_ppu++; c1_wjobs_spu--;
  }
  {
    unsigned long long tw = C1_TimeUs();
    for (i=0;i<wv_njobs;i++)
      if (wv_jobs[i].j.kind) { PS3_Spu_Wait(&wv_jobs[i]); }
    c1_wwait_us += C1_TimeUs() - tw;
  }
#ifdef C1_HOSTTEST
  if (fill && zh && getenv("FILLSTAT")) { /* the neighbours (1) and theirs (2): zones, worlds in memory or not */
    int z1 = 0, z1r = 0, w1 = 0, w1r = 0, z2 = 0, z2r = 0, w2 = 0, w2r = 0, kk, jj, ww;
    entry *n1, *n2; zone_header *h1, *h2;
    for (kk=0;kk<(int)zh->neighbor_count && kk<8;kk++) {
      z1++; n1 = SwResident(&zh->neighbors[kk]); if (!n1) { continue; } z1r++;
      h1 = (zone_header*)n1->items[0];
      for (ww=0;ww<(int)h1->world_count && ww<8;ww++) { w1++; w1r += SwResident(&h1->worlds[ww]) != 0; }
      for (jj=0;jj<(int)h1->neighbor_count && jj<8;jj++) {
        z2++; n2 = SwResident(&h1->neighbors[jj]); if (!n2) { continue; } z2r++;
        h2 = (zone_header*)n2->items[0];
        for (ww=0;ww<(int)h2->world_count && ww<8;ww++) { w2++; w2r += SwResident(&h2->worlds[ww]) != 0; }
      }
    }
    printf("FS zones1 %d/%d worlds1 %d/%d zones2 %d/%d worlds2 %d/%d fillnb %d\n", z1r, z1, w1r, w1, z2r, z2, w2r, w2, fill_nb_n);
  }
#endif
}

static void SwTransformAndShadeWorlds(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t far,
  int anim_counter,
  void * P32 *prims_tail,
  sw_transform_struct *params,
  sw_shader_t pre_shader,
  sw_shader_t post_shader) {
  poly_id *poly_ids;
  unsigned long long t0;
  int min_z_idx, i, fill;
  int wm[8];

  SwDeferFlush();
  t0 = C1_TimeUs();
  fill = c1_world_fill && cur_zone;
#ifdef CFLAGS_EXTENSIONS
  if (ext_config.enable_hwpersp) { fill = 0; }
#endif
  {
    zone_header *dzh = cur_zone ? (zone_header*)cur_zone->items[0] : 0;
    memset(&c1_diag, 0, offsetof(c1_diag_t, nb));
    c1_diag.on = fill;
    c1_diag.zone = cur_zone ? cur_zone->eid : 0;
    c1_diag.list = poly_id_list->len;
    if (dzh) {
      c1_diag.zone_worlds = (int)dzh->world_count;
      c1_diag.zone_nbs = (int)dzh->neighbor_count;
      for (i=0;i<(int)dzh->neighbor_count && i<8;i++) {
        entry *nz = SwResident(&dzh->neighbors[i]);
        c1_diag.nbz[i] = nz ? nz->eid : 0;
        c1_diag.zone_nbs_in += nz != 0;
      }
    }
  }
  fill_crash_z = 0;
  {
    vec ct;
    if (fill && C1_CrashTrans(&ct)) {
      int64_t dx = (ct.x - params->trans.x) >> 8, dy = (ct.y - params->trans.y) >> 8, dz = (ct.z - params->trans.z) >> 8;
      int64_t z = ((int64_t)params->m_rot.m[2][0]*dx + (int64_t)params->m_rot.m[2][1]*dy
                 + (int64_t)params->m_rot.m[2][2]*dz) >> 12;
      fill_crash_z = z > 0 && z < 0xFFFF ? (int32_t)z : 0;
    }
    c1_diag.crash_z = fill_crash_z;
  }
  SwWorldJobs(params, pre_shader, fill);
  poly_ids = poly_id_list->ids;
  min_z_idx = 0x7FF;
  for (i=0;i<8;i++) { wm[i] = -2; }
#ifdef C1_HOSTTEST
  { extern int c1_fillprims_n; c1_fillprims_n = 0; }
#endif
  fill_map_on = fill;
  if (fill) { memset(fill_lmap, 0xFF, sizeof(fill_lmap)); }
  fill_tfar = 0x800;
  for (i=poly_id_list->len-1;i>=0;i--)
    SwWorldPoly(params, poly_ids[i].world_idx, poly_ids[i].poly_idx, ot, far,
      anim_counter, prims_tail, pre_shader, post_shader, &min_z_idx, 0, 0,
      SwWorldXform(wm, params, poly_ids[i].world_idx, post_shader),
      wv_zone[poly_ids[i].world_idx]);
  c1_list_us += C1_TimeUs() - t0;
  fill_map_on = 0;
  if (!fill) { return; }
  t0 = C1_TimeUs();
  FillMap(min_z_idx);
  MarginBuild(poly_id_list);
  SwFillWorlds(poly_id_list, ot, far, anim_counter, prims_tail, params,
    pre_shader, post_shader, min_z_idx, wm);
  c1_fill_us += C1_TimeUs() - t0;
#ifdef C1_HOSTTEST
  if (getenv("FILLDIAG")) {  /* the fill's counts, to compare two builds */
    extern uint32_t frames_elapsed; extern int c1_fillprims_n;
    printf("FD f %u drawn %d %d %d view %d back %d cull %d tex %d front %d prims %d zones %d nb %d out %d\n", frames_elapsed,
      c1_diag.drawn[1], c1_diag.drawn[2], c1_diag.drawn[3], c1_diag.drop_view, c1_diag.drop_back,
      c1_diag.drop_cull, c1_diag.drop_tex, c1_diag.drop_front, c1_fillprims_n, c1_diag.zones_in, c1_diag.nb_n, c1_diag.worlds_out);
  }
#endif
}

/* 1: SwWorldPoly would drop it as a fill polygon (off the view, inside the
   4:3, a vertex the PSX culls): a few bit operations, not the whole
   SwWorldPoly (most of the fill's polygons are dropped) */
#ifdef C1_HOSTTEST
static int fd_why;                   /* POLYLOG: why FillDrops dropped it */
#define FD_WHY(n) (fd_why = (n))
#else
#define FD_WHY(n) ((void)0)
#endif
static inline int FillDrops(zone_world *world, const c1_wv_t *wv, int poly_idx, int relax, int inok) {
  wgeo_polygon *poly;
  int a, b, c, hard;

  fill_in43 = 0;
  if (!wv) { return 0; }
  /* 4:3 (patch 61): no sky of the fill's (blue blocks at the top corners
     of lid 12's bonus, where the PSX's own picture has none) */
  if (c1_fill_43 && world->header->is_backdrop) { c1_diag.drop_view++; FD_WHY(2); return 1; }
  poly = &world->polygons[poly_idx];
  a = wv[poly->a_idx].flags; b = wv[poly->b_idx].flags; c = wv[poly->c_idx].flags;
  /* culled by the PSX: kept by the GPU renderer when only off the screen
     or behind the camera (SwWorldPoly) */
  hard = relax ? ((a & C1V_BAD) && !(a & (C1V_WIDE|C1V_BEHIND)))
               || ((b & C1V_BAD) && !(b & (C1V_WIDE|C1V_BEHIND)))
               || ((c & C1V_BAD) && !(c & (C1V_WIDE|C1V_BEHIND)))
               || (a & b & c & C1V_BEHIND)
             : ((a|b|c) & C1V_BAD) != 0;
  if (hard) { c1_diag.drop_cull++; FD_WHY(1 | ((a|b|c) << 8)); return 1; }
  if ((a&b&c) & (C1V_OC_L|C1V_OC_R|C1V_OC_T|C1V_OC_B|(c1_fill_inband || c1_fill_noband || inok ? 0 : C1V_OC_IN))) { c1_diag.drop_view++; FD_WHY(2 | ((a&b&c) << 8)); return 1; }
  fill_in43 = ((a&b&c) & C1V_OC_IN) != 0;
  if (fill_in43) {
    int s0 = abs(wv[poly->a_idx].sx), s1 = abs(wv[poly->b_idx].sx), s2 = abs(wv[poly->c_idx].sx);
    fill_maxsx = s0 > s1 ? (s0 > s2 ? s0 : s2) : (s1 > s2 ? s1 : s2);
    /* the middle of the 4:3 view: the list's own (before decoding it) */
    if (c1_fill_inopq && !c1_fill_testff && !inok && fill_maxsx < FILL_INOPQ_X) { c1_diag.drop_view++; FD_WHY(2); return 1; }
  }
  /* facing away, all three corners on the screen: SwWorldPoly's own test
     on the same screen positions, before it decodes and shades the
     polygon (patch 44's logs: a thousand backs a frame went that far) */
  if (!((a|b|c) & C1V_BAD)) {
    const c1_wv_t *v0 = &wv[poly->a_idx], *v1 = &wv[poly->b_idx], *v2 = &wv[poly->c_idx];
    int32_t cr = (int32_t)(v1->sx-v0->sx)*(v2->sy-v0->sy) - (int32_t)(v1->sy-v0->sy)*(v2->sx-v0->sx);
    /* patch 59: only the clearly facing away; a near edge-on one (the
       screen's whole pixels can turn its winding) goes to SwWorldPoly's
       exact test (C1_BACK_TOL) */
    if (cr < -C1_BackTol(v1->sx-v0->sx, v1->sy-v0->sy, v2->sx-v0->sx, v2->sy-v0->sy)) { c1_diag.drop_back++; FD_WHY(3); return 1; }
  }
  return 0;
}

/* the fill walks thousands of polygons a frame, each one's corners and
   texture info scattered in main memory: on the PPU a cache miss each
   (hundreds of cycles). Asked for ahead: the polygon FILL_PF further on,
   the corners of the one FILL_PF/2 further on (its polygon by then in). */
#define FILL_PF 16
static inline void FillPrefetch(zone_world *world, const c1_wv_t *wv, int poly_idx, int n) {
  wgeo_polygon *p;
  if (poly_idx + FILL_PF < n) { __builtin_prefetch(&world->polygons[poly_idx + FILL_PF]); }
  if (poly_idx + FILL_PF/2 < n) {
    p = &world->polygons[poly_idx + FILL_PF/2];
    if (wv) {
      __builtin_prefetch(&wv[p->a_idx]); __builtin_prefetch(&wv[p->b_idx]); __builtin_prefetch(&wv[p->c_idx]);
    }
    __builtin_prefetch(&world->vertices[p->a_idx]); __builtin_prefetch(&world->vertices[p->b_idx]);
    __builtin_prefetch(&world->vertices[p->c_idx]);
    __builtin_prefetch(&((uint32_t*)world->texinfos)[p->tinf_idx]);
  }
}

/* The fill's margin (patch 37): the zone's polygons the game's own lists
   show from the camera's path points around this one (c1_fill_lists each
   way; the list of a point is the one before it and its delta, as
   LevelUpdate builds them): what the original shows of the level as the
   camera moves, its geometry, not all of the zone's (the walls and leaves
   left out for this point, the insides). Rebuilt when the point changes. */
#include "slst.h"
extern zone_path *cur_path;
extern int32_t cur_progress;
int c1_fill_lists = 0;               /* path points each way; 0: everything (c1_fill_all; Select+L2) */
int c1_fill_noband = 0;              /* the test: no 4:3 band (Select+Triangle's sixth) */
#define MG_MAX 8192
static struct { poly_id_list h; poly_id ids[MG_MAX]; } mg_a, mg_b;
static poly_id mg_union[MG_MAX];
static int mg_n, mg_pt = -1, mg_set = -1;
static uint16_t mg_mark[8][4096], mg_gen;
static entry *mg_zone;
static zone_path *mg_path;

static void MarginAdd(poly_id_list *l, int count) {
  int i;
  for (i=0;i<(int)l->len;i++) {
    poly_id p = l->ids[i];
    if (mg_mark[p.world_idx][p.poly_idx] == mg_gen) { continue; }
    mg_mark[p.world_idx][p.poly_idx] = mg_gen;
    if (count && mg_n < MG_MAX) { mg_union[mg_n++] = p; }
  }
}

static int MarginCopy(poly_id_list *cur) {
  if (cur->len > MG_MAX) { return 0; }
  mg_a.h.len = cur->len; mg_a.h.type = cur->type;
  memcpy(mg_a.ids, cur->ids, cur->len*sizeof(poly_id));
  return 1;
}

static void MarginBuild(poly_id_list *cur) {
  zone_path *path = cur_path;
  entry *slst;
  poly_id_list *src, *dst, *t;
  int pt, k, idx, n = c1_fill_lists > 0 ? c1_fill_lists : (c1_fill_inband ? 0 : c1_fill_inmargin);

  if (!path || !cur_zone || n <= 0) { mg_n = 0; mg_pt = -1; return; }
  pt = cur_progress >> 8;
  if (cur_zone == mg_zone && path == mg_path && pt == mg_pt && n == mg_set) { return; }
  slst = SwResident(&path->slst);
  if (!slst) { return; }                       /* not in memory: the last one */
  mg_zone = cur_zone; mg_path = path; mg_pt = pt; mg_set = n; mg_n = 0;
  if (++mg_gen == 0) { memset(mg_mark, 0, sizeof(mg_mark)); mg_gen = 1; }
  MarginAdd(cur, 0);                           /* this point's: not the margin's */
  if (pt < 0 || pt >= (int)path->length) { return; }
  /* ahead: items[idx+1] takes the list of idx to idx+1 */
  if (!MarginCopy(cur)) { return; }
  src = &mg_a.h; dst = &mg_b.h;
  for (k=1,idx=pt;k<=n && idx+1<=(int)path->length-1;k++,idx++) {
    t = SlstUpdate((slst_item*)slst->items[idx+1], src, dst, 1);
    if (t->len > MG_MAX) { break; }
    MarginAdd(t, 1);
    dst = src; src = t;
  }
  /* behind: items[idx] takes it back to idx-1 */
  if (!MarginCopy(cur)) { return; }
  src = &mg_a.h; dst = &mg_b.h;
  for (k=1,idx=pt;k<=n && idx-1>=0;k++,idx--) {
    t = SlstUpdate((slst_item*)slst->items[idx], src, dst, 0);
    if (t->len > MG_MAX) { break; }
    MarginAdd(t, 1);
    dst = src; src = t;
  }
}

/* the fill: the zone's worlds (the polygons not in its list), then its
   neighbours' worlds that are in memory (SwWorldJobs found them) */
static void SwFillWorlds(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t far,
  int anim_counter,
  void * P32 *prims_tail,
  sw_transform_struct *params,
  sw_shader_t pre_shader,
  sw_shader_t post_shader,
  int min_z_idx,
  int *wm) {
  poly_id *poly_ids;
  zone_header *zh;
  wgeo_header *wh;
  zone_world *nw;
  int slots, drawn, gm, inok, mg_in;
  int i, k, n, world_idx, poly_idx;

  poly_ids = poly_id_list->ids;
  /* the margin's polygons inside the 4:3 view (c1_fill_inmargin): built
     for this path point (MarginBuild, SwTransformAndShadeWorlds) */
  mg_in = c1_fill_inmargin > 0 && !c1_fill_lists && !c1_fill_inband && mg_set == c1_fill_inmargin
       && mg_zone == cur_zone && mg_path == cur_path && mg_pt == (cur_progress >> 8);
  slots = min_z_idx;      /* the list's farthest slot: the fill goes before it */
  drawn = 0;
  zh = (zone_header*)cur_zone->items[0];
  /* the zone's own worlds: the polygons not in the list */
  if (++fill_gen == 0) { memset(fill_mark, 0, sizeof(fill_mark)); fill_gen = 1; }
  for (i=0;i<poly_id_list->len;i++)
    fill_mark[poly_ids[i].world_idx][poly_ids[i].poly_idx] = fill_gen;
  if (c1_fill_lists > 0 && !c1_fill_all) {   /* the lists' margin (MarginBuild) */
    c1_diag.margin = mg_n;
    for (i=0;i<mg_n;i++) {
      world_idx = mg_union[i].world_idx; poly_idx = mg_union[i].poly_idx;
      if (world_idx >= (int)zh->world_count || !(wh = params->worlds[world_idx].header)) { continue; }
      if (poly_idx >= (int)wh->poly_count || fill_mark[world_idx][poly_idx] == fill_gen) { continue; }
      gm = SwWorldXform(wm, params, world_idx, post_shader);
      if (FillDrops(&params->worlds[world_idx], wv_zone[world_idx], poly_idx, gm >= 0 && c1_relax_cull, 1)) { continue; }
      fill_inok = 1;
      drawn += SwWorldPoly(params, world_idx, poly_idx, ot, far, anim_counter,
        prims_tail, pre_shader, post_shader, &min_z_idx, 1, slots, gm, wv_zone[world_idx]);
      fill_inok = 0;
      if (drawn >= FILL_MAX_DRAWN) { c1_diag.max_hit = 1; return; }
    }
  }
  else
  for (world_idx=0;world_idx<(int)zh->world_count && world_idx<8;world_idx++) {
    wh = params->worlds[world_idx].header;
    if (!wh) { continue; }
    n = (int)wh->poly_count;
    if (n > 4096) { n = 4096; }
    gm = SwWorldXform(wm, params, world_idx, post_shader);
    for (poly_idx=0;poly_idx<n;poly_idx++) {
      FillPrefetch(&params->worlds[world_idx], wv_zone[world_idx], poly_idx, n);
      if (fill_mark[world_idx][poly_idx] == fill_gen) { continue; }
      inok = mg_in && mg_mark[world_idx][poly_idx] == mg_gen;
      if (FillDrops(&params->worlds[world_idx], wv_zone[world_idx], poly_idx, gm >= 0 && c1_relax_cull, inok)) {
#ifdef C1_HOSTTEST
        { static int pl = -1; if (pl < 0) pl = getenv("POLYLOG") != 0;
          if (pl) { extern int c1_host_upd; printf("PD %d %x %d %x\n", c1_host_upd, (unsigned)(uintptr_t)params->worlds[world_idx].vertices, poly_idx, fd_why); } }
#endif
        continue;
      }
      fill_inok = inok;
      drawn += SwWorldPoly(params, world_idx, poly_idx, ot, far, anim_counter,
        prims_tail, pre_shader, post_shader, &min_z_idx, 1, slots, gm, wv_zone[world_idx]);
      fill_inok = 0;
      if (drawn >= FILL_MAX_DRAWN) { c1_diag.max_hit = 1; return; }
    }
  }
  fill_params = *params;
  nw = &fill_params.worlds[0];
  for (k=0;k<fill_nb_n;k++) {
    *nw = fill_nb[k].w;
    n = (int)nw->header->poly_count;
    if (n > 4096) { n = 4096; }
    gm = c1_gpu && post_shader != SwDark2Shader
      ? SwGpuXformWorld(&fill_params.m_rot, nw, &fill_params) : -1;
    {
      int org = fill_nb[k].depth >= 2 ? 3 : 2, d0 = drawn, n0 = c1_diag.nears[org];
      c1_diag_nb_t *dn = c1_diag.nb_n < C1_DIAG_NB ? &c1_diag.nb[c1_diag.nb_n++] : 0;
      fill_zmin = 0x7FFFFFFF; fill_zmax = -0x7FFFFFFF;
      for (poly_idx=0;poly_idx<n;poly_idx++) {
        FillPrefetch(nw, fill_nb[k].wv, poly_idx, n);
        if (FillDrops(nw, fill_nb[k].wv, poly_idx, gm >= 0 && c1_relax_cull, 0)) {
#ifdef C1_HOSTTEST
          { static int pl = -1; if (pl < 0) pl = getenv("POLYLOG") != 0;
            if (pl) { extern int c1_host_upd; printf("PD %d %x %d %x\n", c1_host_upd, (unsigned)(uintptr_t)nw->vertices, poly_idx, fd_why); } }
#endif
          continue;
        }
        drawn += SwWorldPoly(&fill_params, 0, poly_idx, ot, far, anim_counter,
          prims_tail, pre_shader, post_shader, &min_z_idx, org, slots, gm, fill_nb[k].wv);
        if (drawn >= FILL_MAX_DRAWN) { c1_diag.max_hit = 1; break; }
      }
      if (dn) {
        dn->eid = fill_nb[k].eid; dn->zone = fill_nb[k].zone; dn->depth = fill_nb[k].depth;
        dn->tx = nw->trans.x; dn->ty = nw->trans.y; dn->tz = nw->trans.z;
        dn->polys = n; dn->drawn = drawn - d0; dn->nears = c1_diag.nears[org] - n0;
        dn->zmin = drawn > d0 ? fill_zmin : 0; dn->zmax = drawn > d0 ? fill_zmax : 0;
      }
      if (drawn >= FILL_MAX_DRAWN) { return; }
    }
  }
}

static void SwFogShader(vert_id vert_id, vec *vert, rgb8 *color, sw_transform_struct *params) {
  /* zone_header *header; */
  zone_world *world;
  srgb c1, c2, cd;
  int32_t t, far;
  int world_idx, shamt;

  world_idx=vert_id.world_idx;
  world=&params->worlds[world_idx];
  far=world->tag & 0xFFFF;
  shamt=(world->tag >> 16) & 0xFFFF;
  if (vert->z > far) { /* transformed z is greater than far value in world tag? */
    /* compute t value for interpolation as distance from far, shifted left by shamt */
    t = (vert->z - far) << shamt; /* 12 bit fractional fixed point */
#ifndef PSX
    /* CellBandicoot (patch 60): the GTE's IR0 holds t at 0..1.0 (0x1000):
       past it the far colour stays. Unclamped, far away (the bonus
       rounds' walls behind the trees, the 16:9 fill's distance) t*cd
       went past 32 bits and wrapped: bands of every colour, by depth
       (patch 58's video and shots, lid 12's bonus) */
#ifdef C1_HOSTTEST
    if (!getenv("NOFOGCLAMP"))
#endif
    if (t > 0x1000 || t < 0) { t = 0x1000; }
#endif
    /* convert integer-valued color components
       to normalized 12 bit fractional fixed point */
    c1.r = ((int32_t)color->r)<<4;
    c1.g = ((int32_t)color->g)<<4;
    c1.b = ((int32_t)color->b)<<4;
    c2.r = ((int32_t)params->far_color1.r)<<4;
    c2.g = ((int32_t)params->far_color1.g)<<4;
    c2.b = ((int32_t)params->far_color1.b)<<4;
    cd.r = limit((c2.r-c1.r), -0x800, 0x7FF);
    cd.g = limit((c2.g-c1.g), -0x800, 0x7FF);
    cd.b = limit((c2.b-c1.b), -0x800, 0x7FF);
    /* interpolate between vert color and far color using t value
       (multiplication of 2 12 bit fractional fixed point values
       produces a 24 bit fixed point value, so shift right by 16
       to convert back to the 0 to 255 range) */
    color->r = limit(((c1.r<<12)+(t*cd.r))>>16,0,255);
    color->g = limit(((c1.g<<12)+(t*cd.g))>>16,0,255);
    color->b = limit(((c1.b<<12)+(t*cd.b))>>16,0,255);
  }
}

static void SwRippleShader(vert_id vert_id, vec *vert, rgb8 *color, sw_transform_struct *params) {
  wgeo_vertex *world_vert;
  int idx;

  world_vert = SwWorldVertex(vert_id);
  if (world_vert->fx) {
    idx = ((vert->x+vert->y)/8) & 0xF;
    vert->y += params->tri_wave[idx];
  }
}

static void SwLightningShader(vert_id vert_id, vec *vert, rgb8 *color, sw_transform_struct *params) {
  wgeo_vertex *world_vert;
  rgb8 *far_color;
  srgb c1, c2, cd;
  int32_t t;

  world_vert = SwWorldVertex(vert_id);
  if (!world_vert->fx) {
    t = params->far_t1/16;
    far_color = &params->far_color1;
  }
  else {
    t = params->far_t2/16;
    far_color = &params->far_color2;
  }
  /* convert integer-valued color components
  to normalized 12 bit fractional fixed point */
  c1.r = ((int32_t)color->r)<<4;
  c1.g = ((int32_t)color->g)<<4;
  c1.b = ((int32_t)color->b)<<4;
  c2.r = ((int32_t)far_color->r)<<4;
  c2.g = ((int32_t)far_color->g)<<4;
  c2.b = ((int32_t)far_color->b)<<4;
  cd.r = limit((c2.r-c1.r), -0x800, 0x7FF);
  cd.g = limit((c2.g-c1.g), -0x800, 0x7FF);
  cd.b = limit((c2.b-c1.b), -0x800, 0x7FF);
  /* interpolate between vert color and far color using t value
     (multiplication of 2 12 bit fractional fixed point values
     produces a 24 bit fixed point value, so shift right by 16
     to convert back to the 0 to 255 range) */
  color->r = limit(((c1.r<<12)+(t*cd.r))>>16,0,255);
  color->g = limit(((c1.g<<12)+(t*cd.g))>>16,0,255);
  color->b = limit(((c1.b<<12)+(t*cd.b))>>16,0,255);
}

static void SwDarkShader(vert_id vert_id, vec *vert, rgb8 *color, sw_transform_struct *params) {
  SwLightningShader(vert_id, vert, color, params);
  SwFogShader(vert_id, vert, color, params);
}

static void SwDark2Shader(vert_id vert_id, vec *vert, rgb8 *color, sw_transform_struct *params) {
  zone_header *header;
  zone_world *world;
  wgeo_vertex *world_vert;
  vec delta;
  srgb c1, c2, cd;
  int32_t t;
  int world_idx;

  world_idx=vert_id.world_idx;
  header=(zone_header*)cur_zone->items[0];
  world=&header->worlds[world_idx];
  world_vert = SwWorldVertex(vert_id);
  delta.x = vert->x + world->trans.x - params->illum.x;
  delta.y = vert->y + world->trans.y - params->illum.y;
  delta.z = vert->z + world->trans.z - params->illum.z;
  t = abs(delta.x)+abs(delta.y)+abs(delta.z);
  t += (t >> params->shamt_add) - (t >> params->shamt_sub);
  t += !world_vert->fx ? params->amb_fx0 : params->amb_fx1;
  t = limit(t, 0, 4096);
  /* convert integer-valued color components
  to normalized 12 bit fractional fixed point */
  c1.r = ((int32_t)color->r)<<4;
  c1.g = ((int32_t)color->g)<<4;
  c1.b = ((int32_t)color->b)<<4;
  c2.r = ((int32_t)params->far_color1.r)<<4;
  c2.g = ((int32_t)params->far_color1.g)<<4;
  c2.b = ((int32_t)params->far_color1.b)<<4;
  cd.r = limit((c2.r-c1.r), -0x800, 0x7FF);
  cd.g = limit((c2.g-c1.g), -0x800, 0x7FF);
  cd.b = limit((c2.b-c1.b), -0x800, 0x7FF);
  /* interpolate between vert color and far color using t value
     (multiplication of 2 12 bit fractional fixed point values
     produces a 24 bit fixed point value, so shift right by 16
     to convert back to the 0 to 255 range) */
  color->r = limit(((c1.r<<12)+(t*cd.r))>>16,0,255);
  color->g = limit(((c1.g<<12)+(t*cd.g))>>16,0,255);
  color->b = limit(((c1.b<<12)+(t*cd.b))>>16,0,255);
}

void SwTransformWorlds(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,0,0);
}

void SwTransformWorldsFog(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,0,SwFogShader);
}

void SwTransformWorldsRipple(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,SwRippleShader,0);
}

void SwTransformWorldsLightning(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,0,SwLightningShader);
}

void SwTransformWorldsDark(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,0,SwDarkShader);
}

void SwTransformWorldsDark2(
  poly_id_list *poly_id_list,
  void *ot,
  int32_t proj,
  int anim_phase,
  void * P32 *prims_tail,
  sw_transform_struct *params) {
  SwTransformAndShadeWorlds(poly_id_list,ot,proj,anim_phase,prims_tail,params,0,SwDark2Shader);
}

#ifdef CFLAGS_EXTENSIONS

#include "level.h"
extern mat16 ms_cam_rot, mn_cam_rot;
const int rface_vert_idxes[6][4] = { { 0, 1, 2, 3 },
                                     { 1, 5, 3, 7 },
                                     { 4, 5, 6, 7 },
                                     { 0, 4, 2, 6 },
                                     { 4, 5, 0, 1 },
                                     { 6, 7, 2, 3 } };
/* extensions */
void SwTransformZoneQuery(zone_query *query, void *ot, void * P32 *prims_tail) {
  SwDeferFlush();
  zone_query_result *result;
  zone_query_result_rect *result_rect;
  bound nbound, v_nbound, *nodes_bound;
  dim zone_dim;
  vec max_depth, u_vert, r_verts[8], zero;
  rgb8 color;
  poly4i *prim, *next;
  int16_t node;
  int i, ii, iii, level, type, subtype;

  zero.x = 0; zero.y = 0; zero.z = 0;
  nodes_bound = &query->nodes_bound;
  result = &query->results[0];
  for (i=0;i<query->result_count;i++) {
    if (result->value == -1) { break; }
    if (!result->is_node) {
      result_rect = (zone_query_result_rect*)result;
      zone_dim.w = result_rect->w << 8;
      zone_dim.h = result_rect->h << 8;
      zone_dim.d = result_rect->d << 8;
      max_depth.x = result_rect->max_depth_x;
      max_depth.y = result_rect->max_depth_y;
      max_depth.z = result_rect->max_depth_z;
      result += 2;
      continue;
    }
    node = (result->node << 1) | 1;
    level = result->level;
    type = (node & 0xE) >> 1;
    subtype = (node & 0x3F0) >> 4;
    nbound.p1.x = ((int32_t)result->x << 4) + nodes_bound->p1.x;
    nbound.p1.y = ((int32_t)result->y << 4) + nodes_bound->p1.y;
    nbound.p1.z = ((int32_t)result->z << 4) + nodes_bound->p1.z;
    ++result;
    nbound.p2.x = nbound.p1.x + (int32_t)(zone_dim.w >> min(level, max_depth.x));
    nbound.p2.y = nbound.p1.y + (int32_t)(zone_dim.h >> min(level, max_depth.y));
    nbound.p2.z = nbound.p1.z + (int32_t)(zone_dim.d >> min(level, max_depth.z));
    v_nbound.p1.x = nbound.p1.x >> 8;
    v_nbound.p1.y = nbound.p1.y >> 8;
    v_nbound.p1.z = nbound.p1.z >> 8;
    v_nbound.p2.x = nbound.p2.x >> 8;
    v_nbound.p2.y = nbound.p2.y >> 8;
    v_nbound.p2.z = nbound.p2.z >> 8;
    for (ii=0;ii<8;ii++) {
      if (ii%2) { u_vert.x = v_nbound.p1.x; }
      else { u_vert.x = v_nbound.p2.x; }
      if ((ii/2)%2) { u_vert.y = v_nbound.p1.y; }
      else { u_vert.y = v_nbound.p2.y; }
      if ((ii/4)%2) { u_vert.z = v_nbound.p1.z; }
      else { u_vert.z = v_nbound.p2.z; }
      if (ext_config.enable_hwpersp) {
        u_vert.x -= mn_cam_rot.t.x;
        u_vert.y -= mn_cam_rot.t.y;
        u_vert.z -= mn_cam_rot.t.z;
        SwRotTrans(&u_vert, &r_verts[ii], &zero, &ms_cam_rot);
      }
      else {
        u_vert.x -= (cam_trans.x >> 8);
        u_vert.y -= (cam_trans.y >> 8);
        u_vert.z -= (cam_trans.z >> 8);
        SwRotTransPers(&u_vert, &r_verts[ii], &zero, &ms_cam_rot, &params.screen, params.screen_proj);
      }
    }
    color.r = 127+((type&1)*(subtype+1)*2);
    color.g = 127+((type&2)*(subtype+1)*2);
    color.b = 127+((type&4)*(subtype+1)*2);
    for (ii=0;ii<6;ii++) {
      prim=(poly4i*)(*prims_tail);
      for (iii=0;iii<4;iii++) {
        prim->verts[iii]=r_verts[rface_vert_idxes[ii][iii]];
        prim->colors[iii]=Rgb8ToA32(color);
      }
      prim->texid=-1;
      prim->flags=3;
      next=((poly4i * P32 *)ot)[0x7FE];
      prim->next=next;
      prim->type=3;
      ((poly4i * P32 *)ot)[0x7FE]=prim;
      *prims_tail+=sizeof(poly4i);
    }
  }
}

#include "gl.h"
int wallmap_image = 0;

void SwDrawWallMap(uint32_t *wall_bitmap, void *ot, void * P32 *prims_tail) {
  SwDeferFlush();
  poly4i *prim, *next;
  rect2 rect;
  uint32_t pixels[32*32];
  uint32_t bits, tmp;
  int i,j,idx;

  idx = 32;
  for (i=0;i<32;i++) {
    bits = wall_bitmap[i];
    for (j=0;j<32;j++) {
      idx = (i*32)+(31-j);
      pixels[idx] = bits & 1 ? -1: 0;
      bits >>= 1;
    }
    idx += 64;
  }
  rect.w=32;rect.h=32;rect.x=0;rect.y=0;
  if (wallmap_image == 0)
    wallmap_image = GLCreateTexture(rect.dim, (uint8_t*)pixels);
  else
    GLUpdateTexture(wallmap_image, rect, (uint8_t*)pixels);
  prim=(poly4i*)(*prims_tail);
  for (i=0;i<4;i++) {
    prim->verts[i].x = (i%2)?0:32;
    prim->verts[i].y = (i/2)?32:0;
    prim->verts[i].z = 1;
    prim->uvs[i].x = (i%2)?0:1.0;
    prim->uvs[i].y = (i/2)?1.0:0;
    tmp=-1;
    prim->colors[i] = Rgb8ToA32(*(rgb8*)&tmp);
  }
  prim->texid=wallmap_image;
  prim->flags=3 | PRIM_FLAG_SCREEN;
  next=((poly4i * P32 *)ot)[0x7FE];
  prim->next=next;
  prim->type=2;
  ((poly4i * P32 *)ot)[0x7FE]=prim;
  *prims_tail+=sizeof(poly4i);
}

/* CellBandicoot (Options, QoL: It's About Time style shadow): a dark ring
   around Crash's shadow, flat on what the shadow lies on, in the table at
   the shadow's own depth. pos in the objects' units; radii >> 8. */
int c1_ring_colour = 0;               /* c1_qol.c: 0 dark, 1.. the Options' colours */
void SwShadowRing(vec *pos, int r_out, int r_in, int size, int bias, void *ot, void * P32 *prims_tail) {
  static const int16_t k_cs[17][2] = {
    {4096,0},{3784,1567},{2896,2896},{1567,3784},{0,4096},{-1567,3784},{-2896,2896},{-3784,1567},
    {-4096,0},{-3784,-1567},{-2896,-2896},{-1567,-3784},{0,-4096},{1567,-3784},{2896,-2896},{3784,-1567},{4096,0} };
  vec u, o[17], in[17], zero, c;
  rgb8 color;
  poly4i *prim;
  int i, ok[17], z_idx, far;

  SwDeferFlush();
  zero.x = 0; zero.y = 0; zero.z = 0;
  for (i=0;i<17;i++) {
    u.x = (pos->x >> 8) + (k_cs[i][0] * r_out >> 12) - (cam_trans.x >> 8);
    u.y = (pos->y >> 8) + 3 - (cam_trans.y >> 8);
    u.z = (pos->z >> 8) + (k_cs[i][1] * r_out >> 12) - (cam_trans.z >> 8);
    ok[i] = SwRotTransPers(&u, &o[i], &zero, &ms_cam_rot, &params.screen, params.screen_proj);
    u.x = (pos->x >> 8) + (k_cs[i][0] * r_in >> 12) - (cam_trans.x >> 8);
    u.z = (pos->z >> 8) + (k_cs[i][1] * r_in >> 12) - (cam_trans.z >> 8);
    ok[i] = ok[i] && SwRotTransPers(&u, &in[i], &zero, &ms_cam_rot, &params.screen, params.screen_proj);
  }
  /* subtracted: a dark ring; or (Options, QoL) a colour over the ground */
  static const uint8_t k_ring[9][3] = { {120,120,120}, {255,255,255}, {255,230,40}, {255,140,20},
    {240,40,40}, {60,230,60}, {40,220,240}, {60,110,255}, {190,70,255} };
  int rc = c1_ring_colour >= 0 && c1_ring_colour < 9 ? c1_ring_colour : 0;
  color.r = k_ring[rc][0]; color.g = k_ring[rc][1]; color.b = k_ring[rc][2];
  far = size + 0x800 - params.screen_proj/2;
  /* one slot for the whole ring, from its centre, a few nearer than the
     shadow (a larger index is nearer): sloping floors cut it otherwise */
  u.x = (pos->x >> 8) - (cam_trans.x >> 8);
  u.y = (pos->y >> 8) + 3 - (cam_trans.y >> 8);
  u.z = (pos->z >> 8) - (cam_trans.z >> 8);
  if (!SwRotTransPers(&u, &c, &zero, &ms_cam_rot, &params.screen, params.screen_proj)) { return; }
  z_idx = far - (c.z * 3)/32 + bias;
  z_idx = limit(z_idx, 0, 0x7FF);
  for (i=0;i<16;i++) {
    if (!ok[i] || !ok[i+1]) { continue; }
    prim = (poly4i*)(*prims_tail);
    prim->verts[0] = o[i];  prim->verts[1] = o[i+1];
    prim->verts[2] = in[i]; prim->verts[3] = in[i+1];
    prim->colors[0] = prim->colors[1] = prim->colors[2] = prim->colors[3] = Rgb8ToA32(color);
    prim->texid = -1;
    prim->flags = (rc ? 3 : 2) | PRIM_FLAG_DECAL;   /* a colour: solid */
    prim->next = ((poly4i * P32 *)ot)[z_idx];
    prim->type = 3;
    ((poly4i * P32 *)ot)[z_idx] = prim;
    *prims_tail += sizeof(poly4i);
  }
}

void SwTransformObjectBounds(gool_bound *bounds, int count, void *ot, void * P32 *prims_tail) {
  SwDeferFlush();
  gool_bound *bound;
  vec u_vert, r_verts[8], zero;
  rgb8 color;
  poly4i *prim, *next;
  int i, ii, iii;

  zero.x = 0; zero.y = 0; zero.z = 0;
  for (i=0;i<count;i++) {
    bound = &bounds[i];
    for (ii=0;ii<8;ii++) {
      if (ii%2) { u_vert.x = bound->p1.x >> 8; }
      else { u_vert.x = bound->p2.x >> 8; }
      if ((ii/2)%2) { u_vert.y = bound->p1.y >> 8; }
      else { u_vert.y = bound->p2.y >> 8; }
      if ((ii/4)%2) { u_vert.z = bound->p1.z >> 8; }
      else { u_vert.z = bound->p2.z >> 8; }
      if (ext_config.enable_hwpersp) {
        u_vert.x -= mn_cam_rot.t.x;
        u_vert.y -= mn_cam_rot.t.y;
        u_vert.z -= mn_cam_rot.t.z;
        SwRotTrans(&u_vert, &r_verts[ii], &zero, &ms_cam_rot);
      }
      else {
        u_vert.x -= (cam_trans.x >> 8);
        u_vert.y -= (cam_trans.y >> 8);
        u_vert.z -= (cam_trans.z >> 8);
        SwRotTransPers(&u_vert, &r_verts[ii], &zero, &ms_cam_rot, &params.screen, params.screen_proj);
      }
    }
    color.r = 255;
    color.g = 255;
    color.b = 255;
    for (ii=0;ii<6;ii++) {
      prim=(poly4i*)(*prims_tail);
      for (iii=0;iii<4;iii++) {
        prim->verts[iii]=r_verts[rface_vert_idxes[ii][iii]];
        prim->colors[iii]=Rgb8ToA32(color);
      }
      prim->texid=-1;
      prim->flags=3;
      next=((poly4i * P32 *)ot)[0x7FE];
      prim->next=next;
      prim->type=3;
      ((poly4i * P32 *)ot)[0x7FE]=prim;
      *prims_tail+=sizeof(poly4i);
    }
  }
}

#endif
