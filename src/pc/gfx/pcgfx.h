#ifndef _PC_GFX_H_
#define _PC_GFX_H_

#include "geom.h"

#define PRIM_FLAG_BACKDROP 4
#define PRIM_FLAG_HIGHLIGHT 8
#define PRIM_FLAG_SCREEN 16
#define PRIM_FLAG_FILL 32      /* CellBandicoot: a 16:9 fill polygon (soft.c), drawn after the rest with the depth test */
#define PRIM_FLAG_SKY 64       /* CellBandicoot: a backdrop world's (the sky): no depth written */

/* gfx primitive types */
#define PRIM_NEXT(p) (void*)((int)((p)->next) & ~3)
#define PRIM_SETNEXT(p,n) { \
int type; prim_struct *prim; \
prim = (prim_struct*)p; \
type = prim->type; \
prim->next = n; \
prim->type = type; \
}

typedef struct {
  union {
    void * P32 next;
    struct {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    unsigned int :30;
    unsigned int type:2;
#else
      unsigned int type:2;
      unsigned int :30;
#endif
    };
  };
} prim_struct;

typedef struct {
  prim_struct;
  vec verts[3];
  rgba colors[3];
  fvec uvs[3];
  int texid;
  int flags;
} poly3i;

typedef struct {
  prim_struct;
  vec verts[4];
  rgba colors[4];
  fvec uvs[4];
  int texid;
  int flags;
} poly4i;

#endif /* _PC_GFX_H_ */
