#define _GNU_SOURCE
/* Deletes pf1007-* paths this process created via mkdtemp, mkstemp, fopen,
   mkdir, or creat. A name another process creates is not in the registry
   and is left alone. Linked into the test, asan, screenshot, and flow
   binaries. open/open64 are not wrapped: ASan interposes them.
   The make test leftover scan is tests/tmp_leak_scan.sh. This file does
   not walk a directory. */

#include "tmp_sweep.h"

#include <errno.h>
#include <ftw.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PF_TMP_CAP = 1024, PF_TMP_PATH = 384 };

static char g_paths[PF_TMP_CAP][PF_TMP_PATH];
static int g_n;
static int g_overflow;
static pid_t g_owner;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

char *__real_mkdtemp(char *template);
int __real_mkstemp(char *template);
int __real_mkostemp(char *template, int flags);
int __real_mkstemps(char *template, int suffixlen);
int __real_mkostemps(char *template, int suffixlen, int flags);
FILE *__real_fopen(const char *path, const char *mode);
int __real_mkdir(const char *path, mode_t mode);
int __real_creat(const char *path, mode_t mode);

const char *pf_tmp_root(void) {
    const char *t = getenv("TMPDIR");
    if (!t || t[0] != '/') return "/tmp";
    if (strstr(t, "..") != NULL) return "/tmp";
    return t;
}

int pf_tmp_template(char *dst, size_t n, const char *leaf) {
    const char *root;
    int wr;
    if (!dst || n == 0) return -1;
    dst[0] = 0;
    if (!leaf || !leaf[0] || strchr(leaf, '/') != NULL) return -1;
    root = pf_tmp_root();
    wr = snprintf(dst, n, "%s/%s", root, leaf);
    if (wr < 0 || (size_t)wr >= n) {
        dst[0] = 0;
        return -1;
    }
    return 0;
}

static const char *base_of(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int ours(const char *path) {
    const char *b;
    if (!path || !path[0]) return 0;
    b = base_of(path);
    return strncmp(b, "pf1007-", 7) == 0;
}

static void note(const char *path) {
    int i;
    if (!ours(path)) return;
    pthread_mutex_lock(&g_mu);
    if (g_overflow) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    for (i = 0; i < g_n; i++) {
        if (strcmp(g_paths[i], path) == 0) {
            pthread_mutex_unlock(&g_mu);
            return;
        }
    }
    if (g_n >= PF_TMP_CAP || strlen(path) >= PF_TMP_PATH) {
        /* An incomplete registry cannot tell owned paths from foreign ones. */
        g_overflow = 1;
        pthread_mutex_unlock(&g_mu);
        return;
    }
    snprintf(g_paths[g_n], PF_TMP_PATH, "%s", path);
    g_n++;
    pthread_mutex_unlock(&g_mu);
}

void pf_tmp_note(const char *path) { note(path); }

int pf_tmp_sweep_mark(void) {
    int n;
    pthread_mutex_lock(&g_mu);
    n = g_n;
    pthread_mutex_unlock(&g_mu);
    return n;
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

static void drop_range(int mark) {
    int i;
    if (g_overflow) return;
    if (mark < 0) mark = 0;
    if (mark > g_n) mark = g_n;
    for (i = mark; i < g_n; i++) {
        if (!ours(g_paths[i])) continue;
        nftw(g_paths[i], rm_cb, 16, FTW_DEPTH | FTW_PHYS);
        g_paths[i][0] = 0;
    }
    if (mark == 0) {
        g_n = 0;
        return;
    }
    /* Keep the prefix. Collapse holes only when the tail was cleared. */
    g_n = mark;
}

void pf_tmp_sweep_since(int mark) {
    if (getpid() != g_owner && g_owner != 0) return;
    pthread_mutex_lock(&g_mu);
    drop_range(mark);
    pthread_mutex_unlock(&g_mu);
}

void pf_tmp_sweep_run(void) {
    if (g_owner != 0 && getpid() != g_owner) return;
    pthread_mutex_lock(&g_mu);
    drop_range(0);
    pthread_mutex_unlock(&g_mu);
}

char *__wrap_mkdtemp(char *template) {
    char *r = __real_mkdtemp(template);
    if (r) note(r);
    return r;
}

int __wrap_mkstemp(char *template) {
    int fd = __real_mkstemp(template);
    if (fd >= 0 && template) note(template);
    return fd;
}

int __wrap_mkostemp(char *template, int flags) {
    int fd = __real_mkostemp(template, flags);
    if (fd >= 0 && template) note(template);
    return fd;
}

int __wrap_mkstemps(char *template, int suffixlen) {
    int fd = __real_mkstemps(template, suffixlen);
    if (fd >= 0 && template) note(template);
    return fd;
}

int __wrap_mkostemps(char *template, int suffixlen, int flags) {
    int fd = __real_mkostemps(template, suffixlen, flags);
    if (fd >= 0 && template) note(template);
    return fd;
}

FILE *__wrap_fopen(const char *path, const char *mode) {
    FILE *f = __real_fopen(path, mode);
    if (f && path && mode && strpbrk(mode, "wa+")) note(path);
    return f;
}

int __wrap_mkdir(const char *path, mode_t mode) {
    int rc = __real_mkdir(path, mode);
    if (rc == 0) note(path);
    return rc;
}

int __wrap_creat(const char *path, mode_t mode) {
    int fd = __real_creat(path, mode);
    if (fd >= 0) note(path);
    return fd;
}

__attribute__((constructor)) static void pf_tmp_sweep_init(void) {
    g_owner = getpid();
    atexit(pf_tmp_sweep_run);
}
