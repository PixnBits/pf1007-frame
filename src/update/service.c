#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "service.h"

#include "fetch.h"
#include "state.h"
#include "src/net/clock.h"
#include "src/net/netjob.h"
#include "src/net/netup.h"
#include "src/sources/synology.h"

#include "config.h"
#include "priv.h"
#include "ui/zone.h"

#include <time.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *k_update_dir = "/data/update";
static const char *k_floor_dir = "/data/var/lib/pf1007";
static const char *k_pubkey = "/usr/share/pf1007/update-pub.pem";
static const char *k_build = "/etc/pf1007-build";
static const char *k_cmdline = "/proc/cmdline";

static char g_update[512];
static char g_floor[512];
static char g_pubkey[512];
static char g_build[512];
static char g_cmdline[512];
static char g_resolv[512];
static char g_host[128];
static char g_repo[96];
static int g_port;
static int g_connect_ms, g_read_ms, g_man_ms, g_pay_ms;
static const char *const *g_allow;
static int (*g_restart)(void *ctx);
static void *g_restart_ctx;
static int g_paths;

static pthread_t g_th;
static int g_on;
static volatile sig_atomic_t g_stop;
static int g_check_now;
static int g_tap;
static unsigned char g_jitter[8];
static unsigned char g_installed_sha[32];
static int g_did_install;

static pthread_mutex_t g_st_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_mu = PTHREAD_MUTEX_INITIALIZER;
static pf_update_status_t g_status;
static char g_version[40];

#ifdef PF_TEST
static void (*g_wait_hook)(int ms);
static int (*g_idle_hook)(void);
static unsigned char g_jitter_force[8];
static int g_jitter_set;
enum { HIST_MAX = 32 };
static int g_hist[HIST_MAX];
static int g_hist_n;
static int g_input_age_set;
static int64_t g_input_age;

void pf_update_test_wait_hook(void (*fn)(int ms)) { g_wait_hook = fn; }
void pf_update_test_idle_hook(int (*fn)(void)) { g_idle_hook = fn; }
void pf_update_test_input_age(int64_t ms) {
    if (ms < 0) {
        g_input_age_set = 0;
        return;
    }
    g_input_age = ms;
    g_input_age_set = 1;
}
void pf_update_test_jitter(const unsigned char j[8]) {
    if (!j) {
        g_jitter_set = 0;
        return;
    }
    memcpy(g_jitter_force, j, 8);
    g_jitter_set = 1;
}
void pf_update_test_cancel(void) { __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE); }
void pf_update_test_history(int *out, int cap, int *n) {
    int i, c;
    pthread_mutex_lock(&g_st_mu);
    c = g_hist_n;
    if (c > cap) c = cap;
    for (i = 0; i < c; i++) out[i] = g_hist[i];
    if (n) *n = g_hist_n;
    pthread_mutex_unlock(&g_st_mu);
}
void pf_update_test_history_clear(void) {
    pthread_mutex_lock(&g_st_mu);
    g_hist_n = 0;
    pthread_mutex_unlock(&g_st_mu);
}
void pf_update_test_status(const pf_update_status_t *st) {
    pthread_mutex_lock(&g_st_mu);
    if (!st) memset(&g_status, 0, sizeof g_status);
    else g_status = *st;
    pthread_mutex_unlock(&g_st_mu);
}
#endif

__attribute__((weak)) int pf_app_update_idle(void) { return 1; }

__attribute__((weak)) int64_t pf_app_ms_since_input(void) { return PF_UPD_TOUCH_IDLE_MS; }

static int64_t ms_since_input(void) {
#ifdef PF_TEST
    if (g_input_age_set) return g_input_age;
#endif
    return pf_app_ms_since_input();
}

static int zone_token_ok(const char *s) {
    size_t n = 0;
    if (!s || !s[0] || s[0] == '/' || strstr(s, "..")) return 0;
    for (; s[n]; n++) {
        char c = s[n];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                 c == '_' || c == '+' || c == '/' || c == '-';
        if (!ok || n >= 63) return 0;
    }
    return n > 0;
}

static void read_zone_token(char *dst, size_t n) {
    char buf[256];
    size_t got = 0;
    char *p;
    if (!dst || n < 2) return;
    dst[0] = 0;
    if (pf_config_read("time.txt", buf, sizeof buf - 1, &got) != 0 || got >= sizeof buf) return;
    buf[got] = 0;
    p = buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t len;
        if (nl) *nl = 0;
        len = strlen(p);
        if (len && p[len - 1] == '\r') p[len - 1] = 0;
        if (strncmp(p, "zone=", 5) == 0 && zone_token_ok(p + 5)) snprintf(dst, n, "%s", p + 5);
        if (!nl) break;
        p = nl + 1;
    }
}

/* A missing zone token uses America/Phoenix, the product default. A
   non-empty unknown token stays UTC-labelled via pf_zone_local. */
static void local_hm(time_t wall, int *hour, int *min) {
    char zone[64];
    struct tm tm;
    int utc_label = 1;
    const char *use;
    read_zone_token(zone, sizeof zone);
    use = zone[0] ? zone : "America/Phoenix";
    /* mutation-anchor: window-uses-zone */
    if (pf_zone_local(use, wall, &tm, &utc_label) != 0) {
        *hour = -1;
        *min = -1;
        return;
    }
    *hour = tm.tm_hour;
    *min = tm.tm_min;
    /* mutation-anchor: window-uses-zone-end */
    (void)utc_label;
}

int pf_update_service_allowed(uid_t uid) { return uid != 0; }

static int svc_cancel(void) { return __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0; }

static int ui_idle(void) {
#ifdef PF_TEST
    if (g_idle_hook) return g_idle_hook();
#endif
    return pf_app_update_idle();
}

static void sleep_ms(int ms) {
#ifdef PF_TEST
    if (g_wait_hook) {
        if (ms < 200) ms = 200;
        g_wait_hook(ms);
        return;
    }
#endif
    if (ms < 200) ms = 200;
    while (ms > 0 && __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        int slice = ms > 200 ? 200 : ms;
        poll(NULL, 0, slice);
        ms -= slice;
        if (__atomic_load_n(&g_check_now, __ATOMIC_ACQUIRE) != 0) return;
    }
}

static void publish(int state, uint32_t build, int64_t last_check, int error) {
    pthread_mutex_lock(&g_st_mu);
    g_status.state = state;
    memcpy(g_status.version, g_version, sizeof g_status.version);
    g_status.build = build;
    g_status.last_check = last_check;
    g_status.error = error;
#ifdef PF_TEST
    if (g_hist_n < HIST_MAX) g_hist[g_hist_n++] = state;
#endif
    pthread_mutex_unlock(&g_st_mu);
}

static int copy_path(char *dst, size_t n, const char *src, const char *fallback) {
    const char *s = (src && src[0]) ? src : fallback;
    int k;
    if (!s) s = "";
    k = snprintf(dst, n, "%s", s);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static int read_slot(const char *path, char *slot) {
    char buf[512];
    int fd, i, n = 0;
    *slot = 0;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    for (;;) {
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        n += (int)r;
        if ((size_t)n >= sizeof buf - 1) break;
    }
    close(fd);
    buf[n] = 0;
    for (i = 0; i + 9 <= n; i++) {
        if ((i == 0 || buf[i - 1] == ' ' || buf[i - 1] == '\n' || buf[i - 1] == '\t') &&
            memcmp(buf + i, "pf_slot=", 8) == 0) {
            char c = buf[i + 8];
            char end = (i + 9 < n) ? buf[i + 9] : 0;
            if ((c == 'a' || c == 'b') && (end == 0 || end == ' ' || end == '\n' || end == '\t')) {
                *slot = c;
                return 0;
            }
            return -1;
        }
    }
    return -1;
}

static int flag_file(const char *name, int def) {
    char buf[8];
    size_t n = 0;
    if (pf_config_read(name, buf, sizeof buf, &n) != 0) return def;
    if (n == 2 && buf[0] == '0' && buf[1] == '\n') return 0;
    if (n == 2 && buf[0] == '1' && buf[1] == '\n') return 1;
    return def;
}

int pf_update_settings_get(pf_upd_settings *out) {
    if (!out) return -1;
    out->check_on = flag_file("update_check", 1);
    out->tap_only = flag_file("update_tap_install", 0);
    return 0;
}

int pf_update_settings_set(const pf_upd_settings *in) {
    const char *check;
    const char *tap;
    if (!in) return -1;
    if ((in->check_on != 0 && in->check_on != 1) || (in->tap_only != 0 && in->tap_only != 1))
        return -1;
    check = in->check_on ? "1\n" : "0\n";
    tap = in->tap_only ? "1\n" : "0\n";
    if (pf_config_write("update_check", check, 2, 0) != 0) return -1;
    if (pf_config_write("update_tap_install", tap, 2, 0) != 0) return -1;
    return 0;
}

static int state_paths(pf_upd_state_paths *p) {
    if (!g_paths) return -1;
    memset(p, 0, sizeof *p);
    p->update_dir = g_update;
    p->floor_dir = g_floor;
    p->build_file = g_build;
    return 0;
}

static int save_sched(const pf_upd_state *sched) {
    pf_upd_state_paths p;
    pf_upd_state fresh;
    if (state_paths(&p) != 0) return -1;
    pthread_mutex_lock(&g_state_mu);
    if (pf_upd_state_load(&p, &fresh) != 0) {
        pthread_mutex_unlock(&g_state_mu);
        return -1;
    }
    fresh.last_check_wall = sched->last_check_wall;
    fresh.last_ok_wall = sched->last_ok_wall;
    fresh.fail_count = sched->fail_count;
    fresh.next_check_mono = sched->next_check_mono;
    if (pf_upd_state_save(&p, &fresh) != 0) {
        pthread_mutex_unlock(&g_state_mu);
        return -1;
    }
    pthread_mutex_unlock(&g_state_mu);
    return 0;
}

int pf_update_clear_rollback(void) {
    pf_upd_state_paths p;
    pf_upd_state st;
    if (state_paths(&p) != 0) return -1;
    pthread_mutex_lock(&g_state_mu);
    if (pf_upd_state_load(&p, &st) != 0) {
        pthread_mutex_unlock(&g_state_mu);
        return -1;
    }
    st.rollback_notice = 0;
    if (pf_upd_state_save(&p, &st) != 0) {
        pthread_mutex_unlock(&g_state_mu);
        return -1;
    }
    pthread_mutex_unlock(&g_state_mu);
    return 0;
}

static int write_install_marker(void) {
    char path[512], staged[512];
    struct stat st;
    int fd, k;
    k = snprintf(staged, sizeof staged, "%s/staged", g_update);
    if (k < 0 || (size_t)k >= sizeof staged) return -1;
    if (lstat(staged, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    k = snprintf(path, sizeof path, "%s/INSTALL", staged);
    if (k < 0 || (size_t)k >= sizeof path) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return -1;
    if (write(fd, "1\n", 2) != 2 || fsync(fd) != 0) {
        close(fd);
        return -1;
    }
    return close(fd) == 0 ? 0 : -1;
}

static void do_install(const pf_upd_state *st) {
    publish(PF_UPD_ST_INSTALLING, st->running_build, st->last_check_wall, 0);
    if (write_install_marker() != 0) {
        publish(PF_UPD_ST_FAILED, st->running_build, st->last_check_wall, PF_UPF_IO);
        return;
    }
    if (g_restart)
        g_restart(g_restart_ctx);
    else
        (void)pf_priv_request(PF_PRIV_REBOOT, NULL);
    g_did_install = 1;
    if (st->have_manifest_sha) memcpy(g_installed_sha, st->staged_manifest_sha, 32);
    publish(PF_UPD_ST_INSTALLING, st->running_build, st->last_check_wall, 0);
}

static void on_phase(int phase, void *ctx) {
    pf_upd_state *st = (pf_upd_state *)ctx;
    if (phase == PF_UPF_PHASE_CHECK)
        publish(PF_UPD_ST_CHECKING, st->running_build, st->last_check_wall, 0);
    else if (phase == PF_UPF_PHASE_DOWNLOAD)
        publish(PF_UPD_ST_DOWNLOADING, st->running_build, st->last_check_wall, 0);
}

static int failure_code(int code) {
    switch (code) {
    case PF_UPF_HTTP:
    case PF_UPF_REDIRECT:
    case PF_UPF_NOTFOUND:
    case PF_UPF_LIMIT:
    case PF_UPF_BADSIG:
    case PF_UPF_NOKEY:
    case PF_UPF_HASH:
    case PF_UPF_SIZE:
    case PF_UPF_TRUNC:
    case PF_UPF_PARSE:
    case PF_UPF_NOFILE:
    case PF_UPF_REJECTED:
    case PF_UPF_IO:
    case PF_UPF_SPACE:
        return 1;
    default:
        return 0;
    }
}

static void reschedule(pf_upd_state *st, int failed) {
    pf_upd_sched_in in;
    pf_upd_sched_out out;
    time_t wall = pf_clock_now();
    memset(&in, 0, sizeof in);
    in.now_mono_ms = pf_mono_ms();
    in.now_wall = (int64_t)wall;
    local_hm(wall, &in.local_hour, &in.local_min);
    in.clock_trusted = pf_clock_trusted();
    in.link_up = pf_net_link_up();
    in.ui_idle = 1;
    in.settings.check_on = 1;
    in.jitter = g_jitter;
    st->last_check_wall = (int64_t)wall;
    if (!failed) {
        st->fail_count = 0;
        st->last_ok_wall = (int64_t)wall;
    } else if (st->fail_count < 1000000) {
        st->fail_count++;
    }
    st->next_check_mono = 0;
    in.state.fail_count = st->fail_count;
    in.state.last_check_wall = st->last_check_wall;
    in.state.last_ok_wall = st->last_ok_wall;
    in.state.next_check_mono = 0;
    pf_upd_sched(&in, &out);
    if (out.next_check_mono > 0)
        st->next_check_mono = out.next_check_mono;
    else if (out.interval_ms > 0)
        st->next_check_mono = in.now_mono_ms + out.interval_ms;
    else
        st->next_check_mono = in.now_mono_ms + 200;
    save_sched(st);
    if (out.wait_ms > 0)
        sleep_ms((int)out.wait_ms);
    else if (out.interval_ms > 0 && out.interval_ms <= 86400000 + 3600000)
        sleep_ms((int)out.interval_ms);
    else
        sleep_ms(200);
}

static void fill_sched(pf_upd_sched_in *in, const pf_upd_state *st, const pf_upd_settings *set) {
    time_t wall = pf_clock_now();
    int tap = __atomic_load_n(&g_tap, __ATOMIC_ACQUIRE);
    memset(in, 0, sizeof *in);
    in->now_mono_ms = pf_mono_ms();
    in->now_wall = (int64_t)wall;
    local_hm(wall, &in->local_hour, &in->local_min);
    in->ms_since_input = ms_since_input();
    in->clock_trusted = pf_clock_trusted();
    in->link_up = pf_net_link_up();
    in->sync_busy = pf_synology_pass_busy() || pf_netjob_busy();
    in->ui_idle = ui_idle();
    in->check_now = __atomic_load_n(&g_check_now, __ATOMIC_ACQUIRE);
    in->tap = tap;
    in->settings = *set;
    if (g_did_install && !tap) in->settings.tap_only = 1;
    in->state.last_check_wall = st->last_check_wall;
    in->state.last_ok_wall = st->last_ok_wall;
    in->state.fail_count = st->fail_count;
    in->state.next_check_mono = st->next_check_mono;
    in->state.staged_ready = st->staged_ready;
    if (st->have_manifest_sha) {
        memcpy(in->state.staged_manifest_hash, st->staged_manifest_sha, 32);
        in->state.have_staged_hash = 1;
    }
    in->jitter = g_jitter;
}

static void *svc_main(void *arg) {
    int hold_failed = 0;
    (void)arg;
    while (__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) == 0) {
        pf_upd_state_paths p;
        pf_upd_state st;
        pf_upd_settings set;
        pf_upd_sched_in in;
        pf_upd_sched_out out;
        char slot = 0;
        if (read_slot(g_cmdline, &slot) != 0) {
            publish(PF_UPD_ST_UNSUPPORTED, 0, 0, 0);
            sleep_ms(1000);
            continue;
        }
        if (pf_update_settings_get(&set) != 0) {
            set.check_on = 1;
            set.tap_only = 0;
        }
        if (!set.check_on && !__atomic_load_n(&g_tap, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&g_check_now, __ATOMIC_ACQUIRE)) {
            int loaded = 0;
            if (state_paths(&p) == 0) {
                pthread_mutex_lock(&g_state_mu);
                if (pf_upd_state_load(&p, &st) == 0) loaded = 1;
                pthread_mutex_unlock(&g_state_mu);
            }
            if (!loaded) {
                publish(PF_UPD_ST_DISABLED, 0, 0, 0);
            } else if (st.staged_ready) { /* off-shows-ready */
                publish(PF_UPD_ST_READY, st.running_build, st.last_check_wall, 0);
            } else if (st.rollback_notice) {
                publish(PF_UPD_ST_ROLLED_BACK, st.running_build, st.last_check_wall, 0);
            } else {
                publish(PF_UPD_ST_DISABLED, st.running_build, st.last_check_wall, 0); /* disabled-keeps-last-check */
            }
            sleep_ms(1000);
            continue;
        }
        if (state_paths(&p) != 0) {
            sleep_ms(1000);
            continue;
        }
        pthread_mutex_lock(&g_state_mu);
        if (pf_upd_state_load(&p, &st) != 0) {
            pthread_mutex_unlock(&g_state_mu);
            publish(PF_UPD_ST_FAILED, 0, 0, PF_UPF_IO);
            sleep_ms(1000);
            continue;
        }
        pthread_mutex_unlock(&g_state_mu);
        if (g_did_install && st.have_manifest_sha &&
            memcmp(g_installed_sha, st.staged_manifest_sha, 32) != 0)
            g_did_install = 0;
        fill_sched(&in, &st, &set);
        pf_upd_sched(&in, &out);
        if (out.action == PF_UPD_WAIT) {
            if (out.next_check_mono != st.next_check_mono) {
                st.next_check_mono = out.next_check_mono;
                save_sched(&st);
            }
            if (st.rollback_notice && !st.staged_ready)
                publish(PF_UPD_ST_ROLLED_BACK, st.running_build, st.last_check_wall, 0);
            else if (!hold_failed)
                publish(PF_UPD_ST_UPTODATE, st.running_build, st.last_check_wall, 0);
            sleep_ms(out.wait_ms > 0 ? (int)out.wait_ms : 200);
            continue;
        }
        if (out.action == PF_UPD_OFFER_ONLY) {
            if (g_did_install)
                publish(PF_UPD_ST_INSTALLING, st.running_build, st.last_check_wall, 0);
            else
                publish(PF_UPD_ST_READY, st.running_build, st.last_check_wall, 0);
            sleep_ms(1000);
            continue;
        }
        if (out.action == PF_UPD_INSTALL_NOW) {
            __atomic_store_n(&g_tap, 0, __ATOMIC_RELEASE);
            do_install(&st);
            sleep_ms(1000);
            continue;
        }
        if (out.action == PF_UPD_CHECK || out.action == PF_UPD_DOWNLOAD) {
            pf_upd_fetch_cfg fc;
            pf_upd_fetch_result fr;
            int manual = __atomic_exchange_n(&g_check_now, 0, __ATOMIC_ACQ_REL);
            memset(&fc, 0, sizeof fc);
            fc.update_dir = g_update;
            fc.floor_dir = g_floor;
            fc.pubkey_path = g_pubkey;
            fc.build_file = g_build;
            fc.host = g_host[0] ? g_host : NULL;
            fc.port = g_port;
            fc.allow_hosts = g_allow;
            fc.repo = g_repo[0] ? g_repo : NULL;
            fc.resolv_path = g_resolv[0] ? g_resolv : NULL;
            fc.connect_ms = g_connect_ms;
            fc.read_ms = g_read_ms;
            fc.manifest_total_ms = g_man_ms;
            fc.payload_total_ms = g_pay_ms;
            fc.target_slot = (slot == 'a') ? 'b' : 'a';
            fc.cancel = svc_cancel;
            fc.phase = on_phase;
            fc.phase_ctx = &st;
            if (pf_upd_fetch(&fc, &fr) == PF_UPF_CANCEL || svc_cancel()) break;
            if (fr.version[0] && strlen(fr.version) < sizeof g_version)
                memcpy(g_version, fr.version, strlen(fr.version) + 1);
            if (fr.code == PF_UPF_CLOCK || fr.code == PF_UPF_BUSY) {
                /* Photo sync can take the net job after the scheduler already
                   chose this check. Putting a manual check back retries it. */
                if (fr.code == PF_UPF_BUSY && manual)
                    __atomic_store_n(&g_check_now, 1, __ATOMIC_RELEASE);
                sleep_ms(1000);
                continue;
            }
            if (fr.code == PF_UPF_OK) {
                hold_failed = 0;
                publish(PF_UPD_ST_READY, fr.build, (int64_t)pf_clock_now(), 0);
                reschedule(&st, 0);
                continue;
            }
            if (fr.code == PF_UPF_OLD) {
                hold_failed = 0;
                publish(PF_UPD_ST_UPTODATE, st.running_build, (int64_t)pf_clock_now(), 0);
                reschedule(&st, 0);
                continue;
            }
            hold_failed = 1;
            publish(PF_UPD_ST_FAILED, st.running_build, (int64_t)pf_clock_now(), fr.code);
            reschedule(&st, failure_code(fr.code));
            continue;
        }
        sleep_ms(1000);
    }
    return NULL;
}

void pf_update_service_start_cfg(const char *config_dir, const pf_update_svc_cfg *cfg) {
    pf_update_svc_cfg z;
    const pf_update_svc_cfg *c;
    if (g_on) return;
    if (!config_dir || !config_dir[0]) return;
    memset(&z, 0, sizeof z);
    c = cfg ? cfg : &z;
    if (copy_path(g_update, sizeof g_update, c->update_dir, k_update_dir) != 0) return;
    if (copy_path(g_floor, sizeof g_floor, c->floor_dir, k_floor_dir) != 0) return;
    if (copy_path(g_pubkey, sizeof g_pubkey, c->pubkey_path, k_pubkey) != 0) return;
    if (copy_path(g_build, sizeof g_build, c->build_file, k_build) != 0) return;
    if (copy_path(g_cmdline, sizeof g_cmdline, c->cmdline_path, k_cmdline) != 0) return;
    if (c->resolv_path && c->resolv_path[0]) {
        if (copy_path(g_resolv, sizeof g_resolv, c->resolv_path, "") != 0) return;
    } else {
        g_resolv[0] = 0;
    }
    if (c->host && c->host[0]) {
        if (copy_path(g_host, sizeof g_host, c->host, "") != 0) return;
    } else {
        g_host[0] = 0;
    }
    if (c->repo && c->repo[0]) {
        if (copy_path(g_repo, sizeof g_repo, c->repo, "") != 0) return;
    } else {
        g_repo[0] = 0;
    }
    g_port = c->port;
    g_connect_ms = c->connect_ms;
    g_read_ms = c->read_ms;
    g_man_ms = c->manifest_total_ms;
    g_pay_ms = c->payload_total_ms;
    g_allow = c->allow_hosts;
    g_restart = c->install_reboot;
    g_restart_ctx = c->install_ctx;
    g_paths = 1;
    g_did_install = 0;
    memset(g_version, 0, sizeof g_version);
#ifdef PF_TEST
    if (g_jitter_set) memcpy(g_jitter, g_jitter_force, 8);
    else
#endif
        if (pf_random(g_jitter, sizeof g_jitter) != 0) memset(g_jitter, 0, sizeof g_jitter);
    __atomic_store_n(&g_stop, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_check_now, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_tap, 0, __ATOMIC_RELEASE);
    if (pthread_create(&g_th, NULL, svc_main, NULL) != 0) return;
    g_on = 1;
}

void pf_update_service_start(const char *config_dir) { pf_update_service_start_cfg(config_dir, NULL); }

void pf_update_service_stop(void) {
    if (!g_on) return;
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    pthread_join(g_th, NULL);
    g_on = 0;
}

__attribute__((weak)) int pf_update_dev_apply(pf_update_status_t *st) {
    (void)st;
    return 0;
}

__attribute__((weak)) int pf_update_dev_reboot_blocked(void) { return 0; }

int pf_update_status(pf_update_status_t *out) {
    if (!out) return -1;
    pthread_mutex_lock(&g_st_mu);
    *out = g_status;
    pthread_mutex_unlock(&g_st_mu);
    if (pf_update_dev_apply(out) != 0) return -1;
    return 0;
}

void pf_update_check_now(void) { __atomic_store_n(&g_check_now, 1, __ATOMIC_RELEASE); }

void pf_update_request_install(void) {
    if (pf_update_dev_reboot_blocked()) return;
    __atomic_store_n(&g_tap, 1, __ATOMIC_RELEASE);
}

int pf_update_running(char *ver, size_t n, uint32_t *build) {
    const char *path;
    if (!ver || n == 0) return -1;
    ver[0] = 0;
    if (build) *build = 0;
    path = g_paths ? g_build : k_build;
    return pf_upd_build_file_read(path, ver, n, build);
}
