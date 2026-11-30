/* ps3_audio.h -- the audio port and its thread (ps3_audio.c).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 */

#ifndef PS3_AUDIO_H
#define PS3_AUDIO_H

int  PS3_Audio_Init(void);       /* 0 = ok; the game plays silent otherwise */
void PS3_Audio_Shutdown(void);   /* the thread is joined first */
void PS3_Audio_SetVolume(float music, float sfx);   /* 0..1 each (Options) */

/* the recording (USRDIR/audiodump.txt; R3 in main.c) */
int      PS3_Audio_RecStart(void);    /* 0 = recording */
int      PS3_Audio_RecStop(void);     /* writes USRDIR/audiodump_NNN.wav/.txt; 0 = ok */
int      PS3_Audio_Recording(void);
int      PS3_Audio_RecFull(void);     /* stopped on its own: the buffer is full */
unsigned PS3_Audio_RecSeconds(void);

#endif /* PS3_AUDIO_H */
