/* c1_support.c -- test list and file helpers shared by the console and the
 * host test. Plain C (no game headers, no PSL1GHT).
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <dirent.h>

#include "ps3_game.h"

#define LID_TITLE 0x19

/* Levels with playback demos (PBAK entries) on the NTSC-U disc. */
static const int demo_lids[] = { 0x0A, 0x0C, 0x0E, 0x0F, 0x12, 0x1C, 0x1D, 0x20, 0x29 };

/* Levels left out of the default list: 04 does not load in the upstream
 * PC build either (its NSD has another layout). */
static int skip_default(int lid) { return lid == 0x04; }

static int has_file(const char *datadir, int lid, const char *ext)
{
    char path[512];
    FILE *f;

    snprintf(path, sizeof(path), "%sstreams/S%07X.%s", datadir, lid, ext);
    f = C1_Fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int level_present(const char *datadir, int lid)
{
    return has_file(datadir, lid, "NSD") && has_file(datadir, lid, "NSF");
}

int C1_CountLevels(const char *datadir, int *title)
{
    int lid, n = 0;

    for (lid = 0; lid < 0x40; lid++)
        if (level_present(datadir, lid)) n++;
    if (title) *title = level_present(datadir, LID_TITLE);
    return n;
}

static int parse_input(const char *s, c1_run_t *r)
{
    r->input = 0;
    r->demo = 0;
    if (!strcasecmp(s, "idle")) return 0;
    if (!strcasecmp(s, "walk")) { r->input = -1; return 0; }
    if (!strcasecmp(s, "demo")) { r->demo = 1; return 0; }
    if (!strncasecmp(s, "tap", 3) && atoi(s + 3) > 1) { r->input = atoi(s + 3); return 0; }
    return -1;
}

static int read_list(const char *listfile, c1_run_t *out, int max, char *err, int errlen)
{
    char line[256], tok[3][64];
    FILE *f = fopen(listfile, "r");
    int n = 0, ln = 0;

    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *c = strchr(line, '#');
        c1_run_t r;
        int k;

        ln++;
        if (c) *c = 0;
        k = sscanf(line, "%63s %63s %63s", tok[0], tok[1], tok[2]);
        if (k <= 0) continue;
        if (k != 3 || parse_input(tok[2], &r) < 0) {
            snprintf(err, errlen, "autotest.txt line %d: expected \"<lid> <frames> idle|walk|tapN|demo\"", ln);
            fclose(f);
            return -1;
        }
        r.lid = (int)strtol(tok[0], NULL, 16);
        r.frames = atoi(tok[1]);
        if (r.lid <= 0 || r.lid >= 0x40 || r.frames <= 0) {
            snprintf(err, errlen, "autotest.txt line %d: bad level or frame count", ln);
            fclose(f);
            return -1;
        }
        if (n < max) out[n++] = r;
    }
    fclose(f);
    return n;
}

int C1_TestList(const char *datadir, const char *listfile, c1_run_t *out, int max,
                char *err, int errlen)
{
    unsigned i;
    int n, lid;

    err[0] = 0;
    n = listfile ? read_list(listfile, out, max, err, errlen) : 0;
    if (n != 0) return n;   /* the user's list, or an error */

    /* default: the title with the menu, every level walking, every demo */
    if (level_present(datadir, LID_TITLE) && n < max) {
        out[n].lid = LID_TITLE; out[n].frames = 900; out[n].input = 40; out[n].demo = 0; n++;
    }
    for (lid = 1; lid < 0x40 && n < max; lid++) {
        if (lid == LID_TITLE || skip_default(lid) || !level_present(datadir, lid)) continue;
        out[n].lid = lid; out[n].frames = 1500; out[n].input = -1; out[n].demo = 0; n++;
    }
    for (i = 0; i < sizeof(demo_lids) / sizeof(demo_lids[0]) && n < max; i++) {
        if (!level_present(datadir, demo_lids[i])) continue;
        out[n].lid = demo_lids[i]; out[n].frames = 1500; out[n].input = 0; out[n].demo = 1; n++;
    }
    if (n == 0) snprintf(err, errlen, "no S00000NN.NSD/.NSF pairs in %sstreams/", datadir);
    return n ? n : -1;
}

const char *C1_RunDesc(const c1_run_t *r, char *buf, int len)
{
    char in[16];

    if (r->demo) strcpy(in, "demo");
    else if (r->input < 0) strcpy(in, "walk");
    else if (r->input > 0) snprintf(in, sizeof(in), "tap%d", r->input);
    else strcpy(in, "idle");
    snprintf(buf, len, "lid %02X %d frames %s", r->lid, r->frames, in);
    return buf;
}

FILE *C1_Fopen(const char *path, const char *mode)
{
    char dir[512], alt[600];
    const char *base;
    FILE *f;
    DIR *d;
    struct dirent *e;
    size_t dl, i;

    f = fopen(path, mode);
    if (f || strchr(mode, 'w') || strchr(mode, 'a')) return f;

    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    dl = (size_t)(base - path);
    if (dl >= sizeof(dir)) return NULL;
    memcpy(dir, path, dl);
    dir[dl] = 0;

    /* the usual two spellings first, then a scan of the folder */
    snprintf(alt, sizeof(alt), "%s%s", dir, base);
    for (i = dl; alt[i]; i++) alt[i] = (char)toupper((unsigned char)alt[i]);
    if ((f = fopen(alt, mode))) return f;
    for (i = dl; alt[i]; i++) alt[i] = (char)tolower((unsigned char)alt[i]);
    if ((f = fopen(alt, mode))) return f;

    d = opendir(dl ? dir : ".");
    if (!d) return NULL;
    while ((e = readdir(d)) != NULL) {
        if (!strcasecmp(e->d_name, base)) {
            snprintf(alt, sizeof(alt), "%s%s", dir, e->d_name);
            f = fopen(alt, mode);
            break;
        }
    }
    closedir(d);
    return f;
}
