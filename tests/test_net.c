#define _GNU_SOURCE
#include "config.h"
#include "decoder.h"
#include "src/net/ca.h"
#include "src/net/clock.h"
#include "src/net/dns.h"
#include "src/net/http.h"
#include "src/net/log.h"
#include "src/net/netup.h"
#include "src/net/sntp.h"
#include "src/net/timepol.h"
#include "src/net/timesync.h"
#include "src/sources/synology.h"
#include "zone.h"
#include "source_flow.h"
#include "source_live.h"
#include "tests/mock_net.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/sha256.h"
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

/* The timesync thread writes the clock while the test reads it. */
static _Atomic time_t g_now;
static _Atomic int g_sets;
static _Atomic int g_allow_set;

/* The clock thread and the share thread both append. */
static char g_log[256 * 1024];
static size_t g_log_n;
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;

static unsigned char *g_jpeg;
static size_t g_jpeg_len;

static const unsigned char g_png[] = {
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 2, 0, 0, 0, 2, 8, 2, 0, 0, 0,
    253, 212, 154, 115, 0, 0, 0, 16, 73, 68, 65, 84, 120, 156, 99, 248, 207, 192, 0, 68, 12, 16, 10, 0, 31,
    238, 3, 253, 139, 95, 20, 212, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130
};

static const char *k_pw = "pw-ZZ-do-not-log";
static const char *k_sid = "sid-ZZ-do-not-log";
static const char *k_url = "https://share1.quickconnect.to/mo/sharing/AbCdEf";

static time_t hook_now(void) { return g_now; }

static int hook_set(time_t t) {
    g_sets++;
    if (!g_allow_set) return -1;
    g_now = t;
    return 0;
}

static void on_log(const char *line, void *ud) {
    size_t n;
    (void)ud;
    if (!line) return;
    n = strlen(line);
    pthread_mutex_lock(&g_log_mu);
    if (g_log_n + n + 2 < sizeof g_log) {
        memcpy(g_log + g_log_n, line, n);
        g_log_n += n;
        g_log[g_log_n++] = '\n';
        g_log[g_log_n] = 0;
    }
    pthread_mutex_unlock(&g_log_mu);
}

static int count_log(const char *s) {
    int c = 0;
    const char *p;
    size_t n = strlen(s);
    if (!s[0]) return 0;
    pthread_mutex_lock(&g_log_mu);
    p = g_log;
    while ((p = strstr(p, s)) != NULL) {
        c++;
        p += n;
    }
    pthread_mutex_unlock(&g_log_mu);
    return c;
}

static int secrets_absent(void) {
    int ok;
    pthread_mutex_lock(&g_log_mu);
    ok = strstr(g_log, k_pw) == NULL && strstr(g_log, k_sid) == NULL &&
         strstr(g_log, "AbCdEf") == NULL;
    pthread_mutex_unlock(&g_log_mu);
    return ok;
}

static int write_file(const char *path, const void *data, size_t n, mode_t mode) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    if (n && write(fd, data, n) != (ssize_t)n) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

static int write_secret(const char *dir, mode_t mode) {
    char path[512];
    char body[512];
    int n = snprintf(body, sizeof body,
                     "share_url=%s\npassword=%s\nrefresh_s=900\n"
                     "ntp=ntp1.test.local\nntp=ntp2.test.local\nntp=ntp3.test.local\n",
                     k_url, k_pw);
    snprintf(path, sizeof path, "%s/secrets", dir);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/secrets/synology.conf", dir);
    unlink(path);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    return write_file(path, body, (size_t)n, mode);
}

static void write_resolv(const char *path, int port) {
    char body[64];
    int n = snprintf(body, sizeof body, "nameserver 127.0.0.1:%d\n", port);
    if (n > 0) write_file(path, body, (size_t)n, 0644);
}

static int state_has(const char *s) {
    char buf[512];
    size_t n = 0;
    if (pf_config_read("synology.state", buf, sizeof buf, &n) != 0) return 0;
    if (n >= sizeof buf) n = sizeof buf - 1;
    buf[n] = 0;
    return strstr(buf, s) != NULL;
}

static int state_exists(void) {
    char path[512];
    snprintf(path, sizeof path, "%s/synology.state", pf_config_dir());
    return access(path, F_OK) == 0;
}

static int ready_stem(const char *dir, const char *stem) {
    char p[512];
    char buf[2048];
    FILE *f;
    size_t n;
    snprintf(p, sizeof p, "%s/%s.land.jpg", dir, stem);
    if (access(p, R_OK) != 0) return 0;
    snprintf(p, sizeof p, "%s/%s.port.jpg", dir, stem);
    if (access(p, R_OK) != 0) return 0;
    snprintf(p, sizeof p, "%s/%s.json", dir, stem);
    f = fopen(p, "rb");
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (n == 0 || strstr(buf, "\"error\"")) return 0;
    /* The catalog album is the share name or QuickConnect id, not "synology". */
    return strstr(buf, "\"album\":\"") != NULL;
}

static int index_has(const char *dir, const char *id, const char *key) {
    char path[512], line[256];
    FILE *f;
    size_t idn = strlen(id);
    snprintf(path, sizeof path, "%s/synology.index", dir);
    f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, id, idn) == 0 && line[idn] == '\t' && (!key || strstr(line, key))) {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

static void opt_reset(pf_mock_opt *o) {
    memset(o, 0, sizeof *o);
    o->sharing_id = "AbCdEf";
    o->password = k_pw;
    o->sid = k_sid;
    o->n_items = 1;
    o->fail_list_offset = -1;
    o->jpeg = g_jpeg;
    o->jpeg_len = g_jpeg_len;
    o->png = g_png;
    o->png_len = sizeof g_png;
    o->sntp_mode = 4;
    o->sntp_stratum = 1;
    o->sntp_unix = g_now;
}

static int sha_file(const char *path, unsigned char dig[32]) {
    FILE *f = fopen(path, "rb");
    unsigned char *buf;
    long sz;
    size_t n;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    sz = ftell(f);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(f);
        return -1;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return -1;
    }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz || mbedtls_sha256(buf, n, dig, 0) != 0) {
        free(buf);
        return -1;
    }
    free(buf);
    return 0;
}

static void arm_ca(const char *path) {
    unsigned char dig[32];
    if (sha_file(path, dig) != 0) {
        pf_ca_test_hook(NULL, NULL, 0);
        return;
    }
    pf_ca_test_hook(path, dig, 1);
}

static void point_cfg(pf_sy_cfg *c, pf_mock *m, const char *photo, const char *resolv) {
    snprintf(c->qc_host, sizeof c->qc_host, "qc.test.local");
    snprintf(c->relay_host, sizeof c->relay_host, "relay.test.local");
    c->https_port = pf_mock_https_port(m);
    c->ntp_port = pf_mock_sntp_port(m);
    snprintf(c->resolv_path, sizeof c->resolv_path, "%s", resolv);
    snprintf(c->photo_dir, sizeof c->photo_dir, "%s", photo);
    mkdir(photo, 0755);
    arm_ca(pf_mock_ca_path(m));
}

static int sync_keep(pf_mock *m, const char *conf, const char *photo, const char *resolv) {
    pf_sy_cfg cfg;
    int rc = pf_synology_load_file(conf, &cfg);
    if (rc != PF_SY_OK) return rc;
    point_cfg(&cfg, m, photo, resolv);
    return pf_synology_sync_once(&cfg);
}

static int run_sync(pf_mock *m, const char *conf, const char *photo, const char *resolv, pf_sy_cfg *out) {
    pf_sy_cfg cfg;
    int rc;
    pf_config_remove("synology.state");
    rc = pf_synology_load_file(conf, &cfg);
    if (rc != PF_SY_OK) return rc;
    point_cfg(&cfg, m, photo, resolv);
    rc = pf_synology_sync_once(&cfg);
    if (out) *out = cfg;
    return rc;
}

static int ipv4_is(const pf_dns_addr *a, unsigned char b0, unsigned char b1, unsigned char b2, unsigned char b3) {
    return a->family == AF_INET && a->addr_len == 4 &&
           a->addr[0] == b0 && a->addr[1] == b1 && a->addr[2] == b2 && a->addr[3] == b3;
}

/* /proc/self/net lists every socket in the netns. A row is ours only when
   its inode is in /proc/self/fd. LISTEN (tcp 0A) or unconnected UDP (07,
   local port nonzero) that we own fails, except the mock's own inodes.
   pthreads share one file table, so a tid cannot isolate the harness
   listener; pf_mock_socket_inodes is that allow-list. inode 0 is TIME_WAIT. */
static int collect_our_inodes(unsigned long *out, int cap) {
    DIR *d = opendir("/proc/self/fd");
    struct dirent *de;
    int n = 0;
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[64], link[80];
        ssize_t nr;
        unsigned long ino;
        if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
        snprintf(path, sizeof path, "/proc/self/fd/%.12s", de->d_name);
        nr = readlink(path, link, sizeof link - 1);
        if (nr < 0) continue;
        link[nr] = 0;
        if (strncmp(link, "socket:[", 8) != 0) continue;
        ino = strtoul(link + 8, NULL, 10);
        if (ino == 0 || n >= cap) continue;
        out[n++] = ino;
    }
    closedir(d);
    return n;
}

static int listening_owned_by_us(const unsigned long *allow, int nallow) {
    static const char *paths[] = {
        "/proc/self/net/tcp", "/proc/self/net/tcp6",
        "/proc/self/net/udp", "/proc/self/net/udp6"
    };
    unsigned long ours[64];
    int nours, i, bad = 0;
    nours = collect_our_inodes(ours, 64);
    for (i = 0; i < 4; i++) {
        FILE *f = fopen(paths[i], "r");
        char line[512];
        int udp = i >= 2;
        if (!f) continue;
        if (!fgets(line, sizeof line, f)) {
            fclose(f);
            continue;
        }
        while (fgets(line, sizeof line, f)) {
            unsigned lp = 0, st = 0;
            unsigned long inode = 0;
            int k, owned = 0, allowed = 0;
            if (sscanf(line, "%*d: %*[^:]:%x %*[^:]:%*x %x %*x:%*x %*x:%*x %*x %*u %*d %lu",
                       &lp, &st, &inode) != 3)
                continue;
            if (inode == 0) continue;
            if (!(st == 0x0A || (udp && st == 0x07 && lp != 0))) continue;
            for (k = 0; k < nours; k++) if (ours[k] == inode) owned = 1;
            if (!owned) continue;
            for (k = 0; k < nallow; k++) if (allow && allow[k] == inode) allowed = 1;
            if (!allowed) {
                fprintf(stderr, "owned socket %s state %02x port %u inode %lu\n",
                        paths[i], st, lp, inode);
                bad++;
            }
        }
        fclose(f);
    }
    return bad;
}

static int load_text(const char *path, char *body, size_t cap) {
    FILE *f;
    size_t n;
    body[0] = 0;
    f = fopen(path, "r");
    if (!f) return -1;
    n = fread(body, 1, cap - 1, f);
    fclose(f);
    body[n] = 0;
    return 0;
}

static int count_exact_line(const char *path, const char *want) {
    FILE *f = fopen(path, "r");
    char buf[4096];
    int n = 0;
    if (!f) return -1;
    while (fgets(buf, sizeof buf, f)) {
        size_t len = strlen(buf);
        if (len == 0 || buf[len - 1] != '\n') {
            if (!feof(f)) {
                int c;
                while ((c = fgetc(f)) != EOF && c != '\n')
                    continue;
                continue;
            }
        } else {
            buf[--len] = 0;
        }
        if (strcmp(buf, want) == 0) n++;
    }
    fclose(f);
    return n;
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || sz > 1024L * 1024L) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf[sz] = 0;
    return buf;
}

static void check_shipped_udhcpc(void) {
    static const char *lines[4] = {
        "PATH=/sbin:/usr/sbin:/bin:/usr/bin",
        "export PATH",
        "IP=ip",
        "RESOLV=/etc/resolv.conf",
    };
    char *buf = slurp("tools/frame/udhcpc.script");
    int i;
    CHECK(buf != NULL);
    if (!buf) return;
    CHECK(strstr(buf, "PF_") == NULL);
    CHECK(strstr(buf, "hostname") == NULL);
    CHECK(strstr(buf, "ntp") == NULL);
    free(buf);
    for (i = 0; i < 4; i++)
        CHECK(count_exact_line("tools/frame/udhcpc.script", lines[i]) == 1);
}

/* Whole-line substitution. Each fixed line must occur once or the copy is not run. */
static int write_udhcpc_copy(const char *dir, const char *dst) {
    static const char *src = "tools/frame/udhcpc.script";
    char path_line[512], ip_line[512], res_line[512];
    char buf[4096];
    FILE *in, *out;
    int npath = 0, nip = 0, nres = 0;
    int ok = 1;
    int c;
    int nw;
    nw = snprintf(path_line, sizeof path_line, "PATH=%s:/sbin:/usr/sbin:/bin:/usr/bin", dir);
    if (nw < 0 || (size_t)nw >= sizeof path_line) {
        CHECK(0);
        return -1;
    }
    nw = snprintf(ip_line, sizeof ip_line, "IP=%s/ip", dir);
    if (nw < 0 || (size_t)nw >= sizeof ip_line) {
        CHECK(0);
        return -1;
    }
    nw = snprintf(res_line, sizeof res_line, "RESOLV=%s/resolv.conf", dir);
    if (nw < 0 || (size_t)nw >= sizeof res_line) {
        CHECK(0);
        return -1;
    }
    in = fopen(src, "r");
    if (!in) {
        CHECK(0);
        return -1;
    }
    out = fopen(dst, "w");
    if (!out) {
        fclose(in);
        CHECK(0);
        return -1;
    }
    while (fgets(buf, sizeof buf, in)) {
        size_t len = strlen(buf);
        int partial = (len == 0 || buf[len - 1] != '\n');
        if (partial && !feof(in)) {
            fclose(in);
            fclose(out);
            CHECK(0);
            return -1;
        }
        if (!partial) buf[--len] = 0;
        if (strcmp(buf, "PATH=/sbin:/usr/sbin:/bin:/usr/bin") == 0) {
            npath++;
            fprintf(out, "%s\n", path_line);
        } else if (strcmp(buf, "IP=ip") == 0) {
            nip++;
            fprintf(out, "%s\n", ip_line);
        } else if (strcmp(buf, "RESOLV=/etc/resolv.conf") == 0) {
            nres++;
            fprintf(out, "%s\n", res_line);
        } else {
            fputs(buf, out);
            if (!partial) fputc('\n', out);
        }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    if (npath != 1 || nip != 1 || nres != 1) ok = 0;
    CHECK(npath == 1);
    CHECK(nip == 1);
    CHECK(nres == 1);
    c = count_exact_line(dst, path_line);
    if (c != 1) ok = 0;
    CHECK(c == 1);
    c = count_exact_line(dst, ip_line);
    if (c != 1) ok = 0;
    CHECK(c == 1);
    c = count_exact_line(dst, res_line);
    if (c != 1) ok = 0;
    CHECK(c == 1);
    c = count_exact_line(dst, "PATH=/sbin:/usr/sbin:/bin:/usr/bin");
    if (c != 0) ok = 0;
    CHECK(c == 0);
    c = count_exact_line(dst, "IP=ip");
    if (c != 0) ok = 0;
    CHECK(c == 0);
    c = count_exact_line(dst, "RESOLV=/etc/resolv.conf");
    if (c != 0) ok = 0;
    CHECK(c == 0);
    if (!ok) {
        CHECK(0);
        return -1;
    }
    return 0;
}

static int write_exec(const char *path, const char *body) {
    if (write_file(path, body, strlen(body), 0755) != 0) return -1;
    if (chmod(path, 0755) != 0) return -1;
    return 0;
}

static int write_show_ip(const char *path, const char *log, const char *show) {
    char body[1024];
    int n = snprintf(body, sizeof body,
                     "#!/bin/sh\n"
                     "printf '%%s\\n' \"$*\" >> '%s'\n"
                     "if [ \"$1\" = \"addr\" ] && [ \"$2\" = \"show\" ]; then\n"
                     "    if [ -f '%s' ]; then\n"
                     "        cat '%s'\n"
                     "    fi\n"
                     "fi\n"
                     "exit 0\n",
                     log, show, show);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    return write_exec(path, body);
}

static int write_marker_ip(const char *path, const char *marker) {
    char body[512];
    int n = snprintf(body, sizeof body,
                     "#!/bin/sh\n"
                     "printf 'x\\n' > '%s'\n"
                     "exit 0\n",
                     marker);
    if (n < 0 || (size_t)n >= sizeof body) return -1;
    return write_exec(path, body);
}

static void shellcheck_udhcpc(void) {
    const char *home = getenv("HOME");
    char sc[512];
    char cmd[1024];
    int n;
    if (!home || !home[0] || strpbrk(home, "'\" \t") != NULL) return;
    n = snprintf(sc, sizeof sc, "%s/.local/bin/shellcheck", home);
    if (n < 0 || (size_t)n >= sizeof sc) return;
    if (access(sc, X_OK) != 0) return;
    n = snprintf(cmd, sizeof cmd, "'%s' -s sh tools/frame/udhcpc.script", sc);
    if (n < 0 || (size_t)n >= sizeof cmd) {
        CHECK(0);
        return;
    }
    CHECK(system(cmd) == 0);
}

static int run_hook(char *cmd, size_t cap, const char *copy, const char *assigns,
                    const char *event) {
    int n = snprintf(cmd, cap, "env -i PATH=/usr/bin:/bin %s sh '%s' %s",
                     assigns, copy, event);
    if (n < 0 || (size_t)n >= cap) return -1;
    return system(cmd);
}

static void test_udhcpc(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-udhcp-XXXXXX") != 0) dir[0] = 0;
    char copy[256], ipcmd[256], log[256], resolv[256], showp[256];
    char marker_ip[256], marker[256], other[256];
    char cmd[4096];
    char body[4096];
    int copy_ok = 0;
    int nw;
    const char *show_same =
        "2: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500\n"
        "    inet 192.0.2.10/24 brd 192.0.2.255 scope global wlan0\n";
    const char *show_other =
        "    inet 192.0.2.11/24 brd 192.0.2.255 scope global wlan0\n";
    const char *show_pre =
        "    inet 192.0.2.10/25 brd 192.0.2.127 scope global wlan0\n";
    const char *show_two =
        "2: wlan0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500\n"
        "    inet 192.0.2.10/24 brd 192.0.2.255 scope global wlan0\n"
        "    inet 192.0.2.20/24 brd 192.0.2.255 scope global wlan0\n";
    const char *one =
        "interface=wlan0 ip=192.0.2.10 subnet=255.255.255.0 "
        "router=192.0.2.1 dns=192.0.2.53";
    check_shipped_udhcpc();
    if (!mkdtemp(dir)) {
        CHECK(0);
        shellcheck_udhcpc();
        return;
    }
    nw = snprintf(copy, sizeof copy, "%s/udhcpc.script", dir);
    if (nw < 0 || (size_t)nw >= sizeof copy) copy_ok = -1;
    nw = snprintf(ipcmd, sizeof ipcmd, "%s/ip", dir);
    if (nw < 0 || (size_t)nw >= sizeof ipcmd) copy_ok = -1;
    nw = snprintf(log, sizeof log, "%s/log", dir);
    if (nw < 0 || (size_t)nw >= sizeof log) copy_ok = -1;
    nw = snprintf(resolv, sizeof resolv, "%s/resolv.conf", dir);
    if (nw < 0 || (size_t)nw >= sizeof resolv) copy_ok = -1;
    nw = snprintf(showp, sizeof showp, "%s/show", dir);
    if (nw < 0 || (size_t)nw >= sizeof showp) copy_ok = -1;
    nw = snprintf(marker_ip, sizeof marker_ip, "%s/marker-ip", dir);
    if (nw < 0 || (size_t)nw >= sizeof marker_ip) copy_ok = -1;
    nw = snprintf(marker, sizeof marker, "%s/marker", dir);
    if (nw < 0 || (size_t)nw >= sizeof marker) copy_ok = -1;
    nw = snprintf(other, sizeof other, "%s/other-resolv", dir);
    if (nw < 0 || (size_t)nw >= sizeof other) copy_ok = -1;
    if (copy_ok < 0) {
        CHECK(0);
    } else if (write_udhcpc_copy(dir, copy) == 0 && write_show_ip(ipcmd, log, showp) == 0) {
        copy_ok = 1;
    }
    if (copy_ok == 1) {
    CHECK(run_hook(cmd, sizeof cmd, copy,
                   "interface=wlan0 ip=192.0.2.10 subnet=255.255.255.0 "
                   "router='192.0.2.1 192.0.2.9' dns='192.0.2.53 192.0.2.54'",
                   "bound") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    CHECK(strstr(body, "route replace default via 192.0.2.1 dev wlan0") != NULL);
    CHECK(strstr(body, "192.0.2.9") == NULL);
    CHECK(load_text(resolv, body, sizeof body) == 0);
    CHECK(strstr(body, "nameserver 192.0.2.53\n") != NULL);
    CHECK(strstr(body, "nameserver 192.0.2.54\n") != NULL);
    unlink(log);
    CHECK(run_hook(cmd, sizeof cmd, copy, "interface=wlan0", "leasefail") == 0);
    CHECK(access(log, F_OK) != 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, "interface=wlan0", "deconfig") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "route del default dev wlan0") != NULL);
    CHECK(strstr(body, "hostname") == NULL);
    unlink(log);
    unlink(resolv);
    CHECK(write_file(showp, show_same, strlen(show_same), 0644) == 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "renew") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush") == NULL);
    CHECK(strstr(body, "addr add") == NULL);
    CHECK(strstr(body, "route replace default via 192.0.2.1 dev wlan0") != NULL);
    CHECK(load_text(resolv, body, sizeof body) == 0);
    CHECK(strstr(body, "nameserver 192.0.2.53\n") != NULL);
    unlink(log);
    CHECK(write_file(showp, show_other, strlen(show_other), 0644) == 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "renew") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    unlink(log);
    CHECK(write_file(showp, show_pre, strlen(show_pre), 0644) == 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "renew") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    unlink(log);
    unlink(showp);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "renew") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    unlink(log);
    CHECK(write_file(showp, show_two, strlen(show_two), 0644) == 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "renew") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    unlink(log);
    CHECK(write_file(showp, show_same, strlen(show_same), 0644) == 0);
    CHECK(run_hook(cmd, sizeof cmd, copy, one, "bound") == 0);
    CHECK(load_text(log, body, sizeof body) == 0);
    CHECK(strstr(body, "addr flush dev wlan0") != NULL);
    CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
    unlink(log);
    unlink(marker);
    unlink(other);
    if (write_marker_ip(marker_ip, marker) == 0) {
        nw = snprintf(cmd, sizeof cmd,
                      "PF_UDHCP_TEST=1 PF_IP_CMD='%s' PF_RESOLV_PATH='%s' "
                      "interface=wlan0 ip=192.0.2.10 subnet=255.255.255.0 "
                      "router=192.0.2.1 dns=192.0.2.53 sh '%s' bound",
                      marker_ip, other, copy);
        CHECK(nw > 0 && (size_t)nw < sizeof cmd);
        if (nw > 0 && (size_t)nw < sizeof cmd) CHECK(system(cmd) == 0);
        CHECK(access(marker, F_OK) != 0);
        CHECK(access(other, F_OK) != 0);
        CHECK(load_text(log, body, sizeof body) == 0);
        CHECK(strstr(body, "addr flush dev wlan0") != NULL);
        CHECK(strstr(body, "addr add 192.0.2.10/24 dev wlan0") != NULL);
        CHECK(load_text(resolv, body, sizeof body) == 0);
        CHECK(strstr(body, "nameserver 192.0.2.53\n") != NULL);
    } else {
        CHECK(0);
    }
    }
    shellcheck_udhcpc();
}

static void test_ca_pin(void) {
    const char *path = "third_party/certs/ca-certificates-20260601.crt";
    const char *want = "80eedd808e4cbd6fd42e125da2ea225fd1365d8e29edef8bcc45ff8bc7044ce2";
    FILE *f = fopen(path, "rb");
    unsigned char *buf = NULL, dig[32], hex[65];
    long sz;
    size_t i, begin = 0;
    const char *p;
    static const char *hd = "0123456789abcdef";
    CHECK(f != NULL);
    if (!f) return;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        CHECK(0);
        return;
    }
    sz = ftell(f);
    if (sz <= 0 || sz >= 1024 * 1024) {
        fclose(f);
        CHECK(0);
        return;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        CHECK(0);
        return;
    }
    buf = (unsigned char *)malloc((size_t)sz + 1);
    CHECK(buf != NULL);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        CHECK(0);
        return;
    }
    fclose(f);
    buf[sz] = 0;
    CHECK(mbedtls_sha256(buf, (size_t)sz, dig, 0) == 0);
    for (i = 0; i < 32; i++) {
        hex[i * 2] = hd[dig[i] >> 4];
        hex[i * 2 + 1] = hd[dig[i] & 15];
    }
    hex[64] = 0;
    CHECK(strcmp((char *)hex, want) == 0);
    p = (const char *)buf;
    while ((p = strstr(p, "BEGIN CERTIFICATE")) != NULL) {
        begin++;
        p += 16;
    }
    CHECK(begin == 121);
    free(buf);
}

static void dns_cfg(pf_dns_cfg *d, const char *path, int timeout, int retries) {
    memset(d, 0, sizeof *d);
    d->resolv_path = path;
    d->timeout_ms = timeout;
    d->retries = retries;
}

static void test_dns(pf_mock *m, const char *resolv) {
    pf_dns_cfg d;
    pf_dns_addr a[4];
    int n = 0;
    char missing[] = "/tmp/pf1007-no-such-resolv";
    char empty[256];
    int before;
    dns_cfg(&d, resolv, 1000, 1);
    CHECK(pf_dns_resolve(&d, "photo.test", a, 4, &n) == PF_DNS_OK);
    CHECK(n >= 1 && ipv4_is(&a[0], 127, 0, 0, 1));
    CHECK(a[0].ttl == 300);
    n = 0;
    CHECK(pf_dns_resolve(&d, "alias.example.com", a, 4, &n) == PF_DNS_FAIL);
    n = 0;
    CHECK(pf_dns_resolve(&d, "hidden.local", a, 4, &n) == PF_DNS_OK);
    CHECK(n >= 1 && ipv4_is(&a[0], 10, 9, 8, 7));
    n = 0;
    CHECK(pf_dns_resolve(&d, "jump.local", a, 4, &n) == PF_DNS_FAIL);
    n = 0;
    CHECK(pf_dns_resolve(&d, "outside.example.com", a, 4, &n) == PF_DNS_FAIL);
    n = 0;
    CHECK(pf_dns_resolve(&d, "c8.test", a, 4, &n) == PF_DNS_OK);
    CHECK(n >= 1 && ipv4_is(&a[0], 127, 0, 0, 1));
    n = 0;
    CHECK(pf_dns_resolve(&d, "c9.test", a, 4, &n) == PF_DNS_FAIL);
    before = 0;
    pf_mock_reset_stats(m);
    n = 0;
    CHECK(pf_dns_resolve(&d, "tc.test", a, 4, &n) == PF_DNS_OK);
    CHECK(n >= 1 && ipv4_is(&a[0], 127, 0, 0, 1));
    {
        pf_mock_stats st;
        pf_mock_copy_stats(m, &st);
        CHECK(st.dns_tcp >= 1);
    }
    dns_cfg(&d, resolv, 200, 1);
    n = 0;
    CHECK(pf_dns_resolve(&d, "badid.test", a, 4, &n) == PF_DNS_TIMEOUT);
    n = 0;
    CHECK(pf_dns_resolve(&d, "drop.test", a, 4, &n) == PF_DNS_TIMEOUT);
    dns_cfg(&d, missing, 200, 1);
    n = 0;
    CHECK(pf_dns_resolve(&d, "photo.test", a, 4, &n) == PF_DNS_NO_RESOLVER);
    snprintf(empty, sizeof empty, "%s.empty", resolv);
    write_file(empty, "", 0, 0644);
    dns_cfg(&d, empty, 200, 1);
    CHECK(pf_dns_resolve(&d, "photo.test", a, 4, &n) == PF_DNS_NO_RESOLVER);
    before = count_log("dns explicit resolver enabled by config");
    d.allow_explicit = 0;
    d.explicit_ns = "127.0.0.1:9";
    CHECK(pf_dns_resolve(&d, "photo.test", a, 4, &n) == PF_DNS_NO_RESOLVER);
    CHECK(count_log("dns explicit resolver enabled by config") == before);
    d.allow_explicit = 1;
    {
        char ns[64];
        snprintf(ns, sizeof ns, "127.0.0.1:%d", pf_mock_dns_port(m));
        d.explicit_ns = ns;
        d.resolv_path = missing;
        n = 0;
        CHECK(pf_dns_resolve(&d, "photo.test", a, 4, &n) == PF_DNS_OK);
        CHECK(count_log("dns explicit resolver enabled by config") == before + 1);
    }
}

static void test_sntp(pf_mock *m, const char *resolv) {
    pf_sntp_cfg c;
    pf_mock_opt o;
    time_t stepped = 0;
    int sets;
    memset(&c, 0, sizeof c);
    c.hosts[0] = "ntp1.test.local";
    c.hosts[1] = "ntp2.test.local";
    c.hosts[2] = "ntp3.test.local";
    c.n_hosts = 3;
    c.port = pf_mock_sntp_port(m);
    c.resolv_path = resolv;
    c.timeout_ms = 1000;
    opt_reset(&o);
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_UNCHANGED);
    CHECK(g_sets == 0);
    o.sntp_mode = 3;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_FAIL);
    o.sntp_mode = 4;
    o.sntp_stratum = 0;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_FAIL);
    o.sntp_stratum = 16;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_FAIL);
    o.sntp_stratum = 1;
    o.sntp_bad_origin = 1;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_FAIL);
    o.sntp_bad_origin = 0;
    o.sntp_zero_tx = 1;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_FAIL);
    o.sntp_zero_tx = 0;
    o.sntp_unix = 1600000000;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_IMPLAUSIBLE);
    CHECK(g_sets == 0);
    sets = g_sets;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 10;
    o.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 5000;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_OK);
    CHECK(g_sets == sets + 1);
    CHECK(g_now == o.sntp_unix && stepped == o.sntp_unix);
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 50;
    g_allow_set = 0;
    sets = g_sets;
    o.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 80;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_DENIED);
    CHECK(g_sets == sets + 1);
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH - 50);
    CHECK(!pf_clock_ready());
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt_reset(&o);
    pf_mock_update(m, &o);
}

/* An HTTPS Date header steps through pf_time_apply_sample and must not
   trust the clock. Trust is the first SNTP answer of this boot. */
static void test_clock_trust_sntp_only(pf_mock *m, const char *resolv) {
    pf_sntp_cfg c;
    pf_mock_opt o;
    time_t stepped = 0;
    time_t saved = g_now;
    time_t sample;
    time_t held;

    pf_clock_test_set_trusted(0);
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    sample = g_now + 30;
    CHECK(pf_time_apply_sample(sample, &stepped) == PF_SNTP_OK);
    CHECK(stepped == sample && g_now == sample);
    CHECK(pf_clock_trusted() == 0);
    CHECK(pf_time_apply_sample(g_now, &stepped) == PF_SNTP_UNCHANGED);
    CHECK(pf_clock_trusted() == 0);

    memset(&c, 0, sizeof c);
    c.hosts[0] = "ntp1.test.local";
    c.hosts[1] = "ntp2.test.local";
    c.n_hosts = 2;
    c.port = pf_mock_sntp_port(m);
    c.resolv_path = resolv;
    c.timeout_ms = 1000;
    opt_reset(&o);
    o.sntp_unix = g_now + 4000;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_OK);
    CHECK(stepped == o.sntp_unix && g_now == o.sntp_unix);
    CHECK(pf_clock_trusted() == 1);

    pf_clock_test_set_trusted(0);
    opt_reset(&o);
    o.sntp_unix = g_now;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_UNCHANGED);
    CHECK(pf_clock_trusted() == 1);

    pf_clock_test_set_trusted(0);
    held = g_now;
    g_allow_set = 0;
    o.sntp_unix = g_now + 80;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_DENIED);
    CHECK(g_now == held);
    CHECK(pf_clock_trusted() == 0);
    g_allow_set = 1;

    o.sntp_unix = 1600000000;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_IMPLAUSIBLE);
    CHECK(pf_clock_trusted() == 0);

    g_now = saved;
    g_allow_set = 1;
    pf_clock_test_set_trusted(0);
    pf_time_restart();
    opt_reset(&o);
    pf_mock_update(m, &o);
}

/* LI=3 means the server clock is not synchronised. That reply is not a
   sample: the clock stays put and this boot does not become trusted.
   LI 0, 1, and 2 still are. */
static void test_sntp_rejects_li_alarm(pf_mock *m, const char *resolv) {
    pf_sntp_cfg c;
    pf_mock_opt o;
    time_t stepped = 0;
    time_t saved = g_now;
    time_t held;
    int sets;
    int li;
    int bad = *g_fail;

    pf_clock_test_set_trusted(0);
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    held = g_now;
    sets = g_sets;

    memset(&c, 0, sizeof c);
    c.hosts[0] = "ntp1.test.local";
    c.hosts[1] = "ntp2.test.local";
    c.n_hosts = 2;
    c.port = pf_mock_sntp_port(m);
    c.resolv_path = resolv;
    c.timeout_ms = 1000;

    opt_reset(&o);
    o.sntp_li = 3;
    o.sntp_unix = held + 4000;
    pf_mock_update(m, &o);
    CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_FAIL);
    CHECK(stepped == 0);
    CHECK(g_now == held);
    CHECK(g_sets == sets);
    CHECK(pf_clock_trusted() == 0);

    for (li = 0; li <= 2; li++) {
        time_t want;
        pf_clock_test_set_trusted(0);
        g_allow_set = 1;
        g_now = (time_t)PF_SOURCE_DATE_EPOCH + 120000 + (time_t)li * 20000;
        want = g_now + 4000;
        sets = g_sets;
        opt_reset(&o);
        o.sntp_li = li;
        o.sntp_unix = want;
        pf_mock_update(m, &o);
        stepped = 0;
        CHECK(pf_sntp_sync(&c, &stepped) == PF_SNTP_OK);
        CHECK(g_now == want && stepped == want);
        CHECK(g_sets == sets + 1);
        CHECK(pf_clock_trusted() == 1);
    }

    g_now = saved;
    g_allow_set = 1;
    pf_clock_test_set_trusted(0);
    pf_time_restart();
    opt_reset(&o);
    pf_mock_update(m, &o);
    if (*g_fail == bad) printf("test_sntp_rejects_li_alarm ok\n");
}

static void test_redirects(pf_mock *m, const char *resolv) {
    pf_https *h = NULL;
    pf_https_cfg hc;
    pf_dns_cfg d;
    pf_http_req req;
    pf_http_resp resp;
    char body[64];
    pf_mock_stats st;
    dns_cfg(&d, resolv, 1000, 1);
    memset(&hc, 0, sizeof hc);
    hc.host = "qc.test.local";
    hc.port = pf_mock_https_port(m);
    hc.dns = &d;
    arm_ca(pf_mock_ca_path(m));
    CHECK(pf_https_open(&h, &hc) == PF_HTTP_OK);
    memset(&req, 0, sizeof req);
    req.method = "GET";
    req.path = "/redir-cross";
    req.out_mem = body;
    req.out_cap = sizeof body;
    pf_mock_reset_stats(m);
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_cross == 1 && st.hit_done == 0);
    req.path = "/redir-ok";
    memset(body, 0, sizeof body);
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(body, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_done == 1);
    req.method = "POST";
    req.path = "/redir-post";
    req.body = "a=1";
    req.body_len = 3;
    req.content_type = "application/x-www-form-urlencoded";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_post == 1 && st.hit_done == 1);
    req.method = "GET";
    req.path = "/redir-omit-port";
    req.body = NULL;
    req.body_len = 0;
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_omit == 1 && st.hit_done == 1);
    req.path = "/redir-space";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_done == 1);
    req.path = "/cl-junk";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_PROTO);
    req.path = "/cl-dup";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_PROTO);
    req.path = "/cl-conflict";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_PROTO);
    req.path = "/cont-body";
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_PROTO);
    req.path = "/cont-100";
    memset(body, 0, sizeof body);
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 2 && memcmp(body, "OK", 2) == 0);
    pf_https_close(h);
}

static void test_relay_shape(void) {
    char path[64];
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "share1", "box") == 1);
    CHECK(pf_synology_relay_redirect_ok("SHARE1.Box2.QuickConnect.TO", "share1", "box") == 1);
    CHECK(pf_synology_relay_redirect_ok("share1.box12.quickconnect.to", "share1", "box") == 1);
    CHECK(pf_synology_relay_redirect_ok("share1.us.quickconnect.to", "share1", "us") == 1);
    CHECK(pf_synology_relay_redirect_ok("share1.us2.quickconnect.to", "share1", "us") == 1);
    CHECK(pf_synology_relay_redirect_ok("share1.direct.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("x.share1.direct.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.direct.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("other.box.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.eu.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box123.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.boxa.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to.", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("box.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to.evil.example", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.evilquickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.us2x.quickconnect.to", "share1", "us") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.usa.quickconnect.to", "share1", "us") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.eu2.quickconnect.to", "share1", "us") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.direct.quickconnect.to", "share1", "direct") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.us.quickconnect.to", "share1", "direct") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.DIRECT.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("direct.box.quickconnect.to", "direct", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "share1", "") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", NULL, "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "share1", NULL) == 0);
    CHECK(pf_synology_relay_redirect_ok(NULL, "share1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "share_1", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.box.quickconnect.to", "-share", "box") == 0);
    CHECK(pf_synology_relay_redirect_ok("share1.bo_x.quickconnect.to", "share1", "box") == 0);
    CHECK(pf_http_redirect_path("https://relay.test.local:443/x", "relay.test.local", 443, path,
                                sizeof path) == 1);
    CHECK(strcmp(path, "/x") == 0);
    CHECK(pf_http_redirect_path("https://relay.test.local:0443/x", "relay.test.local", 443, path,
                                sizeof path) < 0);
    CHECK(pf_http_redirect_path("https://relay.test.local:00443/x", "relay.test.local", 443, path,
                                sizeof path) < 0);
    CHECK(pf_http_redirect_path("https://relay.test.local:0/x", "relay.test.local", 443, path,
                                sizeof path) < 0);
}

/* Old suffix tests. The client still requires an LDH name before this runs. */
static int policy_suffix(const char *host, void *ctx) {
    const char *domain = ctx;
    size_t hl, dl, i;
    if (!host || !domain || !host[0] || !domain[0]) return 0;
    hl = strlen(host);
    dl = strlen(domain);
    if (hl != dl && (hl < dl + 2 || host[hl - dl - 1] != '.')) return 0;
    if (hl != dl) host += hl - dl;
    for (i = 0; i < dl; i++) {
        unsigned char a = (unsigned char)host[i];
        unsigned char b = (unsigned char)domain[i];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

typedef struct {
    int calls;
    char seen[256];
    const char *allow;
} allow_ctx;

static int allow_only(const char *host, void *ctx) {
    allow_ctx *a = ctx;
    size_t i;
    if (!a) return 0;
    a->calls++;
    a->seen[0] = 0;
    if (!host || !a->allow) return 0;
    snprintf(a->seen, sizeof a->seen, "%s", host);
    for (i = 0; host[i] && a->allow[i]; i++) {
        unsigned char c1 = (unsigned char)host[i];
        unsigned char c2 = (unsigned char)a->allow[i];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (unsigned char)(c1 - 'A' + 'a');
        if (c2 >= 'A' && c2 <= 'Z') c2 = (unsigned char)(c2 - 'A' + 'a');
        if (c1 != c2) return 0;
    }
    return host[i] == 0 && a->allow[i] == 0;
}

typedef struct {
    const char *qc;
    const char *region;
} sy_pol;

static int sy_ok(const char *host, void *ctx) {
    const sy_pol *s = ctx;
    if (!s) return 0;
    return pf_synology_relay_redirect_ok(host, s->qc, s->region);
}

typedef struct {
    int calls;
    char seen[256];
    const char *qc;
    const char *region;
} sy_count;

static int sy_count_ok(const char *host, void *ctx) {
    sy_count *s = ctx;
    if (!s) return 0;
    s->calls++;
    s->seen[0] = 0;
    if (host) snprintf(s->seen, sizeof s->seen, "%s", host);
    return pf_synology_relay_redirect_ok(host, s->qc, s->region);
}

/* share1.box.quickconnect.to is on the cert. The resolver drops loopback
   for a public name, so the dialable SAN names are qc.test.local and
   relay.test.local. */
static pf_https *open_named(pf_mock *m, const char *resolv, const char *host,
                            int (*host_ok)(const char *host, void *ctx), void *ctx) {
    pf_https *h = NULL;
    pf_https_cfg hc;
    pf_dns_cfg d;
    dns_cfg(&d, resolv, 1000, 1);
    memset(&hc, 0, sizeof hc);
    hc.host = host;
    hc.port = pf_mock_https_port(m);
    hc.dns = &d;
    hc.redirect_host_ok = host_ok;
    hc.redirect_ctx = ctx;
    arm_ca(pf_mock_ca_path(m));
    if (pf_https_open(&h, &hc) != PF_HTTP_OK) return NULL;
    return h;
}

static int post_box(pf_https *h, const char *path, const char *body, char *mem, size_t cap,
                    pf_http_resp *resp) {
    pf_http_req req;
    memset(&req, 0, sizeof req);
    memset(resp, 0, sizeof *resp);
    req.method = "POST";
    req.path = path;
    req.content_type = "application/json";
    req.body = body;
    req.body_len = strlen(body);
    req.out_mem = mem;
    req.out_cap = cap;
    return pf_https_request(h, &req, resp);
}

static void refuse_post(pf_mock *m, const char *resolv, const char *domain,
                        const char *path, int for_method) {
    pf_https *h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)domain);
    pf_http_resp resp;
    pf_mock_stats st;
    char mem[64];
    size_t mark = g_log_n;
    const char *tail;
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, path, "hop=0&mark=body-bytes", mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1 && st.hit_forbid == 0 && st.hit_land == 0);
    tail = g_log + mark;
    if (for_method) {
        CHECK(strstr(tail, "http redirect refused for POST") != NULL);
    } else {
        CHECK(strstr(tail, "http redirect refused\n") != NULL);
        CHECK(strstr(tail, "refused for") == NULL);
    }
    CHECK(strstr(tail, "https://") == NULL);
    CHECK(strstr(tail, "http://") == NULL);
    CHECK(strstr(tail, "evilquickconnect") == NULL);
    CHECK(strstr(tail, "quickconnect.to.evil") == NULL);
    pf_https_close(h);
}

static void test_post_redirects(pf_mock *m, const char *resolv) {
    pf_https *h;
    pf_http_req req;
    pf_http_resp resp;
    pf_mock_stats st;
    char mem[256], want[128];
    const char *b307 = "hop=1&mark=body-bytes";
    const char *b308 = "hop=2&mark=body-bytes";
    const char *bchain = "hop=chain&mark=body-bytes";
    const char *wrong =
        "[{\"version\":1,\"command\":\"get_server_info\",\"id\":\"share1\",\"serverID\":\"share1\"}]";
    const char *right =
        "[{\"version\":1,\"command\":\"get_server_info\",\"id\":\"mainapp_https\",\"serverID\":\"share1\"}]";
    size_t mark;
    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/Serv.php", wrong, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len < sizeof mem);
    mem[resp.body_len] = 0;
    CHECK(strstr(mem, "\"errno\":4") != NULL);
    CHECK(strstr(mem, "Service not found.") != NULL);
    CHECK(strstr(mem, "relay_region") == NULL);
    pf_mock_copy_stats(m, &st);
    CHECK(strcmp(st.seen_server_qc, "share1") == 0);
    CHECK(strcmp(st.seen_server_id, "share1") == 0);
    CHECK(post_box(h, "/Serv.php", right, mem, sizeof mem, &resp) == PF_HTTP_OK);
    mem[resp.body_len] = 0;
    CHECK(strstr(mem, "\"errno\":0") != NULL);
    CHECK(strstr(mem, "relay_region") != NULL);
    pf_mock_copy_stats(m, &st);
    CHECK(strcmp(st.seen_server_qc, "mainapp_https") == 0);
    CHECK(strcmp(st.seen_server_id, "share1") == 0);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-307", b307, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    snprintf(want, sizeof want, "relay.test.local:%d", pf_mock_https_port(m));
    CHECK(st.accepts == 2 && st.hit_land == 1);
    CHECK(strcmp(st.seen_land_method, "POST") == 0);
    CHECK(strcmp(st.seen_land_host, want) == 0);
    CHECK(st.seen_land_len == (int)strlen(b307) && memcmp(st.seen_land_body, b307, strlen(b307)) == 0);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-308", b308, mem, sizeof mem, &resp) == PF_HTTP_OK);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 2 && st.hit_land == 1 && strcmp(st.seen_land_method, "POST") == 0);
    CHECK(strcmp(st.seen_land_host, want) == 0);
    CHECK(st.seen_land_len == (int)strlen(b308) && memcmp(st.seen_land_body, b308, strlen(b308)) == 0);
    pf_https_close(h);

    refuse_post(m, resolv, "test.local", "/post-307-http", 0);
    /* relay.test.local verifies. qc.test.local is not a parent of it. */
    refuse_post(m, resolv, "qc.test.local", "/post-307-off", 0);
    refuse_post(m, resolv, "quickconnect.to", "/post-307-evil", 0);
    refuse_post(m, resolv, "quickconnect.to", "/post-307-dot", 0);
    refuse_post(m, resolv, "test.local", "/post-302", 1);
    refuse_post(m, resolv, "test.local", "/post-303", 1);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    mark = g_log_n;
    CHECK(post_box(h, "/r3/0", bchain, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_r3 == 3 && st.hit_r3_last == 0 && st.accepts == 1);
    CHECK(strstr(g_log + mark, "http redirect cap") != NULL);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/r2/0", bchain, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 2 && memcmp(mem, "ok", 2) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_r2 == 2 && st.hit_r2_last == 1);
    CHECK(strcmp(st.seen_land_method, "POST") == 0);
    CHECK(st.seen_land_len == (int)strlen(bchain) &&
          memcmp(st.seen_land_body, bchain, strlen(bchain)) == 0);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    memset(&req, 0, sizeof req);
    req.method = "GET";
    req.path = "/get-cross";
    req.out_mem = mem;
    req.out_cap = sizeof mem;
    pf_mock_reset_stats(m);
    CHECK(pf_https_request(h, &req, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1 && st.hit_forbid == 0 && st.hit_land == 0);
    pf_https_close(h);
}

static void expect_stopped(pf_mock *m, pf_https *h, const char *path, int want) {
    pf_http_resp resp;
    pf_mock_stats st;
    char mem[128];
    pf_mock_reset_stats(m);
    CHECK(post_box(h, path, "hop=0&mark=body-bytes", mem, sizeof mem, &resp) == want);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1 && st.hit_forbid == 0 && st.hit_land == 0);
}

static void test_redirect_guards(pf_mock *m, const char *resolv) {
    pf_https *h;
    pf_http_resp resp;
    pf_mock_stats st;
    allow_ctx one;
    sy_pol sy;
    char mem[256], want_qc[128], want_relay[128];
    const char *body = "hop=1&mark=body-bytes";
    int i, land;
    size_t mark;
    int port = pf_mock_https_port(m);
    snprintf(want_qc, sizeof want_qc, "qc.test.local:%d", port);
    snprintf(want_relay, sizeof want_relay, "relay.test.local:%d", port);

    sy.qc = "share1";
    sy.region = "box";
    h = open_named(m, resolv, "qc.test.local", sy_ok, &sy);
    CHECK(h != NULL);
    if (!h) return;
    mark = g_log_n;
    expect_stopped(m, h, "/post-direct", PF_HTTP_REDIRECT);
    expect_stopped(m, h, "/post-other", PF_HTTP_REDIRECT);
    CHECK(strstr(g_log + mark, "http redirect refused\n") != NULL);
    CHECK(strstr(g_log + mark, "direct.quickconnect") == NULL);
    CHECK(strstr(g_log + mark, "https://") == NULL);
    pf_https_close(h);

    memset(&one, 0, sizeof one);
    one.allow = "relay.test.local";
    h = open_named(m, resolv, "qc.test.local", allow_only, &one);
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-307", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(one.calls == 1);
    CHECK(strcmp(one.seen, "relay.test.local") == 0);
    CHECK(st.accepts == 2 && st.hit_land == 1 && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_method, "POST") == 0);
    CHECK(strcmp(st.seen_land_host, want_relay) == 0);
    CHECK(st.seen_land_len == (int)strlen(body) && memcmp(st.seen_land_body, body, strlen(body)) == 0);
    pf_https_close(h);

    /* One cross-host move sticks. Same-host hops do not add another move. */
    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-307", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && memcmp(mem, "landed", 6) == 0);
    for (i = 0; i < 3; i++) {
        CHECK(post_box(h, "/post-same", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
        CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == 4);
    CHECK(strcmp(st.seen_land_host, want_relay) == 0);
    CHECK(strcmp(st.seen_land_method, "POST") == 0);
    land = st.hit_land;
    CHECK(post_box(h, "/post-back", body, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == land && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_host, want_relay) == 0);
    pf_https_close(h);

    /* Dial failure after the move restores the open host and spends the move. */
    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-nx", body, mem, sizeof mem, &resp) == PF_HTTP_DNS);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1 && st.hit_land == 0 && st.hit_forbid == 0);
    CHECK(post_box(h, "/post-land", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    pf_mock_copy_stats(m, &st);
    CHECK(strcmp(st.seen_land_host, want_qc) == 0);
    CHECK(st.hit_land == 1);
    land = st.hit_land;
    CHECK(post_box(h, "/post-307", body, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == land && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_host, want_qc) == 0);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    expect_stopped(m, h, "/hdr-nul", PF_HTTP_PROTO);
    expect_stopped(m, h, "/post-two-loc", PF_HTTP_PROTO);
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-100-loc", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == 1 && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_host, want_relay) == 0);
    pf_https_close(h);

    /* Name resolves and is not on the certificate. The move rolls back. */
    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-nocert", body, mem, sizeof mem, &resp) == PF_HTTP_TLS);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == 0 && st.hit_forbid == 0);
    CHECK(post_box(h, "/post-land", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    pf_mock_copy_stats(m, &st);
    CHECK(strcmp(st.seen_land_host, want_qc) == 0);
    land = st.hit_land;
    CHECK(post_box(h, "/post-307", body, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(st.hit_land == land && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_host, want_qc) == 0);
    pf_https_close(h);

    h = open_named(m, resolv, "qc.test.local", policy_suffix, (void *)"test.local");
    CHECK(h != NULL);
    if (!h) return;
    expect_stopped(m, h, "/post-z0443", PF_HTTP_REDIRECT);
    expect_stopped(m, h, "/post-z00443", PF_HTTP_REDIRECT);
    expect_stopped(m, h, "/post-z0", PF_HTTP_REDIRECT);
    pf_https_close(h);
}

/* Case and one trailing dot do not spend the move. The next hop is a real
   cross-host name under quickconnect.to, and the shape check still runs.
   Two real cross-host moves are still refused. Public names drop loopback,
   so this test keeps those answers only while it dials the mock. */
static void test_case_cross_host(pf_mock *m, const char *resolv) {
    pf_https *h;
    pf_http_resp resp;
    pf_mock_stats st;
    sy_count pol;
    char mem[256], want[160];
    const char *body = "hop=1&mark=body-bytes";
    size_t mark;
    int port = pf_mock_https_port(m);

    pf_dns_test_keep_special(1);
    snprintf(want, sizeof want, "share1.box.quickconnect.to:%d", port);
    memset(&pol, 0, sizeof pol);
    pol.qc = "share1";
    pol.region = "box";
    h = open_named(m, resolv, "global.quickconnect.to", sy_count_ok, &pol);
    CHECK(h != NULL);
    if (!h) {
        pf_dns_test_keep_special(0);
        return;
    }
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-qc-case", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(pol.calls == 1);
    CHECK(strcmp(pol.seen, "share1.box.quickconnect.to") == 0);
    CHECK(st.accepts == 2 && st.hit_land == 1 && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_method, "POST") == 0);
    CHECK(strcmp(st.seen_land_host, want) == 0);
    CHECK(st.seen_land_len == (int)strlen(body) && memcmp(st.seen_land_body, body, strlen(body)) == 0);
    pf_https_close(h);

    memset(&pol, 0, sizeof pol);
    pol.qc = "share1";
    pol.region = "box";
    h = open_named(m, resolv, "global.quickconnect.to", sy_count_ok, &pol);
    CHECK(h != NULL);
    if (!h) {
        pf_dns_test_keep_special(0);
        return;
    }
    mark = g_log_n;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-qc-case-direct", body, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(pol.calls == 1);
    CHECK(strcmp(pol.seen, "share1.direct.quickconnect.to") == 0);
    CHECK(st.accepts == 1 && st.hit_land == 0 && st.hit_forbid == 0);
    CHECK(strstr(g_log + mark, "direct.quickconnect") == NULL);
    CHECK(strstr(g_log + mark, "https://") == NULL);
    pol.calls = 0;
    pol.seen[0] = 0;
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-qc-move", body, mem, sizeof mem, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(mem, "landed", 6) == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(pol.calls == 1);
    CHECK(strcmp(pol.seen, "share1.box.quickconnect.to") == 0);
    CHECK(st.hit_land == 1 && st.hit_forbid == 0);
    CHECK(strcmp(st.seen_land_host, want) == 0);
    pf_https_close(h);

    memset(&pol, 0, sizeof pol);
    pol.qc = "share1";
    pol.region = "box";
    h = open_named(m, resolv, "global.quickconnect.to", sy_count_ok, &pol);
    CHECK(h != NULL);
    if (!h) {
        pf_dns_test_keep_special(0);
        return;
    }
    pf_mock_reset_stats(m);
    CHECK(post_box(h, "/post-qc-two", body, mem, sizeof mem, &resp) == PF_HTTP_REDIRECT);
    pf_mock_copy_stats(m, &st);
    CHECK(pol.calls == 1);
    CHECK(strcmp(pol.seen, "share1.box.quickconnect.to") == 0);
    CHECK(st.accepts == 2 && st.hit_land == 0 && st.hit_forbid == 0);
    pf_https_close(h);
    pf_dns_test_keep_special(0);
}

static void sets_clock_closed(pf_mock *m, const char *conf, const char *root, const char *resolv);
static void live_link_outcome(pf_mock *m, const char *conf, const char *photo, const char *resolv,
                              int https_port, be_link_result_t expect, const char *screen);

static void expect_url(const char *url, int want, const char *qc, const char *share) {
    char q[64], s[65];
    int rc;
    q[0] = 'Z';
    s[0] = 'Z';
    rc = pf_synology_parse_share_url(url, q, sizeof q, s, sizeof s);
    CHECK(rc == want);
    if (want == PF_SHARE_URL_OK) {
        CHECK(strcmp(q, qc) == 0);
        CHECK(strcmp(s, share) == 0);
    } else {
        CHECK(q[0] == 0 && s[0] == 0);
    }
}

static void test_share_urls(void) {
    char url[400], code[80], q[64], s[65];
    CHECK(strcmp(pf_synology_state_name(PF_SY_NOT_SUPPORTED), "not_supported") == 0);
    CHECK(strcmp(pf_synology_state_name(PF_SY_GOFILE), "gofile") == 0);
    CHECK(strcmp(pf_synology_state_name(PF_SY_RELAY), "relay_down") == 0);
    expect_url(k_url, PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("https://share1.eu-1.quickconnect.to/photo/mo/sharing/AbCdEf",
               PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("https://share1.eu-1.quickconnect.to/photo/mo/sharing/AbCdEf?x=1#y",
               PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("https://Share1.QuickConnect.To/mo/sharing/AbCdEf",
               PF_SHARE_URL_OK, "Share1", "AbCdEf");
    expect_url("https://share1.quickconnect.to:443/mo/sharing/AbCdEf",
               PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("https://share1.quickconnect.to/mo/sharing/AbCdEf/album",
               PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("https://share1.quickconnect.to/mo/sharing/AbCdEf/a.jpg",
               PF_SHARE_URL_OK, "share1", "AbCdEf");
    expect_url("  https://share1.quickconnect.to/mo/sharing/AbCdEf  ",
               PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://gofile.me/d/Ab CdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("HTTPS://share1.quickconnect.to/mo/sharing/Abcdef",
               PF_SHARE_URL_OK, "share1", "Abcdef");
    expect_url("http://share1.quickconnect.to/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://192.0.2.10/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://[2001:db8::1]/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to:8443/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://user:pw@share1.quickconnect.to/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to/mo/sharing/Abcde", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to/mo/sharing/Ab-CdE", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share_1.quickconnect.to/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://-ab.quickconnect.to/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to/mo/sharing/AbCdEf.txt", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to/mo/sharing/AbCdEf/../x", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to.example/mo/sharing/AbCdEf", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://share1.quickconnect.to", PF_SHARE_URL_BAD, NULL, NULL);
    expect_url("https://gofile.me/d/AbCdEf", PF_SHARE_URL_GOFILE, NULL, NULL);
    expect_url("http://gofile.me/d/AbCdEf", PF_SHARE_URL_GOFILE, NULL, NULL);
    expect_url("https://eu.gofile.me/d/AbCdEf", PF_SHARE_URL_GOFILE, NULL, NULL);
    expect_url("https://user:pw@gofile.me/d/AbCdEf", PF_SHARE_URL_GOFILE, NULL, NULL);
    expect_url("https://nas.synology.me/mo/sharing/AbCdEf", PF_SHARE_URL_NOT_SUPPORTED, NULL, NULL);
    expect_url("https://example.com/mo/sharing/AbCdEf", PF_SHARE_URL_NOT_SUPPORTED, NULL, NULL);
    memset(code, 'a', 64);
    code[64] = 0;
    snprintf(url, sizeof url, "https://share1.quickconnect.to/mo/sharing/%s", code);
    expect_url(url, PF_SHARE_URL_OK, "share1", code);
    memset(code, 'b', 65);
    code[65] = 0;
    snprintf(url, sizeof url, "https://share1.quickconnect.to/mo/sharing/%s", code);
    expect_url(url, PF_SHARE_URL_BAD, NULL, NULL);
    strcpy(url, "https://ab.quickconnect.to/mo/sharing/");
    memset(code, 'c', 64);
    code[64] = 0;
    strcat(url, code);
    strcat(url, "/");
    while (strlen(url) < 256) strcat(url, "d");
    CHECK(strlen(url) == 256);
    expect_url(url, PF_SHARE_URL_OK, "ab", code);
    url[256] = 'e';
    url[257] = 0;
    expect_url(url, PF_SHARE_URL_BAD, NULL, NULL);
    q[0] = 'Z';
    s[0] = 'Y';
    CHECK(pf_synology_parse_share_url(k_url, q, 63, s, sizeof s) == PF_SHARE_URL_BAD);
    CHECK(q[0] == 0);
    CHECK(s[0] == 0);
}

static int write_conf(const char *dir, const char *leaf, const char *body) {
    char path[512];
    snprintf(path, sizeof path, "%s/secrets", dir);
    mkdir(path, 0700);
    snprintf(path, sizeof path, "%s/secrets/%s", dir, leaf);
    unlink(path);
    return write_file(path, body, strlen(body), 0600);
}

static void seed_kept(const char *photo) {
    char p[512];
    const char *js = "{\"album\":\"synology\"}\n";
    mkdir(photo, 0755);
    snprintf(p, sizeof p, "%s/sy-999.land.jpg", photo);
    write_file(p, "x", 1, 0644);
    snprintf(p, sizeof p, "%s/sy-999.port.jpg", photo);
    write_file(p, "x", 1, 0644);
    snprintf(p, sizeof p, "%s/sy-999.json", photo);
    write_file(p, js, strlen(js), 0644);
    snprintf(p, sizeof p, "%s/synology.index", photo);
    write_file(p, "999\tck-999-g0\tsy-999\n", 22, 0644);
}

static void expect_civil(const char *zone, time_t utc, int y, int mon, int day, int hour, int min,
                         int dst, int utc_label) {
    struct tm tm;
    int label = -1;
    CHECK(pf_zone_local(zone, utc, &tm, &label) == 0);
    CHECK(tm.tm_year + 1900 == y);
    CHECK(tm.tm_mon + 1 == mon);
    CHECK(tm.tm_mday == day);
    CHECK(tm.tm_hour == hour);
    CHECK(tm.tm_min == min);
    CHECK(tm.tm_isdst == dst);
    CHECK(label == utc_label);
}

static void test_zone_local_rules(void) {
    struct tm tm;
    int label = 0;
    expect_civil("Europe/Berlin", 1768478400, 2026, 1, 15, 13, 0, 0, 0);
    expect_civil("Europe/Berlin", 1784116800, 2026, 7, 15, 14, 0, 1, 0);
    expect_civil("Europe/Berlin", 1774744200, 2026, 3, 29, 1, 30, 0, 0);
    expect_civil("Europe/Berlin", 1774747800, 2026, 3, 29, 3, 30, 1, 0);
    expect_civil("Europe/Berlin", 1792888200, 2026, 10, 25, 2, 30, 1, 0);
    expect_civil("Europe/Berlin", 1792891800, 2026, 10, 25, 2, 30, 0, 0);
    expect_civil("America/New_York", 1768478400, 2026, 1, 15, 7, 0, 0, 0);
    expect_civil("America/New_York", 1784116800, 2026, 7, 15, 8, 0, 1, 0);
    expect_civil("America/New_York", 1772951400, 2026, 3, 8, 1, 30, 0, 0);
    expect_civil("America/New_York", 1772955000, 2026, 3, 8, 3, 30, 1, 0);
    expect_civil("America/New_York", 1793511000, 2026, 11, 1, 1, 30, 1, 0);
    expect_civil("America/New_York", 1793514600, 2026, 11, 1, 1, 30, 0, 0);
    expect_civil("Pacific/Honolulu", 1784116800, 2026, 7, 15, 2, 0, 0, 0);
    expect_civil("Etc/UTC", 1700000000, 2023, 11, 14, 22, 13, 0, 0);
    expect_civil("Example/Nowhere", 1700000000, 2023, 11, 14, 22, 13, 0, 1);
    expect_civil("Asia/Tokyo", 1700000000, 2023, 11, 14, 22, 13, 0, 1);
    expect_civil("europe/berlin", 1700000000, 2023, 11, 14, 22, 13, 0, 1);
    CHECK(pf_zone_local(NULL, 1700000000, &tm, &label) == 0);
    CHECK(label == 1);
    CHECK(pf_zone_local("Europe/Berlin", (time_t)-1, &tm, &label) != 0);
}

static void test_http_date_parse(void) {
    time_t t = 1;
    CHECK(pf_http_parse_date("Sun, 06 Nov 1994 08:49:37 GMT", &t) == 0);
    CHECK(t == (time_t)784111777);
    CHECK(pf_http_parse_date("Mon, 06 Nov 1994 08:49:37 GMT", &t) != 0);
    CHECK(pf_http_parse_date("Sun, 06 Nov 1994 08:49:37 UTC", &t) != 0);
    CHECK(pf_http_parse_date("Sun, 6 Nov 1994 08:49:37 GMT", &t) != 0);
    CHECK(pf_http_parse_date("Sunday, 06-Nov-94 08:49:37 GMT", &t) != 0);
    CHECK(pf_http_parse_date("Sun, 06 Nov 1994 08:49:37 GMT ", &t) != 0);
    CHECK(pf_http_parse_date("Sun, 06 Nov 1994 08:49:60 GMT", &t) != 0);
    CHECK(pf_http_parse_date("", &t) != 0);
    CHECK(pf_http_parse_date(NULL, &t) != 0);
}

static void test_wait_math(void) {
    CHECK(pf_synology_wait_ms(0, 900, 0) == 3000);
    CHECK(pf_synology_wait_ms(0, 900, 4) == 7000);
    CHECK(pf_synology_wait_ms(0, 900, 5) == 3000);
    CHECK(pf_synology_wait_ms(1, 900, 0) == 900000);
    CHECK(pf_synology_wait_ms(1, 900, 60) == 960000);
    CHECK(pf_synology_wait_ms(1, 900, 61) == 900000);
    CHECK(pf_synology_wait_ms(1, 0, 0) == 900000);
    CHECK(pf_synology_wait_ms(1, 86401, 0) == 900000);
    CHECK(pf_timesync_wait_ms(0, 0) == 3000);
    CHECK(pf_timesync_wait_ms(0, 4) == 7000);
    CHECK(pf_timesync_wait_ms(0, 5) == 3000);
    CHECK(pf_timesync_wait_ms(1, 0) == 900000);
    CHECK(pf_timesync_wait_ms(1, 60) == 960000);
    CHECK(pf_timesync_wait_ms(1, 61) == 900000);
}

static pthread_mutex_t g_wait_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_wait_n, g_first_wait, g_saw_long;
static int g_cancel_any;

static void on_ts_wait(int ms) {
    int cancel;
    pthread_mutex_lock(&g_wait_mu);
    if (g_wait_n == 0) g_first_wait = ms;
    g_wait_n++;
    if (ms >= 900000 && ms <= 960000) g_saw_long = 1;
    cancel = g_cancel_any || (ms >= 900000 && ms <= 960000);
    pthread_mutex_unlock(&g_wait_mu);
    poll(NULL, 0, 20);
    if (cancel) pf_timesync_test_cancel();
}

static void on_sy_wait(int ms) {
    (void)ms;
    poll(NULL, 0, 200);
}

static int wait_seen(void) {
    int n;
    pthread_mutex_lock(&g_wait_mu);
    n = g_wait_n;
    pthread_mutex_unlock(&g_wait_mu);
    return n;
}

static int long_seen(void) {
    int n;
    pthread_mutex_lock(&g_wait_mu);
    n = g_saw_long;
    pthread_mutex_unlock(&g_wait_mu);
    return n;
}

static void test_route_and_link(const char *root) {
    char route[256], resolv[256], bad[256], buf[32];
    unsigned char ip[4];
    const char *ok =
        "Iface Destination Gateway Flags RefCnt Use Metric Mask MTU Window IRTT\n"
        "wlan0 00000000 010200C0 0003 0 0 0 00000000 0 0 0\n";
    const char *nogw =
        "wlan0 00000000 00000000 0003 0 0 0 00000000 0 0 0\n";
    const char *noroute =
        "wlan0 000200C0 010200C0 0003 0 0 0 00000000 0 0 0\n";
    const char *noflag =
        "wlan0 00000000 010200C0 0001 0 0 0 00000000 0 0 0\n";
    CHECK(pf_net_ipv4_literal("192.0.2.1", ip) == 1);
    CHECK(ip[0] == 192 && ip[1] == 0 && ip[2] == 2 && ip[3] == 1);
    CHECK(pf_net_ipv4_literal("198.51.100.10", ip) == 1);
    CHECK(ip[0] == 198 && ip[3] == 10);
    CHECK(pf_net_ipv4_literal("192.0.2.01", ip) == 0);
    CHECK(pf_net_ipv4_literal("192.0.2", ip) == 0);
    CHECK(pf_net_ipv4_literal("192.0.2.1.2", ip) == 0);
    CHECK(pf_net_ipv4_literal("192.0.2.256", ip) == 0);
    CHECK(pf_net_ipv4_literal("", ip) == 0);
    snprintf(route, sizeof route, "%s/route-ok", root);
    snprintf(resolv, sizeof resolv, "%s/resolv-link", root);
    snprintf(bad, sizeof bad, "%s/route-bad", root);
    CHECK(write_file(route, ok, strlen(ok), 0644) == 0);
    CHECK(pf_route_gateway(route, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "192.0.2.1") == 0);
    CHECK(write_file(bad, nogw, strlen(nogw), 0644) == 0);
    CHECK(pf_route_gateway(bad, buf, sizeof buf) != 0);
    CHECK(write_file(bad, noroute, strlen(noroute), 0644) == 0);
    CHECK(pf_route_gateway(bad, buf, sizeof buf) != 0);
    CHECK(write_file(bad, noflag, strlen(noflag), 0644) == 0);
    CHECK(pf_route_gateway(bad, buf, sizeof buf) != 0);
    CHECK(write_file(resolv, "", 0, 0644) == 0);
    pf_net_test_paths(resolv, bad);
    CHECK(pf_net_link_up() == 0);
    CHECK(write_file(resolv, "nameserver 192.0.2.1\n", 22, 0644) == 0);
    CHECK(pf_net_link_up() == 1);
    CHECK(write_file(resolv, "", 0, 0644) == 0);
    pf_net_test_paths(resolv, route);
    CHECK(pf_net_link_up() == 1);
    pf_net_test_paths(NULL, NULL);
    CHECK(pf_net_link_up() == 0);
}

static void test_clock_when_network_up(pf_mock *mock, const char *root, const char *conf,
                                       const char *cfgdir) {
    char empty[256], photo[256], floor[256];
    pf_mock_opt opt;
    pf_mock_stats st;
    time_t pending = 0;
    time_t upper;
    int rc;
    (void)cfgdir;
    upper = (time_t)PF_SOURCE_DATE_EPOCH + (time_t)PF_TIME_HORIZON;
    snprintf(empty, sizeof empty, "%s/resolv-empty", root);
    snprintf(floor, sizeof floor, "%s/floor", root);
    CHECK(write_file(empty, "", 0, 0644) == 0);
    pf_net_test_paths(empty, empty);
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 100;
    g_allow_set = 1;
    g_sets = 0;
    pf_time_restart();
    opt_reset(&opt);
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt.http_date = (time_t)PF_SOURCE_DATE_EPOCH + 150000;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-nolink", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(g_sets == 0);
    CHECK(!pf_clock_ready());
    pf_mock_copy_stats(mock, &st);
    CHECK(st.accepts == 0 && st.logins == 0);
    CHECK(st.sntp_queries == 0);
    write_resolv(empty, pf_mock_dns_port(mock));
    pf_net_test_paths(empty, empty);
    pf_mock_reset_stats(mock);
    g_sets = 0;
    snprintf(photo, sizeof photo, "%s/ph-link", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(g_sets == 0);
    CHECK(!pf_clock_ready());
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == 0);
    CHECK(st.accepts == 0 && st.logins == 0);

    /* The test CA is minted at wall time. The fake clock has to be past
       that notBefore or the handshake never reaches Date. +100000 matches
       the rest of this file. */
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    g_sets = 0;
    pf_time_restart();
    write_resolv(empty, pf_mock_dns_port(mock));
    pf_net_test_paths(empty, empty);
    opt_reset(&opt);
    opt.sntp_mode = 3;
    opt.sntp_unix = g_now;
    opt.http_date = (time_t)PF_SOURCE_DATE_EPOCH + 150000;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-date", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(rc == PF_SY_OK);
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 150000);
    CHECK(pf_time_pending_get(&pending) == 0);
    CHECK(pending == g_now);
    CHECK(count_log("synology http date stepped") >= 1);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == 0);

    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    g_sets = 0;
    pf_time_restart();
    opt.http_date = 1600000000;
    pf_mock_update(mock, &opt);
    snprintf(photo, sizeof photo, "%s/ph-olddate", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
    CHECK(g_sets == 0);
    CHECK(count_log("synology http date refused") >= 1);

    g_sets = 0;
    pf_time_restart();
    opt.http_date = upper + 10;
    pf_mock_update(mock, &opt);
    snprintf(photo, sizeof photo, "%s/ph-fardate", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
    CHECK(g_sets == 0);

    {
        char body[64];
        int n = snprintf(body, sizeof body, "%lld\n", (long long)((time_t)PF_SOURCE_DATE_EPOCH + 200000));
        CHECK(n > 0);
        CHECK(write_file(floor, body, (size_t)n, 0644) == 0);
        pf_time_test_floor_path(floor);
        g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
        g_sets = 0;
        pf_time_restart();
        opt.sntp_mode = 3;
        opt.http_date = (time_t)PF_SOURCE_DATE_EPOCH + 150000;
        pf_mock_update(mock, &opt);
        snprintf(photo, sizeof photo, "%s/ph-below", root);
        rc = run_sync(mock, conf, photo, empty, NULL);
        CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
        CHECK(g_sets == 0);
        pf_time_test_floor_path("/tmp/pf1007-net-floor-absent");
    }

    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 20;
    g_sets = 0;
    pf_time_restart();
    opt_reset(&opt);
    opt.sntp_unix = upper + 60;
    opt.http_date = (time_t)PF_SOURCE_DATE_EPOCH + 5000;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-farntp", root);
    rc = run_sync(mock, conf, photo, empty, NULL);
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(g_sets == 0);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.accepts == 0 && st.logins == 0);
    CHECK(st.sntp_queries == 0);

    pf_time_restart();
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt_reset(&opt);
    pf_mock_update(mock, &opt);
    pf_net_test_paths(NULL, NULL);
}

/* 1970-01-01T00:10:00Z and 2019-06-01T00:00:00Z sit in the window after
   1970-01-01 00:05 and before 2020. The product rule is the build instant,
   so both are below the floor. The SNTP path does not step. */
static void test_clock_rejects_pre2020_window(pf_mock *mock, const char *resolv) {
    const time_t early = 600;
    const time_t pre2020 = 1559347200;
    time_t floor = 0;
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    pf_mock_opt opt;
    pf_mock_stats st;
    pf_sntp_cfg c;
    const char *hosts[2];
    int sets_before;
    g_now = 0;
    g_allow_set = 1;
    g_sets = 0;
    pf_time_restart();
    CHECK(pf_time_floor_read(&floor) == 0);
    CHECK(floor == build);
    CHECK(pf_time_policy(0, early, 0, build) == PF_TIME_BELOW_FLOOR);
    CHECK(pf_time_policy(0, pre2020, 0, build) == PF_TIME_BELOW_FLOOR);
    CHECK(pf_time_policy(build, early, build, build) == PF_TIME_BELOW_FLOOR);
    CHECK(pf_time_policy(build, pre2020, build, build) == PF_TIME_BELOW_FLOOR);
    sets_before = g_sets;
    CHECK(pf_time_apply_sample(early, NULL) == PF_SNTP_IMPLAUSIBLE);
    CHECK(pf_time_apply_sample(pre2020, NULL) == PF_SNTP_IMPLAUSIBLE);
    CHECK(g_sets == sets_before);
    CHECK(!pf_clock_ready());
    hosts[0] = "ntp1.test.local";
    hosts[1] = "ntp2.test.local";
    memset(&c, 0, sizeof c);
    c.n_hosts = 2;
    c.hosts[0] = hosts[0];
    c.hosts[1] = hosts[1];
    c.port = pf_mock_sntp_port(mock);
    c.resolv_path = resolv;
    c.timeout_ms = 2000;
    opt_reset(&opt);
    opt.sntp_unix = early;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_IMPLAUSIBLE);
    opt.sntp_unix = pre2020;
    pf_mock_update(mock, &opt);
    CHECK(pf_sntp_sync(&c, NULL) == PF_SNTP_IMPLAUSIBLE);
    CHECK(g_sets == sets_before);
    CHECK(!pf_clock_ready());
    pf_mock_copy_stats(mock, &st);
    CHECK(st.accepts == 0 && st.sntp_queries >= 2);
    g_now = build + 100000;
    g_allow_set = 1;
    pf_time_restart();
}

/* No secrets/synology.conf. The runner steps from the gateway pair after
   the route appears, and a second start does not add a second thread. */
static void test_clock_without_synology(pf_mock *mock, const char *root) {
    char bare[256], empty[256], route[256];
    pf_mock_opt opt;
    pf_mock_stats st;
    time_t pending = 0;
    int i, first;
    const char *gw = "wlan0 00000000 0100007F 0003 0 0 0 00000000 0 0 0\n";
    snprintf(bare, sizeof bare, "%s/bare-cfg", root);
    snprintf(empty, sizeof empty, "%s/resolv-nosy", root);
    snprintf(route, sizeof route, "%s/route-nosy", root);
    CHECK(mkdir(bare, 0755) == 0);
    CHECK(write_file(empty, "", 0, 0644) == 0);
    CHECK(write_file(route, "", 0, 0644) == 0);
    pf_net_test_paths(empty, route);
    CHECK(pf_net_link_up() == 0);
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 100;
    g_allow_set = 1;
    g_sets = 0;
    g_cancel_any = 0;
    pf_time_restart();
    opt_reset(&opt);
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt.http_date = 0;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    pf_timesync_test_dial(pf_mock_sntp_port(mock));
    pf_timesync_test_wait_hook(on_ts_wait);
    g_wait_n = 0;
    g_first_wait = 0;
    g_saw_long = 0;
    pf_timesync_service_start(bare);
    pf_timesync_service_start(bare);
    for (i = 0; i < 100 && wait_seen() < 1; i++) poll(NULL, 0, 20);
    first = g_first_wait;
    CHECK(wait_seen() >= 1);
    CHECK(first >= 3000 && first <= 7000);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == 0);
    CHECK(!pf_clock_ready());
    CHECK(write_file(route, gw, strlen(gw), 0644) == 0);
    CHECK(pf_net_link_up() == 1);
    for (i = 0; i < 400 && !long_seen(); i++) poll(NULL, 0, 50);
    CHECK(long_seen());
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
    CHECK(pf_clock_ready());
    CHECK(pf_time_pending_get(&pending) == 0);
    CHECK(pending == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == 2);
    CHECK(st.accepts == 0 && st.logins == 0);
    pf_timesync_service_stop();

    g_allow_set = 0;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 20;
    g_sets = 0;
    g_cancel_any = 1;
    pf_time_restart();
    g_wait_n = 0;
    g_first_wait = 0;
    g_saw_long = 0;
    opt_reset(&opt);
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 1000;
    opt.http_date = 0;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    pf_timesync_service_start(bare);
    for (i = 0; i < 400 && wait_seen() < 1; i++) poll(NULL, 0, 50);
    CHECK(wait_seen() >= 1);
    pf_timesync_service_stop();
    CHECK(g_sets >= 1);
    CHECK(!pf_clock_ready());
    pf_mock_copy_stats(mock, &st);
    CHECK(st.accepts == 0 && st.logins == 0);
    g_cancel_any = 0;
    g_allow_set = 1;
    pf_timesync_test_wait_hook(NULL);
    pf_timesync_test_dial_clear();
}

/* Synology is configured. One runner pass queries the three ntp= names.
   The fetcher adds no SNTP query. */
static void test_clock_one_sntp_with_synology(pf_mock *mock, const char *root, const char *conf,
                                              const char *cfgdir, const char *resolv) {
    char photo[256], noroute[256];
    pf_mock_opt opt;
    pf_mock_stats st;
    int i, rc, queries;
    snprintf(photo, sizeof photo, "%s/ph-onesntp", root);
    snprintf(noroute, sizeof noroute, "%s/route-none", root);
    CHECK(write_file(noroute, "", 0, 0644) == 0);
    write_resolv(resolv, pf_mock_dns_port(mock));
    pf_net_test_paths(resolv, noroute);
    CHECK(pf_net_link_up() == 1);
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 100;
    g_allow_set = 1;
    g_sets = 0;
    g_cancel_any = 0;
    pf_time_restart();
    opt_reset(&opt);
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt.http_date = 0;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    arm_ca(pf_mock_ca_path(mock));
    pf_timesync_test_dial(pf_mock_sntp_port(mock));
    pf_synology_test_dial(resolv, "qc.test.local", "relay.test.local", pf_mock_https_port(mock),
                          pf_mock_sntp_port(mock));
    pf_timesync_test_wait_hook(on_ts_wait);
    pf_synology_test_wait_hook(on_sy_wait);
    g_wait_n = 0;
    g_first_wait = 0;
    g_saw_long = 0;
    mkdir(photo, 0755);
    pf_timesync_service_start(cfgdir);
    pf_timesync_service_start(cfgdir);
    pf_synology_service_start(cfgdir, photo);
    for (i = 0; i < 400 && !long_seen(); i++) poll(NULL, 0, 50);
    CHECK(long_seen());
    pf_timesync_service_stop();
    pf_synology_service_stop();
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == 3);
    CHECK(g_now == (time_t)PF_SOURCE_DATE_EPOCH + 100000);
    CHECK(pf_clock_ready());
    queries = st.sntp_queries;
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.sntp_queries == queries);
    CHECK(st.accepts >= 1);
    pf_timesync_test_wait_hook(NULL);
    pf_synology_test_wait_hook(NULL);
    pf_timesync_test_dial_clear();
    pf_synology_test_dial_clear();
    pf_net_test_paths(NULL, NULL);
    g_cancel_any = 0;
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt_reset(&opt);
    pf_mock_update(mock, &opt);
}

static const char *const k_rel_hosts[] = {
    "qc.test.local", "assets.test.local", "objects.test.local", "gh.test.local", NULL
};

static void rel_reset(pf_mock_release *r) {
    int i;
    memset(r, 0, sizeof *r);
    r->on = 1;
    for (i = 0; i < PF_MOCK_REL_ROUTES; i++) {
        r->route[i].stall_after = -1;
        r->route[i].truncate_at = -1;
    }
}

static void rel_loc(char *dst, size_t n, const char *host, int port, const char *path) {
    snprintf(dst, n, "https://%s:%d%s", host, port, path);
}

static pf_https *open_rel(pf_mock *m, const char *resolv, int allow, int read_ms, int total_ms) {
    pf_https *h = NULL;
    pf_https_cfg hc;
    pf_dns_cfg d;
    dns_cfg(&d, resolv, 1000, 1);
    memset(&hc, 0, sizeof hc);
    hc.host = "qc.test.local";
    hc.port = pf_mock_https_port(m);
    hc.dns = &d;
    hc.connect_ms = 5000;
    hc.read_ms = read_ms;
    hc.total_ms = total_ms;
    if (allow) hc.get_hosts = k_rel_hosts;
    arm_ca(pf_mock_ca_path(m));
    if (pf_https_open(&h, &hc) != PF_HTTP_OK) return NULL;
    return h;
}

static int get_mem(pf_https *h, const char *path, char *mem, size_t cap, size_t max_body,
                   pf_http_resp *resp) {
    pf_http_req req;
    memset(&req, 0, sizeof req);
    memset(resp, 0, sizeof *resp);
    req.method = "GET";
    req.path = path;
    req.out_mem = mem;
    req.out_cap = cap;
    req.max_body = max_body;
    return pf_https_request(h, &req, resp);
}

/* Long unused headers must not fail a redirect the client can follow.
   A 930-byte Location fits the old line buffer; the 4300-byte CSP line
   does not. 1500 bytes does not fit the old Location buffer. */
static void test_long_headers(pf_mock *m, const char *resolv) {
    pf_https *h;
    pf_http_resp resp;
    char body[64];
    size_t mark;
    int leaked;
    pf_mock_set_release(m, NULL);
    h = open_rel(m, resolv, 1, 3000, 15000);
    CHECK(h != NULL);
    if (!h) return;
    pthread_mutex_lock(&g_log_mu);
    mark = g_log_n;
    pthread_mutex_unlock(&g_log_mu);
    memset(body, 0, sizeof body);
    CHECK(get_mem(h, "/hdr-csp", body, sizeof body, 0, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(body, "landed", 6) == 0);
    memset(body, 0, sizeof body);
    CHECK(get_mem(h, "/hdr-loc-1500", body, sizeof body, 0, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 6 && memcmp(body, "landed", 6) == 0);
    pthread_mutex_lock(&g_log_mu);
    leaked = strstr(g_log + mark, "sig=") != NULL || strstr(g_log + mark, "qqqq") != NULL;
    pthread_mutex_unlock(&g_log_mu);
    CHECK(!leaked);
    CHECK(get_mem(h, "/hdr-loc-over", body, sizeof body, 0, &resp) == PF_HTTP_PROTO);
    CHECK(get_mem(h, "/hdr-status-over", body, sizeof body, 0, &resp) == PF_HTTP_PROTO);
    memset(body, 0, sizeof body);
    CHECK(get_mem(h, "/hdr-block-fit", body, sizeof body, 0, &resp) == PF_HTTP_OK);
    CHECK(resp.status == 200 && resp.body_len == 2 && memcmp(body, "OK", 2) == 0);
    CHECK(get_mem(h, "/hdr-block-over", body, sizeof body, 0, &resp) == PF_HTTP_PROTO);
    CHECK(get_mem(h, "/hdr-line-over", body, sizeof body, 0, &resp) == PF_HTTP_PROTO);
    CHECK(get_mem(h, "/hdr-cl-over", body, sizeof body, 0, &resp) == PF_HTTP_PROTO);
    CHECK(get_mem(h, "/hdr-nocrlf", body, sizeof body, 0, &resp) != PF_HTTP_OK);
    pf_https_close(h);
}

static void test_update_fetch(pf_mock *m, const char *resolv) {
    pf_mock_release rel;
    pf_mock_stats st;
    pf_http_resp resp;
    pf_https *h;
    char body[256];
    char bad[4][384];
    int port = pf_mock_https_port(m);
    int i;
    test_long_headers(m, resolv);
    rel_reset(&rel);
    rel.n_routes = 1;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/rel/no");
    rel.route[0].kind = 1;
    rel.route[0].status = 302;
    rel_loc(rel.route[0].location, sizeof rel.route[0].location, "evil.test.local", port, "/rel/body");
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        CHECK(get_mem(h, "/rel/no", body, sizeof body, 0, &resp) == PF_HTTP_REDIRECT);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1 && st.hit_rel == 1 && st.hit_rel_body == 0);

    rel_reset(&rel);
    rel.n_routes = 2;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/rel/latest");
    rel.route[0].kind = 1;
    rel.route[0].status = 302;
    rel_loc(rel.route[0].location, sizeof rel.route[0].location, "assets.test.local", port, "/rel/body");
    snprintf(rel.route[1].path, sizeof rel.route[1].path, "%s", "/rel/body");
    rel.route[1].kind = 2;
    rel.route[1].status = 200;
    rel.route[1].body_len = 11;
    rel.route[1].fill = 'Z';
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    memset(body, 0, sizeof body);
    if (h) {
        CHECK(get_mem(h, "/rel/latest", body, sizeof body, 0, &resp) == PF_HTTP_OK);
        CHECK(resp.status == 200 && resp.body_len == 11 && memcmp(body, "ZZZZZZZZZZZ", 11) == 0);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 2 && st.hit_rel == 2 && st.hit_rel_body == 1);

    rel_reset(&rel);
    rel.n_routes = 1;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/rel/big");
    rel.route[0].kind = 2;
    rel.route[0].status = 200;
    rel.route[0].body_len = 200;
    rel.route[0].fill = 'L';
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        CHECK(get_mem(h, "/rel/big", body, sizeof body, 50, &resp) == PF_HTTP_TOO_LARGE);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1);

    rel.route[0].chunked = 1;
    rel.route[0].body_len = 80;
    rel.route[0].slice = 80;
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        CHECK(get_mem(h, "/rel/big", body, sizeof body, 40, &resp) == PF_HTTP_TOO_LARGE);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1);

    rel_reset(&rel);
    rel.n_routes = 1;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/rel/stall");
    rel.route[0].kind = 2;
    rel.route[0].status = 200;
    rel.route[0].body_len = 64;
    rel.route[0].stall_after = 8;
    rel.route[0].fill = 'S';
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 600, 20000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        int64_t t0 = pf_mono_ms();
        int64_t elapsed;
        CHECK(get_mem(h, "/rel/stall", body, sizeof body, 0, &resp) == PF_HTTP_TIMEOUT);
        elapsed = pf_mono_ms() - t0;
        CHECK(elapsed >= 400 && elapsed < 5000);
        pf_https_close(h);
    }

    rel_reset(&rel);
    rel.n_routes = 1;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/rel/slow");
    rel.route[0].kind = 2;
    rel.route[0].status = 200;
    rel.route[0].body_len = 40;
    rel.route[0].slice = 8;
    rel.route[0].gap_ms = 150;
    rel.route[0].fill = 'Q';
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 250, 15000);
    CHECK(h != NULL);
    memset(body, 0, sizeof body);
    if (h) {
        CHECK(get_mem(h, "/rel/slow", body, sizeof body, 0, &resp) == PF_HTTP_OK);
        CHECK(resp.body_len == 40 && memcmp(body, "QQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQQ", 40) == 0);
        pf_https_close(h);
    }

    rel_reset(&rel);
    rel.n_routes = 4;
    snprintf(bad[0], sizeof bad[0], "http://assets.test.local:%d/x", port);
    snprintf(bad[1], sizeof bad[1], "https://user:pw@assets.test.local:%d/x", port);
    snprintf(bad[2], sizeof bad[2], "https://assets.test.local:0%d/x", port);
    snprintf(bad[3], sizeof bad[3], "https://assets.test.local:%d/x", port + 1);
    for (i = 0; i < 4; i++) {
        snprintf(rel.route[i].path, sizeof rel.route[i].path, "/rel/bad%d", i);
        rel.route[i].kind = 1;
        rel.route[i].status = 302;
        snprintf(rel.route[i].location, sizeof rel.route[i].location, "%s", bad[i]);
    }
    pf_mock_set_release(m, &rel);
    for (i = 0; i < 4; i++) {
        char path[32];
        snprintf(path, sizeof path, "/rel/bad%d", i);
        h = open_rel(m, resolv, 1, 2000, 8000);
        CHECK(h != NULL);
        pf_mock_reset_stats(m);
        if (h) {
            CHECK(get_mem(h, path, body, sizeof body, 0, &resp) == PF_HTTP_REDIRECT);
            pf_https_close(h);
        }
        pf_mock_copy_stats(m, &st);
        CHECK(st.accepts == 1);
    }

    pf_mock_set_release(m, NULL);
    h = open_rel(m, resolv, 0, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        CHECK(get_mem(h, "/get-cross", body, sizeof body, 0, &resp) == PF_HTTP_REDIRECT);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 1);

    rel_reset(&rel);
    rel.n_routes = 3;
    snprintf(rel.route[0].path, sizeof rel.route[0].path, "%s", "/hop0");
    rel.route[0].kind = 1;
    rel.route[0].status = 302;
    rel_loc(rel.route[0].location, sizeof rel.route[0].location, "assets.test.local", port, "/hop1");
    snprintf(rel.route[1].path, sizeof rel.route[1].path, "%s", "/hop1");
    rel.route[1].kind = 1;
    rel.route[1].status = 302;
    rel_loc(rel.route[1].location, sizeof rel.route[1].location, "objects.test.local", port, "/hop2");
    snprintf(rel.route[2].path, sizeof rel.route[2].path, "%s", "/hop2");
    rel.route[2].kind = 1;
    rel.route[2].status = 302;
    rel_loc(rel.route[2].location, sizeof rel.route[2].location, "gh.test.local", port, "/hop3");
    pf_mock_set_release(m, &rel);
    h = open_rel(m, resolv, 1, 2000, 8000);
    CHECK(h != NULL);
    pf_mock_reset_stats(m);
    if (h) {
        CHECK(get_mem(h, "/hop0", body, sizeof body, 0, &resp) == PF_HTTP_REDIRECT);
        pf_https_close(h);
    }
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 3 && st.hit_rel == 3 && st.hit_rel_body == 0);
    pf_mock_set_release(m, NULL);
}

void test_net(int *n, int *fail) {
    char root[384];
    if (pf_tmp_template(root, sizeof root, "pf1007-net-XXXXXX") != 0) root[0] = 0;
    char cfgdir[256], resolv[256], photo[256], conf[300];
    char jpeg_path[256];
    uint8_t rgb[12] = {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255};
    pf_mock *mock = NULL;
    pf_mock_opt opt;
    pf_mock_stats st;
    pf_sy_cfg cfg;
    int rc;
    FILE *jf;
    g_n = n;
    g_fail = fail;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    /* Default leaves are valid on [2020-01-01, 2035-01-01). This is the clock
       the TLS checks use. Outside it, every one of them fails at once. */
    if (g_now < (time_t)1577836800LL || g_now >= (time_t)2051222400LL) {
        fprintf(stderr,
                "FAIL %s:%d PF_SOURCE_DATE_EPOCH+100000 (%lld) is outside the default leaf "
                "window [2020-01-01, 2035-01-01)\n",
                __FILE__, __LINE__, (long long)g_now);
        (*g_n)++;
        (*g_fail)++;
        return;
    }
    g_allow_set = 1;
    g_sets = 0;
    pf_clock_test_hooks(hook_now, hook_set);
    pf_time_test_verify(0);
    pf_time_restart();
    pf_log_set(on_log, NULL);
    pf_time_test_floor_path("/tmp/pf1007-net-floor-absent");
    test_zone_local_rules();
    test_http_date_parse();
    test_wait_math();
    test_share_urls();
    test_relay_shape();
    CHECK(system("sh tests/check_sockets.sh") == 0);
    CHECK(system("sh tests/check_clock.sh") == 0);
    test_udhcpc();
    test_ca_pin();
    if (!mkdtemp(root)) {
        CHECK(0);
        pf_clock_test_hooks(NULL, NULL);
        pf_log_set(NULL, NULL);
        return;
    }
    snprintf(cfgdir, sizeof cfgdir, "%s/cfg", root);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
    snprintf(jpeg_path, sizeof jpeg_path, "%s/tiny.jpg", root);
    mkdir(cfgdir, 0755);
    test_route_and_link(root);
    pf_config_set_dir(cfgdir);
    CHECK(write_secret(cfgdir, 0600) == 0);
    snprintf(conf, sizeof conf, "%s/secrets/synology.conf", cfgdir);
    CHECK(pf_jpeg_encode_rgb(jpeg_path, rgb, 2, 2, 90) == 0);
    jf = fopen(jpeg_path, "rb");
    CHECK(jf != NULL);
    if (!jf) return;
    fseek(jf, 0, SEEK_END);
    g_jpeg_len = (size_t)ftell(jf);
    rewind(jf);
    g_jpeg = (unsigned char *)malloc(g_jpeg_len);
    CHECK(g_jpeg != NULL && fread(g_jpeg, 1, g_jpeg_len, jf) == g_jpeg_len);
    fclose(jf);
    opt_reset(&opt);
    if (pf_mock_start(&mock, root, &opt) != 0) {
        fprintf(stderr, "mock start failed; see %s\n", pf_mock_openssl_log());
        CHECK(0);
        free(g_jpeg);
        pf_clock_test_hooks(NULL, NULL);
        pf_log_set(NULL, NULL);
        return;
    }
    write_resolv(resolv, pf_mock_dns_port(mock));
    test_dns(mock, resolv);
    test_sntp(mock, resolv);
    test_clock_trust_sntp_only(mock, resolv);
    test_sntp_rejects_li_alarm(mock, resolv);
    test_redirects(mock, resolv);
    test_post_redirects(mock, resolv);
    test_redirect_guards(mock, resolv);
    test_case_cross_host(mock, resolv);
    test_update_fetch(mock, resolv);
    pf_mock_set_release(mock, NULL);

    snprintf(photo, sizeof photo, "%s/ph-ok", root);
    pf_mock_reset_stats(mock);
    rc = run_sync(mock, conf, photo, resolv, &cfg);
    CHECK(rc == PF_SY_OK);
    CHECK(cfg.password[0] == 0);
    CHECK(strcmp(cfg.qc_id, "share1") == 0);
    CHECK(strcmp(cfg.sharing_id, "AbCdEf") == 0);
    CHECK(state_has("state=ok"));
    CHECK(ready_stem(photo, "sy-1"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.password_ok == 1 && st.logins == 1 && st.lists == 1 && st.thumbs == 1);
    CHECK(st.login_redirects == 1);
    CHECK(strcmp(st.seen_server_id, "share1") == 0);
    CHECK(strcmp(st.seen_server_qc, "mainapp_https") == 0);
    CHECK(strcmp(st.seen_login_sharing, "\"AbCdEf\"") == 0);
    CHECK(strcmp(st.seen_hdr_sharing, "AbCdEf") == 0);
    CHECK(strcmp(st.seen_query_sharing, "\"AbCdEf\"") == 0);

    opt_reset(&opt);
    opt.login_code = 1001;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-1001", root);
    rc = run_sync(mock, conf, photo, resolv, &cfg);
    CHECK(rc == PF_SY_WRONG_PASSWORD);
    CHECK(state_has("state=wrong_password"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.logins == 1 && st.password_ok == 1 && st.lists == 0 && st.thumbs == 0);
    pf_mock_reset_stats(mock);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    /* run_sync clears the state file, so backoff must be checked without that. */
    (void)rc;
    pf_config_remove("synology.state");
    {
        pf_sy_cfg c2;
        CHECK(pf_synology_load_file(conf, &c2) == PF_SY_OK);
        point_cfg(&c2, mock, photo, resolv);
        CHECK(pf_synology_sync_once(&c2) == PF_SY_WRONG_PASSWORD);
        pf_mock_reset_stats(mock);
        CHECK(pf_synology_load_file(conf, &c2) == PF_SY_OK);
        point_cfg(&c2, mock, photo, resolv);
        CHECK(pf_synology_sync_once(&c2) == PF_SY_WRONG_PASSWORD);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.logins == 0 && st.lists == 0);
    }

    opt_reset(&opt);
    opt.list_101 = 1;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-101", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    CHECK(ready_stem(photo, "sy-1"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.logins == 2 && st.lists >= 2 && st.thumbs == 1);

    opt_reset(&opt);
    opt.list_101 = 2;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-101b", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_AUTH_FAILED);
    CHECK(state_has("state=auth_failed"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.logins == 2 && st.thumbs == 0);

    opt_reset(&opt);
    opt.n_items = 3;
    opt.video_last = 1;
    opt.png_id = 2;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-png", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    CHECK(ready_stem(photo, "sy-1"));
    CHECK(!ready_stem(photo, "sy-2"));
    CHECK(!ready_stem(photo, "sy-3"));
    CHECK(count_log("synology png skipped; no pinned png decoder") >= 1);
    CHECK(count_log("synology skip non-photo") >= 1);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.thumbs == 2 && st.thumb_count[1] == 1 && st.thumb_count[2] == 1 && st.thumb_count[3] == 0);

    opt_reset(&opt);
    opt.n_items = 250;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-250", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    CHECK(ready_stem(photo, "sy-1") && ready_stem(photo, "sy-100") && ready_stem(photo, "sy-250"));
    CHECK(!ready_stem(photo, "sy-251"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.lists == 3 && st.thumbs == 250);
    CHECK(st.n_offsets == 3 && st.offsets[0] == 0 && st.offsets[1] == 100 && st.offsets[2] == 200);
    pf_mock_reset_stats(mock);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.lists == 3 && st.thumbs == 0);
    opt_reset(&opt);
    opt.n_items = 250;
    opt.changed_id = 42;
    opt.cache_gen = 3;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.thumbs == 1 && st.thumb_count[42] == 1);
    CHECK(index_has(photo, "42", "ck-42-g3"));
    opt_reset(&opt);
    opt.n_items = 250;
    opt.omit_id = 42;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_OK);
    CHECK(ready_stem(photo, "sy-1"));
    CHECK(!ready_stem(photo, "sy-42"));
    CHECK(!index_has(photo, "42", NULL));
    CHECK(count_log("synology removed item") >= 1);

    opt_reset(&opt);
    opt.n_items = 1;
    opt.fail_list_offset = 0;
    pf_mock_update(mock, &opt);
    snprintf(photo, sizeof photo, "%s/ph-keep", root);
    seed_kept(photo);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_FAIL);
    CHECK(state_has("state=fail"));
    CHECK(access(photo, R_OK) == 0);
    {
        char kept[512];
        snprintf(kept, sizeof kept, "%s/sy-999.json", photo);
        CHECK(access(kept, R_OK) == 0);
        CHECK(index_has(photo, "999", "ck-999-g0"));
        CHECK(count_log("synology list incomplete; keeping local items") >= 1);
    }

    opt_reset(&opt);
    pf_mock_update(mock, &opt);
    pf_mock_use_cert(mock, 1);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-exp", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_TLS_FAILED);
    CHECK(state_has("state=tls_failed"));
    pf_mock_copy_stats(mock, &st);
    CHECK(st.logins == 0);
    pf_mock_use_cert(mock, 2);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-name", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_TLS_FAILED);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.logins == 0);
    pf_mock_use_cert(mock, 0);
    {
        pf_sy_cfg c2;
        pf_config_remove("synology.state");
        CHECK(pf_synology_load_file(conf, &c2) == PF_SY_OK);
        point_cfg(&c2, mock, photo, resolv);
        arm_ca(pf_mock_wrong_ca_path(mock));
        pf_mock_reset_stats(mock);
        CHECK(pf_synology_sync_once(&c2) == PF_SY_TLS_FAILED);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.logins == 0);
    }

    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 100;
    g_sets = 0;
    opt_reset(&opt);
    opt.sntp_unix = 1600000000;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    sets_clock_closed(mock, conf, root, resolv);
    g_allow_set = 0;
    g_sets = 0;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH - 20;
    opt_reset(&opt);
    opt.sntp_unix = (time_t)PF_SOURCE_DATE_EPOCH + 1000;
    pf_mock_update(mock, &opt);
    pf_mock_reset_stats(mock);
    snprintf(photo, sizeof photo, "%s/ph-denied", root);
    rc = run_sync(mock, conf, photo, resolv, NULL);
    /* The fetcher does not query SNTP, so a denied helper is not its path. */
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(!pf_clock_ready());
    CHECK(g_sets == 0);
    pf_mock_copy_stats(mock, &st);
    CHECK(st.accepts == 0 && st.logins == 0);
    CHECK(st.sntp_queries == 0);
    g_allow_set = 1;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    opt_reset(&opt);
    pf_mock_update(mock, &opt);
    {
        char down[256];
        snprintf(down, sizeof down, "%s/ph-down", root);
        live_link_outcome(mock, conf, down, resolv, 1, BE_LINK_UNREACHABLE,
                          "06e-source-unreachable");
    }

    {
        pf_sy_cfg bad;
        struct stat mode;
        CHECK(write_secret(cfgdir, 0644) == 0);
        CHECK(stat(conf, &mode) == 0);
        CHECK((mode.st_mode & 0777) == 0644);
        CHECK(pf_synology_load_file(conf, &bad) == PF_SY_BAD_CONFIG);
        CHECK(bad.password[0] == 0);
        CHECK(count_log("synology config is group or world accessible") >= 1);
        CHECK(write_secret(cfgdir, 0600) == 0);
        CHECK(stat(conf, &mode) == 0);
        CHECK((mode.st_mode & 0777) == 0600);
    }
    {
        char body[512], path[512], pw[80];
        pf_sy_cfg loaded;
        int before;
        snprintf(body, sizeof body, "share_url=%s\npassword=\nrefresh_s=900\nntp=ntp.test.local\n", k_url);
        CHECK(write_conf(cfgdir, "empty.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/empty.conf", cfgdir);
        opt_reset(&opt);
        opt.password = "";
        pf_mock_update(mock, &opt);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-empty", root);
        rc = run_sync(mock, path, photo, resolv, &loaded);
        CHECK(rc == PF_SY_OK);
        CHECK(loaded.password[0] == 0);
        CHECK(ready_stem(photo, "sy-1"));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.password_ok == 1 && st.logins == 1);
        opt_reset(&opt);
        pf_mock_update(mock, &opt);

        snprintf(body, sizeof body, "share_url=%s\nrefresh_s=900\nntp=ntp.test.local\n", k_url);
        CHECK(write_conf(cfgdir, "omit.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/omit.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_OK);
        CHECK(loaded.password[0] == 0);
        CHECK(strcmp(loaded.qc_id, "share1") == 0);
        CHECK(strcmp(loaded.sharing_id, "AbCdEf") == 0);
        CHECK(strcmp(pf_synology_catalog_album(&loaded), "share1") == 0);

        snprintf(body, sizeof body,
                 "share_url=%s\nalbum=North Room\nrefresh_s=900\nntp=ntp.test.local\n", k_url);
        CHECK(write_conf(cfgdir, "album.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/album.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_OK);
        CHECK(strcmp(pf_synology_catalog_album(&loaded), "North Room") == 0);

        snprintf(body, sizeof body,
                 "qc_id=share1\nsharing_id=AbCdEf\npassword=%s\nrefresh_s=900\nntp=ntp.test.local\n", k_pw);
        CHECK(write_conf(cfgdir, "pair.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/pair.conf", cfgdir);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-pair", root);
        rc = run_sync(mock, path, photo, resolv, &loaded);
        CHECK(rc == PF_SY_OK);
        CHECK(strcmp(loaded.qc_id, "share1") == 0);
        CHECK(strcmp(loaded.sharing_id, "AbCdEf") == 0);
        pf_mock_copy_stats(mock, &st);
        CHECK(strcmp(st.seen_server_id, "share1") == 0);
        CHECK(strcmp(st.seen_login_sharing, "\"AbCdEf\"") == 0);
        CHECK(strcmp(st.seen_hdr_sharing, "AbCdEf") == 0);

        snprintf(body, sizeof body,
                 "share_url=%s\nqc_id=otherid\nsharing_id=ZZZZZZ\npassword=%s\n", k_url, k_pw);
        CHECK(write_conf(cfgdir, "wins.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/wins.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_OK);
        CHECK(strcmp(loaded.qc_id, "share1") == 0);
        CHECK(strcmp(loaded.sharing_id, "AbCdEf") == 0);

        memset(pw, 'p', 65);
        pw[65] = 0;
        snprintf(body, sizeof body, "share_url=%s\npassword=%s\n", k_url, pw);
        CHECK(write_conf(cfgdir, "longpw.conf", body) == 0);
        snprintf(path, sizeof path, "%s/secrets/longpw.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_BAD_CONFIG);
        CHECK(loaded.password[0] == 0);

        CHECK(write_conf(cfgdir, "noid.conf", "sharing_id=AbCdEf\npassword=x\n") == 0);
        snprintf(path, sizeof path, "%s/secrets/noid.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_BAD_CONFIG);
        CHECK(count_log("synology sharing_id requires qc_id") >= 1);
        CHECK(loaded.password[0] == 0);

        CHECK(write_conf(cfgdir, "nourl.conf", "password=x\n") == 0);
        snprintf(path, sizeof path, "%s/secrets/nourl.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_BAD_CONFIG);
        CHECK(count_log("synology config missing share url") >= 1);

        before = count_log("synology gofile.me link rejected");
        CHECK(write_conf(cfgdir, "gofile.conf", "share_url=https://gofile.me/d/AbCdEf\npassword=x\n") == 0);
        snprintf(path, sizeof path, "%s/secrets/gofile.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_GOFILE);
        CHECK(count_log("synology gofile.me link rejected") == before + 1);
        CHECK(loaded.password[0] == 0);

        before = count_log("synology host not supported yet");
        CHECK(write_conf(cfgdir, "ddns.conf",
                         "share_url=https://nas.synology.me/mo/sharing/AbCdEf\npassword=x\n") == 0);
        snprintf(path, sizeof path, "%s/secrets/ddns.conf", cfgdir);
        pf_mock_reset_stats(mock);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_NOT_SUPPORTED);
        CHECK(count_log("synology host not supported yet") == before + 1);
        CHECK(strstr(g_log, "nas.synology.me") == NULL);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.accepts == 0);
        CHECK(loaded.password[0] == 0);

        before = count_log("synology share url rejected");
        CHECK(write_conf(cfgdir, "http.conf",
                         "share_url=http://share1.quickconnect.to/mo/sharing/AbCdEf\n") == 0);
        snprintf(path, sizeof path, "%s/secrets/http.conf", cfgdir);
        CHECK(pf_synology_load_file(path, &loaded) == PF_SY_BAD_CONFIG);
        CHECK(count_log("synology share url rejected") == before + 1);

        opt_reset(&opt);
        opt.n_items = 2;
        opt.png_name_id = 1;
        opt.png_id = 2;
        pf_mock_update(mock, &opt);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-pngjpg", root);
        rc = run_sync(mock, conf, photo, resolv, NULL);
        CHECK(rc == PF_SY_OK);
        CHECK(ready_stem(photo, "sy-1"));
        CHECK(!ready_stem(photo, "sy-2"));
        CHECK(state_has("skip_n=1\n"));
        CHECK(state_has("photo_problem=0\n"));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.thumbs == 2 && st.thumb_count[1] == 1 && st.thumb_count[2] == 1);

        opt_reset(&opt);
        opt.n_items = 3;
        opt.png_all = 1;
        pf_mock_update(mock, &opt);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-prob", root);
        rc = run_sync(mock, conf, photo, resolv, NULL);
        CHECK(rc == PF_SY_OK);
        CHECK(!ready_stem(photo, "sy-1") && !ready_stem(photo, "sy-2") && !ready_stem(photo, "sy-3"));
        CHECK(state_has("state=ok"));
        CHECK(state_has("skip_n=3\n"));
        CHECK(state_has("photo_problem=1\n"));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.thumbs == 3);

        opt_reset(&opt);
        opt.n_items = 1;
        opt.png_id = 1;
        pf_mock_update(mock, &opt);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-left", root);
        rc = run_sync(mock, conf, photo, resolv, NULL);
        CHECK(rc == PF_SY_OK);
        CHECK(state_has("skip_n=1\n"));
        CHECK(state_has("photo_problem=0\n"));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.thumbs == 1);
        pf_mock_reset_stats(mock);
        CHECK(sync_keep(mock, conf, photo, resolv) == PF_SY_OK);
        CHECK(state_has("skip_n=2\n"));
        pf_mock_reset_stats(mock);
        CHECK(sync_keep(mock, conf, photo, resolv) == PF_SY_OK);
        CHECK(state_has("skip_n=3\n"));
        CHECK(state_has("photo_problem=1\n"));
        pf_mock_copy_stats(mock, &st);
        CHECK(st.thumbs == 1);
        pf_mock_reset_stats(mock);
        CHECK(sync_keep(mock, conf, photo, resolv) == PF_SY_OK);
        pf_mock_copy_stats(mock, &st);
        CHECK(st.thumbs == 0 && st.lists == 1);
        CHECK(count_log("synology item left out") >= 1);
        CHECK(state_has("photo_problem=0\n"));
        CHECK(state_has("skip_n=0\n"));
        opt_reset(&opt);
        pf_mock_update(mock, &opt);
    }
    {
        char empty[256];
        int accepts;
        snprintf(empty, sizeof empty, "%s/empty-resolv", root);
        write_file(empty, "", 0, 0644);
        pf_mock_reset_stats(mock);
        snprintf(photo, sizeof photo, "%s/ph-nores", root);
        rc = run_sync(mock, conf, photo, empty, NULL);
        CHECK(rc == PF_SY_NO_RESOLVER);
        CHECK(state_has("state=no_resolver"));
        pf_mock_copy_stats(mock, &st);
        accepts = st.accepts;
        CHECK(accepts == 0 && st.logins == 0);
    }

    CHECK(secrets_absent());
    {
        char full[256];
        pf_mock_reset_stats(mock);
        snprintf(full, sizeof full, "%s/ph-full", root);
        pf_synology_storage_test_hook(1, 1000, 0);
        rc = run_sync(mock, conf, full, resolv, NULL);
        CHECK(rc == PF_SY_STORAGE_FULL);
        CHECK(state_has("state=storage_full"));
        CHECK(!ready_stem(full, "sy-1"));
        pf_synology_storage_test_hook(1, (uint64_t)PF_STORAGE_RESERVE_BYTES + (uint64_t)PF_STORAGE_ITEM_BUDGET,
                                      (uint64_t)PF_STORAGE_QUOTA_BYTES);
        snprintf(full, sizeof full, "%s/ph-quota", root);
        rc = run_sync(mock, conf, full, resolv, NULL);
        CHECK(rc == PF_SY_STORAGE_FULL);
        CHECK(!ready_stem(full, "sy-1"));
        pf_synology_storage_test_hook(1,
            (uint64_t)PF_STORAGE_RESERVE_BYTES + (uint64_t)PF_STORAGE_ITEM_BUDGET, 0);
        snprintf(full, sizeof full, "%s/ph-room", root);
        rc = run_sync(mock, conf, full, resolv, NULL);
        CHECK(rc == PF_SY_OK);
        CHECK(ready_stem(full, "sy-1"));
        pf_synology_storage_test_hook(0, 0, 0);
    }
    {
        int tids[8];
        unsigned long inodes[8];
        int nt = pf_mock_tids(mock, tids, 8);
        int ni = pf_mock_socket_inodes(mock, inodes, 8);
        CHECK(nt >= 2);
        CHECK(ni >= 4);
        CHECK(listening_owned_by_us(inodes, ni) == 0);
    }
    test_clock_rejects_pre2020_window(mock, resolv);
    test_clock_when_network_up(mock, root, conf, cfgdir);
    test_clock_without_synology(mock, root);
    test_clock_one_sntp_with_synology(mock, root, conf, cfgdir, resolv);
    pf_mock_stop(mock);
    free(g_jpeg);
    g_jpeg = NULL;
    {
        char svc[384];
        if (pf_tmp_template(svc, sizeof svc, "pf1007-svc-XXXXXX") != 0) svc[0] = 0;
        char sphoto[256];
        int i, saw = 0;
        if (!mkdtemp(svc)) {
            CHECK(0);
        } else {
            snprintf(sphoto, sizeof sphoto, "%s/photos", svc);
            mkdir(sphoto, 0755);
            pf_synology_service_start(svc, sphoto);
            for (i = 0; i < 30 && !saw; i++) {
                char buf[256];
                size_t nread = 0;
                poll(NULL, 0, 50);
                if (pf_config_read("synology.state", buf, sizeof buf, &nread) == 0) {
                    buf[nread < sizeof buf ? nread : sizeof buf - 1] = 0;
                    if (strstr(buf, "need_config")) saw = 1;
                }
            }
            CHECK(saw);
            CHECK(listening_owned_by_us(NULL, 0) == 0);
            pf_synology_service_stop();
        }
    }
    CHECK(secrets_absent());
    pf_synology_storage_test_hook(0, 0, 0);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_time_test_floor_path(NULL);
    pf_clock_test_hooks(NULL, NULL);
    pf_log_set(NULL, NULL);
}

void test_net_get_allowlist(int *n, int *fail) {
    char root[384], resolv[512];
    pf_mock *mock = NULL;
    pf_mock_opt opt;
    g_n = n;
    g_fail = fail;
    g_now = (time_t)PF_SOURCE_DATE_EPOCH + 100000;
    if (g_now < (time_t)1577836800LL || g_now >= (time_t)2051222400LL) {
        fprintf(stderr,
                "FAIL %s:%d PF_SOURCE_DATE_EPOCH+100000 (%lld) is outside the default leaf "
                "window [2020-01-01, 2035-01-01)\n",
                __FILE__, __LINE__, (long long)g_now);
        (*g_n)++;
        (*g_fail)++;
        return;
    }
    g_allow_set = 1;
    g_sets = 0;
    g_log_n = 0;
    g_log[0] = 0;
    pf_clock_test_hooks(hook_now, hook_set);
    pf_time_test_verify(0);
    pf_time_restart();
    pf_log_set(on_log, NULL);
    if (pf_tmp_template(root, sizeof root, "pf1007-rel-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        pf_clock_test_hooks(NULL, NULL);
        pf_log_set(NULL, NULL);
        return;
    }
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", root);
    opt_reset(&opt);
    if (pf_mock_start(&mock, root, &opt) != 0) {
        CHECK(0);
        pf_clock_test_hooks(NULL, NULL);
        pf_log_set(NULL, NULL);
        return;
    }
    write_resolv(resolv, pf_mock_dns_port(mock));
    test_update_fetch(mock, resolv);
    pf_mock_set_release(mock, NULL);
    pf_mock_stop(mock);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_clock_test_hooks(NULL, NULL);
    pf_log_set(NULL, NULL);
}

static int poll_live_link(be_link_result_t *got) {
    int i;
    for (i = 0; i < 400; i++) {
        if (pf_source_live_check_poll(0, got)) return 1;
        poll(NULL, 0, 50);
    }
    return 0;
}

/* The check result, not the fetcher return alone. https_port > 0 replaces the mock port. */
static void live_link_outcome(pf_mock *m, const char *conf, const char *photo, const char *resolv,
                              int https_port, be_link_result_t expect, const char *screen) {
    pf_sy_cfg point;
    be_link_result_t got = BE_LINK_NONE;
    struct stat before, after;
    int have = stat(conf, &before) == 0;
    memset(&point, 0, sizeof point);
    point_cfg(&point, m, photo, resolv);
    if (https_port > 0) point.https_port = https_port;
    pf_source_live_test_point(&point);
    CHECK(pf_source_live_check_link(k_url, k_pw) == BE_OK);
    if (!poll_live_link(&got)) {
        pf_source_live_check_cancel();
        pf_source_live_test_point(NULL);
        CHECK(0);
        return;
    }
    CHECK(got == expect);
    CHECK(strcmp(pf_source_outcome_screen((int)got), screen) == 0);
    if (expect == BE_LINK_CLOCK)
        CHECK(strcmp(screen, "06e-source-unreachable") != 0);
    CHECK(pf_source_live_test_pw_clear() == 1);
    if (have) {
        CHECK(stat(conf, &after) == 0);
        CHECK(before.st_size == after.st_size);
        CHECK(before.st_mtime == after.st_mtime && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec);
    }
    pf_source_live_check_cancel();
    pf_source_live_test_point(NULL);
}

/* Clock stays closed when SNTP cannot move it to the build date. */
static void sets_clock_closed(pf_mock *m, const char *conf, const char *root, const char *resolv) {
    char photo[256];
    char path[512];
    char buf[512];
    const char *seed = "state=ok\nfail_count=0\n";
    pf_mock_stats st;
    struct stat before, after;
    pf_sy_cfg cfg;
    size_t n = 0;
    int rc;
    int logs;
    snprintf(photo, sizeof photo, "%s/ph-clock", root);
    snprintf(path, sizeof path, "%s/synology.state", pf_config_dir());
    CHECK(pf_config_write("synology.state", seed, strlen(seed), 1) == 0);
    CHECK(stat(path, &before) == 0);
    logs = count_log("synology clock gate closed");
    CHECK(pf_synology_load_file(conf, &cfg) == PF_SY_OK);
    point_cfg(&cfg, m, photo, resolv);
    rc = pf_synology_sync_once(&cfg);
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(count_log("synology clock gate closed") == logs + 1);
    CHECK(stat(path, &after) == 0);
    CHECK(before.st_ino == after.st_ino);
    CHECK(before.st_size == after.st_size);
    CHECK(pf_config_read("synology.state", buf, sizeof buf, &n) == 0);
    if (n >= sizeof buf) n = sizeof buf - 1;
    buf[n] = 0;
    CHECK(strcmp(buf, seed) == 0);
    CHECK(!state_has("state=clock_closed"));
    CHECK(g_sets == 0);
    rc = run_sync(m, conf, photo, resolv, NULL);
    CHECK(rc == PF_SY_CLOCK_CLOSED);
    CHECK(!state_exists());
    CHECK(g_sets == 0);
    pf_mock_copy_stats(m, &st);
    CHECK(st.accepts == 0 && st.logins == 0);
    live_link_outcome(m, conf, photo, resolv, 0, BE_LINK_CLOCK, "06tm-clock-closed");
    CHECK(!state_exists());
}
