/* ps3_test.h -- stage 1 test mode (USRDIR/logs.txt + USRDIR/autotest.txt).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 */

#ifndef PS3_TEST_H
#define PS3_TEST_H

int  PS3_Test_Requested(void);   /* logs.txt and autotest.txt are in USRDIR */

/* Runs the next run of the list in this process, writes its checkpoints to
 * USRDIR/autotest_result.txt and starts a fresh process (RELOAD.SELF) for
 * the following one; after the last run, the summary on screen until START.
 * Returns only to shut down (quit requested, list finished, or an error). */
void PS3_Test_Step(void);

int  PS3_ExitRequested(void);     /* main.c: the PS button "Quit Game" */

/* Called by the game every frame of a run: redraws the progress screen
 * now and then. Does nothing outside a test run. */
void PS3_Test_Progress(int frame, int frames);

/* ps3_stack.S: fn(arg) on another stack (the game's, below 2 GB). */
void ps3_call_on_stack(void (*fn)(void *), void *arg, void *stack_top);

#endif /* PS3_TEST_H */
