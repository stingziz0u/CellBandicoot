/* ps3_audio.h -- the audio port and its thread (ps3_audio.c).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 */

#ifndef PS3_AUDIO_H
#define PS3_AUDIO_H

int  PS3_Audio_Init(void);       /* 0 = ok; the game plays silent otherwise */
void PS3_Audio_Shutdown(void);   /* the thread is joined first */
void PS3_Audio_SetVolume(float music, float sfx);   /* 0..1 each (Options) */

#endif /* PS3_AUDIO_H */
