/* ps3_game.h -- what the platform side and the game side ask of each other.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Plain C only: the game side (src/ and game/c1_glue.c) is compiled with the
 * game's headers, the platform side (source/) with PSL1GHT's, and the two
 * only meet here. The host test (hosttest/) implements the same platform
 * services on Linux, so the console and the PC reference run the same code.
 */

#ifndef PS3_GAME_H
#define PS3_GAME_H

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

/* One headless run of the game (stage 1 test mode). */
typedef struct {
    int lid;        /* level id (the NN of S00000NN.NSD, in hex on the disc) */
    int frames;     /* frames to run */
    int input;      /* 0 idle, N > 0 tap CROSS every N frames, -1 scripted walk */
    int demo;       /* 1: enter the level as from the main menu -> playback demo */
} c1_run_t;

typedef void (*c1_report_fn)(const char *line);

/* Runs the game from level run->lid for run->frames frames of a fixed 34
 * ticks, with no picture and no sound; what would be drawn is hashed.
 * report() gets one checkpoint line every `every` frames and one at the end:
 *     C <frame> lid <lid> <hash>        E <frames> lid <lid> <hash>
 * <hash> covers every frame up to that one (primitives, objects, textures).
 * verbose: one "F ..." line per frame too (host only, for debugging).
 * Returns the number of frames run. Call it once per process. */
int C1_RunHeadless(const c1_run_t *run, c1_report_fn report, int every, int verbose);

/* Runs the real game from the title screen (the platform has brought up the
 * video and the RSX backend, ps3_draw.h) until it is quit. */
int C1_RunGame(void);

/* ---- sound (game/c1_sound.c) ---- */
#define C1_AUDIO_RATE 48000
/* frames of stereo int16 at C1_AUDIO_RATE; with_music 0 leaves the music
 * voice out. Call with C1_AudioLock held. */
void C1_AudioMix(int16_t *out, int frames, int with_music);
/* The console's output (float32 stereo -1..1): C1_OUTPUT_GAIN times
 * upstream's mix, music and effects scaled apart (0..1), the peaks soft
 * clipped. Returns the peak before the clipping. Call with C1_AudioLock held. */
#define C1_OUTPUT_GAIN 12.0f
float C1_AudioMixFloat(float *out, int frames, float music_gain, float sfx_gain);
/* CellBandicoot's Options (game/c1_menu.c keeps them in USRDIR/options.cfg) */
typedef struct {
    int music, sfx;          /* 0..10 */
    int mono_sound;          /* the game's own stereo/mono */
    int filter;              /* smooth (bilinear) textures */
    int wide;                /* 16:9: the view widened, more of the world at the sides */
    int show_fps;
    int stick;               /* the left stick moves Crash too */
    int jump_circle;         /* before patch 41: jump on circle (read once into bind[]) */
    int fps60;               /* 60 fps (the extensions' fps_mode 1) */
    int res;                 /* drawn at 0: 240, 1: 480, 2: 720 lines, scaled to the screen */
    int overscan;            /* TV overscan: the picture smaller by 0..10 % */
    int wide_fov;            /* 16:9: 0 the widest view .. 10 as wide as 4:3's */
    int psx_renderer;        /* 0: GPU (the RSX transforms), 1: PSX (the CPU, as the PSX) */
    /* patch 41's Controls: the buttons (C1_BTN_*) of the game's jump, spin
       (two), HUD and pause; the stick; the vibration */
    int bind[5];
    int stick_inv_x, stick_inv_y;
    int stick_dz;            /* 0..10: the stick's dead zone, 3 = 24 of 128 */
    int stick_sens;          /* 1..10: how far it is pushed to move, 5 = half */
    int vibration;
} c1_options;
/* the bindable buttons, the Options' order (0: none) */
enum { C1_BTN_NONE, C1_BTN_CROSS, C1_BTN_CIRCLE, C1_BTN_SQUARE, C1_BTN_TRIANGLE,
       C1_BTN_L1, C1_BTN_R1, C1_BTN_L2, C1_BTN_R2, C1_BTN_START, C1_BTN_COUNT };
/* the game's actions, in bind[] */
enum { C1_ACT_JUMP, C1_ACT_SPIN, C1_ACT_SPIN2, C1_ACT_HUD, C1_ACT_PAUSE, C1_ACT_COUNT };
#define C1_RES_240 0
#define C1_RES_480 1
#define C1_RES_720 2
/* the Options' 60 fps (c1_menu.c), for GLUpdate */
int C1_MenuFps60(void);
int C1_MenuWide(void);
int C1_MenuWideFov(void);
int C1_MenuGpu(void);                        /* the renderer: 1 GPU, 0 PSX */
int C1_MenuToggleRenderer(void);             /* L3 (logs.txt): the other one; returns C1_MenuGpu() */
/* the console's side of them: audio volumes, RSX, pad (main.c) */
void C1_ApplyOptions(const c1_options *o);
/* the menus (c1_menu.c): called by GLUpdate each play-mode frame, after the
 * game's frame is drawn and before it is shown */
void C1_MenuFrame(void);
/* a title menu's panel while the screen under it fades (before the fade) */
void C1_MenuUnderlay(void);
void C1_MenuInit(void);
const char *C1_SaveDir(void);                /* USRDIR/saves */
unsigned long long C1_LocalTime(void);       /* seconds since 1970, local time */
void C1_Log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* logs.txt */
int  C1_LogOn(void);                         /* logs.txt is there */
/* the crash trace (common.h's C1TR): a line of thread ch (main.c) */
void C1_TraceWrite(int ch, int tag, int a, int b, int c, unsigned frame);
void C1_TraceRt(int on, unsigned frame);     /* the render thread's from now (ps3_rsx.c) */

/* the Options' QoL changes (c1_qol.c; c1_menu.c sets them) */
typedef struct {
    int gem_deaths;          /* the gem even after dying past a checkpoint */
    int boxes_stay;          /* boxes broken stay broken through checkpoints */
    int shadow_iat;          /* It's About Time style shadow ring */
    int buffer_jump;
    int coyote;
    int box_counter;
    int ring_colour;    /* the It's About Time ring: 0 dark (subtracted), the rest colours */
} c1_qol_t;
extern c1_qol_t c1_qol;
extern int c1_fly;                          /* USRDIR/flyingtest.txt (main.c; c1_qol.c) */
/* box subtypes the level's total leaves out (c1_qol.c) */
/* iron, iron arrow, bonus-round and 19: not in the gem total (checked
   against every level's published box count) */
#define C1_BOX_UNCOUNTED(s) ((s) == 5 || (s) == 7 || (s) == 15 || (s) == 19)
int  C1_QolBoxTotal(void);
void C1_QolFrame(int hud);                   /* each play frame (c1_glue.c) */
void C1_QolHud(void);                        /* the box counter, in the overlay */
/* the pad's motors for ms milliseconds (main.c; the Options' Vibration) */
void C1_Rumble(int small_on, int big, int ms);
void C1P_DrawTextScaled(float x, float y, const char *str, float px, float py, int r, int g, int b);

/* the audio recording (USRDIR/audiodump.txt, R3): each effect's key on goes
 * in the recording's .txt (ps3_audio.c); not with C1_AudioLock held */
void C1_AudioNote(int voice, unsigned pitch, int len, int loop_idx);
/* a line for the top of the screen (the recording's notices), or NULL */
const char *C1_Notice(void);
/* test mode: hash data the sound code builds (nothing in play mode) */
void C1_TestHash(uint32_t tag, const void *data, size_t bytes);
void C1_TestHash16(uint32_t tag, const int16_t *data, size_t count);   /* by value */

/* ---- c1_support.c (plain C, shared) ---- */

/* The test list: autotest.txt if it has entries, the default list otherwise.
 * Lines: "<lid> <frames> <input>"; lid in hex (19 = title) as in the file
 * names; input = idle | walk | tap<N> | demo. '#' starts a comment.
 * Returns the number of runs, or -1 (message in err). */
int C1_TestList(const char *datadir, const char *listfile, c1_run_t *out, int max,
                char *err, int errlen);
/* "lid 19 900 frames tap40" */
const char *C1_RunDesc(const c1_run_t *run, char *buf, int len);

/* fopen with a case-insensitive file name (the disc has S0000019.NSD, the
 * game asks for s0000019.nsd). */
FILE *C1_Fopen(const char *path, const char *mode);

/* Counts the S00000NN.NSD/.NSF pairs in <datadir>streams/; *title = 1 when
 * the title level (19) is there. */
int C1_CountLevels(const char *datadir, int *title);

/* ---- provided by the platform (source/ or hosttest/) ---- */

const char *C1_DataDir(void);  /* the folder that holds streams/, ending in '/' */
/* Once per frame, with the frames run so far and the frames of the run;
 * nonzero = stop (quit requested). */
int C1_FrameHook(int frame, int frames);

unsigned long long C1_TimeUs(void);   /* microseconds, monotonic */
void C1_SleepUs(unsigned us);
/* The pad of player 1 as the PSX reads it (pc/pad.h bits: 0x40 cross,
 * 0x800 start, 0x1000 up...); the left stick works as the d-pad. */
unsigned C1_PadRead(void);
unsigned C1_PadReadGame(void);
/* USRDIR/<name> with logs.txt there too (main.c); the USRDIR folder */
int C1_FlagFile(const char *name);
void C1_PadInject(unsigned buttons, int while_mode);   /* c1_glue.c: a press of the game's pad (pc/pad.h's bits), again while globals' mode is while_mode */
const char *C1_UsrDir(void);
void C1_RequestExit(void);                   /* back to the XMB (main.c) */
/* c1_testlv.c: unlocked.txt, testlevels.txt */
int  C1_Unlocked(void);
void C1_UnlockLevels(void);
uint32_t C1_TestLevelsPad(uint32_t game, uint32_t raw, int frame);
void C1_TestLevelsFrame(void);               /* the game's: the Options' buttons (main.c) */
/* the lock between the game thread and the audio thread */
void C1_AudioLock(void);
void C1_AudioUnlock(void);

#endif /* PS3_GAME_H */
