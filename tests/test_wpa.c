#define _POSIX_C_SOURCE 200809L
#include "wpa_ctrl.h"
#include "network.h"
#include "config.h"
#include "slide.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *k_secret = "UniquePSKValue99";
static const char *k_ssid = "unit-test-ssid";

/* Secrets seen on this test_wpa run. mock_bind must not clear them: a later
   connect still has to keep the earlier passphrase out of commands and files. */
enum { U2_SECRETS = 16, U2_SECRET_LEN = 96, U2_DIRS = 64 };
static char g_secrets[U2_SECRETS][U2_SECRET_LEN];
static int g_nsecrets;
static char g_scan_dirs[U2_DIRS][200];
static int g_scan_n;
static char g_join_ssid[64];
static struct timespec g_kick_stamp;
static int g_kick_have;
static const char *k_psk =
    "1fccef41c5ae56d69acbd7281bfa5913d78621ed752259181713427ef4380352";
enum { M_OK = 0, M_WRONG = 1, M_MISSING = 2, M_SILENT = 3, M_PASSIVE = 4, M_HOLD = 5 };

typedef struct {
    int fd;
    struct sockaddr_un cmd_peer;
    struct sockaddr_un mon_peer;
    socklen_t cmd_len;
    socklen_t mon_len;
    int have_cmd;
    int have_mon;
    int mode;
    int passive_fails_left;
    int selected;
    int saw_psk;
    int saw_save;
    int saw_hex;
    int saw_none;
    int saw_wpa;
    int saw_ieee;
    int saw_sha;
    int saw_sae_mgmt;
    int noise;
    int fail_psk;
    int fail_add;
    int fail_select;
    int fail_sae;
    int hold_psk;
    int cap_sae;
    int saw_sae_pw;
    int adds;
    int idle_completed;
    /* While selected, the next status_other_n COMPLETED replies use this SSID.
       n < 0 stays on it. n == 0 is off. A reply before selected does not count. */
    char status_other[64];
    int status_other_n;
    /* Marker touch sets selected and does not emit CONNECTED or DISCONNECTED.
       STATUS still follows mode. Models the old association before the watcher. */
    int hold_link_event;
    char last_psk[300];
    char last_key_mgmt[160];
    char last_ssid[160];
    char last_sae[300];
    char expect_hex[80];
    char path[160];
    char transcript[4096];
    int boundary_bad;
    char boundary_why[160];
} mock_t;

static mock_t *g_bound;

static void remember_secret(const char *s) {
    int i;
    size_t n;
    if (!s || !s[0]) return;
    n = strlen(s);
    if (n >= U2_SECRET_LEN) return;
    for (i = 0; i < g_nsecrets; i++)
        if (strcmp(g_secrets[i], s) == 0) return;
    if (g_nsecrets >= U2_SECRETS) return;
    memcpy(g_secrets[g_nsecrets], s, n + 1);
    g_nsecrets++;
}

static void remember_dir(const char *path) {
    int i;
    if (!path || !path[0]) return;
    for (i = 0; i < g_scan_n; i++)
        if (strcmp(g_scan_dirs[i], path) == 0) return;
    if (g_scan_n >= U2_DIRS) return;
    snprintf(g_scan_dirs[g_scan_n], sizeof g_scan_dirs[0], "%s", path);
    g_scan_n++;
}

static void boundary_fail(const char *why) {
    if (!g_bound || g_bound->boundary_bad || !why) return;
    g_bound->boundary_bad = 1;
    snprintf(g_bound->boundary_why, sizeof g_bound->boundary_why, "%s", why);
}

/* 1 when this match is only the tail of the field name sae_password.
   The IEEE passphrase "password" is not that argument. */
static int in_sae_field_name(const char *text, const char *p, size_t n) {
    const char *name = "sae_password";
    size_t nn = 12;
    const char *start;
    char left, right;
    if (!text || !p || n == 0 || n >= nn) return 0;
    if ((size_t)(p - text) < nn - n) return 0;
    start = p - (long)(nn - n);
    if (memcmp(start, name, nn) != 0 || start + nn != p + n) return 0;
    left = start == text ? ' ' : start[-1];
    right = p[n];
    if (left != ' ' && left != '\n' && left != '\r' && left != '"') return 0;
    if (right != 0 && right != ' ' && right != '\n' && right != '\r' && right != '"') return 0;
    return 1;
}

/* 1 when secret occurs somewhere that is not the sae_password field name. */
static int secret_leaks(const char *text, const char *secret) {
    const char *p;
    size_t n;
    if (!text || !secret || !secret[0]) return 0;
    n = strlen(secret);
    p = text;
    while ((p = strstr(p, secret)) != NULL) {
        if (!in_sae_field_name(text, p, n)) return 1;
        p += n;
    }
    return 0;
}

static int hex_digit(char c, int lower_only) {
    if (c >= '0' && c <= '9') return 1;
    if (c >= 'a' && c <= 'f') return 1;
    if (!lower_only && c >= 'A' && c <= 'F') return 1;
    return 0;
}

static int span_hex(const char *s, size_t n, int lower_only) {
    size_t i;
    if (!s || !n) return 0;
    for (i = 0; i < n; i++)
        if (!hex_digit(s[i], lower_only)) return 0;
    return 1;
}

static void blank_field(char *buf, const char *field) {
    char pat[40];
    char *p;
    snprintf(pat, sizeof pat, " %s ", field);
    p = strstr(buf, pat);
    if (!p) return;
    p += strlen(pat);
    while (*p && *p != '\n' && *p != '\r') {
        *p = ' ';
        p++;
    }
}

/* 1 when secret[0..n) is the whole psk= value on its own line. */
static int psk_line_only(const char *text, const char *secret) {
    const char *p;
    size_t n;
    if (!text || !secret || !secret[0]) return 1;
    n = strlen(secret);
    p = text;
    while ((p = strstr(p, secret)) != NULL) {
        int ok = in_sae_field_name(text, p, n) ||
                 (p >= text + 4 && memcmp(p - 4, "psk=", 4) == 0 &&
                  (p - 4 == text || p[-5] == '\n') &&
                  (p[n] == '\n' || p[n] == 0));
        if (!ok) return 0;
        p += n;
    }
    return 1;
}

static const char *boundary_predicate(const char *kind, const char *path,
                                      const char *text, mode_t mode) {
    int i;
    char copy[1024];
    const char *base;
    if (!kind) return "boundary kind";
    if (strcmp(kind, "cmd") == 0) {
        const char *ssid;
        const char *psk;
        if (!text) return NULL;
        if (strncmp(text, "SAVE_CONFIG", 11) == 0) return "SAVE_CONFIG";
        if (strncmp(text, "SET_NETWORK", 11) == 0) {
            ssid = strstr(text, " ssid ");
            if (ssid) {
                ssid += 6;
                if (!span_hex(ssid, strlen(ssid), 1)) return "ssid not lowercase hex";
            }
            psk = strstr(text, " psk ");
            if (psk) {
                psk += 5;
                if (psk[0] == '"') return "quoted passphrase";
                if (strlen(psk) != 64 || !span_hex(psk, 64, 0)) return "psk not 64 hex";
                remember_secret(psk);
            }
        }
        snprintf(copy, sizeof copy, "%s", text);
        blank_field(copy, "psk");
        blank_field(copy, "sae_password");
        for (i = 0; i < g_nsecrets; i++) {
            if (g_secrets[i][0] && secret_leaks(copy, g_secrets[i]))
                return "secret outside allowed field";
        }
        return NULL;
    }
    if (strcmp(kind, "stderr") == 0) {
        if (!text) return NULL;
        for (i = 0; i < g_nsecrets; i++) {
            if (g_secrets[i][0] && secret_leaks(text, g_secrets[i]))
                return "secret on stderr";
        }
        return NULL;
    }
    if (strcmp(kind, "file") == 0) {
        int wifi;
        int marker;
        mode_t bits = mode & 0777;
        base = path ? strrchr(path, '/') : NULL;
        base = base ? base + 1 : path;
        wifi = path && strstr(path, "/secrets/wifi.conf") && base &&
               strcmp(base, "wifi.conf") == 0;
        marker = base && strcmp(base, "wpa-reapply") == 0;
        if (wifi && bits != 0600) return "wifi.conf mode not 0600";
        if (!text) text = "";
        for (i = 0; i < g_nsecrets; i++) {
            if (!g_secrets[i][0] || !secret_leaks(text, g_secrets[i])) continue;
            if (wifi && psk_line_only(text, g_secrets[i])) continue;
            if (!wifi && bits != 0600 && !marker) return "secret file mode not 0600";
            return "secret outside allowed field";
        }
        return NULL;
    }
    return "boundary kind";
}

static void boundary_on_cmd(const char *cmd) {
    char line[1024];
    const char *why;
    size_t n;
    if (!cmd) return;
    snprintf(line, sizeof line, "%s", cmd);
    n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' '))
        line[--n] = 0;
    why = boundary_predicate("cmd", NULL, line, 0);
    if (why) boundary_fail(why);
}

static void boundary_note_stderr(const char *text) {
    const char *why = boundary_predicate("stderr", NULL, text ? text : "", 0);
    if (why) boundary_fail(why);
}

/* Captures stderr for one connect that the older cases did not already log. */
static int err_begin(const char *path, int *saved) {
    int fd;
    if (!path || !saved) return -1;
    fd = open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    *saved = dup(2);
    if (*saved < 0 || dup2(fd, 2) < 0) {
        if (*saved >= 0) close(*saved);
        close(fd);
        *saved = -1;
        return -1;
    }
    close(fd);
    return 0;
}

static void err_end(const char *path, int saved) {
    char buf[8192];
    int fd;
    ssize_t n = 0;
    buf[0] = 0;
    if (saved >= 0) {
        dup2(saved, 2);
        close(saved);
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n < 0) n = 0;
        buf[n] = 0;
    }
    if (path) unlink(path);
    boundary_note_stderr(buf);
}

static void boundary_walk(const char *path) {
    struct stat st;
    DIR *d;
    struct dirent *de;
    const char *why;
    if (!path || (g_bound && g_bound->boundary_bad)) return;
    if (lstat(path, &st) != 0) return;
    if (S_ISLNK(st.st_mode)) return;
    if (S_ISDIR(st.st_mode)) {
        d = opendir(path);
        if (!d) return;
        while ((de = readdir(d)) != NULL) {
            char child[768];
            int nw;
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            nw = snprintf(child, sizeof child, "%s/%s", path, de->d_name);
            if (nw < 0 || nw >= (int)sizeof child) continue;
            boundary_walk(child);
            if (g_bound && g_bound->boundary_bad) break;
        }
        closedir(d);
        return;
    }
    if (!S_ISREG(st.st_mode)) return;
    {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        ssize_t n = 0;
        char buf[8192];
        if (fd < 0) return;
        if (st.st_size >= (off_t)sizeof buf) {
            close(fd);
            boundary_fail("file too large to check");
            return;
        }
        n = read(fd, buf, sizeof buf - 1);
        close(fd);
        if (n < 0) return;
        buf[n] = 0;
        why = boundary_predicate("file", path, buf, st.st_mode);
        if (why) boundary_fail(why);
    }
}

static void boundary_files(void) {
    int i;
    for (i = 0; i < g_scan_n; i++) {
        boundary_walk(g_scan_dirs[i]);
        if (g_bound && g_bound->boundary_bad) return;
    }
}

static void boundary_report(mock_t *m) {
    if (!m) return;
    boundary_files();
    if (m->boundary_bad)
        fprintf(stderr, "u2 boundary: %s\n", m->boundary_why);
    CHECK(m->boundary_bad == 0);
}

static void config_dir(const char *dir) {
    remember_dir(dir);
    (pf_config_set_dir)(dir);
}

static void wpa_paths(pf_wpa_t *w, const char *ctrl, const char *run, const char *resolv) {
    remember_dir(run);
    (pf_wpa_set_paths)(w, ctrl, run, resolv);
}

static be_status_t connect_checked(pf_wpa_t *w, const char *ssid, const char *password, int64_t now) {
    remember_secret(password);
    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", ssid ? ssid : "");
    return (pf_wpa_connect)(w, ssid, password, now);
}

static void pump_checked(pf_wpa_t *w, int64_t now) {
    (pf_wpa_pump)(w, now);
    boundary_files();
}


static void hex_of(char *dst, const char *s) {
    static const char *h = "0123456789abcdef";
    while (*s) {
        unsigned char c = (unsigned char)*s++;
        *dst++ = h[c >> 4];
        *dst++ = h[c & 15];
    }
    *dst = 0;
}

static int mock_bind(mock_t *m, const char *path) {
    struct sockaddr_un addr;
    memset(m, 0, sizeof *m);
    g_bound = m;
    snprintf(m->path, sizeof m->path, "%s", path);
    hex_of(m->expect_hex, k_ssid);
    m->cap_sae = 1;
    m->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (m->fd < 0) return -1;
    unlink(path);
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (bind(m->fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(m->fd);
        m->fd = -1;
        return -1;
    }
    return 0;
}

static void mock_drain(mock_t *m) {
    char buf[512];
    if (!m || m->fd < 0) return;
    while (recvfrom(m->fd, buf, sizeof buf, 0, NULL, NULL) > 0) {
    }
}

static void mock_close(mock_t *m) {
    if (!m) return;
    if (g_bound == m) {
        boundary_report(m);
        g_bound = NULL;
    }
    if (m->fd >= 0) close(m->fd);
    m->fd = -1;
    if (m->path[0]) unlink(m->path);
    m->have_cmd = 0;
    m->have_mon = 0;
}

static void mock_send(mock_t *m, const struct sockaddr_un *peer, socklen_t len, const char *text) {
    if (!m || m->fd < 0 || !peer || !text || len == 0) return;
    sendto(m->fd, text, strlen(text), 0, (struct sockaddr *)peer, len);
}

static void mock_reply(mock_t *m, const char *text) {
    if (!m->have_cmd) return;
    if (m->noise)
        mock_send(m, &m->cmd_peer, m->cmd_len, "<3>CTRL-EVENT-SCAN-RESULTS\n");
    mock_send(m, &m->cmd_peer, m->cmd_len, text);
}

static void mock_event(mock_t *m, const char *text) {
    if (m->have_mon) mock_send(m, &m->mon_peer, m->mon_len, text);
    else if (m->have_cmd) mock_send(m, &m->cmd_peer, m->cmd_len, text);
}

static int reapply_newer(struct timespec *out) {
    int i, found = 0;
    struct timespec best;
    memset(&best, 0, sizeof best);
    for (i = 0; i < g_scan_n; i++) {
        char path[256];
        struct stat st;
        snprintf(path, sizeof path, "%s/wpa-reapply", g_scan_dirs[i]);
        if (stat(path, &st) != 0) continue;
        if (!found || st.st_mtim.tv_sec > best.tv_sec ||
            (st.st_mtim.tv_sec == best.tv_sec && st.st_mtim.tv_nsec > best.tv_nsec)) {
            best = st.st_mtim;
            found = 1;
        }
    }
    if (!found) return 0;
    *out = best;
    return 1;
}

/* The wrong-key line has to name this attempt. A different SSID is ignored. */
static void emit_wrong(mock_t *m) {
    char ev[192];
    const char *ssid = g_join_ssid[0] ? g_join_ssid : "unit-test-ssid";
    snprintf(ev, sizeof ev,
             "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"%s\" auth_failures=1 duration=10 reason=WRONG_KEY\n",
             ssid);
    mock_event(m, ev);
}

/* The file touch is the apply. Emit the join event once per new mtime. */
static void harness_kick(mock_t *m) {
    struct timespec st;
    if (!m || !m->have_mon) return;
    if (!reapply_newer(&st)) return;
    if (g_kick_have && st.tv_sec == g_kick_stamp.tv_sec && st.tv_nsec == g_kick_stamp.tv_nsec)
        return;
    g_kick_stamp = st;
    g_kick_have = 1;
    m->selected = 1;
    if (m->mode == M_WRONG)
        emit_wrong(m);
    else if (m->mode == M_MISSING)
        mock_event(m, "<3>CTRL-EVENT-NETWORK-NOT-FOUND\n");
    else if (m->mode == M_HOLD || m->mode == M_SILENT || m->mode == M_PASSIVE ||
             m->hold_link_event)
        return;
    else
        mock_event(m, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
}

static void mock_serve(mock_t *m) {
    char buf[1024];
    ssize_t n;
    if (!m || m->fd < 0) goto done; /* no peer */
    {
        struct sockaddr_un peer;
        socklen_t plen = sizeof peer;
        n = recvfrom(m->fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&peer, &plen);
        if (n < 0) goto done; /* empty */
        buf[n] = 0;
        g_bound = m;
        boundary_on_cmd(buf);
        {
            size_t used = strlen(m->transcript);
            size_t left = sizeof m->transcript - used;
            if (left > 2) snprintf(m->transcript + used, left, "%s\n", buf);
        }
        if (strncmp(buf, "ATTACH", 6) == 0) {
            m->mon_peer = peer;
            m->mon_len = plen;
            m->have_mon = 1;
        } else {
            m->cmd_peer = peer;
            m->cmd_len = plen;
            m->have_cmd = 1;
        }
    }
    if (strncmp(buf, "SAVE_CONFIG", 11) == 0) {
        m->saw_save = 1;
        mock_reply(m, "FAIL\n");
        goto done;
    }
    if (m->mode == M_SILENT) goto done;
    if (strncmp(buf, "ATTACH", 6) == 0) {
        mock_send(m, &m->mon_peer, m->mon_len, "OK\n");
        goto done;
    }
    if (strncmp(buf, "SCAN_RESULTS", 12) == 0) {
        mock_reply(m,
                   "bssid / frequency / signal level / flags / ssid\n"
                   "11:11:11:11:11:11\t2412\t-80\t[WPA2-PSK-CCMP][ESS]\tunit-test-ssid\n"
                   "11:11:11:11:11:12\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tunit-test-ssid\n"
                   "22:22:22:22:22:22\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\ta\\\"b\\\\c\n"
                   "33:33:33:33:33:33\t2437\t-60\t[ESS]\t\n"
                   "44:44:44:44:44:44\t5180\t-55\t[ESS]\tcaf\xc3\xa9\n"
                   "55:55:55:55:55:55\t5180\t-70\t[WPA2-SAE-CCMP][ESS]\tsae-only\n"
                   "66:66:66:66:66:66\t5180\t-65\t[WPA2-PSK-CCMP][WPA2-SAE-CCMP][ESS]\ttransition\n"
                   "88:88:88:88:88:88\t2412\t-23\t[WPA2-PSK+PSK-SHA256-CCMP][SAE-H2E][ESS]\tmixed\n"
                   "99:99:99:99:99:99\t2412\t-30\t[WPA2-PSK+PSK-SHA256-CCMP][SAE-H2E]\tsha-sae\n"
                   "aa:aa:aa:aa:aa:aa\t2412\t-20\t[WPA2-PSK-CCMP][ESS]\tsha-union\n"
                   "ab:ab:ab:ab:ab:ab\t2412\t-70\t[WPA2-PSK+PSK-SHA256-CCMP][SAE-H2E]\tsha-union\n"
                   "77:77:77:77:77:77\t2412\t-80\t[WPA2-EAP-CCMP][ESS]\tenterprise\n");
        goto done;
    }
    if (strncmp(buf, "SCAN", 4) == 0) {
        if (strstr(buf, "passive") && m->passive_fails_left > 0) {
            m->passive_fails_left--;
            mock_reply(m, "FAIL\n");
            goto done;
        }
        mock_reply(m, "OK\n");
        mock_event(m, "<3>CTRL-EVENT-SCAN-RESULTS\n");
        goto done;
    }
    if (strncmp(buf, "GET_CAPABILITY", 14) == 0) {
        if (m->cap_sae)
            mock_reply(m, "NONE WPA-PSK WPA-EAP SAE\n");
        else
            mock_reply(m, "NONE WPA-PSK WPA-EAP\n");
        goto done;
    }
    if (strncmp(buf, "ADD_NETWORK", 11) == 0) {
        m->adds++;
        if (m->fail_add) {
            mock_reply(m, "FAIL\n");
            goto done;
        }
        mock_reply(m, "0\n");
        goto done;
    }
    if (strncmp(buf, "SET_NETWORK", 11) == 0) {
        if (strstr(buf, " psk ")) {
            m->saw_psk = 1;
            snprintf(m->last_psk, sizeof m->last_psk, "%s", buf);
        }
        if (strstr(buf, " key_mgmt NONE")) m->saw_none = 1;
        if (strstr(buf, " key_mgmt WPA-PSK")) m->saw_wpa = 1;
        if (strstr(buf, " key_mgmt ")) snprintf(m->last_key_mgmt, sizeof m->last_key_mgmt, "%s", buf);
        if (strstr(buf, " ssid ")) snprintf(m->last_ssid, sizeof m->last_ssid, "%s", buf);
        if (strstr(buf, " ssid ") && strstr(buf, m->expect_hex)) m->saw_hex = 1;
        if (strstr(buf, " ieee80211w 1")) m->saw_ieee = 1;
        if (strstr(buf, "WPA-PSK-SHA256")) m->saw_sha = 1;
        if (strstr(buf, " SAE")) m->saw_sae_mgmt = 1;
        if (strstr(buf, " sae_password ")) {
            m->saw_sae_pw = 1;
            snprintf(m->last_sae, sizeof m->last_sae, "%s", buf);
            if (m->fail_sae) {
                mock_reply(m, "FAIL\n");
                goto done;
            }
        }
        if (strstr(buf, " psk ")) {
            if (m->hold_psk) goto done;
            if (m->fail_psk) {
                mock_reply(m, "FAIL\n");
                goto done;
            }
        }
        mock_reply(m, "OK\n");
        goto done;
    }
    if (strncmp(buf, "SELECT_NETWORK", 14) == 0) {
        if (m->fail_select) {
            mock_reply(m, "FAIL\n");
            goto done;
        }
        m->selected = 1;
        mock_reply(m, "OK\n");
        if (m->mode == M_WRONG)
            emit_wrong(m);
        else if (m->mode == M_MISSING)
            mock_event(m, "<3>CTRL-EVENT-NETWORK-NOT-FOUND\n");
        else if (m->mode == M_HOLD) {
            /* SELECT OK is not a connect result. No event, so the join wait stands. */
        } else
            mock_event(m, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
        goto done;
    }
    if (strncmp(buf, "STATUS", 6) == 0) {
        if ((m->selected || m->idle_completed) && m->mode == M_OK) {
            char msg[192];
            const char *ssid = g_join_ssid[0] ? g_join_ssid : "unit-test-ssid";
            if (m->selected && m->status_other[0] && m->status_other_n != 0) {
                ssid = m->status_other;
                if (m->status_other_n > 0) m->status_other_n--;
            }
            snprintf(msg, sizeof msg, "wpa_state=COMPLETED\nssid=%s\nid=0\n", ssid);
            mock_reply(m, msg);
        } else
            mock_reply(m, "wpa_state=DISCONNECTED\n");
        goto done;
    }
    if (strncmp(buf, "REMOVE_NETWORK", 14) == 0 || strncmp(buf, "ENABLE_NETWORK", 14) == 0) {
        mock_reply(m, "OK\n");
        goto done;
    }
    mock_reply(m, "FAIL\n");
done:
    harness_kick(m);
}

static void drive(pf_wpa_t *w, mock_t *m, int64_t now, int rounds) {
    int i;
    for (i = 0; i < rounds; i++) {
        mock_serve(m);
        pump_checked(w, now);
    }
}

static int creds_exist(const char *cfg) {
    char path[512];
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    return access(path, F_OK) == 0;
}

static int read_creds(const char *cfg, char *buf, size_t cap) {
    char path[512];
    int fd;
    ssize_t n;
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return 0;
}

/* Count of psk lines when every value is 64 hex digits. -1 if any is not. */
static int each_psk_is_hex64(const char *body) {
    const char *p = body ? body : "";
    int n = 0;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len >= 4 && strncmp(p, "psk=", 4) == 0) {
            size_t i;
            if (len != 68) return -1;
            for (i = 0; i < 64; i++) {
                char c = p[4 + i];
                int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                if (!ok) return -1;
            }
            n++;
        }
        if (!eol) break;
        p = eol + 1;
    }
    return n;
}

static int creds_mode(const char *cfg) {
    char path[512];
    struct stat st;
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    if (stat(path, &st) != 0) return -1;
    return (int)(st.st_mode & 0777);
}

static int plant_creds(const char *cfg, const char *body) {
    char dir[512];
    char path[512];
    int fd;
    size_t n;
    ssize_t w;
    snprintf(dir, sizeof dir, "%s/secrets", cfg);
    snprintf(path, sizeof path, "%s/secrets/wifi.conf", cfg);
    if (mkdir(cfg, 0755) != 0 && errno != EEXIST) return -1;
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return -1;
    n = strlen(body);
    fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    w = write(fd, body, n);
    if (close(fd) != 0) return -1;
    return w == (ssize_t)n ? 0 : -1;
}

static void write_resolv(const char *path, const char *body) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (fd < 0) return;
    if (body) {
        ssize_t w = write(fd, body, strlen(body));
        (void)w;
    }
    close(fd);
}

static void test_parser(void) {
    pf_wpa_bss_t b;
    char line[256];
    CHECK(pf_wpa_parse_bss_line("bssid / frequency / signal level / flags / ssid", &b) != 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\tSmith Home", &b) == 0);
    CHECK(strcmp((char *)b.ssid, "Smith Home") == 0);
    CHECK(b.dbm == -40 && b.freq == 2412 && b.sec == BE_SEC_WPA2 && !b.disabled && !b.hidden);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\ta\\\"b\\\\c", &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "a\"b\\c", 5) == 0);
    snprintf(line, sizeof line, "11:11:11:11:11:11\t2412\t-55\t[ESS]\tcaf\xc3\xa9");
    CHECK(pf_wpa_parse_bss_line(line, &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "caf\xc3\xa9", 5) == 0 && b.sec == BE_SEC_OPEN);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-55\t[ESS]\tcaf\\xC3\\xA9", &b) == 0);
    CHECK(b.ssid_len == 5 && memcmp(b.ssid, "caf\xc3\xa9", 5) == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2437\t-60\t[ESS]\t", &b) == 0);
    CHECK(b.hidden && b.ssid_len == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t5180\t-70\t[WPA2-SAE-CCMP][ESS]\tsae-only", &b) == 0);
    CHECK(b.sec == BE_SEC_WPA3 && b.disabled && strcmp(b.reason, "Not supported yet") == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t5180\t-65\t[WPA2-PSK-CCMP][WPA2-SAE-CCMP][ESS]\tboth", &b) == 0);
    CHECK(b.sec == BE_SEC_WPA2_WPA3 && !b.disabled);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-80\t[WPA2-EAP-CCMP][ESS]\tcorp", &b) == 0);
    CHECK(b.disabled && strcmp(b.reason, "Not supported") == 0);
    CHECK(pf_wpa_parse_bss_line("11:11:11:11:11:11\t2412\t-40\t[ESS]\ta\\x00b", &b) == 0);
    CHECK(b.ssid_len == 3 && b.ssid[0] == 'a' && b.ssid[1] == 0 && b.ssid[2] == 'b');
    {
        int byte;
        for (byte = 0; byte < 256; byte += 17) {
            snprintf(line, sizeof line,
                     "11:11:11:11:11:11\t2412\t-40\t[ESS]\t\\x%02x", byte);
            CHECK(pf_wpa_parse_bss_line(line, &b) == 0);
            CHECK(b.ssid_len == 1);
            CHECK(b.ssid[0] == (unsigned char)byte);
        }
    }
}

static int no_listener(void) {
    DIR *d;
    struct dirent *de;
    d = opendir("/proc/self/fd");
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        int fd, acc = 0;
        socklen_t len = sizeof acc;
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        fd = atoi(de->d_name);
        if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &acc, &len) != 0) continue;
        if (acc) {
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return 1;
}

static void test_scan_and_connect(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], sec[180];
    char body[2048];
    char expect[80];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 100000;
    int done = 0, n = 0, i;
    int saw_utf = 0, saw_esc = 0, saw_hidden = 0, saw_sae = 0, saw_both = 0, saw_ent = 0;
    int best = 0;
    be_wifi_ap_t aps[16];
    be_status_t st = BE_ERR;
    struct stat stf;
    int ifd, wd_sec, wd_run;
    int rename_at = -1, touch_at = -1;
    int ups;
    int saved, logfd;
    char logp[180];
    char log[4096];
    ssize_t ln;
    int leaked = 0;
    struct timespec oldts[2];
    int acc = 0;
    socklen_t alen = sizeof acc;

    snprintf(cfg, sizeof cfg, "%s/cfg", root);
    snprintf(run, sizeof run, "%s/run", root);
    snprintf(ctrl, sizeof ctrl, "%s/ctrl.sock", root);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
    snprintf(sec, sizeof sec, "%s/cfg/secrets", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    mkdir(sec, 0700);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    CHECK(w != NULL);
    wpa_paths(w, ctrl, run, resolv);

    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 16, &n) == BE_OK);
    CHECK(done == 1);
    for (i = 0; i < n; i++) {
        if (strcmp(aps[i].ssid, k_ssid) == 0) {
            best = aps[i].dbm;
        }
        if (strcmp(aps[i].ssid, "a\"b\\c") == 0) saw_esc = 1;
        if (memcmp(aps[i].ssid, "caf\xc3\xa9", 5) == 0) saw_utf = 1;
        if (aps[i].hidden) saw_hidden = 1;
        if (strcmp(aps[i].ssid, "sae-only") == 0) {
            saw_sae = aps[i].disabled && aps[i].sec == BE_SEC_WPA3;
        }
        if (strcmp(aps[i].ssid, "transition") == 0)
            saw_both = !aps[i].disabled && aps[i].sec == BE_SEC_WPA2_WPA3;
        if (strcmp(aps[i].ssid, "enterprise") == 0)
            saw_ent = aps[i].disabled && strcmp(aps[i].reason, "Not supported") == 0;
        CHECK(strcmp(aps[i].ssid, "") != 0);
    }
    CHECK(best == -40);
    CHECK(saw_esc && saw_utf && saw_sae && saw_both && saw_ent);
    CHECK(!saw_hidden);

    ups = pf_network_up_count();
    ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    wd_sec = inotify_add_watch(ifd, sec, IN_MOVED_TO);
    wd_run = inotify_add_watch(ifd, run, IN_CREATE | IN_ATTRIB);
    CHECK(ifd >= 0 && wd_sec >= 0 && wd_run >= 0);

    snprintf(logp, sizeof logp, "%s/log", root);
    logfd = open(logp, O_CREAT | O_TRUNC | O_RDWR, 0600);
    saved = dup(2);
    dup2(logfd, 2);
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    CHECK(pf_wpa_connect_busy(w) == 1);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    CHECK(creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    write_resolv(resolv, "search example.test\n");
    for (i = 0; i < 12; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    dup2(saved, 2);
    close(saved);
    CHECK(pf_wpa_link_up(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_network_up_count() == ups + 1);
    CHECK(creds_exist(cfg));
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    hex_of(expect, k_ssid);
    CHECK(strstr(body, "v=1\n") == body);
    CHECK(strstr(body, expect) != NULL);
    CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
    CHECK(strstr(body, k_secret) == NULL);
    CHECK(strstr(body, k_psk) != NULL);
    CHECK(strchr(body, '"') == NULL);
    CHECK(each_psk_is_hex64(body) == 1);
    snprintf(sec, sizeof sec, "%s/secrets/wifi.conf", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0600);
    CHECK(stf.st_uid == geteuid());
    snprintf(sec, sizeof sec, "%s/secrets", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0700);
    CHECK(mock.saw_save == 0);
    CHECK(strstr(mock.transcript, "ADD_NETWORK") == NULL);
    CHECK(strstr(mock.transcript, "SET_NETWORK") == NULL);
    CHECK(strstr(mock.transcript, "SELECT_NETWORK") == NULL);
    CHECK(strstr(mock.transcript, "RECONFIGURE") == NULL);
    ln = read(logfd, log, sizeof log - 1);
    if (ln < 0) ln = 0;
    log[ln] = 0;
    close(logfd);
    leaked = strstr(log, k_secret) != NULL;
    boundary_note_stderr(log);
    CHECK(leaked == 0);

    {
        char evbuf[2048];
        ssize_t en = read(ifd, evbuf, sizeof evbuf);
        int seq = 0;
        size_t off = 0;
        CHECK(en > 0);
        while (en > 0 && off < (size_t)en) {
            struct inotify_event *ev = (struct inotify_event *)(evbuf + off);
            if (ev->wd == wd_sec && (ev->mask & IN_MOVED_TO) && ev->len &&
                strcmp(ev->name, "wifi.conf") == 0 && rename_at < 0)
                rename_at = seq;
            if (ev->wd == wd_run && (ev->mask & (IN_CREATE | IN_ATTRIB)) && ev->len &&
                strcmp(ev->name, "wpa-reapply") == 0 && touch_at < 0)
                touch_at = seq;
            seq++;
            off += sizeof(*ev) + ev->len;
        }
    }
    CHECK(rename_at >= 0 && touch_at > rename_at);
    close(ifd);

    CHECK(getsockopt(pf_wpa_fd(w), SOL_SOCKET, SO_ACCEPTCONN, &acc, &alen) == 0);
    CHECK(acc == 0);
    acc = 0;
    CHECK(getsockopt(pf_wpa_mon_fd(w), SOL_SOCKET, SO_ACCEPTCONN, &acc, &alen) == 0);
    CHECK(acc == 0);
    CHECK(pf_wpa_mon_fd(w) != pf_wpa_fd(w));
    CHECK(strncmp(pf_wpa_client_path(w), run, strlen(run)) == 0);
    CHECK(strstr(pf_wpa_client_path(w), "/wpa/") != NULL);
    CHECK(no_listener());

    mock_event(&mock, "<3>CTRL-EVENT-DISCONNECTED bssid=11:11:11:11:11:11 reason=3 locally_generated=1\n");
    pump_checked(w, now);
    CHECK(pf_wpa_link_up(w) == 0);
    {
        pf_slide_t *slide = pf_slide_new(1);
        pf_slide_set_link(slide, 1, 1, now);
        pf_slide_set_link(slide, 0, 1, now);
        CHECK(pf_slide_view(slide, now + 119999) == PF_VIEW_WIFI);
        CHECK(pf_slide_view(slide, now + 120000) == PF_VIEW_WIFI);
        CHECK(strcmp(pf_slide_screen(slide, now + 120000), "20w-no-wifi") == 0);
        CHECK(pf_slide_view(slide, now + 130000) == PF_VIEW_WIFI);
        pf_slide_free(slide);
    }

    snprintf(run, sizeof run, "%s/run/wpa-reapply", root);
    oldts[0].tv_sec = 1000;
    oldts[0].tv_nsec = 0;
    oldts[1] = oldts[0];
    CHECK(utimensat(AT_FDCWD, run, oldts, 0) == 0);
    CHECK(pf_wpa_forget(w, k_ssid) == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    CHECK(strstr(body, expect) == NULL);
    CHECK(strncmp(body, "v=1\n", 4) == 0);
    CHECK(stat(run, &stf) == 0);
    CHECK(stf.st_mtime > oldts[0].tv_sec);
    snprintf(sec, sizeof sec, "%s/secrets/wifi.conf", cfg);
    CHECK(stat(sec, &stf) == 0);
    CHECK((stf.st_mode & 0777) == 0600);

    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_wrong_and_missing(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 300000;
    int i;
    be_status_t st = BE_OK;
    int ups;
    snprintf(cfg, sizeof cfg, "%s/bad", root);
    snprintf(run, sizeof run, "%s/bad-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/bad.sock", root);
    snprintf(resolv, sizeof resolv, "%s/bad.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_WRONG;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    ups = pf_network_up_count();
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    CHECK(!creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    pf_wpa_free(w);
    mock_close(&mock);

    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_MISSING;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_NOT_FOUND);
    CHECK(!creds_exist(cfg));
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_resolv_timeout(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 500000;
    int i;
    be_status_t st = BE_OK;
    int ups;
    snprintf(cfg, sizeof cfg, "%s/to", root);
    snprintf(run, sizeof run, "%s/to-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/to.sock", root);
    snprintf(resolv, sizeof resolv, "%s/to.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    write_resolv(resolv, "search example.test\n");
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    ups = pf_network_up_count();
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    now += 20000;
    for (i = 0; i < 6; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_UNREACHABLE);
    CHECK(!creds_exist(cfg));
    CHECK(pf_network_up_count() == ups);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* A COMPLETED STATUS for another SSID that never changes fails at the grace,
   not after the 20 s address wait. */
static void test_other_network_persistent(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1100000;
    int i;
    be_status_t st = BE_OK;
    snprintf(cfg, sizeof cfg, "%s/other", root);
    snprintf(run, sizeof run, "%s/other-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/other.sock", root);
    snprintf(resolv, sizeof resolv, "%s/other.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    snprintf(mock.status_other, sizeof mock.status_other, "%s", "pf1007-lab");
    mock.status_other_n = -1;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "example-guest", k_secret, now) == BE_OK);
    for (i = 0; i < 30; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_phase(w) == 0);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    CHECK(pf_wpa_next_ms(w, now + 3999) == 1);
    for (i = 0; i < 6; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 3999);
    }
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    for (i = 0; i < 8; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 4000);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OTHER_NETWORK);
    CHECK(st != BE_UNREACHABLE);
    CHECK(!creds_exist(cfg));
    pf_wpa_free(w);
    mock_close(&mock);
}

/* The first COMPLETED SSID can be the previous network. A later STATUS for
   the request, still inside the grace, is a successful join. */
static void test_other_network_transient(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1200000;
    int i;
    be_status_t st = BE_OK;
    snprintf(cfg, sizeof cfg, "%s/trans", root);
    snprintf(run, sizeof run, "%s/trans-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/trans.sock", root);
    snprintf(resolv, sizeof resolv, "%s/trans.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    snprintf(mock.status_other, sizeof mock.status_other, "%s", "pf1007-lab");
    mock.status_other_n = 1;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "example-guest", k_secret, now) == BE_OK);
    for (i = 0; i < 30; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    CHECK(pf_wpa_connect_busy(w) == 1);
    write_resolv(resolv, "nameserver 192.0.2.1\n");
    for (i = 0; i < 16; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_wpa_link_up(w) == 1);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* Already on A. STATUS keeps reporting A for longer than the grace, and this
   attempt has not seen CONNECTED or DISCONNECTED. That must not be
   BE_OTHER_NETWORK. After those events, B completes. */
static void test_other_network_stale_before_event(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1400000;
    int i;
    be_status_t st = BE_OK;
    snprintf(cfg, sizeof cfg, "%s/stale", root);
    snprintf(run, sizeof run, "%s/stale-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/stale.sock", root);
    snprintf(resolv, sizeof resolv, "%s/stale.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.selected = 1;
    mock.hold_link_event = 1;
    snprintf(mock.status_other, sizeof mock.status_other, "%s", "pf1007-lab");
    mock.status_other_n = -1;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "example-guest", k_secret, now) == BE_OK);
    for (i = 0; i < 30; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_phase(w) == 0);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    for (i = 0; i < 8; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 6000);
    }
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_phase(w) == 0);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    mock.status_other[0] = 0;
    mock.status_other_n = 0;
    mock_event(&mock, "<3>CTRL-EVENT-DISCONNECTED bssid=11:11:11:11:11:11 reason=3 locally_generated=1\n");
    mock_event(&mock, "<3>CTRL-EVENT-CONNECTED - Connection to 22:22:22:22:22:22 completed\n");
    for (i = 0; i < 30; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 6000);
        if (pf_wpa_connect_phase(w) == 1) break;
    }
    CHECK(pf_wpa_connect_phase(w) == 1);
    CHECK(pf_wpa_connect_busy(w) == 1);
    write_resolv(resolv, "nameserver 192.0.2.1\n");
    for (i = 0; i < 16; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 6000);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(st != BE_OTHER_NETWORK);
    CHECK(pf_wpa_link_up(w) == 1);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_absent_and_timeout(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 700000;
    struct timespec a, b;
    int64_t us;
    int done = 0, n = 0;
    be_wifi_ap_t aps[8];
    snprintf(cfg, sizeof cfg, "%s/gone", root);
    snprintf(run, sizeof run, "%s/gone-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/gone.sock", root);
    snprintf(resolv, sizeof resolv, "%s/gone.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_ERR);
    CHECK(pf_wpa_radio_down(w) == 1);
    now += 2000;
    pump_checked(w, now);
    CHECK(pf_wpa_radio_down(w) == 1);
    CHECK(mock_bind(&mock, ctrl) == 0);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1 && n > 0);

    mock_close(&mock);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_ACTIVE, now) == BE_OK);
    pump_checked(w, now);
    CHECK(pf_wpa_radio_down(w) == 1);
    now += 2000;
    CHECK(mock_bind(&mock, ctrl) == 0);
    pump_checked(w, now);
    drive(w, &mock, now, 4);
    CHECK(pf_wpa_radio_down(w) == 0);
    done = 0;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1);

    mock.mode = M_SILENT;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_ACTIVE, now) == BE_OK);
    clock_gettime(CLOCK_MONOTONIC, &a);
    pump_checked(w, now);
    clock_gettime(CLOCK_MONOTONIC, &b);
    us = (b.tv_sec - a.tv_sec) * 1000000 + (b.tv_nsec - a.tv_nsec) / 1000;
    CHECK(us < 50000);
    now += 2000;
    pump_checked(w, now);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_ERR);
    mock_drain(&mock);

    mock.mode = M_PASSIVE;
    mock.passive_fails_left = 1;
    now += 1000;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 10);
    done = 0;
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 8, &n) == BE_OK && done == 1 && n > 0);

    pf_wpa_free(w);
    mock_close(&mock);
    CHECK(no_listener());
}

static void scan_warm(pf_wpa_t *w, mock_t *m, int64_t now) {
    int done = 0, n = 0;
    be_wifi_ap_t aps[16];
    CHECK(pf_wpa_scan_start(w, BE_SCAN_ACTIVE, now) == BE_OK);
    drive(w, m, now, 12);
    CHECK(pf_wpa_scan_poll(w, now, &done, aps, 16, &n) == BE_OK && done == 1 && n > 0);
}

static int connect_until(pf_wpa_t *w, mock_t *m, int64_t now, int rounds, int want_phase) {
    int i;
    for (i = 0; i < rounds; i++) {
        mock_serve(m);
        pump_checked(w, now);
        if (want_phase >= 0 && pf_wpa_connect_phase(w) == want_phase) return 1;
        if (want_phase < 0 && !pf_wpa_connect_busy(w)) return 1;
    }
    return 0;
}

/* SELECT OK is not 04e. The UI shows 04e only when connect_take is not BE_OK. */
static void test_ctrl_hardening(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], logp[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 900000;
    be_status_t st = BE_OK;
    int i, logfd, saved;
    char log[8192];
    ssize_t ln;
    const char *quoted = "ab\"cd\\efgh";
    const char *utf_pass = "caf\xc3\xa9-pass";
    const char *quoted_psk =
        "5a14402443a284717a8f33e5523def1bf460b9cc60f6b0f69aa60358079bf604";
    const char *raw_psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    snprintf(cfg, sizeof cfg, "%s/edge", root);
    snprintf(run, sizeof run, "%s/edge-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/edge.sock", root);
    snprintf(resolv, sizeof resolv, "%s/edge.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);

    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    scan_warm(w, &mock, now);
    mock.noise = 1;
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    snprintf(logp, sizeof logp, "%s/edge-log", root);
    logfd = open(logp, O_CREAT | O_TRUNC | O_RDWR, 0600);
    saved = dup(2);
    dup2(logfd, 2);
    CHECK(connect_until(w, &mock, now, 30, 1));
    CHECK(pf_wpa_connect_phase(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    write_resolv(resolv, "search example.test\n");
    for (i = 0; i < 16; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    dup2(saved, 2);
    close(saved);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    if (lseek(logfd, 0, SEEK_SET) < 0) ln = 0;
    ln = read(logfd, log, sizeof log - 1);
    if (ln < 0) ln = 0;
    log[ln] = 0;
    close(logfd);
    boundary_note_stderr(log);
    CHECK(strstr(log, k_secret) == NULL);
    CHECK(strstr(log, "unsolicited") != NULL);
    /* Join wait replies are STATUS (value). An OK is ATTACH, often already done. */
    CHECK(strstr(log, "wpa value\n") != NULL || strstr(log, "wpa OK\n") != NULL);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.noise = 0;
    mock.fail_psk = 0;
    mock.selected = 0;
    mock.transcript[0] = 0;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    scan_warm(w, &mock, now);
    mock.transcript[0] = 0;
    {
        int wipes = pf_wpa_test_set_wipes();
        char body[2048];
        CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
        CHECK(pf_wpa_test_set_wipes() > wipes);
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, k_psk) != NULL);
        CHECK(strchr(body, '"') == NULL);
        CHECK(strstr(body, k_secret) == NULL);
        CHECK(each_psk_is_hex64(body) >= 1);
        CHECK(strstr(mock.transcript, "ADD_NETWORK") == NULL);
        CHECK(strstr(mock.transcript, "SET_NETWORK") == NULL);
        CHECK(strstr(mock.transcript, "SELECT_NETWORK") == NULL);
        CHECK(strstr(mock.transcript, "RECONFIGURE") == NULL);
        pf_wpa_connect_cancel(w, now);
    }
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.fail_psk = 0;
    mock.mode = M_HOLD;
    mock.selected = 0;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 30 && !mock.selected; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(mock.selected == 1);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    pump_checked(w, now + 19999);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    for (i = 0; i < 4; i++) {
        mock_serve(&mock);
        pump_checked(w, now + 20000);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.mode = M_OK;
    mock.selected = 0;
    mock.saw_psk = 0;
    memset(mock.last_psk, 0, sizeof mock.last_psk);
    memset(mock.last_ssid, 0, sizeof mock.last_ssid);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    {
        int es = -1;
        char ep[180];
        snprintf(ep, sizeof ep, "%s/u2-quoted-err", root);
        CHECK(err_begin(ep, &es) == 0);
        st = connect_checked(w, "a\"b\\c", quoted, now);
        err_end(ep, es);
        CHECK(st == BE_OK);
    }
    {
        char body[2048];
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, quoted_psk) != NULL);
        CHECK(strstr(body, "6122625c63") != NULL);
        CHECK(strchr(body, '"') == NULL);
        CHECK(strstr(body, quoted) == NULL);
    }
    pf_wpa_connect_cancel(w, now);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.saw_psk = 0;
    memset(mock.last_psk, 0, sizeof mock.last_psk);
    memset(mock.last_ssid, 0, sizeof mock.last_ssid);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    {
        int es = -1;
        char ep[180];
        snprintf(ep, sizeof ep, "%s/u2-utf-err", root);
        CHECK(err_begin(ep, &es) == 0);
        st = connect_checked(w, "caf\xc3\xa9", utf_pass, now);
        err_end(ep, es);
        CHECK(st == BE_BAD_INPUT);
    }
    CHECK(mock.saw_psk == 0);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.saw_psk = 0;
    memset(mock.last_psk, 0, sizeof mock.last_psk);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    {
        int es = -1;
        char ep[180];
        snprintf(ep, sizeof ep, "%s/u2-raw-err", root);
        CHECK(err_begin(ep, &es) == 0);
        st = connect_checked(w, k_ssid, raw_psk, now);
        err_end(ep, es);
        CHECK(st == BE_OK);
    }
    {
        char body[2048];
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, raw_psk) != NULL);
        CHECK(strchr(body, '"') == NULL);
    }
    pf_wpa_connect_cancel(w, now);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.saw_sha = 0;
    mock.saw_sae_mgmt = 0;
    mock.saw_ieee = 0;
    mock.cap_sae = 1;
    memset(mock.last_key_mgmt, 0, sizeof mock.last_key_mgmt);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    scan_warm(w, &mock, now);
    CHECK(connect_checked(w, "mixed", k_secret, now) == BE_OK);
    {
        char body[2048];
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
        CHECK(strstr(body, k_psk) != NULL);
        CHECK(strstr(body, "sae_password") == NULL);
        CHECK(strstr(mock.transcript, "sae_password") == NULL);
    }
    CHECK(connect_until(w, &mock, now, 20, 1));
    write_resolv(resolv, "search mixed.test\n");
    for (i = 0; i < 20; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.saw_sha = 0;
    mock.saw_sae_mgmt = 0;
    mock.saw_ieee = 0;
    mock.cap_sae = 0;
    memset(mock.last_key_mgmt, 0, sizeof mock.last_key_mgmt);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    scan_warm(w, &mock, now);
    CHECK(connect_checked(w, "mixed", k_secret, now) == BE_OK);
    {
        char body[2048];
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
        CHECK(strstr(body, "SAE") == NULL);
        CHECK(strstr(mock.transcript, "sae_password") == NULL);
    }
    pf_wpa_connect_cancel(w, now);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* IEEE 802.11i KAT in wifi.conf, plus the key wipe on the write and a join timeout. */
static void test_psk_pbkdf2_kat(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1100000;
    int before, at_psk;
    be_status_t st = BE_OK;
    const char *kat =
        "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e";

    snprintf(cfg, sizeof cfg, "%s/kat", root);
    snprintf(run, sizeof run, "%s/kat-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/kat.sock", root);
    snprintf(resolv, sizeof resolv, "%s/kat.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    before = pf_wpa_test_set_wipes();
    {
        int es = -1;
        char ep[180];
        snprintf(ep, sizeof ep, "%s/u2-kat-err", root);
        CHECK(err_begin(ep, &es) == 0);
        st = connect_checked(w, "IEEE", "password", now);
        err_end(ep, es);
        CHECK(st == BE_OK);
    }
    {
        char body[512];
        CHECK(read_creds(cfg, body, sizeof body) == 0);
        CHECK(strstr(body, kat) != NULL);
        CHECK(strchr(body, '"') == NULL);
        CHECK(strstr(body, "password") == NULL);
        CHECK(each_psk_is_hex64(body) == 1);
    }
    CHECK(pf_wpa_test_set_wipes() > before);
    pf_wpa_connect_cancel(w, now);
    CHECK(!creds_exist(cfg));
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.mode = M_HOLD;
    mock.selected = 0;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    at_psk = pf_wpa_test_set_wipes();
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    CHECK(pf_wpa_test_set_wipes() > at_psk);
    at_psk = pf_wpa_test_set_wipes();
    CHECK(creds_exist(cfg));
    for (before = 0; before < 30 && !mock.selected; before++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(mock.selected == 1);
    CHECK(pf_wpa_connect_busy(w) == 1);
    pump_checked(w, now + 19999);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    for (before = 0; before < 4; before++) {
        mock_serve(&mock);
        pump_checked(w, now + 20000);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);
    CHECK(pf_wpa_test_set_wipes() == at_psk);
    CHECK(!creds_exist(cfg));
    pf_wpa_free(w);
    mock_close(&mock);
}

/* A 4-way handshake failure stays the wrong password. The file is rolled back. */
static void test_setup_not_wrong_password(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1200000;
    be_status_t st = BE_OK;
    int i;

    snprintf(cfg, sizeof cfg, "%s/setup", root);
    snprintf(run, sizeof run, "%s/setup-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/setup.sock", root);
    snprintf(resolv, sizeof resolv, "%s/setup.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);

    mock.mode = M_OK;
    mock.selected = 0;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 40 && !mock.selected; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(mock.selected == 1);
    mock_event(&mock, "<3>WPA: 4-Way Handshake failed\n");
    pump_checked(w, now);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_key_mgmt_flags(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    char body[2048];
    char hex[80];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1300000;
    const char *raw =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    snprintf(cfg, sizeof cfg, "%s/flags", root);
    snprintf(run, sizeof run, "%s/flags-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/flags.sock", root);
    snprintf(resolv, sizeof resolv, "%s/flags.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    scan_warm(w, &mock, now);
    mock.transcript[0] = 0;
    CHECK(connect_checked(w, "sha-sae", k_secret, now) == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    hex_of(hex, "sha-sae");
    CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
    CHECK(strstr(body, hex) != NULL);
    CHECK(each_psk_is_hex64(body) >= 1);
    CHECK(strstr(body, k_secret) == NULL);
    CHECK(strchr(body, '"') == NULL);
    CHECK(strstr(body, "sae_password") == NULL);
    CHECK(strstr(mock.transcript, "ADD_NETWORK") == NULL);
    CHECK(strstr(mock.transcript, "SELECT_NETWORK") == NULL);
    CHECK(strstr(mock.transcript, "RECONFIGURE") == NULL);
    CHECK(strstr(mock.transcript, "sae_password") == NULL);
    pf_wpa_connect_cancel(w, now);
    pf_wpa_free(w);
    mock_drain(&mock);

    mock.transcript[0] = 0;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "sha-sae", raw, now) == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    CHECK(strstr(body, raw) != NULL);
    CHECK(strstr(body, "key_mgmt=WPA-PSK") != NULL);
    CHECK(strchr(body, '"') == NULL);
    pf_wpa_connect_cancel(w, now);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_client_dir_mode(const char *root) {
    char run[180], ctrl[180], resolv[180], wpa_dir[200], real[200];
    mock_t mock;
    pf_wpa_t *w;
    struct stat st;
    int64_t now = 1400000;

    snprintf(run, sizeof run, "%s/mode-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/mode.sock", root);
    snprintf(resolv, sizeof resolv, "%s/mode.resolv", root);
    snprintf(wpa_dir, sizeof wpa_dir, "%s/wpa", run);
    mkdir(run, 0750);
    CHECK(mkdir(wpa_dir, 0777) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    CHECK(stat(wpa_dir, &st) == 0);
    CHECK((st.st_mode & 0777) == 0750);
    pf_wpa_free(w);
    mock_close(&mock);

    snprintf(run, sizeof run, "%s/link-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/link.sock", root);
    snprintf(wpa_dir, sizeof wpa_dir, "%s/wpa", run);
    snprintf(real, sizeof real, "%s/target", run);
    mkdir(run, 0750);
    CHECK(mkdir(real, 0750) == 0);
    CHECK(symlink("target", wpa_dir) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_ERR);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* PF1007 Frame wpa-gen acceptance: first line exactly v=1; each block is the
   network tag then exactly ssid_hex, key_mgmt (NONE or WPA-PSK), and for
   WPA-PSK psk (64 lowercase hex), in that order. A complete block may end
   with exactly chosen=1. At most one block in the file may carry it.
   Returns the number of blocks, or -1 if anything else is present. */
static int frame_format_ok(const char *b) {
    const char *nl;
    char ln[160];
    int blocks = 0, st = 0, open = 0, saw_chosen = 0;
    size_t i, n;
    if (strncmp(b, "v=1\n", 4) != 0) return -1;
    b += 4;
    while (*b) {
        nl = strchr(b, '\n');
        if (!nl) return -1;
        n = (size_t)(nl - b);
        if (n >= sizeof ln) return -1;
        memcpy(ln, b, n);
        ln[n] = 0;
        b = nl + 1;
        if (strcmp(ln, "network") == 0) {
            if (st == 1 || (st == 2 && !open)) return -1;
            st = 1;
            blocks++;
        } else if (st == 1 && strncmp(ln, "ssid_hex=", 9) == 0) {
            const char *v = ln + 9;
            size_t L = strlen(v);
            if (L == 0 || L % 2 || L > 64) return -1;
            for (i = 0; i < L; i++)
                if (!strchr("0123456789abcdef", v[i])) return -1;
            st = 2;
            open = -1;
        } else if (st == 2 && open == -1 && strncmp(ln, "key_mgmt=", 9) == 0) {
            if (strcmp(ln + 9, "NONE") == 0) open = 1;
            else if (strcmp(ln + 9, "WPA-PSK") == 0) open = 0;
            else return -1;
        } else if (st == 2 && open == 0 && strncmp(ln, "psk=", 4) == 0) {
            if (strlen(ln + 4) != 64) return -1;
            for (i = 4; ln[i]; i++)
                if (!strchr("0123456789abcdef", ln[i])) return -1;
            st = 3;
        } else if ((st == 4 || (st == 2 && open == 1)) && strcmp(ln, "chosen=1") == 0) {
            if (saw_chosen) return -1;
            saw_chosen = 1;
            st = 5;
        } else {
            return -1;
        }
        if (st == 3) st = 4;
    }
    if (st == 1 || (st == 2 && open != 1)) return -1;
    return blocks;
}

static void test_frame_format_checker(void) {
    CHECK(frame_format_ok("v=1\n") == 0);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=4775657374\nkey_mgmt=NONE\n") == 1);
    CHECK(frame_format_ok("network\nssid_hex=41\nkey_mgmt=NONE\n") == -1);
    CHECK(frame_format_ok("v=2\nnetwork\nssid_hex=41\nkey_mgmt=NONE\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=WPA-PSK\npsk=\"password\"\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=WPA-PSK\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=SAE\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=NONE\npriority=1\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=NONE\nscan_ssid=1\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=4775657374\nkey_mgmt=NONE\nchosen=1\n") == 1);
    CHECK(frame_format_ok(
              "v=1\nnetwork\nssid_hex=41\nkey_mgmt=WPA-PSK\n"
              "psk=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
              "chosen=1\n") == 1);
    CHECK(frame_format_ok(
              "v=1\nnetwork\nssid_hex=41\nkey_mgmt=NONE\nchosen=1\n"
              "network\nssid_hex=42\nkey_mgmt=NONE\nchosen=1\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=NONE\nchosen=0\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nchosen=1\nkey_mgmt=NONE\n") == -1);
    CHECK(frame_format_ok("v=1\nnetwork\nssid_hex=41\nkey_mgmt=NONE\nchosen=1\nchosen=1\n") == -1);
}

/* Saved wifi.conf boundary. The U2 predicate that checks this file lives on
   test/efficiency-u1u2 (PR #7) and is not on this branch. These checks are
   that predicate for the saved file: every psk is 64 hex, no quoted
   passphrase, mode 0600. */
static void test_saved_psk_hex(const char *root) {
    const char *kat =
        "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e";
    const char *other_psk =
        "e608b7be425bcb50e73f5cfada2d2bbbedb0ec83c7a8b1813b1f620d1eab6645";
    const char *live_psk =
        "1fccef41c5ae56d69acbd7281bfa5913d78621ed752259181713427ef4380352";
    const char *raw_psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *quoted_file =
        "v=1\n"
        "network\n"
        "ssid_hex=49454545\n"
        "key_mgmt=WPA-PSK\n"
        "psk=\"password\"\n"
        "network\n"
        "ssid_hex=6f746865726e6574\n"
        "key_mgmt=WPA-PSK\n"
        "psk=otherpass\n"
        "network\n"
        "ssid_hex=4775657374\n"
        "key_mgmt=NONE\n";
    char cfg[160], run[160], ctrl[180], resolv[180];
    char body[2048];
    char before[2048];
    char expect[2048];
    char ssid_hex[80];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1500000;
    size_t nbefore = 0;
    int i;
    be_status_t st = BE_OK;

    /* Passphrase join stores the IEEE 802.11i KAT, not the passphrase. */
    snprintf(cfg, sizeof cfg, "%s/hex-kat", root);
    snprintf(run, sizeof run, "%s/hex-kat-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/hex-kat.sock", root);
    snprintf(resolv, sizeof resolv, "%s/hex-kat.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "IEEE", "password", now) == BE_OK);
    CHECK(connect_until(w, &mock, now, 40, 1));
    write_resolv(resolv, "nameserver 192.0.2.1\n");
    for (i = 0; i < 20 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    snprintf(expect, sizeof expect,
             "v=1\nnetwork\nssid_hex=49454545\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n", kat);
    CHECK(strcmp(body, expect) == 0);
    CHECK(strstr(body, "password") == NULL);
    CHECK(strchr(body, '"') == NULL);
    CHECK(each_psk_is_hex64(body) == 1);
    CHECK(frame_format_ok(body) == 1);
    CHECK(creds_mode(cfg) == 0600);
    pf_wpa_free(w);
    mock_close(&mock);

    /* A 64-hex entry is stored unchanged. */
    snprintf(cfg, sizeof cfg, "%s/hex-raw", root);
    snprintf(run, sizeof run, "%s/hex-raw-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/hex-raw.sock", root);
    snprintf(resolv, sizeof resolv, "%s/hex-raw.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "rawnet", raw_psk, now) == BE_OK);
    CHECK(connect_until(w, &mock, now, 40, 1));
    write_resolv(resolv, "nameserver 192.0.2.1\n");
    for (i = 0; i < 20 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    snprintf(expect, sizeof expect,
             "v=1\nnetwork\nssid_hex=7261776e6574\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n", raw_psk);
    CHECK(strcmp(body, expect) == 0);
    CHECK(each_psk_is_hex64(body) == 1);
    CHECK(frame_format_ok(body) == 1);
    CHECK(strchr(body, '"') == NULL);
    CHECK(creds_mode(cfg) == 0600);
    pf_wpa_free(w);
    mock_close(&mock);

    /* Successful join rewrites a quoted passphrase and every other stored
       passphrase. The joined passphrase is not the one in the old IEEE block,
       so that KAT comes from the file. The open block stays without a psk. */
    snprintf(cfg, sizeof cfg, "%s/hex-mig", root);
    snprintf(run, sizeof run, "%s/hex-mig-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/hex-mig.sock", root);
    snprintf(resolv, sizeof resolv, "%s/hex-mig.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    CHECK(plant_creds(cfg, quoted_file) == 0);
    CHECK(creds_mode(cfg) == 0600);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    CHECK(connect_until(w, &mock, now, 40, 1));
    write_resolv(resolv, "nameserver 192.0.2.1\n");
    for (i = 0; i < 20 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    hex_of(ssid_hex, k_ssid);
    snprintf(expect, sizeof expect,
             "v=1\n"
             "network\nssid_hex=49454545\nkey_mgmt=WPA-PSK\npsk=%s\n"
             "network\nssid_hex=6f746865726e6574\nkey_mgmt=WPA-PSK\npsk=%s\n"
             "network\nssid_hex=4775657374\nkey_mgmt=NONE\n"
             "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n",
             kat, other_psk, ssid_hex, live_psk);
    CHECK(strcmp(body, expect) == 0);
    CHECK(strstr(body, "password") == NULL);
    CHECK(strstr(body, "otherpass") == NULL);
    CHECK(strstr(body, k_secret) == NULL);
    CHECK(strchr(body, '"') == NULL);
    CHECK(each_psk_is_hex64(body) == 3);
    CHECK(frame_format_ok(body) == 4);
    CHECK(creds_mode(cfg) == 0600);
    pf_wpa_free(w);
    mock_close(&mock);

    /* A failed join does not rewrite. The quoted file stays byte-identical. */
    snprintf(cfg, sizeof cfg, "%s/hex-fail", root);
    snprintf(run, sizeof run, "%s/hex-fail-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/hex-fail.sock", root);
    snprintf(resolv, sizeof resolv, "%s/hex-fail.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    pf_config_set_dir(cfg);
    CHECK(plant_creds(cfg, quoted_file) == 0);
    CHECK(read_creds(cfg, before, sizeof before) == 0);
    nbefore = strlen(before);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_WRONG;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "IEEE", "password", now) == BE_OK);
    for (i = 0; i < 30 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    CHECK(strlen(body) == nbefore && memcmp(body, before, nbefore) == 0);
    CHECK(strcmp(body, quoted_file) == 0);
    CHECK(frame_format_ok(body) == -1); /* planted legacy file, untouched */
    CHECK(strstr(body, "psk=\"password\"") != NULL);
    CHECK(creds_mode(cfg) == 0600);
    pf_wpa_free(w);
    mock_close(&mock);
}

static int no_apply_cmds(const mock_t *m) {
    const char *t = m ? m->transcript : "";
    if (strstr(t, "ADD_NETWORK")) return 0;
    if (strstr(t, "SET_NETWORK")) return 0;
    if (strstr(t, "SELECT_NETWORK")) return 0;
    if (strstr(t, "RECONFIGURE")) return 0;
    return 1;
}

static void tally_watch(int ifd, int wd_sec, int wd_run, int *renames, int *creates) {
    char evbuf[4096];
    ssize_t en;
    size_t off = 0;
    *renames = 0;
    *creates = 0;
    en = read(ifd, evbuf, sizeof evbuf);
    if (en < 0) return;
    while (off < (size_t)en) {
        struct inotify_event *ev = (struct inotify_event *)(evbuf + off);
        if (ev->wd == wd_sec && (ev->mask & IN_MOVED_TO) && ev->len &&
            strcmp(ev->name, "wifi.conf") == 0)
            (*renames)++;
        if (ev->wd == wd_run && (ev->mask & IN_CREATE) && ev->len &&
            strcmp(ev->name, "wpa-reapply") == 0)
            (*creates)++;
        off += sizeof(*ev) + ev->len;
    }
}

/* One connect writes wifi.conf once, touches reapply once, and sends no apply command. */
static void test_one_apply(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], sec[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1600000;
    int ifd, wd_sec, wd_run, renames = 0, creates = 0, i;
    int applies;
    be_status_t st = BE_ERR;
    snprintf(cfg, sizeof cfg, "%s/one", root);
    snprintf(run, sizeof run, "%s/one-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/one.sock", root);
    snprintf(resolv, sizeof resolv, "%s/one.resolv", root);
    snprintf(sec, sizeof sec, "%s/secrets", cfg);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    mkdir(sec, 0700);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    wd_sec = inotify_add_watch(ifd, sec, IN_MOVED_TO);
    wd_run = inotify_add_watch(ifd, run, IN_CREATE);
    CHECK(ifd >= 0 && wd_sec >= 0 && wd_run >= 0);
    applies = pf_wpa_test_applies();
    mock.transcript[0] = 0;
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    CHECK(connect_until(w, &mock, now, 30, 1));
    write_resolv(resolv, "nameserver 192.0.2.10\n");
    for (i = 0; i < 16 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_wpa_test_applies() == applies + 1);
    CHECK(no_apply_cmds(&mock));
    CHECK(mock.adds == 0);
    tally_watch(ifd, wd_sec, wd_run, &renames, &creates);
    CHECK(renames == 1);
    CHECK(creates == 1);
    close(ifd);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* Three explicit connects rewrite the file and never allocate a network id. */
static void test_three_connects_no_netid(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    char ns[64];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1700000;
    int i, n;
    int applies;
    be_status_t st = BE_ERR;
    snprintf(cfg, sizeof cfg, "%s/three", root);
    snprintf(run, sizeof run, "%s/three-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/three.sock", root);
    snprintf(resolv, sizeof resolv, "%s/three.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    applies = pf_wpa_test_applies();
    mock.transcript[0] = 0;
    for (n = 0; n < 3; n++) {
        CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
        CHECK(connect_until(w, &mock, now, 30, 1));
        snprintf(ns, sizeof ns, "nameserver 192.0.2.%d\n", 20 + n);
        write_resolv(resolv, ns);
        for (i = 0; i < 16 && pf_wpa_connect_busy(w); i++) {
            mock_serve(&mock);
            pump_checked(w, now);
        }
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    }
    CHECK(pf_wpa_test_applies() == applies + 3);
    CHECK(no_apply_cmds(&mock));
    CHECK(mock.adds == 0);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_ctrl_path(void) {
    const char *old = getenv("PF_WPA_CTRL");
    char saved[200];
    int had = 0;
    pf_wpa_t *w;
    if (old && old[0]) {
        snprintf(saved, sizeof saved, "%s", old);
        had = 1;
    }
    unsetenv("PF_WPA_CTRL");
    w = pf_wpa_new();
    CHECK(w != NULL);
    CHECK(strcmp(pf_wpa_ctrl_path(w), "/run/wpa_supplicant/wlan0") == 0);
    pf_wpa_free(w);
    if (had) setenv("PF_WPA_CTRL", saved, 1);
}

static void test_source_guard(void) {
    FILE *f = fopen("backend/wpa_ctrl.c", "r");
    char *buf;
    size_t n;
    CHECK(f != NULL);
    if (!f) return;
    buf = malloc(256 * 1024);
    CHECK(buf != NULL);
    if (!buf) {
        fclose(f);
        return;
    }
    n = fread(buf, 1, 256 * 1024 - 1, f);
    buf[n] = 0;
    fclose(f);
    CHECK(strstr(buf, "ADD_NETWORK") == NULL);
    CHECK(strstr(buf, "SELECT_NETWORK") == NULL);
    CHECK(strstr(buf, "RECONFIGURE") == NULL);
    free(buf);
}

/* Opening Wi-Fi while that SSID is already saved does not apply again. */
static void test_open_wifi_while_connected_no_disconnect(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    char before[2048], after[2048], plant[512], hex[80];
    char reapply[200];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1800000;
    int on = 0, i, applies;
    char ssid[64];
    snprintf(cfg, sizeof cfg, "%s/open", root);
    snprintf(run, sizeof run, "%s/open-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/open.sock", root);
    snprintf(resolv, sizeof resolv, "%s/open.resolv", root);
    snprintf(reapply, sizeof reapply, "%s/wpa-reapply", run);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    hex_of(hex, k_ssid);
    snprintf(plant, sizeof plant,
             "v=1\nnetwork\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n", hex, k_psk);
    CHECK(plant_creds(cfg, plant) == 0);
    CHECK(read_creds(cfg, before, sizeof before) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.idle_completed = 1;
    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", k_ssid);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    applies = pf_wpa_test_applies();
    mock.transcript[0] = 0;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 6);
    pf_wpa_refresh(w);
    for (i = 0; i < 8; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_already(w, k_ssid) == 1);
    CHECK(pf_wpa_status(w, &on, ssid, sizeof ssid) == BE_OK);
    CHECK(on == 1 && strcmp(ssid, k_ssid) == 0);
    CHECK(pf_wpa_test_applies() == applies);
    CHECK(access(reapply, F_OK) != 0);
    CHECK(read_creds(cfg, after, sizeof after) == 0);
    CHECK(strcmp(before, after) == 0);
    CHECK(no_apply_cmds(&mock));
    CHECK(mock.adds == 0);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* Saved wifi.conf plus a fresh STATUS of DISCONNECTED is not connected. */
static void test_saved_disconnected(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    char plant[512], hex[80];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 1900000;
    int on = 1, i, saved = 0;
    char ssid[64];
    snprintf(cfg, sizeof cfg, "%s/saved-disconnected", root);
    snprintf(run, sizeof run, "%s/saved-disconnected-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/saved-disconnected.sock", root);
    snprintf(resolv, sizeof resolv, "%s/saved-disconnected.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    hex_of(hex, k_ssid);
    snprintf(plant, sizeof plant,
             "v=1\nnetwork\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n", hex, k_psk);
    CHECK(plant_creds(cfg, plant) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.idle_completed = 0;
    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", k_ssid);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    mock.transcript[0] = 0;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 6);
    pf_wpa_refresh(w);
    for (i = 0; i < 8; i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    snprintf(ssid, sizeof ssid, "stale");
    CHECK(strstr(mock.transcript, "STATUS") != NULL);
    CHECK(pf_wpa_status(w, &on, ssid, sizeof ssid) == BE_OK);
    CHECK(on == 0);
    CHECK(ssid[0] == 0);
    CHECK(pf_wpa_link_up(w) == 0);
    CHECK(pf_wpa_already(w, k_ssid) == 0);
    saved = pf_wpa_saved(w, k_ssid);
    CHECK(saved == 1);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* CISO #17: anything but COMPLETED with a non-empty SSID clears the STA cache. */
static void test_status_clears_sta(void) {
    pf_wpa_t *w = pf_wpa_new();
    char ssid[64];
    CHECK(w != NULL);
    if (!w) return;
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=COMPLETED\nssid=Smith Home\n", ssid, sizeof ssid) == 1);
    CHECK(strcmp(ssid, "Smith Home") == 0);
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=COMPLETED\nssid=\n", ssid, sizeof ssid) == 0);
    CHECK(ssid[0] == 0);
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=COMPLETED\nssid=Smith Home\n", ssid, sizeof ssid) == 1);
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=COMPLETED\n", ssid, sizeof ssid) == 0);
    CHECK(ssid[0] == 0);
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=COMPLETED\nssid=Smith Home\n", ssid, sizeof ssid) == 1);
    CHECK(pf_wpa_test_status_sta(w, "wpa_state=SCANNING\nssid=Smith Home\n", ssid, sizeof ssid) == 0);
    CHECK(ssid[0] == 0);
    pf_wpa_free(w);
}

static void test_wipe_secrets(void) {
    pf_wpa_t *w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) return;
    pf_wpa_test_plant_secrets(w);
    CHECK(pf_wpa_test_secrets_clear(w) == 0);
    pf_wpa_wipe_secrets(w);
    CHECK(pf_wpa_test_secrets_clear(w) == 1);
    pf_wpa_free(w);
}

static int write_all(const char *path, const void *buf, size_t n, mode_t mode) {
    int fd;
    size_t off = 0;
    fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0) return -1;
    while (off < n) {
        ssize_t wr = write(fd, (const char *)buf + off, n - off);
        if (wr < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (wr == 0) {
            close(fd);
            return -1;
        }
        off += (size_t)wr;
    }
    if (close(fd) != 0) return -1;
    return 0;
}

static int read_exact_file(const char *path, char *buf, size_t cap, size_t *nlen) {
    struct stat st;
    int fd;
    ssize_t n;
    if (!buf || cap < 1) return -1;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (st.st_size < 0 || (size_t)st.st_size >= cap) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    n = read(fd, buf, cap - 1);
    if (close(fd) != 0) return -1;
    if (n < 0 || (size_t)n != (size_t)st.st_size) return -1;
    buf[n] = 0;
    if (nlen) *nlen = (size_t)n;
    return 0;
}

/* Exact ssid_hex line. The passphrase and every stored key stay out of it. */
static void expect_marker(const char *path, const char *ssid, const char *pass, const char *cfg) {
    char got[160];
    char want[160];
    char hex[96];
    char body[4096];
    size_t n = 0;
    struct stat st;
    int nw;
    int psks = 0;
    const char *p;
    CHECK(lstat(path, &st) == 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK((st.st_mode & 0777) == 0644);
    CHECK(read_exact_file(path, got, sizeof got, &n) == 0);
    hex_of(hex, ssid);
    nw = snprintf(want, sizeof want, "ssid_hex=%s\n", hex);
    CHECK(nw > 0 && (size_t)nw < sizeof want);
    CHECK(n == (size_t)nw);
    CHECK(memcmp(got, want, n) == 0);
    CHECK(strstr(got, "psk") == NULL);
    CHECK(pass != NULL && strstr(got, pass) == NULL);
    CHECK(read_creds(cfg, body, sizeof body) == 0);
    p = body;
    while ((p = strstr(p, "psk=")) != NULL) {
        char psk[65];
        size_t i;
        int hexok = 1;
        p += 4;
        if (strlen(p) < 64) hexok = 0;
        for (i = 0; hexok && i < 64; i++) {
            char c = p[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) hexok = 0;
        }
        CHECK(hexok);
        if (!hexok) return;
        memcpy(psk, p, 64);
        psk[64] = 0;
        CHECK(strstr(got, psk) == NULL);
        psks++;
        p += 64;
    }
    CHECK(psks >= 1);
}

/* A later connect while this join is still open reverts wifi.conf, so the
   SSID looks new and would take a marker even when the key changed. */
static void finish_join(pf_wpa_t *w, mock_t *m, int64_t now, const char *resolv, const char *body) {
    int i;
    be_status_t st = BE_ERR;
    CHECK(connect_until(w, m, now, 40, 1));
    write_resolv(resolv, body);
    for (i = 0; i < 16 && pf_wpa_connect_busy(w); i++) {
        mock_serve(m);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_wpa_connect_busy(w) == 0);
}

static void expect_empty_marker(const char *path) {
    char got[8];
    size_t n = 1;
    struct stat st;
    CHECK(lstat(path, &st) == 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK(st.st_size == 0);
    CHECK(read_exact_file(path, got, sizeof got, &n) == 0);
    CHECK(n == 0);
}

static void test_reapply_marker(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], sec[180], re[200];
    char big[512];
    char s32[33];
    const char *quoted = "spot \"a\"";
    const char bin[] = "\x01\xff";
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2100000;
    int i;
    be_status_t st = BE_ERR;
    snprintf(cfg, sizeof cfg, "%s/marker-cfg", root);
    snprintf(run, sizeof run, "%s/marker-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/marker.sock", root);
    snprintf(resolv, sizeof resolv, "%s/marker.resolv", root);
    snprintf(sec, sizeof sec, "%s/secrets", cfg);
    snprintf(re, sizeof re, "%s/wpa-reapply", run);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    mkdir(sec, 0700);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) {
        mock_close(&mock);
        return;
    }
    wpa_paths(w, ctrl, run, resolv);

    memset(big, 'Z', sizeof big);
    CHECK(write_all(re, big, sizeof big, 0644) == 0);
    {
        struct stat before;
        CHECK(lstat(re, &before) == 0 && before.st_size == (off_t)sizeof big);
    }
    CHECK(connect_checked(w, "alpha-net", k_secret, now) == BE_OK);
    expect_marker(re, "alpha-net", k_secret, cfg);

    CHECK(strchr(quoted, ' ') != NULL && strchr(quoted, '"') != NULL);
    CHECK(connect_checked(w, quoted, k_secret, now) == BE_OK);
    expect_marker(re, quoted, k_secret, cfg);

    CHECK(strlen(bin) == 2);
    CHECK((unsigned char)bin[0] == 0x01 && (unsigned char)bin[1] == 0xff);
    CHECK(connect_checked(w, bin, k_secret, now) == BE_OK);
    expect_marker(re, bin, k_secret, cfg);

    memset(s32, 'n', 32);
    s32[32] = 0;
    CHECK(strlen(s32) == 32);
    CHECK(connect_checked(w, s32, k_secret, now) == BE_OK);
    expect_marker(re, s32, k_secret, cfg);

    pf_wpa_connect_cancel(w, now);
    expect_empty_marker(re);

    CHECK(connect_checked(w, "alpha-net", k_secret, now) == BE_OK);
    CHECK(connect_until(w, &mock, now, 30, 1));
    write_resolv(resolv, "search placeholder.test\n");
    for (i = 0; i < 16 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
    CHECK(pf_wpa_link_up(w) == 1);
    expect_marker(re, "alpha-net", k_secret, cfg);
    CHECK(pf_wpa_forget(w, "alpha-net") == BE_OK);
    CHECK(pf_wpa_link_up(w) == 0);
    expect_empty_marker(re);

    /* Same SSID, different key: the screen never does this (begin_connect
       returns when the SSID is joined or saved). The backend must not leave
       a marker, or the watcher skips and the new key never loads. */
    {
        const char *ssid = "ssid-a";
        const char *pass1 = "placeholder-pass-1";
        const char *pass2 = "placeholder-pass-2";
        char before[4096], after[4096];
        const char *psk1, *psk2;

        CHECK(connect_checked(w, ssid, pass1, now) == BE_OK);
        expect_marker(re, ssid, pass1, cfg);
        CHECK(read_creds(cfg, before, sizeof before) == 0);
        finish_join(w, &mock, now, resolv, "search placeholder-1.test\n");
        expect_marker(re, ssid, pass1, cfg);

        CHECK(connect_checked(w, ssid, pass2, now) == BE_OK);
        expect_empty_marker(re);
        CHECK(read_creds(cfg, after, sizeof after) == 0);
        psk1 = strstr(before, "psk=");
        psk2 = strstr(after, "psk=");
        CHECK(psk1 != NULL && psk2 != NULL);
        CHECK(strncmp(psk1, psk2, 68) != 0);
        finish_join(w, &mock, now, resolv, "search placeholder-2.test\n");
        expect_empty_marker(re);

        CHECK(connect_checked(w, ssid, pass2, now) == BE_OK);
        expect_marker(re, ssid, pass2, cfg);
        finish_join(w, &mock, now, resolv, "search placeholder-3.test\n");
        expect_marker(re, ssid, pass2, cfg);

        CHECK(connect_checked(w, ssid, "", now) == BE_OK);
        expect_empty_marker(re);
        finish_join(w, &mock, now, resolv, "search placeholder-4.test\n");
        expect_empty_marker(re);
        CHECK(read_creds(cfg, after, sizeof after) == 0);
        CHECK(strstr(after, "key_mgmt=NONE") != NULL);
        CHECK(strstr(after, "psk=") == NULL);

        CHECK(connect_checked(w, ssid, pass2, now) == BE_OK);
        expect_empty_marker(re);
        CHECK(read_creds(cfg, after, sizeof after) == 0);
        CHECK(strstr(after, "key_mgmt=WPA-PSK") != NULL);
        CHECK(strstr(after, "psk=") != NULL);
        CHECK(strstr(after, pass1) == NULL);
        CHECK(strstr(after, pass2) == NULL);
        finish_join(w, &mock, now, resolv, "search placeholder-5.test\n");
        expect_empty_marker(re);
    }

    /* A quoted passphrase is not the stored 64-hex key. Same SSID, same
       passphrase: key_changed, so the marker stays empty. */
    {
        const char *ssid = "ssid-q";
        const char *pass = "placeholder-pass-q";
        char hex[80];
        char body[512];
        int nw;
        hex_of(hex, ssid);
        nw = snprintf(body, sizeof body,
                      "v=1\nnetwork\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=\"%s\"\n",
                      hex, pass);
        CHECK(nw > 0 && nw < (int)sizeof body);
        CHECK(plant_creds(cfg, body) == 0);
        CHECK(connect_checked(w, ssid, pass, now) == BE_OK);
        expect_empty_marker(re);
        finish_join(w, &mock, now, resolv, "search placeholder-q.test\n");
        expect_empty_marker(re);
    }

    /* key_mgmt=WPA-PSK and no psk line. The empty key differs from the new
       64-hex psk, so this connect is a key change and writes no marker.
       key_mgmt=NONE is already covered above. */
    {
        const char *ssid = "ssid-r";
        const char *pass = "placeholder-pass-q";
        char hex[80];
        char body[512];
        int nw;
        hex_of(hex, ssid);
        nw = snprintf(body, sizeof body,
                      "v=1\nnetwork\nssid_hex=%s\nkey_mgmt=WPA-PSK\n",
                      hex);
        CHECK(nw > 0 && nw < (int)sizeof body);
        CHECK(strstr(body, "psk=") == NULL);
        CHECK(plant_creds(cfg, body) == 0);
        CHECK(connect_checked(w, ssid, pass, now) == BE_OK);
        expect_empty_marker(re);
        finish_join(w, &mock, now, resolv, "search placeholder-r.test\n");
        expect_empty_marker(re);
    }

    {
        char target[200];
        char got[64];
        char ep[200];
        const char *sentinel = "sentinel-not-a-network\n";
        size_t tn = 0;
        int es = -1;
        struct stat lst;
        snprintf(target, sizeof target, "%s/reapply-target", root);
        snprintf(ep, sizeof ep, "%s/reapply-err", root);
        CHECK(write_all(target, sentinel, strlen(sentinel), 0644) == 0);
        CHECK(unlink(re) == 0);
        CHECK(symlink(target, re) == 0);
        CHECK(err_begin(ep, &es) == 0);
        st = connect_checked(w, "alpha-net", k_secret, now);
        fflush(stderr);
        {
            char err[2048];
            size_t en = 0;
            CHECK(read_exact_file(ep, err, sizeof err, &en) == 0);
            CHECK(strstr(err, "pf1007: wpa-reapply not touched") != NULL);
        }
        err_end(ep, es);
        /* A marker the frame cannot replace is an apply failure, distinct
           from a wrong password and from a generic join error. */
        CHECK(st == BE_APPLY);
        CHECK(lstat(re, &lst) == 0 && S_ISLNK(lst.st_mode));
        CHECK(read_exact_file(target, got, sizeof got, &tn) == 0);
        CHECK(tn == strlen(sentinel) && memcmp(got, sentinel, tn) == 0);
    }

    pf_wpa_free(w);
    mock_close(&mock);
}

/* One join's marker for the shell watcher. The directory is the caller's temp. */
int test_wpa_write_reapply_marker(const char *dir) {
    char cfg[192], run[192], ctrl[192], resolv[192], sec[192], ssid_path[192], re[220];
    const char *ssid = "qa \"net\"";
    const char *pass = "marker-pass-99";
    mock_t mock;
    pf_wpa_t *w;
    int n = 0, fail = 0;
    int64_t now = 2200000;
    if (!dir || !dir[0]) return -1;
    g_n = &n;
    g_fail = &fail;
    g_nsecrets = 0;
    g_scan_n = 0;
    g_bound = NULL;
    if (snprintf(cfg, sizeof cfg, "%s/cfg", dir) >= (int)sizeof cfg) return -1;
    if (snprintf(run, sizeof run, "%s/run", dir) >= (int)sizeof run) return -1;
    if (snprintf(ctrl, sizeof ctrl, "%s/ctrl.sock", dir) >= (int)sizeof ctrl) return -1;
    if (snprintf(resolv, sizeof resolv, "%s/resolv", dir) >= (int)sizeof resolv) return -1;
    if (snprintf(sec, sizeof sec, "%s/secrets", cfg) >= (int)sizeof sec) return -1;
    if (snprintf(ssid_path, sizeof ssid_path, "%s/ssid", dir) >= (int)sizeof ssid_path) return -1;
    if (snprintf(re, sizeof re, "%s/wpa-reapply", run) >= (int)sizeof re) return -1;
    if (strlen(run) >= 108 || strlen(ctrl) >= 108) return -1;
    if (mkdir(cfg, 0755) != 0 && errno != EEXIST) return -1;
    if (mkdir(run, 0750) != 0 && errno != EEXIST) return -1;
    if (mkdir(sec, 0700) != 0 && errno != EEXIST) return -1;
    config_dir(cfg);
    if (mock_bind(&mock, ctrl) != 0) return -1;
    w = pf_wpa_new();
    if (!w) {
        mock_close(&mock);
        return -1;
    }
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, ssid, pass, now) == BE_OK);
    expect_marker(re, ssid, pass, cfg);
    CHECK(write_all(ssid_path, ssid, strlen(ssid), 0644) == 0);
    pf_wpa_free(w);
    mock_close(&mock);
    return fail ? -1 : 0;
}

static void fail_wrong(pf_wpa_t *w, mock_t *m, int64_t now) {
    be_status_t st = BE_OK;
    int i;
    m->mode = M_WRONG;
    m->selected = 0;
    CHECK(connect_checked(w, k_ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 20; i++) {
        mock_serve(m);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
}

/* M_HOLD so the harness does not emit its own auth_failures=1. */
static void arm_hold_ssid(pf_wpa_t *w, mock_t *m, int64_t now, const char *ssid) {
    int i;
    m->mode = M_HOLD;
    m->selected = 0;
    CHECK(connect_checked(w, ssid, k_secret, now) == BE_OK);
    for (i = 0; i < 40 && !m->selected; i++) {
        mock_serve(m);
        pump_checked(w, now);
    }
    CHECK(m->selected == 1);
    CHECK(pf_wpa_connect_busy(w) == 1);
    for (i = 0; i < 12 && pf_wpa_next_ms(w, now) <= (uint32_t)2000; i++) {
        mock_serve(m);
        pump_checked(w, now);
    }
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, NULL) == 0);
    CHECK(pf_wpa_next_ms(w, now) > (uint32_t)2000);
    CHECK(m->have_mon == 1);
}

static void arm_hold(pf_wpa_t *w, mock_t *m, int64_t now) {
    arm_hold_ssid(w, m, now, k_ssid);
}

static void finish_joined(pf_wpa_t *w, mock_t *m, int64_t now, const char *resolv) {
    be_status_t st = BE_ERR;
    int i;
    m->mode = M_OK;
    mock_event(m, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
    CHECK(connect_until(w, m, now, 12, 1) == 1);
    write_resolv(resolv, "search example.test\n");
    for (i = 0; i < 12; i++) {
        mock_serve(m);
        pump_checked(w, now);
        if (!pf_wpa_connect_busy(w)) break;
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_OK);
}

/* A retry of an older wrong key must not fail the attempt that replaced it. */
static void test_stale_wrong_key(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2400000;
    be_status_t st = BE_OK;

    snprintf(cfg, sizeof cfg, "%s/stale", root);
    snprintf(run, sizeof run, "%s/stale-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/stale.sock", root);
    snprintf(resolv, sizeof resolv, "%s/stale.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);

    /* (c) another SSID, auth_failures=1, is not this attempt. */
    arm_hold(w, &mock, now);
    /* The phrase inside another event's ssid is not a handshake failure. */
    mock_event(&mock,
               "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=1 ssid=\"4-Way Handshake failed\" "
               "auth_failures=1 duration=10 reason=WRONG_KEY\n");
    pump_checked(w, now);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    mock_event(&mock,
               "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=1 ssid=\"Other Network\" "
               "auth_failures=1 duration=10 reason=WRONG_KEY\n");
    pump_checked(w, now);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    pump_checked(w, now + 2001);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    /* \\x2d decodes to the attempt SSID, so auth_failures=1 still fails it. */
    mock_event(&mock,
               "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit\\x2dtest-ssid\" "
               "auth_failures=1 duration=10 reason=WRONG_KEY\n");
    pump_checked(w, now + 2001);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

    /* (a) wrong key, then the same SSID with a stale burst, then a real join. */
    fail_wrong(w, &mock, now);
    arm_hold(w, &mock, now);
    mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
    mock_event(&mock,
               "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
               "auth_failures=2 duration=20 reason=WRONG_KEY\n");
    pump_checked(w, now);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    pump_checked(w, now + 2001);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    finish_joined(w, &mock, now + 2001, resolv);

    /* Success cleared the flag: a lone 4-way is the wrong password at once. */
    arm_hold(w, &mock, now + 3000);
    mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
    pump_checked(w, now + 3000);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

    /* (b) the new attempt's own burst is auth_failures=1 and fails now. */
    arm_hold(w, &mock, now + 4000);
    mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
    mock_event(&mock,
               "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
               "auth_failures=1 duration=10 reason=WRONG_KEY\n");
    pump_checked(w, now + 4000);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

    /* (d) no TEMP-DISABLED: the held 4-way fails when its deadline passes. */
    arm_hold(w, &mock, now + 5000);
    mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
    pump_checked(w, now + 5000);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    CHECK(pf_wpa_next_ms(w, now + 5000) == (uint32_t)2000);
    pump_checked(w, now + 5000 + 1999);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(pf_wpa_connect_take(w, &st) == 0);
    pump_checked(w, now + 5000 + 2001);
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

    /* auth_failures inside the SSID is not the field. Immediate and held. */
    {
        const char *embed = "unit auth_failures=2 x";
        int64_t t = now + 30000;
        arm_hold_ssid(w, &mock, t, embed);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit auth_failures=2 x\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        fail_wrong(w, &mock, t + 1000);
        arm_hold_ssid(w, &mock, t + 1000, embed);
        mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit auth_failures=2 x\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    }

    /* A second 4-way does not move the hold that started at t. */
    {
        int64_t t = now + 40000;
        fail_wrong(w, &mock, t);
        arm_hold(w, &mock, t);
        mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_next_ms(w, t) == (uint32_t)2000);
        mock_event(&mock, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n");
        pump_checked(w, t + 1500);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
        CHECK(pf_wpa_next_ms(w, t + 1500) == (uint32_t)500);
        pump_checked(w, t + 1999);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
        pump_checked(w, t + 2000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    }

    /* auth_failures=2x is not 2. A tab or the end of the line still ends it. */
    {
        int64_t t = now + 50000;
        arm_hold(w, &mock, t);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
                   "auth_failures=2x duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold(w, &mock, t + 1000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
                   "auth_failures=2\tduration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);

        arm_hold(w, &mock, t + 2000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" auth_failures=2");
        pump_checked(w, t + 2000);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
    }

    /* '_' for a non-ASCII join is the older substitution: not an SSID mismatch.
       A hex escape that decodes to a different SSID is another network. */
    {
        const char *utf = "unit-caf\xc3\xa9";
        int64_t t = now + 60000;
        arm_hold_ssid(w, &mock, t, utf);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf__\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold(w, &mock, t + 1000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"other\\x2dnet\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
    }

    /* Decoded bytes equal the join, including a non-ASCII SSID. A different
       decoded SSID is ignored. A value that does not decode is not stale
       on SSID grounds. */
    {
        const char *utf = "unit-caf\xc3\xa9";
        int64_t t = now + 80000;
        arm_hold_ssid(w, &mock, t, utf);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf\\xc3\\xa9\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold_ssid(w, &mock, t + 1000, utf);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf\\xc3\\xa8\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);

        arm_hold(w, &mock, t + 2000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test\\x4\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 2000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold(w, &mock, t + 3000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test\\xZZ\" "
                   "auth_failures=1 duration=10 reason=WRONG_KEY\n");
        pump_checked(w, t + 3000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    }

    /* reason= is the token after the SSID. AUTH* is a wrong key. Other reasons are not. */
    {
        int64_t t = now + 70000;
        arm_hold(w, &mock, t);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
                   "auth_failures=1 duration=10 reason=AUTH_FAILED\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold(w, &mock, t + 1000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
                   "auth_failures=1 duration=10 reason=CONN_FAILED\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);
    }

    /* Ambiguous lines are not dropped. Only a reason= token after the last
       quote selects the wrong password. No quote, or no such token, is an error. */
    {
        int64_t t = now + 100000;
        arm_hold(w, &mock, t);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED ssid=\"unit-test-ssid\" "
                   "reason=WRONG_KEY\n");
        pump_checked(w, t);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);

        arm_hold(w, &mock, t + 1000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"WRONG_KEY\" "
                   "note=\"AUTH\" reason=CONN_FAILED\n");
        pump_checked(w, t + 1000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);

        arm_hold(w, &mock, t + 2000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"WRONG_KEY AUTH\" "
                   "note=\"x\" auth_failures=1\n");
        pump_checked(w, t + 2000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);

        arm_hold(w, &mock, t + 3000);
        mock_event(&mock,
                   "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 reason=WRONG_KEY\n");
        pump_checked(w, t + 3000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);
    }

    /* pf_wpa_connect arms the 20 s join deadline. */
    {
        int64_t t = now + 120000;
        arm_hold(w, &mock, t);
        CHECK(pf_wpa_next_ms(w, t) == (uint32_t)20000);
        CHECK(pf_wpa_next_ms(w, t + 10000) == (uint32_t)10000);
        CHECK(pf_wpa_next_ms(w, t + 19999) == (uint32_t)1);
        pump_checked(w, t + 19999);
        CHECK(pf_wpa_connect_busy(w) == 1);
        CHECK(pf_wpa_connect_take(w, &st) == 0);
        pump_checked(w, t + 20000);
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_ERR);
    }

    pf_wpa_free(w);
    mock_close(&mock);
}

/* uid-substituted wpa-gen. Output is the generated supplicant file. */
static int run_wpa_gen_file(const char *in, char *out, size_t cap) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-gen-XXXXXX") != 0) dir[0] = 0;
    char passwd[256];
    char script[256];
    char genout[256];
    char cmd[1600];
    FILE *f;
    int st;
    size_t nread;
    unsigned me;
    if (!in || !out || cap < 2) return -1;
    out[0] = 0;
    if (!mkdtemp(dir)) return -1;
    me = (unsigned)getuid();
    snprintf(passwd, sizeof passwd, "%s/passwd", dir);
    snprintf(script, sizeof script, "%s/wg.sh", dir);
    snprintf(genout, sizeof genout, "%s/wpa.conf", dir);
    f = fopen(passwd, "w");
    if (!f) return -1;
    fprintf(f, "pf1007:x:%u:%u::/:/bin/false\n", me, me);
    if (fclose(f) != 0) return -1;
    if (chmod(in, 0600) != 0) return -1;
    snprintf(cmd, sizeof cmd,
             "sed 's#^PASSWD=/etc/passwd; WANT_USER=pf1007; DIR_UID=0;#"
             "PASSWD=%s; WANT_USER=pf1007; DIR_UID=%u;#' "
             "tools/frame/wpa-gen.sh > '%s' && chmod 700 '%s' && "
             "timeout 5 sh '%s' '%s' '%s'",
             passwd, me, script, script, script, in, genout);
    st = system(cmd);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) return -1;
    f = fopen(genout, "r");
    if (!f) return -1;
    nread = fread(out, 1, cap - 1, f);
    fclose(f);
    out[nread] = 0;
    return (int)nread;
}

/* A failed join restores the snapshot, so priorities stay byte-identical. */
static void test_priority_failed_join_keeps_file(const char *root) {
    const char *psk =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const char *lab = "7066313030372d6c6162";
    const char *guest = "6578616d706c652d6775657374";
    char cfg[160], run[160], ctrl[180], resolv[180], sec[200];
    char plant[1024];
    char before[2048], after[2048];
    char gen1[4096], gen2[4096];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2600000;
    int i, n1, n2;
    be_status_t st = BE_OK;
    snprintf(cfg, sizeof cfg, "%s/prio-fail", root);
    snprintf(run, sizeof run, "%s/prio-fail-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/prio-fail.sock", root);
    snprintf(resolv, sizeof resolv, "%s/prio-fail.resolv", root);
    snprintf(sec, sizeof sec, "%s/secrets/wifi.conf", cfg);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    snprintf(plant, sizeof plant,
             "v=1\n"
             "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
             "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n",
             lab, psk, guest, psk);
    CHECK(plant_creds(cfg, plant) == 0);
    CHECK(read_creds(cfg, before, sizeof before) == 0);
    CHECK(strcmp(before, plant) == 0);
    n1 = run_wpa_gen_file(sec, gen1, sizeof gen1);
    CHECK(n1 > 0);
    CHECK(strstr(gen1, "ssid=7066313030372d6c6162") != NULL);
    CHECK(strstr(gen1, "priority=2") != NULL);
    CHECK(strstr(gen1, "priority=1") != NULL);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_WRONG;
    w = pf_wpa_new();
    wpa_paths(w, ctrl, run, resolv);
    CHECK(connect_checked(w, "example-guest", k_secret, now) == BE_OK);
    for (i = 0; i < 30 && pf_wpa_connect_busy(w); i++) {
        mock_serve(&mock);
        pf_wpa_pump(w, now);
    }
    CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    CHECK(read_creds(cfg, after, sizeof after) == 0);
    CHECK(strcmp(after, before) == 0);
    n2 = run_wpa_gen_file(sec, gen2, sizeof gen2);
    CHECK(n2 == n1);
    CHECK(n2 > 0 && memcmp(gen1, gen2, (size_t)n2) == 0);
    pf_wpa_free(w);
    mock_close(&mock);
}

static int saved_block_kept(const char *cfg, const char *hex_b,
                           const char *psk_a, const char *psk_b) {
    char body[4096];
    const char *b;
    const char *ch;
    if (read_creds(cfg, body, sizeof body) != 0) return 0;
    if (!strstr(body, psk_a) || !strstr(body, psk_b)) return 0;
    b = strstr(body, hex_b);
    ch = strstr(body, "chosen=1");
    if (!b || !ch || ch < b) return 0;
    if (strstr(ch + 8, "chosen=1") != NULL) return 0;
    return 1;
}

/* A saved SSID that is not associated joins with its stored key.
   chosen moves. The psk lines stay. A wrong key puts the file back. */
static void test_saved_switch(const char *root) {
    const char *psk_a =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char *psk_b =
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    char cfg[160], run[160], ctrl[180], resolv[180], re[200];
    char hex_a[80], hex_b[80], plant[1024];
    char before[2048], after[2048];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2700000;
    be_status_t st = BE_ERR;
    CHECK(strlen(psk_a) == 64 && strlen(psk_b) == 64);
    snprintf(cfg, sizeof cfg, "%s/saved-switch", root);
    snprintf(run, sizeof run, "%s/saved-switch-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/saved-switch.sock", root);
    snprintf(resolv, sizeof resolv, "%s/saved-switch.resolv", root);
    snprintf(re, sizeof re, "%s/wpa-reapply", run);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    hex_of(hex_a, "saved-a");
    hex_of(hex_b, "saved-b");
    snprintf(plant, sizeof plant,
             "v=1\n"
             "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\nchosen=1\n"
             "network\nssid_hex=%s\nkey_mgmt=WPA-PSK\npsk=%s\n",
             hex_a, psk_a, hex_b, psk_b);
    CHECK(plant_creds(cfg, plant) == 0);
    CHECK(read_creds(cfg, before, sizeof before) == 0);
    CHECK(strcmp(before, plant) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) {
        mock_close(&mock);
        return;
    }
    wpa_paths(w, ctrl, run, resolv);

    CHECK(pf_wpa_connect_saved(w, "missing-net", now) == BE_ERR);
    CHECK(pf_wpa_connect_busy(w) == 0);
    CHECK(read_creds(cfg, after, sizeof after) == 0);
    CHECK(strcmp(after, before) == 0);
    CHECK(access(re, F_OK) != 0);

    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", "saved-b");
    CHECK(pf_wpa_connect_saved(w, "saved-b", now) == BE_OK);
    CHECK(pf_wpa_connect_busy(w) == 1);
    CHECK(saved_block_kept(cfg, hex_b, psk_a, psk_b));
    expect_marker(re, "saved-b", psk_a, cfg);
    finish_join(w, &mock, now, resolv, "search placeholder-saved.test\n");
    CHECK(pf_wpa_link_up(w) == 1);
    CHECK(saved_block_kept(cfg, hex_b, psk_a, psk_b));
    expect_marker(re, "saved-b", psk_a, cfg);
    pf_wpa_free(w);
    mock_close(&mock);

    CHECK(plant_creds(cfg, plant) == 0);
    CHECK(read_creds(cfg, before, sizeof before) == 0);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.mode = M_WRONG;
    w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) {
        mock_close(&mock);
        return;
    }
    wpa_paths(w, ctrl, run, resolv);
    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", "saved-b");
    st = pf_wpa_connect_saved(w, "saved-b", now);
    CHECK(st == BE_OK);
    if (st == BE_OK) {
        int i;
        expect_marker(re, "saved-b", psk_a, cfg);
        for (i = 0; i < 30 && pf_wpa_connect_busy(w); i++) {
            mock_serve(&mock);
            pump_checked(w, now);
        }
        CHECK(pf_wpa_connect_take(w, &st) == 1 && st == BE_WRONG_PASSWORD);
    }
    CHECK(read_creds(cfg, after, sizeof after) == 0);
    CHECK(strcmp(after, before) == 0);
    expect_empty_marker(re);
    pf_wpa_free(w);
    mock_close(&mock);
}

static void test_boot_resolv_race(const char *root);
static void test_reapply_touch_returns_apply(const char *root);

void test_wpa(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-wpa-XXXXXX") != 0) root[0] = 0;
    g_n = n;
    g_fail = fail;
    g_nsecrets = 0;
    g_scan_n = 0;
    g_bound = NULL;
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        (*g_fail)++;
        return;
    }
    test_parser();
    test_scan_and_connect(root);
    test_wrong_and_missing(root);
    test_resolv_timeout(root);
    test_other_network_persistent(root);
    test_other_network_transient(root);
    test_other_network_stale_before_event(root);
    test_absent_and_timeout(root);
    test_ctrl_hardening(root);
    test_psk_pbkdf2_kat(root);
    test_frame_format_checker();
    test_saved_psk_hex(root);
    test_setup_not_wrong_password(root);
    test_key_mgmt_flags(root);
    test_client_dir_mode(root);
    test_one_apply(root);
    test_three_connects_no_netid(root);
    test_ctrl_path();
    test_source_guard();
    test_open_wifi_while_connected_no_disconnect(root);
    test_saved_disconnected(root);
    test_saved_switch(root);
    test_wipe_secrets();
    test_status_clears_sta();
    test_reapply_marker(root);
    test_stale_wrong_key(root);
    test_priority_failed_join_keeps_file(root);
    test_boot_resolv_race(root);
    test_reapply_touch_returns_apply(root);
}

static int count_line(const char *text, const char *cmd) {
    int n = 0;
    size_t len;
    const char *p;
    if (!text || !cmd || !cmd[0]) return 0;
    len = strlen(cmd);
    p = text;
    while ((p = strstr(p, cmd)) != NULL) {
        n++;
        p += len;
    }
    return n;
}

/* STATUS before resolv.conf must not stick. CONNECTED asks again, and a
   later non-empty resolv.conf promotes the link without a new join. */
static void test_boot_resolv_race(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2100000;
    int before, after, on = 0;
    char ssid[64];
    snprintf(cfg, sizeof cfg, "%s/boot-race", root);
    snprintf(run, sizeof run, "%s/boot-race-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/boot-race.sock", root);
    snprintf(resolv, sizeof resolv, "%s/boot-race.resolv", root);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    mock.idle_completed = 0;
    snprintf(g_join_ssid, sizeof g_join_ssid, "%s", "Example Net");
    w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) {
        mock_close(&mock);
        return;
    }
    wpa_paths(w, ctrl, run, resolv);
    mock.transcript[0] = 0;
    CHECK(pf_wpa_scan_start(w, BE_SCAN_PASSIVE, now) == BE_OK);
    drive(w, &mock, now, 8);
    before = count_line(mock.transcript, "STATUS");
    CHECK(before >= 1);
    CHECK(pf_wpa_link_up(w) == 0);
    mock.transcript[0] = 0;
    mock.idle_completed = 1;
    mock_event(&mock, "<3>CTRL-EVENT-CONNECTED - Connection to 11:11:11:11:11:11 completed\n");
    drive(w, &mock, now, 8);
    after = count_line(mock.transcript, "STATUS");
    CHECK(after >= 1);
    CHECK(pf_wpa_link_up(w) == 0);
    write_resolv(resolv, "nameserver 192.0.2.10\n");
    before = count_line(mock.transcript, "STATUS");
    pump_checked(w, now);
    CHECK(count_line(mock.transcript, "STATUS") == before);
    CHECK(pf_wpa_link_up(w) == 1);
    CHECK(pf_wpa_status(w, &on, ssid, sizeof ssid) == BE_OK);
    CHECK(on == 1);
    CHECK(strcmp(ssid, "Example Net") == 0);
    pf_wpa_free(w);
    mock_close(&mock);
}

/* A directory where the reapply marker should be is not a wrong password. */
static void test_reapply_touch_returns_apply(const char *root) {
    char cfg[160], run[160], ctrl[180], resolv[180], marker[200];
    mock_t mock;
    pf_wpa_t *w;
    int64_t now = 2200000;
    be_status_t st;
    snprintf(cfg, sizeof cfg, "%s/apply-fail", root);
    snprintf(run, sizeof run, "%s/apply-fail-run", root);
    snprintf(ctrl, sizeof ctrl, "%s/apply-fail.sock", root);
    snprintf(resolv, sizeof resolv, "%s/apply-fail.resolv", root);
    snprintf(marker, sizeof marker, "%s/wpa-reapply", run);
    mkdir(cfg, 0755);
    mkdir(run, 0750);
    config_dir(cfg);
    CHECK(mock_bind(&mock, ctrl) == 0);
    w = pf_wpa_new();
    CHECK(w != NULL);
    if (!w) {
        mock_close(&mock);
        return;
    }
    wpa_paths(w, ctrl, run, resolv);
    drive(w, &mock, now, 4);
    CHECK(mkdir(marker, 0755) == 0);
    st = connect_checked(w, "Example Net", "example-pass-123", now);
    CHECK(st == BE_APPLY);
    CHECK(st != BE_WRONG_PASSWORD);
    CHECK(st != BE_ERR);
    pf_wpa_free(w);
    mock_close(&mock);
}
