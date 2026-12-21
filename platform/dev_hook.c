#ifndef PF_DEV_HOOK
#error "platform/dev_hook.c is dev-build only (-DPF_DEV_HOOK). It is not part of make frame."
#endif

#define _GNU_SOURCE
#include "dev_hook.h"

#include "backend.h"
#include "config.h"
#include "prescale.h"
#include "store.h"
#include "src/update/fetch.h"
#include "src/update/service.h"

#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* used: a first-byte compare folds away at -O2 and the static is dropped,
   so strings(1) would miss the dev-build marker. */
static const char g_mark[] __attribute__((used)) = "pf1007-dev-hook";

enum {
    TEXT_CAP = 256,
    HOLD_MS_MAX = 300000,
    COORD_LIM = 10000,
    /* Starting another line, and one reply's send, each get this long.
       The send window is measured after the action returns. */
    PUMP_BUDGET_MS = 100,
    /* Complete replies in one pump. Further lines stay buffered. */
    PUMP_REPLY_CAP = 8,
    /* send() EINTR with no byte written, per reply. */
    SEND_EINTR_CAP = 8
};

static int g_listen = -1;
static int g_client = -1;
static char g_buf[1024];
static int g_len;
static char g_path[108];
static dev_t g_sock_dev;
static ino_t g_sock_ino;
static int g_sock_have;
static char g_key[8] = "up";
static void (*g_tap)(int x, int y);
static void (*g_keyfn)(const char *how);
static const char *(*g_screen)(void);
static pf_dev_hook_wifi_fn g_wifi_fn;

static char g_q[TEXT_CAP];
static int g_q_len;
static int g_q_pos;

static pf_dev_hook_hold_fn g_hold_fn;
static int g_hold_on;
static int g_hold_sent;
static int g_hold_n;
static int g_x1, g_y1, g_x2, g_y2;
static int g_hold_ms;
static int64_t g_hold_t0;

static int g_syno_on;
static int g_syno_link;
static char g_syno_file[32];
/* Seeded share, no explicit syno fault. The fetcher may still fail the file. */
static int g_seed_ok;
static int g_wifi;
static int g_conn;
static int g_conn_ms = 400;
static int g_boot_hold;
static char g_joined_ssid[33];
static char g_secured_ssid[33];
static int g_clock; /* 0 none, 1 closed, 2 night */

#ifdef PF_TEST
/* NULL uses SO_PEERCRED. A set hook is the uid the test wants checked. */
static int (*g_peer_uid_fn)(uid_t *uid);
static int g_test_sndbuf;
static int g_test_send_max;
/* Sleep at the start of exec. 0 is off. Moves the monotonic clock. */
static int g_test_exec_delay_ms;
void pf_dev_hook_test_set_peer_uid(int (*fn)(uid_t *uid)) { g_peer_uid_fn = fn; }
void pf_dev_hook_test_set_sndbuf(int bytes) { g_test_sndbuf = bytes; }
void pf_dev_hook_test_set_send_max(int bytes) { g_test_send_max = bytes; }
void pf_dev_hook_test_set_exec_delay_ms(int ms) { g_test_exec_delay_ms = ms; }

static void test_exec_delay(void) {
    struct timespec ts;
    int ms = g_test_exec_delay_ms;
    if (ms <= 0) return;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0) {
        if (errno != EINTR) return;
    }
}
#endif

/* -1 when the clock cannot be read. */
static int64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

/* Milliseconds left. 0 when the deadline has passed. -1 when the clock fails. */
static int budget_left(int64_t deadline) {
    int64_t now = mono_ms();
    int64_t left;
    if (now < 0) return -1;
    left = deadline - now;
    if (left <= 0) return 0;
    if (left > 60000) left = 60000;
    return (int)left;
}

/* 1 when this socket may run a command. */
static int peer_uid_ok(int fd) {
#ifdef PF_TEST
    if (g_peer_uid_fn) {
        uid_t uid = 0;
        if (g_peer_uid_fn(&uid) != 0) return 0;
        return uid == (uid_t)geteuid();
    }
#endif
#if defined(SO_PEERCRED)
    {
        struct ucred cred;
        socklen_t len = sizeof cred;
        memset(&cred, 0, sizeof cred);
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return 0;
        if (len < sizeof cred) return 0;
        return cred.uid == (uid_t)geteuid();
    }
#else
    (void)fd;
    return 1;
#endif
}

/* MSG_NOSIGNAL: a closed client returns EPIPE. Do not ignore SIGPIPE.
   deadline is absolute CLOCK_MONOTONIC milliseconds for this send.
   poll uses only the time still left. send EINTR does not spin forever. */
static int send_full(int fd, const char *buf, size_t n, int64_t deadline) {
    int eintr = 0;
    while (n > 0) {
        ssize_t w;
        size_t chunk;
        int left = budget_left(deadline);
        if (left <= 0) return -1;
        chunk = n;
#ifdef PF_TEST
        /* A unix stream send can accept a multi-kilobyte buffer in one
           call even after SO_SNDBUF is lowered. Tests cap the length so
           the following send hits EAGAIN and poll. */
        if (g_test_send_max > 0 && (size_t)g_test_send_max < chunk)
            chunk = (size_t)g_test_send_max;
#endif
        w = send(fd, buf, chunk, MSG_NOSIGNAL);
        if (w > 0) {
            buf += (size_t)w;
            n -= (size_t)w;
            eintr = 0;
            continue;
        }
        if (w < 0 && errno == EINTR) {
            if (++eintr > SEND_EINTR_CAP) return -1;
            continue;
        }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd;
            int pr;
            left = budget_left(deadline);
            if (left <= 0) return -1;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pr = poll(&pfd, 1, left);
            if (pr < 0 && errno == EINTR) continue;
            if (pr <= 0) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static int reply_line(int fd, const char *s, int64_t deadline) {
    char one[4096];
    size_t n;
    if (fd < 0 || !s) return -1;
    n = strlen(s);
    if (n < sizeof one) {
        if (n) memcpy(one, s, n);
        one[n] = '\n';
        return send_full(fd, one, n + 1, deadline);
    }
    if (n && send_full(fd, s, n, deadline) != 0) return -1;
    return send_full(fd, "\n", 1, deadline);
}

static void text_compact(void) {
    int n;
    if (g_q_pos <= 0) return;
    n = g_q_len - g_q_pos;
    if (n > 0) memmove(g_q, g_q + g_q_pos, (size_t)n);
    g_q_len = n > 0 ? n : 0;
    g_q_pos = 0;
}

static int text_enqueue(const char *s) {
    size_t n;
    text_compact();
    n = s ? strlen(s) : 0;
    if (n > TEXT_CAP || (size_t)g_q_len + n > TEXT_CAP) return -1;
    if (n) memcpy(g_q + g_q_len, s, n);
    g_q_len += (int)n;
    return 0;
}

int pf_dev_hook_text_pending(void) { return g_q_pos < g_q_len; }

int pf_dev_hook_text_peek(unsigned char *c) {
    if (g_q_pos >= g_q_len) return 0;
    if (c) *c = (unsigned char)g_q[g_q_pos];
    return 1;
}

void pf_dev_hook_text_pop(void) {
    if (g_q_pos >= g_q_len) return;
    g_q_pos++;
    if (g_q_pos >= g_q_len) {
        g_q_len = 0;
        g_q_pos = 0;
    }
}

uint32_t pf_dev_hook_poll_ms(void) {
    if (pf_dev_hook_text_pending() || g_hold_on) return 50;
    return 80;
}

static int config_ready(void) {
    const char *d = pf_config_dir();
    struct stat st;
    if (!d || !d[0]) return 0;
    if (stat(d, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
    return 1;
}

static int write_syno_file(const char *name) {
    char buf[384];
    int n;
    if (!name || !name[0] || !config_ready()) return -1;
    n = snprintf(buf, sizeof buf,
                 "state=%s\nbackoff_until=0\nfail_count=0\n"
                 "skip_n=0\nskip_since=0\nphoto_problem=0\n"
                 "last_ok=0\nin_progress=-1\ntotal=-1\n"
                 "syncing=0\nbad_since=0\nsync_fails=0\nunsupported=0\n",
                 name);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    return pf_config_write("synology.state", buf, (size_t)n, 1);
}

static void drop_syno_file(void) {
    if (!config_ready()) return;
    pf_config_remove("synology.state");
}

static int coord_ok(int v) { return v >= -COORD_LIM && v <= COORD_LIM; }

static const struct {
    const char *tok;
    int link;
    const char *file;
} g_syno_tab[] = {
    {"ok", BE_LINK_OK, "ok"},
    {"need_config", BE_LINK_UNREACHABLE, "need_config"},
    {"bad_config", BE_LINK_NOT_SHARE, "bad_config"},
    {"no_resolver", BE_LINK_NO_WIFI, "no_resolver"},
    {"clock_closed", BE_LINK_CLOCK, NULL},
    {"wrong_password", BE_LINK_BAD_PASSWORD, "wrong_password"},
    {"auth_failed", BE_LINK_INVALID, "auth_failed"},
    {"tls_failed", BE_LINK_CERT, "tls_failed"},
    {"unreachable", BE_LINK_UNREACHABLE, "unreachable"},
    {"cancelled", BE_LINK_UNREACHABLE, "cancelled"},
    {"fail", BE_LINK_UNREACHABLE, "fail"},
    {"not_supported", BE_LINK_UNSUPPORTED, "not_supported"},
    {"gofile", BE_LINK_NOT_SHARE, "gofile"},
    {"storage_full", BE_LINK_OK, "storage_full"},
    {"relay_down", BE_LINK_RELAY, "relay_down"},
    {"cert_invalid", BE_LINK_CERT, "tls_failed"},
    {"self_signed", BE_LINK_SELFSIGNED, "tls_failed"},
    {"selfsigned", BE_LINK_SELFSIGNED, "tls_failed"},
    {"link_expired", BE_LINK_INVALID, "auth_failed"},
    {"link_invalid", BE_LINK_INVALID, "auth_failed"},
    {"expired", BE_LINK_INVALID, "auth_failed"},
    {"no_wifi", BE_LINK_NO_WIFI, "no_resolver"},
    {"not_set", BE_LINK_CLOCK, NULL},
};

static int arm_syno(const char *tok) {
    size_t i;
    for (i = 0; i < sizeof g_syno_tab / sizeof g_syno_tab[0]; i++) {
        if (strcmp(g_syno_tab[i].tok, tok) != 0) continue;
        g_syno_on = 1;
        g_syno_link = g_syno_tab[i].link;
        if (g_syno_tab[i].file) {
            snprintf(g_syno_file, sizeof g_syno_file, "%s", g_syno_tab[i].file);
            write_syno_file(g_syno_file);
        } else {
            g_syno_file[0] = 0;
            drop_syno_file();
        }
        return 0;
    }
    return -1;
}

static int arm_wifi(const char *tok) {
    if (strcmp(tok, "down") == 0 || strcmp(tok, "no_wifi") == 0 ||
        strcmp(tok, "link_down") == 0)
        g_wifi = PF_DEV_WIFI_DOWN;
    else if (strcmp(tok, "radio") == 0 || strcmp(tok, "radio_down") == 0)
        g_wifi = PF_DEV_WIFI_RADIO;
    else if (strcmp(tok, "empty") == 0 || strcmp(tok, "none") == 0 ||
             strcmp(tok, "no_networks") == 0)
        g_wifi = PF_DEV_WIFI_EMPTY;
    else if (strcmp(tok, "open") == 0)
        g_wifi = PF_DEV_WIFI_OPEN;
    else if (strcmp(tok, "hidden") == 0)
        g_wifi = PF_DEV_WIFI_HIDDEN;
    else if (strcmp(tok, "no_dhcp") == 0 || strcmp(tok, "no_address") == 0)
        g_wifi = PF_DEV_WIFI_NO_DHCP;
    else if (strcmp(tok, "no_ntp") == 0)
        g_wifi = PF_DEV_WIFI_NO_NTP;
    else
        return -1;
    g_joined_ssid[0] = 0;
    g_secured_ssid[0] = 0;
    return 0;
}

/* Letters, digits, space, hyphen. 1–32. No quotes or newlines. */
static int joined_ssid_ok(const char *s) {
    size_t n = 0;
    if (!s || !s[0]) return 0;
    if (s[n] == ' ' || s[n] == '\t') return 0;
    for (; s[n]; n++) {
        char c = s[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == ' ' || c == '-';
        if (!ok || n >= 32) return 0;
    }
    if (n == 0 || n > 32) return 0;
    if (s[n - 1] == ' ') return 0;
    return 1;
}

static int arm_wifi_joined(const char *ssid) {
    if (!joined_ssid_ok(ssid)) return -1;
    snprintf(g_joined_ssid, sizeof g_joined_ssid, "%s", ssid);
    /* secured stays the scan row. joined only owns the enum when it does not. */
    if (g_wifi != PF_DEV_WIFI_SECURED) g_wifi = PF_DEV_WIFI_JOINED;
    return 0;
}

static int arm_wifi_secured(const char *ssid) {
    if (!joined_ssid_ok(ssid)) return -1;
    snprintf(g_secured_ssid, sizeof g_secured_ssid, "%s", ssid);
    g_wifi = PF_DEV_WIFI_SECURED;
    return 0;
}

static int arm_clock(const char *tok) {
    if (strcmp(tok, "not_set") == 0 || strcmp(tok, "closed") == 0 ||
        strcmp(tok, "clock_closed") == 0)
        g_clock = 1;
    else if (strcmp(tok, "night") == 0)
        g_clock = 2;
    else
        return -1;
    return 0;
}

static void fault_clear(void) {
    g_syno_on = 0;
    g_syno_link = 0;
    g_syno_file[0] = 0;
    g_wifi = PF_DEV_WIFI_NONE;
    g_conn = PF_DEV_CONN_OFF;
    g_conn_ms = 400;
    g_joined_ssid[0] = 0;
    g_secured_ssid[0] = 0;
    g_clock = 0;
    /* A cleared fault is "no fault". A seeded source stays healthy.
       The fake association is not a fault bit; drop it here too. */
    be_wifi_fake_reset();
    drop_syno_file();
}

int pf_dev_seed_healthy(void) { return g_seed_ok && !g_syno_on; }

/* 1 force the 20s chip, 0 force it down, -1 leave it to synology.state.
   ok and storage_full are successful links and must not raise 20s. */
int pf_dev_fault_sync_problem(void) {
    if (g_syno_on) return g_syno_link == BE_LINK_OK ? 0 : 1;
    if (g_seed_ok) return 0;
    return -1;
}

int pf_dev_fault_wifi(void) { return g_wifi; }

int pf_dev_fault_wifi_connect(void) { return g_conn; }
int pf_dev_fault_wifi_connect_ms(void) { return g_conn_ms; }

int pf_dev_boot_hold(void) { return g_boot_hold; }

int pf_dev_fault_wifi_joined(char *ssid, size_t cap) {
    if (!g_joined_ssid[0]) return 0;
    if (ssid && cap) snprintf(ssid, cap, "%s", g_joined_ssid);
    return 1;
}

int pf_dev_fault_clock_closed(void) { return g_clock == 1; }

int pf_dev_fault_clock_night(void) { return g_clock == 2; }

int pf_dev_fault_wifi_scan(char *ssid, size_t cap, int *sec, int *hidden, int *n) {
    if (g_secured_ssid[0]) {
        if (n) *n = 1;
        if (hidden) *hidden = 0;
        if (sec) *sec = BE_SEC_WPA2;
        if (ssid && cap) snprintf(ssid, cap, "%s", g_secured_ssid);
        return 1;
    }
    if (g_wifi != PF_DEV_WIFI_EMPTY && g_wifi != PF_DEV_WIFI_OPEN &&
        g_wifi != PF_DEV_WIFI_HIDDEN)
        return 0;
    if (n) *n = 0;
    if (hidden) *hidden = 0;
    if (sec) *sec = BE_SEC_OPEN;
    if (g_wifi == PF_DEV_WIFI_EMPTY) return 1;
    if (g_wifi == PF_DEV_WIFI_HIDDEN) {
        if (hidden) *hidden = 1;
        if (sec) *sec = BE_SEC_WPA2;
        if (ssid && cap) snprintf(ssid, cap, "hidden");
    } else if (ssid && cap) {
        snprintf(ssid, cap, "example-open");
    }
    if (n) *n = 1;
    return 1;
}

int pf_dev_fault_take_link(int *link) {
    if (g_clock == 1) {
        if (link) *link = BE_LINK_CLOCK;
        drop_syno_file();
        return 1;
    }
    if (!g_syno_on) {
        if (!g_seed_ok) return 0;
        if (link) *link = BE_LINK_OK;
        write_syno_file("ok");
        return 1;
    }
    if (link) *link = g_syno_link;
    if (g_syno_file[0]) write_syno_file(g_syno_file);
    else drop_syno_file();
    return 1;
}

static int token_ok(const char *s) {
    size_t n = 0;
    if (!s || !s[0]) return 0;
    for (; s[n]; n++) {
        char c = s[n];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok || n >= 32) return 0;
    }
    return 1;
}

/* The display host is *.example.invalid. The parser accepts *.quickconnect.to.
   The suffixes are the same length. */
static void rewrite_example_host(char *s) {
    static const char from[] = ".example.invalid";
    static const char to[] = ".quickconnect.to";
    char *p;
    if (!s) return;
    while ((p = strstr(s, from)) != NULL) {
        memmove(p + sizeof to - 1, p + sizeof from - 1, strlen(p + sizeof from - 1) + 1);
        memcpy(p, to, sizeof to - 1);
        p += sizeof to - 1;
    }
}

static int seed_source(const char *kind) {
    char buf[160];
    char secret[192];
    int n;
    const char *row;
    if (!config_ready()) return -1;
    if (strcmp(kind, "none") == 0) {
        g_seed_ok = 0;
        pf_config_remove("secrets/synology.conf");
        return pf_config_write("sources.txt", "", 0, 0);
    }
    if (strcmp(kind, "synology") == 0) {
        row = "smithphotos\tsynology\tSmith Photos\tphotos.example.invalid\t1\n";
        /* The row id owns the secret only when it equals the QuickConnect id. */
        n = snprintf(secret, sizeof secret,
                     "share_url=https://smithphotos.example.invalid/mo/sharing/Xk4pR2mQe\n"
                     "password=example-share-pw\n");
        if (n < 0 || (size_t)n >= sizeof secret) return -1;
        rewrite_example_host(secret);
        if (pf_config_write("sources.txt", row, strlen(row), 0) != 0) return -1;
        /* On disk this is smithphotos.quickconnect.to. The row host stays the example. */
        if (pf_config_write("secrets/synology.conf", secret, (size_t)n, 1) != 0)
            return -1;
        g_seed_ok = 1;
        write_syno_file("ok");
        return 0;
    }
    if (!token_ok(kind)) return -1;
    g_seed_ok = 0;
    n = snprintf(buf, sizeof buf, "%s\t%s\t%s\t\t1\n", kind, kind, kind);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    return pf_config_write("sources.txt", buf, (size_t)n, 0);
}

static int photo_dir_ok(const char *dir) {
    struct stat st;
    if (!dir || !dir[0]) return 0;
    if (lstat(dir, &st) != 0) return 0;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) return 0;
    if (st.st_uid != geteuid()) return 0;
    return 1;
}

/* A date or an album name selects the caption screen. F01 asserts plain 20. */
static void blank_caption_date(const char *dir) {
    char path[768];
    char buf[4096];
    FILE *f;
    size_t n;
    char *p;
    char *q;
    snprintf(path, sizeof path, "%s/one.json", dir);
    f = fopen(path, "rb");
    if (!f) return;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    if (n == 0) return;
    buf[n] = 0;
    p = strstr(buf, "\"datetime_original\":\"");
    if (!p) return;
    p += strlen("\"datetime_original\":\"");
    q = strchr(p, '"');
    if (!q || q == p) return;
    memmove(p, q, strlen(q) + 1);
    f = fopen(path, "wb");
    if (!f) return;
    fputs(buf, f);
    fclose(f);
}

static int seed_photo(void) {
    char dir[512];
    if (pf_config_resolve_photo_dir(NULL, dir, sizeof dir) != 0) return -1;
    if (!photo_dir_ok(dir)) return -1;
    if (pf_prescale_file("out/test-photos/wide.jpg", dir, "one", "") != 0) return -1;
    blank_caption_date(dir);
    return 0;
}

static int seed_firstboot(void) {
    be_prefs_t p;
    if (!config_ready()) return -1;
    if (pf_store_prefs_get(&p) != 0) pf_store_prefs_defaults(&p);
    p.setup_done = 0;
    return pf_store_prefs_set(&p);
}

static int arm_hold(int n, int x1, int y1, int x2, int y2, int ms, char *reply, size_t cap) {
    if ((n != 1 && n != 2) || !coord_ok(x1) || !coord_ok(y1) || !coord_ok(x2) ||
        !coord_ok(y2) || ms < 0 || ms > HOLD_MS_MAX) {
        snprintf(reply, cap, "err");
        return -1;
    }
    if (g_hold_on) {
        snprintf(reply, cap, "err busy");
        return -1;
    }
    g_hold_n = n;
    g_x1 = x1;
    g_y1 = y1;
    g_x2 = x2;
    g_y2 = y2;
    g_hold_ms = ms;
    g_hold_sent = 0;
    g_hold_on = 1;
    snprintf(reply, cap, "ok");
    return 0;
}

static int cmd_hold(const char *p, char *reply, size_t cap) {
    int x, y, ms;
    if (sscanf(p, "%d %d %d", &x, &y, &ms) != 3) {
        snprintf(reply, cap, "err");
        return -1;
    }
    return arm_hold(1, x, y, x, y, ms, reply, cap);
}

static int cmd_hold2(const char *p, char *reply, size_t cap) {
    int x1, y1, x2, y2, ms;
    if (sscanf(p, "%d %d %d %d %d", &x1, &y1, &x2, &y2, &ms) != 5) {
        snprintf(reply, cap, "err");
        return -1;
    }
    return arm_hold(2, x1, y1, x2, y2, ms, reply, cap);
}

static int cmd_fault(const char *p, char *reply, size_t cap) {
    char kind[16];
    char state[32];
    while (*p == ' ' || *p == '\t') p++;
    if (strcmp(p, "clear") == 0) {
        fault_clear();
        snprintf(reply, cap, "ok");
        return 0;
    }
    /* "wifi joined Smith Home" keeps the rest of the line as the SSID. */
    if (strncmp(p, "wifi joined", 11) == 0 && (p[11] == 0 || p[11] == ' ' || p[11] == '\t')) {
        const char *ssid = p + 11;
        while (*ssid == ' ' || *ssid == '\t') ssid++;
        if (arm_wifi_joined(ssid) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(reply, cap, "ok");
        return 0;
    }
    /* "wifi secured Example Net" is one visible WPA2 row. It does not clear joined. */
    if (strncmp(p, "wifi secured", 12) == 0 && (p[12] == 0 || p[12] == ' ' || p[12] == '\t')) {
        const char *ssid = p + 12;
        while (*ssid == ' ' || *ssid == '\t') ssid++;
        if (arm_wifi_secured(ssid) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(reply, cap, "ok");
        return 0;
    }
    /* "wifi connect ok" is its own mode. It does not clear scan or joined. */
    if (strncmp(p, "wifi connect", 12) == 0 &&
        (p[12] == 0 || p[12] == ' ' || p[12] == '\t')) {
        const char *mode = p + 12;
        const char *sp;
        char word[32];
        int ms = 400;
        size_t nlen;
        while (*mode == ' ' || *mode == '\t') mode++;
        sp = mode;
        while (*sp && *sp != ' ' && *sp != '\t') sp++;
        nlen = (size_t)(sp - mode);
        if (nlen == 0 || nlen >= sizeof word) {
            snprintf(reply, cap, "err");
            return -1;
        }
        memcpy(word, mode, nlen);
        word[nlen] = 0;
        while (*sp == ' ' || *sp == '\t') sp++;
        if (*sp) {
            const char *num = sp;
            long v = 0;
            if (*num < '0' || *num > '9') {
                snprintf(reply, cap, "err");
                return -1;
            }
            while (*num >= '0' && *num <= '9') {
                v = v * 10 + (*num - '0');
                if (v > 30000) {
                    snprintf(reply, cap, "err");
                    return -1;
                }
                num++;
            }
            while (*num == ' ' || *num == '\t') num++;
            if (*num) {
                snprintf(reply, cap, "err");
                return -1;
            }
            ms = (int)v;
        }
        if (strcmp(word, "ok") == 0) g_conn = PF_DEV_CONN_OK;
        else if (strcmp(word, "wrong") == 0) g_conn = PF_DEV_CONN_WRONG;
        else if (strcmp(word, "unreachable") == 0) g_conn = PF_DEV_CONN_UNREACHABLE;
        else {
            snprintf(reply, cap, "err");
            return -1;
        }
        g_conn_ms = ms;
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (sscanf(p, "%15s %31s", kind, state) != 2) {
        snprintf(reply, cap, "err");
        return -1;
    }
    if (strcmp(kind, "syno") == 0) {
        if (arm_syno(state) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
    } else if (strcmp(kind, "wifi") == 0) {
        if (arm_wifi(state) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
    } else if (strcmp(kind, "clock") == 0) {
        if (arm_clock(state) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
    } else {
        snprintf(reply, cap, "err");
        return -1;
    }
    snprintf(reply, cap, "ok");
    return 0;
}

static int cmd_seed(const char *p, char *reply, size_t cap) {
    char kind[40];
    while (*p == ' ' || *p == '\t') p++;
    if (strcmp(p, "firstboot") == 0) {
        if (seed_firstboot() != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strcmp(p, "boothold") == 0) {
        g_boot_hold = 1;
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strcmp(p, "photo") == 0) {
        if (seed_photo() != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(p, "source", 6) != 0 || (p[6] != ' ' && p[6] != '\t' && p[6] != 0)) {
        snprintf(reply, cap, "err");
        return -1;
    }
    p += 6;
    while (*p == ' ' || *p == '\t') p++;
    if (sscanf(p, "%39s", kind) != 1 || seed_source(kind) != 0) {
        snprintf(reply, cap, "err");
        return -1;
    }
    snprintf(reply, cap, "ok");
    return 0;
}

static int json_add(char *dst, size_t cap, size_t *n, const char *s) {
    size_t k = s ? strlen(s) : 0;
    if (*n + k >= cap) return -1;
    if (k) memcpy(dst + *n, s, k);
    *n += k;
    dst[*n] = 0;
    return 0;
}

static int json_esc(char *dst, size_t cap, size_t *n, const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    for (; *p; p++) {
        char b[8];
        if (*p == '"' || *p == '\\') {
            b[0] = '\\';
            b[1] = (char)*p;
            b[2] = 0;
        } else if (*p < 0x20) {
            snprintf(b, sizeof b, "\\u%04x", *p);
        } else {
            b[0] = (char)*p;
            b[1] = 0;
        }
        if (json_add(dst, cap, n, b) != 0) return -1;
    }
    return 0;
}

static int wifi_list_id(const char *id) {
    return id && (strcmp(id, "02-wifi-list") == 0 ||
                  strcmp(id, "02-wifi-list-scanning") == 0 ||
                  strcmp(id, "02-wifi-list-looking") == 0 ||
                  strcmp(id, "36-settings-wifi") == 0);
}

/* 0 when reply holds one JSON object. with_wifi adds the visible rows. */
static int query_fill(char *reply, size_t cap, const char *screen, const char *key,
                      int with_wifi) {
    size_t n = 0;
    if (!reply || cap < 2) return -1;
    reply[0] = 0;
    if (json_add(reply, cap, &n, "{\"screen\":\"") ||
        json_esc(reply, cap, &n, screen) ||
        json_add(reply, cap, &n, "\",\"key\":\"") ||
        json_esc(reply, cap, &n, key) ||
        json_add(reply, cap, &n, "\""))
        return -1;
    if (with_wifi) {
        pf_dev_hook_wifi_row_t rows[32];
        int nrow = 0;
        int i;
        memset(rows, 0, sizeof rows);
        if (g_wifi_fn) {
            nrow = g_wifi_fn(rows, 32);
            if (nrow < 0) nrow = 0;
            if (nrow > 32) nrow = 32;
        }
        if (json_add(reply, cap, &n, ",\"wifi\":[")) return -1;
        for (i = 0; i < nrow; i++) {
            char head[32];
            int sec;
            rows[i].ssid[sizeof rows[i].ssid - 1] = 0;
            sec = rows[i].sec ? 1 : 0;
            if (i && json_add(reply, cap, &n, ",")) return -1;
            snprintf(head, sizeof head, "{\"i\":%d,\"ssid\":\"", i);
            if (json_add(reply, cap, &n, head) || json_esc(reply, cap, &n, rows[i].ssid))
                return -1;
            snprintf(head, sizeof head, "\",\"sec\":%d}", sec);
            if (json_add(reply, cap, &n, head)) return -1;
        }
        if (json_add(reply, cap, &n, "]")) return -1;
    }
    return json_add(reply, cap, &n, "}");
}

static int g_upd_on;
static pf_update_status_t g_upd;
static int g_reboot_block;

int pf_update_dev_apply(pf_update_status_t *st) {
    if (!st || !g_upd_on) return 0;
    *st = g_upd;
    return 0;
}

int pf_update_dev_reboot_blocked(void) { return g_reboot_block; }

static int upd_state_of(const char *s) {
    if (strcmp(s, "UNSUPPORTED") == 0) return PF_UPD_ST_UNSUPPORTED;
    if (strcmp(s, "DISABLED") == 0) return PF_UPD_ST_DISABLED;
    if (strcmp(s, "UPTODATE") == 0) return PF_UPD_ST_UPTODATE;
    if (strcmp(s, "CHECKING") == 0) return PF_UPD_ST_CHECKING;
    if (strcmp(s, "DOWNLOADING") == 0) return PF_UPD_ST_DOWNLOADING;
    if (strcmp(s, "READY") == 0) return PF_UPD_ST_READY;
    if (strcmp(s, "INSTALLING") == 0) return PF_UPD_ST_INSTALLING;
    if (strcmp(s, "FAILED") == 0) return PF_UPD_ST_FAILED;
    if (strcmp(s, "ROLLED_BACK") == 0) return PF_UPD_ST_ROLLED_BACK;
    return -1;
}

static int upd_code_of(const char *s, int *out) {
    static const struct {
        const char *name;
        int code;
    } tab[] = {
        {"OK", PF_UPF_OK},         {"CLOCK", PF_UPF_CLOCK},     {"BUSY", PF_UPF_BUSY},
        {"HTTP", PF_UPF_HTTP},     {"REDIRECT", PF_UPF_REDIRECT}, {"NOTFOUND", PF_UPF_NOTFOUND},
        {"LIMIT", PF_UPF_LIMIT},   {"BADSIG", PF_UPF_BADSIG},   {"NOKEY", PF_UPF_NOKEY},
        {"HASH", PF_UPF_HASH},     {"SIZE", PF_UPF_SIZE},       {"TRUNC", PF_UPF_TRUNC},
        {"OLD", PF_UPF_OLD},       {"FLOOR", PF_UPF_FLOOR},     {"MINFROM", PF_UPF_MINFROM},
        {"BAD", PF_UPF_BAD},       {"BOARD", PF_UPF_BOARD},     {"TAG", PF_UPF_TAG},
        {"PARSE", PF_UPF_PARSE},   {"UNNUMBERED", PF_UPF_UNNUMBERED}, {"NOFILE", PF_UPF_NOFILE},
        {"REJECTED", PF_UPF_REJECTED}, {"IO", PF_UPF_IO},       {"CANCEL", PF_UPF_CANCEL},
        {"SPACE", PF_UPF_SPACE},   {"JUMP", PF_UPF_JUMP},       {"STALE", PF_UPF_STALE},
        {"ISSUED", PF_UPF_ISSUED}};
    size_t i;
    for (i = 0; i < sizeof tab / sizeof tab[0]; i++) {
        if (strcmp(s, tab[i].name) == 0) {
            *out = tab[i].code;
            return 1;
        }
    }
    return 0;
}

static int upd_u64(const char *s, int64_t *out) {
    int64_t v = 0;
    size_t i;
    if (!s || !s[0]) return 0;
    for (i = 0; s[i]; i++) {
        int d;
        if (s[i] < '0' || s[i] > '9') return 0;
        if (i > 18) return 0;
        d = s[i] - '0';
        if (v > (INT64_MAX - d) / 10) return 0;
        v = v * 10 + d;
    }
    *out = v;
    return 1;
}

static int cmd_update_state(const char *rest, char *reply, size_t cap) {
    char buf[160];
    char *tok[6];
    int nt = 0;
    int i, st, code = 0, have_code = 0, have_lc = 0;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (!*rest) {
        snprintf(reply, cap, "err");
        return -1;
    }
    snprintf(buf, sizeof buf, "%s", rest);
    {
        char *p = buf;
        while (*p && nt < 6) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            tok[nt++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = 0;
        }
    }
    if (nt < 1 || nt > 4) {
        snprintf(reply, cap, "err");
        return -1;
    }
    if (strcmp(tok[0], "off") == 0) {
        if (nt != 1) {
            snprintf(reply, cap, "err");
            return -1;
        }
        g_upd_on = 0;
        memset(&g_upd, 0, sizeof g_upd);
        snprintf(reply, cap, "ok");
        return 0;
    }
    st = upd_state_of(tok[0]);
    if (st < 0) {
        snprintf(reply, cap, "err");
        return -1;
    }
    memset(&g_upd, 0, sizeof g_upd);
    g_upd.state = st;
    for (i = 1; i < nt; i++) {
        int c = 0;
        int64_t n = 0;
        if (strchr(tok[i], '.')) {
            if (g_upd.version[0] || strlen(tok[i]) >= sizeof g_upd.version) {
                snprintf(reply, cap, "err");
                return -1;
            }
            snprintf(g_upd.version, sizeof g_upd.version, "%s", tok[i]);
            continue;
        }
        if (upd_code_of(tok[i], &c)) {
            if (have_code) {
                snprintf(reply, cap, "err");
                return -1;
            }
            code = c;
            have_code = 1;
            continue;
        }
        if (!upd_u64(tok[i], &n)) {
            snprintf(reply, cap, "err");
            return -1;
        }
        if (!have_code && n <= 27) {
            code = (int)n;
            have_code = 1;
            continue;
        }
        if (have_lc) {
            snprintf(reply, cap, "err");
            return -1;
        }
        have_lc = 1;
        g_upd.last_check = n;
    }
    g_upd.error = code;
    g_upd_on = 1;
    (void)have_code;
    (void)have_lc;
    snprintf(reply, cap, "ok");
    return 0;
}

static int cmd_upd_restart_fail(const char *rest, char *reply, size_t cap) {
    while (*rest == ' ' || *rest == '\t') rest++;
    if (strcmp(rest, "on") == 0) g_reboot_block = 1;
    else if (strcmp(rest, "off") == 0) g_reboot_block = 0;
    else {
        snprintf(reply, cap, "err");
        return -1;
    }
    snprintf(reply, cap, "ok");
    return 0;
}

int pf_dev_hook_exec(const char *line, char *reply, size_t cap) {
    const char *p;
    if (!reply || cap < 4) return -1;
    reply[0] = 0;
    if (!line) {
        snprintf(reply, cap, "err");
        return -1;
    }
    while (*line == ' ' || *line == '\t') line++;
#ifdef PF_TEST
    test_exec_delay();
#endif
    if (strncmp(line, "tap ", 4) == 0) {
        int x = 0, y = 0;
        if (sscanf(line + 4, "%d %d", &x, &y) != 2) {
            snprintf(reply, cap, "err");
            return -1;
        }
        if (g_tap) g_tap(x, y);
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(line, "text ", 5) == 0 || strcmp(line, "text") == 0) {
        p = (line[4] == ' ') ? line + 5 : "";
        if (text_enqueue(p) != 0) {
            snprintf(reply, cap, "err overflow");
            return -1;
        }
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(line, "key ", 4) == 0) {
        p = line + 4;
        if (strncmp(p, "POWER ", 6) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        p += 6;
        if (strcmp(p, "short") != 0 && strcmp(p, "long") != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        snprintf(g_key, sizeof g_key, "%s", p);
        if (g_keyfn) g_keyfn(p);
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strcmp(line, "query") == 0) {
        const char *screen = g_screen ? g_screen() : "unknown";
        const char *key = g_key[0] ? g_key : "up";
        int list;
        if (!screen || !screen[0]) screen = "unknown";
        list = wifi_list_id(screen);
        if (query_fill(reply, cap, screen, key, list) != 0 &&
            query_fill(reply, cap, screen, key, 0) != 0) {
            snprintf(reply, cap, "err");
            return -1;
        }
        return 0;
    }
    if (strcmp(line, "release") == 0) {
        g_boot_hold = 0;
        snprintf(reply, cap, "ok");
        return 0;
    }
    if (strncmp(line, "hold2 ", 6) == 0 || strcmp(line, "hold2") == 0) {
        p = (line[5] == ' ') ? line + 6 : "";
        return cmd_hold2(p, reply, cap);
    }
    if (strncmp(line, "hold ", 5) == 0 || strcmp(line, "hold") == 0) {
        p = (line[4] == ' ') ? line + 5 : "";
        return cmd_hold(p, reply, cap);
    }
    if (strncmp(line, "fault", 5) == 0 && (line[5] == 0 || line[5] == ' ' || line[5] == '\t'))
        return cmd_fault(line + 5, reply, cap);
    if (strncmp(line, "seed", 4) == 0 && (line[4] == 0 || line[4] == ' ' || line[4] == '\t'))
        return cmd_seed(line + 4, reply, cap);
    if (strncmp(line, "update-state", 12) == 0 &&
        (line[12] == 0 || line[12] == ' ' || line[12] == '\t'))
        return cmd_update_state(line + 12, reply, cap);
    if (strncmp(line, "update-reboot-fail", 18) == 0 &&
        (line[18] == 0 || line[18] == ' ' || line[18] == '\t'))
        return cmd_upd_restart_fail(line + 18, reply, cap);
    snprintf(reply, cap, "err");
    return -1;
}

static int seed_exec_body(const char *body) {
    char line[192];
    char reply[32];
    size_t n;
    while (*body == ' ' || *body == '\t') body++;
    if (!*body || *body == '#') return 0;
    if (strncmp(body, "seed ", 5) == 0 || strncmp(body, "seed\t", 5) == 0) body += 5;
    while (*body == ' ' || *body == '\t') body++;
    if (!*body) return -1;
    snprintf(line, sizeof line, "seed %s", body);
    n = strlen(line);
    while (n && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' ||
                 line[n - 1] == '\t'))
        line[--n] = 0;
    return pf_dev_hook_exec(line, reply, sizeof reply) == 0 ? 0 : -1;
}

static int seed_split(const char *s) {
    char buf[512];
    char *p;
    int rc = 0;
    snprintf(buf, sizeof buf, "%s", s);
    p = buf;
    while (p && *p) {
        char *sep = p;
        char *next;
        while (*sep && *sep != ',' && *sep != ';') sep++;
        next = *sep ? sep + 1 : sep;
        *sep = 0;
        if (seed_exec_body(p) != 0) rc = -1;
        p = next;
    }
    return rc;
}

static int seed_file(const char *path) {
    struct stat st;
    FILE *f;
    char line[192];
    int fd;
    int rc = 0;
    if (!path || !path[0]) return -1;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
        close(fd);
        return -1;
    }
    f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        if (seed_exec_body(line) != 0) rc = -1;
    }
    fclose(f);
    return rc;
}

static int run_dir_ok(const char *dir) {
    struct stat st;
    if (!dir || !dir[0]) return 0;
    if (lstat(dir, &st) != 0) return 0;
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) return 0;
    if (st.st_uid != geteuid()) return 0;
    if ((st.st_mode & 0777) != 0700) return 0;
    return 1;
}

int pf_dev_hook_prepare_run(void) {
    const char *run = getenv("PF_RUN_DIR");
    const char *xdg;
    char tmpl[256];
    if (!run || !run[0]) {
        xdg = getenv("XDG_RUNTIME_DIR");
        if (xdg && xdg[0]) {
            /* A bad runtime dir is a refusal. Do not fall back to /tmp. */
            if (!run_dir_ok(xdg)) return -1;
            if (strlen(xdg) + strlen("/pf1007-run-XXXXXX") >= sizeof tmpl) return -1;
            snprintf(tmpl, sizeof tmpl, "%s/pf1007-run-XXXXXX", xdg);
        } else {
            snprintf(tmpl, sizeof tmpl, "/tmp/pf1007-run-XXXXXX");
        }
        if (!mkdtemp(tmpl)) return -1;
        if (!run_dir_ok(tmpl)) {
            rmdir(tmpl);
            return -1;
        }
        if (setenv("PF_RUN_DIR", tmpl, 1) != 0) {
            rmdir(tmpl);
            return -1;
        }
        return 0;
    }
    return run_dir_ok(run) ? 0 : -1;
}

int pf_dev_hook_apply_env_seed(void) {
    const char *env = getenv("PF_DEV_SEED");
    struct stat st;
    if (!env || !env[0]) return 0;
    if (strchr(env, '/') ||
        (!strchr(env, ',') && !strchr(env, ';') && stat(env, &st) == 0 && S_ISREG(st.st_mode)))
        return seed_file(env);
    return seed_split(env);
}

/* 1 when the pump should stop.
   The pump deadline and the reply cap are checked before the next line.
   That line stays in g_buf. A line already started still gets a send
   window of PUMP_BUDGET_MS after the action returns, so a slow action
   does not drop its own reply. A reply that cannot be written in that
   window closes the client: the command already ran, and a slow reader
   must not spend a fresh budget on every later line. */
static int take_lines(int64_t deadline, int *replies) {
    int i = 0;
    while (i < g_len) {
        int64_t now;
        int64_t reply_deadline;
        if (g_buf[i] != '\n') {
            i++;
            continue;
        }
        now = mono_ms();
        if (now < 0 || now >= deadline || *replies >= PUMP_REPLY_CAP) return 1;
        g_buf[i] = 0;
        {
            char reply[16384];
            pf_dev_hook_exec(g_buf, reply, sizeof reply);
            (*replies)++;
            now = mono_ms();
            if (now < 0) {
                if (g_client >= 0) close(g_client);
                g_client = -1;
                g_len = 0;
                return 1;
            }
            /* Later of the pump deadline and a full budget after exec. */
            reply_deadline = now + PUMP_BUDGET_MS;
            if (reply_deadline < deadline) reply_deadline = deadline;
            if (reply_line(g_client, reply, reply_deadline) != 0) {
                if (g_client >= 0) close(g_client);
                g_client = -1;
                g_len = 0;
                return 1;
            }
        }
        {
            int rest = g_len - (i + 1);
            if (rest > 0) memmove(g_buf, g_buf + i + 1, (size_t)rest);
            g_len = rest;
            i = 0;
        }
    }
    return 0;
}

int pf_dev_hook_start(const char *dir) {
    struct sockaddr_un addr;
    int fd;
    /* Take the address so the marker stays in the linked binary. */
    __asm__ __volatile__("" : : "r"(g_mark));
    if (!dir || !dir[0]) return -1;
    if (strlen(dir) + strlen("/dev-hook.sock") >= sizeof addr.sun_path) return -1;
    snprintf(g_path, sizeof g_path, "%s/dev-hook.sock", dir);
    unlink(g_path);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", g_path);
    {
        mode_t prev = umask(077);
        int bound = bind(fd, (struct sockaddr *)&addr, sizeof addr);
        umask(prev);
        if (bound != 0) {
            close(fd);
            return -1;
        }
    }
    chmod(g_path, 0600);
    if (listen(fd, 1) != 0) {
        close(fd);
        unlink(g_path);
        return -1;
    }
    {
        struct stat st;
        if (lstat(g_path, &st) == 0) {
            g_sock_dev = st.st_dev;
            g_sock_ino = st.st_ino;
            g_sock_have = 1;
        } else {
            g_sock_have = 0;
        }
    }
    g_listen = fd;
    snprintf(g_key, sizeof g_key, "up");
    fprintf(stderr, "pf1007: dev hook listening on %s\n", g_path);
    return 0;
}

void pf_dev_hook_pump(void) {
    int spins;
    int replies = 0;
    int64_t now;
    int64_t deadline;
    if (g_listen < 0) return;
    now = mono_ms();
    if (now < 0) return;
    deadline = now + PUMP_BUDGET_MS;
    /* One call must finish a client that already hung up and answer the
       next one-shot connection. nc -U closes between commands.
       The deadline bounds starting another line and a slow reader.
       It does not include the action's own run time. */
    for (spins = 0; spins < 8; spins++) {
        ssize_t n;
        if (budget_left(deadline) <= 0 || replies >= PUMP_REPLY_CAP) return;
        if (g_client < 0) {
            int c = accept(g_listen, NULL, NULL);
            int fl;
            if (c < 0) return;
            if (!peer_uid_ok(c)) {
                close(c);
                continue;
            }
#ifdef PF_TEST
            if (g_test_sndbuf > 0) {
                int sz = g_test_sndbuf;
                (void)setsockopt(c, SOL_SOCKET, SO_SNDBUF, &sz, sizeof sz);
            }
#endif
            fl = fcntl(c, F_GETFL, 0);
            if (fl >= 0) fcntl(c, F_SETFL, fl | O_NONBLOCK);
            g_client = c;
            g_len = 0;
        }
        if (g_len >= (int)sizeof g_buf - 1) {
            close(g_client);
            g_client = -1;
            g_len = 0;
            continue;
        }
        n = read(g_client, g_buf + g_len, sizeof g_buf - 1 - (size_t)g_len);
        if (n < 0 && errno == EINTR) continue;
        if (n == 0 || (n < 0 && errno != EAGAIN)) {
            close(g_client);
            g_client = -1;
            g_len = 0;
            continue;
        }
        if (n > 0) g_len += (int)n;
        if (take_lines(deadline, &replies)) return;
        if (n < 0) return;
    }
}

void pf_dev_hook_hold_service(int64_t now_ms) {
    int xs[2];
    int ys[2];
    if (!g_hold_on) return;
    xs[0] = g_x1;
    ys[0] = g_y1;
    xs[1] = g_x2;
    ys[1] = g_y2;
    if (!g_hold_sent) {
        g_hold_t0 = now_ms;
        g_hold_sent = 1;
        if (g_hold_fn) g_hold_fn(g_hold_n == 1 ? 1 : 2, xs, ys, 1, now_ms);
        return;
    }
    if (now_ms - g_hold_t0 >= (int64_t)g_hold_ms) {
        if (g_hold_fn) g_hold_fn(g_hold_n == 1 ? 1 : 2, xs, ys, 0, now_ms);
        g_hold_on = 0;
        g_hold_sent = 0;
    }
}

void pf_dev_hook_stop(void) {
    if (g_client >= 0) close(g_client);
    if (g_listen >= 0) close(g_listen);
    g_client = -1;
    g_listen = -1;
    g_len = 0;
    /* Drop the path only when it is still the socket this start bound. */
    if (g_path[0] && g_sock_have) {
        struct stat st;
        if (lstat(g_path, &st) == 0 && S_ISSOCK(st.st_mode) &&
            st.st_dev == g_sock_dev && st.st_ino == g_sock_ino)
            unlink(g_path);
    }
    g_sock_have = 0;
    g_path[0] = 0;
    g_q_len = 0;
    g_q_pos = 0;
    g_hold_on = 0;
    g_hold_sent = 0;
}

void pf_dev_hook_set_tap(void (*fn)(int x, int y)) { g_tap = fn; }
void pf_dev_hook_set_text(void (*fn)(const char *utf8)) { (void)fn; }
void pf_dev_hook_set_key(void (*fn)(const char *how)) { g_keyfn = fn; }
void pf_dev_hook_set_screen(const char *(*fn)(void)) { g_screen = fn; }
void pf_dev_hook_set_wifi(pf_dev_hook_wifi_fn fn) { g_wifi_fn = fn; }
void pf_dev_hook_set_hold(pf_dev_hook_hold_fn fn) { g_hold_fn = fn; }
int pf_dev_hook_hold_pending(void) { return g_hold_on; }
