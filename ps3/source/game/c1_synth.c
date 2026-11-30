/* c1_synth.c -- TinySoundFont and TinyMidiLoader, compiled on their own.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Built WITHOUT -I src (Makefile, hosttest/build.sh): the game has its own
 * src/math.h, which then shadows <math.h> and defines sqrt as the game's
 * integer msqrt. tsf.h took its "old math.h" fallback, sqrtf became
 * (float)msqrt, sqrtf(0.5) = 0, and every voice's pan factors were 0: the
 * music played, silent (patch 7).
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifndef NAN
#error "<math.h> is not the C library's: build c1_synth.c without -I src"
#endif

#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_IMPLEMENTATION
#include "tml.h"
