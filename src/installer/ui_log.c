#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ui_log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PF_UI_LOG_CAP_DEFAULT 65536ul
#define PF_UI_LOG_CAP_RESERVE 4096ul
#define PF_UI_CLICK_WIN_MS 1000ul
#define PF_UI_CLICK_WIN_MAX 8
#define PF_UI_CLICK_PROC_MAX 64ul

static int g_t0_set;
static int g_opened;
static struct timespec g_t0;
static FILE *g_spool;
static FILE *g_persist;
static int g_spool_fd = -1;
static int g_persist_fd = -1;
static unsigned long g_spool_bytes;
static unsigned long g_persist_bytes;
static int g_spool_capped;
static int g_persist_capped;
static unsigned long g_ci_ts[PF_UI_CLICK_WIN_MAX];
static int g_ci_slot;
static int g_ci_have;
static unsigned long g_ci_total;
static unsigned long g_ci_dropped;
static unsigned long g_ci_drop_window;
static int g_ci_drop_window_set;
static int g_ci_emit_suppressed;
static unsigned long g_ci_emit_dropped;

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

static int path_has_dotdot(const char *path)
{
    const char *p;

    if (path == NULL) {
        return 1;
    }
    p = path;
    while (*p != 0) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) {
            if (p == path || p[-1] == '/') {
                return 1;
            }
        }
        p++;
    }
    return 0;
}

static int log_path_allowed(const char *path)
{
    static const char *const prefixes[] = {
        "/tmp/",
        "/run/",
        "/var/",
        "/mnt/",
        "/media/",
        "/report/",
        NULL
    };
    int i;

    if (path == NULL || path[0] != '/') {
        return 0;
    }
    if (path_has_dotdot(path)) {
        return 0;
    }
    for (i = 0; prefixes[i] != NULL; i++) {
        size_t n = strlen(prefixes[i]);
        if (strncmp(path, prefixes[i], n) == 0) {
            return 1;
        }
    }
#ifdef PF_INSTALLER_TEST
    {
        const char *td = getenv("TMPDIR");
        char pref[512];
        size_t n;

        if (td != NULL && td[0] == '/' && !path_has_dotdot(td)) {
            n = strlen(td);
            if (n > 0 && n < sizeof(pref) - 2) {
                memcpy(pref, td, n);
                if (pref[n - 1] != '/') {
                    pref[n++] = '/';
                }
                pref[n] = 0;
                if (strncmp(path, pref, n) == 0) {
                    return 1;
                }
            }
        }
    }
#endif
    return 0;
}

static const char *log_target(const char *envname)
{
    const char *path;

    // mutation-anchor: ui-log-path
    path = getenv(envname);
    if (path == NULL || !log_path_allowed(path)) {
        path = NULL;
    }
    // mutation-anchor: ui-log-path-end
    return path;
}

static int log_secure_open(const char *path)
{
    int fd;
    int flags = O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC;
    struct stat st;
    int extra = 0;
    int need_reg = 0;

    // mutation-anchor: ui-log-nofollow
    extra = O_NOFOLLOW;
    need_reg = 1;
    // mutation-anchor: ui-log-nofollow-end
    fd = open(path, flags | extra, 0600);
    if (fd < 0) {
        return -1;
    }
    if (need_reg) {
        if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static void open_append(const char *path, FILE **fp, int *fd)
{
    int nfd;
    FILE *f;

    if (path == NULL || path[0] == '\0') {
        return;
    }
    nfd = log_secure_open(path);
    if (nfd < 0) {
        return;
    }
    f = fdopen(nfd, "a");
    if (f == NULL) {
        close(nfd);
        return;
    }
    *fp = f;
    *fd = nfd;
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

static unsigned long log_cap_bytes(void)
{
    unsigned long cap = PF_UI_LOG_CAP_DEFAULT;

#ifdef PF_INSTALLER_TEST
    {
        const char *e = getenv("PF_UI_LOG_CAP_BYTES");
        char *end = NULL;
        unsigned long v;

        if (e != NULL && e[0] != '\0') {
            errno = 0;
            v = strtoul(e, &end, 10);
            if (errno == 0 && end != NULL && end != e && *end == '\0' && v > 0ul) {
                cap = v;
            }
        }
    }
#endif
    return cap;
}

static int log_hit_soft_cap(unsigned long written, unsigned long add, unsigned long cap)
{
    int hit = 0;

    // mutation-anchor: ui-log-cap
    if (written + add > cap) {
        hit = 1;
    }
    // mutation-anchor: ui-log-cap-end
    (void)written;
    (void)add;
    (void)cap;
    return hit;
}

static int click_ignored_should_drop(void)
{
    unsigned long now = mono_ms();
    int drop = 0;
    int i = 0;
    int in_window = 0;

    // mutation-anchor: ui-log-ratelimit
    if (g_ci_total >= PF_UI_CLICK_PROC_MAX) {
        drop = 1;
    } else {
        for (i = 0; i < g_ci_have; i++) {
            if (now >= g_ci_ts[i] && now - g_ci_ts[i] < PF_UI_CLICK_WIN_MS) {
                in_window++;
            }
        }
        if (in_window >= PF_UI_CLICK_WIN_MAX) {
            drop = 1;
        }
    }
    if (drop) {
        g_ci_dropped++;
        if (!g_ci_drop_window_set || now - g_ci_drop_window >= PF_UI_CLICK_WIN_MS) {
            g_ci_drop_window = now;
            g_ci_drop_window_set = 1;
            g_ci_emit_suppressed = 1;
            g_ci_emit_dropped = g_ci_dropped;
        }
        return 1;
    }
    g_ci_ts[g_ci_slot] = now;
    g_ci_slot = (g_ci_slot + 1) % PF_UI_CLICK_WIN_MAX;
    if (g_ci_have < PF_UI_CLICK_WIN_MAX) {
        g_ci_have++;
    }
    g_ci_total++;
    // mutation-anchor: ui-log-ratelimit-end
    (void)now;
    (void)i;
    (void)in_window;
    (void)g_ci_ts;
    (void)g_ci_slot;
    (void)g_ci_have;
    (void)g_ci_total;
    (void)g_ci_dropped;
    (void)g_ci_drop_window;
    (void)g_ci_drop_window_set;
    (void)g_ci_emit_dropped;
    return drop;
}

static void sink_fsync(int fd, int do_fsync)
{
    // mutation-anchor: ui-log-fsync
    if (do_fsync && fd >= 0) {
        fsync(fd);
    }
    // mutation-anchor: ui-log-fsync-end
    (void)fd;
    (void)do_fsync;
}

static void sink_write(FILE *fp, int fd, unsigned long *written, int *capped,
    const char *line, int is_decision, int do_fsync)
{
    unsigned long cap;
    unsigned long len;
    char capline[192];

    if (fp == NULL || line == NULL) {
        return;
    }
    cap = log_cap_bytes();
    len = (unsigned long)strlen(line) + 1ul;
    if (*capped) {
        if (!is_decision || *written >= cap + PF_UI_LOG_CAP_RESERVE) {
            return;
        }
        fprintf(fp, "%s\n", line);
        fflush(fp);
        *written += len;
        sink_fsync(fd, do_fsync);
        return;
    }
    if (log_hit_soft_cap(*written, len, cap)) {
        snprintf(capline, sizeof capline,
            "ui t=%lu boot=%lu event=log_capped bytes=%lu",
            mono_ms(), boot_s(), cap);
        sanitize(capline);
        fprintf(fp, "%s\n", capline);
        fflush(fp);
        *written += (unsigned long)strlen(capline) + 1ul;
        *capped = 1;
        if (is_decision && *written < cap + PF_UI_LOG_CAP_RESERVE) {
            fprintf(fp, "%s\n", line);
            fflush(fp);
            *written += len;
            sink_fsync(fd, do_fsync);
        }
        return;
    }
    fprintf(fp, "%s\n", line);
    fflush(fp);
    *written += len;
    sink_fsync(fd, do_fsync);
}

void pf_ui_log(const char *event, const char *kv, int spool_fsync)
{
    char line[512];
    char ev[64];
    char extra[384];
    int is_decision;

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
    if (strcmp(ev, "click_ignored") == 0) {
        if (click_ignored_should_drop()) {
            if (g_ci_emit_suppressed) {
                char skv[64];

                g_ci_emit_suppressed = 0;
                snprintf(skv, sizeof skv, "dropped=%lu", g_ci_emit_dropped);
                pf_ui_log("click_ignored_suppressed", skv, 0);
            }
            return;
        }
    }
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
    is_decision = (strcmp(ev, "decision") == 0);
    sink_write(g_spool, g_spool_fd, &g_spool_bytes, &g_spool_capped,
        line, is_decision, spool_fsync);
    sink_write(g_persist, g_persist_fd, &g_persist_bytes, &g_persist_capped,
        line, is_decision, spool_fsync);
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
        pf_ui_log("click_ignored", kv, 0);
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
    pf_ui_log("click_ignored", kv, 0);
    // mutation-anchor: ui-locked-log-end
    return 0;
}

#ifdef PF_INSTALLER_TEST
int pf_ui_spam(int n, int clicks_only)
{
    int i;

    pf_ui_log_init();
    for (i = 0; i < n; i++) {
        if (!clicks_only) {
            pf_ui_screen("progress", "step=spam");
        }
        if (pf_ui_guarded_click("install", 0, 1) != 0) {
            return 2;
        }
    }
    if (!clicks_only) {
        pf_ui_decision("install");
    }
    return 0;
}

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
