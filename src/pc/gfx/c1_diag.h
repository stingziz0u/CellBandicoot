/* CellBandicoot: the 16:9 fill's diagnostics (soft.c counts, the PS3's
 * c1_glue.c logs them and draws them; with logs.txt) */
#ifndef C1_DIAG_H
#define C1_DIAG_H

#include <stdint.h>

/* a world polygon's origin, in its prim's flags (soft.c; c1_play.c tints
 * by it): 0 the PSX's list, 1 the zone's fill, 2 a neighbour's, 3 the
 * neighbours' neighbours' */
#define PRIM_FLAG_ORG_SHIFT 7
#define PRIM_FLAG_ORG_MASK  (3 << PRIM_FLAG_ORG_SHIFT)
#define PRIM_FLAG_NEAR      0x200   /* a corner nearer than C1_DIAG_NEAR (or behind the camera) */
#define PRIM_FLAG_WORLD     0x400   /* a world's polygon (list or fill), not an object's */
#define PRIM_FLAG_FRONT     0x800   /* a fill wall in front of Crash (shown: Select+Square) */
#define PRIM_FLAG_DECAL     0x1000  /* Crash's shadow, the QoL ring: drawn after the list (c1_play.c) */
#define C1_DIAG_NEAR        128

#define C1_DIAG_NB 48
typedef struct {
  uint32_t eid;                 /* the world's */
  uint32_t zone;                /* the zone it came from */
  int depth;                    /* 1 a neighbour's, 2 the neighbours' neighbours' */
  int32_t tx, ty, tz;           /* its translation, the camera's view */
  int polys, drawn, nears;
  int zmin, zmax;               /* of its drawn polygons */
} c1_diag_nb_t;

typedef struct {
  int on;                       /* the fill ran this frame */
  uint32_t zone;                /* cur_zone's eid */
  int zone_worlds, zone_nbs, zone_nbs_in;
  uint32_t nbz[8];              /* the neighbour zones' eids (0: not in memory) */
  int list;                     /* the list's polygons */
  int drawn[4], nears[4];       /* by origin (0 the list) */
  int drop_view, drop_back, drop_tex, drop_fog, drop_cull, drop_front;
  int list_cull;                /* the list's polygons the PSX culls (not drawn) */
  int relaxed[4];               /* by origin: drawn though the PSX culls them (the GPU's) */
  int crash_z;                  /* Crash's depth (the front walls' limit), 0 none */
  int margin;                   /* the lists' margin: polygons of the points around */
  int zones_in, zones_out;      /* zones reached in memory; neighbour links not in memory */
  int max_hit;                  /* FILL_MAX_DRAWN reached */
  int worlds_out;               /* neighbours' worlds left out whole (WorldOut) */
  int nb_n;
  c1_diag_nb_t nb[C1_DIAG_NB];
} c1_diag_t;

extern c1_diag_t c1_diag;

#endif
