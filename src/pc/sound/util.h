#ifndef _UTIL_H_
#define _UTIL_H_

#include "common.h"

extern size_t ADPCMToPCM16(uint8_t *adpcm, size_t size, uint8_t *pcm, int *loop);

extern size_t VabToSf2(uint8_t *vab, uint8_t *sf2);
extern size_t SeqToMid(uint8_t *seq, uint8_t *mid, size_t *seq_size);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
extern void VabToNative(uint8_t *vab);
#endif

#endif /* _UTIL_H_ */
