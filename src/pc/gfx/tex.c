/*
 * texture cache, for paletted texture support
 */
#include "tex.h"
#include "gfx.h"
#include "ns_swap.h"
#ifdef C1_HOSTTEST
extern uint32_t frames_elapsed;
#endif

extern quad28_t uv_map[600];

uint32_t pixel_5551_8888(uint16_t p, int mode) {
  int r, g, b, a;

  p = LE16(p);

  r = (p >> 0) & 0x1F;
  g = (p >> 5) & 0x1F;
  b = (p >> 10) & 0x1F;
  a = (p >> 15);

  r = ((r*510)+31)/62;
  g = ((g*510)+31)/62;
  b = ((b*510)+31)/62;

  switch (mode) {
  case 0: a = a == 1 ? 0x7F : (r|g|b) == 0 ? 0 : 0xFF; break;
  case 1:
  case 2: a = a == 1 ? 0x7F : (r|g|b) == 0 ? 0 : 0xFF; break;
  case 3: a = a == 1 ? 0xFF : (r|g|b) == 0 ? 0 : 0xFF; break;
  }
  return (a << 24) | (b << 16) | (g << 8) | r;
}

#define TEX_TPAGE_LOCAL_COUNT  8
#define TEX_TPAGE_GLOBAL_COUNT 8
#define TEX_TPAGE_COUNT        (TEX_TPAGE_LOCAL_COUNT+TEX_TPAGE_GLOBAL_COUNT)
#define TEX_TPAGE_MEMSIZE      TEX_TPAGE_COUNT*((1024+512+256)*128)*2*sizeof(uint32_t)
#define TEX_CACHE_BUCKETSIZE   0x100
#define TEX_SHARED_WIDTH       2048
#define TEX_SHARED_HEIGHT      (TEX_TPAGE_COUNT*256)

typedef struct _tex_cache_entry {
  int valid;
  texinfo texinfo;
  int texid;
  fvec uvs[4];
  uint32_t hash;
} tex_cache_entry;

typedef struct {
  uint8_t * P32 data;
  rect2 rect;
  int invalid;
  int tpage_id;
  int texid;
  pnt2 offset;
#ifndef PSX
  int dx0, dy0, dx1, dy1;  /* CellBandicoot: what changed (TextureData) */
#endif
} tex_atlas;

typedef struct {
  eid_t eids[TEX_TPAGE_COUNT];
  tex_cache_entry table[TEX_TPAGE_COUNT][0x8000];
  tex_atlas atlases[TEX_TPAGE_COUNT*6];
  uint8_t data[TEX_TPAGE_MEMSIZE];
  tex_create_callback_t create;
  tex_delete_callback_t delete;
  tex_subimage_callback_t subimage;
  int shared_texid;
  /*
  int global_count;
  eid_t global_eids[TEX_TPAGE_GLOBAL_COUNT];
  tpage *global_tpages[TEX_TPAGE_GLOBAL_COUNT];
  */
} tex_cache;

tex_cache cache;

extern page_struct texture_pages[16];

#ifndef PSX
/* CellBandicoot: the last answers (texinfo -> atlas, uvs): most polygons in
   a row use the same textures, and the lookup's hashing and bucket search
   were a large part of the world's polygons. An answer stands while its
   page is in the same slot and the slot's table has not been cleared
   (tex_memo_gen, TexturesUpdate/TexturesInit). */
#define TEX_MEMO 4096
static struct { uint32_t k[3]; int idx; eid_t eid; uint32_t gen; int texid; fvec uvs[4]; } tex_memo[TEX_MEMO];
static uint32_t tex_memo_gen = 1;
#endif

void TexturesInit(
  tex_create_callback_t create,
  tex_delete_callback_t delete,
  tex_subimage_callback_t subimage,
  int max_texture_size) {
  tex_atlas *atlas;
  dim2 shared_dim;
  uint32_t w;
  uint8_t *data;
  int idx, i, j;

  cache.create = create;
  cache.delete = delete;
  cache.subimage = subimage;
  memset(cache.table, 0, sizeof(cache.table));
#ifndef PSX
  tex_memo_gen++;
#endif
  memset(cache.eids, 0, sizeof(cache.eids));
  cache.shared_texid = -1;
  if (max_texture_size >= TEX_SHARED_HEIGHT) {
    shared_dim.w = TEX_SHARED_WIDTH;
    shared_dim.h = TEX_SHARED_HEIGHT;
    cache.shared_texid = (*cache.create)(shared_dim, 0);
  }
  data = cache.data;
  for (i=0;i<TEX_TPAGE_COUNT;i++) {
    for (j=0;j<6;j++) {
      idx = (i*6)+j;
      w = 1 << (10 - (j%3));
      atlas = &cache.atlases[idx];
      atlas->data = data;
      atlas->rect.w = w;
      atlas->rect.h = 128;
      atlas->invalid = 0;
      atlas->tpage_id = -1; /* not associated with a tpage yet...*/
      if (cache.shared_texid > 0) {
        atlas->offset.x = (j%3)*1024 - ((j%3)==2)*512;
        atlas->offset.y = i*256 + (j/3)*128;
        atlas->texid = cache.shared_texid;
      }
      else {
        atlas->offset.x = 0;
        atlas->offset.y = 0;
        atlas->texid = (*cache.create)(atlas->rect.dim, 0);
      }
      data += w*128*sizeof(uint32_t);
    }
  }
  // cache.global_count = 0;
}

void TexturesKill() {
  tex_atlas *atlas;
  int i;

  if (cache.shared_texid > 0) {
    (*cache.delete)(cache.shared_texid);
    return;
  }
  for (i=0;i<TEX_TPAGE_COUNT*6;i++) {
    atlas = &cache.atlases[i];
    (*cache.delete)(atlas->texid);
  }
}

#ifndef PSX
/* CellBandicoot (patch 63): the frames a page's slot has had its new page
   for. The RSX draws the frames before while the next ones' textures are
   written into its memory: a texture written where the RSX may still read
   other texels (the slot's old page, in the frames before it was replaced)
   waits for the RSX to finish them (c1_tex_sync, ps3_rsx.c). Any other
   write is a texture new in its place (the atlas's spot of a texture is
   fixed: no frame in flight reads it) or rewrites texels as they are (the
   rows between the changed ones): before patch 63 every write waited, the
   render thread stopped until the RSX was done with the frame before each
   time a new texture showed up (a dropped frame at 60, more of them in
   16:9, whose fill shows more of the level). */
#define TEX_FRESH_FRAMES 4
static int tex_fresh[TEX_TPAGE_COUNT];
int c1_tex_sync = 1;                 /* this write's (the subimage callback's, c1_glue.c) */
#endif

#ifdef C1_HOSTTEST
/* TEXCHECK: every cached texture against its page converted again */
static void TexCheck(void) {
  static uint32_t tmp[256*256];
  extern const uint32_t *C1R_TexP(int id, int *w);
  int i, k, x, y, bad, n = 0;
  for (i = 0; i < TEX_TPAGE_COUNT; i++) {
    tpage *tp = (tpage*)texture_pages[i].page;
    if (cache.eids[i] != texture_pages[i].eid || !tp) continue;
    for (k = 0; k < 0x8000; k++) {
      tex_cache_entry *e = &cache.table[i][k];
      rect2 r; pnt2 cl; dim2 dd; pnt2 z = {0, 0}; tex_atlas *a;
      if (!e->valid) continue;
      TextureBlock(&e->texinfo, &r, &cl);
      if (r.w > 256 || r.h > 256) continue;
      a = &cache.atlases[i*6 + e->texinfo.color_mode + (e->texinfo.semi_trans != 3 ? 3 : 0)];
      dd.w = r.w; dd.h = r.h;
      TextureCopy((uint8_t*)tp, (uint8_t*)tmp, 0, &dd, &r, &z, &cl, 1, e->texinfo.color_mode, e->texinfo.semi_trans);
      bad = 0;
      for (y = 0; y < r.h && !bad; y++) for (x = 0; x < r.w; x++)
        if (tmp[y*r.w + x] != ((uint32_t*)a->data)[(r.y + y)*a->rect.w + r.x + x]) { bad = 1; break; }
      { int mw; const uint32_t *m = C1R_TexP(a->texid, &mw);
        if (m && !bad) for (y = 0; y < r.h && !bad; y++) for (x = 0; x < r.w; x++)
          if (m[(size_t)(a->offset.y + r.y + y)*mw + a->offset.x + r.x + x] != tmp[y*r.w + x]) { bad = 2; break; } }
      if (bad && n++ < 8)
        printf("TEXCHECK f %u slot %d eid %08x mode %d st %d rect %d %d %d %d clut %d,%d uv %d: %s differs (row %d)\n",
               frames_elapsed, i, (unsigned)texture_pages[i].eid, e->texinfo.color_mode, e->texinfo.semi_trans,
               r.x, r.y, r.w, r.h, cl.x, cl.y, e->texinfo.uv_idx, bad == 1 ? "atlas" : "the RSX's copy", y - 1);
    }
  }
}
#endif

void TexturesUpdate() {
  tex_atlas *atlas;
  rect2 rect;
  int i;

  for (i=0;i<TEX_TPAGE_COUNT;i++) {
    /* clear cache entries for any texture pages that are replaced */
#ifdef C1_HOSTTEST
    if (getenv("TEXFLUSH")) { cache.eids[i] = -1; }
#endif
    if (texture_pages[i].eid == cache.eids[i]) { continue; }
    memset(cache.table[i], 0, sizeof(cache.table[i]));
#ifndef PSX
    tex_memo_gen++;
    tex_fresh[i] = TEX_FRESH_FRAMES;
#endif
    cache.eids[i] = texture_pages[i].eid;
  }
  for (i=0;i<TEX_TPAGE_COUNT*6;i++) {
    atlas = &cache.atlases[i];
    if (atlas->invalid) {
#ifndef PSX
      /* CellBandicoot: only the rows and columns that changed. The whole
         page (up to 1024x128, 512 KB) went to the RSX each time a new
         texture appeared (the wumpa and masks out of a box): a dip. */
      int y;
      if (atlas->dx1 > atlas->dx0 && atlas->dy1 > atlas->dy0) {
        { extern unsigned c1_tex_rows; c1_tex_rows += (unsigned)(atlas->dy1 - atlas->dy0); }
        c1_tex_sync = tex_fresh[i / 6] > 0;
        for (y=atlas->dy0;y<atlas->dy1;y++) {
          rect.x = atlas->offset.x + atlas->dx0; rect.y = atlas->offset.y + y;
          rect.w = atlas->dx1 - atlas->dx0; rect.h = 1;
          (*cache.subimage)(atlas->texid, rect,
            atlas->data + ((size_t)y*atlas->rect.w + atlas->dx0)*4);
        }
      }
      atlas->dx0 = atlas->dy0 = atlas->dx1 = atlas->dy1 = 0;
#else
      rect.loc=atlas->offset;rect.dim=atlas->rect.dim;
      (*cache.subimage)(atlas->texid, rect, atlas->data);
#endif
      atlas->invalid = 0;
    }
  }
#ifndef PSX
  c1_tex_sync = 1;
  for (i=0;i<TEX_TPAGE_COUNT;i++)
    if (tex_fresh[i] > 0) { tex_fresh[i]--; }
#endif
#ifdef C1_HOSTTEST
  if (getenv("TEXCHECK")) TexCheck();
#endif
}


/**
 * copies a rect of pixels inside a texture into a 32-bit color texture
 *
 * src        - source texture pixel buffer
 * sdim       - dimensions of source texture, or 0 for default
 * srect      - subrect of pixels to copy, or 0 for entire texture
 * dst        - destination texture pixel buffer
 * ddim       - dimensions of destination texture, or 0 if same as source texture
 * dloc       - location in destination at which to copy pixels, or 0 for (0,0)
 * clut       - generic; see below
 * clut_type  - see below
 * color_mode - color mode of the subrect of pixels in the source texture
 * semi_trans - semi-trans mode of the subrect of pixels in the source texture
 *
 * clut is generic and can be one of the following based on clut_type:
 *
 *   clut_type = 0 => no clut; clut = 0
 *   clut_type = 1 => clut is a pnt2* with the 2 dimensional location
 *                    of the clut in the source texture
 *   clut_type = 2 => clut is a direct pointer to clut data
 */
void TextureCopy(uint8_t *src, uint8_t *dst, dim2 *sdim, dim2 *ddim,
  rect2 *srect, pnt2 *dloc,
  void *clut, int clut_type, int color_mode, int semi_trans) {
  uint32_t palette[256], *dst32;
  uint16_t *clut_data, *src16;
  pnt2 pnt, *clut_loc;
  dim2 dim;
  rect2 rect;
  int i, idx, si, di;
  uint32_t x, y;

  src16 = (uint16_t*)src;
  dst32 = (uint32_t*)dst;
  if (!sdim) { /* use the defaults if no source dimensions specified */
    sdim = &dim;
    sdim->w = 1024 >> color_mode;
    sdim->h = 128;
  }
  if (!ddim) { ddim = sdim; }
  if (!srect) {
    srect = &rect;
    srect->x = 0; srect->y = 0;
    srect->dim = *sdim;
  }
  if (!dloc) {
    dloc = &pnt;
    dloc->x = 0; dloc->y = 0;
  }
  if (clut_type == 0) {
    clut = 0;
  }
  else if (clut_type == 1) {
    clut_loc = (pnt2*)clut;
    idx = (clut_loc->x*16)+(clut_loc->y*(sdim->w>>(2-color_mode)));
    clut_data = &src16[idx];
  }
  else if (clut_type == 2) {
    clut_data = (uint16_t*)clut;
  }
  switch (color_mode) {
  case 0:
    for (i=0;i<16;i++)
      palette[i] = pixel_5551_8888(clut_data[i], semi_trans);
    for (y=0;y<srect->h;y++) {
      for (x=0;x<srect->w;x++) {
        si = (srect->x+x)+(srect->y+y)*sdim->w;
        di = (dloc->x+x)+(dloc->y+y)*ddim->w;
        if (si%2) { idx = (src[si/2] >> 4) & 0xF; }
        else      { idx = (src[si/2] >> 0) & 0xF; }
        dst32[di] = palette[idx];
      }
    }
    break;
  case 1:
    for (i=0;i<256;i++)
      palette[i] = pixel_5551_8888(clut_data[i], semi_trans);
    for (y=0;y<srect->h;y++) {
      for (x=0;x<srect->w;x++) {
        si = (srect->x+x)+((srect->y+y)*sdim->w);
        di = (dloc->x+x)+((dloc->y+y)*ddim->w);
        dst32[di] = palette[src[si]];
      }
    }
    break;
  case 2:
    for (y=0;y<srect->h;y++) {
      for (x=0;x<srect->w;x++) {
        si = (srect->x+x)+(srect->y+y)*sdim->w;
        di = (dloc->x+x)+(dloc->y+y)*ddim->w;
        dst32[di] = pixel_5551_8888(src16[si], semi_trans);
      }
    }
    break;
  }
}

/**
 * retrieves the corresponding texture page [struct] index for a tpag eid
 */
static int TexturePageIdx(entry_ref *tpag) {
  eid_t eid;
  int i;

  if (tpag->is_eid) { eid = tpag->eid; }
  else { eid = tpag->en->eid; }
  for (i=0;i<16;i++) {
    //if (i<cache.global_count && cache.global_eids[i] == eid) { break; }
    if (texture_pages[i].eid == eid) { break; }
  }
  return i < 16 ? i : -1;
}

/**
 * retrieves the corresponding texture page for a tpag eid
 */
tpage *TexturePage(entry_ref *tpag) {
  eid_t eid;
  int idx;

  eid = tpag->is_eid ? tpag->eid : tpag->en->eid;
  idx = TexturePageIdx((entry_ref*)&eid);
  if (idx == -1) { return 0; }
  //if (idx < cache.global_count) { return cache.global_tpages[idx]; }
  return (tpage*)texture_pages[idx].page;
}

/**
 * calculates the coordinates of the block containing 
 * the texture referenced by the given texinfo
 */
void TextureBlock(texinfo *texinfo, rect2 *rect, pnt2 *clut) {
  quad28 quad;
  vec2 offs;
  int ppi;

  ppi = (2 << (2 - texinfo->color_mode));
  quad = *(quad28*)&uv_map[texinfo->uv_idx];
  offs.x = ((texinfo->segment*32)+texinfo->offs_x)*ppi;
  offs.y = texinfo->offs_y*4;
  rect->w = max3(quad.p[0].x,quad.p[1].x,quad.p[2].x)+1;
  rect->h = max3(quad.p[0].y,quad.p[1].y,quad.p[2].y)+1;
  rect->x = offs.x; /*+min4(quad.p[0].x,quad.p[1].x,quad.p[2].x,quad.p[3].x);*/
  rect->y = offs.y; /*+min4(quad.p[0].y,quad.p[1].y,quad.p[2].y,quad.p[3].y);*/
  clut->x = texinfo->clut_x;
  clut->y = texinfo->clut_y;
}

/**
 * retrieves the corresponding texture atlas for a texture page
 */
static tex_atlas *TextureAtlas(tpage *tpage, int color_mode, int semi_trans) {
  tex_atlas *atlas;
  int i, idx;

  i = TexturePageIdx((entry_ref*)&tpage->eid);
  idx = i*6 + (color_mode + (semi_trans != 3 ? 3 : 0));
  atlas = &cache.atlases[idx];
  if (atlas->tpage_id == -1)
    atlas->tpage_id = i;
  return atlas;
}

/**
 * copies a rect of pixels inside a texture page into the texture cache
 *
 * returns id of the corresponding atlas
 */
static int TextureData(tpage *tpage, rect2 rect, pnt2 clut,
  int color_mode, int semi_trans) {
  tex_atlas *atlas;
  uint8_t *data;

  atlas = TextureAtlas(tpage, color_mode, semi_trans);
  data = atlas->data;
#ifdef C1_HOSTTEST
  if (getenv("CLUTDBG")) {
    static uint16_t own[TEX_TPAGE_COUNT*6][128/4][1024/4];
    static eid_t own_eid[TEX_TPAGE_COUNT*6];
    int ai = (int)(atlas - cache.atlases), cx, cy, ck = (clut.y << 6 | clut.x) + 1, bad = 0;
    if (own_eid[ai] != tpage->eid) { memset(own[ai], 0, sizeof(own[ai])); own_eid[ai] = tpage->eid; }
    for (cy = rect.y / 4; cy < (rect.y + rect.h + 3) / 4 && cy < 32; cy++)
      for (cx = rect.x / 4; cx < (rect.x + rect.w + 3) / 4 && cx < 256; cx++) {
        if (own[ai][cy][cx] && own[ai][cy][cx] != ck) bad = own[ai][cy][cx];
        own[ai][cy][cx] = ck;
      }
    if (bad) printf("CLUT collide f %u eid %08x atlas %d mode %d rect %d %d %d %d clut %d,%d was %d,%d\n", frames_elapsed, (unsigned)tpage->eid, ai, color_mode, rect.x, rect.y, rect.w, rect.h,
                    clut.x, clut.y, (bad - 1) & 63, (bad - 1) >> 6);
  }
#endif
#ifdef C1_HOSTTEST
  if (rect.x + rect.w > atlas->rect.w || rect.y + rect.h > atlas->rect.h)
    printf("TEXOVER f %u eid %08x mode %d st %d rect %d %d %d %d (atlas %d x %d)\n", frames_elapsed, (unsigned)tpage->eid,
           color_mode, semi_trans, rect.x, rect.y, rect.w, rect.h, atlas->rect.w, atlas->rect.h);
#endif
  TextureCopy((uint8_t*)tpage, data, 0, 0, &rect, &rect.loc,
    &clut, 1, color_mode, semi_trans);
#ifndef PSX
  if (!atlas->invalid || atlas->dx1 <= atlas->dx0) {
    atlas->dx0 = rect.x; atlas->dy0 = rect.y;
    atlas->dx1 = rect.x + rect.w; atlas->dy1 = rect.y + rect.h;
  }
  else {
    if (rect.x < atlas->dx0) { atlas->dx0 = rect.x; }
    if (rect.y < atlas->dy0) { atlas->dy0 = rect.y; }
    if (rect.x + rect.w > atlas->dx1) { atlas->dx1 = rect.x + rect.w; }
    if (rect.y + rect.h > atlas->dy1) { atlas->dy1 = rect.y + rect.h; }
  }
#endif
  atlas->invalid = 1;
  return atlas->texid;
}

/**
* creates a new texture for the given texinfo
* this may require creating a parent atlas for the texture
*
* returns the id of the parent atlas
* and the uv coordinates of the texture within that atlas
*/
static int TextureNew(texinfo *texinfo, fvec (*uvs)[4]) {
  tex_atlas *atlas;
  tex_cache_entry *table, *entry;
  tpage *tpage;
  quad28 quad;
  rect2 rect;
  pnt2 clut;
  uint32_t hash;
  int i, texid;

  /* // alternative variant; avoids the large blob of precomputed uvs, but slower
  int fw, ppi;
  float page_width;
  ppi = (2 << (2 - texinfo->color_mode));
  page_width = (float)(ppi << 7);
  fw = rgninfo.uv_idx / 25;
  rect.x = ((rgninfo.segment * 32) + rgninfo.xoffs) * ppi;
  rect.y = rgninfo.offs * 4;
  rect.w = 4 << (rgninfo.uv_idx % 5);
  rect.h = 4 << ((rgninfo.uv_idx / 5) % 5);
  for (i=0;i<3;i++) {
    uvs[i].x = (rect.x+(rect.w*((pos_masks[(i<<1)+0]>>fw)&1))) / page_width;
    uvs[i].y = (rect.y+(rect.h*((pos_masks[(i<<1)+1]>>fw)&1))) / 128.0;
  }
  */
  TextureBlock(texinfo, &rect, &clut);
  quad = *(quad28*)&uv_map[texinfo->uv_idx];
  for (i=0;i<4;i++) {
    (*uvs)[i].x = rect.x+quad.p[i].x;
    (*uvs)[i].y = rect.y+quad.p[i].y;
  }
  tpage = TexturePage((entry_ref*)&texinfo->tpage);
  if (tpage == 0) { return -1; }
  atlas = TextureAtlas(tpage, texinfo->color_mode, texinfo->semi_trans);
  for (i=0;i<4;i++) {
    (*uvs)[i].x = ((*uvs)[i].x+atlas->offset.x) /
                  (cache.shared_texid>0?TEX_SHARED_WIDTH:atlas->rect.w);
    (*uvs)[i].y = ((*uvs)[i].y+atlas->offset.y) /
                  (cache.shared_texid>0?TEX_SHARED_HEIGHT:atlas->rect.h);
  }
  texid = TextureData(tpage, rect, clut,
    texinfo->color_mode, texinfo->semi_trans);
#ifdef C1_HOSTTEST
  if (getenv("TEXNEWLOG"))
    printf("TN f %u eid %08x mode %d st %d rect %d %d %d %d clut %d,%d uv %d q %d,%d %d,%d %d,%d %d,%d\n", frames_elapsed,
           (unsigned)tpage->eid, texinfo->color_mode, texinfo->semi_trans, rect.x, rect.y, rect.w, rect.h, clut.x, clut.y,
           texinfo->uv_idx, quad.p[0].x, quad.p[0].y, quad.p[1].x, quad.p[1].y, quad.p[2].x, quad.p[2].y, quad.p[3].x, quad.p[3].y);
#endif
  hash = texinfo->color_mode<<12|texinfo->segment<<10
        |texinfo->offs_x<<5|texinfo->offs_y;
  if (texinfo->semi_trans!=3) hash |= (1<<14);
  table = cache.table[atlas->tpage_id];
  for (i=hash;i<(int)(hash+TEX_CACHE_BUCKETSIZE);i++) {
    entry = &table[i%0x8000];
    if (!entry->valid) { break; }
  }
  if (i==(int)(hash+TEX_CACHE_BUCKETSIZE)) { return -1; }
  entry->valid = 1;
  entry->hash = hash;
  entry->texinfo = *texinfo;
  entry->texid = texid;
  for (i=0;i<4;i++)
    entry->uvs[i] = (*uvs)[i];
  return texid;
}

/**
* returns the id of the atlas
* which contains the texture referenced by the given texinfo
* and the uv coordinates of the texture within that atlas
*/
static int TextureLookup(texinfo *texinfo, fvec(*uvs)[4]) {
  tex_cache_entry *table, *entry;
  uint32_t hash;
  int i, idx;

  idx = TexturePageIdx((entry_ref*)&texinfo->tpage);
  if (idx == -1) { return -1; }
  hash = texinfo->color_mode<<12|texinfo->segment<<10
        |texinfo->offs_x<<5|texinfo->offs_y;
  if (texinfo->semi_trans!=3) hash |= (1<<14);
  table = cache.table[idx];
  for (i=hash;i<(int)(hash+TEX_CACHE_BUCKETSIZE);i++) {
    entry = &table[i%0x8000];
    if (!entry->valid) { return -1; }
    if (hash==entry->hash && texinfo->uv_idx==entry->texinfo.uv_idx) { break; }
  }
  if (i==(int)(hash+TEX_CACHE_BUCKETSIZE)) { return -1; }
  for (i=0;i<4;i++)
    (*uvs)[i] = entry->uvs[i];
  return entry->texid;
}

/**
* creates a new texture for the given texinfo if one does not exist
*
* returns the id of the texture's parent atlas
* and the uv coordinates of the texture within that atlas
*/

int TextureLoad(texinfo *texinfo, fvec(*uvs)[4]) {
  int texid;
#ifndef PSX
  const uint32_t *k = (const uint32_t*)texinfo;
  uint32_t h = (k[0] * 2654435761u) ^ (k[1] * 40503u) ^ (k[2] * 2246822519u);
  entry_ref *tp = (entry_ref*)&texinfo->tpage;
  eid_t eid = tp->is_eid ? tp->eid : tp->en->eid;
  int i;
  h = (h ^ (h >> 16)) & (TEX_MEMO-1);
  if (tex_memo[h].gen == tex_memo_gen && tex_memo[h].k[0] == k[0] && tex_memo[h].k[1] == k[1]
   && tex_memo[h].k[2] == k[2] && tex_memo[h].eid == eid
   && texture_pages[tex_memo[h].idx].eid == eid) {
    for (i=0;i<4;i++) { (*uvs)[i] = tex_memo[h].uvs[i]; }
    return tex_memo[h].texid;
  }
#endif
  texid = TextureLookup(texinfo, uvs);
  if (texid == -1) texid = TextureNew(texinfo, uvs);
#ifndef PSX
  if (texid != -1) {
    int idx = TexturePageIdx((entry_ref*)&texinfo->tpage);
    if (idx >= 0) {
      tex_memo[h].k[0] = k[0]; tex_memo[h].k[1] = k[1]; tex_memo[h].k[2] = k[2];
      tex_memo[h].idx = idx; tex_memo[h].eid = eid; tex_memo[h].gen = tex_memo_gen;
      tex_memo[h].texid = texid;
      for (i=0;i<4;i++) { tex_memo[h].uvs[i] = (*uvs)[i]; }
    }
  }
#endif
  return texid;
}
#ifdef C1_HOSTTEST
/* hosttest: how many texels of a texinfo's block in its atlas are not
   transparent (alpha != 0), out of how many */
int C1_TexOpaque(texinfo *ti, int *total) {
  rect2 rect; pnt2 clut; tpage *tp; tex_atlas *atlas; int x, y, n = 0;
  TextureBlock(ti, &rect, &clut);
  tp = TexturePage((entry_ref*)&ti->tpage);
  *total = rect.w * rect.h;
  if (!tp) return -1;
  atlas = TextureAtlas(tp, ti->color_mode, ti->semi_trans);
  for (y = 0; y < rect.h; y++) for (x = 0; x < rect.w; x++)
    if (atlas->data[((size_t)(rect.y + y) * atlas->rect.w + rect.x + x) * 4 + 3]) n++;
  return n;
}
#endif
