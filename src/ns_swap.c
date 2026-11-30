#include "ns_swap.h"

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#include "ns.h"
#include "formats/zdat.h"
#include "formats/pbak.h"
#include <stddef.h>

static uint8_t *mem;
static uint32_t mem_size;
static uint8_t *done_map; /* one bit per halfword */

static int Claim(uint8_t *p, int halves) {
  uint32_t i;
  int k;
  if (!mem) { return 1; } /* nsd, swapped once by its loader */
  if (p < mem || p + halves*2 > mem + mem_size) {
    printf("ns_swap: %p outside page memory\n", (void*)p);
    return 0;
  }
  i = (uint32_t)(p - mem) >> 1;
  if (done_map[i>>3] & (1 << (i&7))) { return 0; }
  for (k=0;k<halves;k++,i++) { done_map[i>>3] |= 1 << (i&7); }
  return 1;
}

void NSSwap16(void *ptr, int count) {
  uint8_t *p = ptr, t;
  for (;count>0;count--,p+=2) {
    if (!Claim(p, 1)) { continue; }
    t=p[0]; p[0]=p[1]; p[1]=t;
  }
}

void NSSwap32(void *ptr, int count) {
  uint8_t *p = ptr, t;
  for (;count>0;count--,p+=4) {
    if (!Claim(p, 2)) { continue; }
    t=p[0]; p[0]=p[3]; p[3]=t;
    t=p[1]; p[1]=p[2]; p[2]=t;
  }
}

#define R32(p) (*(uint32_t*)(p))
#define R16(p) (*(uint16_t*)(p))

void NSSwapNsd(void *nsd_p) {
  uint8_t *p = nsd_p;
  uint32_t pte_count;
  int head = 256 + 8 + 64; /* buckets, counts and sizes, compressed offsets */

  mem = 0;
  NSSwap32(p, head);
  pte_count = R32(p + 257*4);
  p += head*4;
  NSSwap32(p, pte_count*2);
  p += pte_count*8;
  NSSwap32(p, 5 + 64 + 1); /* ldat header, exec map, fov */
}

/* gool_colors / light matrices and plain halfword runs */
static void Run16(uint8_t *p, uint8_t *end) { if (end > p) NSSwap16(p, (end-p)/2); }
static void Run32(uint8_t *p, uint8_t *end) { if (end > p) NSSwap32(p, (end-p)/4); }

static void SwapEntity(uint8_t *p, uint8_t *end) {
  NSSwap32(p, 1);          /* parent zone */
  NSSwap16(p+4, 7);        /* spawn flags, group, id, path length, rot */
  Run16(p+20, end);        /* type and subtype are bytes at 18 */
}

static void SwapZone(uint8_t **it, int count) {
  zone_header *h;
  uint8_t *p = it[0];
  uint32_t i, path_end, first_color;

  first_color = offsetof(zone_header, sky_color);
  NSSwap32(p, first_color/4);
  Run16(p + offsetof(zone_header, object_colors), it[1]);
  NSSwap32(it[1], 7);
  Run16(it[1] + 28, it[2]);
  h = (zone_header*)p;
  path_end = h->paths_idx + h->path_count;
  for (i=h->paths_idx;i<path_end && i<(uint32_t)count;i++) {
    p = it[i];
    NSSwap32(p, 3);
    Run16(p + offsetof(zone_path, length), it[i+1]);
  }
  for (i=path_end;i<(uint32_t)count;i++)
    SwapEntity(it[i], it[i+1]);
}

static void SwapEntry(uint8_t *e) {
  uint32_t type, n, i, count;
  uint8_t *it[1024];
  uint8_t *p;

  NSSwap32(e, 4);
  type = R32(e+8);
  n = R32(e+12);
  if (n > 1023) { printf("ns_swap: entry with %u items\n", (unsigned)n); return; }
  NSSwap32(e+16, n+1);
  for (i=0;i<=n;i++)
    it[i] = e + R32(e+16+i*4);
  switch (type) {
  case 1: case 20: /* svtx, cvtx frames: 14 word header, byte vertices */
    for (i=0;i<n;i++) NSSwap32(it[i], 14);
    break;
  case 2: /* tgeo: texinfos are swapped on use */
    NSSwap32(it[0], 5);
    Run16(it[1], it[2]);
    break;
  case 3: /* wgeo: texinfos are swapped on use */
    NSSwap32(it[0], 16);
    Run32(it[1], it[2]);
    p = it[2];
    count = R32(it[0] + 16); /* vert count */
    for (i=0;i<count;i++,p+=8) NSSwap16(p+4, 2);
    if (n > 3) Run16(it[3], it[4]);   /* poly id list (GfxAnimMapPaths) */
    break;
  case 4: /* slst */
    for (i=0;i<n;i++) Run16(it[i], it[i+1]);
    break;
  case 7:
    SwapZone(it, n);
    break;
  case 11: /* gool: header, code, data, state maps, states; anims swapped on use */
    if (n > 0) Run32(it[0], it[1]);
    if (n > 1) Run32(it[1], it[2]);
    if (n > 2) Run32(it[2], it[3]);
    if (n > 3) Run16(it[3], it[4]);
    if (n > 4) {
      for (p=it[4];p+16<=it[5];p+=16) {
        NSSwap32(p, 2);
        NSSwap16(p+8, 4);
      }
    }
    break;
  case 13: /* midi: header only, vab/sep belong to the audio backend */
    Run32(it[0], it[1]);
    break;
  case 14: /* inst */
    NSSwap32(it[0], 2);
    break;
  case 15: /* imag tiles */
    for (i=0;i<n;i++) NSSwap32(it[i], 1);
    break;
  case 17: /* mdat */
    Run32(it[0], it[1]);
    count = R32(it[0] + 12); /* entity count */
    for (i=0;i<count && i+2<n;i++) SwapEntity(it[2+i], it[3+i]);
    break;
  case 19: { /* pbak: header and savestate words, spawn halfwords, spawns, then input frames */
    size_t sp = offsetof(pbak_header, savestate) + offsetof(level_state, level_spawns);
    size_t sp2 = offsetof(pbak_header, savestate) + offsetof(level_state, spawns);
    Run32(it[0], it[0] + sp);
    Run16(it[0] + sp, it[0] + sp2);
    Run32(it[0] + sp2, it[1]);
    break;
  }
  case 12: case 18: /* adpcm; cluts are converted when read */
    break;
  default:
    printf("ns_swap: entry type %u not handled\n", (unsigned)type);
  }
}

void NSSwapPages(void *pagemem, int page_count) {
  uint8_t *p;
  uint32_t i, ii, n;

  mem = pagemem;
  mem_size = page_count * PAGE_SIZE;
  free(done_map);
  done_map = calloc(1, mem_size/16);
  for (i=0;i<(uint32_t)page_count;i++) {
    p = mem + i*PAGE_SIZE;
    NSSwap16(p, 2);
    NSSwap32(p+4, 3);
    if (R16(p+2) == 1) { continue; } /* texture page: pixels stay as on disc */
    n = R32(p+8);
    NSSwap32(p+16, n+1);
    for (ii=0;ii<n;ii++)
      SwapEntry(p + R32(p+16+ii*4));
  }
}
#endif
