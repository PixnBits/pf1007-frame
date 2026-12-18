#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "fetch.h"

#include "manifest.h"
#include "pubkey.h"
#include "state.h"
#include "src/net/clock.h"
#include "src/net/http.h"
#include "src/net/log.h"
#include "src/net/netjob.h"
#include "src/net/netup.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "mbedtls/sha256.h"

/* Production GET allowlist. Tests pass their own host list. */
static const char *const k_prod_hosts[] = {
    "github.com",
    "release-assets.githubusercontent.com",
    "objects.githubusercontent.com",
    NULL
};

static const char *k_names[3] = {
    "zImage",
    "sun8i-a33-pf1007-emmc.dtb",
    "uInitrd"
};

enum { PF_UPF_SPACE_SLACK = 8 * 1024 * 1024 };

#ifdef PF_TEST
static int (*g_space_free)(const char *path, uint64_t *free_bytes);
void pf_update_test_space_free(int (*fn)(const char *path, uint64_t *free_bytes)) { g_space_free = fn; }
#endif

static int dir_free_bytes(const char *dir, uint64_t *out) {
    struct statvfs sv;
#ifdef PF_TEST
    if (g_space_free) return g_space_free(dir, out);
#endif
    if (statvfs(dir, &sv) != 0 || sv.f_frsize == 0) return -1;
    if ((uint64_t)sv.f_bavail > UINT64_MAX / (uint64_t)sv.f_frsize) return -1;
    *out = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
    return 0;
}

static int join2(char *dst, size_t n, const char *a, const char *b) {
    int k;
    if (!dst || n < 2 || !a || !a[0] || !b || !b[0] || strchr(b, '/')) return -1;
    k = snprintf(dst, n, "%s/%s", a, b);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static int mkdir_dir(const char *path) {
    struct stat st;
    if (!path || !path[0]) return -1;
    if (mkdir(path, 0700) == 0) return 0;
    if (errno != EEXIST) return -1;
    if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    return 0;
}

static int fsync_dir(const char *dir) {
    int d = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int rc;
    if (d < 0) return -1;
    rc = fsync(d);
    close(d);
    return rc == 0 ? 0 : -1;
}

static int write_reg(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    const char *p = (const char *)data;
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < n) {
        ssize_t w = write(fd, p + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) {
        close(fd);
        return -1;
    }
    return close(fd) == 0 ? 0 : -1;
}

static void unlink_name(const char *dir, const char *name) {
    char path[512];
    if (join2(path, sizeof path, dir, name) != 0) return;
    if (unlink(path) != 0) return;
}

static void wipe_dir_names(const char *dir) {
    static const char *names[] = {
        "zImage",
        "sun8i-a33-pf1007-emmc.dtb",
        "uInitrd",
        "update-manifest.txt",
        "update-manifest.sig",
        "update-keyset.txt",
        "update-keyset.sig",
        "zImage.new",
        "sun8i-a33-pf1007-emmc.dtb.new",
        "uInitrd.new",
        "READY",
        NULL
    };
    struct stat st;
    int i;
    if (!dir) return;
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    for (i = 0; names[i]; i++) unlink_name(dir, names[i]);
}

static int repo_ok(const char *s) {
    size_t i, n;
    int prev_slash = 1;
    if (!s) return 0;
    n = strlen(s);
    if (n < 3 || n > 80 || s[0] == '/' || s[n - 1] == '/') return 0;
    if (strstr(s, "..")) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/') {
            if (prev_slash) return 0;
            prev_slash = 1;
            continue;
        }
        prev_slash = 0;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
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
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
            return 0;
        if (++lab > 63) return 0;
    }
    return lab > 0 && dots > 0;
}

static int token_ok(const char *s, size_t max) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > max) return 0;
    if (strstr(s, "..") || strchr(s, '/')) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static void hex32(const unsigned char d[32], char out[65]) {
    static const char *h = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = h[d[i] >> 4];
        out[i * 2 + 1] = h[d[i] & 15];
    }
    out[64] = 0;
}

static int sha256_buf(const void *p, size_t n, unsigned char out[32]) {
    return mbedtls_sha256((const unsigned char *)p, n, out, 0) == 0 ? 0 : -1;
}

static int sha256_file(const char *path, unsigned char out[32], uint64_t *nbytes) {
    mbedtls_sha256_context ctx;
    unsigned char buf[8192];
    uint64_t n = 0;
    int fd, rc = -1, missing = 0;
    fd = pf_upd_open_reg(path, &missing);
    if (fd < 0) return -1;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        close(fd);
        return -1;
    }
    for (;;) {
        ssize_t r = read(fd, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        if (r == 0) break;
        if (mbedtls_sha256_update(&ctx, buf, (size_t)r) != 0) goto out;
        n += (uint64_t)r;
    }
    if (mbedtls_sha256_finish(&ctx, out) != 0) goto out;
    if (nbytes) *nbytes = n;
    rc = 0;
out:
    mbedtls_sha256_free(&ctx);
    close(fd);
    return rc;
}

static int write_rejected(const char *update_dir, const unsigned char sha[32]) {
    char hex[66];
    char path[512], tmp[512];
    int fd;
    int kn;
    hex32(sha, hex);
    hex[64] = '\n';
    if (join2(path, sizeof path, update_dir, "rejected") != 0) return -1;
    kn = snprintf(tmp, sizeof tmp, "%s/.rejected.tmp", update_dir);
    if (kn < 0 || (size_t)kn >= sizeof tmp) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return -1;
    if (write(fd, hex, 65) != 65 || fsync(fd) != 0) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return fsync_dir(update_dir);
}

static int reject_code(int code) {
    return code == PF_UPF_BADSIG || code == PF_UPF_PARSE || code == PF_UPF_HASH || code == PF_UPF_SIZE;
}

/* Map a finished request. Open's clock refusal is handled by the caller
   and stays CLOCK. A request CLOCK while the wall clock is still ready
   is a dropped body: TRUNC for a payload, HTTP for the manifest. */
static int map_http(int st, int status, int payload) {
    if (st == PF_HTTP_CANCEL) return PF_UPF_CANCEL;
    if (st == PF_HTTP_REDIRECT) return PF_UPF_REDIRECT;
    if (st == PF_HTTP_TOO_LARGE) return payload ? PF_UPF_SIZE : PF_UPF_HTTP;
    if (st == PF_HTTP_IO) return PF_UPF_IO;
    if (st == PF_HTTP_CLOCK) {
        if (!pf_clock_ready()) return PF_UPF_CLOCK;
        return payload ? PF_UPF_TRUNC : PF_UPF_HTTP;
    }
    if (st != PF_HTTP_OK) return PF_UPF_HTTP;
    if (status == 200) return PF_UPF_OK;
    if (status == 404) return PF_UPF_NOTFOUND;
    if (status == 429) return PF_UPF_LIMIT;
    return PF_UPF_HTTP;
}

static const char *http_kind(int st) {
    switch (st) {
    case PF_HTTP_OK: return "OK";
    case PF_HTTP_CLOCK: return "CLOCK";
    case PF_HTTP_NO_RESOLVER: return "NO_RESOLVER";
    case PF_HTTP_DNS: return "DNS";
    case PF_HTTP_TLS: return "TLS";
    case PF_HTTP_TIMEOUT: return "TIMEOUT";
    case PF_HTTP_PROTO: return "PROTO";
    case PF_HTTP_REDIRECT: return "REDIRECT";
    case PF_HTTP_CANCEL: return "CANCEL";
    case PF_HTTP_IO: return "IO";
    case PF_HTTP_TOO_LARGE: return "TOO_LARGE";
    default: return "OTHER";
    }
}

/* One line, no URL. Query strings on a CDN Location must not be logged. */
static void log_fetch_fail(int code, int st, int status) {
    if (code == PF_UPF_OK) return;
    pf_logf("update fetch %s http=%s status=%d", pf_upd_fetch_str(code), http_kind(st), status);
}

static int https_get(const pf_upd_fetch_cfg *cfg, const char *host, const char *const *hosts,
                     const char *path, int payload, FILE *out_file, char *out_mem, size_t out_cap,
                     size_t max_body, pf_http_resp *resp) {
    pf_https *c = NULL;
    pf_https_cfg hc;
    pf_dns_cfg dns;
    pf_http_req req;
    int st, code;
    /* Trusted NTP, not merely a wall clock past the build epoch.
       pf_https_open checks that epoch and does not dial. The dial is
       inside pf_https_request. An untrusted clock never reaches open. */
    if (!pf_clock_trusted()) return PF_UPF_CLOCK;
    memset(&dns, 0, sizeof dns);
    dns.resolv_path = cfg->resolv_path ? cfg->resolv_path : pf_net_resolv_path();
    dns.timeout_ms = 2000;
    dns.retries = 1;
    dns.cancel = cfg->cancel;
    memset(&hc, 0, sizeof hc);
    hc.host = host;
    hc.port = cfg->port;
    hc.dns = &dns;
    hc.cancel = cfg->cancel;
    hc.connect_ms = cfg->connect_ms > 0 ? cfg->connect_ms : 10000;
    hc.read_ms = cfg->read_ms > 0 ? cfg->read_ms : 30000;
    if (payload)
        hc.total_ms = cfg->payload_total_ms > 0 ? cfg->payload_total_ms : 1200000;
    else
        hc.total_ms = cfg->manifest_total_ms > 0 ? cfg->manifest_total_ms : 60000;
    hc.get_hosts = hosts;
    hc.max_get_redirects = 4;
    st = pf_https_open(&c, &hc);
    if (st == PF_HTTP_CLOCK) {
        log_fetch_fail(PF_UPF_CLOCK, st, 0);
        return PF_UPF_CLOCK;
    }
    if (st != PF_HTTP_OK) {
        log_fetch_fail(PF_UPF_HTTP, st, 0);
        return PF_UPF_HTTP;
    }
    memset(&req, 0, sizeof req);
    memset(resp, 0, sizeof *resp);
    req.method = "GET";
    req.path = path;
    req.out_file = out_file;
    req.out_mem = out_mem;
    req.out_cap = out_cap;
    req.max_body = max_body;
    st = pf_https_request(c, &req, resp);
    code = map_http(st, resp->status, payload);
    pf_https_close(c);
    log_fetch_fail(code, st, resp->status);
    return code;
}

static int open_out(const char *path, FILE **fp) {
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    *fp = fdopen(fd, "w+");
    if (!*fp) {
        close(fd);
        return -1;
    }
    return 0;
}

static int map_decide(int rc) {
    switch (rc) {
    case PF_UPD_OK: return PF_UPF_OK;
    case PF_UPD_NOKEY: return PF_UPF_NOKEY;
    case PF_UPD_NOFILE: return PF_UPF_NOFILE;
    case PF_UPD_BADSIG: return PF_UPF_BADSIG;
    case PF_UPD_PARSE: return PF_UPF_PARSE;
    case PF_UPD_BOARD: return PF_UPF_BOARD;
    case PF_UPD_TAG: return PF_UPF_TAG;
    case PF_UPD_OLD: return PF_UPF_OLD;
    case PF_UPD_FLOOR: return PF_UPF_FLOOR;
    case PF_UPD_BAD: return PF_UPF_BAD;
    case PF_UPD_MINFROM: return PF_UPF_MINFROM;
    case PF_UPD_UNNUMBERED: return PF_UPF_UNNUMBERED;
    case PF_UPD_JUMP: return PF_UPF_JUMP;
    case PF_UPD_STALE: return PF_UPF_STALE;
    case PF_UPD_ISSUED: return PF_UPF_ISSUED;
    case PF_UPD_KEYSET: return PF_UPF_BADSIG;
    default: return PF_UPF_HTTP;
    }
}

static void drop_keys(pf_upd_keyset *a, pf_upd_keyset *b) {
    pf_upd_keyset_free(a);
    pf_upd_keyset_free(b);
}

static int commit_staged(const char *update_dir, const char *tmp, const char *staged,
                         const void *man, size_t man_n, const void *sig, size_t sig_n,
                         const void *ks, size_t ks_n, const void *ksig, size_t ksig_n) {
    char from[512], to[512], ready[512];
    int i;
    unlink_name(staged, "READY");
    unlink_name(staged, "update-keyset.txt");
    unlink_name(staged, "update-keyset.sig");
    for (i = 0; i < 3; i++) {
        if (join2(from, sizeof from, tmp, k_names[i]) != 0) return -1;
        if (join2(to, sizeof to, staged, k_names[i]) != 0) return -1;
        if (rename(from, to) != 0) return -1;
    }
    if (join2(to, sizeof to, staged, "update-manifest.txt") != 0) return -1;
    if (write_reg(to, man, man_n) != 0) return -1;
    if (join2(to, sizeof to, staged, "update-manifest.sig") != 0) return -1;
    if (write_reg(to, sig, sig_n) != 0) return -1;
    if (ks && ks_n > 0) {
        if (join2(to, sizeof to, staged, "update-keyset.txt") != 0) return -1;
        if (write_reg(to, ks, ks_n) != 0) return -1;
        if (join2(to, sizeof to, staged, "update-keyset.sig") != 0) return -1;
        if (write_reg(to, ksig, ksig_n) != 0) return -1;
    }
    if (fsync_dir(staged) != 0) return -1;
    if (join2(ready, sizeof ready, staged, "READY") != 0) return -1;
    if (write_reg(ready, "1\n", 2) != 0) return -1;
    if (fsync_dir(staged) != 0) return -1;
    wipe_dir_names(tmp);
    (void)update_dir;
    return 0;
}

static int fetch_locked(const pf_upd_fetch_cfg *cfg, pf_upd_fetch_result *out) {
    const char *host = cfg->host && cfg->host[0] ? cfg->host : "github.com";
    const char *repo = cfg->repo && cfg->repo[0] ? cfg->repo : "PixnBits/pf1007-frame";
    const char *const *hosts = cfg->allow_hosts ? cfg->allow_hosts : k_prod_hosts;
    pf_upd_state_paths paths;
    pf_upd_state st;
    pf_upd_decide dec;
    pf_upd_manifest man;
    pf_upd_keyset *ks = NULL;
    pf_upd_keyset *next = NULL;
    pf_http_resp resp;
    unsigned char man_buf[PF_UPD_MANIFEST_MAX];
    unsigned char sig_buf[PF_UPD_SIG_MAX];
    unsigned char ks_buf[PF_UPD_KEYSET_MAX];
    unsigned char ks_sig[PF_UPD_SIG_MAX];
    unsigned char sha[32];
    char tmp[512], staged[512], url[512], path[512];
    char got_hex[65];
    int code = PF_UPF_IO;
    int i;
    int have_ks = 0;
    size_t man_n = 0, sig_n = 0, ks_n = 0, ks_sig_n = 0;

    memset(out, 0, sizeof *out);
    if (!repo_ok(repo) || !host_ok(host)) return PF_UPF_IO;
    if (cfg->port < 0 || cfg->port > 65535) return PF_UPF_IO;
    if (join2(tmp, sizeof tmp, cfg->update_dir, "tmp") != 0) return PF_UPF_IO;
    if (join2(staged, sizeof staged, cfg->update_dir, "staged") != 0) return PF_UPF_IO;
    if (mkdir_dir(cfg->update_dir) != 0 || mkdir_dir(tmp) != 0 || mkdir_dir(staged) != 0)
        return PF_UPF_IO;
    memset(&paths, 0, sizeof paths);
    paths.update_dir = cfg->update_dir;
    paths.floor_dir = cfg->floor_dir;
    paths.build_file = cfg->build_file;
    if (pf_upd_state_load(&paths, &st) != 0) return PF_UPF_IO;

    /* mutation-anchor: key-before-fetch */
    code = pf_upd_keyset_load_effective(cfg->pubkey_path, cfg->floor_dir, &ks);
    if (code == PF_UPD_NOFILE) return PF_UPF_NOFILE;
    if (code != PF_UPD_OK || !ks || !pf_upd_keyset_usable(ks)) {
        pf_upd_keyset_free(ks);
        return PF_UPF_NOKEY;
    }
    /* mutation-anchor: key-before-fetch-end */
    if (cfg->target_slot != 'a' && cfg->target_slot != 'b') {
        drop_keys(ks, next);
        return PF_UPF_IO;
    }

    if (cfg->phase) cfg->phase(PF_UPF_PHASE_CHECK, cfg->phase_ctx);
    if (cfg->cancel && cfg->cancel()) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_CANCEL;
    }
    if (snprintf(url, sizeof url, "/%s/releases/latest/download/update-manifest.txt", repo) < 0 ||
        strlen(url) >= sizeof url) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_IO;
    }
    code = https_get(cfg, host, hosts, url, 0, NULL, (char *)man_buf, sizeof man_buf,
                     PF_UPD_MANIFEST_MAX, &resp);
    if (code != PF_UPF_OK) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return code;
    }
    man_n = resp.body_len;
    if (man_n == 0 || man_n > PF_UPD_MANIFEST_MAX) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_HTTP;
    }
    if (sha256_buf(man_buf, man_n, sha) != 0) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_IO;
    }
    memcpy(out->manifest_sha, sha, 32);
    out->have_sha = 1;
    hex32(sha, got_hex);
    if (st.rejected_hex[0] && strcmp(st.rejected_hex, got_hex) == 0) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_REJECTED;
    }

    if (cfg->cancel && cfg->cancel()) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_CANCEL;
    }
    if (snprintf(url, sizeof url, "/%s/releases/latest/download/update-manifest.%c.sig", repo,
                 cfg->target_slot) < 0) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_IO;
    }
    code = https_get(cfg, host, hosts, url, 0, NULL, (char *)sig_buf, sizeof sig_buf, PF_UPD_SIG_MAX,
                     &resp);
    if (code != PF_UPF_OK) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return code;
    }
    sig_n = resp.body_len;
    if (sig_n == 0 || sig_n > PF_UPD_SIG_MAX) {
        drop_keys(ks, next); ks = NULL; next = NULL;
        return PF_UPF_HTTP;
    }

    {
        pf_upd_manifest peek;
        const pf_upd_keyset *use = ks;
        memset(&peek, 0, sizeof peek);
        if (pf_upd_manifest_parse(man_buf, man_n, &peek) == 0 && peek.have_keyset &&
            peek.keyset > pf_upd_keyset_number(ks)) {
            if (snprintf(url, sizeof url, "/%s/releases/latest/download/update-keyset.txt", repo) < 0) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return PF_UPF_IO;
            }
            code = https_get(cfg, host, hosts, url, 0, NULL, (char *)ks_buf, sizeof ks_buf,
                             PF_UPD_KEYSET_MAX, &resp);
            if (code != PF_UPF_OK) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return code;
            }
            ks_n = resp.body_len;
            if (ks_n == 0 || ks_n > PF_UPD_KEYSET_MAX) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return PF_UPF_HTTP;
            }
            if (snprintf(url, sizeof url, "/%s/releases/latest/download/update-keyset.sig", repo) < 0) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return PF_UPF_IO;
            }
            code = https_get(cfg, host, hosts, url, 0, NULL, (char *)ks_sig, sizeof ks_sig,
                             PF_UPD_SIG_MAX, &resp);
            if (code != PF_UPF_OK) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return code;
            }
            ks_sig_n = resp.body_len;
            if (ks_sig_n == 0 || ks_sig_n > PF_UPD_SIG_MAX) {
                drop_keys(ks, next); ks = NULL; next = NULL;
                return PF_UPF_HTTP;
            }
            code = pf_upd_keyset_object_ok(ks, ks_buf, ks_n, ks_sig, ks_sig_n, &next);
            if (code != PF_UPD_OK || !next || pf_upd_keyset_number(next) != peek.keyset) {
                int mapped = (code == PF_UPD_OK) ? PF_UPF_BADSIG : map_decide(code);
                drop_keys(ks, next); ks = NULL; next = NULL;
                return mapped;
            }
            use = next;
            have_ks = 1;
        }
        memset(&dec, 0, sizeof dec);
        dec.running_build = st.running_build;
        dec.floor = st.floor;
        dec.bad_build = st.bad_build;
        dec.issued_at = st.issued_at;
        code = map_decide(pf_upd_manifest_check_set(use, man_buf, man_n, sig_buf, sig_n,
                                                    cfg->target_slot, &dec, &man));
    }
    drop_keys(ks, next); ks = NULL; next = NULL;
    if (code != PF_UPF_OK) {
        if (man.version[0] && strlen(man.version) < sizeof out->version)
            memcpy(out->version, man.version, strlen(man.version) + 1);
        out->build = man.build;
        if (reject_code(code)) write_rejected(cfg->update_dir, sha);
        return code;
    }
    if (strlen(man.version) >= sizeof out->version) return PF_UPF_PARSE;
    memcpy(out->version, man.version, strlen(man.version) + 1);
    out->build = man.build;
    if (!token_ok(man.tag, 33)) return PF_UPF_TAG;

    if (cfg->phase) cfg->phase(PF_UPF_PHASE_DOWNLOAD, cfg->phase_ctx);
    {
        uint64_t need = (uint64_t)PF_UPF_SPACE_SLACK;
        uint64_t freeb = 0;
        for (i = 0; i < 3; i++) {
            if (need + man.file[i].size < need) return PF_UPF_SPACE;
            need += man.file[i].size;
        }
        /* mutation-anchor: space-preflight */
        if (dir_free_bytes(cfg->update_dir, &freeb) != 0) return PF_UPF_IO;
        if (freeb < need) return PF_UPF_SPACE;
        /* mutation-anchor: space-preflight-end */
    }
    for (i = 0; i < 3; i++) {
        FILE *fp = NULL;
        unsigned char dig[32];
        uint64_t nbytes = 0;
        int matched;
        if (cfg->cancel && cfg->cancel()) {
            wipe_dir_names(tmp);
            return PF_UPF_CANCEL;
        }
        if (man.file[i].size == 0 || man.file[i].size > PF_UPD_FILE_MAX) {
            write_rejected(cfg->update_dir, sha);
            wipe_dir_names(tmp);
            return PF_UPF_SIZE;
        }
        if (!token_ok(man.file[i].asset, 79)) {
            wipe_dir_names(tmp);
            return PF_UPF_PARSE;
        }
        if (snprintf(url, sizeof url, "/%s/releases/download/%s/%s", repo, man.tag, man.file[i].asset) <
                0 ||
            strlen(url) >= sizeof url) {
            wipe_dir_names(tmp);
            return PF_UPF_IO;
        }
        if (join2(path, sizeof path, tmp, k_names[i]) != 0) {
            wipe_dir_names(tmp);
            return PF_UPF_IO;
        }
        if (open_out(path, &fp) != 0) {
            wipe_dir_names(tmp);
            return PF_UPF_IO;
        }
        code = https_get(cfg, host, hosts, url, 1, fp, NULL, 0, (size_t)man.file[i].size, &resp);
        if (fflush(fp) != 0) code = PF_UPF_IO;
        if (fclose(fp) != 0 && code == PF_UPF_OK) code = PF_UPF_IO;
        if (code != PF_UPF_OK) {
            if (reject_code(code)) write_rejected(cfg->update_dir, sha);
            wipe_dir_names(tmp);
            return code;
        }
        if (sha256_file(path, dig, &nbytes) != 0) {
            wipe_dir_names(tmp);
            return PF_UPF_IO;
        }
        matched = pf_upd_file_match(&man, i, dig, nbytes);
        if (nbytes != man.file[i].size) {
            write_rejected(cfg->update_dir, sha);
            wipe_dir_names(tmp);
            return PF_UPF_SIZE;
        }
        if (!matched) {
            write_rejected(cfg->update_dir, sha);
            wipe_dir_names(tmp);
            return PF_UPF_HASH;
        }
    }
    if (commit_staged(cfg->update_dir, tmp, staged, man_buf, man_n, sig_buf, sig_n,
                      have_ks ? ks_buf : NULL, have_ks ? ks_n : 0, have_ks ? ks_sig : NULL,
                      have_ks ? ks_sig_n : 0) != 0) {
        wipe_dir_names(tmp);
        wipe_dir_names(staged);
        return PF_UPF_IO;
    }
    out->staged = 1;
    return PF_UPF_OK;
}

int pf_upd_fetch(const pf_upd_fetch_cfg *cfg, pf_upd_fetch_result *out) {
    int rc;
    if (!out) return PF_UPF_IO;
    memset(out, 0, sizeof *out);
    if (!cfg || !cfg->update_dir || !cfg->update_dir[0] || !cfg->floor_dir || !cfg->floor_dir[0] ||
        !cfg->pubkey_path || !cfg->pubkey_path[0]) {
        out->code = PF_UPF_IO;
        return PF_UPF_IO;
    }
    if (cfg->cancel && cfg->cancel()) {
        out->code = PF_UPF_CANCEL;
        return PF_UPF_CANCEL;
    }
    if (!pf_clock_trusted()) {
        out->code = PF_UPF_CLOCK;
        return PF_UPF_CLOCK;
    }
    if (pf_netjob_trylock() != 0) {
        out->code = PF_UPF_BUSY;
        return PF_UPF_BUSY;
    }
    rc = fetch_locked(cfg, out);
    pf_netjob_unlock();
    out->code = rc;
    return rc;
}

const char *pf_upd_fetch_str(int code) {
    switch (code) {
    case PF_UPF_OK: return "OK";
    case PF_UPF_CLOCK: return "CLOCK";
    case PF_UPF_BUSY: return "BUSY";
    case PF_UPF_HTTP: return "HTTP";
    case PF_UPF_REDIRECT: return "REDIRECT";
    case PF_UPF_NOTFOUND: return "NOTFOUND";
    case PF_UPF_LIMIT: return "LIMIT";
    case PF_UPF_BADSIG: return "BADSIG";
    case PF_UPF_NOKEY: return "NOKEY";
    case PF_UPF_HASH: return "HASH";
    case PF_UPF_SIZE: return "SIZE";
    case PF_UPF_TRUNC: return "TRUNC";
    case PF_UPF_OLD: return "OLD";
    case PF_UPF_FLOOR: return "FLOOR";
    case PF_UPF_MINFROM: return "MINFROM";
    case PF_UPF_BAD: return "BAD";
    case PF_UPF_BOARD: return "BOARD";
    case PF_UPF_TAG: return "TAG";
    case PF_UPF_PARSE: return "PARSE";
    case PF_UPF_UNNUMBERED: return "UNNUMBERED";
    case PF_UPF_NOFILE: return "NOFILE";
    case PF_UPF_REJECTED: return "REJECTED";
    case PF_UPF_IO: return "IO";
    case PF_UPF_CANCEL: return "CANCEL";
    case PF_UPF_SPACE: return "SPACE";
    case PF_UPF_JUMP: return "JUMP";
    case PF_UPF_STALE: return "STALE";
    case PF_UPF_ISSUED: return "ISSUED";
    default: return "HTTP";
    }
}
