#define _GNU_SOURCE
/* Drops /tmp/pf1007-* names this process created. Names already there at
   start are left alone. Linked into the test, asan, and screenshot binaries. */

#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The snapshot has to hold every name already in /tmp. A short cap made
   readdir stop early and the exit sweep delete a directory this process
   did not create. */
enum { PF_TMP_CAP = 4096, PF_TMP_NEW = 512, PF_TMP_NAME = 256 };

static char g_before[PF_TMP_CAP][PF_TMP_NAME];
static int g_nbefore;
static int g_overflow;

static int known(const char *name) {
    int i;
    for (i = 0; i < g_nbefore; i++) {
        if (strcmp(g_before[i], name) == 0) return 1;
    }
    return 0;
}

static void snap(void) {
    DIR *d = opendir("/tmp");
    struct dirent *de;
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        if (strncmp(de->d_name, "pf1007-", 7) != 0) continue;
        if (g_nbefore >= PF_TMP_CAP) {
            g_overflow = 1;
            break;
        }
        snprintf(g_before[g_nbefore], PF_TMP_NAME, "%s", de->d_name);
        g_nbefore++;
    }
    closedir(d);
}

static int rm_cb(const char *path, const struct stat *st, int type, struct FTW *ft) {
    (void)st;
    (void)ft;
    if (type == FTW_DP || type == FTW_D) {
        if (rmdir(path) != 0 && errno != ENOENT) return 0;
    } else {
        unlink(path);
    }
    return 0;
}

static void sweep(void) {
    char names[PF_TMP_NEW][PF_TMP_NAME];
    int n = 0;
    int i;
    DIR *d;
    struct dirent *de;
    /* An incomplete snapshot cannot tell a new name from an old one. */
    if (g_overflow) return;
    d = opendir("/tmp");
    if (!d) return;
    while ((de = readdir(d)) != NULL && n < PF_TMP_NEW) {
        if (strncmp(de->d_name, "pf1007-", 7) != 0) continue;
        if (known(de->d_name)) continue;
        snprintf(names[n], PF_TMP_NAME, "%s", de->d_name);
        n++;
    }
    closedir(d);
    for (i = 0; i < n; i++) {
        char path[PF_TMP_NAME + 8];
        snprintf(path, sizeof path, "/tmp/%s", names[i]);
        nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    }
}

__attribute__((constructor)) static void pf_tmp_sweep_init(void) {
    snap();
    atexit(sweep);
}
