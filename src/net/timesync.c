#define _GNU_SOURCE
#include "timesync.h"

#include "clock.h"
#include "log.h"
#include "netup.h"
#include "sntp.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_cfgdir[512];
static pthread_t g_th;
static int g_on;
/* Stop is set from the test thread and from service_stop while svc_main reads it. */
static volatile sig_atomic_t g_stop;

#ifdef PF_TEST
static void (*g_wait_hook)(int ms);
static int g_dial_on;
static int g_dial_port;

void pf_timesync_test_wait_hook(void (*fn)(int ms)) { g_wait_hook = fn; }

void pf_timesync_test_dial(int ntp_port) {
    g_dial_on = 1;
    g_dial_port = ntp_port;
}

void pf_timesync_test_dial_clear(void) {
    g_dial_on = 0;
    g_dial_port = 0;
}

void pf_timesync_test_cancel(void) {
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
}
#endif

int pf_timesync_allowed(uid_t uid) { return uid != 0; }

int pf_timesync_wait_ms(int settled, unsigned jitter) {
    if (!settled) return 3000 + (int)(jitter % 5u) * 1000;
    return 900 * 1000 + (int)(jitter % 61u) * 1000;
}

static int svc_cancel(void) {
    return __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0;
}

static int host_ok(const char *s) {
    size_t i, n, lab = 0;
    int dots = 0;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 253) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (lab == 0) return 0;
            lab = 0;
            dots++;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-'))
            return 0;
        if (++lab > 63) return 0;
    }
    return lab > 0 && dots > 0;
}

static int token_ok(const char *s) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 63) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int name_ok(const char *s) {
    unsigned char b[4];
    if (!s || !s[0] || strlen(s) >= 128) return 0;
    if (pf_net_ipv4_literal(s, b)) return 1;
    if (host_ok(s)) return 1;
    return token_ok(s);
}

static int port_ok(const char *s, int *out) {
    long v = 0;
    size_t i;
    if (!s || s[0] < '1' || s[0] > '9') return 0;
    for (i = 0; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9' || i > 5) return 0;
        v = v * 10 + (s[i] - '0');
    }
    if (v < 1 || v > 65535) return 0;
    *out = (int)v;
    return 1;
}

typedef struct {
    char host[3][128];
    int n;
    int port;
    int have_port;
} ntp_cfg;

/* 0 missing, 1 parsed, -1 present but refused. The buffer is wiped.
   A synology.conf read can hold a password; it is not kept and not logged.
   take_port is 1 for ntp.conf. synology.conf has no ntp_port key, so a
   line of that name there is ignored and does not reject the file. */
static int read_ntp_file(const char *path, ntp_cfg *out, int take_port) {
    int fd, bad = 0;
    struct stat st;
    char *buf, *p;
    ssize_t n;
    memset(out, 0, sizeof *out);
    if (!path || !path[0]) return 0;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_mode & 077) != 0 ||
        st.st_uid != geteuid() || st.st_size < 0 || st.st_size > 4096) {
        close(fd);
        return -1;
    }
    buf = (char *)malloc((size_t)st.st_size + 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    n = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (n < 0) {
        free(buf);
        return -1;
    }
    buf[n] = 0;
    if (memchr(buf, 0, (size_t)n)) bad = 1;
    p = buf;
    while (!bad && p) {
        char *eol = strchr(p, '\n');
        char *eq;
        size_t ll;
        if (eol) *eol = 0;
        ll = strlen(p);
        if (ll && p[ll - 1] == '\r') p[--ll] = 0;
        if (p[0] && p[0] != '#') {
            eq = strchr(p, '=');
            if (eq) {
                char *val = eq + 1;
                *eq = 0;
                if (strcmp(p, "ntp") == 0) {
                    if (out->n >= 3 || !name_ok(val)) bad = 1;
                    else snprintf(out->host[out->n++], 128, "%s", val);
                } else if (take_port && strcmp(p, "ntp_port") == 0) {
                    int port = 0;
                    if (!port_ok(val, &port)) bad = 1;
                    else {
                        out->port = port;
                        out->have_port = 1;
                    }
                }
            }
        }
        p = eol ? eol + 1 : NULL;
    }
    pf_wipe(buf, (size_t)n + 1);
    free(buf);
    if (bad) return -1;
    return 1;
}

static void load_ntp(const char *dir, ntp_cfg *out) {
    char path[700];
    ntp_cfg file;
    int st, nw;
    memset(out, 0, sizeof *out);
    if (!dir || !dir[0]) return;
    nw = snprintf(path, sizeof path, "%s/ntp.conf", dir);
    if (nw < 0 || (size_t)nw >= sizeof path) return;
    st = read_ntp_file(path, &file, 1);
    if (st < 0) pf_logf("clock ntp config ignored");
    if (st == 1) *out = file;
    if (out->n > 0) return;
    nw = snprintf(path, sizeof path, "%s/secrets/synology.conf", dir);
    if (nw < 0 || (size_t)nw >= sizeof path) return;
    st = read_ntp_file(path, &file, 0);
    if (st < 0) pf_logf("clock ntp config ignored");
    if (st == 1 && file.n > 0) {
        int keep_port = out->have_port;
        int port = out->port;
        *out = file;
        if (keep_port) {
            out->port = port;
            out->have_port = 1;
        }
    }
}

static int all_literals(const ntp_cfg *c) {
    int i;
    unsigned char b[4];
    if (!c || c->n < 1) return 0;
    for (i = 0; i < c->n; i++) {
        if (!pf_net_ipv4_literal(c->host[i], b)) return 0;
    }
    return 1;
}

static int pass_once(void) {
    ntp_cfg cfg;
    pf_sntp_cfg sntp;
    const char *resolv;
    const char *hosts[3];
    char gw[16];
    int i, rc, port, have_resolv;
    if (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0) return PF_SNTP_FAIL;
    if (!pf_net_link_up()) return PF_SNTP_FAIL;
    load_ntp(g_cfgdir, &cfg);
    port = cfg.have_port ? cfg.port : 123;
#ifdef PF_TEST
    if (g_dial_on && g_dial_port > 0) port = g_dial_port;
#endif
    resolv = pf_net_resolv_path();
    have_resolv = resolv && resolv[0];
    memset(&sntp, 0, sizeof sntp);
    sntp.port = port;
    sntp.timeout_ms = 2000;
    sntp.cancel = svc_cancel;
    if (have_resolv) sntp.resolv_path = resolv;
    rc = PF_SNTP_FAIL;
    if ((have_resolv || all_literals(&cfg)) && (cfg.n > 0 || have_resolv)) {
        if (cfg.n > 0) {
            sntp.n_hosts = cfg.n > 3 ? 3 : cfg.n;
            for (i = 0; i < sntp.n_hosts; i++) {
                hosts[i] = cfg.host[i];
                sntp.hosts[i] = hosts[i];
            }
        }
        rc = pf_sntp_sync(&sntp, NULL);
    }
    if (rc != PF_SNTP_OK && rc != PF_SNTP_UNCHANGED &&
        __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0 &&
        pf_net_gateway(gw, sizeof gw) == 0 && gw[0]) {
        pf_sntp_cfg via = sntp;
        via.n_hosts = 1;
        via.hosts[0] = gw;
        via.repeats = 2;
        rc = pf_sntp_sync(&via, NULL);
    }
    return rc;
}

static void sleep_ms(int ms) {
    int down;
#ifdef PF_TEST
    if (g_wait_hook) {
        g_wait_hook(ms);
        return;
    }
#endif
    down = !pf_net_link_up();
    while (ms > 0 && __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        int slice = ms > 200 ? 200 : ms;
        poll(NULL, 0, slice);
        ms -= slice;
        if (down && pf_net_link_up()) return;
    }
}

static void *svc_main(void *arg) {
    (void)arg;
    while (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        int rc = PF_SNTP_FAIL;
        unsigned char jitter = 0;
        int settled;
        if (pf_net_link_up() && __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0)
            rc = pass_once();
        if (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0) break;
        if (pf_random(&jitter, 1) != 0) jitter = 0;
        settled = (rc == PF_SNTP_OK || rc == PF_SNTP_UNCHANGED) &&
                  pf_clock_ready() && pf_net_link_up();
        sleep_ms(pf_timesync_wait_ms(settled, jitter));
    }
    return NULL;
}

void pf_timesync_service_start(const char *config_dir) {
    if (g_on) return;
    if (!config_dir || !config_dir[0]) return;
    snprintf(g_cfgdir, sizeof g_cfgdir, "%s", config_dir);
    __atomic_store_n(&g_stop, 0, __ATOMIC_RELEASE);
    if (pthread_create(&g_th, NULL, svc_main, NULL) != 0) {
        pf_logf("clock sync thread failed");
        return;
    }
    g_on = 1;
}

void pf_timesync_service_stop(void) {
    if (!g_on) return;
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    pthread_join(g_th, NULL);
    g_on = 0;
}
