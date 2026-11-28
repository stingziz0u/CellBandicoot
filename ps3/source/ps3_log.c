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

void ps3_log_shutdown(void)
{
    if (!s_log) return;
    ps3_log("=== end ===");
    fclose(s_log);
    s_log = NULL;
}
