/* CellBandicoot: the SPUs (ps3_spu.c). Their jobs: src/pc/gfx/c1_vtx.h
 * (PS3_Spu_Submit, PS3_Spu_Wait), source/game/c1_spu_audio.h. */
#ifndef PS3_SPU_H
#define PS3_SPU_H

#include "../../src/pc/gfx/c1_vtx.h"
#include "game/c1_spu_audio.h"

int  PS3_Spu_Init(void);        /* 0: the SPUs run; nospu.txt in USRDIR: none */
void PS3_Spu_Shutdown(void);
int  PS3_Spu_Enabled(void);
void PS3_Spu_Enable(int on);    /* Select + L3 with logs.txt (main.c) */
int  PS3_Spu_AudioMix(c1_avoice_t *v, int n, int frames, float *out);

#endif
