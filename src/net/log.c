#define _GNU_SOURCE
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void (*g_hook)(const char *line, void *ud);
static void *g_ud;

void pf_log_set(void (*fn)(const char *line, void *ud), void *ud) {
    g_hook = fn;
    g_ud = ud;
}

void pf_wipe(void *p, size_t n) {
    if (!p || !n) return;
    explicit_bzero(p, n);
}

void pf_logf(const char *fmt, ...) {
    char line[384];
    va_list ap;
    int n;
    if (!fmt) return;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    line[sizeof line - 1] = 0;
    if (g_hook) g_hook(line, g_ud);
    else fprintf(stderr, "pf1007: %s\n", line);
}
