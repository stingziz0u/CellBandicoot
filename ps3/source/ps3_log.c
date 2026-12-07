/* ps3_log.c -- the log file, only with USRDIR/logs.txt.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * On the console a failure is a black screen and back to the XMB: the log is
 * the only source. It is opened as early as possible, truncated at every
 * start (never appended: it would grow forever) and flushed on every line,
 * so a crash does not take the last line with it.
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>

#include <sys/mutex.h>
#include <sys/file.h>
#include <lv2/sysfs.h>

#include "ps3_log.h"

#ifndef PS3_PATCHLEVEL
#define PS3_PATCHLEVEL 0
#endif

static FILE *s_log = NULL;
static int s_enabled = 0;

/* More than one thread may write: one line at a time. */
static sys_mutex_t s_lmtx;
static int s_lmtx_ok = 0;

static void log_lock_init(void)
{
    sys_mutex_attr_t a;

    memset(&a, 0, sizeof(a));
    a.attr_protocol  = SYS_MUTEX_PROTOCOL_PRIO;
    a.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    a.attr_pshared   = SYS_MUTEX_ATTR_NOT_PSHARED;
    a.attr_adaptive  = SYS_MUTEX_ATTR_NOT_ADAPTIVE;
    strcpy(a.name, "c1log");
    s_lmtx_ok = (sysMutexCreate(&s_lmtx, &a) == 0);
}
#define LOG_LOCK()   do { if (s_lmtx_ok) sysMutexLock(s_lmtx, 0); } while (0)
#define LOG_UNLOCK() do { if (s_lmtx_ok) sysMutexUnlock(s_lmtx); } while (0)

int ps3_file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

void ps3_log_init(void)
{
    if (s_log || s_enabled) return;
    s_enabled = ps3_file_exists(PS3_USRDIR "/logs.txt");
    if (!s_enabled) return;

    log_lock_init();
    s_log = fopen(PS3_USRDIR "/cellbandicoot_log.txt", "w");
    if (s_log) {
        fprintf(s_log, "=== CellBandicoot log -- patch %d ===\n", PS3_PATCHLEVEL);
        fflush(s_log);
    }
}

int ps3_log_enabled(void) { return s_enabled; }

void ps3_log(const char *msg)
{
    if (!s_log) return;
    LOG_LOCK();
    fputs(msg, s_log);
    fputc('\n', s_log);
    fflush(s_log);
    LOG_UNLOCK();
}

void ps3_logf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;

    if (!s_log) return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    ps3_log(buf);
}

/* ---- the crash trace (logs.txt; the game decides when: ps3_game.h's C1TR):
 * each step of the frame as a 64-byte line into a ring of 16384 lines, one
 * file per thread (0 the game's, 1 the render thread's), written by lv2's
 * own calls one at a time: on a crash back to the XMB the console keeps
 * every line written. The line's first number orders them (the ring
 * wraps). ---- */
#define TR_LEN  64
#define TR_RECS 16384
static s32 s_tr_fd[2] = { -1, -1 };
static int s_tr_bad[2];
static unsigned s_tr_seq[2];

void ps3_trace(int ch, int tag, int a, int b, int c, unsigned frame)
{
    char rec[TR_LEN];
    u64 pos, wr;
    int n;

    if (!s_enabled || ch < 0 || ch > 1 || s_tr_bad[ch]) return;
    if (s_tr_fd[ch] < 0) {
        char path[128];
        snprintf(path, sizeof(path), PS3_USRDIR "/cellbandicoot_trace%d.txt", ch);
        if (sysLv2FsOpen(path, SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &s_tr_fd[ch], 0666, NULL, 0) != 0) {
            s_tr_bad[ch] = 1; s_tr_fd[ch] = -1;
            ps3_logf("[trace] *** %s: cannot open ***", path);
            return;
        }
        ps3_logf("[trace] %s: each step of the frame on the title's level (a ring of %d lines)", path, TR_RECS);
    }
    n = snprintf(rec, TR_LEN, "%9u %7u %c %d %d %d", s_tr_seq[ch], frame, tag, a, b, c);
    if (n < 0) n = 0;
    if (n > TR_LEN - 1) n = TR_LEN - 1;
    memset(rec + n, ' ', TR_LEN - n);
    rec[TR_LEN - 1] = '\n';
    sysLv2FsLSeek64(s_tr_fd[ch], (u64)(s_tr_seq[ch] % TR_RECS) * TR_LEN, 0, &pos);
    sysLv2FsWrite(s_tr_fd[ch], rec, TR_LEN, &wr);
    s_tr_seq[ch]++;
}

void ps3_log_shutdown(void)
{
    if (!s_log) return;
    ps3_log("=== end ===");
    fclose(s_log);
    s_log = NULL;
}
