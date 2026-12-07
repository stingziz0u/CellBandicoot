/* ps3_log.h -- the log, the only diagnostic on the console.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * Like every other port: the log (USRDIR/cellbandicoot_log.txt) and every
 * test switch only exist when USRDIR/logs.txt is there.
 */

#ifndef PS3_LOG_H
#define PS3_LOG_H

#ifndef PS3_APPID
#define PS3_APPID "CRASH1PS3"
#endif
#define PS3_USRDIR "/dev_hdd0/game/" PS3_APPID "/USRDIR"

void ps3_log_init(void);
int  ps3_log_enabled(void);      /* USRDIR/logs.txt was there at start-up */
int  ps3_file_exists(const char *path);   /* stat(): PSL1GHT has no access() */
void ps3_log(const char *msg);
void ps3_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void ps3_log_shutdown(void);
/* the crash trace: a step (tag, three numbers) of thread ch (0 the game, 1
   the render thread) on game frame frame (only with logs.txt) */
void ps3_trace(int ch, int tag, int a, int b, int c, unsigned frame);

#endif /* PS3_LOG_H */
