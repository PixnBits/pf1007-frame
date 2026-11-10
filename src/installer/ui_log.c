#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ui_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_t0_set;
static int g_opened;
static struct timespec g_t0;
static FILE *g_spool;
static FILE *g_persist;
static int g_spool_fd = -1;
static int g_persist_fd = -1;

static int allowed(unsigned char c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        return 1;
    }
    switch (c) {
    case '_':
    case '=':
    case '.':
    case ':':
    case ',':
    case '/':
    case ' ':
    case '-':
        return 1;
    default:
        return 0;
    }
}

static void sanitize(char *s)
{
    char *r;
    char *w;

    if (s == NULL) {
        return;
    }
    w = s;
    for (r = s; *r != 0; r++) {
        if (allowed((unsigned char)*r)) {
            *w++ = *r;
        }
    }
    *w = 0;
}

static const char *log_target(const char *envname)
{
    const char *path;

    // mutation-anchor: ui-log-path
    path = getenv(envname);
    if (path != NULL && strncmp(path, "/dev/", 5) == 0) {
        path = NULL;
    }
    // mutation-anchor: ui-log-path-end
    return path;
}

static void open_append(const char *path, FILE **fp, int *fd)
{
    if (path == NULL || path[0] == '\0') {
        return;
    }
    *fp = fopen(path, "a");
    if (*fp == NULL) {
        return;
    }
    *fd = fileno(*fp);
}

void pf_ui_log_init(void)
{
    if (g_t0_set) {
        return;
    }
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
    g_t0_set = 1;
}

static void ensure_open(void)
{
    pf_ui_log_init();
    if (g_opened) {
        return;
    }
    g_opened = 1;
    open_append(log_target("PF_TRACE_SPOOL"), &g_spool, &g_spool_fd);
    open_append(log_target("PF_UI_LOG_PERSIST"), &g_persist, &g_persist_fd);
}

static unsigned long mono_ms(void)
{
    struct timespec ts;
    long sec;
    long nsec;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    sec = ts.tv_sec - g_t0.tv_sec;
    nsec = ts.tv_nsec - g_t0.tv_nsec;
    if (nsec < 0) {
        sec--;
        nsec += 1000000000L;
    }
    if (sec < 0) {
        sec = 0;
    }
    return (unsigned long)sec * 1000ul + (unsigned long)(nsec / 1000000L);
}

static unsigned long boot_s(void)
{
#if defined(CLOCK_BOOTTIME)
    struct timespec ts;

    if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0 && ts.tv_sec >= 0) {
        return (unsigned long)ts.tv_sec;
    }
#endif
    {
        FILE *f = fopen("/proc/uptime", "r");
        double s = 0;

        if (f == NULL) {
            return 0;
        }
        if (fscanf(f, "%lf", &s) != 1 || s < 0) {
            s = 0;
        }
        fclose(f);
        return (unsigned long)s;
    }
}

void pf_ui_log(const char *event, const char *kv, int spool_fsync)
{
    char line[512];
    char ev[64];
    char extra[384];

    ensure_open();
    snprintf(ev, sizeof ev, "%s", (event != NULL && event[0] != 0) ? event : "none");
    sanitize(ev);
    if (ev[0] == 0) {
        snprintf(ev, sizeof ev, "none");
    }
    extra[0] = 0;
    if (kv != NULL && kv[0] != 0) {
        snprintf(extra, sizeof extra, "%s", kv);
        sanitize(extra);
    }
    if (extra[0] != 0) {
        snprintf(line, sizeof line, "ui t=%lu boot=%lu event=%s %s",
            mono_ms(), boot_s(), ev, extra);
    } else {
        snprintf(line, sizeof line, "ui t=%lu boot=%lu event=%s",
            mono_ms(), boot_s(), ev);
    }
    sanitize(line);
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
    if (g_spool != NULL) {
        fprintf(g_spool, "%s\n", line);
        fflush(g_spool);
        if (spool_fsync && g_spool_fd >= 0) {
            fsync(g_spool_fd);
        }
    }
    if (g_persist != NULL) {
        fprintf(g_persist, "%s\n", line);
        fflush(g_persist);
        if (g_persist_fd >= 0) {
            fsync(g_persist_fd);
        }
    }
}

void pf_ui_screen(const char *name, const char *kv)
{
    char extra[192];

    if (kv != NULL && kv[0] != 0) {
        snprintf(extra, sizeof extra, "screen=%s %s",
            (name != NULL && name[0] != 0) ? name : "none", kv);
    } else {
        snprintf(extra, sizeof extra, "screen=%s",
            (name != NULL && name[0] != 0) ? name : "none");
    }
    pf_ui_log("screen", extra, 0);
}

void pf_ui_confirm_lock(const char *state)
{
    if (state != NULL && strcmp(state, "armed") == 0) {
        pf_ui_log("confirm_lock", "state=armed ms=1000", 0);
    } else {
        pf_ui_log("confirm_lock", "state=unlocked", 0);
    }
}

void pf_ui_yes_hold(int unlocked)
{
    pf_ui_log("hold", unlocked ? "button=yes unlocked=1" : "button=yes unlocked=0", 0);
}

void pf_ui_decision(const char *value)
{
    char kv[64];

    snprintf(kv, sizeof kv, "value=%s",
        (value != NULL && value[0] != 0) ? value : "none");
    pf_ui_log("decision", kv, 1);
}

int pf_ui_guarded_click(const char *button, int armed, unsigned elapsed_ms)
{
    char kv[160];
    char btn[48];

    snprintf(btn, sizeof btn, "%s",
        (button != NULL && button[0] != 0) ? button : "none");
    sanitize(btn);
    if (btn[0] == 0) {
        snprintf(btn, sizeof btn, "none");
    }
    if (!armed) {
        snprintf(kv, sizeof kv,
            "reason=arm_guard button=%s elapsed=%u guard=500", btn, elapsed_ms);
        // mutation-anchor: ui-arm-guard-log
        pf_ui_log("click_ignored", kv, 1);
        // mutation-anchor: ui-arm-guard-log-end
        return 0;
    }
    snprintf(kv, sizeof kv, "button=%s", btn);
    pf_ui_log("click", kv, 0);
    return 1;
}

int pf_ui_yes_click(int unlocked, int yes_armed)
{
    char kv[128];

    if (unlocked && yes_armed) {
        pf_ui_log("click", "button=yes", 0);
        pf_ui_decision("install");
        return 1;
    }
    snprintf(kv, sizeof kv, "reason=%s button=yes unlocked=%d yes_armed=%d",
        unlocked ? "not_armed" : "locked", unlocked ? 1 : 0, yes_armed ? 1 : 0);
    // mutation-anchor: ui-locked-log
    pf_ui_log("click_ignored", kv, 1);
    // mutation-anchor: ui-locked-log-end
    return 0;
}

#ifdef PF_INSTALLER_TEST
int pf_ui_events_script(void)
{
    pf_ui_log_init();
    pf_ui_screen("progress", "step=ready");
    pf_ui_screen("progress", "step=pass1");
    pf_ui_screen("progress", "step=pass2");
    pf_ui_screen("progress", "step=verify");
    pf_ui_screen("progress", "step=extract");
    pf_ui_screen("consent-1", NULL);
    pf_ui_log("click", "button=next", 0);
    pf_ui_screen("consent-2", NULL);
    if (pf_ui_guarded_click("install", 0, 120) != 0) {
        return 2;
    }
    if (pf_ui_guarded_click("back", 0, 200) != 0) {
        return 2;
    }
    if (pf_ui_guarded_click("notnow", 0, 300) != 0) {
        return 2;
    }
    if (pf_ui_guarded_click("install", 1, 500) != 1) {
        return 2;
    }
    pf_ui_screen("confirm", NULL);
    pf_ui_confirm_lock("armed");
    pf_ui_yes_hold(0);
    if (pf_ui_yes_click(0, 0) != 0) {
        return 2;
    }
    pf_ui_confirm_lock("unlocked");
    pf_ui_yes_hold(1);
    if (pf_ui_yes_click(1, 1) != 1) {
        return 2;
    }
    pf_ui_screen("notnow", NULL);
    pf_ui_screen("error", "code=E-01");
    pf_ui_screen("done", NULL);
    pf_ui_screen("unavailable", NULL);
    return 0;
}
#endif
