/* CellBandicoot: the vertex work of the frame, apart from the polygons.
 *
 * pc/gfx/soft.c worked out every vertex of a polygon as it went (3 per
 * polygon: most vertices several times). Here each vertex once, into an
 * array the polygons then read: a world's (its whole list and the 16:9 / 60
 * fps fill), a model's frame (svtx: Crash, the enemies, with the light) or
 * a coloured model's (cvtx: the boxes, the wumpa...). The same results to
 * the bit as soft.c's SwRotTransPers and lighting (hosttest checks it).
 *
 * Plain C with no game headers: the same file is the SPUs' (ps3/spu/), the
 * PPU's when no SPU does it, and the PC test's. A job (c1_vjob_t) says what
 * to work out; C1V_Run does it from in (and next, the next animation frame)
 * into out.
 */
#ifndef _C1_VTX_H_
#define _C1_VTX_H_

#include <stdint.h>

#define C1V_WORLD 1           /* in: wgeo_vertex[n] (8 bytes); out: c1_wv_t[n] */
#define C1V_SVTX  2           /* in, next: svtx_vertex[n] (6 bytes); out: c1_ov_t[n] */
#define C1V_CVTX  3           /* in, next: cvtx_vertex[n] (6 bytes); out: c1_ov_t[n] */

/* where a world vertex falls (the fill's view and band) */
#define C1V_OC_L   1          /* left of the view */
#define C1V_OC_R   2
#define C1V_OC_T   4
#define C1V_OC_B   8
#define C1V_OC_IN  16         /* inside the 4:3 less the fill's band */
#define C1V_BAD    32         /* culled (SwRotTransPers returned 0) */
/* with C1V_BAD, why (the GPU renderer draws those polygons, the RSX clips
   them: the ground near the camera at the 16:9 sides; soft.c) */
#define C1V_WIDE   64         /* in front, but past the PSX's +-1024 screen (sx, sy clamped) */
#define C1V_BEHIND 128        /* nearer than C1V_NEAR_W, or behind the camera */
#define C1V_NEAR_W 16         /* the RSX's near plane (c1_vp3.vcg's z = w - 32) */
#define C1V_FILL_EDGE 24      /* soft.c's FILL_EDGE */

typedef struct {              /* 8 bytes */
  int16_t sx, sy;             /* the screen's (when not C1V_BAD) */
  uint16_t z;                 /* the view's depth (0 made 1, as SwRotTransPers) */
  uint8_t flags;              /* C1V_OC_*, C1V_BAD */
  uint8_t pad;
} c1_wv_t;

typedef struct {              /* 32 bytes */
  int16_t sx, sy;
  uint16_t z;
  uint8_t flags;              /* C1V_BAD */
  uint8_t pad;
  int16_t c[3];               /* svtx: the light's colour16 (before the polygon's
                                 colour); cvtx: the vertex colour, interpolated */
  int16_t pad2;
  int32_t u[3];               /* the model's vertex (the GPU renderer's) */
  int32_t pad3;
} c1_ov_t;

typedef struct {              /* 128 bytes: what an SPU reads first */
  uint32_t kind, n;
  uint32_t ea_in, ea_next;    /* (main memory, the SPUs only) */
  uint32_t ea_out, ea_done;
  uint32_t seq;               /* written to ea_done when finished */
  uint32_t has_next;          /* svtx, cvtx: an animation frame to interpolate to */
  int32_t fx, fy, fz;         /* the frames' offsets (svtx_frame x, y, z) */
  int32_t nfx, nfy, nfz;
  int32_t t[3];               /* params->trans */
  int16_t m[9];               /* params->m_rot */
  int16_t lm[9];              /* svtx: params->m_light */
  int16_t cm[9];              /* svtx: params->m_color */
  int16_t pad0;
  int32_t bc[3];              /* svtx: params->back_color */
  int32_t ox, oy;             /* params->screen */
  uint32_t proj;              /* params->screen_proj */
  int32_t hw, hh;             /* world: the view's half width and height */
  int32_t is_last;            /* hq.is_last_frame */
  int32_t pad1;
  double interp;              /* hq.interp */
} c1_vjob_t;

void C1V_Run(const c1_vjob_t *j, const void *in, const void *next, void *out);

/* A job in main memory: 256 bytes, the last 16 the SPU's answer (done). */
typedef union {
  c1_vjob_t j;
  uint8_t raw[256];
} __attribute__((aligned(128))) c1_vslot_t;
#define C1V_DONE(s) ((volatile uint32_t*)&(s)->raw[240])
#define C1V_CLAIM(s) ((volatile uint32_t*)&(s)->raw[244])   /* seq: free; 0: taken (c1_spu.c) */

#ifndef __SPU__
/* The SPUs (ps3/source/ps3_spu.c; the PC test: none). Submit: 1 if an SPU
   took the job (then Wait before reading out), 0: do it here (C1V_Run). */
int  PS3_Spu_Submit(c1_vslot_t *s);
void PS3_Spu_Wait(c1_vslot_t *s);
int  PS3_Spu_Enabled(void);
int  PS3_Spu_TrySteal(c1_vslot_t *s);   /* 1: the PPU has it now (not started by an SPU) */
/* a batch (patch 49): Prepare each job (1: an SPU may take it, then Wait),
   then Kick: every SPU goes through the slots taking what no one has */
int  PS3_Spu_Prepare(c1_vslot_t *s);
void PS3_Spu_Kick(c1_vslot_t *slots, int n);
#endif

#endif
