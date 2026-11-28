/*
 * big-endian support: level data (NSD/NSF) is little-endian on disc.
 * words are swapped in place, once; a bitmap over the page memory records
 * what was already done, so lazy callers can ask again safely.
 */
#ifndef _NS_SWAP_H_
#define _NS_SWAP_H_

#include "common.h"

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
extern void NSSwapNsd(void *nsd);
extern void NSSwapPages(void *pagemem, int page_count);
extern void NSSwap16(void *p, int count);
extern void NSSwap32(void *p, int count);
#define LE16(v) __builtin_bswap16(v)
#else
#define NSSwapNsd(n)       ((void)0)
#define NSSwapPages(p,c)   ((void)0)
#define NSSwap16(p,c)      ((void)0)
#define NSSwap32(p,c)      ((void)0)
#define LE16(v) (v)
#endif

#endif /* _NS_SWAP_H_ */
